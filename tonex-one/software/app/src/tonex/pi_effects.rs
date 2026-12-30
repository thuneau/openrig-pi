//! Effects the Pi loads while it runs (`pod_midi::pi_fx`): which there are, installing one from a file after asking,
//! and playing it in the block it was loaded for. Installing goes the way of updates, signed by a paired app.
use super::*;
use pod_midi::pi_admin as admin;
use pod_midi::pi_fx::{self, PiFx};
use std::sync::mpsc::{channel, Receiver, TryRecvError};

#[derive(Default)]
pub struct PiEffects {
    pub list: Vec<PiFx>,
    coming: Vec<PiFx>,
    last_dir: Option<String>,
    /// Shown before anything is sent.
    pub ask: Option<Ask>,
    job: Option<(String, Receiver<Result<(), String>>)>,
    /// To play once the Pi lists it: preset, block, number, until when.
    play: Option<(u8, usize, u8, Instant)>,
    pub failed: Option<String>,
    settle: Option<Settle>,
    shows: std::collections::HashMap<usize, (pi_fx::Show, Instant)>,
}
/// The effect just put in a block, for the moments in which an answer still under way from the Pi can bring back what
/// was there before.
struct Settle {
    slot: u8,
    block: usize,
    model: u8,
    params: [u8; 4],
    extra: [u8; 4],
    before: (u8, [u8; 4]),
    until: Instant,
    next: Instant,
}
pub struct Ask {
    pub name: String,
    pub author: String,
    pub about: String,
    /// It takes the place of one with the same name.
    pub again: bool,
    file: Vec<u8>,
    block: usize,
    number: u8,
}

impl PiEffects {
    pub fn get(&self, number: u8) -> Option<&PiFx> {
        self.list.iter().find(|f| f.number == number)
    }
    /// What the effect in `block` shows, while it plays.
    pub fn show(&self, block: usize) -> Option<&pi_fx::Show> {
        self.shows.get(&block).filter(|(_, at)| at.elapsed() < Duration::from_millis(1500)).map(|(s, _)| s)
    }
    /// What is under way, in words.
    pub fn busy(&self) -> Option<&str> {
        self.job.as_ref().map(|j| j.0.as_str())
    }
}

fn loaded_model(block: usize) -> u8 {
    pod_midi::tonex::fx_encode_model(block, FX_DYNEQ, pod_midi::tonex::FXEXT_LOADED)
}

/// `f` in `block`, set as its author meant it.
/// Where the Mix starts: one that shows meters carries all of the sound, another joins the guitar. A
/// block that played another effect keeps its Mix, unless only one of the two has meters.
pub fn first_mix(f: &PiFx, before: Option<(&PiFx, u8)>) -> u8 {
    match before {
        Some((b, mix)) if b.shows.is_empty() == f.shows.is_empty() => mix,
        _ if f.shows.is_empty() => 64,
        _ => 127,
    }
}
pub fn effect_intent(block: usize, f: &PiFx, mix: u8) -> TonexIntent {
    let mut knobs = [0; pi_fx::KNOBS];
    for (v, k) in knobs.iter_mut().zip(&f.knobs) {
        *v = k.start();
    }
    let (params, extra) = pi_fx::to_settings(f.number, mix, knobs);
    TonexIntent::PlayPiType { block, model: loaded_model(block), params, extra }
}

impl TonexManager {
    /// The connected Pi loads effects.
    pub fn has_pi_effects(&self) -> bool {
        self.device.as_ref().is_some_and(TonexMidi::has_pi_effects)
    }

    /// The number of the loaded effect `block` plays.
    pub fn loaded_effect(&self, block: usize) -> Option<u8> {
        let model = self.fx[block].model;
        pi_fx::loaded(fx_effective_block(block, model), pod_midi::tonex::fx_sub_model(block, model), self.v16_extras.fx_ext_p[block])
    }

    /// In v0.22 loaded effects were Stereo Choruses, two at most. A preset from then moves to Extended FX when it is
    /// played, with the same sound; saving keeps that. No undo step: it isn't the user's doing.
    fn move_old_effects(&mut self) {
        for block in 0..FX_NUM_BLOCKS {
            if fx_effective_block(block, self.fx[block].model) != FX_MOD || self.loaded_effect(block).is_none() {
                continue;
            }
            let (params, extra, on) = (self.fx[block].p, self.v16_extras.fx_ext_p[block], self.fx[block].enabled);
            self.apply_intent(TonexIntent::PlayPiType { block, model: loaded_model(block), params, extra });
            if self.fx[block].enabled != on {
                self.apply_intent(TonexIntent::SetFxEnable { block, enabled: on });
            }
            self.status = Some("The loaded effect in this preset moved to Extended FX. It sounds the same; save the preset to keep that".into());
            return; // the next one in a later frame
        }
    }

