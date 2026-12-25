//! Stage View Tuner panel: full-width/height responsive pitch strip or large live meter,
//! with 60 Hz interpolated needle, label/value visibility, and green/red Mute: ON/OFF toggle.

use super::layout::StageMetrics;
use crate::intent::Intent;
use crate::theme;
use crate::tonex::{TonexIntent, TonexManager};
use crate::views::tonex::midi_note_label;
use eframe::egui::{self, pos2, vec2, Color32, CornerRadius, RichText, Sense, Stroke};
use pod_midi::tonex::{CC_TUNER, CC_TUNER_MUTE};
use std::time::Duration;

const TUNER_COL: Color32 = Color32::from_rgb(65, 225, 235);

#[derive(Clone, Copy)]
struct TunerAnim {
    note: u8,
    locked: bool,
    cents: f32,
}

fn smoothed_cents(ctx: &egui::Context, active: bool, locked: bool, note: u8, target: i8) -> f32 {
    let id = egui::Id::new("stage_tuner_anim_state");
    if !(active && locked) {
        ctx.data_mut(|d| {
            d.insert_temp(
                id,
                TunerAnim {
                    note,
                    locked: false,
                    cents: 0.0,
                },
            );
        });
        return 0.0;
    }
    let target_f = target as f32;
    let prev: Option<TunerAnim> = ctx.data(|d| d.get_temp(id));
    let dt = ctx.input(|i| i.unstable_dt).clamp(0.001, 0.05);
    let disp = match prev {
        Some(p) if p.locked && p.note == note => {
            let alpha = 1.0 - (-dt * 28.0).exp();
            p.cents + (target_f - p.cents) * alpha
        }
        _ => target_f,
    };
    ctx.data_mut(|d| {
        d.insert_temp(
            id,
            TunerAnim {
                note,
                locked: true,
                cents: disp,
            },
        );
    });
    ctx.request_repaint_after(Duration::from_millis(16));
    disp
}

