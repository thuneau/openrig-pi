//! Persistent 12-column open canvas layout, panel visibility, and picker state for Stage View.

use super::controls::{control_display_title, StageControlId};
use crate::theme;
use crate::tonex::TonexManager;
use crate::views::tonex::block_meta;
use eframe::egui::{self, Color32};
use openrig_core::ui_prefs::{
    self, StageCanvasItem, StageSliderStyle, STAGE_CANVAS_COLS, STAGE_CANVAS_MAX_ROW,
};
use pod_midi::tonex::{fx_effective_block, FX_CAB1, FX_CAB2, FX_NAM1, FX_NAM2};

pub const STAGE_PANEL_TUNER: &str = "stage_tuner";
pub const STAGE_PANEL_PRESET: &str = "stage_preset";
pub const STAGE_PANEL_SIGNAL_FLOW: &str = "stage_signal_flow";
pub const STAGE_PANEL_TONE: &str = "stage_tone";
pub const STAGE_PANEL_KNOBS: &str = "stage_knobs";
pub const STAGE_PANEL_FX: &str = "stage_fx";
pub const STAGE_PANEL_NOTES: &str = "stage_notes";
pub const STAGE_PANEL_FOOTSWITCH: &str = "stage_footswitch";

/// Every built-in Stage View widget in its default layout order.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum StagePanel {
    Tuner,
    Preset,
    SignalFlow,
    Tone,
    Knobs,
    Fx,
    Notes,
    Footswitch,
}

impl StagePanel {
    pub const DEFAULT_ORDER: [Self; 8] = [
        Self::Tuner,
        Self::Preset,
        Self::SignalFlow,
        Self::Tone,
        Self::Knobs,
        Self::Fx,
        Self::Notes,
        Self::Footswitch,
    ];

    pub const fn key(self) -> &'static str {
        match self {
            Self::Tuner => STAGE_PANEL_TUNER,
            Self::Preset => STAGE_PANEL_PRESET,
            Self::SignalFlow => STAGE_PANEL_SIGNAL_FLOW,
            Self::Tone => STAGE_PANEL_TONE,
            Self::Knobs => STAGE_PANEL_KNOBS,
            Self::Fx => STAGE_PANEL_FX,
            Self::Notes => STAGE_PANEL_NOTES,
            Self::Footswitch => STAGE_PANEL_FOOTSWITCH,
        }
    }

    pub const fn slug(self) -> &'static str {
        match self {
            Self::Tuner => "tuner",
            Self::Preset => "preset",
            Self::SignalFlow => "signal_flow",
            Self::Tone => "tone",
            Self::Knobs => "knobs",
            Self::Fx => "fx",
            Self::Notes => "notes",
            Self::Footswitch => "footswitch",
        }
    }

    pub fn from_key(key: &str) -> Option<Self> {
        Self::DEFAULT_ORDER
            .into_iter()
            .find(|p| p.key() == key || p.slug() == key)
    }

    pub const fn title(self) -> &'static str {
        match self {
            Self::Tuner => "Tuner Strip",
            Self::Preset => "Preset Header",
            Self::SignalFlow => "Signal Flow",
            Self::Tone => "Amp & Cab Info",
            Self::Knobs => "Quick Knobs",
            Self::Fx => "Effect Switches",
            Self::Notes => "Notes (N)",
            Self::Footswitch => "Footswitch Bar",
        }
    }

    pub fn accent(self) -> Color32 {
        match self {
            Self::Tuner => Color32::from_rgb(65, 225, 235),
            Self::Preset => theme::CYAN,
            Self::SignalFlow => Color32::from_rgb(130, 195, 255),
            Self::Tone => block_meta(FX_NAM1).2,
            Self::Knobs => Color32::from_rgb(95, 195, 130),
            Self::Fx => Color32::from_rgb(165, 135, 245),
            Self::Notes => Color32::from_rgb(160, 175, 200),
            Self::Footswitch => theme::OK,
        }
    }

    /// Signal Flow starts hidden so Stage View stays clean by default; users can enable it
    /// in Panels or via + Add Item and drag it anywhere on the canvas.
    pub const fn default_visible(self) -> bool {
        !matches!(self, Self::SignalFlow)
    }

    pub const fn default_grid_size(self) -> (u8, u8) {
        match self {
            Self::Tuner => (12, 1),
            Self::Preset => (7, 1),
            Self::SignalFlow => (12, 2),
            Self::Tone => (5, 1),
            Self::Knobs => (12, 2),
            Self::Fx => (12, 3),
            Self::Notes => (12, 1),
            Self::Footswitch => (12, 2),
        }
    }

    pub fn is_visible(self, ctx: &egui::Context) -> bool {
        ui_prefs::panel_visible_with_default(ctx, self.key(), self.default_visible())
    }

    pub fn set_visible(self, ctx: &egui::Context, visible: bool) {
        ui_prefs::set_panel_visible(ctx, self.key(), visible, self.default_visible());
    }
}

/// Responsive sizing across desktop, tablet, portrait phone, and landscape phone.
#[derive(Clone, Copy)]
pub struct StageMetrics {
    pub compact: bool,
    pub short: bool,
    pub margin: f32,
    pub gap: f32,
    pub cell_h: f32,
    pub nav_h: f32,
    pub pill_font: f32,
    pub top_btn_h: f32,
}

impl StageMetrics {
    pub fn from_ctx(ctx: &egui::Context, layout: openrig_core::layout::Layout) -> Self {
        let screen = ctx.screen_rect();
        let compact = layout.compact() || screen.width() < 640.0;
        let short = screen.height() < 460.0;
        let margin = if short {
            8.0
        } else if compact {
            10.0
        } else {
            20.0
        };
        let gap = if short || compact { 8.0 } else { 10.0 };
        let cell_h = if short {
            42.0
        } else if compact {
            50.0
        } else {
            54.0
        };
        let nav_h = if short {
            68.0
        } else if compact {
            88.0
        } else {
            112.0
        };
        let pill_font = if compact || short { 11.5 } else { 13.5 };
        let top_btn_h = if layout.touch { layout.target() } else if compact || short { 28.0 } else { 32.0 };
        Self {
            compact,
            short,
            margin,
            gap,
            cell_h,
            nav_h,
            pill_font,
            top_btn_h,
        }
    }
}

