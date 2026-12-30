//! The "Raspberry Pi" window: how the Pi is doing, pairing, WiFi, versions and restarts. The work is
//! in `pod_midi::pi_admin`, on a thread of its own: one job at a time, its answers read each frame.

use crate::pi_window::{address, set_address, short};
use eframe::egui::{self, RichText};
use openrig_core::theme;
use pod_midi::net::{discover, PI_PORT};
use pod_midi::pi_admin::{self as admin, OwnerKey, PiAudio, PiStatus, Res};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{channel, Receiver, Sender};
use std::time::{Duration, Instant};

include!(concat!(env!("OUT_DIR"), "/pi_image.rs"));

const KEY_FILE: &str = "pi_owner.key";
static OPEN: AtomicBool = AtomicBool::new(false);
/// Something waits in the window: a newer version, or a trial to keep.
static WAITING: AtomicBool = AtomicBool::new(false);

/// The top bar's button.
pub fn button(ui: &mut egui::Ui) {
    let waiting = WAITING.load(Ordering::Relaxed);
    let r = ui
        .add(egui::Button::new(RichText::new(if waiting { "Pi   " } else { "Pi" }).strong().color(egui::Color32::from_rgb(75, 215, 235))))
        .on_hover_text("The Raspberry Pi: status, WiFi, updates and restart");
    if waiting {
        ui.painter().circle_filled(egui::pos2(r.rect.right() - 10.0, r.rect.center().y), 3.5, theme::WARN);
    }
    if r.clicked() {
        OPEN.store(!OPEN.load(Ordering::Relaxed), Ordering::Relaxed);
    }
}

enum Msg {
    Status(Res<PiStatus>),
    Audio(Res<PiAudio>),
    Paired(Res<bool>),
    Step(String),
    Progress(f32),
    Done(Res<String>),
}

/// What the "monitors down" question is about.
#[derive(Clone)]
enum Risky {
    Update { image: Vec<u8>, version: String },
    Wifi { name: String, password: String, country: String },
    ForgetWifi,
    Restart,
    GoBack,
}

#[derive(Default)]
pub struct PiMenu {
    status: Option<PiStatus>,
    status_error: Option<String>,
    paired: Option<bool>,
    host: String,
    asked: Option<Instant>,
    status_rx: Option<Receiver<Msg>>,
    job_rx: Option<Receiver<Msg>>,
    step: String,
    progress: Option<f32>,
    result: Option<Res<String>>,
    confirm: Option<Risky>,
    code_asked: bool,
    code: String,
    wifi_name: Option<String>,
    wifi_password: String,
    show_password: bool,
    country: Option<String>,
    files: Option<Vec<(String, PathBuf)>>,
    audio: Option<PiAudio>,
    audio_error: Option<String>,
    audio_asked: Option<Instant>,
    audio_rx: Option<Receiver<Msg>>,
    /// Input, outputs and reserve just chosen, until the Pi has them.
    chosen: Option<(u32, u32, u32)>,
    sending: bool,
    levels: Vec<f32>,
}

/// What the maker prints beside the jacks, where it helps: (USB id, about the inputs, about the outputs).
const JACKS: &[(&str, &str, &str)] = &[
    ("2a39:3fb0", "1 and 2 are the XLR mic inputs, 3 and 4 the instrument and line jacks, the rest optical.", "1/2 are the XLR outputs, 3/4 the headphones, the rest optical."),
    ("2708:0006", "1 and 2 are the front inputs, 3 and 4 the EVO's loopback.", "1/2 are the outputs and headphones, 3/4 the EVO's loopback."),
];

/// This app's key, made the first time it is needed.
pub(crate) fn owner_key() -> Res<OwnerKey> {
    let path = pod_store::data_dir().join(KEY_FILE);
    if let Some(k) = std::fs::read(&path).ok().and_then(|b| OwnerKey::from_seed(&b)) {
        return Ok(k);
    }
    let seed = OwnerKey::new_seed();
    pod_store::write_atomic(&path, &seed).map_err(|e| format!("Couldn't save this app's key: {e}"))?;
    OwnerKey::from_seed(&seed).ok_or_else(|| "Couldn't make a key".into())
}

