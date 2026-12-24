//! Pi device mode for the OpenRig desktop editor. No USB session or pedal flash commands.
use eframe::egui::{self, Color32};
use openrig_core::{
    rig::{self, FlowHost, InspectorFilter, InspectorHost, NodeId, RigEvent},
    theme,
};
use serde_json::Value;
use std::{
    io::{BufRead, BufReader, Write},
    net::Ipv4Addr,
    process::{Command, Stdio},
    sync::mpsc,
    time::{Duration, Instant},
};

const PRESETS: [&str; 4] = [
    "Clean / Twin",
    "Crunch / Plexi",
    "High gain / 5150",
    "Ambient / JC-120",
];
const FX: [&str; 8] = [
    "gate", "comp", "drive", "amp", "cab", "chorus", "delay", "plate",
];
const CAT: [&str; 8] = [
    "GATE",
    "COMPRESSOR",
    "DRIVE",
    "AMP",
    "CAB",
    "MODULATION",
    "DELAY",
    "REVERB",
];
const COLORS: [Color32; 8] = [
    theme::CYAN,
    theme::OK,
    theme::WARN,
    Color32::from_rgb(235, 135, 88),
    Color32::from_rgb(210, 176, 132),
    Color32::from_rgb(201, 149, 250),
    Color32::from_rgb(103, 181, 255),
    Color32::from_rgb(240, 151, 215),
];
fn title(i: usize, p: usize) -> &'static str {
    [
        "Noise gate",
        "Compressor",
        "Overdrive",
        ["Twin", "Plexi", "5150", "JC-120"][p],
        ["Twin 2x12", "Greenback 4x12", "V30 4x12", "JC-120 2x12"][p],
        "Stereo chorus",
        "Ping-pong",
        "Studio plate",
    ][i]
}