#[allow(clippy::too_many_arguments)]
pub fn show_tuner_panel(
    ui: &mut egui::Ui,
    tonex: &TonexManager,
    w: f32,
    h: f32,
    show_label: bool,
    show_value: bool,
    fill_tile: bool,
    content_scale: f32,
    m: StageMetrics,
    out: &mut Vec<Intent>,
) {
    let sc = if content_scale.is_finite() {
        content_scale.clamp(0.5, 2.5)
    } else {
        1.0
    };
    let connected = tonex.is_connected();
    let active = tonex.tuner_active && connected;
    let locked = active && tonex.tuner_locked;
    let cents = tonex.tuner_cents;
    let disp_cents = smoothed_cents(ui.ctx(), active, locked, tonex.tuner_note, cents);
    let in_tune = locked && cents.abs() <= 4;
    let col = if in_tune {
        theme::OK
    } else if !active || !locked {
        theme::MUTED
    } else if cents.abs() <= 15 {
        theme::WARN
    } else {
        theme::ERR
    };
    let note = if locked { midi_note_label(tonex.tuner_note) } else { "--".into() };
    let note_col = if locked { col } else { theme::MUTED };
    let toggle_lbl = if active { "Tuner: ON (T)" } else { "Tuner: OFF (T)" };
    let mute_lbl = if tonex.tuner_mute { "Mute: ON" } else { "Mute: OFF" };

    let mut draw_tuner_buttons = |ui: &mut egui::Ui| {
        let mut tun_btn = egui::Button::new(
            RichText::new(toggle_lbl)
                .size(11.5)
                .strong()
                .color(if active && connected {
                    TUNER_COL
                } else if connected {
                    theme::TEXT
                } else {
                    theme::MUTED
                }),
        );
        if active && connected {
            tun_btn = tun_btn
                .fill(TUNER_COL.gamma_multiply(0.18))
                .stroke(Stroke::new(1.0_f32, TUNER_COL.gamma_multiply(0.75)));
        }
        let interactive = ui.is_enabled() && !super::layout::edit_layout_mode(ui.ctx());
        let tun_resp = ui
            .add_enabled(connected && interactive, tun_btn)
            .on_hover_text("Toggle onboard Pi tuner (T)");
        if connected && interactive {
            crate::views::midi_menu::attach_with_published(&tun_resp, pod_midi::map::Target::TonexTuner, out, |_, _| {});
        }
        if tun_resp.clicked() {
            out.push(Intent::Tonex(TonexIntent::SetCc {
                cc: CC_TUNER,
                value: if active { 0 } else { 127 },
            }));
        }
        let mute_col = if tonex.tuner_mute { theme::OK } else { theme::ERR };
        let mut mute_btn = egui::Button::new(
            RichText::new(mute_lbl)
                .size(11.5)
                .strong()
                .color(if connected { mute_col } else { theme::MUTED }),
        );
        if connected {
            mute_btn = mute_btn
                .fill(mute_col.gamma_multiply(0.18))
                .stroke(Stroke::new(1.0_f32, mute_col.gamma_multiply(0.75)));
        }
        if ui
            .add_enabled(connected && interactive, mute_btn)
            .on_hover_text(
                "Toggle tuner mute: ON mutes guitar output while tuning, OFF keeps output live while tuning",
            )
            .clicked()
        {
            out.push(Intent::Tonex(TonexIntent::SetCc {
                cc: CC_TUNER_MUTE,
                value: if tonex.tuner_mute { 0 } else { 127 },
            }));
        }
    };

    if h >= 130.0 {
        ui.vertical_centered(|ui| {
            let hdr_sz = (15.0 * sc).clamp(11.0, 26.0);
            ui.horizontal(|ui| {
                if show_label {
                    let hdr = if !active {
                        "TUNER"
                    } else if tonex.tuner_mute {
                        "TUNER (MUTED)"
                    } else {
                        "TUNER (LIVE)"
                    };
                    ui.label(RichText::new(hdr).size(hdr_sz).strong().color(TUNER_COL));
                }
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    ui.add_space(4.0);
                    draw_tuner_buttons(ui);
                });
            });
            let note_base = if fill_tile {
                (h * 0.42).min(w * 0.35).clamp(28.0, 148.0)
            } else {
                44.0
            };
            let note_sz = (note_base * sc).clamp(20.0, (h * 0.56).max(24.0));
            ui.label(RichText::new(&note).size(note_sz).strong().monospace().color(note_col));

            let meter_w = (w - 24.0).clamp(90.0, w.max(90.0));
            let meter_base = if fill_tile {
                (h * 0.16).clamp(16.0, 48.0)
            } else if m.compact {
                22.0
            } else {
                28.0
            };
            let meter_h = (meter_base * sc).clamp(12.0, (h * 0.34).max(16.0));
            paint_cents_meter(ui, meter_w, meter_h, locked, disp_cents, col, None);

            if show_value {
                if let Some(txt) = status_text(active, locked, in_tune, cents, connected, w < 380.0) {
                    let txt_base = if fill_tile {
                        (h * 0.10).clamp(12.0, 24.0)
                    } else {
                        16.0
                    };
                    let txt_sz = (txt_base * sc).clamp(10.0, 32.0);
                    ui.label(RichText::new(txt).size(txt_sz).monospace().color(col));
                }
            }
        });
        return;
    }

    // Horizontal strip layout
    let dense = m.compact || m.short;
    let hdr = if !connected {
        "TUNER"
    } else if active && !tonex.tuner_mute {
        "TUNER (LIVE)"
    } else if active {
        "TUNER (MUTE)"
    } else {
        "TUNER"
    };
    let hdr_col = if active { TUNER_COL } else { theme::MUTED };
    let meter_base = if fill_tile {
        (h * 0.46).clamp(16.0, 38.0)
    } else if dense {
        18.0
    } else {
        22.0
    };
    let meter_h = (meter_base * sc).clamp(12.0, (h * 0.72).max(16.0));
    let note_base = if fill_tile {
        (h * 0.42).clamp(16.0, 36.0)
    } else if dense {
        17.0
    } else {
        24.0
    };
    let note_sz = (note_base * sc).clamp(12.0, (h * 0.75).max(16.0));
    let txt = status_text(active, locked, in_tune, cents, connected, w < 540.0);
    let strip_font = ((if dense { 11.5 } else { 13.0 }) * sc).clamp(9.5, 24.0);

    let note_slot_w = ui
        .painter()
        .layout_no_wrap("C#-1".to_owned(), egui::FontId::monospace(note_sz), note_col)
        .size()
        .x
        + 6.0;
    let draw_note_slot = |ui: &mut egui::Ui| {
        let g = ui
            .painter()
            .layout_no_wrap(note.clone(), egui::FontId::monospace(note_sz), note_col);
        let (nr, _) = ui.allocate_exact_size(vec2(note_slot_w, note_sz.max(20.0)), Sense::hover());
        let pos = pos2(nr.center().x - g.size().x * 0.5, nr.center().y - g.size().y * 0.5);
        super::bold_galley(ui.painter(), pos, &g, note_col);
    };

    if w < 440.0 {
        ui.horizontal_wrapped(|ui| {
            ui.spacing_mut().item_spacing = vec2(6.0, 4.0);
            if show_label {
                ui.label(RichText::new(hdr).size(strip_font.min(18.0)).strong().color(hdr_col));
            }
            draw_note_slot(ui);
            let meter_w = (w - 130.0).clamp(52.0, (w - 20.0).max(52.0));
            paint_cents_meter(ui, meter_w, meter_h.min(28.0), locked, disp_cents, col, None);
            if show_value {
                if let Some(txt) = &txt {
                    ui.label(RichText::new(txt).size(strip_font.min(18.0)).monospace().color(col));
                }
            }
            draw_tuner_buttons(ui);
        });
        return;
    }

    // Full-width horizontal strip: meter stretches dynamically across the full remaining width!
    ui.horizontal(|ui| {
        let gap_x = if dense { 8.0 } else { 12.0 };
        ui.spacing_mut().item_spacing.x = gap_x;
        if show_label {
            let hdr_slot_w = ["TUNER (LIVE)", "TUNER (MUTE)"]
                .into_iter()
                .map(|s| {
                    ui.painter()
                        .layout_no_wrap(s.to_owned(), egui::FontId::proportional(strip_font), hdr_col)
                        .size()
                        .x
                })
                .fold(0.0_f32, f32::max);
            let hg = ui
                .painter()
                .layout_no_wrap(hdr.to_owned(), egui::FontId::proportional(strip_font), hdr_col);
            let (hr, _) = ui.allocate_exact_size(vec2(hdr_slot_w, strip_font.max(16.0)), Sense::hover());
            let pos = pos2(hr.left(), hr.center().y - hg.size().y * 0.5);
            super::bold_galley(ui.painter(), pos, &hg, hdr_col);
        }
        draw_note_slot(ui);

        let pad_x = ui.spacing().button_padding.x * 2.0 + 8.0;
        let toggle_w = ui
            .painter()
            .layout_no_wrap("Tuner: OFF (T)".to_owned(), egui::FontId::proportional(11.5), theme::TEXT)
            .size()
            .x
            + pad_x;
        let mute_w = ui
            .painter()
            .layout_no_wrap("Mute: OFF".to_owned(), egui::FontId::proportional(11.5), theme::TEXT)
            .size()
            .x
            + pad_x;
        let right_pad = 6.0;
        let btns_w = toggle_w + mute_w + 6.0 + right_pad;
        let meter_w = (ui.available_width() - btns_w - gap_x).max(60.0);
        let overlay = if show_value { txt.as_deref() } else { None };
        paint_cents_meter(ui, meter_w, meter_h, locked, disp_cents, col, overlay);

        ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
            ui.spacing_mut().item_spacing.x = 6.0;
            ui.add_space(right_pad);
            draw_tuner_buttons(ui);
        });
    });
}

