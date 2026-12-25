//! OpenRig on a Raspberry Pi: where it is, and the small window that asks. The rest of the app
//! works as with a pedal ([`crate::window_pedal::Profile::Pi`], `pod_midi::net`).

use eframe::egui::{self, RichText};
use openrig_core::theme;
use pod_midi::net::parse_address;
use std::sync::Mutex;

const FILE: &str = "pi_address.txt";
static OTHER_VERSION: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);
static ADDRESS: Mutex<Option<String>> = Mutex::new(None);

/// `host:port`, once known: from `--pi <address>`, else what was typed last.
pub fn address() -> Option<String> {
    let mut a = ADDRESS.lock().ok()?;
    if a.is_none() {
        let arg = std::env::args().skip_while(|a| a != crate::window_pedal::PI_ARG).nth(1);
        let saved = || pod_store::read_text(&pod_store::data_dir().join(FILE));
        *a = arg.or_else(saved).and_then(|t| parse_address(&t).ok());
    }
    a.clone()
}

/// The Pi answered, but its version and this app's don't go together.
pub(crate) fn other_version() -> bool {
    OTHER_VERSION.load(std::sync::atomic::Ordering::Relaxed)
}

pub(crate) fn set_other_version(other: bool) {
    OTHER_VERSION.store(other, std::sync::atomic::Ordering::Relaxed);
}

pub(crate) fn set_address(a: String) {
    let _ = pod_store::write_atomic(&pod_store::data_dir().join(FILE), a.as_bytes());
    if let Ok(mut cur) = ADDRESS.lock() {
        *cur = Some(a);
    }
}

/// The address as typed, without the usual port.
pub(crate) fn short(a: &str) -> String {
    a.strip_suffix(&format!(":{}", pod_midi::net::PI_PORT)).unwrap_or(a).to_string()
}

#[derive(Default)]
pub struct PiWindow {
    typed: Option<String>,
    error: Option<String>,
}

impl PiWindow {
    /// Shown while the Pi isn't connected. Returns `true` when there is a new address to try.
    pub fn show(&mut self, ctx: &egui::Context, connected: bool, trying: bool) -> bool {
        if connected {
            self.error = None;
            self.typed = None;
            return false;
        }
        let mut go = false;
        if other_version() {
            egui::Window::new("Update your Raspberry Pi")
                .collapsible(true)
                .resizable(false)
                .anchor(egui::Align2::CENTER_BOTTOM, [0.0, -48.0])
                .show(ctx, |ui| {
                    ui.set_max_width(400.0);
                    ui.label("The Pi is there, but it runs another version than this app. Press \"Pi\" at the top and update it. Your presets stay.");
                });
            return false;
        }
        egui::Window::new("Connect to your Raspberry Pi")
            .collapsible(true)
            .resizable(false)
            .anchor(egui::Align2::CENTER_BOTTOM, [0.0, -48.0])
            .show(ctx, |ui| {
                ui.set_max_width(400.0);
                ui.label("Looking for it on your network. If it isn't found, type the address shown on the Pi's screen, after \"OpenRig app\".");
                ui.add_space(4.0);
                ui.horizontal(|ui| {
                    let typed = self.typed.get_or_insert_with(|| address().map(|a| short(&a)).unwrap_or_default());
                    let r = ui.add(egui::TextEdit::singleline(typed).hint_text(RichText::new("for example 192.168.1.20").color(theme::MUTED)).desired_width(220.0));
                    let enter = r.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter));
                    if ui.button("Connect").clicked() || enter {
                        match parse_address(typed) {
                            Ok(a) => {
                                set_address(a);
                                self.error = None;
                                go = true;
                            }
                            Err(e) => self.error = Some(e),
                        }
                    }
                });
                if let Some(e) = &self.error {
                    ui.label(RichText::new(e).color(theme::WARN));
                } else if let Some(a) = address() {
                    let a = short(&a);
                    ui.label(
                        RichText::new(if trying { format!("Looking for the Pi at {a}...") } else { format!("No answer from {a} yet") })
                            .color(theme::MUTED),
                    );
                }
                ui.label(RichText::new("The Pi and this computer must be on the same network.").size(11.0).color(theme::MUTED));
            });
        go
    }
}
