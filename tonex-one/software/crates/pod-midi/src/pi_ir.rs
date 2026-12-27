//! Reverbs from impulse responses, for a Raspberry Pi: turns a WAV into the file its library keeps
//! (`raspberry-pi/engine/pi_ir.h`, `pi_ir_t`).

use anyhow::{bail, Context, Result};
use std::path::Path;

pub const RATE: u32 = 48_000;
/// The longest response, in samples.
pub const FRAMES_MAX: usize = 480_000;
/// The library's files are numbered from 1.
pub const COUNT: u8 = 100;
const CHUNK: usize = 512;
const MAGIC: u32 = 0x3152_4952; // "RIR1"
const NAME_MAX: usize = 31;
/// Loudness of a response: the root of its energy. Level with the Pi's own reverbs.
const LEVEL: f32 = 2.5;

/// A file for the library, ready to send.
#[derive(Clone, Debug)]
pub struct PiIr {
    pub name: String,
    pub seconds: f32,
    pub channels: u8,
    /// Seconds to -60 dB.
    pub decay: f32,
    pub bytes: Vec<u8>,
    pub crc: u32,
}

/// One entry of the library, as the Pi lists it.
#[derive(Clone, Debug, PartialEq)]
pub struct PiIrInfo {
    pub number: u8,
    pub name: String,
    pub seconds: f32,
    pub channels: u8,
}

/// Reads a WAV: PCM of 16, 24 or 32 bits or 32-bit float, any rate, 1, 2 or 4 channels (4 = "true stereo":
/// left to left, left to right, right to left, right to right).
pub fn from_wav(path: &Path) -> Result<PiIr> {
    let bytes = std::fs::read(path).with_context(|| format!("reading {}", path.display()))?;
    let name = path.file_stem().and_then(|s| s.to_str()).unwrap_or("Reverb");
    let (channels, rate) = decode(&bytes)?;
    from_samples(name, channels, rate)
}

/// The same from samples, one list per channel.
pub fn from_samples(name: &str, mut channels: Vec<Vec<f32>>, rate: u32) -> Result<PiIr> {
    if channels.len() == 4 {
        // A guitar arrives in the middle: what both sides send to the left, and to the right.
        let add = |a: &[f32], b: &[f32]| a.iter().zip(b).map(|(a, b)| a + b).collect();
        channels = vec![add(&channels[0], &channels[2]), add(&channels[1], &channels[3])];
    }
    channels.truncate(2);
    if channels.is_empty() || channels[0].is_empty() {
        bail!("this file has no sound in it");
    }
    let mut ch: Vec<Vec<f32>> = channels.iter().map(|c| to_48k(c, rate)).collect();
    let peak = ch.iter().flatten().fold(0.0f32, |m, x| m.max(x.abs()));
    if peak.is_nan() || peak < 1e-6 {
        bail!("this file is silent");
    }
    // The pause before the sound goes, and the end where nothing is left to hear.
    let loud = |limit: f32| {
        let at = |i: &usize| ch.iter().any(|c| c[*i].abs() > peak * limit);
        let n = ch[0].len();
        ((0..n).find(at).unwrap_or(0), (0..n).rev().find(at).unwrap_or(n - 1))
    };
    let (first, last) = (loud(0.001).0.saturating_sub(16), loud(0.00003).1);
    let cut = last + 1 - first > FRAMES_MAX;
    let n = (last + 1 - first).min(FRAMES_MAX);
    for c in &mut ch {
        *c = c[first..first + n].to_vec();
        let fade = if cut { 12_000 } else { 64 }.min(n / 2);
        for i in 0..fade {
            c[n - 1 - i] *= i as f32 / fade as f32;
        }
    }
    // A file with the same sound left and right needs one channel.
    if ch.len() == 2 && ch[0].iter().zip(&ch[1]).all(|(a, b)| (a - b).abs() < peak * 1e-4) {
        ch.pop();
    }
    let energy = ch.iter().flatten().map(|x| f64::from(*x) * f64::from(*x)).sum::<f64>() / ch.len() as f64;
    let gain = LEVEL / energy.sqrt() as f32;
    for x in ch.iter_mut().flatten() {
        *x *= gain;
    }
    let decay = decay_secs(&ch, n);
    let name = crate::tonex_proto::pedal_name(name, NAME_MAX);
    let name = if name.is_empty() { "Reverb".to_string() } else { name };

    let chunks = n.div_ceil(CHUNK);
    let total = 64 + ch.len() * chunks * (4 + 2 * CHUNK);
    let mut b = Vec::with_capacity(total);
    for v in [MAGIC, 0, total as u32, chunks as u32, ch.len() as u32] {
        b.extend(v.to_le_bytes());
    }
    b.extend(decay.to_le_bytes());
    let mut text = [0u8; 32];
    text[..name.len()].copy_from_slice(name.as_bytes());
    b.extend(text);
    b.extend([0u8; 8]);
    let scales: Vec<Vec<f32>> =
        ch.iter().map(|c| c.chunks(CHUNK).map(|c| c.iter().fold(1e-12f32, |m, x| m.max(x.abs())) / 32767.0).collect()).collect();
    scales.iter().flatten().for_each(|s| b.extend(s.to_le_bytes()));
    for (c, s) in ch.iter().zip(&scales) {
        for (c, s) in c.chunks(CHUNK).zip(s) {
            for i in 0..CHUNK {
                let x = c.get(i).map_or(0.0, |x| (x / s).round().clamp(-32767.0, 32767.0));
                b.extend((x as i16).to_le_bytes());
            }
        }
    }
    debug_assert_eq!(b.len(), total);
    let crc = crate::tonex::full_crc32(&b[8..]);
    b[4..8].copy_from_slice(&crc.to_le_bytes());
    Ok(PiIr { name, seconds: (chunks * CHUNK) as f32 / RATE as f32, channels: ch.len() as u8, decay, bytes: b, crc })
}

