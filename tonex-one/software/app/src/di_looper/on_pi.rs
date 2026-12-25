//! The riff recorder in the Pi's window. The Pi records the guitar and loops it in its own memory
//! (`raspberry-pi/engine/pi_riff.c`), so no computer audio is involved. It sends what it records, for
//! the waveform, trimming and saving; a riff loaded here goes to the Pi before it plays.
use super::{compute_waveform, trim_bounds, DiLooper, LooperMode, SharedState, SAMPLE_RATE};
use pod_midi::tonex::{pack_7bit_into, push_u28};
use std::time::{Duration, Instant};

/// Samples in one message, and how far to run ahead of what the Pi says it has.
const PIECE: usize = 80;
const AHEAD: usize = 65_536;

#[derive(Default)]
pub(super) struct OnPi {
    /// Commands that wait to be sent.
    out: Vec<Vec<u8>>,
    /// The Pi has said how its recorder stands: it has one.
    there: bool,
    /// The Pi holds other samples than this side.
    differs: bool,
    /// What the Pi records comes in here (not while a loaded riff is shown).
    takes: bool,
    /// Sending: the next sample, and how many the Pi has.
    sending: Option<(usize, usize)>,
    drawn: Option<Instant>,
}

impl SharedState {
    pub(super) fn pi_send(&mut self, command: &[u8]) {
        if let Some(p) = self.pi.as_mut() {
            p.out.push(command.to_vec());
            if command == [0] {
                p.sending = None;
            }
        }
    }

    /// Which part loops, and how loud.
    pub(super) fn pi_part(&mut self) {
        let (a, b) = trim_bounds(self.samples.len(), self.trim_start, self.trim_end);
        let mut m = vec![5];
        push_u28(a, &mut m);
        push_u28(b, &mut m);
        let tenths = (self.gain_db * 10.0).round() as i32 + 120;
        m.extend([(tenths & 0x7F) as u8, (tenths >> 7) as u8]);
        self.pi_send(&m);
    }

    pub(super) fn pi_record(&mut self) {
        let auto = u8::from(self.mode == LooperMode::Armed);
        let Some(p) = self.pi.as_mut() else { return };
        p.takes = true;
        p.differs = false;
        p.sending = None;
        if !p.there {
            self.mode = LooperMode::Idle;
            self.note = Some("The Pi has no riff recorder yet: connect to it, or update it with the Pi button.".into());
            return;
        }
        self.pi_send(&[1, auto]);
        // The level set for the last riff holds for this one too; its ends don't.
        let tenths = (self.gain_db * 10.0).round() as i32 + 120;
        let mut m = vec![5];
        push_u28(0, &mut m);
        push_u28((1 << 28) - 1, &mut m);
        m.extend([(tenths & 0x7F) as u8, (tenths >> 7) as u8]);
        self.pi_send(&m);
    }

    pub(super) fn pi_finish(&mut self) {
        self.pi_send(&[2]);
    }

    pub(super) fn pi_clear(&mut self) {
        self.pi_send(&[0]);
        self.pi_send(&[4]);
        if let Some(p) = self.pi.as_mut() {
            p.takes = false;
        }
    }

    pub(super) fn pi_loaded(&mut self) {
        self.pi_send(&[0]);
        if let Some(p) = self.pi.as_mut() {
            self.mode = LooperMode::Idle;
            p.differs = true;
            p.takes = false;
        }
    }

    /// True in the Pi's window.
    pub(super) fn pi_play(&mut self) -> bool {
        let n = self.samples.len();
        let Some(p) = self.pi.as_mut() else { return false };
        if !p.there {
            self.note = Some("Connect to the Pi to hear it.".into());
        } else if p.differs {
            let mut m = vec![6];
            push_u28(n, &mut m);
            p.sending = Some((0, 0));
            self.pi_send(&m);
        } else {
            self.pi_part();
            self.pi_send(&[3]);
        }
        true
    }
}

impl DiLooper {
    #[cfg(test)]
    pub fn write_test_wav(&self, path: &std::path::Path, samples: &[f32]) {
        super::write_wav_mono_48k(path, samples, 3).unwrap();
    }

