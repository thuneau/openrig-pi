//! Effects a Raspberry Pi loads while it runs (`raspberry-pi/engine/pi_fx.h`, `raspberry-pi/effects`): what a
//! file says about itself, and the ones on the Pi.

/// They are numbered from 1.
pub const COUNT: u8 = 50;
/// An Extended FX block of type `FXEXT_LOADED` with this plus the number as its third extra setting plays it.
pub const EXTRA_LOADED: u8 = 20;
/// Own knobs; Mix comes with every block.
pub const KNOBS: usize = 6;
const MAGIC: u32 = 0x3158_4652; // "RFX1"

#[derive(Clone, Debug, PartialEq, Default)]
pub struct Knob {
    pub name: String,
    pub unit: String,
    pub lo: f32,
    pub hi: f32,
    pub normal: f32,
    /// The same way on the knob is the same ratio.
    pub even: bool,
    /// A list to pick from, instead of a value.
    pub choices: Vec<String>,
}

impl Knob {
    pub fn value(&self, v: u8) -> f32 {
        let t = f32::from(v.min(127)) / 127.0;
        if self.even { self.lo * (self.hi / self.lo).powf(t) } else { self.lo + t * (self.hi - self.lo) }
    }
    /// Something to press, also with a foot switch.
    pub fn is_button(&self) -> bool {
        self.choices.len() == 2 && self.choices[0] == "Off" && self.choices[1] == "On"
    }
    /// Which choice position `v` is, and where a choice sits.
    pub fn choice(&self, v: u8) -> usize {
        (f32::from(v.min(127)) / 127.0 * (self.choices.len().max(1) - 1) as f32 + 0.5) as usize
    }
    pub fn at_choice(&self, i: usize) -> u8 {
        (127.0 * i as f32 / (self.choices.len().max(2) - 1) as f32).round().min(127.0) as u8
    }
    /// Where the effect starts.
    pub fn start(&self) -> u8 {
        if !self.choices.is_empty() {
            return self.at_choice(self.normal as usize);
        }
        let t = if self.even { (self.normal / self.lo).ln() / (self.hi / self.lo).ln() } else { (self.normal - self.lo) / (self.hi - self.lo) };
        if t.is_finite() { (t.clamp(0.0, 1.0) * 127.0).round() as u8 } else { 0 }
    }
    pub fn text(&self, v: u8) -> String {
        if let Some(c) = self.choices.get(self.choice(v)) {
            return c.clone();
        }
        let x = self.value(v);
        let digits = if self.hi.abs().max(self.lo.abs()) >= 50.0 || x.abs() >= 10.0 { 0 } else if x.abs() >= 1.0 { 1 } else { 2 };
        format!("{x:.digits$} {}", self.unit).trim().to_string()
    }
}

/// `PI_FX_READY` and the others in `pi_fx.h`.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub enum State {
    #[default]
    Fine,
    Crashed,
    Slow,
    /// The Pi hung while it was new, so it was left out at the last start.
    Aside,
}

#[derive(Clone, Debug, PartialEq, Default)]
pub struct PiFx {
    pub number: u8,
    pub state: State,
    pub name: String,
    pub author: String,
    pub about: String,
    pub knobs: Vec<Knob>,
    /// The names of its meters.
    pub shows: Vec<String>,
}

/// What an effect shows while it plays, some 20 times a second.
#[derive(Clone, Debug, PartialEq, Default)]
pub struct Show {
    /// dB, -60 to 0, and a line across the meter.
    pub bars: [(f32, Option<f32>); 4],
    /// MIDI notes it hears.
    pub notes: Vec<u8>,
}
/// The Pi's `5D 12` after those two bytes: the block and what it shows.
pub fn parse_show(b: &[u8]) -> Option<(usize, Show)> {
    if b.len() < 17 {
        return None;
    }
    let db = |v: u8| f32::from(v) / 2.0 - 60.0;
    let bars = std::array::from_fn(|i| (db(b[1 + 2 * i].min(120)), Some(b[2 + 2 * i]).filter(|&m| m <= 120).map(db)));
    Some((usize::from(b[0]), Show { bars, notes: b[9..17].iter().copied().filter(|&n| n > 0).collect() }))
}

/// The loaded effect's number a block of this type with these extra settings plays. In v0.22 it was a Stereo Chorus.
pub fn loaded(kind: usize, sub: u8, extra: [u8; 4]) -> Option<u8> {
    use crate::tonex::{FXEXT_LOADED, FX_DYNEQ, FX_MOD};
    (((kind, sub) == (FX_DYNEQ, FXEXT_LOADED) || (kind, sub) == (FX_MOD, 0)) && extra[2] > EXTRA_LOADED && extra[2] < 128).then(|| extra[2] - EXTRA_LOADED)
}

/// Knob positions as the block's settings, and back: its first, second and fourth, then the extra ones.
pub fn to_settings(number: u8, mix: u8, knobs: [u8; KNOBS]) -> ([u8; 4], [u8; 4]) {
    ([knobs[0], knobs[1], mix, knobs[2]], [knobs[3], knobs[4], EXTRA_LOADED + number, knobs[5]])
}
pub fn from_settings(p: [u8; 4], extra: [u8; 4]) -> [u8; KNOBS] {
    [p[0], p[1], p[3], extra[0], extra[1], extra[3]]
}

