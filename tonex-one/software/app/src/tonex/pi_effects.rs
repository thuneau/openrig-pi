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
    /// What is under way, in words.
    pub fn busy(&self) -> Option<&str> {
        self.job.as_ref().map(|j| j.0.as_str())
    }
}

/// `f` in `block`, set as its author meant it.
pub fn effect_intent(block: usize, f: &PiFx, mix: u8) -> TonexIntent {
    let mut knobs = [0; pi_fx::KNOBS];
    for (v, k) in knobs.iter_mut().zip(&f.knobs) {
        *v = k.start();
    }
    let (params, extra) = pi_fx::to_settings(f.number, mix, knobs);
    TonexIntent::PlayPiType { block, model: pod_midi::tonex::fx_encode_model(block, FX_MOD, 0), params, extra }
}

impl TonexManager {
    /// The connected Pi loads effects.
    pub fn has_pi_effects(&self) -> bool {
        self.device.as_ref().is_some_and(TonexMidi::has_pi_effects)
    }

    /// The number of the loaded effect `block` plays.
    pub fn loaded_effect(&self, block: usize) -> Option<u8> {
        let model = self.fx[block].model;
        (fx_effective_block(block, model) == FX_MOD)
            .then(|| pi_fx::loaded(pod_midi::tonex::fx_sub_model(block, model), self.v16_extras.fx_ext_p[block]))
            .flatten()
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
        // Not before the preset is back after a lost connection: it would put the old type there again.
        let settled = self.draft_replayed_slot == Some(self.active_slot) && self.pedal_asked == Some(self.active_slot);
        if let Some((slot, block, number, until)) = self.pi_effects.play.filter(|_| settled && self.pi_effects.job.is_none()) {
            if slot != self.active_slot || Instant::now() > until {
                self.pi_effects.play = None;
            } else if let Some(f) = self.pi_effects.get(number).cloned() {
                self.pi_effects.play = None;
                if self.loaded_effect(block) != Some(number) {
                    self.apply(effect_intent(block, &f, 64));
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
            TonexEvent::PiFx(None) => fx.list = std::mem::take(&mut fx.coming),
            _ => {}
        }
    }

    pub(super) fn forget_effects(&mut self) {
        self.pi_effects.list.clear();
        self.pi_effects.coming.clear();
        self.pi_effects.ask = None;
    }
}