type Link = (mpsc::SyncSender<String>, mpsc::Receiver<(String, Value)>);
fn connect(ip: Ipv4Addr, ctx: egui::Context) -> Link {
    let (tx, rx) = mpsc::sync_channel::<String>(1);
    let (send, recv) = mpsc::channel();
    std::thread::spawn(move || {
        let script = std::path::Path::new(env!("CARGO_MANIFEST_DIR"))
            .join("../../../raspberry-pi/editor.cjs");
        let mut cmd = Command::new("node.exe");
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            cmd.creation_flags(0x08000000);
        }
        let Ok(mut child) = cmd
            .arg(script)
            .arg(ip.to_string())
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .spawn()
        else {
            return;
        };
        let mut input = child.stdin.take().unwrap();
        let mut output = BufReader::new(child.stdout.take().unwrap());
        while let Ok(command) = rx.recv() {
            if writeln!(input, "{command}").is_err() {
                break;
            }
            let mut s = String::new();
            if !matches!(output.read_line(&mut s),Ok(n) if n>0) {
                break;
            }
            let Ok(v) = serde_json::from_str::<Value>(&s) else {
                break;
            };
            if send.send((command, v)).is_err() {
                break;
            }
            ctx.request_repaint();
        }
        let _ = child.kill();
        let _ = child.wait();
    });
    (tx, recv)
}
struct Editor {
    ip: Ipv4Addr,
    link: Link,
    queued: Option<String>,
    pending: bool,
    next: Instant,
    last: Option<Instant>,
    status: Value,
    c: u32,
    selected: NodeId,
    filter: InspectorFilter,
    scroll: bool,
    notice: String,
    evo: Value,
    read_evo: bool,
    slider: Option<(&'static str, u32)>,
}
impl Editor {
    fn new(ip: Ipv4Addr, ctx: egui::Context) -> Self {
        theme::apply(&ctx);
        Self {
            ip,
            link: connect(ip, ctx),
            queued: None,
            pending: false,
            next: Instant::now(),
            last: None,
            status: Value::Null,
            c: 0,
            selected: NodeId::Block(7),
            filter: InspectorFilter::SelectedOnly,
            scroll: false,
            notice: String::new(),
            evo: Value::Null,
            read_evo: true,
            slider: None,
        }
    }
    fn online(&self) -> bool {
        self.last.is_some_and(|t| t.elapsed().as_secs() < 3)
    }
    fn send(&mut self, s: String) {
        if self.pending {
            self.queued = Some(s);
        } else if self.link.0.try_send(s).is_ok() {
            self.pending = true;
        }
    }
    fn poll(&mut self) {
        match self.link.1.try_recv() {
            Ok((cmd, v)) => {
                self.pending = false;
                if let Some(error) = v["error"].as_str() {
                    self.notice = format!("{cmd} · {error}");
                    if cmd == "status" {
                        self.last = None;
                        self.slider = None;
                        self.queued = None;
                    }
                    self.next = Instant::now() + Duration::from_millis(800);
                } else if cmd == "status" {
                    if self.notice.starts_with("status ·") {
                        self.notice.clear();
                    }
                    self.c = v["control"].as_u64().unwrap_or(0) as u32;
                    self.status = v;
                    self.last = Some(Instant::now());
                    self.next = Instant::now() + Duration::from_millis(210);
                    if self.read_evo && self.status["version"] == "0.4.1" {
                        self.read_evo = false;
                        self.send("evo".into());
                    }
                } else if cmd.starts_with("evo") {
                    self.evo = v;
                    self.notice = if cmd == "evo-save" {
                        "EVO 4 settings saved on SD".into()
                    } else {
                        String::new()
                    };
                } else {
                    if let Some(c) = v["control"].as_u64() {
                        self.c = c as u32;
                    }
                    self.notice.clear();
                    self.next = Instant::now() + Duration::from_millis(140);
                }
            }
            Err(mpsc::TryRecvError::Disconnected) => {
                self.last = None;
                self.notice = "Editor transport stopped. Check Node and reopen the app.".into();
                return;
            }
            _ => {}
        }
        if !self.pending && self.online() {
            if let Some(cmd) = self.queued.take() {
                self.send(cmd);
            }
        }
        if !self.pending && Instant::now() >= self.next {
            self.send("status".into());
        }
    }
    fn preset(&self) -> usize {
        ((self.c >> 8) & 3) as usize
    }
    fn peak(&self, k: &str) -> f32 {
        if self.online() {
            self.status[k].as_f64().unwrap_or(0.) as f32 / 8388608.
        } else {
            0.
        }
    }
    fn toggle(&mut self, i: usize) {
        self.send(format!("{} {}", FX[i], 1 - ((self.c >> i) & 1)));
    }
    fn view(&self) -> rig::FlowView {
        let io = |tag: &str, label: &str, key: &str, color| rig::IoTile {
            tag: tag.into(),
            title: label.into(),
            badge: "".into(),
            color,
            fill: theme::CARD,
            peak: self.peak(key),
            active: self.online(),
            hover: label.into(),
        };
        let blocks = (0..8)
            .map(|i| {
                let enabled = self.c & (1 << i) != 0;
                rig::BlockTile {
                    id: i,
                    lane: 0,
                    category: CAT[i].into(),
                    name: title(i, self.preset()).into(),
                    color: COLORS[i],
                    enabled,
                    lit: enabled && self.c & 1024 == 0,
                    toggleable: true,
                    draggable: false,
                    peak: None,
                    hover: "Click to inspect · Click the power dot to switch".into(),
                }
            })
            .collect();
        rig::FlowView {
            id_salt: "pi4",
            input: io("IN", "Input 1", "input", theme::CYAN),
            output: io("OUT", "Stereo 1/2", "output", theme::OK),
            blocks,
            layout: rig::FlowLayout::Serial,
            selected: Some(self.selected),
        }
    }
    fn slider(&mut self, ui: &mut egui::Ui, cmd: &'static str, name: &str, value: u32, max: u32) {
        let mut v = self
            .slider
            .filter(|(k, _)| *k == cmd)
            .map_or(value, |(_, n)| n);
        ui.spacing_mut().slider_width = ui.available_width().min(400.) * 0.65;
        let r = ui.add(rig::primary_slider(ui, &mut v, 0..=max).text(name));
        if r.changed() {
            self.slider = Some((cmd, v));
        }
        if (!r.dragged() || r.drag_stopped())
            && self.slider.is_some_and(|(k, _)| k == cmd)
            && !self.pending
        {
            self.slider = None;
            self.send(format!("{cmd} {v}"));
        }
    }
}
impl FlowHost for Editor {
    fn event(&mut self, ev: RigEvent) {
        match ev {
            RigEvent::Select(n) => {
                self.selected = n;
                self.scroll = true;
            }
            RigEvent::Toggle(i) => self.toggle(i),
            _ => {}
        }
    }
}
impl InspectorHost for Editor {
    fn card(&mut self, ui: &mut egui::Ui, node: NodeId) -> egui::Response {
        let (category, label, color, on) = match node {
            NodeId::Block(i) => (
                CAT[i],
                title(i, self.preset()),
                COLORS[i],
                self.c & (1 << i) != 0,
            ),
            NodeId::Input => ("INPUT", "EVO 4 · Input 1", theme::CYAN, true),
            _ => ("OUTPUT", "EVO 4 · Stereo 1/2", theme::OK, true),
        };
        rig::card_frame(self.selected == node, color)
            .show(ui, |ui| {
                ui.set_width(ui.available_width());
                ui.horizontal(|ui| {
                    rig::card_header(ui, color, on, category, label);
                    if let NodeId::Block(i) = node {
                        if rig::on_button(ui, on, color).clicked() {
                            self.toggle(i);
                        }
                    }
                });
                match node {
                    NodeId::Block(7) => self.slider(ui, "mix", "Plate mix", self.c >> 17, 127),
                    NodeId::Input => rig::level_meter(ui, "IN", self.peak("input"), true),
                    NodeId::Output => {
                        self.slider(ui, "level", "Rig level", (self.c >> 12) & 31, 16)
                    }
                    _ => {}
                }
            })
            .response
    }
}

impl eframe::App for Editor {
    fn update(&mut self, ctx: &egui::Context, _: &mut eframe::Frame) {
        self.poll();
        ctx.request_repaint_after(Duration::from_millis(100));
        let online = self.online();
        let active = online && self.queued.is_none();
        let p = self.preset();
        let bypass = self.c & 1024 != 0;
        let n = |key: &str| self.status[key].as_u64().unwrap_or(0);
        let errors = n("dropped") + n("underruns") + n("malformed") + n("late");
        egui::TopBottomPanel::bottom("status").show(ctx, |ui| {
            ui.horizontal_wrapped(|ui| {
                if online {
                    ui.label(format!(
                        "48 kHz · 24 bit     DSP {:.1}%     Peak {} µs     FIFO {}",
                        n("load") as f32 / 10.,
                        n("max"),
                        n("fifo")
                    ));
                    ui.colored_label(
                        if errors > 0 { theme::WARN } else { theme::OK },
                        format!("{errors} audio errors"),
                    );
                }
                if !self.notice.is_empty() {
                    ui.colored_label(theme::WARN, &self.notice);
                }
            });
        });
        egui::TopBottomPanel::top("device").show(ctx, |ui| {
            ui.add_space(5.);
            ui.horizontal_wrapped(|ui| {
                ui.heading("OpenRig");
                ui.separator();
                ui.strong("Raspberry Pi 4");
                ui.colored_label(
                    if online { theme::OK } else { theme::WARN },
                    if online {
                        format!(
                            "{} · v{} {}",
                            self.ip,
                            self.status["version"].as_str().unwrap_or(""),
                            if self.status["trial"] == 1 {
                                "TRIAL"
                            } else {
                                "BASE"
                            }
                        )
                    } else {
                        format!("Connecting to {}…", self.ip)
                    },
                );
                ui.separator();
                ui.add_enabled_ui(active, |ui| {
                    if ui.selectable_label(bypass, "Bypass").clicked() {
                        self.send(format!("bypass {}", u8::from(!bypass)));
                    }
                });
                if online {
                    ui.colored_label(
                        if bypass { theme::WARN } else { theme::OK },
                        if bypass { "Dry signal" } else { "Active" },
                    );
                }
            });
            ui.add_space(5.);
        });
        egui::SidePanel::left("presets").default_width(230.).width_range(200.0..=340.).show(ctx,|ui|{
            ui.add_space(8.);
            rig::flow_title_row(ui,"Presets",|_|{});
            ui.add_enabled_ui(active,|ui|{
                for (i,name) in PRESETS.iter().enumerate(){
                    let row=rig::PresetRow{number:i+1,name,placeholder:"",dot:COLORS[i+3],active:online&&p==i,selected:false,dirty:false,empty:false,key:None,midi:None,hover:"Load factory preset and activate effects",save_hover:"",reset_hover:""};
                    if rig::preset_row(ui,i,ui.available_width(),&row,None).row.clicked(){
                        self.slider=None;self.send(format!("preset {}",i+1));
                    }
                }
            });
            ui.add_space(14.);ui.separator();
            rig::flow_title_row(ui,"Audient EVO 4",|_|{});
            if online && self.status["version"]=="0.4.1"{
                if self.evo["mask"]==31{
                    let db=|key:&str,i:usize|self.evo[key][i].as_f64().unwrap_or(0.)/256.;
                    egui::Grid::new("evo").show(ui,|ui|{
                        for (name,value) in [("Input 1",db("gain256",0)),("Input 2",db("gain256",1)),("Output",db("out256",0))]{
                            ui.label(name);ui.monospace(format!("{value:+.1} dB"));ui.end_row();
                        }
                        ui.label("Computer");ui.monospace(format!("{:.0}%",self.evo["blend"].as_f64().unwrap_or(0.)*100./127.));ui.end_row();
                    });
                    ui.label(format!("Profile · {}",self.evo["profile"].as_str().unwrap_or("none")));
                }
                ui.add_enabled_ui(active,|ui|{
                    ui.horizontal_wrapped(|ui|{
                        if ui.button("Read EVO").clicked(){self.send("evo".into());}
                        if ui.add_enabled(self.evo["mask"]==31,egui::Button::new("Save EVO")).on_hover_text("Read current hardware settings and save on SD for the next compatible boot").clicked(){self.send("evo-save".into());}
                    });
                });
                ui.small("Read after turning the hardware dial. Save to recall these levels at startup.");
            }else if online{ui.label("Settings recall needs v0.4.1.");}
        });
        egui::CentralPanel::default().show(ctx, |ui| {
            if !online {
                ui.spinner();
                ui.label("Waiting for the Pi on Ethernet");
                return;
            }
            ui.add_enabled_ui(active, |ui| {
                let view = self.view();
                rig::flow_header(ui, PRESETS[p], &mut self.filter, |ui| {
                    rig::flow_blocks_choice(ui, &view)
                });
                rig::show_signal_flow(ui, &view, self);
                ui.separator();
                let mut scroll = self.scroll;
                self.scroll = false;
                let mut current = view;
                current.selected = Some(self.selected);
                rig::show_inspector_stack(ui, &current, self.filter, &mut scroll, self);
                self.scroll = scroll;
            });
        });
    }
}

pub fn run(ip: Ipv4Addr) -> eframe::Result {
    let options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_inner_size([1220., 660.])
            .with_min_inner_size([860., 520.]),
        ..Default::default()
    };
    eframe::run_native(
        "OpenRig · Raspberry Pi",
        options,
        Box::new(move |cc| Ok(Box::new(Editor::new(ip, cc.egui_ctx.clone())))),
    )
}