/// After a restart: the Pi, where it was or at a new address, once `good` says so.
fn wait_for(old: &str, tx: &Sender<Msg>, what: &str, good: impl Fn(&PiStatus) -> bool) -> Res<PiStatus> {
    let _ = tx.send(Msg::Step(format!("{what} This takes about half a minute.")));
    std::thread::sleep(Duration::from_secs(4)); // it still answers for a moment
    let end = Instant::now() + Duration::from_secs(100);
    let mut last = None;
    while Instant::now() < end {
        let mut hosts = vec![old.to_string()];
        if let Some(a) = discover(Duration::from_millis(1200)) {
            let h = short(&a);
            if h != old {
                hosts.insert(0, h);
            }
        }
        for h in hosts {
            if let Ok(s) = admin::status(&h) {
                if good(&s) {
                    set_address(format!("{h}:{PI_PORT}"));
                    return Ok(s);
                }
                last = Some(s);
            }
        }
        std::thread::sleep(Duration::from_secs(1));
    }
    Err(match last {
        Some(s) => format!("The Pi came back as v{} on {}, not as expected. Its WiFi says \"{}\".", s.version, net_name(&s), s.wifi),
        None => "The Pi didn't come back. Look at its screen, or switch it off and on.".into(),
    })
}

fn net_name(s: &PiStatus) -> String {
    match s.net.as_str() {
        "wifi" if !s.wifiname.is_empty() => format!("WiFi \"{}\"", s.wifiname),
        "wifi" => "WiFi".into(),
        "cable" => "the network cable".into(),
        _ => "no network".into(),
    }
}

/// Pi versions lying beside this program or in Downloads, newest first.
fn image_files() -> Vec<(String, PathBuf)> {
    let mut dirs: Vec<PathBuf> = std::env::current_exe().ok().and_then(|p| p.parent().map(PathBuf::from)).into_iter().collect();
    if let Some(h) = std::env::var_os("USERPROFILE").or_else(|| std::env::var_os("HOME")) {
        dirs.push(PathBuf::from(h).join("Downloads"));
    }
    let mut v: Vec<(String, PathBuf)> = dirs
        .iter()
        .filter_map(|d| std::fs::read_dir(d).ok())
        .flatten()
        .flatten()
        .map(|e| e.path())
        .filter(|p| {
            let n = p.file_name().map(|n| n.to_string_lossy().to_lowercase()).unwrap_or_default();
            n.starts_with("openrig-pi") && n.ends_with(".img")
        })
        .filter_map(|p| admin::image_version(&std::fs::read(&p).ok()?).ok().map(|v| (v, p)))
        .collect();
    v.sort_by_key(|(v, _)| std::cmp::Reverse(admin::parse_version(v)));
    v.dedup_by(|a, b| a.0 == b.0);
    v
}

/// The version of this window: the one of the Raspberry Pi's image it brings along, which has the project's
/// own numbers. The crate's number is that of the OpenRig app it is made from.
pub fn version() -> &'static str {
    static V: std::sync::OnceLock<String> = std::sync::OnceLock::new();
    V.get_or_init(|| PI_IMAGE.and_then(|i| admin::image_version(i).ok()).unwrap_or_else(|| env!("CARGO_PKG_VERSION").into()))
}

impl PiMenu {
    fn busy(&self) -> bool {
        self.job_rx.is_some()
    }

    fn start(&mut self, ctx: &egui::Context, step: &str, job: impl FnOnce(&str, &Sender<Msg>) -> Res<String> + Send + 'static) {
        let (tx, rx) = channel();
        self.job_rx = Some(rx);
        self.step = step.into();
        self.progress = None;
        self.result = None;
        let (host, ctx) = (self.host.clone(), ctx.clone());
        std::thread::spawn(move || {
            let r = job(&host, &tx);
            let _ = tx.send(Msg::Done(r));
            ctx.request_repaint();
        });
    }