/// Seconds to -60 dB, from the slope between -5 and -35 dB of what is left to come (Schroeder).
fn decay_secs(ch: &[Vec<f32>], n: usize) -> f32 {
    let mut left = vec![0.0f64; n];
    let mut sum = 0.0;
    for i in (0..n).rev() {
        sum += ch.iter().map(|c| f64::from(c[i]) * f64::from(c[i])).sum::<f64>();
        left[i] = sum;
    }
    let when = |db: f64| left.iter().position(|&x| x < sum * 10f64.powf(db / 10.0)).unwrap_or(n) as f32;
    ((when(-35.0) - when(-5.0)) * 2.0 / RATE as f32).clamp(0.05, 60.0)
}

/// To 48 kHz. The usual rates need few different filters (147 or 160), so those are made once.
fn to_48k(x: &[f32], rate: u32) -> Vec<f32> {
    const MAX: usize = FRAMES_MAX + RATE as usize * 5; // room for a pause at the start
    let (mut a, mut b) = (rate, RATE);
    while b != 0 {
        (a, b) = (b, a % b);
    }
    let (up, down) = ((RATE / a) as usize, (rate / a) as usize);
    if up == down {
        return x[..x.len().min(MAX)].to_vec();
    }
    if up > 640 {
        return crate::resample::resample(x, rate, RATE, MAX);
    }
    // One filter per phase: what an impulse at each place does to the output says the filter.
    let cutoff = 0.5 * (f64::from(RATE) / f64::from(rate)).min(1.0) * 0.94;
    let half = (32.0 / cutoff).ceil() as isize;
    let filters: Vec<Vec<f32>> = (0..up)
        .map(|p| {
            let frac = p as f64 / up as f64;
            let taps: Vec<f64> = (-half + 1..=half)
                .map(|k| {
                    let d = frac - k as f64;
                    let r = d / half as f64;
                    let s = 2.0 * cutoff * d;
                    let sinc = if s.abs() < 1e-9 { 1.0 } else { (std::f64::consts::PI * s).sin() / (std::f64::consts::PI * s) };
                    let w = if r.abs() >= 1.0 { 0.0 } else { let c = (std::f64::consts::FRAC_PI_2 * r).cos(); let c2 = c * c; c2 * c2 * (1.0 + 0.6 * (1.0 - c2)) };
                    2.0 * cutoff * sinc * w
                })
                .collect();
            let sum: f64 = taps.iter().sum();
            taps.iter().map(|t| (t / sum) as f32).collect()
        })
        .collect();
    let n = (x.len() * up / down).min(MAX);
    (0..n)
        .map(|i| {
            let at = i * down;
            let from = (at / up) as isize - half + 1;
            filters[at % up].iter().enumerate().map(|(k, t)| usize::try_from(from + k as isize).ok().and_then(|j| x.get(j)).map_or(0.0, |x| x * t)).sum()
        })
        .collect()
}

