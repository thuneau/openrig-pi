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
    /// A file that has just arrived has to play: slot, block, number, what the block had before, until when.
    settle: Option<(u8, usize, u8, u8, Instant)>,
    /// Why the last file isn't there, until the next one.
    pub failed: Option<String>,
}
struct Sending {
    ir: PiIr,
    at: usize,
    /// How many messages go out at once, and when the last ones did. A slow connection gets few: the app
    /// takes one that doesn't move for 1.5 s for broken.
    piece: usize,
    sent: Instant,
    number: u8,
    /// How often it was sent again from the start.
    again: u8,
    /// Where it was loaded: preset and block.
    slot: u8,
    block: usize,
    /// The block's knobs then: a new connection forgets what isn't saved.
    knobs: ([u8; 4], [u8; 4]),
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

    /// Two amps at A2-Full and a reverb from a file leave the Pi no time for a third full capture: the NAM pedal
    /// plays A2-Lite then. Switched-off blocks count, since a foot switch can bring them in at any time.
    pub fn nam_pedal_must_be_lite(&self) -> bool {
        let full_amp = |unit: usize, block: usize, ready: bool| {
            ready && !self.empty_blocks[block] && self.fx[block].model == 0 && !self.live_nam[unit].lite
        };
        full_amp(0, FX_NAM1, self.nam1_ready)
            && full_amp(1, FX_NAM2, self.nam2_ready)
            && self.nam_pedal_block().is_some()
            && self.chain_order.iter().any(|&b| (b as usize) < FX_NUM_BLOCKS && self.ir_reverb(b as usize).is_some_and(|n| n > 0))
    }

    /// Each frame, as any of the four can be the last to come in. No undo step of its own: it goes with what caused it.
    fn hold_nam_pedal_lite(&mut self) {
        let slot = self.active_slot;
        let pedal = &self.live_nam[PEDAL_UNIT as usize];
        if pedal.lite || !pedal.path.as_deref().is_some_and(|p| Path::new(p).exists()) || !self.nam_pedal_must_be_lite() {
            return;
        }
        if self.selected_slot != slot || self.draft_replayed_slot != Some(slot) || self.is_browsing_other_setlist() || self.type_switch_pending() {
            return;
        }
        self.apply_intent(TonexIntent::SetNamLite { unit: PEDAL_UNIT, lite: true });
        self.stash_active_if_dirty();
        self.status = Some("The NAM pedal plays A2-Lite now: with two full amps and an IR Reverb, a third full capture is too much for the Pi".into());
    }

    pub(super) fn pick_reverb_file(&mut self, block: usize) {
        let dir = self.pi_reverbs.last_dir.clone().or_else(|| self.ir_history.last_dir.clone());
        crate::file_requests::open("Load a reverb", "Impulse response (.wav)", &["wav", "WAV"])
            .start_dir(dir)
            .then(move |path| Intent::Tonex(TonexIntent::LoadReverbFile { block, path }));
    }

    pub(super) fn load_reverb_file(&mut self, block: usize, path: &Path) {
        self.pi_reverbs.failed = None;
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
        self.pi_reverbs.sending = Some(Sending { ir, at: 0, piece: 8, sent: Instant::now(), again: 0, number, slot: self.active_slot, block, knobs: (self.fx[block].p, self.v16_extras.fx_ext_p[block]), since: None });
    }

    pub(super) fn remove_reverb_file(&mut self, number: u8) {
        if let Some(Err(e)) = self.device.as_mut().map(|d| d.remove_pi_ir(number)) {
            self.error = Some(e.to_string());
        }
    }

    /// An answer still under way from the Pi can bring the old number back: then the new one is set again.
    fn settle_reverb(&mut self) {
        let Some((slot, block, number, before, until)) = self.pi_reverbs.settle else { return };
        if slot != self.active_slot || Instant::now() > until {
            self.pi_reverbs.settle = None;
        } else if self.ir_reverb(block) == Some(before) {
            let [cut, delay, kind, _] = self.v16_extras.fx_ext_p[block];
            self.apply(TonexIntent::SetV16FxExtP { block, params: [cut, delay, kind, number] });
        }
    }

    /// Each frame: the next piece, once the last one has arrived.
    pub(super) fn pump_reverb_upload(&mut self) {
        self.settle_reverb();
        self.hold_nam_pedal_lite();
        let Some(s) = self.pi_reverbs.sending.as_mut() else { return };
        self.ctx.request_repaint_after(Duration::from_millis(5));
        let Some(dev) = self.device.as_mut() else { return };
        if !dev.has_pi_irs() {
            return; // just connected again
        }
        if s.since.is_some_and(|t| t.elapsed() > Duration::from_secs(12)) {
            self.send_reverb_again("the Pi didn't answer");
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
                Err(_) => {} // the connection is gone: `forget_reverbs`
            }
        }
    }

    /// Something went wrong on the way: from the start, three times.
    fn send_reverb_again(&mut self, why: &str) {
        let Some(s) = self.pi_reverbs.sending.as_mut() else { return };
        if s.again < 3 {
            s.again += 1;
            (s.at, s.piece, s.since, s.sent) = (0, 4, None, Instant::now());
        } else {
            let text = format!("\"{}\" is not on the Pi: {why}. Load it again", s.ir.name);
            self.pi_reverbs.sending = None;
            self.reverb_failed(text);
        }
    }
    fn reverb_failed(&mut self, text: String) {
        self.pi_reverbs.failed = Some(text.clone());
        self.error = Some(text);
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
            TonexEvent::PiIrStored { number, result: r @ (1 | 3) } if self.pi_reverbs.sending.as_ref().is_some_and(|s| s.number == number && (r == 3 || s.again == 0)) => {
                self.send_reverb_again("it didn't arrive in one piece");
            }
            TonexEvent::PiIrStored { number, result } => {
                let sent = self.pi_reverbs.sending.take_if(|s| s.number == number && s.at == s.ir.bytes.len());
                match (result, sent) {
                    (0 | 2, Some(s)) => {
                        let keeps = if result == 2 { ". The Pi has no card to keep it on: it is gone after switching off" } else { "" };
                        self.status = Some(format!("Reverb \"{}\" is on the Pi{keeps}", s.ir.name));
                        if s.again > 0 && s.slot == self.active_slot && self.ir_reverb(s.block).is_none() {
                            let (params, [cut, delay, kind, _]) = s.knobs;
                            let model = pod_midi::tonex::fx_encode_model(s.block, FX_REVERB, 0);
                            self.apply(TonexIntent::PlayPiType { block: s.block, model, params, extra: [cut, delay, kind, number] });
                        }
                        if let Some(before) = self.ir_reverb(s.block).filter(|n| s.slot == self.active_slot && *n != number) {
                            self.pi_reverbs.settle = Some((s.slot, s.block, number, before, Instant::now() + Duration::from_secs(2)));
                            self.settle_reverb();
                        }
                    }
                    (0 | 2, None) => self.status = Some("The reverb file is off the Pi".into()),
                    (1, _) => self.reverb_failed("The Pi couldn't store the reverb: there is no room on its card or in its memory".into()),
                    _ => self.reverb_failed("The Pi is busy with another reverb file: try again in a moment".into()),
                }
            }
            _ => {}
        }
    }

    /// The connection is gone, and with it what was on its way.
    pub(super) fn forget_reverbs(&mut self) {
        self.send_reverb_again("the connection broke");
        self.pi_reverbs.list.clear();
        self.pi_reverbs.coming.clear();
    }
}