fn edit_mode_id() -> egui::Id {
    egui::Id::new("stage_edit_layout_mode")
}

fn edit_history_id() -> egui::Id {
    egui::Id::new("stage_edit_history")
}

fn layout_drafts_id() -> egui::Id {
    egui::Id::new("stage_layout_drafts")
}

fn with_layout_drafts<R>(
    ctx: &egui::Context,
    f: impl FnOnce(&mut std::collections::BTreeMap<String, LayoutSnapshot>) -> R,
) -> R {
    let mut drafts = ctx
        .data(|d| d.get_temp::<std::collections::BTreeMap<String, LayoutSnapshot>>(layout_drafts_id()))
        .unwrap_or_default();
    let res = f(&mut drafts);
    ctx.data_mut(|d| d.insert_temp(layout_drafts_id(), drafts));
    res
}

pub fn stash_active_layout_draft_if_dirty(ctx: &egui::Context) {
    let name = active_layout_label(ctx);
    if is_layout_dirty(ctx) {
        let snap = LayoutSnapshot::capture(ctx);
        with_layout_drafts(ctx, |d| {
            d.insert(name, snap);
        });
    } else {
        clear_layout_draft(ctx, &name);
    }
}

pub fn clear_layout_draft(ctx: &egui::Context, name: &str) {
    with_layout_drafts(ctx, |d| {
        d.remove(name);
    });
}

pub fn layout_is_unsaved(ctx: &egui::Context, name: &str) -> bool {
    if active_layout_label(ctx) == name {
        is_layout_dirty(ctx)
    } else {
        ctx.data(|d| {
            d.get_temp::<std::collections::BTreeMap<String, LayoutSnapshot>>(layout_drafts_id())
        })
        .is_some_and(|drafts| drafts.contains_key(name))
    }
}

pub fn save_active_or_named_layout(ctx: &egui::Context, name: String, items: Vec<StageCanvasItem>) {
    let trimmed = name.trim().to_owned();
    if trimmed.is_empty() {
        return;
    }
    let switching = active_layout_label(ctx) != trimmed;
    ui_prefs::unhide_stage_builtin_layout(ctx, &trimmed);
    ui_prefs::save_stage_layout_preset(ctx, trimmed.clone(), items);
    clear_layout_draft(ctx, &trimmed);
    if switching {
        sync_edit_baseline(ctx);
    }
}

#[derive(Clone, PartialEq)]
pub struct LayoutSnapshot {
    pub canvas: Option<Vec<StageCanvasItem>>,
    pub panel_vis: [bool; 8],
    pub panel_order: Vec<String>,
}

impl LayoutSnapshot {
    pub fn capture(ctx: &egui::Context) -> Self {
        let mut panel_vis = [false; 8];
        for (i, p) in StagePanel::DEFAULT_ORDER.into_iter().enumerate() {
            panel_vis[i] = p.is_visible(ctx);
        }
        Self {
            canvas: ui_prefs::stage_canvas(ctx),
            panel_vis,
            panel_order: ui_prefs::stage_panel_order(ctx),
        }
    }

    pub fn restore(&self, ctx: &egui::Context) {
        for (i, p) in StagePanel::DEFAULT_ORDER.into_iter().enumerate() {
            p.set_visible(ctx, self.panel_vis[i]);
        }
        ui_prefs::set_stage_panel_order(ctx, self.panel_order.clone());
        ui_prefs::set_stage_canvas(ctx, self.canvas.clone());
    }
}

#[derive(Clone, Default)]
struct StageEditHistory {
    session_baseline: Option<LayoutSnapshot>,
    undo: Vec<(String, LayoutSnapshot)>,
    redo: Vec<(String, LayoutSnapshot)>,
}

const MAX_LAYOUT_UNDO: usize = 64;

fn with_edit_history<R>(ctx: &egui::Context, f: impl FnOnce(&mut StageEditHistory) -> R) -> R {
    let mut h: StageEditHistory = ctx
        .data(|d| d.get_temp::<StageEditHistory>(edit_history_id()))
        .unwrap_or_default();
    let res = f(&mut h);
    ctx.data_mut(|d| d.insert_temp(edit_history_id(), h));
    res
}

pub fn edit_layout_mode(ctx: &egui::Context) -> bool {
    ctx.data(|d| d.get_temp::<bool>(edit_mode_id())).unwrap_or(false)
}

pub fn set_edit_layout_mode(ctx: &egui::Context, on: bool) {
    let was = edit_layout_mode(ctx);
    ctx.data_mut(|d| d.insert_temp(edit_mode_id(), on));
    if on && !was {
        sync_edit_baseline(ctx);
    } else if !on {
        close_edit_windows(ctx);
    }
}

pub(super) fn close_edit_windows(ctx: &egui::Context) {
    close_add_picker(ctx);
    set_tile_options_open(ctx, None);
    set_save_layout_modal_open(ctx, false);
}

pub(super) fn restore_factory_layout(ctx: &egui::Context) {
    // Keep saved presets and the active layout name outside the canvas edit.
    push_layout_undo(ctx, "Restore Factory Layout");
    ui_prefs::set_stage_canvas(ctx, None);
    ui_prefs::set_stage_panel_order(ctx, Vec::new());
    for panel in StagePanel::DEFAULT_ORDER {
        panel.set_visible(ctx, panel.default_visible());
    }
}

pub fn sync_edit_baseline(ctx: &egui::Context) {
    let snap = LayoutSnapshot::capture(ctx);
    with_edit_history(ctx, |h| {
        h.session_baseline = Some(snap);
        h.undo.clear();
        h.redo.clear();
    });
}

