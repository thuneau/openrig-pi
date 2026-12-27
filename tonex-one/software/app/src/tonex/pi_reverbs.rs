//! The Pi's library of reverb files (`pod_midi::pi_ir`): what it holds, loading a WAV into it, and playing
//! the new file in the block it was loaded for.
use super::*;
use pod_midi::pi_ir::{self, PiIr, PiIrInfo};
use pod_midi::tonex_models as tm;

#[derive(Default)]
pub struct PiReverbs {
    /// What the Pi has, by number.
    pub list: Vec<PiIrInfo>,
    coming: Vec<PiIrInfo>,
    last_dir: Option<String>,
    sending: Option<Sending>,
}
struct Sending {
    ir: PiIr,
    at: usize,
    /// How many messages go out at once, and when the last ones did. A slow connection gets few: the app
    /// takes one that doesn't move for 1.5 s for broken.
    piece: usize,
    sent: Instant,
    number: u8,
    /// Where it was loaded: preset and block.
    slot: u8,
    block: usize,
    /// Everything has arrived; the Pi checks and stores it.
    since: Option<Instant>,
}

impl PiReverbs {
    pub fn name(&self, number: u8) -> Option<&str> {
        self.list.iter().find(|i| i.number == number).map(|i| i.name.as_str())
    }
    /// How far the upload is, 0 to 1, and its name.
    pub fn progress(&self) -> Option<(f32, &str)> {
        self.sending.as_ref().map(|s| (s.at as f32 / s.ir.bytes.len() as f32, s.ir.name.as_str()))
    }
}

/// The settings a reverb from a file starts with: as recorded, all of its width.
pub fn ir_reverb_intent(block: usize, number: u8, mix: u8) -> TonexIntent {
    let model = pod_midi::tonex::fx_encode_model(block, FX_REVERB, 0);
    TonexIntent::PlayPiType { block, model, params: [127, 127, mix, 127], extra: [0, 0, tm::EXTRA_IR_REVERB, number] }
}

impl TonexManager {
    /// The connected Pi plays reverbs from files, or nothing is connected.
    pub fn has_pi_irs(&self) -> bool {
        self.device.as_ref().map_or(crate::window_pedal::is_pi(), TonexMidi::has_pi_irs)
    }

    /// The number of the file `block` plays, if it is such a reverb (0: none chosen yet).
    pub fn ir_reverb(&self, block: usize) -> Option<u8> {
        let model = self.fx[block].model;
        (fx_effective_block(block, model) == FX_REVERB)
            .then(|| tm::ir_reverb(pod_midi::tonex::fx_sub_model(block, model), self.v16_extras.fx_ext_p[block]))
            .flatten()
    }

    /// How many presets of this setlist play file `number`.
    pub fn presets_with_ir_reverb(&self, number: u8) -> usize {
        let used = |p: &TonexPreset| p.v16_extras.fx_ext_p.iter().any(|e| e[2] == tm::EXTRA_IR_REVERB && e[3] == number);
        self.presets().iter().filter(|p| used(p)).count()
    }

    pub(super) fn pick_reverb_file(&mut self, block: usize) {
        let dir = self.pi_reverbs.last_dir.clone().or_else(|| self.ir_history.last_dir.clone());
        crate::file_requests::open("Load a reverb", "Impulse response (.wav)", &["wav", "WAV"])
            .start_dir(dir)
            .then(move |path| Intent::Tonex(TonexIntent::LoadReverbFile { block, path }));
    }

    pub(super) fn load_reverb_file(&mut self, block: usize, path: &Path) {
        self.pi_reverbs.last_dir = path.parent().and_then(|p| p.to_str()).map(str::to_string);
        if self.pi_reverbs.sending.is_some() {
            self.error = Some("One reverb is on its way to the Pi already: wait for it".into());
            return;
        }
        if !self.device.as_ref().is_some_and(TonexMidi::has_pi_irs) {
            self.error = Some("Connect a Raspberry Pi with v0.21 or newer first: it keeps the reverb files".into());
            return;
        }
        let ir = match pi_ir::from_wav(path) {
            Ok(ir) => ir,
            Err(e) => {
                self.error = Some(format!("{}: {e}", path.file_name().map_or_else(String::new, |n| n.to_string_lossy().into_owned())));
                return;
            }
        };
        // The same file again takes its old place; another one the first free number.
        let list = &self.pi_reverbs.list;
        let same = list.iter().find(|i| i.name == ir.name && (i.seconds - ir.seconds).abs() < 0.11 && i.channels == ir.channels).map(|i| i.number);
        let Some(number) = same.or_else(|| (1..=pi_ir::COUNT).find(|n| list.iter().all(|i| i.number != *n))) else {
            self.error = Some(format!("The Pi has {} reverb files, which is all it can keep: remove one first", pi_ir::COUNT));
            return;
        };
        self.pi_reverbs.sending = Some(Sending { ir, at: 0, piece: 8, sent: Instant::now(), number, slot: self.active_slot, block, since: None });
    }

