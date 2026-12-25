//! This app's section of the Controllers panel's MIDI list (core's `controllers`): which
//! controller's map the panel shows when several are connected, and the MIDI devices on this
//! computer (each can be ignored). Bluetooth has its own section in the panel.
//!
//! It only reads the surface (`ControllersMenu`) and returns intents. Rows wrap and stay within a
//! phone's width.

use crate::intent::Intent;
use crate::midi_surface::ControllersMenu;
use crate::theme;
use eframe::egui::{self, RichText};
use pod_midi::map::Target;
use pod_midi::router::Router;
use pod_midi::tonex as tx;

/// What a footswitch or knob of a controller usually does, in the order players set it up.
fn functions() -> [(&'static str, Vec<(&'static str, Target)>); 2] {
    let block = |block| Target::TonexToggleBlock { block };
    [
        (
            "Footswitches",
            vec![
                ("Next preset", Target::TonexNextPreset),
                ("Previous preset", Target::TonexPreviousPreset),
                ("Bypass", Target::TonexBypass),
                ("Tuner", Target::TonexTuner),
                ("Tap tempo", Target::TonexTapTempo),
                ("Drive on/off", block(tx::FX_DRIVE)),
                ("Modulation on/off", block(tx::FX_MOD)),
                ("Delay on/off", block(tx::FX_DELAY)),
                ("Reverb on/off", block(tx::FX_REVERB)),
                ("Wah / filter on/off", block(tx::FX_FILTER)),
                ("Looper: record / play", Target::TonexLoopTap { index: 0 }),
                ("Looper: stop", Target::TonexLoopStop { index: 0 }),
                ("Riff recorder: record / loop", Target::TonexDiRec),
                ("Riff recorder: play / stop", Target::TonexDiPlay),
            ],
        ),
        (
            "Knobs and expression pedals",
            vec![
                ("Volume", Target::TonexParam { cc: tx::CC_VOLUME }),
                ("Gain", Target::TonexParam { cc: tx::CC_GAIN }),
                ("Bass", Target::TonexParam { cc: tx::CC_BASS }),
                ("Mid", Target::TonexParam { cc: tx::CC_MID }),
                ("Treble", Target::TonexParam { cc: tx::CC_TREBLE }),
                ("Wah / filter position", Target::TonexFxParam { block: tx::FX_FILTER, pidx: 0 }),
                ("Delay mix", Target::TonexFxParam { block: tx::FX_DELAY, pidx: 2 }),
                ("Reverb mix", Target::TonexFxParam { block: tx::FX_REVERB, pidx: 2 }),
            ],
        ),
    ]
}

/// "Footswitch and knobs" of the Pi, which has none of its own: the usual functions, the control of
/// the MIDI controller that runs each, and Learn. `connected`: the controller found, if any.
pub fn footswitch_and_knobs(ui: &mut egui::Ui, connected: Option<&str>, router: &Router, out: &mut Vec<Intent>) {
    let max_w = ui.available_width().min(openrig_core::bluetooth_panel::PANEL_WIDTH);
    ui.label(RichText::new("Footswitch and knobs").size(14.0).strong().color(theme::TEXT));
    let (text, color) = match connected {
        Some(name) => (format!("Controller: {name}. Press Learn, then move the switch or knob it should follow."), theme::OK),
        None => ("No MIDI controller found. Plug one into a USB port of the Pi or of this computer.".to_string(), theme::MUTED),
    };
    ui.add(egui::Label::new(RichText::new(text).size(11.5).color(color)).wrap());
    for (group, rows) in functions() {
        ui.add_space(4.0);
        ui.label(RichText::new(group).size(11.5).strong().color(theme::MUTED));
        for (name, target) in rows {
            let mapped = router.map().mapping_for_target(&target);
            let learning = router.learning() == Some(&target);
            ui.horizontal(|ui| {
                ui.set_max_width(max_w);
                ui.label(RichText::new(name).size(12.0).color(theme::TEXT));
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    if learning {
                        if ui.small_button("Cancel").clicked() {
                            out.push(Intent::MidiCancelLearn);
                        }
                        ui.label(RichText::new("Move it now…").size(11.5).color(theme::WARN));
                        return;
                    }
                    if ui
                        .add_enabled(connected.is_some(), egui::Button::new(RichText::new("Learn").size(11.5)).small())
                        .on_disabled_hover_text("Plug in a MIDI controller first")
                        .clicked()
                    {
                        out.push(Intent::MidiLearn(target.clone()));
                    }
                    if let Some(m) = mapped {
                        if ui.small_button("x").on_hover_text("Remove this mapping").clicked() {
                            out.push(Intent::MidiForget(target.clone()));
                        }
                        ui.label(RichText::new(super::midi_menu::describe(m.control)).size(11.5).color(theme::CYAN));
                    }
                });
            });
        }
    }
    ui.add_space(4.0);
    ui.add(
        egui::Label::new(
            RichText::new("Anything else: right-click a knob, button or preset in the main window. The Pi keeps the mappings and runs them without this computer.")
                .size(10.5)
                .color(theme::MUTED),
        )
        .wrap(),
    );
    ui.separator();
}