    fn take(&mut self) {
        for rx in [&self.status_rx, &self.job_rx, &self.audio_rx].into_iter().flatten().map(|r| r.try_iter().collect::<Vec<_>>()).collect::<Vec<_>>() {
            for m in rx {
                match m {
                    Msg::Status(Ok(s)) => {
                        self.status = Some(s);
                        self.status_error = None;
                    }
                    Msg::Status(Err(e)) => {
                        self.status_error = Some(e);
                        self.status_rx = None;
                    }
                    Msg::Audio(a) => {
                        self.audio_rx = None;
                        if std::mem::take(&mut self.sending) {
                            self.chosen = None;
                        }
                        match a {
                            Ok(a) => {
                                self.levels.resize(a.peaks.len(), 0.0);
                                for (l, p) in self.levels.iter_mut().zip(&a.peaks) {
                                    // -60 dB to full scale
                                    let now = (20.0 * (*p as f32 / 8_388_607.0).max(1e-6).log10() / 60.0 + 1.0).clamp(0.0, 1.0);
                                    *l = now.max(*l - 0.12);
                                }
                                self.audio = Some(a);
                                self.audio_error = None;
                            }
                            Err(e) => self.audio_error = Some(e),
                        }
                    }
                    Msg::Paired(p) => {
                        if let Ok(p) = p {
                            self.paired = Some(p);
                        }
                        self.status_rx = None;
                    }
                    Msg::Step(s) => {
                        self.step = s;
                        self.progress = None;
                    }
                    Msg::Progress(p) => self.progress = Some(p),
                    Msg::Done(r) => {
                        self.job_rx = None;
                        self.progress = None;
                        self.result = Some(r);
                        self.asked = None; // look again
                        self.paired = None;
                    }
                }
            }
        }
    }

    /// Every two seconds while the window is open, else once per connection.
    fn ask(&mut self, ctx: &egui::Context, connected: bool, open: bool) {
        let host = address().map(|a| a.split(':').next().unwrap_or_default().to_string()).unwrap_or_default();
        if host != self.host {
            self.host = host;
            self.status = None;
            self.audio = None;
            self.paired = None;
            self.asked = None;
        }
        if !connected {
            self.asked = None;
        }
        let due = self.asked.is_none_or(|t| open && t.elapsed() > Duration::from_secs(2));
        if self.host.is_empty() || self.status_rx.is_some() || self.busy() || !due || !(connected || open) {
            return;
        }
        self.asked = Some(Instant::now());
        let (tx, rx) = channel();
        self.status_rx = Some(rx);
        let (host, ctx, ask_paired) = (self.host.clone(), ctx.clone(), self.paired.is_none());
        std::thread::spawn(move || {
            let s = admin::status(&host);
            let can_pair = s.as_ref().is_ok_and(|s| s.at_least((0, 9, 0)));
            let ok = s.is_ok();
            let _ = tx.send(Msg::Status(s));
            if ok {
                let p = if ask_paired && can_pair { owner_key().and_then(|k| admin::is_paired(&host, &k)) } else { Err(String::new()) };
                let _ = tx.send(Msg::Paired(p));
            }
            ctx.request_repaint();
        });
    }