    pub(super) fn remove_reverb_file(&mut self, number: u8) {
        if let Some(Err(e)) = self.device.as_mut().map(|d| d.remove_pi_ir(number)) {
            self.error = Some(e.to_string());
        }
    }

    /// Each frame: the next piece, once the last one has arrived.
    pub(super) fn pump_reverb_upload(&mut self) {
        let Some(s) = self.pi_reverbs.sending.as_mut() else { return };
        self.ctx.request_repaint_after(Duration::from_millis(5));
        let Some(dev) = self.device.as_mut() else { return };
        if s.since.is_some_and(|t| t.elapsed() > Duration::from_secs(30)) {
            self.error = Some(format!("The Pi didn't answer: \"{}\" may not be stored", s.ir.name));
            self.pi_reverbs.sending = None;
        } else if s.since.is_none() && !dev.is_sending() {
            if s.at == s.ir.bytes.len() {
                s.since = Some(Instant::now()); // the last piece has arrived
                return;
            }
            if s.at > 0 {
                s.piece = match s.sent.elapsed().as_millis() {
                    0..=60 => (s.piece * 2).min(160),
                    61..=250 => s.piece,
                    _ => (s.piece / 2).max(4),
                };
            }
            s.sent = Instant::now();
            match dev.send_pi_ir(s.number, &s.ir, s.at, s.piece) {
                Ok(at) => s.at = at,
                Err(e) => {
                    self.error = Some(e.to_string());
                    self.pi_reverbs.sending = None;
                }
            }
        }
    }

    pub(super) fn reverb_event(&mut self, ev: TonexEvent) {
        match ev {
            TonexEvent::PiIr(Some(info)) => {
                // In order: a lower number means the Pi has started again.
                if self.pi_reverbs.coming.last().is_some_and(|l| l.number >= info.number) {
                    self.pi_reverbs.coming.clear();
                }
                self.pi_reverbs.coming.push(info);
            }
            TonexEvent::PiIr(None) => self.pi_reverbs.list = std::mem::take(&mut self.pi_reverbs.coming),
            TonexEvent::PiIrStored { number, result } => {
                let sent = self.pi_reverbs.sending.take_if(|s| s.number == number && s.at == s.ir.bytes.len());
                match (result, sent) {
                    (0 | 2, Some(s)) => {
                        let keeps = if result == 2 { ". The Pi has no card to keep it on: it is gone after switching off" } else { "" };
                        self.status = Some(format!("Reverb \"{}\" is on the Pi{keeps}", s.ir.name));
                        if s.slot == self.active_slot && self.ir_reverb(s.block).is_some_and(|n| n != number) {
                            let [cut, delay, kind, _] = self.v16_extras.fx_ext_p[s.block];
                            self.apply(TonexIntent::SetV16FxExtP { block: s.block, params: [cut, delay, kind, number] });
                        }
                    }
                    (0 | 2, None) => self.status = Some("The reverb file is off the Pi".into()),
                    (1, _) => self.error = Some("The Pi couldn't store the reverb: there is no room on its card or in its memory".into()),
                    (3, _) => self.error = Some("The reverb didn't arrive in one piece: load it again".into()),
                    _ => self.error = Some("The Pi is busy with another reverb file: try again in a moment".into()),
                }
            }
            _ => {}
        }
    }

    /// The connection is gone, and with it what was on its way.
    pub(super) fn forget_reverbs(&mut self) {
        if self.pi_reverbs.sending.take().is_some() {
            self.error = Some("The connection broke while the reverb was on its way: load it again".into());
        }
        self.pi_reverbs.list.clear();
        self.pi_reverbs.coming.clear();
    }
}