pub fn push_layout_undo_snapshot(ctx: &egui::Context, label: &str, snap: LayoutSnapshot) {
    with_edit_history(ctx, |h| {
        if h.undo.last().is_some_and(|(_, prev)| prev == &snap) {
            return;
        }
        h.undo.push((label.to_owned(), snap));
        if h.undo.len() > MAX_LAYOUT_UNDO {
            let excess = h.undo.len() - MAX_LAYOUT_UNDO;
            h.undo.drain(0..excess);
        }
        h.redo.clear();
    });
}

pub fn push_layout_undo(ctx: &egui::Context, label: &str) {
    let snap = LayoutSnapshot::capture(ctx);
    push_layout_undo_snapshot(ctx, label, snap);
}

pub fn layout_undo_label(ctx: &egui::Context) -> Option<String> {
    ctx.data(|d| d.get_temp::<StageEditHistory>(edit_history_id()))
        .and_then(|h| h.undo.last().map(|(l, _)| l.clone()))
}

pub fn layout_redo_label(ctx: &egui::Context) -> Option<String> {
    ctx.data(|d| d.get_temp::<StageEditHistory>(edit_history_id()))
        .and_then(|h| h.redo.last().map(|(l, _)| l.clone()))
}

pub fn undo_layout_edit(ctx: &egui::Context) -> bool {
    let cur = LayoutSnapshot::capture(ctx);
    let popped = with_edit_history(ctx, |h| {
        let (lbl, prev) = h.undo.pop()?;
        h.redo.push((lbl, cur));
        Some(prev)
    });
    if let Some(prev) = popped {
        prev.restore(ctx);
        set_tile_options_open(ctx, None);
        true
    } else {
        false
    }
}

pub fn redo_layout_edit(ctx: &egui::Context) -> bool {
    let cur = LayoutSnapshot::capture(ctx);
    let popped = with_edit_history(ctx, |h| {
        let (lbl, next) = h.redo.pop()?;
        h.undo.push((lbl, cur));
        Some(next)
    });
    if let Some(next) = popped {
        next.restore(ctx);
        set_tile_options_open(ctx, None);
        true
    } else {
        false
    }
}

pub fn can_reset_edit_session(ctx: &egui::Context) -> bool {
    let cur = LayoutSnapshot::capture(ctx);
    ctx.data(|d| d.get_temp::<StageEditHistory>(edit_history_id()))
        .and_then(|h| h.session_baseline)
        .is_some_and(|base| base != cur)
}

pub fn reset_layout_to_edit_baseline(ctx: &egui::Context) -> bool {
    let cur = LayoutSnapshot::capture(ctx);
    let target = with_edit_history(ctx, |h| {
        let base = h.session_baseline.clone()?;
        if base == cur {
            return None;
        }
        h.undo.push(("Revert Layout".to_owned(), cur));
        if h.undo.len() > MAX_LAYOUT_UNDO {
            let excess = h.undo.len() - MAX_LAYOUT_UNDO;
            h.undo.drain(0..excess);
        }
        h.redo.clear();
        Some(base)
    });
    if let Some(base) = target {
        base.restore(ctx);
        set_tile_options_open(ctx, None);
        if !is_layout_dirty(ctx) {
            let name = active_layout_label(ctx);
            clear_layout_draft(ctx, &name);
        }
        true
    } else {
        false
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum BuiltInStageLayout {
    Default,
}

impl BuiltInStageLayout {
    pub const ALL: [Self; 1] = [Self::Default];

    pub const fn name(self) -> &'static str {
        "Default"
    }

    pub fn from_name(name: &str) -> Option<Self> {
        Self::ALL.into_iter().find(|p| p.name() == name)
    }
}

pub fn active_layout_label(ctx: &egui::Context) -> String {
    ui_prefs::stage_active_layout(ctx).unwrap_or_else(|| BuiltInStageLayout::Default.name().to_owned())
}

pub fn apply_layout_preset(ctx: &egui::Context, name: &str) {
    if active_layout_label(ctx) == name {
        return;
    }
    stash_active_layout_draft_if_dirty(ctx);
    load_layout_preset_or_draft(ctx, name);
    set_tile_options_open(ctx, None);
    sync_edit_baseline(ctx);
}

fn load_layout_preset_or_draft(ctx: &egui::Context, name: &str) {
    if let Some(draft) = with_layout_drafts(ctx, |d| d.get(name).cloned()) {
        draft.restore(ctx);
        ui_prefs::set_stage_active_layout(ctx, Some(name.to_owned()));
        return;
    }

    if let Some(items) = ui_prefs::stage_layout_presets(ctx).get(name).cloned() {
        ui_prefs::unhide_stage_builtin_layout(ctx, name);
        for p in StagePanel::DEFAULT_ORDER {
            let encoded = StageControlId::Widget(p).encode();
            let present = items.iter().any(|it| it.id == encoded || it.members.contains(&encoded));
            if present {
                p.set_visible(ctx, true);
            }
        }
        ui_prefs::set_stage_canvas(ctx, Some(items));
        ui_prefs::set_stage_active_layout(ctx, Some(name.to_owned()));
        return;
    }

    if let Some(builtin) = BuiltInStageLayout::from_name(name) {
        ui_prefs::unhide_stage_builtin_layout(ctx, name);
        ui_prefs::set_stage_canvas(ctx, None);
        ui_prefs::set_stage_panel_order(ctx, Vec::new());
        for p in StagePanel::DEFAULT_ORDER {
            p.set_visible(ctx, p.default_visible());
        }
        ui_prefs::set_stage_active_layout(ctx, Some(builtin.name().to_owned()));
    }
}

pub fn available_layouts(ctx: &egui::Context) -> Vec<String> {
    let hidden = ui_prefs::stage_hidden_builtins(ctx);
    let saved = ui_prefs::stage_layout_presets(ctx);
    let mut out = Vec::new();
    for builtin in BuiltInStageLayout::ALL {
        let name = builtin.name();
        if !hidden.iter().any(|h| h == name) || saved.contains_key(name) {
            out.push(name.to_owned());
        }
    }
    for name in saved.keys() {
        if !out.contains(name) {
            out.push(name.clone());
        }
    }
    if out.is_empty() {
        out.push(BuiltInStageLayout::Default.name().to_owned());
    }
    out
}

pub fn has_deleted_builtins(ctx: &egui::Context) -> bool {
    ui_prefs::stage_hidden_builtins(ctx).iter().any(|name| BuiltInStageLayout::from_name(name).is_some())
        || ui_prefs::stage_layout_presets(ctx)
            .get(BuiltInStageLayout::Default.name())
            .is_some_and(|v| v.is_empty())
}

pub fn rename_layout(ctx: &egui::Context, old_name: &str, new_name: &str) -> Result<(), &'static str> {
    let trimmed = new_name.trim();
    if trimmed.is_empty() {
        return Err("Enter a layout name.");
    }
    if trimmed == old_name {
        return Err("Choose a different name.");
    }
    let names = available_layouts(ctx);
    if names.iter().any(|name| name == trimmed) {
        return Err("That layout already exists.");
    }
    if !names.iter().any(|name| name == old_name) {
        return Err("Layout no longer exists.");
    }
    let active = active_layout_label(ctx) == old_name;
    if !ui_prefs::rename_stage_layout_preset(
        ctx, old_name, trimmed, saved_layout_items(ctx, old_name),
        BuiltInStageLayout::from_name(old_name).is_some(), active,
    ) {
        return Err("Could not rename layout.");
    }
    with_layout_drafts(ctx, |drafts| {
        if let Some(snapshot) = drafts.remove(old_name) {
            drafts.insert(trimmed.to_owned(), snapshot);
        }
    });
    if active {
        sync_edit_baseline(ctx);
    }
    Ok(())
}