    /// The interface's levels, a few times a second while the window is open; a new choice goes first.
    fn ask_audio(&mut self, ctx: &egui::Context) {
        let due = self.audio_asked.is_none_or(|t| t.elapsed() > Duration::from_millis(300)) || self.chosen.is_some();
        let knows = self.status.as_ref().is_some_and(|s| s.at_least((0, 10, 0)));
        if !due || !knows || self.audio_rx.is_some() || self.busy() {
            return;
        }
        self.audio_asked = Some(Instant::now());
        let (tx, rx) = channel();
        self.audio_rx = Some(rx);
        let choice = self.chosen.zip(self.audio.as_ref().map(|a| a.id.clone()));
        self.sending = choice.is_some();
        let (host, ctx) = (self.host.clone(), ctx.clone());
        std::thread::spawn(move || {
            let set = match choice {
                Some(((input, pairs, reserve), id)) => owner_key().and_then(|k| admin::set_audio(&host, &k, &id, input, pairs, reserve)),
                None => Ok(()),
            };
            let _ = tx.send(Msg::Audio(set.and_then(|()| admin::audio(&host))));
            ctx.request_repaint();
        });
    }

    fn audio_section(&mut self, ctx: &egui::Context, ui: &mut egui::Ui) {
        ui.label(RichText::new("Audio interface").strong());
        if let Some(e) = &self.audio_error {
            ui.label(RichText::new(e).color(theme::ERR));
        }
        let Some(a) = self.audio.clone() else {
            ui.label(RichText::new("Asking the Pi...").color(theme::MUTED));
            return;
        };
        match a.state.as_str() {
            "playing" => {
                ui.label(format!("{} · {} in, {} out, {} bit, 48 kHz", a.name, a.ins, a.outs, a.inbits));
                let (mut input, mut pairs, mut reserve) = self.chosen.unwrap_or((a.input, a.pairs, a.reserve));
                let before = (input, pairs, reserve);
                let jacks = JACKS.iter().find(|j| j.0 == a.id);
                ui.add_enabled_ui(self.paired == Some(true), |ui| {
                    ui.label("Guitar input");
                    ui.scope(|ui| {
                        ui.spacing_mut().button_padding.x = 2.0;
                        egui::Grid::new("pi_inputs").spacing([8.0, 4.0]).show(ui, |ui| {
                            for n in 1..=a.ins {
                                ui.vertical(|ui| {
                                    ui.spacing_mut().item_spacing.y = 2.0;
                                    if ui.add_sized([36.0, 20.0], egui::SelectableLabel::new(input == n, n.to_string())).clicked() {
                                        input = n;
                                    }
                                    let (r, _) = ui.allocate_exact_size(egui::vec2(36.0, 5.0), egui::Sense::hover());
                                    let l = self.levels.get(n as usize - 1).copied().unwrap_or(0.0);
                                    ui.painter().rect_filled(r, 2.0, egui::Color32::from_gray(60));
                                    let color = if l > 0.99 { theme::ERR } else { theme::OK };
                                    ui.painter().rect_filled(egui::Rect::from_min_size(r.min, egui::vec2(r.width() * l, r.height())), 2.0, color);
                                });
                                if n % 8 == 0 {
                                    ui.end_row();
                                }
                            }
                        });
                    });
                    ui.label(RichText::new(format!("Play, and see which bar moves. {}", jacks.map_or("", |j| j.1))).size(11.0).color(theme::MUTED));
                    ui.horizontal_wrapped(|ui| {
                        ui.label("Play on outputs");
                        for p in 0..(a.outs / 2).min(16) {
                            let bit = 1u32 << p;
                            if ui.selectable_label(pairs & bit != 0, format!("{}/{}", 2 * p + 1, 2 * p + 2)).clicked() && pairs ^ bit != 0 {
                                pairs ^= bit;
                            }
                        }
                    });
                    if let Some(j) = jacks {
                        ui.label(RichText::new(j.2).size(11.0).color(theme::MUTED));
                    }
                    if a.reserve > 0 {
                        ui.horizontal(|ui| {
                            ui.label("Latency");
                            for (n, name) in [(144, "144 samples"), (96, "96"), (64, "64")] {
                                let fits = n == 144 || a.slow == 0;
                                if ui.add_enabled(fits, egui::SelectableLabel::new(reserve == n, name)).clicked() {
                                    reserve = n;
                                }
                            }
                        });
                        // Two packets on their way out and one in, of 6 samples each (48 on slow USB).
                        let whole = reserve + if a.slow == 0 { 18 } else { 144 };
                        let about = format!("About {:.1} ms inside the Pi, plus the interface's own converters. ", whole as f32 / 48.0);
                        let hint = if a.slow != 0 {
                            "This interface's USB is too slow for less."
                        } else if reserve == 144 {
                            "144 is the safe choice."
                        } else {
                            "If gaps in the sound count up, go back one step."
                        };
                        ui.label(RichText::new(about + hint).size(11.0).color(theme::MUTED));
                    }
                });
                if (input, pairs, reserve) != before {
                    self.chosen = Some((input, pairs, reserve));
                }
            }
            "driver-mode" => {
                ui.label(RichText::new(format!("{} is plugged in, but it isn't in class compliant mode.", a.name)).color(theme::WARN));
                if a.id.starts_with("2a39:") {
                    ui.label("Unplug it, hold SELECT and DIM, and plug it in again. Its meters show CC.");
                } else {
                    ui.label("If it has a class compliant (driverless, iPad) mode, switch that on and plug it in again.");
                }
            }
            "unsupported" => {
                ui.label(RichText::new(format!("{} is plugged in, but it can't play on the Pi yet.", a.name)).color(theme::WARN));
                ui.label("It needs inputs and outputs at 48 kHz.");
            }
            _ => {
                ui.label(RichText::new("No interface found. Plug a class compliant USB audio interface into the Pi.").color(theme::WARN));
            }
        }
        if ui.small_button("Copy details").on_hover_text("What the interface says about itself, for a problem report").clicked() {
            let host = self.host.clone();
            let ctx = ctx.clone();
            let head = format!("{:?}\n{:?}\n", self.status, a);
            std::thread::spawn(move || ctx.copy_text(head + &admin::usb_details(&host).unwrap_or_else(|e| e)));
        }
    }