    pub fn presets_with_effect(&self, number: u8) -> usize {
        self.presets().iter().filter(|p| p.v16_extras.fx_ext_p.iter().any(|e| e[2] == pi_fx::EXTRA_LOADED + number)).count()
    }

    pub(super) fn pick_effect_file(&mut self, block: usize) {
        crate::file_requests::open("Load an effect", "Effect for the Raspberry Pi (.rfx)", &["rfx"])
            .start_dir(self.pi_effects.last_dir.clone())
            .then(move |path| Intent::Tonex(TonexIntent::ReadEffectFile { block, path }));
    }

    pub(super) fn read_effect_file(&mut self, block: usize, path: &Path) {
        let fx = &mut self.pi_effects;
        fx.failed = None;
        fx.last_dir = path.parent().and_then(|p| p.to_str()).map(str::to_string);
        let read = std::fs::read(path).map_err(|e| e.to_string()).and_then(|file| pi_fx::read_file(&file).map(|t| (file, t)));
        match read {
            Err(e) => self.effect_failed(e),
            Ok((file, (name, author, about))) => {
                let same = fx.list.iter().find(|f| f.name == name).map(|f| f.number);
                match same.or_else(|| (1..=pi_fx::COUNT).find(|n| fx.get(*n).is_none())) {
                    Some(number) => fx.ask = Some(Ask { name, author, about, again: same.is_some(), file, block, number }),
                    None => self.effect_failed(format!("The Pi has {} effects, which is all it can keep: remove one first", pi_fx::COUNT)),
                }
            }
        }
    }

    /// The question was answered.
    pub(super) fn install_effect(&mut self, yes: bool) {
        let Some(a) = self.pi_effects.ask.take().filter(|_| yes) else { return };
        self.pi_effects.play = Some((self.active_slot, a.block, a.number, Instant::now() + Duration::from_secs(40)));
        self.effect_job(format!("Installing \"{}\"", a.name), move |host, key| admin::install_effect(host, key, a.number, &a.file, &|_| {}));
    }
    pub(super) fn remove_effect(&mut self, number: u8) {
        self.effect_job("Removing the effect".into(), move |host, key| admin::remove_effect(host, key, number));
    }
    pub(super) fn retry_effect(&mut self, number: u8) {
        self.effect_job("Trying it again".into(), move |host, key| admin::retry_effect(host, key, number));
    }

    /// Called for each effect that starts to play in a block, by whatever way.
    pub(super) fn effect_starts(&mut self, block: usize, model: u8, params: [u8; 4], extra: [u8; 4]) {
        if pi_fx::loaded(fx_effective_block(block, model), pod_midi::tonex::fx_sub_model(block, model), extra).is_none() {
            self.pi_effects.settle = None;
            return;
        }
        let now = Instant::now();
        // The same one again is its second half, after the type.
        let again = self.pi_effects.settle.as_ref().filter(|s| s.block == block && s.extra == extra && s.slot == self.active_slot);
        let before = again.map_or((self.fx[block].model, self.v16_extras.fx_ext_p[block]), |s| s.before);
        self.pi_effects.settle = Some(Settle {
            slot: self.active_slot,
            block,
            model,
            params,
            extra,
            before,
            until: now + Duration::from_secs(5),
            next: now + Duration::from_millis(300),
        });
    }
    /// The user does something else with the block.
    pub(super) fn effect_left(&mut self) {
        self.pi_effects.settle = None;
    }
    /// The number is what matters: the knobs may have been turned since.
    fn settle_effect(&mut self) {
        let Some(s) = &self.pi_effects.settle else { return };
        let (now, is) = (Instant::now(), (self.fx[s.block].model, self.v16_extras.fx_ext_p[s.block]));
        if s.slot != self.active_slot || now > s.until {
            self.pi_effects.settle = None;
        } else if now >= s.next && !self.type_switch_pending() && self.pi_type_wait.is_none() && (is.0 != s.model || is.1[2] != s.extra[2]) {
            // Something else than what was there before, or nothing: the user has chosen that.
            let old = is.1[2] == s.before.1[2] || is.1[2] == 0;
            if (is.0 == s.model || is.0 == s.before.0) && old {
                let (until, before) = (s.until, s.before);
                let intent = TonexIntent::PlayPiType { block: s.block, model: s.model, params: s.params, extra: s.extra };
                self.apply_intent(intent);
                if let Some(s) = &mut self.pi_effects.settle {
                    (s.until, s.before, s.next) = (until, before, now + Duration::from_millis(500));
                }
            } else {
                self.pi_effects.settle = None;
            }
        }
    }