#[derive(Clone, Default)]
pub(super) struct RenameState {
    pub target: String,
    pub text: String,
    pub focus: bool,
    pub error: Option<&'static str>,
}

pub(super) fn rename_id() -> egui::Id {
    egui::Id::new("stage_layout_rename")
}

pub(super) fn cancel_rename(ctx: &egui::Context) -> bool {
    ctx.data_mut(|d| d.remove_temp::<RenameState>(rename_id()).is_some())
}

pub fn open_rename_layout_modal(ctx: &egui::Context, target_name: &str) {
    open_save_layout_modal(ctx);
    ctx.data_mut(|d| d.insert_temp(rename_id(), RenameState {
        target: target_name.to_owned(),
        text: target_name.to_owned(),
        focus: true,
        error: None,
    }));
}

pub fn delete_layout(ctx: &egui::Context, name: &str) {
    let was_active = active_layout_label(ctx) == name;
    clear_layout_draft(ctx, name);
    ui_prefs::delete_stage_layout_preset(ctx, name);
    if BuiltInStageLayout::from_name(name).is_some() {
        ui_prefs::hide_stage_builtin_layout(ctx, name);
    }

    let hidden = ui_prefs::stage_hidden_builtins(ctx);
    let saved = ui_prefs::stage_layout_presets(ctx);
    let mut remaining = Vec::new();
    for builtin in BuiltInStageLayout::ALL {
        let bname = builtin.name();
        if !hidden.iter().any(|h| h == bname) || saved.contains_key(bname) {
            remaining.push(bname.to_owned());
        }
    }
    for sname in saved.keys() {
        if !remaining.contains(sname) {
            remaining.push(sname.clone());
        }
    }

    if remaining.is_empty() {
        let def = BuiltInStageLayout::Default.name().to_owned();
        clear_layout_draft(ctx, &def);
        ui_prefs::unhide_stage_builtin_layout(ctx, &def);
        ui_prefs::save_stage_layout_preset(ctx, def, Vec::new());
    } else if was_active || !remaining.contains(&active_layout_label(ctx)) {
        load_layout_preset_or_draft(ctx, &remaining[0]);
    } else {
        return;
    }
    set_tile_options_open(ctx, None);
    sync_edit_baseline(ctx);
}

pub fn restore_builtin_layouts(ctx: &egui::Context) {
    ui_prefs::restore_stage_builtin_layouts(ctx);
    let def = BuiltInStageLayout::Default.name();
    clear_layout_draft(ctx, def);
    ui_prefs::delete_stage_layout_preset(ctx, def);
    load_layout_preset_or_draft(ctx, def);
    set_tile_options_open(ctx, None);
    sync_edit_baseline(ctx);
}

fn factory_default_canvas_items() -> Vec<StageCanvasItem> {
    let vertical = |id: &str, col, cols| StageCanvasItem {
        slider_style: StageSliderStyle::Vertical,
        ..StageCanvasItem::new(id, col, 3.0, cols, 5.0)
    };
    vec![
        StageCanvasItem::new("widget:preset", 0.0, 0.0, 7.0, 1.0),
        StageCanvasItem::new("widget:tone", 0.0, 1.0, 5.0, 1.0),
        StageCanvasItem::new("act:tap", 9.0, 0.0, 3.0, 2.0),
        StageCanvasItem {
            content_scale: 0.6,
            ..StageCanvasItem::new("widget:notes", 0.0, 3.0, 2.0, 5.0)
        },
        vertical("cc:bass", 3.0, 1.0),
        vertical("cc:mid", 4.0, 1.0),
        vertical("cc:treble", 5.0, 1.0),
        vertical("cc:gain", 7.0, 2.0),
        vertical("cc:vol", 10.0, 2.0),
        StageCanvasItem::new("widget:tuner", 0.0, 9.0, 12.0, 1.0),
        StageCanvasItem::new("widget:fx", 0.0, 11.0, 12.0, 6.0),
        StageCanvasItem::new("widget:footswitch", 0.0, 17.0, 12.0, 2.0),
    ]
}

pub fn saved_layout_items(ctx: &egui::Context, name: &str) -> Vec<StageCanvasItem> {
    ui_prefs::stage_layout_presets(ctx).remove(name).unwrap_or_else(factory_default_canvas_items)
}