fn status_text(
    active: bool,
    locked: bool,
    in_tune: bool,
    cents: i8,
    connected: bool,
    short: bool,
) -> Option<String> {
    if !connected {
        Some(if short {
            "Offline".into()
        } else {
            "Connect Pi to tune".into()
        })
    } else if !active || !locked {
        None
    } else if in_tune {
        Some(format!("{cents:+}c IN TUNE"))
    } else if cents < 0 {
        Some(format!("{cents:+}c FLAT"))
    } else {
        Some(format!("{cents:+}c SHARP"))
    }
}

fn paint_cents_meter(
    ui: &mut egui::Ui,
    w: f32,
    h: f32,
    locked: bool,
    cents: f32,
    col: Color32,
    overlay_txt: Option<&str>,
) {
    let (rect, _) = ui.allocate_exact_size(vec2(w, h), Sense::hover());
    let p = ui.painter();
    p.rect_filled(rect, CornerRadius::same(6), Color32::from_rgb(20, 22, 28));
    p.rect_stroke(
        rect,
        CornerRadius::same(6),
        Stroke::new(1.0_f32, Color32::from_rgb(40, 44, 54)),
        egui::StrokeKind::Inside,
    );
    let cx = rect.center().x;
    p.line_segment(
        [pos2(cx, rect.top() + 2.0), pos2(cx, rect.bottom() - 2.0)],
        Stroke::new(2.5_f32, theme::OK),
    );
    if locked {
        let frac = (cents / 50.0).clamp(-1.0, 1.0);
        let r = (h * 0.36).clamp(5.0, 16.0);
        p.circle_filled(pos2(cx + frac * (rect.width() * 0.46), rect.center().y), r, col);
    }
    if let Some(txt) = overlay_txt {
        if rect.width() >= 140.0 {
            let pad_x = 6.0;
            let g = p.layout_no_wrap(
                txt.to_owned(),
                egui::FontId::monospace((h * 0.48).clamp(10.5, 16.0)),
                col,
            );
            let box_w = g.size().x + pad_x * 2.0;
            let box_h = (g.size().y + 2.0).min(rect.height() - 4.0);
            let box_r = egui::Rect::from_center_size(
                pos2(rect.right() - box_w * 0.5 - 6.0, rect.center().y),
                vec2(box_w, box_h),
            );
            p.rect_filled(
                box_r,
                CornerRadius::same(4),
                Color32::from_rgba_unmultiplied(12, 14, 19, 215),
            );
            p.galley(pos2(box_r.left() + pad_x, box_r.center().y - g.size().y * 0.5), g, col);
        }
    }
}