/// The Pi's `5D 10` and `5D 11` after those two bytes.
pub fn parse_effect(b: &[u8]) -> Option<PiFx> {
    let [number, state, knobs, text @ ..] = b else { return None };
    let mut t = text.split(|&c| c == 1).map(|t| String::from_utf8_lossy(t).trim().to_string());
    Some(PiFx {
        number: *number,
        state: match state { 4 => State::Crashed, 5 => State::Slow, 6 => State::Aside, _ => State::Fine },
        name: t.next()?,
        author: t.next()?,
        about: t.next()?,
        shows: t.next().unwrap_or_default().split('|').filter(|s| !s.is_empty()).take(4).map(str::to_string).collect(),
        knobs: vec![Knob::default(); usize::from(*knobs).min(KNOBS)],
    })
}
pub fn parse_knob(b: &[u8]) -> Option<(u8, usize, Knob)> {
    if b.len() < 18 {
        return None;
    }
    let f = |i: usize| f32::from_bits((0..5).fold(0u32, |v, k| v | u32::from(b[i + k]) << (7 * k)));
    let mut t = b[18..].split(|&c| c == 1).map(|t| String::from_utf8_lossy(t).trim().to_string());
    let (name, unit, choices) = (t.next()?, t.next()?, t.next()?);
    let choices = if choices.is_empty() { Vec::new() } else { choices.split('|').map(str::to_string).collect() };
    Some((b[0], usize::from(b[1]), Knob { name, unit, lo: f(2), hi: f(7), normal: f(12), even: b[17] != 0, choices }))
}

/// Name, author and description in an effect's file, or why it isn't one. The layout is `rig_fx_t`'s.
pub fn read_file(b: &[u8]) -> Result<(String, String, String), String> {
    let u = |i: usize| b.get(i..i + 4).map_or(0, |b| u32::from_le_bytes(b.try_into().unwrap()));
    if b.len() < 64 || u(0) != MAGIC {
        return Err("This isn't an effect for the Raspberry Pi (.rfx)".into());
    }
    if u(8) != 1 {
        return Err("This effect was made for another version of OpenRig".into());
    }
    let (code, entry, places) = (u(12) as usize, u(16) as usize, u(20) as usize);
    if b.len() != 64 + code + 4 * places || crate::tonex::full_crc32(&b[8..]) != u(4) || entry + 440 > code {
        return Err("This effect's file is damaged".into());
    }
    let code = &b[64..64 + code];
    let text = |at: usize| {
        let p = u64::from_le_bytes(code[at..at + 8].try_into().unwrap()) as usize;
        let t = code.get(p..).filter(|_| p != 0).unwrap_or(&[]);
        String::from_utf8_lossy(t.split(|&c| c == 0).next().unwrap_or(&[])).chars().filter(|c| !c.is_control()).take(120).collect::<String>()
    };
    Ok((text(entry + 8), text(entry + 424), text(entry + 432)))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn knobs_say_what_they_mean() {
        let rate = Knob { name: "Rate".into(), unit: "Hz".into(), lo: 0.02, hi: 10.0, normal: 0.4, even: true, choices: vec![] };
        assert_eq!((rate.text(0), rate.text(127)), ("0.02 Hz".into(), "10 Hz".into()));
        assert!((rate.value(rate.start()) - 0.4).abs() < 0.02);
        let stages = Knob { choices: ["4", "6", "8", "10", "12"].map(String::from).to_vec(), normal: 1.0, ..Default::default() };
        for i in 0..5 {
            assert_eq!(stages.choice(stages.at_choice(i)), i);
        }
        assert_eq!(stages.text(stages.start()), "6");
        assert_eq!(from_settings(to_settings(3, 9, [1, 2, 3, 4, 5, 6]).0, to_settings(3, 9, [1, 2, 3, 4, 5, 6]).1), [1, 2, 3, 4, 5, 6]);
        use crate::tonex::{FX_DYNEQ, FX_MOD};
        let e = to_settings(3, 9, [0; 6]).1;
        assert_eq!((loaded(FX_DYNEQ, 7, e), loaded(FX_MOD, 0, e)), (Some(3), Some(3)));
        assert!(loaded(FX_MOD, 0, [0, 0, 4, 0]).is_none() && loaded(FX_MOD, 1, e).is_none() && loaded(FX_DYNEQ, 0, e).is_none());
        assert!(read_file(b"RFX1").is_err());
        let (block, s) = parse_show(&[6, 120, 127, 60, 40, 0, 127, 0, 127, 40, 64, 0, 0, 0, 0, 0, 0]).unwrap();
        assert_eq!((block, s.bars[0], s.bars[1], s.notes), (6, (0.0, None), (-30.0, Some(-40.0)), vec![40, 64]));
        assert!(parse_show(&[6, 1]).is_none());
        assert_eq!(parse_effect(b"\x02\x03\x01Rotary\x01me\x01it\x01In|Out").unwrap().shows, ["In", "Out"]);
        assert!(parse_effect(b"\x02\x03\x01Rotary\x01me\x01it").unwrap().shows.is_empty());
    }
}