fn tile_field_diffs(cur: &StageCanvasItem, saved: &StageCanvasItem) -> Vec<String> {
    let mut out = Vec::new();
    if cur.col != saved.col || cur.row != saved.row {
        out.push("Position".to_owned());
    }
    if cur.cols != saved.cols || cur.rows != saved.rows {
        out.push("Size".to_owned());
    }
    if (cur.content_scale - saved.content_scale).abs() > 0.01 {
        out.push("Content size".to_owned());
    }
    if cur.slider_style != saved.slider_style {
        out.push("Fader orientation".to_owned());
    }
    if cur.show_label != saved.show_label || cur.show_value != saved.show_value {
        out.push("Labels".to_owned());
    }
    if cur.fill_tile != saved.fill_tile {
        out.push("Auto-fill".to_owned());
    }
    if cur.members != saved.members {
        out.push("Combined controls".to_owned());
    }
    if cur.title != saved.title {
        out.push("Title".to_owned());
    }
    out
}

fn matching_saved_tile<'a>(
    saved: &'a [StageCanvasItem],
    cur_list: &[StageCanvasItem],
    idx: usize,
    tile: &StageCanvasItem,
) -> Option<&'a StageCanvasItem> {
    let occ = cur_list[..idx].iter().filter(|other| other.id == tile.id).count();
    saved.iter().filter(|other| other.id == tile.id).nth(occ)
}

fn is_clean_factory_default(ctx: &egui::Context) -> bool {
    let active = active_layout_label(ctx);
    ui_prefs::stage_canvas(ctx).is_none()
        && active == BuiltInStageLayout::Default.name()
        && !ui_prefs::stage_layout_presets(ctx).contains_key(BuiltInStageLayout::Default.name())
}

pub fn layout_tile_changes(ctx: &egui::Context, list: &[StageCanvasItem], idx: usize) -> Vec<String> {
    let Some(tile) = list.get(idx) else {
        return Vec::new();
    };
    if is_clean_factory_default(ctx) {
        if let Some(StageControlId::Widget(panel)) = StageControlId::decode(&tile.id) {
            if panel.is_visible(ctx) != panel.default_visible() {
                return vec![if panel.is_visible(ctx) { "Shown" } else { "Hidden" }.to_owned()];
            }
        }
        if !ui_prefs::stage_panel_order(ctx).is_empty() {
            return vec!["Order".to_owned()];
        }
        return Vec::new();
    }
    let active = active_layout_label(ctx);
    let saved = saved_layout_items(ctx, &active);
    match matching_saved_tile(&saved, list, idx, tile) {
        Some(base) => tile_field_diffs(tile, base),
        None => vec!["Added".to_owned()],
    }
}

fn tile_name_for_unsaved(ctx: &egui::Context, tonex: &TonexManager, it: &StageCanvasItem) -> String {
    if let Some(t) = it.title.as_deref().map(str::trim).filter(|t| !t.is_empty()) {
        return t.to_owned();
    }
    StageControlId::decode(&it.id)
        .map(|id| control_display_title(ctx, tonex, &id))
        .unwrap_or_else(|| it.id.clone())
}

pub fn layout_unsaved_entries(ctx: &egui::Context, tonex: &TonexManager) -> Vec<String> {
    let mut entries = Vec::new();
    if is_clean_factory_default(ctx) {
        for p in StagePanel::DEFAULT_ORDER {
            if p.is_visible(ctx) != p.default_visible() {
                let state = if p.is_visible(ctx) { "Shown" } else { "Hidden" };
                entries.push(format!("{} ({state})", p.title()));
            }
        }
        if !ui_prefs::stage_panel_order(ctx).is_empty() {
            entries.push("Panel order (Reordered)".to_owned());
        }
        return entries;
    }

    let current = materialize_canvas(ctx);
    let saved = saved_layout_items(ctx, &active_layout_label(ctx));
    for (i, it) in current.iter().enumerate() {
        let mut diffs = layout_tile_changes(ctx, &current, i);
        if let Some(StageControlId::Widget(p)) = StageControlId::decode(&it.id) {
            if !p.is_visible(ctx) && !diffs.iter().any(|d| d == "Hidden") {
                diffs.push("Hidden".to_owned());
            }
        }
        if !diffs.is_empty() {
            entries.push(format!(
                "{} ({})",
                tile_name_for_unsaved(ctx, tonex, it),
                diffs.join(", ")
            ));
        }
    }
    for (i, base) in saved.iter().enumerate() {
        let occ = saved[..i].iter().filter(|o| o.id == base.id).count();
        if current.iter().filter(|o| o.id == base.id).nth(occ).is_none() {
            entries.push(format!("{} (Removed)", tile_name_for_unsaved(ctx, tonex, base)));
        }
    }
    entries
}