    /// The Pi is there again, or gone: what this side holds has to be sent before it plays.
    pub fn pi_session(&self) {
        let mut g = self.shared.lock().unwrap();
        g.mode = if g.pi.is_some() { LooperMode::Idle } else { g.mode };
        let have = !g.samples.is_empty();
        if let Some(p) = g.pi.as_mut() {
            *p = OnPi { differs: have, takes: !have, ..OnPi::default() };
            p.out.push(vec![8]); // what is there, if this side has nothing
        }
    }

    pub fn on_pi_state(&self, mode: u8, samples: usize, position: usize, loading: bool) {
        let mut g = self.shared.lock().unwrap();
        let Some(p) = g.pi.as_mut() else { return };
        p.there = true;
        if loading {
            if let Some((_, has)) = p.sending.as_mut() {
                *has = samples;
            }
            return;
        }
        if p.sending.is_some() {
            return; // about the riff before this one
        }
        let was = g.mode;
        g.mode = match mode {
            1 => LooperMode::Armed,
            2 => LooperMode::Recording,
            3 => LooperMode::Playing,
            _ => LooperMode::Idle,
        };
        if g.mode == LooperMode::Playing {
            g.play_pos = position;
        }
        if was == g.mode {
            return;
        }
        let secs = samples as f32 / SAMPLE_RATE as f32;
        g.note = match g.mode {
            LooperMode::Armed => Some("Armed — strum your guitar to start recording…".into()),
            LooperMode::Recording => Some("Recording…".into()),
            LooperMode::Playing => Some(format!("Looping {secs:.1}s on the Pi")),
            LooperMode::Idle if was == LooperMode::Recording => Some("Recording too short — cancelled".into()),
            LooperMode::Idle => None,
        };
    }

    pub fn on_pi_piece(&self, at: usize, piece: &[f32]) {
        let mut g = self.shared.lock().unwrap();
        let g = &mut *g;
        let Some(p) = g.pi.as_mut().filter(|p| p.takes && at <= g.samples.len()) else { return };
        g.samples.truncate(at);
        g.samples.extend_from_slice(piece);
        if g.active_name.is_empty() {
            g.active_name = "Unsaved DI Loop".into();
        }
        p.drawn.get_or_insert_with(|| Instant::now() - Duration::from_secs(1));
    }

    /// What has to go to the Pi now. `true`: more is waiting for the Pi's answer.
    pub fn take_pi_commands(&self) -> (Vec<Vec<u8>>, bool) {
        let mut g = self.shared.lock().unwrap();
        let g = &mut *g;
        let Some(p) = g.pi.as_mut() else { return (Vec::new(), false) };
        if p.drawn.is_some_and(|t| t.elapsed() >= Duration::from_millis(90)) {
            // Once more after the last piece, then not until the next one.
            g.waveform = compute_waveform(&g.samples);
            p.drawn = (g.mode == LooperMode::Recording).then(Instant::now);
        }
        let mut out = std::mem::take(&mut p.out);
        let Some((mut next, has)) = p.sending else { return (out, p.drawn.is_some()) };
        while next < g.samples.len() && next < has + AHEAD {
            let end = (next + PIECE).min(g.samples.len());
            let raw: Vec<u8> = g.samples[next..end]
                .iter()
                .flat_map(|s| ((s.clamp(-1.0, 1.0) * 8_388_608.0).min(8_388_607.0) as i32).to_le_bytes().into_iter().take(3))
                .collect();
            let mut m = vec![7];
            push_u28(next, &mut m);
            pack_7bit_into(&raw, &mut m);
            out.push(m);
            next = end;
        }
        if next < g.samples.len() {
            p.sending = Some((next, has));
            g.note = Some(format!("Sending the riff to the Pi… {}%", has * 100 / g.samples.len().max(1)));
            return (out, true);
        }
        // It plays when all of it is there: commands keep their order.
        p.sending = None;
        p.differs = false;
        g.pi_part();
        g.pi_send(&[3]);
        out.append(&mut g.pi.as_mut().unwrap().out);
        (out, true)
    }
}