    fn effect_job(&mut self, what: String, job: impl FnOnce(&str, &admin::OwnerKey) -> Result<(), String> + Send + 'static) {
        if self.pi_effects.job.is_some() {
            return;
        }
        self.pi_effects.failed = None;
        let Some(address) = crate::pi_window::address() else { return };
        let host = address.split(':').next().unwrap_or_default().to_string();
        let (tx, rx) = channel();
        let ctx = self.ctx.clone();
        self.pi_effects.job = Some((what, rx));
        std::thread::spawn(move || {
            let run = || {
                let key = crate::pi_menu::owner_key()?;
                if !admin::is_paired(&host, &key)? {
                    return Err("This app isn't paired with the Pi yet. Pair it first, in the Pi window at the top right: effects are programs, so not everyone on your network may install one".into());
                }
                job(&host, &key)
            };
            let _ = tx.send(run());
            ctx.request_repaint();
        });
    }

    fn effect_failed(&mut self, text: String) {
        self.pi_effects.failed = Some(text.clone());
        self.error = Some(text);
        self.pi_effects.play = None;
    }

    /// Each frame.
    pub(super) fn pump_effects(&mut self) {
        if let Some((_, rx)) = &self.pi_effects.job {
            match rx.try_recv() {
                Err(TryRecvError::Empty) => {}
                Ok(Ok(())) => self.pi_effects.job = None,
                Ok(Err(e)) => {
                    self.pi_effects.job = None;
                    self.effect_failed(e);
                }
                Err(TryRecvError::Disconnected) => self.pi_effects.job = None,
            }
        }
        self.settle_effect();
        // Not before the preset is back after a lost connection: it would put the old type there again.
        let settled = self.draft_replayed_slot == Some(self.active_slot) && self.pedal_asked == Some(self.active_slot);
        if settled && self.pi_type_wait.is_none() && !self.type_switch_pending() && self.has_pi_effects() && !self.is_browsing_other_setlist() && self.selected_slot == self.active_slot {
            self.move_old_effects();
        }
        if let Some((slot, block, number, until)) = self.pi_effects.play.filter(|_| settled && self.pi_effects.job.is_none()) {
            if slot != self.active_slot || Instant::now() > until {
                self.pi_effects.play = None;
            } else if let Some(f) = self.pi_effects.get(number).cloned() {
                self.pi_effects.play = None;
                if self.loaded_effect(block) != Some(number) {
                    let before = self.loaded_effect(block).and_then(|n| self.pi_effects.get(n)).map(|b| (b, self.fx[block].p[2]));
                    let mix = first_mix(&f, before);
                    self.apply(effect_intent(block, &f, mix));
                }
                self.status = Some(format!("\"{}\" is on the Pi", f.name));
            }
        }
    }

    pub(super) fn effect_event(&mut self, ev: TonexEvent) {
        let fx = &mut self.pi_effects;
        match ev {
            TonexEvent::PiFx(Some(f)) => {
                if fx.coming.last().is_some_and(|l| l.number >= f.number) {
                    fx.coming.clear(); // it has started again
                }
                fx.coming.push(f);
            }
            TonexEvent::PiFxKnob { number, index, knob } => {
                if let Some(k) = fx.coming.iter_mut().find(|f| f.number == number).and_then(|f| f.knobs.get_mut(index)) {
                    *k = knob;
                }
            }
            TonexEvent::PiFxShow(block, show) => {
                fx.shows.insert(block, (show, Instant::now()));
            }
            TonexEvent::PiFx(None) => fx.list = std::mem::take(&mut fx.coming),
            _ => {}
        }
    }

    pub(super) fn forget_effects(&mut self) {
        self.pi_effects.list.clear();
        self.pi_effects.coming.clear();
        self.pi_effects.shows.clear();
        self.pi_effects.ask = None;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn one_with_meters_starts_alone_and_another_joins() {
        let f = |shows: &[&str]| PiFx { shows: shows.iter().map(|s| s.to_string()).collect(), ..pod_midi::pi_fx::parse_effect(b"\x01\x03\x01A\x01b\x01c").unwrap() };
        let (rotary, phaser) = (f(&["Tubes"]), f(&[]));
        assert_eq!((first_mix(&rotary, None), first_mix(&phaser, None)), (127, 64));
        assert_eq!((first_mix(&rotary, Some((&rotary, 90))), first_mix(&phaser, Some((&phaser, 30)))), (90, 30));
        assert_eq!((first_mix(&rotary, Some((&phaser, 30))), first_mix(&phaser, Some((&rotary, 127)))), (127, 64));
    }
}