    fn run(&mut self, ctx: &egui::Context, what: Risky) {
        let c = ctx.clone();
        match what {
            Risky::Update { image, version } => self.start(ctx, &format!("Sending v{version}..."), move |host, tx| {
                let key = owner_key()?;
                admin::update(host, &key, &image, &|p| {
                    let _ = tx.send(Msg::Progress(p.min(1.0)));
                    c.request_repaint();
                })?;
                wait_for(host, tx, "The Pi is restarting.", |s| s.version == version && s.trial == 1 && s.staged == 0)?;
                Ok(format!("The Pi runs v{version} on trial. If all is well, choose \"Keep this version\"."))
            }),
            Risky::Wifi { name, password, country } => self.start(ctx, "Saving the WiFi settings...", move |host, tx| {
                let key = owner_key()?;
                admin::set_wifi(host, &key, &name, &password, &country)?;
                admin::restart(host, &key)?;
                wait_for(host, tx, "The Pi is restarting to join your WiFi.", |s| s.net == "wifi")
                    .map_err(|e| format!("{e} Check the name and password."))?;
                Ok("The Pi is on WiFi. You can unplug its network cable.".into())
            }),
            Risky::ForgetWifi => self.start(ctx, "Forgetting the WiFi...", move |host, tx| {
                let key = owner_key()?;
                admin::forget_wifi(host, &key)?;
                admin::restart(host, &key)?;
                wait_for(host, tx, "The Pi is restarting.", |s| s.net == "cable")?;
                Ok("The Pi uses the network cable again.".into())
            }),
            Risky::Restart => self.start(ctx, "Restarting...", move |host, tx| {
                admin::restart(host, &owner_key()?)?;
                wait_for(host, tx, "The Pi is restarting.", |_| true)?;
                Ok("The Pi is back.".into())
            }),
            Risky::GoBack => self.start(ctx, "Going back...", move |host, tx| {
                admin::rollback(host, &owner_key()?)?;
                let s = wait_for(host, tx, "The Pi is restarting with its installed version.", |s| s.trial == 0)?;
                Ok(format!("The Pi runs its installed version, v{}.", s.version))
            }),
        }
    }