pub fn is_layout_dirty(ctx: &egui::Context) -> bool {
    if is_clean_factory_default(ctx) {
        return !ui_prefs::stage_panel_order(ctx).is_empty()
            || StagePanel::DEFAULT_ORDER
                .into_iter()
                .any(|p| p.is_visible(ctx) != p.default_visible());
    }
    let current = materialize_canvas(ctx);
    let saved = saved_layout_items(ctx, &active_layout_label(ctx));
    if current.len() != saved.len() {
        return true;
    }
    for (i, it) in current.iter().enumerate() {
        if !layout_tile_changes(ctx, &current, i).is_empty() {
            return true;
        }
        if let Some(StageControlId::Widget(p)) = StageControlId::decode(&it.id) {
            if !p.is_visible(ctx) {
                return true;
            }
        }
    }
    for (i, base) in saved.iter().enumerate() {
        let occ = saved[..i].iter().filter(|o| o.id == base.id).count();
        if current.iter().filter(|o| o.id == base.id).nth(occ).is_none() {
            return true;
        }
    }
    false
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub enum AddPickerTarget {
    CanvasCell(Option<(f32, f32)>),
    IntoTile(usize),
}

pub(super) fn fmt_grid_num(v: f32) -> String {
    let snapped = ui_prefs::snap_stage_half(v);
    if (snapped.fract()).abs() < 0.05 {
        format!("{snapped:.0}")
    } else {
        format!("{snapped:.1}")
    }
}

fn add_picker_id() -> egui::Id {
    egui::Id::new("stage_add_item_picker_open")
}

fn add_target_id() -> egui::Id {
    egui::Id::new("stage_add_item_target_v2")
}

fn tile_opts_id() -> egui::Id {
    egui::Id::new("stage_tile_options_idx")
}

fn save_layout_id() -> egui::Id {
    egui::Id::new("stage_save_layout_modal")
}

pub fn tile_options_open(ctx: &egui::Context) -> Option<usize> {
    ctx.data(|d| d.get_temp::<Option<usize>>(tile_opts_id()))
        .flatten()
}

pub fn set_tile_options_open(ctx: &egui::Context, idx: Option<usize>) {
    if idx.is_some() {
        super::close_layout_picker(ctx);
        close_add_picker(ctx);
        set_save_layout_modal_open(ctx, false);
    }
    ctx.data_mut(|d| d.insert_temp(tile_opts_id(), idx));
}

pub fn save_layout_modal_open(ctx: &egui::Context) -> bool {
    ctx.data(|d| d.get_temp::<bool>(save_layout_id())).unwrap_or(false)
}

pub fn set_save_layout_modal_open(ctx: &egui::Context, on: bool) {
    if !on {
        cancel_rename(ctx);
    }
    ctx.data_mut(|d| d.insert_temp(save_layout_id(), on));
}

pub fn next_custom_layout_name(ctx: &egui::Context) -> String {
    let existing = available_layouts(ctx);
    for n in 1usize.. {
        let candidate = format!("Custom {n}");
        if !existing.iter().any(|e| e == &candidate) {
            return candidate;
        }
    }
    "Custom".to_owned()
}

pub fn open_save_layout_modal(ctx: &egui::Context) {
    super::close_layout_picker(ctx);
    close_add_picker(ctx);
    set_tile_options_open(ctx, None);
    let saved = ui_prefs::stage_layout_presets(ctx);
    let default_name = match ui_prefs::stage_active_layout(ctx) {
        Some(cur) if saved.contains_key(&cur) || BuiltInStageLayout::from_name(&cur).is_none() => {
            cur
        }
        _ => next_custom_layout_name(ctx),
    };
    ctx.data_mut(|d| {
        d.insert_temp(egui::Id::new("stage_save_layout_name"), default_name);
    });
    set_save_layout_modal_open(ctx, true);
}

pub fn create_new_blank_layout(ctx: &egui::Context, requested_name: Option<&str>) -> String {
    stash_active_layout_draft_if_dirty(ctx);
    let name = requested_name
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .map(str::to_owned)
        .unwrap_or_else(|| next_custom_layout_name(ctx));
    clear_layout_draft(ctx, &name);
    ui_prefs::unhide_stage_builtin_layout(ctx, &name);
    ui_prefs::save_stage_layout_preset(ctx, name.clone(), Vec::new());
    set_edit_layout_mode(ctx, true);
    set_tile_options_open(ctx, None);
    set_save_layout_modal_open(ctx, false);
    sync_edit_baseline(ctx);
    name
}

pub fn add_picker_open(ctx: &egui::Context) -> bool {
    ctx.data(|d| d.get_temp::<bool>(add_picker_id())).unwrap_or(false)
}

pub fn open_add_picker(ctx: &egui::Context, target: Option<(f32, f32)>) {
    open_add_target(ctx, AddPickerTarget::CanvasCell(target));
}

pub fn open_add_picker_into_tile(ctx: &egui::Context, tile_idx: usize) {
    open_add_target(ctx, AddPickerTarget::IntoTile(tile_idx));
}

pub(super) fn add_focus_id() -> egui::Id {
    egui::Id::new("stage_add_picker_focus")
}

fn open_add_target(ctx: &egui::Context, target: AddPickerTarget) {
    super::close_layout_picker(ctx);
    set_save_layout_modal_open(ctx, false);
    set_tile_options_open(ctx, None);
    ctx.data_mut(|d| {
        d.insert_temp(add_picker_id(), true);
        d.insert_temp(add_focus_id(), 2u8);
        d.insert_temp(add_target_id(), target);
    });
}

pub fn close_add_picker(ctx: &egui::Context) {
    ctx.data_mut(|d| {
        d.insert_temp(add_picker_id(), false);
        d.insert_temp(add_focus_id(), 0u8);
        d.insert_temp(add_target_id(), AddPickerTarget::CanvasCell(None));
    });
}

pub fn add_picker_target(ctx: &egui::Context) -> AddPickerTarget {
    ctx.data(|d| d.get_temp::<AddPickerTarget>(add_target_id()))
        .unwrap_or(AddPickerTarget::CanvasCell(None))
}

pub fn visible_panel_count(ctx: &egui::Context) -> usize {
    StagePanel::DEFAULT_ORDER
        .into_iter()
        .filter(|p| p.is_visible(ctx))
        .count()
}

/// Complete, duplicate-free panel order combining saved order prefs with defaults.
pub fn resolved_order(ctx: &egui::Context) -> Vec<StagePanel> {
    let saved = ui_prefs::stage_panel_order(ctx);
    let mut out = Vec::with_capacity(StagePanel::DEFAULT_ORDER.len());
    for key in &saved {
        if let Some(p) = StagePanel::from_key(key) {
            if !out.contains(&p) {
                out.push(p);
            }
        }
    }
    for p in StagePanel::DEFAULT_ORDER {
        if !out.contains(&p) {
            out.push(p);
        }
    }
    out
}

pub fn move_panel_by(ctx: &egui::Context, panel: StagePanel, delta: isize) {
    let mut order = resolved_order(ctx);
    let Some(idx) = order.iter().position(|&p| p == panel) else {
        return;
    };
    let next = (idx as isize + delta).clamp(0, order.len() as isize - 1) as usize;
    if next != idx {
        push_layout_undo(ctx, "Reorder panel");
        order.swap(idx, next);
        ui_prefs::set_stage_panel_order(ctx, order.iter().map(|p| p.key().to_string()).collect());
    }
}

/// Generates the clean 12-column default open-canvas layout when no custom canvas has been saved.
pub fn default_canvas_items(
    ctx: &egui::Context,
    notes_non_empty: bool,
    edit_mode: bool,
) -> Vec<StageCanvasItem> {
    let has_custom_order = !ui_prefs::stage_panel_order(ctx).is_empty();
    let order = resolved_order(ctx);
    let mut items = Vec::new();
    let mut row = 0.0_f32;

    let visible = |p: StagePanel| {
        p.is_visible(ctx) && (p != StagePanel::Notes || notes_non_empty || edit_mode)
    };
    let push_full = |out: &mut Vec<StageCanvasItem>, row_cur: &mut f32, p: StagePanel, cols: f32, rows: f32| {
        out.push(StageCanvasItem::new(
            StageControlId::Widget(p).encode(),
            0.0,
            *row_cur,
            cols,
            rows,
        ));
        *row_cur += rows;
    };

    if has_custom_order {
        for panel in order {
            if !visible(panel) {
                continue;
            }
            let (_, rows) = panel.default_grid_size();
            push_full(&mut items, &mut row, panel, STAGE_CANVAS_COLS as f32, rows as f32);
        }
        return items;
    }

    items = factory_default_canvas_items();
    items.retain(|it| match StageControlId::decode(&it.id) {
        Some(StageControlId::Widget(panel)) => visible(panel),
        Some(StageControlId::GlobalCc(_)) => visible(StagePanel::Knobs),
        _ => true,
    });
    let include_signal_flow = visible(StagePanel::SignalFlow);
    if include_signal_flow {
        let (cols, rows) = StagePanel::SignalFlow.default_grid_size();
        let (col, row) = find_open_spot(&items, cols as f32, rows as f32);
        items.push(StageCanvasItem::new(
            "widget:signal_flow",
            col,
            row,
            cols as f32,
            rows as f32,
        ));
    }
    items
}

/// Items rendered right now: saved custom canvas (filtered for folded widgets) or built-in defaults.
pub fn resolved_canvas_items(
    ctx: &egui::Context,
    notes_non_empty: bool,
    edit_mode: bool,
) -> Vec<StageCanvasItem> {
    if let Some(custom) = ui_prefs::stage_canvas(ctx) {
        return custom
            .into_iter()
            .filter(|it| match StageControlId::decode(&it.id) {
                Some(StageControlId::Widget(p)) => {
                    p.is_visible(ctx) && (p != StagePanel::Notes || notes_non_empty || edit_mode)
                }
                _ => true,
            })
            .collect();
    }
    default_canvas_items(ctx, notes_non_empty, edit_mode)
}

/// Converts the current canvas layout (default or saved) into a persisted list ready for editing.
pub fn materialize_canvas(ctx: &egui::Context) -> Vec<StageCanvasItem> {
    ui_prefs::stage_canvas(ctx).unwrap_or_else(|| default_canvas_items(ctx, true, true))
}

pub fn items_overlap(a: &StageCanvasItem, b: &StageCanvasItem) -> bool {
    const EPS: f32 = 1e-3;
    let ax1 = a.col;
    let ax2 = a.col + a.cols;
    let ay1 = a.row;
    let ay2 = a.row + a.rows;
    let bx1 = b.col;
    let bx2 = b.col + b.cols;
    let by1 = b.row;
    let by2 = b.row + b.rows;
    ax1 + EPS < bx2 && bx1 + EPS < ax2 && ay1 + EPS < by2 && by1 + EPS < ay2
}

/// Finds the top-most left-most non-overlapping slot on the 12-column canvas for `(cols, rows)`.
/// Whole-step positions are tried first, falling back to 0.5-step positions before extending down.
pub fn find_open_spot(items: &[StageCanvasItem], cols: f32, rows: f32) -> (f32, f32) {
    let cols = ui_prefs::snap_stage_half(cols)
        .clamp(ui_prefs::STAGE_CANVAS_MIN_SPAN, STAGE_CANVAS_COLS as f32);
    let rows = ui_prefs::snap_stage_half(rows)
        .clamp(ui_prefs::STAGE_CANVAS_MIN_SPAN, ui_prefs::STAGE_CANVAS_MAX_ROWS as f32);
    let max_col_steps = ((STAGE_CANVAS_COLS as f32 - cols) * 2.0).floor().max(0.0) as u16;
    let max_row_steps = STAGE_CANVAS_MAX_ROW as u16 * 2;
    for step in [2u16, 1u16] {
        for r_step in (0..=max_row_steps).step_by(step as usize) {
            let row = r_step as f32 * 0.5;
            for c_step in (0..=max_col_steps).step_by(step as usize) {
                let col = c_step as f32 * 0.5;
                let candidate = StageCanvasItem::new("", col, row, cols, rows);
                if items.iter().all(|other| !items_overlap(&candidate, other)) {
                    return (col, row);
                }
            }
        }
    }
    let bottom = items
        .iter()
        .map(|it| it.row + it.rows)
        .fold(0.0_f32, f32::max);
    (0.0, ui_prefs::snap_stage_half(bottom).min(STAGE_CANVAS_MAX_ROW as f32))
}

pub fn add_item_to_canvas(
    ctx: &egui::Context,
    id: String,
    size: (u8, u8),
    preferred: Option<(f32, f32)>,
) {
    push_layout_undo(ctx, "Add item");
    let mut items = materialize_canvas(ctx);
    if let Some(StageControlId::Widget(panel)) = StageControlId::decode(&id) {
        panel.set_visible(ctx, true);
    }
    let cols = (size.0 as f32).clamp(ui_prefs::STAGE_CANVAS_MIN_SPAN, STAGE_CANVAS_COLS as f32);
    let rows = (size.1 as f32).clamp(ui_prefs::STAGE_CANVAS_MIN_SPAN, ui_prefs::STAGE_CANVAS_MAX_ROWS as f32);
    let (col, row) = if let Some((pc, pr)) = preferred {
        let clamped = StageCanvasItem::new(
            "",
            ui_prefs::snap_stage_half(pc).clamp(0.0, STAGE_CANVAS_COLS as f32 - cols),
            ui_prefs::snap_stage_half(pr).clamp(0.0, STAGE_CANVAS_MAX_ROW as f32),
            cols,
            rows,
        );
        if items.iter().all(|other| !items_overlap(&clamped, other)) {
            (clamped.col, clamped.row)
        } else {
            find_open_spot(&items, cols, rows)
        }
    } else {
        find_open_spot(&items, cols, rows)
    };
    items.push(StageCanvasItem::new(id, col, row, cols, rows));
    ui_prefs::set_stage_canvas(ctx, Some(items));
}

pub fn append_member_to_tile(ctx: &egui::Context, tile_idx: usize, id: String) {
    let mut items = materialize_canvas(ctx);
    if tile_idx >= items.len() {
        return;
    }
    push_layout_undo(ctx, "Add control to tile");
    let Some(tile) = items.get_mut(tile_idx) else {
        return;
    };
    if let Some(StageControlId::Widget(panel)) = StageControlId::decode(&id) {
        panel.set_visible(ctx, true);
    }
    tile.members.push(id);
    if tile.cols < 6.0 && tile.col + 6.0 <= STAGE_CANVAS_COLS as f32 {
        tile.cols = 6.0;
    }
    ui_prefs::set_stage_canvas(ctx, Some(items));
}

pub fn combine_tiles(ctx: &egui::Context, target_idx: usize, source_idx: usize) {
    if target_idx == source_idx {
        return;
    }
    let mut items = materialize_canvas(ctx);
    if target_idx >= items.len() || source_idx >= items.len() {
        return;
    }
    push_layout_undo(ctx, "Combine tiles");
    let src = items.remove(source_idx);
    let adj_target = if source_idx < target_idx { target_idx - 1 } else { target_idx };
    let dst = &mut items[adj_target];
    dst.members.push(src.id);
    dst.members.extend(src.members);
    let wanted_cols = dst.cols.max(src.cols).max(6.0).min(STAGE_CANVAS_COLS as f32);
    dst.cols = wanted_cols;
    dst.col = (dst.col).min(STAGE_CANVAS_COLS as f32 - dst.cols);
    ui_prefs::set_stage_canvas(ctx, Some(items));
    if tile_options_open(ctx) == Some(source_idx) {
        set_tile_options_open(ctx, Some(adj_target));
    } else if tile_options_open(ctx) == Some(target_idx) {
        set_tile_options_open(ctx, Some(adj_target));
    }
}

pub fn detach_member_from_tile(ctx: &egui::Context, tile_idx: usize, member_pos: usize) {
    let prev = LayoutSnapshot::capture(ctx);
    let mut items = materialize_canvas(ctx);
    let Some(tile) = items.get_mut(tile_idx) else {
        return;
    };
    if tile.members.is_empty() {
        return;
    }
    push_layout_undo_snapshot(ctx, "Detach control", prev);
    let detached_id = if member_pos == 0 {
        let next_primary = tile.members.remove(0);
        std::mem::replace(&mut tile.id, next_primary)
    } else if let Some(idx) = member_pos.checked_sub(1).filter(|&i| i < tile.members.len()) {
        tile.members.remove(idx)
    } else {
        return;
    };
    let style = tile.slider_style;
    let show_label = tile.show_label;
    let show_value = tile.show_value;
    let fill_tile = tile.fill_tile;
    let content_scale = tile.content_scale;
    let (col, row) = find_open_spot(&items, 3.0, 2.0);
    items.push(StageCanvasItem {
        slider_style: style,
        show_label,
        show_value,
        fill_tile,
        content_scale,
        ..StageCanvasItem::new(detached_id, col, row, 3.0, 2.0)
    });
    ui_prefs::set_stage_canvas(ctx, Some(items));
}

pub fn split_all_tile_members(ctx: &egui::Context, tile_idx: usize) {
    let prev = LayoutSnapshot::capture(ctx);
    let mut items = materialize_canvas(ctx);
    let Some(tile) = items.get_mut(tile_idx) else {
        return;
    };
    let extra = std::mem::take(&mut tile.members);
    if extra.is_empty() {
        return;
    }
    push_layout_undo_snapshot(ctx, "Split tile", prev);
    tile.title = None;
    let style = tile.slider_style;
    let show_label = tile.show_label;
    let show_value = tile.show_value;
    let fill_tile = tile.fill_tile;
    let content_scale = tile.content_scale;
    for id in extra {
        let (col, row) = find_open_spot(&items, 3.0, 2.0);
        items.push(StageCanvasItem {
            slider_style: style,
            show_label,
            show_value,
            fill_tile,
            content_scale,
            ..StageCanvasItem::new(id, col, row, 3.0, 2.0)
        });
    }
    ui_prefs::set_stage_canvas(ctx, Some(items));
}

pub fn sync_panel_visibility_on_canvas(ctx: &egui::Context, panel: StagePanel, visible: bool) {
    if panel.is_visible(ctx) != visible {
        push_layout_undo(ctx, if visible { "Show panel" } else { "Hide panel" });
    }
    panel.set_visible(ctx, visible);
    if visible {
        if let Some(mut items) = ui_prefs::stage_canvas(ctx) {
            let encoded = StageControlId::Widget(panel).encode();
            if !items.iter().any(|it| it.id == encoded || it.members.contains(&encoded)) {
                let (cols, rows) = panel.default_grid_size();
                let (col, row) = find_open_spot(&items, cols as f32, rows as f32);
                items.push(StageCanvasItem::new(encoded, col, row, cols as f32, rows as f32));
                ui_prefs::set_stage_canvas(ctx, Some(items));
            }
        }
    }
}

pub fn stage_fx_blocks(tonex: &TonexManager) -> Vec<usize> {
    tonex
        .chain_order
        .iter()
        .map(|&b| b as usize)
        .filter(|&b| b < tonex.fx.len())
        .filter(|&b| {
            ![FX_NAM1, FX_NAM2, FX_CAB1, FX_CAB2].contains(&fx_effective_block(b, tonex.fx[b].model))
        })
        .collect()
}