/// Draws the section. Returns `true` to close the panel (nothing here does now).
pub fn section(
    ui: &mut egui::Ui,
    menu: &ControllersMenu,
    ble_pedal_port: Option<&(String, String)>,
    out: &mut Vec<Intent>,
) -> bool {
    let max_w = ui.available_width().min(openrig_core::bluetooth_panel::PANEL_WIDTH);
    if !menu.entries.is_empty() {
        ui.label(RichText::new("Map shown (each controller has its own):").size(11.5).color(theme::MUTED));
        for e in &menu.entries {
            let text = RichText::new(format!("{}  ·  {}", e.name, e.detail)).size(12.0);
            let row = egui::Button::new(text).selected(e.selected).min_size(egui::vec2(max_w, 0.0));
            if ui.add(row).clicked() && !e.selected {
                out.push(Intent::MidiShowController(e.shown.clone()));
            }
        }
        ui.add_space(4.0);
    }

    let wired_ports: Vec<openrig_core::midi_ports::WiredPortOption<'_>> = menu
        .ports
        .iter()
        .filter(|p| !p.is_bluetooth)
        .map(|p| openrig_core::midi_ports::WiredPortOption {
            name: &p.name,
            active: p.active,
            ignored: p.ignored,
        })
        .collect();
    if let Some(pick) = openrig_core::midi_ports::show_wired_port_picker(
        ui,
        max_w,
        &wired_ports,
        menu.preferred_wired.as_deref(),
    ) {
        out.push(Intent::MidiSelectWiredPort(pick));
    }

    if !menu.ports.is_empty() || !menu.ignored_unplugged.is_empty() {
        let n_ignored = menu.ports.iter().filter(|p| p.ignored).count() + menu.ignored_unplugged.len();
        ui.horizontal(|ui| {
            ui.set_max_width(max_w);
            ui.label(RichText::new("MIDI devices on this device:").size(11.5).strong().color(theme::MUTED));
            if n_ignored > 0 {
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    if ui
                        .small_button("Allow all")
                        .on_hover_text("Re-enable every ignored MIDI device")
                        .clicked()
                    {
                        out.push(Intent::MidiClearIgnoredPorts);
                    }
                });
            }
        });
        for p in &menu.ports {
            let mut enabled = !p.ignored;
            let (status_txt, status_col) = if p.ignored {
                ("Ignored", theme::MUTED)
            } else if p.active {
                ("Active", theme::OK)
            } else {
                ("", theme::MUTED)
            };
            let label = if p.ignored {
                RichText::new(&p.name).size(12.0).color(theme::MUTED)
            } else {
                RichText::new(&p.name).size(12.0)
            };
            let tip = if p.ignored {
                format!("Ignored: OpenRig leaves {} closed. Check to enable it.", p.name)
            } else {
                format!("Uncheck to ignore {} (remembered across restarts and frees the port for DAWs/other apps)", p.name)
            };
            ui.horizontal(|ui| {
                ui.set_max_width(max_w);
                if ui.checkbox(&mut enabled, label).on_hover_text(tip).changed() {
                    out.push(Intent::MidiSetPortIgnored {
                        port: p.name.clone(),
                        ignored: !enabled,
                    });
                }
                if !status_txt.is_empty() {
                    ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                        ui.label(RichText::new(status_txt).size(10.5).color(status_col));
                    });
                }
            });
        }
        for name in &menu.ignored_unplugged {
            ui.horizontal(|ui| {
                ui.set_max_width(max_w);
                ui.label(RichText::new(format!("{name} (unplugged · ignored)")).size(11.5).color(theme::MUTED));
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    if ui.small_button("x").on_hover_text("Remove from ignored MIDI devices").clicked() {
                        out.push(Intent::MidiSetPortIgnored {
                            port: name.clone(),
                            ignored: false,
                        });
                    }
                });
            });
        }
        ui.add(
            egui::Label::new(
                RichText::new(
                    "Uncheck a device to ignore it across restarts (frees the port for DAWs). Applies to controllers on this computer/device only; controllers plugged into the Pi's USB port are handled by the Pi.",
                )
                .size(10.5)
                .color(theme::MUTED),
            )
            .wrap(),
        );
        ui.add_space(4.0);
    }

    let ble_candidates: Vec<(String, String)> = menu
        .bluetooth
        .map(|bt| {
            bt.state()
                .links
                .iter()
                .filter(|l| l.state == openrig_midi::bluetooth::LinkState::Connected && !l.ports.is_empty())
                .map(|l| (l.id.clone(), l.name.clone()))
                .collect()
        })
        .unwrap_or_default();
    if !ble_candidates.is_empty() || ble_pedal_port.is_some() {
        ui.label(
            RichText::new("Pedal via Bluetooth MIDI Adapter (Beta, e.g. WIDI UHost):")
                .size(11.5)
                .strong()
                .color(theme::MUTED),
        );
        let usb_selected = ble_pedal_port.is_none();
        let usb_btn = egui::Button::new(RichText::new("USB-C (Auto)").size(12.0))
            .selected(usb_selected)
            .min_size(egui::vec2(max_w, 0.0));
        if ui.add(usb_btn).clicked() && !usb_selected {
            out.push(Intent::Tonex(crate::tonex::TonexIntent::SetBlePedalPort(None)));
        }
        for (key, name) in &ble_candidates {
            let selected = ble_pedal_port.is_some_and(|(k, _)| k == key);
            let btn = egui::Button::new(RichText::new(name).size(12.0))
                .selected(selected)
                .min_size(egui::vec2(max_w, 0.0));
            if ui.add(btn).clicked() && !selected {
                out.push(Intent::Tonex(crate::tonex::TonexIntent::SetBlePedalPort(Some((
                    key.clone(),
                    name.clone(),
                )))));
            }
        }
        if let Some((sel_key, sel_name)) = ble_pedal_port {
            if !ble_candidates.iter().any(|(k, _)| k == sel_key) {
                ui.label(
                    RichText::new(format!("{sel_name} (reconnecting...)"))
                        .size(11.5)
                        .color(theme::MUTED),
                );
            }
        }
        ui.add(
            egui::Label::new(
                RichText::new(
                    "Best for live preset & parameter control. Large NAM/IR uploads are slower over Bluetooth; Firmware Backup/Install requires USB-C.",
                )
                .size(10.5)
                .color(theme::MUTED),
            )
            .wrap(),
        );
        ui.add_space(4.0);
    }

    let mut paused = openrig_core::ui_prefs::live_meters_paused(ui.ctx());
    if ui
        .checkbox(&mut paused, "Pause live meters & spectrum (DAW mode)")
        .on_hover_text("Stops continuous 25 Hz Pi meters, EQ spectrum, and keepalive pings so DAWs (e.g. Logic Pro) are not flooded with SysEx. Preset and parameter editing continue normally.")
        .changed()
    {
        out.push(Intent::SetLiveMetersPaused(paused));
    }
    ui.add_space(4.0);

    false
}