fn decode(bytes: &[u8]) -> Result<(Vec<Vec<f32>>, u32)> {
    if bytes.len() < 44 || &bytes[0..4] != b"RIFF" || &bytes[8..12] != b"WAVE" {
        bail!("this isn't a WAV file");
    }
    let (mut format, mut ch, mut rate, mut bits, mut data) = (0u16, 0usize, 0u32, 0u16, None);
    let mut pos = 12;
    while pos + 8 <= bytes.len() {
        let size = u32::from_le_bytes(bytes[pos + 4..pos + 8].try_into()?) as usize;
        let body = &bytes[pos + 8..(pos + 8).saturating_add(size).min(bytes.len())];
        match &bytes[pos..pos + 4] {
            b"fmt " if body.len() >= 16 => {
                let u16_at = |i: usize| u16::from_le_bytes([body[i], body[i + 1]]);
                format = u16_at(0);
                ch = u16_at(2) as usize;
                rate = u32::from_le_bytes(body[4..8].try_into()?);
                bits = u16_at(14);
                if format == 0xFFFE && body.len() >= 26 {
                    format = u16_at(24);
                }
            }
            b"data" => data = Some(body),
            _ => {}
        }
        pos = pos.saturating_add(8).saturating_add(size).saturating_add(size & 1);
    }
    let Some(data) = data else { bail!("this WAV has no sound data") };
    let get: fn(&[u8]) -> f32 = match (format, bits) {
        (1, 16) => |b| f32::from(i16::from_le_bytes([b[0], b[1]])) / 32768.0,
        (1, 24) => |b| i32::from_le_bytes([0, b[0], b[1], b[2]]) as f32 / 2_147_483_648.0,
        (1, 32) => |b| i32::from_le_bytes([b[0], b[1], b[2], b[3]]) as f32 / 2_147_483_648.0,
        (3, 32) => |b| Some(f32::from_le_bytes([b[0], b[1], b[2], b[3]])).filter(|x| x.is_finite()).unwrap_or(0.0),
        _ => bail!("this kind of WAV doesn't work here (format {format}, {bits} bits): use 16, 24 or 32 bits"),
    };
    if ch == 0 || ch > 16 || !(8_000..=384_000).contains(&rate) {
        bail!("this WAV has {ch} channels at {rate} Hz: that doesn't work here");
    }
    let size = usize::from(bits / 8);
    let frames = (data.len() / (ch * size)).min(rate as usize * 15);
    let out = (0..ch).map(|c| (0..frames).map(|f| get(&data[(f * ch + c) * size..])).collect()).collect();
    Ok((out, rate))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn noise(n: usize, secs: f32, rate: u32, mut seed: u32) -> Vec<f32> {
        (0..n)
            .map(|i| {
                seed = seed.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
                (seed as i32) as f32 / 2_147_483_648.0 * 10f32.powf(-3.0 * i as f32 / rate as f32 / secs)
            })
            .collect()
    }

    #[test]
    fn a_response_becomes_a_library_file() {
        let mut l = vec![0.0; 4410]; // a pause first
        l.extend(noise(44_100 * 3, 2.0, 44_100, 1));
        let mut r = vec![0.0; 4410];
        r.extend(noise(44_100 * 3, 2.0, 44_100, 2));
        let ir = from_samples("Grand Hall with a very long name indeed", vec![l, r], 44_100).unwrap();
        assert!((ir.decay - 2.0).abs() < 0.1, "{}", ir.decay);
        assert!(ir.seconds > 2.7 && ir.seconds < 3.02, "without the pause: {}", ir.seconds);
        assert_eq!((ir.channels, ir.name.len() <= 31), (2, true));
        let u = |i: usize| u32::from_le_bytes(ir.bytes[i..i + 4].try_into().unwrap());
        assert_eq!((u(0), u(4), u(8) as usize, u(16)), (MAGIC, ir.crc, ir.bytes.len(), 2));
        assert_eq!(ir.bytes.len(), 64 + 2 * u(12) as usize * 1028);
        // As loud as agreed.
        let chunks = u(12) as usize;
        let energy: f64 = (0..2 * chunks * CHUNK)
            .map(|i| {
                let s = f32::from_le_bytes(ir.bytes[64 + i / CHUNK * 4..][..4].try_into().unwrap());
                let p = i16::from_le_bytes(ir.bytes[64 + 8 * chunks + 2 * i..][..2].try_into().unwrap());
                f64::from(s * f32::from(p)).powi(2)
            })
            .sum();
        assert!(((energy / 2.0).sqrt() as f32 - LEVEL).abs() < 0.01);
    }

    #[test]
    fn rates_keep_the_pitch_and_channels_join() {
        for rate in [44_100u32, 88_200, 96_000, 32_000, 22_050] {
            let x: Vec<f32> = (0..rate as usize).map(|i| (std::f32::consts::TAU * 1000.0 * i as f32 / rate as f32).sin()).collect();
            let y = to_48k(&x, rate);
            assert!(y.len().abs_diff(48_000) < 3, "{rate}: {}", y.len());
            let worst = (4000..40_000).map(|i| (y[i] - (std::f64::consts::TAU * 1000.0 * i as f64 / 48_000.0).sin() as f32).abs()).fold(0.0, f32::max);
            assert!(worst < 2e-3, "{rate}: {worst}");
        }
        let one = noise(5000, 0.05, 48_000, 3);
        assert_eq!(from_samples("m", vec![one.clone(), one.clone()], 48_000).unwrap().channels, 1, "both sides the same");
        let four = vec![one.clone(), noise(5000, 0.05, 48_000, 4), one.clone(), noise(5000, 0.05, 48_000, 5)];
        assert_eq!(from_samples("m", four, 48_000).unwrap().channels, 2);
        assert!(from_samples("m", vec![vec![0.0; 100]], 48_000).is_err());
        assert!(from_samples("m", vec![noise(48_000 * 14, 30.0, 48_000, 6)], 48_000).unwrap().seconds <= 10.01);
        assert!(decode(b"RIFFxxxxWAVE").is_err());
    }
}