    pub fn show(&mut self, ctx: &egui::Context, connected: bool) {
        self.take();
        let mut open = OPEN.load(Ordering::Relaxed);
        self.ask(ctx, connected, open);
        let running = self.status.as_ref().and_then(|s| admin::parse_version(&s.version));
        let brings = PI_IMAGE.and_then(|i| admin::image_version(i).ok());
        let newer = brings.as_deref().and_then(admin::parse_version).zip(running).is_some_and(|(a, b)| a > b);
        WAITING.store(newer || self.status.as_ref().is_some_and(|s| s.trial == 1), Ordering::Relaxed);
        if !open {
            self.files = None;
            if self.busy() {
                ctx.request_repaint_after(Duration::from_millis(300));
            }
            return;
        }
        ctx.request_repaint_after(Duration::from_millis(100));
        self.ask_audio(ctx);
        egui::Window::new("Raspberry Pi").open(&mut open).collapsible(false).resizable(false).default_width(440.0).show(ctx, |ui| {
            let room = (ctx.screen_rect().height() - 130.0).max(200.0);
            egui::ScrollArea::vertical().max_height(room).min_scrolled_height(room).show(ui, |ui| {
            ui.set_max_width(440.0);
            self.status_section(ui);
            if self.busy() {
                ui.separator();
                ui.horizontal(|ui| {
                    ui.spinner();
                    ui.label(&self.step);
                });
                if let Some(p) = self.progress {
                    ui.add(egui::ProgressBar::new(p).show_percentage());
                }
                ui.label(RichText::new("Keep the Pi switched on.").color(theme::MUTED));
                return;
            }
            if let Some(r) = &self.result {
                ui.separator();
                match r {
                    Ok(s) => ui.label(RichText::new(s).color(theme::OK)),
                    Err(e) => ui.label(RichText::new(e).color(theme::ERR)),
                };
            }
            if let Some(what) = self.confirm.clone() {
                ui.separator();
                ui.label(RichText::new("Turn the monitors down and take headphones off.").strong().color(theme::WARN));
                ui.label("The Pi restarts now, and the sound stops for about half a minute.");
                ui.horizontal(|ui| {
                    if ui.button("Restart the Pi").clicked() {
                        self.confirm = None;
                        self.run(ctx, what);
                    }
                    if ui.button("Cancel").clicked() {
                        self.confirm = None;
                    }
                });
                return;
            }
            let Some(status) = self.status.clone() else { return };
            if !status.at_least((0, 9, 0)) {
                ui.separator();
                ui.label("WiFi, updates and restart from here need v0.9.0 or later on the Pi.");
                return;
            }
            if status.cores > 0 {
                self.cores_section(ctx, ui, &status);
            }
            if status.at_least((0, 10, 0)) {
                ui.separator();
                self.audio_section(ctx, ui);
            }
            ui.separator();
            match self.paired {
                Some(true) => {
                    self.version_section(ctx, ui, &status, brings.as_deref(), newer);
                    ui.separator();
                    self.wifi_section(ui, &status);
                    ui.separator();
                    if ui.button("Restart the Pi...").clicked() {
                        self.confirm = Some(Risky::Restart);
                    }
                }
                Some(false) => self.pair_section(ctx, ui),
                None => {
                    ui.label(RichText::new("Asking the Pi...").color(theme::MUTED));
                }
            }
            });
        });
        OPEN.store(open, Ordering::Relaxed);
    }

    fn cores_section(&mut self, ctx: &egui::Context, ui: &mut egui::Ui, s: &PiStatus) {
        ui.add_enabled_ui(self.paired == Some(true), |ui| {
            ui.horizontal(|ui| {
                ui.label("Cores for captures");
                let mut want = None;
                for (n, name) in [(1, "One"), (2, "Two")] {
                    if ui.selectable_label(s.cores == n, name).clicked() {
                        want = Some(n);
                    }
                }
                if ui.small_button("Restart numbers").on_hover_text("Measure the slowest block again from now").clicked() {
                    want = Some(s.cores);
                }
                if let Some(n) = want {
                    self.start(ctx, "Setting...", move |host, _| admin::set_cores(host, &owner_key()?, n).map(|()| "Done. The numbers start again.".into()));
                }
            });
        });
        let now = match (s.cores, s.shared) {
            (2, 1) => "This preset uses both: its two captures play side by side (Split A/B).",
            (2, _) => "Only captures side by side (Split A/B) are shared. This preset is fastest on one core.",
            _ => "Everything plays on one core.",
        };
        ui.label(RichText::new(now).size(11.0).color(theme::MUTED));
    }

    fn status_section(&mut self, ui: &mut egui::Ui) {
        let Some(s) = &self.status else {
            ui.label(self.status_error.clone().unwrap_or_else(|| "Looking for the Pi...".into()));
            return;
        };
        ui.horizontal(|ui| {
            ui.label(RichText::new(format!("v{}", s.version)).strong());
            ui.label(if s.trial == 1 { "on trial" } else { "installed" });
            let on = if s.net.is_empty() { String::new() } else { format!("on {} ", net_name(s)) };
            ui.label(RichText::new(format!("· {on}at {}", self.host)).color(theme::MUTED));
        });
        let faults = s.underruns + s.dropped;
        egui::Grid::new("pi_numbers").num_columns(4).spacing([14.0, 4.0]).show(ui, |ui| {
            ui.label("Audio load");
            ui.label(format!("{:.1}%", s.load as f32 / 10.0));
            ui.label("Gaps in the sound").on_hover_text("Moments with nothing to play. Choose a bigger reserve if there are any");
            ui.label(RichText::new(faults.to_string()).color(if faults > 0 { theme::ERR } else { theme::OK }));
            ui.end_row();
            ui.label("Slowest block");
            ui.label(format!("{} us of {}", s.max, if s.block > 0 { s.block } else { 1000 }));
            ui.label("Late blocks").on_hover_text("Took longer than their time. The reserve covers them: you hear nothing unless there is a gap too");
            ui.label(s.late.to_string());
            ui.end_row();
            ui.label("Between blocks");
            ui.label(format!("{} us", s.between));
            ui.label("Temperature");
            ui.label(format!("{} C at {} MHz", s.celsius, s.mhz));
            ui.end_row();
            ui.label("Presets");
            ui.label(if s.store.is_empty() { "?" } else { &s.store });
            ui.end_row();
        });
        if let Some(e) = &self.status_error {
            ui.label(RichText::new(e).color(theme::WARN));
        }
    }

    fn pair_section(&mut self, ctx: &egui::Context, ui: &mut egui::Ui) {
        ui.label(RichText::new("Pair this computer").strong());
        ui.label("The choice of inputs, WiFi, updates and restart need this once, so that nobody else on your network can change your Pi. The code shows on the Pi's own screen for two minutes.");
        if ui.button(if self.code_asked { "Show a new code" } else { "Show the code" }).clicked() {
            self.code_asked = true;
            self.code.clear();
            self.start(ctx, "Asking for a code...", |host, _| admin::show_code(host).map(|()| "The code is on the last line of the Pi's screen.".into()));
        }
        if self.code_asked {
            ui.horizontal(|ui| {
                let r = ui.add(egui::TextEdit::singleline(&mut self.code).hint_text("6 digits").desired_width(90.0));
                let enter = r.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter));
                if ui.button("Pair").clicked() || enter {
                    let code = std::mem::take(&mut self.code);
                    self.code_asked = false;
                    self.start(ctx, "Pairing...", move |host, _| admin::pair(host, &owner_key()?, &code).map(|()| "Paired. This computer can now look after the Pi.".into()));
                }
            });
        }
    }

    fn version_section(&mut self, ctx: &egui::Context, ui: &mut egui::Ui, s: &PiStatus, brings: Option<&str>, newer: bool) {
        ui.label(RichText::new("Version").strong());
        if s.trial == 1 {
            ui.label(format!("v{} is on trial: switching the Pi off goes back to the installed version.", s.version));
            ui.horizontal(|ui| {
                if ui.button("Keep this version").on_hover_text("The Pi then always starts with it. The one before stays on the card.").clicked() {
                    self.start(ctx, "Installing this version...", |host, _| {
                        admin::keep(host, &owner_key()?).map(|()| "Done. The Pi now always starts with this version.".into())
                    });
                }
                if ui.button("Go back...").on_hover_text("Restarts with the installed version").clicked() {
                    self.confirm = Some(Risky::GoBack);
                }
            });
        }
        let mut offered = Vec::new();
        if let (Some(v), Some(image)) = (brings, PI_IMAGE) {
            if newer {
                if ui.button(format!("Update to v{v}...")).on_hover_text("The version this app brings along").clicked() {
                    self.confirm = Some(Risky::Update { image: image.to_vec(), version: v.into() });
                }
                offered.push(v.to_string());
            } else {
                ui.label(RichText::new(format!("This app brings v{v}: nothing newer to install.")).color(theme::MUTED));
            }
        }
        let files = self.files.get_or_insert_with(image_files).clone();
        for (v, path) in files.iter().filter(|(v, _)| *v != s.version && !offered.contains(v)) {
            let hover = path.display().to_string();
            if ui.button(format!("Install v{v} from a file...")).on_hover_text(hover).clicked() {
                match std::fs::read(path).map_err(|e| e.to_string()).and_then(|i| admin::image_version(&i).map(|v| (i, v))) {
                    Ok((image, version)) => self.confirm = Some(Risky::Update { image, version }),
                    Err(e) => self.result = Some(Err(e)),
                }
            }
        }
    }

    fn wifi_section(&mut self, ui: &mut egui::Ui, s: &PiStatus) {
        ui.label(RichText::new("WiFi").strong());
        if !s.wifiname.is_empty() {
            ui.label(format!("Saved: \"{}\" ({})", s.wifiname, s.wifi));
        }
        let name = self.wifi_name.get_or_insert_with(|| s.wifiname.clone());
        let country = self.country.get_or_insert_with(|| "US".into());
        egui::Grid::new("pi_wifi").num_columns(2).spacing([10.0, 6.0]).show(ui, |ui| {
            ui.label("Network name");
            ui.add(egui::TextEdit::singleline(name).desired_width(220.0));
            ui.end_row();
            ui.label("Password");
            ui.horizontal(|ui| {
                ui.add(egui::TextEdit::singleline(&mut self.wifi_password).password(!self.show_password).desired_width(220.0));
                ui.checkbox(&mut self.show_password, "Show");
            });
            ui.end_row();
            ui.label("Country");
            ui.add(egui::TextEdit::singleline(country).desired_width(40.0).char_limit(2));
            ui.end_row();
        });
        ui.label(RichText::new("The password isn't saved. The Pi gets a key made from it.").size(11.0).color(theme::MUTED));
        let (name, country) = (name.clone(), country.to_uppercase());
        ui.horizontal(|ui| {
            if ui.add_enabled(!name.is_empty() && !self.wifi_password.is_empty(), egui::Button::new("Save and join...")).clicked() {
                match admin::wifi_settings(&name, &self.wifi_password, &country) {
                    Ok(_) => self.confirm = Some(Risky::Wifi { name, password: std::mem::take(&mut self.wifi_password), country }),
                    Err(e) => self.result = Some(Err(e)),
                }
            }
            if !s.wifiname.is_empty() && ui.button("Forget WiFi...").on_hover_text("The Pi then needs its network cable").clicked() {
                self.confirm = Some(Risky::ForgetWifi);
            }
        });
    }
}
