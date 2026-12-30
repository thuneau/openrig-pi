//! The app against the Pi's engine over the network. Not part of a normal run: start
//! `raspberry-pi/engine/test/pi_host.c` (or a Pi) and name it and a capture with both sizes:
//! `XDG_DATA_HOME=$(mktemp -d) OPENRIG_PI_ADDR=127.0.0.1:5599 OPENRIG_PI_NAM=x.nam cargo test -p tonex-one-software pi_link -- --ignored --nocapture`
use super::*;

/// `OPENRIG_PI_SLOW=6` for the emulated Pi (`nettest.sh`): longer waits, and its DSP load says nothing.
fn slow() -> f64 {
    std::env::var("OPENRIG_PI_SLOW").ok().and_then(|v| v.parse().ok()).unwrap_or(1.0)
}

/// pi_host on a PC: A2-Full reads about 35% there, A2-Lite 2%.
fn plays(m: &TonexManager, full: bool) -> bool {
    slow() > 1.0 || (m.cpu_pct >= 8) == full
}

fn run(m: &mut TonexManager, secs: f64, until: impl Fn(&TonexManager) -> bool) -> bool {
    let secs = secs * slow();
    let t = Instant::now();
    while t.elapsed().as_secs_f64() < secs {
        m.pump();
        if until(m) {
            return true;
        }
        std::thread::sleep(Duration::from_millis(5));
    }
    false
}

fn note(m: &TonexManager, what: &str) {
    println!("{what}: slot {} cpu {}% temp {:?} status {:?} error {:?}", m.active_slot, m.cpu_pct, m.temp_c, m.status, m.error);
}

/// Loads different captures again and again and looks in pi_host's log (`OPENRIG_PI_LOG`) which one plays.
#[test]
#[ignore = "needs a running pi_host"]
fn every_load_takes() {
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    let nam = std::env::var("OPENRIG_PI_NAM").unwrap();
    let log = std::env::var("OPENRIG_PI_LOG").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let dir = std::env::temp_dir().join(format!("pi-loads-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let text = std::fs::read_to_string(&nam).unwrap();
    // Copies that differ in one weight each, and their checksums as the Pi says them.
    let mut files = Vec::new();
    for k in 0..6u32 {
        let mut root: serde_json::Value = serde_json::from_str(&text).unwrap();
        fn tweak(v: &mut serde_json::Value, k: u32) {
            match v {
                serde_json::Value::Object(o) => o.iter_mut().for_each(|(name, v)| match v {
                    serde_json::Value::Array(a) if name == "weights" && a.len() == full_len() => {
                        let w = a[100].as_f64().unwrap();
                        a[100] = serde_json::Value::from(w + 0.001 * k as f64);
                    }
                    v => tweak(v, k),
                }),
                serde_json::Value::Array(a) => a.iter_mut().for_each(|v| tweak(v, k)),
                _ => {}
            }
        }
        fn full_len() -> usize {
            12_146
        }
        tweak(&mut root, k);
        let path = dir.join(format!("cap{k}.nam"));
        std::fs::write(&path, serde_json::to_string(&root).unwrap()).unwrap();
        let w = tonex::extract_a2lite_with_meta(&path).unwrap().full.expect("still has A2-Full");
        let raw: Vec<u8> = w.iter().flat_map(|w| w.to_le_bytes()).collect();
        let crc = !raw.iter().fold(!0u32, |s, &b| (0..8).fold(s ^ b as u32, |s, _| (s >> 1) ^ (0xEDB8_8320 & (s & 1).wrapping_neg())));
        files.push((path.display().to_string(), crc));
    }
    assert!(files.windows(2).all(|w| w[0].1 != w[1].1));
    let plays = || {
        let t = std::fs::read_to_string(&log).unwrap();
        let l = t.rsplit("plays [").next().unwrap();
        [0, 9, 18].map(|i| u32::from_str_radix(&l[i..i + 8], 16).unwrap())
    };
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 2.0, |_| false);
    if m.bypass {
        m.apply(TonexIntent::ToggleBypass);
    }
    let mut seed: u32 = std::env::var("OPENRIG_PI_SEED").ok().and_then(|v| v.parse().ok()).unwrap_or(5);
    let mut rnd = move |n: u32| {
        seed = seed.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
        (seed >> 8) % n
    };
    let mut want = [None; 3];
    let mut bad = 0;
    let t0 = Instant::now();
    for turn in 0..60 {
        let (unit, k) = (rnd(3) as usize, rnd(6) as usize);
        // sometimes into another slot, sometimes two loads close together
        if rnd(4) == 0 {
            let slot = rnd(5) as u8;
            m.apply(TonexIntent::SelectSlot(slot));
            run(&mut m, 0.8, |_| false);
            want = [None; 3];
        }
        let slot = m.active_slot;
        if unit == 2 && rnd(3) == 0 { // the NAM pedal taken out first, with or without a pause
            m.apply(TonexIntent::ClearPedal(slot));
            run(&mut m, if rnd(2) == 0 { 0.02 } else { 1.0 }, |_| false);
        }
        let type_first = rnd(2) == 0;
        if unit == 2 && type_first {
            m.apply(nam_pedal(2));
        }
        m.apply(TonexIntent::UploadCaptureFile { slot, nam_unit: unit as u8, path: files[k].0.clone() });
        if unit == 2 && !type_first {
            m.apply(nam_pedal(2));
        }
        want[unit] = Some(files[k].1);
        let quick = rnd(4) == 0;
        let ok = |p: [u32; 3]| want.iter().zip(p).all(|(w, p)| w.is_none_or(|w| w == p));
        run(&mut m, if quick { 0.05 } else { 9.0 }, |_| ok(plays()));
        if !quick && !ok(plays()) {
            bad += 1;
            println!("{:.1}s turn {turn}: slot {slot} NAM {} cap{k}: wanted {want:08x?}, plays {:08x?}, error {:?}", t0.elapsed().as_secs_f32(), unit + 1, plays(), m.error);
        }
    }
    let _ = std::fs::remove_dir_all(&dir);
    assert_eq!(bad, 0);
}

#[test]
#[ignore = "needs a running Pi or pi_host"]
fn plays_through_the_app() {
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    let nam = std::env::var("OPENRIG_PI_NAM").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 2.0, |_| false);
    note(&m, "connected");
    assert_eq!(m.board, Some(tonex::Board::Pi));
    assert!(m.error.is_none());

    if m.bypass {
        m.apply(TonexIntent::ToggleBypass); // the Pi starts bypassed
        run(&mut m, 0.5, |_| false);
        assert!(!m.bypass);
    }
    let slot = m.active_slot;
    m.apply(TonexIntent::UploadCaptureFile { slot, nam_unit: 0, path: nam.clone() });
    run(&mut m, 4.0, |_| false);
    note(&m, "A2-Full loaded");
    assert!(m.error.is_none() && m.nam1_ready);
    assert!(plays(&m, true), "plays A2-Full");
    assert!(!m.nam_in(slot as usize, 0).lite);

    m.apply(TonexIntent::SetNamLite { unit: 0, lite: true });
    run(&mut m, 2.0, |_| false);
    note(&m, "A2-Lite");
    assert!(m.error.is_none() && m.nam_in(slot as usize, 0).lite);
    assert!(plays(&m, false), "plays A2-Lite");
    m.apply(TonexIntent::Undo);
    run(&mut m, 2.0, |_| false);
    note(&m, "undone: A2-Full");
    assert!(m.error.is_none() && !m.nam_in(slot as usize, 0).lite);
    assert!(plays(&m, true), "plays A2-Full again");

    m.apply(TonexIntent::SaveSlot(slot));
    run(&mut m, 1.0, |_| false);
    m.apply(TonexIntent::SetNamLite { unit: 0, lite: true });
    run(&mut m, 2.0, |_| false);
    assert!(plays(&m, false), "plays A2-Lite");
    m.apply(TonexIntent::RevertSlot(slot));
    run(&mut m, 2.0, |_| false);
    note(&m, "reset: A2-Full");
    assert!(m.error.is_none() && !m.nam_in(slot as usize, 0).lite && plays(&m, true));

    m.apply(TonexIntent::UploadCaptureFile { slot, nam_unit: 1, path: nam.clone() });
    run(&mut m, 1.5, |_| false);
    let _ = m.device.as_mut().unwrap().request_fx_state();
    run(&mut m, 0.5, |_| false);
    note(&m, "both blocks A2-Full");
    assert!(m.error.is_none() && m.nam2_ready);

    m.apply(TonexIntent::SetFxParam { block: FX_REVERB, pidx: 0, value: 90 });
    m.apply(TonexIntent::SaveSlot(slot));
    run(&mut m, 2.0, |_| false);
    note(&m, "saved");
    assert!(m.error.is_none());

    m.apply(TonexIntent::PushAllSaved);
    run(&mut m, 90.0, |m| m.auto_push_job.is_none() && m.is_connected());
    run(&mut m, 2.0, |_| false);
    note(&m, "pushed the setlist");
    assert!(m.error.is_none() && m.is_connected());

    for s in [1, 2, 3, slot] {
        m.apply(TonexIntent::SelectSlot(s));
        run(&mut m, 1.0, |_| false);
        note(&m, "preset");
        assert_eq!(m.active_slot, s);
    }
    assert!(m.nam1_ready && m.error.is_none() && plays(&m, true));
    assert_eq!(m.fw_from_flash, Some(true), "the Pi saves");
    run(&mut m, 4.0, |_| false); // the card, and the Pi's own settings
}

/// Second half: the Pi of the first test was cut off and started again with the same card, and this
/// is another computer (an empty data folder). `OPENRIG_PI_ADDR` as above.
#[test]
#[ignore = "needs a Pi or pi_host with the card of plays_through_the_app"]
fn remembers_after_a_restart() {
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 3.0, |_| false);
    note(&m, "after a restart");
    assert_eq!(m.fw_from_flash, Some(true));
    assert!(!m.ram_only_board() && m.error.is_none());
    assert!(!m.bypass, "comes up playing");
    assert!(m.nam1_ready && m.nam2_ready && plays(&m, true), "both A2-Full captures are back");
    assert_eq!(m.fx[FX_REVERB].p[0], 90);
}

/// Showcase, then Main: Main's empty slots are empty again, in the app and on the Pi.
#[test]
#[ignore = "needs a running Pi or pi_host"]
fn another_setlist_leaves_nothing_behind() {
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 2.0, |_| false);
    let main = m.active_setlist;
    let showcase = m.setlists.iter().position(|s| s.name == crate::tonex_artists::SHOWCASE_SETLIST_NAME).unwrap();
    let push = |m: &mut TonexManager, idx: usize| {
        m.apply(TonexIntent::SelectSetlist(idx));
        run(m, 0.5, |_| false);
        m.apply(TonexIntent::PushAllSaved);
        if m.push_setlist_prompt.is_some() {
            m.apply(TonexIntent::ConfirmPushSetlist { save_pedal_drafts: false });
        }
        run(m, 4.0, |_| false);
        assert!(m.error.is_none(), "{:?}", m.error);
    };
    push(&mut m, main);
    push(&mut m, showcase);
    assert!((0..16).all(|s| m.slot_is_loaded(s)));
    m.apply(TonexIntent::SelectSlot(6)); // playing a slot that Main doesn't have
    run(&mut m, 1.0, |_| false);
    push(&mut m, main);
    for s in 0..16 {
        let name = m.setlists[main].slots[s].name.clone();
        println!("slot {}: \"{name}\" on the Pi: {}", s + 1, m.slot_is_loaded(s));
        assert_eq!(name.is_empty(), s >= 4, "slot {}: \"{name}\"", s + 1);
        assert_eq!(m.slot_is_loaded(s), s < 4, "slot {}", s + 1);
    }
    assert!(m.active_slot < 4);
    push(&mut m, showcase); // and back
    assert!((0..16).all(|s| m.slot_is_loaded(s) && !m.setlists[showcase].slots[s].name.is_empty()));
    push(&mut m, main);
    push(&mut m, main); // again: nothing may turn up
    assert!((4..16).all(|s| !m.slot_is_loaded(s) && m.setlists[main].slots[s].name.is_empty()));

    // As app v0.8.1 and before left it: Showcase in the slots, but the app takes the Pi for Main's.
    push(&mut m, showcase);
    m.handle_disconnect();
    m.active_setlist = main;
    m.pedal_setlist = PedalSetlist::Known(main);
    m.connect_now();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 3.0, |_| false);
    assert!((4..16).all(|s| m.slot_is_loaded(s) && m.setlists[main].slots[s].name.is_empty()), "no borrowed names");
    push(&mut m, main);
    assert!((4..16).all(|s| !m.slot_is_loaded(s) && m.setlists[main].slots[s].name.is_empty()));
}

/// A saved bank with the wrong names in it is put right, once, and nothing else changes.
#[test]
fn borrowed_names_go() {
    let show = crate::tonex_artists::showcase_setlist();
    let mut main = TonexSetlist::default_setlist("Main Setlist");
    main.slots[4].name = "Tight Pop Crunch".into(); // showcase slot 5
    main.slots[6].name = "My idea".into();
    main.slots[7] = show.slots[7].clone(); // a real copy
    let mut all = vec![main, show.clone()];
    drop_borrowed_names(&mut all);
    assert_eq!(all[0].slots[4].name, "");
    assert_eq!((all[0].slots[6].name.as_str(), all[0].slots[7].name.as_str()), ("My idea", "Singing Wide Lead"));
    assert_eq!(all[0].slots[0].name, "Factory A2-Lite");
    assert!(all[1].slots.iter().zip(&show.slots).all(|(a, b)| a.name == b.name));
}

/// A controller on the Pi's own USB port (`PI_HOST_MIDI`, a pipe named in `OPENRIG_PI_MIDI`): learned
/// in the app, run by the Pi, also with no app.
#[test]
#[ignore = "needs a running pi_host with PI_HOST_MIDI"]
fn a_controller_on_the_pi_works() {
    use pod_midi::map::Target;
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    let pipe = std::env::var("OPENRIG_PI_MIDI").unwrap();
    let send = |l: &str| std::fs::write(&pipe, format!("{l}\n")).unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    send("name USB MIDI Cable"); // plugged in before the app is there
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.pi_controller().is_some()), "{:?}", m.error);
    assert_eq!(m.pi_controller(), Some("USB MIDI Cable"));
    run(&mut m, 3.0, |_| false);
    let mut map = pod_midi::router::Router::new(Default::default());
    let mut learn = |m: &mut TonexManager, target: Target, press: &str, release: &str| {
        let before = (m.bypass, m.active_slot, m.tuner_active);
        map.learn(target.clone());
        m.set_pi_learning(true);
        run(m, 0.5, |_| false);
        send(press);
        let t = Instant::now();
        while map.learning().is_some() && t.elapsed().as_secs() < 3 {
            run(m, 0.05, |_| false);
            for sent in m.take_pi_controller_sent() {
                println!("{sent:?}");
                map.handle_tonex(sent, true);
            }
        }
        send(release);
        run(m, 0.3, |_| false);
        m.take_pi_controller_sent();
        m.set_pi_learning(false);
        assert!(map.map().mapping_for_target(&target).is_some(), "{target:?} learned: {:?} waiting {:?}", map.map(), map.learning());
        assert_eq!(before, (m.bypass, m.active_slot, m.tuner_active), "nothing runs while learning");
        m.sync_midi_map_to_device(map.map(), 127);
        run(m, 1.5, |_| false);
    };
    learn(&mut m, Target::TonexBypass, "b0 50 7f", "b0 50 00");
    learn(&mut m, Target::TonexTuner, "90 3c 64", "80 3c 00");
    learn(&mut m, Target::TonexParam { cc: tonex::CC_VOLUME }, "b2 07 40", "b2 07 41");
    learn(&mut m, Target::TonexNextPreset, "c0 05", "c0 05");
    let (bypass, volume, slot) = (m.bypass, 0x22, m.active_slot);
    // What has been learned runs on the Pi and shows in the app.
    send("b0 50 7f");
    send("b0 50 00");
    assert!(run(&mut m, 2.0, |m| m.bypass != bypass), "bypass");
    send("90 3c 64");
    send("80 3c 00");
    assert!(run(&mut m, 2.0, |m| m.tuner_active), "tuner on");
    send("90 3c 64");
    send("90 3c 00");
    assert!(run(&mut m, 2.0, |m| !m.tuner_active), "tuner off");
    send("b2 07 22");
    assert!(run(&mut m, 2.0, |m| m.volume == volume), "volume {}", m.volume);
    send("c0 05");
    let moved = run(&mut m, 2.0, |m| m.active_slot != slot);
    println!("next preset moved: {moved} (slot {} of {} filled)", m.active_slot, m.slot_count());
    // With no app: the Pi still runs it.
    let (bypass, tuner) = (m.bypass, m.tuner_active);
    drop(m);
    std::thread::sleep(Duration::from_millis(1500));
    send("b0 50 7f");
    send("b0 50 00");
    std::thread::sleep(Duration::from_millis(500));
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected() && m.bypass != bypass), "bypass with no app");
    assert_eq!(m.tuner_active, tuner);
    send("name");
    assert!(run(&mut m, 2.0, |m| m.pi_controller().is_none()), "unplugged");
}

/// Records pi_host's guitar in the Pi, loops it, saves it, and plays a file from here.
#[test]
#[ignore = "needs a running pi_host"]
fn the_riff_recorder_works() {
    use crate::di_looper::LooperMode;
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 2.0, |_| false);
    let mode = |m: &TonexManager| m.di_looper.snapshot().mode;
    m.apply(TonexIntent::DiLoopToggleRecord);
    assert_eq!(mode(&m), LooperMode::Armed);
    assert!(run(&mut m, 3.0, |m| mode(m) == LooperMode::Recording), "hears the guitar");
    run(&mut m, 3.0, |_| false);
    let while_recording = m.di_looper.snapshot();
    assert!(while_recording.sample_count > (if slow() > 1.0 { 10_000 } else { 100_000 }) && while_recording.waveform.len() == 160, "{}", while_recording.sample_count);
    m.apply(TonexIntent::DiLoopToggleRecord);
    let t = Instant::now();
    assert!(run(&mut m, 2.0, |m| mode(m) == LooperMode::Playing), "loops");
    println!("loops after {} ms: {:?}", t.elapsed().as_millis(), m.di_looper.snapshot().note);
    run(&mut m, 0.6, |_| false);
    let snap = m.di_looper.snapshot();
    assert!(snap.playhead > 0.02, "moves: {}", snap.playhead);
    m.apply(TonexIntent::DiLoopSetTrim { start: 0.25, end: 0.5 });
    run(&mut m, 1.5, |_| false);
    let snap = m.di_looper.snapshot();
    assert!((0.24..0.51).contains(&snap.playhead), "only the part chosen: {}", snap.playhead);
    m.apply(TonexIntent::DiLoopSaveAs("first riff".into()));
    m.apply(TonexIntent::DiLoopTogglePlay);
    assert!(run(&mut m, 1.0, |m| mode(m) == LooperMode::Idle));
    let saved = m.di_looper.saved_riffs.iter().find(|r| r.name == "first riff").expect("saved").path.clone();
    let n = m.di_looper.snapshot().sample_count;
    // The file goes to the Pi and plays there.
    m.apply(TonexIntent::DiLoopLoadPath(saved));
    let t = Instant::now();
    assert!(run(&mut m, 10.0, |m| mode(m) == LooperMode::Playing), "a loaded riff plays: {:?}", m.di_looper.snapshot().note);
    println!("a file of {} samples plays after {} ms", m.di_looper.snapshot().sample_count, t.elapsed().as_millis());
    assert!(m.di_looper.snapshot().sample_count.abs_diff(n / 4) < 3);
    // The longest one, from this side.
    let count = if slow() > 1.0 { 3 } else { 30 } * 48_000;
    let long: Vec<f32> = (0..count).map(|i| 0.3 * (i as f32 * 0.03).sin()).collect();
    let dir = std::env::temp_dir().join("pi-long-riff.wav");
    m.di_looper.write_test_wav(&dir, &long);
    m.apply(TonexIntent::DiLoopLoadPath(dir));
    let t = Instant::now();
    assert!(run(&mut m, 30.0, |m| mode(m) == LooperMode::Playing));
    println!("the long one plays after {} ms", t.elapsed().as_millis());
    // No app: silence. The next app finds the riff there.
    drop(m);
    std::thread::sleep(Duration::from_millis(2500));
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 30.0, |m| m.di_looper.snapshot().sample_count == count), "{} connected {} {:?}", m.di_looper.snapshot().sample_count, m.is_connected(), m.error);
    assert_eq!(mode(&m), LooperMode::Idle);
    m.apply(TonexIntent::DiLoopTogglePlay);
    assert!(run(&mut m, 2.0, |m| mode(m) == LooperMode::Playing));
    m.apply(TonexIntent::DiLoopClear);
    run(&mut m, 0.5, |_| false);
    assert!(m.di_looper.snapshot().sample_count == 0 && mode(&m) == LooperMode::Idle);
}

/// A lush reverb is saved with its preset, on both sides, and comes back.
#[test]
#[ignore = "needs a running pi_host with a card"]
fn a_lush_reverb_is_kept() {
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 2.0, |_| false);
    let slot = m.active_slot;
    let other = u8::from(slot == 0);
    let want = [40, 30, 2, 90];
    m.apply(TonexIntent::SetFxModel { block: FX_REVERB, model: 5 });
    m.apply(TonexIntent::SetV16FxExtP { block: FX_REVERB, params: want });
    run(&mut m, 1.0, |_| false);
    assert!(m.is_slot_dirty(slot));
    m.apply(TonexIntent::SaveSlot(slot));
    assert!(run(&mut m, 5.0, |m| !m.is_slot_dirty(slot)), "saved: {:?} {:?}", m.status, m.error);
    m.apply(TonexIntent::SelectSlot(other));
    run(&mut m, 1.5, |_| false);
    assert_ne!(m.v16_extras.fx_ext_p[FX_REVERB], want);
    m.apply(TonexIntent::SelectSlot(slot));
    run(&mut m, 1.5, |_| false);
    assert_eq!(m.v16_extras.fx_ext_p[FX_REVERB], want);
    assert!(!m.is_slot_dirty(slot), "comes back as saved");
    drop(m);
    std::thread::sleep(Duration::from_millis(1500));
    // What the Pi itself kept, asked for by a new app.
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.v16_extras.fx_ext_p[FX_REVERB] = [0; 4];
    m.try_connect();
    assert!(run(&mut m, 8.0, |m| m.is_connected()));
    run(&mut m, 3.0, |_| false);
    note(&m, "a new app");
    m.apply(TonexIntent::PullSlotFromPedal(slot));
    assert!(run(&mut m, 8.0, |m| m.v16_extras.fx_ext_p[FX_REVERB] == want), "{:?} {:?} {:?}", m.v16_extras.fx_ext_p[FX_REVERB], m.status, m.error);
}

/// Effects beyond the ToneX's ten: added, played, saved on both sides, and gone again when deleted.
#[test]
#[ignore = "needs a running pi_host with a card"]
fn a_long_chain_is_kept() {
    use pod_midi::tonex::{fx_effective_block, is_extra_block, FX_COMP, FX_DRIVE, FX_EQ, FX_FILTER, FX_MOD2, FX_NUM_BLOCKS, TONEX_BLOCKS};
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    openrig_core::ui_prefs::set_flow_active_only(&m.ctx, "tonex", true);
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 2.0, |_| false);
    let slot = m.active_slot;
    let other = u8::from(slot == 0);
    let types = [FX_COMP, FX_DRIVE, FX_EQ, FX_FILTER, FX_MOD2];
    let mut n = 0;
    while (0..FX_NUM_BLOCKS).filter(|&b| pod_midi::tonex::fx_is_assignable(b) && m.fx[b].enabled).count() < 16 {
        let want = types[n % types.len()];
        n += 1;
        let before = m.fx.iter().filter(|f| f.enabled).count();
        let TonexSelection::Block(after) = m.selected_node else { m.apply(TonexIntent::SelectNode(TonexSelection::Block(FX_NAM1))); continue };
        m.apply(TonexIntent::AddFlowBlock { target_cat_block: want, after_block: Some(after) });
        assert!(run(&mut m, 3.0, |m| m.fx.iter().filter(|f| f.enabled).count() == before + 1), "{n}: {:?} {:?} {:?}", m.status, m.error, m.limit_prompt);
        let TonexSelection::Block(b) = m.selected_node else { panic!() };
        assert_eq!(fx_effective_block(b, m.fx[b].model), want);
        run(&mut m, 0.7, |_| false);
        assert!(m.fx[b].p != [64; 4] || want == FX_EQ, "it has the type's own settings");
        m.apply(TonexIntent::SetFxParam { block: b, pidx: 1, value: 40 + n as u8 });
        run(&mut m, 0.3, |_| false);
    }
    run(&mut m, 1.5, |_| false);
    let (fx, order) = (m.fx, m.chain_order);
    assert!((TONEX_BLOCKS..FX_NUM_BLOCKS).all(|b| fx[b].enabled));
    m.apply(TonexIntent::SaveSlot(slot));
    assert!(run(&mut m, 5.0, |m| !m.is_slot_dirty(slot)), "saved: {:?} {:?}", m.status, m.error);
    m.apply(TonexIntent::SelectSlot(other));
    run(&mut m, 1.5, |_| false);
    assert!(!m.fx[TONEX_BLOCKS].enabled && m.removed_blocks[TONEX_BLOCKS]);
    m.apply(TonexIntent::SelectSlot(slot));
    run(&mut m, 1.5, |_| false);
    assert_eq!((m.fx, m.chain_order), (fx, order));
    assert!(!m.is_slot_dirty(slot), "comes back as saved: {:?}", m.unsaved_changes());
    drop(m);
    std::thread::sleep(Duration::from_millis(1500));
    // What the Pi itself kept, asked for by a new app.
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 8.0, |m| m.is_connected()));
    run(&mut m, 3.0, |_| false);
    m.apply(TonexIntent::PullSlotFromPedal(slot));
    assert!(run(&mut m, 8.0, |m| (m.fx, m.chain_order) == (fx, order)), "{:?} {:?}", m.status, m.error);
    run(&mut m, 2.0, |_| false); // the rest of the pull
    // Deleting the further ones leaves a preset a ToneX can load.
    for b in (0..FX_NUM_BLOCKS).filter(|&b| is_extra_block(b)) {
        m.apply(TonexIntent::RemoveFlowBlock(b));
        run(&mut m, 0.2, |_| false);
    }
    m.apply(TonexIntent::SaveSlot(slot));
    assert!(run(&mut m, 5.0, |m| !m.is_slot_dirty(slot)), "{:?} {:?}", m.status, m.unsaved_changes());
    m.apply(TonexIntent::SelectSlot(other));
    run(&mut m, 1.5, |_| false);
    m.apply(TonexIntent::SelectSlot(slot));
    run(&mut m, 2.0, |_| false);
    assert!((TONEX_BLOCKS..FX_NUM_BLOCKS).all(|b| m.removed_blocks[b] && m.chain_order[b] as usize == b), "{:?} {:?} {:?}", m.chain_order, &m.fx[TONEX_BLOCKS..], &m.removed_blocks[TONEX_BLOCKS..]);
    assert!(!m.is_slot_dirty(slot), "{:?}", m.unsaved_changes());
    let v = serde_json::to_value(&m.presets()[slot as usize]).unwrap();
    assert_eq!((v["fx"].as_array().unwrap().len(), v["chain_order"].as_array().unwrap().len()), (TONEX_BLOCKS, TONEX_BLOCKS));
}

/// A Pi whose chain has another length (an older version) is left alone.
#[test]
#[ignore = "needs a running pi_host of v0.17"]
fn an_older_pi_is_not_edited() {
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    run(&mut m, 5.0, |_| false);
    assert!(!m.is_connected());
    assert!(crate::pi_window::other_version());
}

/// The NAM pedal: loaded beside two amps, kept, undone, unloaded, and there for another app. Also the
/// output level, which the Pi keeps for all presets. `OPENRIG_PI_NAM` has both sizes, `OPENRIG_PI_NAM2` too.
#[test]
#[ignore = "needs a running pi_host with a card"]
fn a_nam_pedal_is_kept() {
    use pod_midi::tonex::{FX_DRIVE, PEDAL_UNIT};
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    let nam = std::env::var("OPENRIG_PI_NAM").unwrap();
    let nam2 = std::env::var("OPENRIG_PI_NAM2").unwrap();
    let log = std::env::var("OPENRIG_PI_LOG").ok();
    let pedal_plays = || {
        let t = std::fs::read_to_string(log.as_ref().unwrap()).unwrap();
        let l = t.rsplit("plays [").next().unwrap();
        u32::from_str_radix(&l[18..26], 16).unwrap()
    };
    // Until the pedal plays another capture: how long that takes depends on this computer.
    let settle = |m: &mut TonexManager| {
        if log.is_none() {
            run(m, 4.0, |_| false);
            return;
        }
        let (was, from) = (pedal_plays(), Instant::now());
        run(m, 30.0, |_| ![0, was].contains(&pedal_plays()));
        println!("the pedal's capture changed after {:.1} s", from.elapsed().as_secs_f32());
        run(m, 0.5, |_| false);
    };
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 2.0, |_| false);
    assert!(m.has_nam_pedal());
    let slot = m.active_slot;
    let other = u8::from(slot == 0);

    assert_eq!(m.pi_out, Some(24), "a new card starts at -12 dB");
    m.apply(TonexIntent::SetPiOut(3));
    run(&mut m, 0.5, |_| false);

    m.apply(TonexIntent::UploadCaptureFile { slot, nam_unit: 0, path: nam.clone() });
    m.apply(TonexIntent::UploadCaptureFile { slot, nam_unit: 1, path: nam2.clone() });
    run(&mut m, 2.0, |_| false);
    m.apply(TonexIntent::SetFxModel { block: FX_DRIVE, model: 2 });
    m.apply(TonexIntent::SetFxEnable { block: FX_DRIVE, enabled: true });
    run(&mut m, 1.0, |_| false);
    m.apply(nam_pedal(FX_DRIVE));
    assert!(run(&mut m, 3.0, |m| m.nam_pedal_block() == Some(FX_DRIVE)));
    run(&mut m, 1.0, |_| false);
    // An emulated Pi can answer the type change later than the app waits.
    assert!(slow() > 1.0 || m.fx[FX_DRIVE].p == [64, 64, 64, 0], "neutral, whatever that Drive type was set to");
    m.apply(TonexIntent::SaveSlot(slot));
    assert!(run(&mut m, 5.0, |m| !m.is_slot_dirty(slot)));
    assert!(!m.pedal_ready);
    let kept_name = m.presets()[slot as usize].name.clone();

    m.apply(TonexIntent::UploadCaptureFile { slot, nam_unit: PEDAL_UNIT, path: nam.clone() });
    note(&m, "loaded");
    assert!(run(&mut m, 5.0, |m| m.pedal_ready), "the Pi has it");
    settle(&mut m);
    assert!(m.is_slot_dirty(slot), "an unsaved edit");
    let first = log.is_some().then(&pedal_plays);
    assert_ne!(first, Some(0), "it plays");
    m.apply(TonexIntent::UploadCaptureFile { slot, nam_unit: PEDAL_UNIT, path: nam2.clone() });
    settle(&mut m);
    let second = log.is_some().then(&pedal_plays);
    assert!(log.is_none() || first != second && second != Some(0), "the other one plays");
    m.apply(TonexIntent::Undo);
    settle(&mut m);
    assert_eq!(m.nam_in(slot as usize, PEDAL_UNIT).path.as_deref(), Some(nam.as_str()));
    assert_eq!(log.is_some().then(&pedal_plays), first, "Undo brings the first one back, on the Pi too");
    m.apply(TonexIntent::SetNamLite { unit: PEDAL_UNIT, lite: true });
    settle(&mut m);
    let lite = log.is_some().then(&pedal_plays);
    assert!(log.is_none() || lite != first && lite != Some(0), "the small size plays");
    assert_eq!(m.nam_in(slot as usize, 0).path.as_deref(), Some(nam.as_str()), "the amps keep theirs");
    assert_eq!(m.nam_in(slot as usize, 1).path.as_deref(), Some(nam2.as_str()));
    m.apply(TonexIntent::SaveSlot(slot));
    assert!(run(&mut m, 5.0, |m| !m.is_slot_dirty(slot)), "saved: {:?} {:?}", m.status, m.error);
    m.apply(TonexIntent::SelectSlot(other));
    settle(&mut m);
    assert!(!m.pedal_ready && m.nam_in(other as usize, PEDAL_UNIT).path.is_none(), "the other preset has none");
    assert!(log.is_none() || pedal_plays() == 0);
    m.apply(TonexIntent::SelectSlot(slot));
    settle(&mut m);
    assert!(m.pedal_ready && !m.is_slot_dirty(slot), "comes back as saved");
    assert_eq!(log.is_some().then(&pedal_plays), lite);
    // taken out, and Reset puts the saved one back
    m.apply(TonexIntent::ClearPedal(slot));
    run(&mut m, 2.0, |_| false);
    assert!(!m.pedal_ready && m.is_slot_dirty(slot));
    m.apply(TonexIntent::RevertSlot(slot));
    run(&mut m, 3.0, |_| false);
    assert!(m.pedal_ready && !m.is_slot_dirty(slot), "{:?} {:?}", m.status, m.error);
    assert_eq!(log.is_some().then(&pedal_plays), lite);
    assert_eq!(m.presets()[slot as usize].name, kept_name, "a pedal doesn't rename the preset");
    let name = m.nam_in(slot as usize, PEDAL_UNIT).name;
    drop(m);
    std::thread::sleep(Duration::from_millis(1500));

    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 8.0, |m| m.is_connected()));
    assert!(run(&mut m, 5.0, |m| m.pedal_ready), "a new app sees it");
    let seen = m.nam_in(slot as usize, PEDAL_UNIT).name; // the Pi keeps the first 19 letters, as for an amp
    assert!(!seen.is_empty() && name.starts_with(&seen), "by name: {seen}");
    run(&mut m, 1.0, |m| m.pi_out.is_some());
    assert_eq!(m.pi_out, Some(3), "the output level is the Pi's");
    assert!(slow() > 1.0 || m.fx[FX_DRIVE].p == [64, 64, 64, 0], "and the Pi heard the knobs too");
    println!("NAM pedal kept as \"{name}\"");
}

fn nam_pedal(block: usize) -> TonexIntent {
    let model = pod_midi::tonex::fx_encode_model(block, pod_midi::tonex::FX_DRIVE, 0);
    TonexIntent::PlayPiType { block, model, params: [64, 64, 64, 0], extra: [0, 0, 1, 0] }
}

/// The Pi's own modulation effects: chosen from another type, kept with the preset, back to an ordinary one.
#[test]
#[ignore = "needs a running pi_host with a card"]
fn a_lush_chorus_is_kept() {
    use pod_midi::tonex::{fx_encode_model, FX_MOD};
    use pod_midi::tonex_models::{pi_mod, PI_MODS};
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 2.0, |_| false);
    assert!(m.has_pi_mods());
    let slot = m.active_slot;
    m.apply(TonexIntent::SetFxModel { block: FX_MOD, model: 4 });
    m.apply(TonexIntent::SetFxEnable { block: FX_MOD, enabled: true });
    run(&mut m, 1.0, |_| false);
    for i in [2usize, 0, 3, 1] {
        let params = [40 + i as u8, 50, 64, 100];
        m.apply(TonexIntent::PlayPiType { block: FX_MOD, model: fx_encode_model(FX_MOD, FX_MOD, PI_MODS[i].0), params, extra: [0, 0, i as u8 + 1, 0] });
        let plays = |m: &TonexManager| pi_mod(m.fx[FX_MOD].model & 7, m.v16_extras.fx_ext_p[FX_MOD]);
        assert!(run(&mut m, 3.0, |m| plays(m) == Some(i)), "{}", PI_MODS[i].1);
        run(&mut m, 1.0, |_| false);
        assert_eq!(m.fx[FX_MOD].p, params, "its own start, whatever that type was set to");
        m.apply(TonexIntent::SetV16FxExtP { block: FX_MOD, params: [30, 90, i as u8 + 1, 127] });
        m.apply(TonexIntent::SaveSlot(slot));
        assert!(run(&mut m, 5.0, |m| !m.is_slot_dirty(slot)));
        m.apply(TonexIntent::SelectSlot(slot ^ 1));
        run(&mut m, 1.5, |_| false);
        m.apply(TonexIntent::SelectSlot(slot));
        run(&mut m, 1.5, |_| false);
        assert_eq!(plays(&m), Some(i));
        assert_eq!((m.fx[FX_MOD].p, m.v16_extras.fx_ext_p[FX_MOD]), (params, [30, 90, i as u8 + 1, 127]));
        assert!(!m.is_slot_dirty(slot));
    }
    println!("kept");
}

/// A reverb from a WAV: sent, played, kept with the preset and on the card, chosen again by a new app, removed.
/// `OPENRIG_PI_IRS` is a folder with WAVs; the first three are used.
#[test]
#[ignore = "needs a running pi_host with a card"]
fn a_reverb_file_is_kept() {
    use pod_midi::tonex_models::ir_reverb;
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    let dir = std::env::var("OPENRIG_PI_IRS").unwrap();
    let mut wavs: Vec<PathBuf> = std::fs::read_dir(dir).unwrap().map(|e| e.unwrap().path()).filter(|p| p.extension().is_some_and(|e| e == "wav")).collect();
    wavs.sort();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 2.0, |_| false);
    assert!(m.has_pi_irs() && m.pi_reverbs.list.is_empty());
    let slot = m.active_slot;
    m.apply(TonexIntent::SetFxEnable { block: FX_REVERB, enabled: true });
    m.apply(super::pi_reverbs::ir_reverb_intent(FX_REVERB, 0, 64));
    assert!(run(&mut m, 3.0, |m| m.ir_reverb(FX_REVERB) == Some(0)));
    for (k, wav) in wavs.iter().take(3).enumerate() {
        let t = Instant::now();
        m.apply(TonexIntent::LoadReverbFile { block: FX_REVERB, path: wav.clone() });
        assert!(m.error.is_none() && m.pi_reverbs.progress().is_some(), "{:?}", m.error);
        let ok = run(&mut m, 40.0, |m| m.pi_reverbs.progress().is_none() && m.pi_reverbs.list.len() == k + 1);
        assert!(ok, "{:?} {:?} {:?} {:?}", m.status, m.error, m.pi_reverbs.progress(), m.pi_reverbs.list);
        println!("{} in {:.1} s: {:?}", wav.display(), t.elapsed().as_secs_f32(), m.pi_reverbs.list[k]);
        assert_eq!(m.ir_reverb(FX_REVERB), Some(k as u8 + 1), "the new one plays");
        run(&mut m, 2.0, |_| false);
    }
    m.apply(TonexIntent::LoadReverbFile { block: FX_REVERB, path: wavs[1].clone() });
    assert!(run(&mut m, 40.0, |m| m.pi_reverbs.progress().is_none()));
    run(&mut m, 1.0, |_| false);
    assert_eq!((m.pi_reverbs.list.len(), m.ir_reverb(FX_REVERB)), (3, Some(2)), "the same file again keeps its number");
    m.apply(TonexIntent::SetFxParam { block: FX_REVERB, pidx: 0, value: 90 });
    m.apply(TonexIntent::SaveSlot(slot));
    assert!(run(&mut m, 5.0, |m| !m.is_slot_dirty(slot)));
    assert_eq!(m.presets_with_ir_reverb(2), 1);
    m.apply(TonexIntent::RemoveReverbFile(3));
    assert!(run(&mut m, 5.0, |m| m.pi_reverbs.list.len() == 2), "{:?}", m.error);
    let names: Vec<_> = m.pi_reverbs.list.clone();
    let other = u8::from(slot == 0);
    m.apply(TonexIntent::SelectSlot(other));
    run(&mut m, 2.0, |_| false);
    m.apply(TonexIntent::SelectSlot(slot));
    run(&mut m, 2.0, |_| false);
    assert_eq!((m.ir_reverb(FX_REVERB), m.fx[FX_REVERB].p[0], m.is_slot_dirty(slot)), (Some(2), 90, false));
    drop(m);
    std::thread::sleep(Duration::from_millis(1500));
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 8.0, |m| m.is_connected() && m.pi_reverbs.list.len() == 2), "a new app sees the library");
    assert_eq!(m.pi_reverbs.list, names);
    // A computer that doesn't know the preset asks first ("Save Pi to PC").
    m.apply(TonexIntent::PullSlotFromPedal(slot));
    assert!(run(&mut m, 5.0, |m| ir_reverb(0, m.v16_extras.fx_ext_p[FX_REVERB]) == Some(2)));
}

/// Two full amps and a reverb from a file: the NAM pedal goes to A2-Lite, and stays there.
#[test]
#[ignore = "needs a running pi_host with a card"]
fn a_third_full_capture_goes_lite_with_a_file_reverb() {
    use pod_midi::tonex::{FX_DRIVE, PEDAL_UNIT};
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    let nam = std::env::var("OPENRIG_PI_NAM").unwrap();
    let wav = std::fs::read_dir(std::env::var("OPENRIG_PI_IRS").unwrap()).unwrap().map(|e| e.unwrap().path()).find(|p| p.extension().is_some_and(|e| e == "wav")).unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 2.0, |_| false);
    let slot = m.active_slot;
    for unit in 0..2 {
        m.apply(TonexIntent::UploadCaptureFile { slot, nam_unit: unit, path: nam.clone() });
        run(&mut m, 2.0, |_| false);
    }
    m.apply(nam_pedal(FX_DRIVE));
    assert!(run(&mut m, 3.0, |m| m.nam_pedal_block() == Some(FX_DRIVE)));
    m.apply(TonexIntent::UploadCaptureFile { slot, nam_unit: PEDAL_UNIT, path: nam.clone() });
    assert!(run(&mut m, 5.0, |m| m.pedal_ready));
    run(&mut m, 1.0, |_| false);
    assert!(!m.nam_in(slot as usize, PEDAL_UNIT).lite, "three full ones are fine without it");
    m.apply(super::pi_reverbs::ir_reverb_intent(FX_REVERB, 0, 64));
    run(&mut m, 2.0, |_| false);
    assert!(!m.nam_in(slot as usize, PEDAL_UNIT).lite, "no file yet");
    m.apply(TonexIntent::LoadReverbFile { block: FX_REVERB, path: wav });
    assert!(run(&mut m, 40.0, |m| m.pi_reverbs.progress().is_none() && m.ir_reverb(FX_REVERB) == Some(1)));
    run(&mut m, 2.0, |_| false);
    assert!(m.nam_in(slot as usize, PEDAL_UNIT).lite && m.pedal_ready && m.error.is_none(), "{:?}", m.error);
    assert!(!m.nam_in(slot as usize, 0).lite && !m.nam_in(slot as usize, 1).lite, "the amps stay full");
    m.apply(TonexIntent::SetNamLite { unit: PEDAL_UNIT, lite: false });
    run(&mut m, 2.0, |_| false);
    assert!(m.nam_in(slot as usize, PEDAL_UNIT).lite, "stays");
    m.apply(TonexIntent::SaveSlot(slot));
    assert!(run(&mut m, 5.0, |m| !m.is_slot_dirty(slot)));
    // With an amp at A2-Lite it may be full again.
    m.apply(TonexIntent::SetNamLite { unit: 1, lite: true });
    run(&mut m, 2.0, |_| false);
    m.apply(TonexIntent::SetNamLite { unit: PEDAL_UNIT, lite: false });
    run(&mut m, 2.0, |_| false);
    assert!(!m.nam_in(slot as usize, PEDAL_UNIT).lite);
    m.apply(TonexIntent::RevertSlot(slot));
    run(&mut m, 3.0, |_| false);
    assert!(m.nam_in(slot as usize, PEDAL_UNIT).lite && !m.is_slot_dirty(slot));
}

/// The connection breaks while a file is on its way: it is sent again by itself.
#[test]
#[ignore = "needs a running pi_host"]
fn a_reverb_survives_a_broken_connection() {
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    let dir = std::env::var("OPENRIG_PI_IRS").unwrap();
    let wav = std::fs::read_dir(dir).unwrap().map(|e| e.unwrap().path()).max_by_key(|p| p.metadata().unwrap().len()).unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 2.0, |_| false);
    m.apply(super::pi_reverbs::ir_reverb_intent(FX_REVERB, 0, 64));
    run(&mut m, 1.0, |_| false);
    m.apply(TonexIntent::LoadReverbFile { block: FX_REVERB, path: wav });
    for _ in 0..2 {
        assert!(run(&mut m, 10.0, |m| m.is_connected() && m.pi_reverbs.progress().is_some_and(|p| p.0 > 0.2)));
        drop(std::net::TcpStream::connect(&addr).unwrap()); // another app takes the Pi, and goes
        assert!(run(&mut m, 10.0, |m| m.pi_reverbs.progress().is_some_and(|p| p.0 == 0.0)), "{:?}", m.error);
    }
    assert!(run(&mut m, 60.0, |m| m.pi_reverbs.progress().is_none()));
    assert!(m.pi_reverbs.failed.is_none(), "{:?}", m.pi_reverbs.failed);
    assert!(run(&mut m, 5.0, |m| m.ir_reverb(FX_REVERB) == Some(1) && m.pi_reverbs.list.len() == 1), "{:?} {:?}", m.ir_reverb(FX_REVERB), m.pi_reverbs.list);
}

/// Reverb files loaded and removed again and again, with other work going on.
#[test]
#[ignore = "needs a running pi_host"]
fn every_reverb_file_arrives() {
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    let dir = std::env::var("OPENRIG_PI_IRS").unwrap();
    let turns: usize = std::env::var("OPENRIG_PI_TURNS").ok().and_then(|v| v.parse().ok()).unwrap_or(60);
    let mut wavs: Vec<PathBuf> = std::fs::read_dir(dir).unwrap().map(|e| e.unwrap().path()).collect();
    wavs.sort();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 2.0, |_| false);
    m.apply(TonexIntent::SetFxEnable { block: FX_REVERB, enabled: true });
    m.apply(super::pi_reverbs::ir_reverb_intent(FX_REVERB, 0, 64));
    run(&mut m, 1.0, |_| false);
    for turn in 0..turns {
        let t = Instant::now();
        m.error = None;
        m.apply(TonexIntent::LoadReverbFile { block: FX_REVERB, path: wavs[turn * 7 % wavs.len()].clone() });
        run(&mut m, 0.02 * (turn % 9) as f64, |_| false);
        if turn % 3 == 0 {
            m.apply(TonexIntent::SelectSlot((turn % 4) as u8));
        }
        m.apply(TonexIntent::SetFxParam { block: FX_REVERB, pidx: 0, value: (turn % 128) as u8 });
        let ok = run(&mut m, 25.0, |m| m.pi_reverbs.progress().is_none());
        assert!(ok && m.error.is_none(), "turn {turn}: {:?} {:?} {:?} after {:?}", m.status, m.error, m.pi_reverbs.progress(), t.elapsed());
        if turn % 5 == 4 {
            let n = m.pi_reverbs.list.first().map_or(1, |i| i.number);
            m.apply(TonexIntent::RemoveReverbFile(n));
            assert!(run(&mut m, 10.0, |m| m.pi_reverbs.name(n).is_none()), "turn {turn}: removed {:?}", m.error);
        }
    }
    println!("{turns} files, {} there", m.pi_reverbs.list.len());
}

/// Effects from files on a Pi (`nettest.sh`, whose log is `OPENRIG_PI_LOG`): pairing, asking, installing, playing, one
/// that crashes, one that is too slow, removing. `OPENRIG_PI_FX` has phaser.rfx, bad1.rfx and bad2.rfx.
#[test]
#[ignore = "needs the emulated Pi"]
fn effects_are_installed() {
    use pod_midi::pi_admin as admin;
    use pod_midi::pi_fx::State;
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    let dir = PathBuf::from(std::env::var("OPENRIG_PI_FX").unwrap());
    let log = std::env::var("OPENRIG_PI_LOG").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 2.0, |_| false);
    assert!(m.has_pi_effects() && m.pi_effects.list.is_empty());
    m.apply(TonexIntent::SetFxEnable { block: FX_MOD, enabled: true });
    if m.bypass {
        m.apply(TonexIntent::ToggleBypass);
    }
    let load = |m: &mut TonexManager, file: &str| {
        m.apply(TonexIntent::ReadEffectFile { block: FX_MOD, path: dir.join(file) });
        assert!(m.pi_effects.ask.is_some() && m.pi_effects.busy().is_none(), "asks first: {:?}", m.error);
        m.apply(TonexIntent::InstallEffect(true));
        run(m, 20.0, |m| m.pi_effects.busy().is_none());
    };
    m.apply(TonexIntent::ReadEffectFile { block: FX_MOD, path: dir.join("phaser.rfx") });
    m.apply(TonexIntent::InstallEffect(false));
    assert!(m.pi_effects.busy().is_none() && m.pi_effects.ask.is_none(), "No means no");
    load(&mut m, "phaser.rfx");
    assert!(m.pi_effects.failed.as_deref().is_some_and(|f| f.contains("paired")), "not without pairing: {:?}", m.pi_effects.failed);
    let host = addr.split(':').next().unwrap();
    admin::show_code(host).unwrap();
    std::thread::sleep(Duration::from_secs(2));
    let text = String::from_utf8_lossy(&std::fs::read(&log).unwrap()).into_owned();
    let code = text.rsplit("code [").map(|t| t[..6].to_string()).find(|c| c.bytes().all(|b| b.is_ascii_digit())).unwrap();
    admin::pair(host, &crate::pi_menu::owner_key().unwrap(), &code).unwrap();

    load(&mut m, "phaser.rfx");
    assert!(run(&mut m, 5.0, |m| m.loaded_effect(FX_MOD) == Some(1)), "{:?} {:?}", m.pi_effects.failed, m.pi_effects.list);
    let f = m.pi_effects.get(1).unwrap().clone();
    assert_eq!((f.name.as_str(), f.knobs.len(), f.knobs[3].choices.len(), f.knobs[0].unit.as_str()), ("Stage Phaser", 6, 5, "Hz"));
    run(&mut m, 4.0, |_| false);
    assert_eq!(m.pi_effects.get(1).unwrap().state, State::Fine);
    m.apply(TonexIntent::SaveSlot(m.active_slot));
    run(&mut m, 2.0, |_| false);
    for (file, number, state) in [("bad1.rfx", 2, State::Crashed), ("bad2.rfx", 3, State::Slow)] {
        load(&mut m, file);
        assert!(run(&mut m, 40.0, |m| m.pi_effects.get(number).is_some_and(|f| f.state == state)), "{file}: {:?} {:?}", m.pi_effects.failed, m.pi_effects.list);
        println!("{file}: {:?}", m.pi_effects.get(number));
        assert!(m.is_connected());
    }
    m.apply(TonexIntent::RetryEffect(2));
    assert!(run(&mut m, 10.0, |m| m.pi_effects.get(2).unwrap().state == State::Fine), "tried again");
    m.apply(super::pi_effects::effect_intent(FX_MOD, &f, 64));
    run(&mut m, 2.0, |_| false);
    for n in [2, 3] {
        m.apply(TonexIntent::RemoveEffect(n));
        assert!(run(&mut m, 15.0, |m| m.pi_effects.busy().is_none() && m.pi_effects.get(n).is_none()));
    }
    assert_eq!((m.pi_effects.list.len(), m.loaded_effect(FX_MOD), m.pi_effects.list[0].state), (1, Some(1), State::Fine));
    // Several of one effect, each with its own settings, the button, and meters.
    load(&mut m, "rotary.rfx");
    assert!(run(&mut m, 15.0, |m| m.pi_effects.list.iter().any(|f| f.name == "Rotary Speaker")), "{:?} {:?}", m.pi_effects.failed, m.pi_effects.list);
    let n = m.pi_effects.list.iter().find(|f| f.name == "Rotary Speaker").unwrap().number;
    assert!(run(&mut m, 5.0, |m| m.loaded_effect(FX_MOD) == Some(n)));
    let f = m.pi_effects.get(n).unwrap().clone();
    assert!(f.knobs[0].is_button() && f.shows == ["Tubes", "Output"], "{f:?}");
    assert!(run(&mut m, 15.0, |m| m.pi_effects.show(FX_MOD).is_some()), "its meters");
    for block in [FX_GATE, FX_FILTER] {
        m.apply(super::pi_effects::effect_intent(block, &f, 127));
        assert!(run(&mut m, 5.0, |m| m.loaded_effect(block) == Some(n)));
        m.apply(TonexIntent::SetFxEnable { block, enabled: true });
        m.apply(TonexIntent::SetFxParam { block, pidx: 0, value: 127 });
        run(&mut m, 1.0, |_| false);
    }
    run(&mut m, 5.0, |_| false);
    // An emulated Pi can be too slow for them, and then it is stopped as it should be.
    let state = m.pi_effects.get(n).unwrap().state;
    println!("the rotary: {state:?}");
    assert!(m.is_connected() && matches!(state, State::Fine | State::Slow));
    println!("effects installed");
}

/// An answer the Pi sent just before an effect was chosen arrives after it: the effect stays. What the user chooses next wins.
#[test]
#[ignore = "needs a running pi_host with a card"]
fn a_late_answer_does_not_undo_an_effect() {
    use pod_midi::tonex::{fx_encode_model, FX_DYNEQ};
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    assert!(run(&mut m, 5.0, |m| m.pi_effects.get(1).is_some()));
    run(&mut m, 1.0, |_| false);
    let f = m.pi_effects.get(1).unwrap().clone();
    let old = (m.fx[FX_GATE].model, m.fx[FX_GATE].p);
    // The number, then the type with it.
    for back in [false, true] {
        m.apply(super::pi_effects::effect_intent(FX_GATE, &f, 64));
        assert!(run(&mut m, 4.0, |m| m.loaded_effect(FX_GATE) == Some(1)));
        m.v16_extras.fx_ext_p[FX_GATE] = [0; 4];
        if back {
            (m.fx[FX_GATE].model, m.fx[FX_GATE].p) = old;
        }
        assert!(run(&mut m, 4.0, |m| m.loaded_effect(FX_GATE) == Some(1)), "back: {back}");
        run(&mut m, 5.5, |_| false);
        assert_eq!(m.loaded_effect(FX_GATE), Some(1));
        m.apply(TonexIntent::SetFxModel { block: FX_GATE, model: old.0 });
        run(&mut m, 2.0, |_| false);
    }
    m.apply(super::pi_effects::effect_intent(FX_GATE, &f, 64));
    assert!(run(&mut m, 4.0, |m| m.loaded_effect(FX_GATE) == Some(1)));
    m.apply(TonexIntent::SetFxModel { block: FX_GATE, model: fx_encode_model(FX_GATE, FX_DYNEQ, 0) });
    run(&mut m, 5.0, |_| false);
    assert_eq!((m.loaded_effect(FX_GATE), m.fx[FX_GATE].model), (None, fx_encode_model(FX_GATE, FX_DYNEQ, 0)), "the user's choice");
}

/// v0.22 had loaded effects in Modulation 1. Such a preset moves to Extended FX and keeps its settings.
#[test]
#[ignore = "needs a running pi_host with a card"]
fn an_old_loaded_effect_moves_to_extended() {
    use pod_midi::tonex::{fx_encode_model, fx_sub_model, FXEXT_LOADED, FX_DYNEQ};
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    assert!(run(&mut m, 5.0, |m| m.pi_effects.get(1).is_some()));
    let slot = m.active_slot;
    for enabled in [true, false] {
        m.apply(TonexIntent::PlayPiType { block: FX_MOD, model: fx_encode_model(FX_MOD, FX_MOD, 0), params: [11, 22, 33, 44], extra: [55, 66, 21, 77] });
        m.apply(TonexIntent::SetFxEnable { block: FX_MOD, enabled });
        let there = |m: &TonexManager| fx_effective_block(FX_MOD, m.fx[FX_MOD].model) == FX_DYNEQ && fx_sub_model(FX_MOD, m.fx[FX_MOD].model) == FXEXT_LOADED && m.loaded_effect(FX_MOD) == Some(1);
        assert!(run(&mut m, 6.0, |m| there(m)), "{:?} {:?}", m.fx[FX_MOD], m.status);
        run(&mut m, 2.0, |_| false);
        assert_eq!((m.fx[FX_MOD].p, m.v16_extras.fx_ext_p[FX_MOD], m.fx[FX_MOD].enabled), ([11, 22, 33, 44], [55, 66, 21, 77], enabled));
        m.apply(TonexIntent::SaveSlot(slot));
        assert!(run(&mut m, 5.0, |m| !m.is_slot_dirty(slot)));
        m.apply(TonexIntent::SelectSlot(u8::from(slot == 0)));
        run(&mut m, 2.0, |_| false);
        m.apply(TonexIntent::SelectSlot(slot));
        run(&mut m, 2.0, |_| false);
        assert!(there(&m) && !m.is_slot_dirty(slot) && m.fx[FX_MOD].enabled == enabled, "it stays");
    }
}

/// The same over a line that stalls or breaks while the effect is on its way: it still ends up playing.
#[test]
#[ignore = "needs the emulated Pi behind a bad line"]
fn an_effect_survives_a_bad_line() {
    use pod_midi::pi_admin as admin;
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 8.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 3.0, |_| false);
    let host = addr.split(':').next().unwrap();
    let key = crate::pi_menu::owner_key().unwrap();
    admin::show_code(host).unwrap();
    std::thread::sleep(Duration::from_secs(2));
    let text = String::from_utf8_lossy(&std::fs::read(std::env::var("OPENRIG_PI_LOG").unwrap()).unwrap()).into_owned();
    let code = text.rsplit("code [").map(|t| t[..6].to_string()).find(|c| c.bytes().all(|b| b.is_ascii_digit())).unwrap();
    admin::pair(host, &key, &code).unwrap();
    // Another type plays there, as the user had it.
    m.apply(TonexIntent::SetFxModel { block: FX_MOD, model: pod_midi::tonex::fx_encode_model(FX_MOD, FX_MOD, 2) });
    m.apply(TonexIntent::SetFxEnable { block: FX_MOD, enabled: true });
    run(&mut m, 2.0, |_| false);
    let before = m.fx[FX_MOD].model;
    m.apply(TonexIntent::ReadEffectFile { block: FX_MOD, path: PathBuf::from(std::env::var("OPENRIG_PI_FX").unwrap()).join("phaser.rfx") });
    m.apply(TonexIntent::InstallEffect(true));
    let t = Instant::now();
    let mut last = String::new();
    while t.elapsed() < Duration::from_secs(45) {
        run(&mut m, 0.05, |_| false);
        let now = format!("connected {} busy {:?} listed {} model {} loaded {:?} status {:?} failed {:?}", m.is_connected(), m.pi_effects.busy(), m.pi_effects.list.len(), m.fx[FX_MOD].model, m.loaded_effect(FX_MOD), m.status, m.pi_effects.failed);
        if now != last {
            println!("{:5.2} {now}", t.elapsed().as_secs_f32());
            last = now;
        }
    }
    assert_eq!(m.loaded_effect(FX_MOD), Some(1), "was {before}");
    // What the Pi itself plays, not only what the app shows.
    m.handle_disconnect();
    assert!(run(&mut m, 10.0, |m| m.is_connected()));
    run(&mut m, 4.0, |_| false);
    assert_eq!(m.loaded_effect(FX_MOD), Some(1), "on the Pi");
}

/// `OPENRIG_PI_PHASE=1` installs an effect that hangs the Pi (`bad3.rfx`) and saves it in the preset; start the Pi again
/// with the same card, then `2`: it is left out and the Pi plays. Run it with the app's folder kept.
#[test]
#[ignore = "needs the emulated Pi, twice"]
fn a_hanging_effect_is_left_out() {
    use pod_midi::pi_admin as admin;
    use pod_midi::pi_fx::State;
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 2.0, |_| false);
    if std::env::var("OPENRIG_PI_PHASE").unwrap() == "2" {
        assert!(run(&mut m, 10.0, |m| m.pi_effects.get(1).is_some_and(|f| f.state == State::Aside)), "{:?}", m.pi_effects.list);
        run(&mut m, 5.0, |_| false);
        assert!(m.is_connected() && !m.bypass, "it plays without the effect");
        return;
    }
    let host = addr.split(':').next().unwrap();
    admin::show_code(host).unwrap();
    std::thread::sleep(Duration::from_secs(2));
    let text = String::from_utf8_lossy(&std::fs::read(std::env::var("OPENRIG_PI_LOG").unwrap()).unwrap()).into_owned();
    let code = text.rsplit("code [").map(|t| t[..6].to_string()).find(|c| c.bytes().all(|b| b.is_ascii_digit())).unwrap();
    admin::pair(host, &crate::pi_menu::owner_key().unwrap(), &code).unwrap();
    m.apply(TonexIntent::ReadEffectFile { block: FX_MOD, path: PathBuf::from(std::env::var("OPENRIG_PI_FX").unwrap()).join("bad3.rfx") });
    m.apply(TonexIntent::InstallEffect(true));
    assert!(run(&mut m, 10.0, |m| m.loaded_effect(FX_MOD) == Some(1)), "{:?}", m.pi_effects.failed);
    m.apply(TonexIntent::SaveSlot(m.active_slot));
    run(&mut m, 1.0, |_| false);
    m.apply(TonexIntent::SetFxEnable { block: FX_MOD, enabled: true });
    if m.bypass {
        m.apply(TonexIntent::ToggleBypass);
    }
    m.apply(TonexIntent::SaveSlot(m.active_slot));
    println!("lost it: {}", run(&mut m, 25.0, |m| !m.is_connected()));
}

/// A preset is loaded, changed a lot (a split, two loaded effects), and the result kept in another place: that one has
/// all of it, and the first one is as it was, in the app and on the Pi.
#[test]
#[ignore = "needs a running pi_host with a card"]
fn an_edited_preset_is_saved_elsewhere() {
    use pod_midi::tonex::{fx_encode_model, FXEXT_LOADED, FX_DYNEQ};
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 4.0, |_| false);
    if m.bypass {
        m.apply(TonexIntent::ToggleBypass);
        run(&mut m, 0.5, |_| false);
    }
    let loaded = |b: usize| fx_encode_model(b, FX_DYNEQ, FXEXT_LOADED);
    let mut wrong = Vec::new();
    for dst in std::env::var("DST").unwrap_or("9,1".into()).split(',').map(|s| s.parse::<u8>().unwrap()) {
        m.apply(TonexIntent::SelectSlot(0));
        run(&mut m, 2.0, |_| false);
        if let Ok(nam) = std::env::var("OPENRIG_PI_NAM") {
            m.apply(TonexIntent::UploadCaptureFile { slot: 0, nam_unit: 0, path: nam });
            run(&mut m, 5.0, |_| false);
            m.apply(TonexIntent::SetNamLite { unit: 0, lite: false });
            run(&mut m, 2.0, |_| false);
        }
        m.apply(TonexIntent::PlayPiType { block: FX_MOD, model: loaded(FX_MOD), params: [11, 22, 127, 44], extra: [55, 66, 21, 77] });
        run(&mut m, 1.2, |_| false);
        m.apply(TonexIntent::SetFxEnable { block: FX_MOD, enabled: true });
        run(&mut m, 1.2, |_| false);
        m.apply(TonexIntent::SaveSlot(0));
        run(&mut m, 2.0, |_| false);
        let first_sound = m.live_snapshot();
        // changed
        run(&mut m, 1.2, |_| false);
        m.apply(TonexIntent::PlayPiType { block: FX_MOD, model: loaded(FX_MOD), params: [1, 2, 127, 4], extra: [5, 6, 22, 7] });
        run(&mut m, 1.2, |_| false);
        m.apply(TonexIntent::PlayPiType { block: FX_MOD2, model: loaded(FX_MOD2), params: [9, 8, 126, 6], extra: [5, 4, 23, 2] });
        run(&mut m, 1.2, |_| false);
        m.apply(TonexIntent::SetFxEnable { block: FX_MOD2, enabled: true });
        run(&mut m, 1.2, |_| false);
        let mut sp = m.split;
        (sp.enabled, sp.blend_cc, sp.level_a) = (true, 40, 80);
        run(&mut m, 1.2, |_| false);
        m.apply(TonexIntent::SetSplitCfg(sp));
        run(&mut m, 1.2, |_| false);
        m.apply(TonexIntent::SetBlockLane { block: FX_MOD, lane: 1 });
        run(&mut m, 1.2, |_| false);
        m.apply(TonexIntent::SetBlockLane { block: FX_MOD2, lane: 2 });
        run(&mut m, 1.2, |_| false);
        m.apply(TonexIntent::SetFxParam { block: FX_REVERB, pidx: 0, value: 91 });
        m.apply(TonexIntent::SetNamLite { unit: 0, lite: true }); // a capture that only this one has
        run(&mut m, 2.5, |_| false);
        let edited_sound = m.live_snapshot();
        assert!(plays(&m, false));
        assert!(m.is_slot_dirty(0) && edited_sound != first_sound);
        m.apply(TonexIntent::DuplicateSlot { src_slot: 0, dst_setlist: m.active_setlist, dst_slot: dst, name: "A copy".into() });
        run(&mut m, 3.0, |_| false);
        println!("-- copy to {dst}: plays {}, name {:?}, status {:?}, error {:?}, dirty 0: {} dst: {}", m.active_slot, m.presets()[dst as usize].name, m.status, m.error, m.is_slot_dirty(0), m.is_slot_dirty(dst));
        let same = |a: &SavedSnapshot, b: &SavedSnapshot| { let mut a = a.clone(); a.slot = b.slot; a == *b };
        let mut check = |m: &TonexManager, what: &str, slot: u8, want: &SavedSnapshot| {
            let have = m.live_snapshot();
            if m.active_slot != slot || !same(want, &have) {
                let (a, b) = (format!("{want:#?}"), format!("{have:#?}"));
                let d: Vec<_> = a.lines().zip(b.lines()).filter(|(x, y)| x != y).take(6).map(|(x, y)| format!("{} / {}", x.trim(), y.trim())).collect();
                wrong.push(format!("copy to {dst}, {what}: slot {} want {slot}: {d:?}", m.active_slot));
            }
            if m.is_slot_dirty(slot) { wrong.push(format!("copy to {dst}, {what}: slot {slot} counts as edited")); }
        };
        check(&m, "at once", dst, &edited_sound);
        assert!(plays(&m, false), "the smaller amp went along");
        if let Ok(log) = std::env::var("OPENRIG_PI_LOG") {
            let t = std::fs::read_to_string(log).unwrap();
            assert!(!t.rsplit("plays [").next().unwrap().starts_with("00000000"), "an amp plays at once");
        }
        for round in 0..2 {
            m.apply(TonexIntent::SelectSlot(0));
            run(&mut m, 2.5, |_| false);
            check(&m, &format!("the first one, round {round}"), 0, &first_sound);
            assert!(plays(&m, true), "the first one has its amp, {}%", m.cpu_pct);
            m.apply(TonexIntent::SelectSlot(dst));
            run(&mut m, 2.5, |_| false);
            check(&m, &format!("the new one, round {round}"), dst, &edited_sound);
            assert!(plays(&m, false), "the new one has its own, {}%", m.cpu_pct);
        }
        m.apply(TonexIntent::SelectSlot(0));
        run(&mut m, 4.0, |_| false);
        // the app is closed, and another one on another computer asks the Pi
        for (what, slot, want) in [("the first one, asked from the Pi", 0, &first_sound), ("the new one, asked from the Pi", dst, &edited_sound)] {
            m.apply(TonexIntent::SelectSlot(slot));
            run(&mut m, 2.0, |_| false);
            m.fx = Default::default();
            m.split = Default::default();
            m.unsaved_drafts = vec![None; MAX_NUM_SLOTS];
            m.draft_replayed_slot = None;
            let _ = m.device.as_mut().unwrap().request_fx_state();
            let _ = m.device.as_mut().unwrap().request_slot_state(slot);
            run(&mut m, 2.0, |_| false);
            if (m.fx, m.split) != (want.fx, want.split) { wrong.push(format!("copy to {dst}, {what}: fx same {} split same {}", m.fx == want.fx, m.split == want.split)); }
        }
    }
    println!("{}", wrong.join("\n"));
    assert!(wrong.is_empty());
}

/// After an_edited_preset_is_saved_elsewhere (`DST=9`) with the same card: the Pi started again, and another computer.
#[test]
#[ignore = "needs a pi_host with the card of an_edited_preset_is_saved_elsewhere"]
fn both_are_there_after_a_restart() {
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let mut m = TonexManager::new(egui::Context::default());
    m.keep_bank_files = true;
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 4.0, |_| false);
    for (slot, split, mod_params, first_sound) in [(0u8, false, [11, 22, 127, 44], false), (9, true, [1, 2, 127, 4], true)] {
        m.apply(TonexIntent::SelectSlot(slot));
        run(&mut m, 2.5, |_| false);
        assert_eq!((m.active_slot, m.split.enabled, m.fx[FX_MOD].p, m.fx[FX_MOD2].p == [9, 8, 126, 6]), (slot, split, mod_params, first_sound));
        assert!(m.nam1_ready);
        // what the Pi has for it, asked anew
        let _ = m.device.as_mut().unwrap().get_v16_bulk_extras(Some(slot));
        run(&mut m, 1.0, |_| false);
        let e = m.pedal_stored[slot as usize].as_ref().unwrap().v16_extras.fx_ext_p;
        assert_eq!((e[FX_MOD], e[FX_MOD2]), if first_sound { ([5, 6, 22, 7], [5, 4, 23, 2]) } else { ([55, 66, 21, 77], e[FX_MOD2]) }, "slot {slot}");
    }
    assert_eq!((m.split.blend_cc, m.split.level_a), (40, 80));
}

/// The app is closed with unsaved edits and opened again (after an update, say): they are there, and "Save as" keeps them.
#[test]
#[ignore = "needs a running pi_host with a card"]
fn edits_from_before_an_update_are_saved_elsewhere() {
    use pod_midi::tonex::{fx_encode_model, FXEXT_LOADED, FX_DYNEQ};
    let addr = std::env::var("OPENRIG_PI_ADDR").unwrap();
    crate::window_pedal::be_the_pi_window();
    crate::pi_window::set_address(pod_midi::net::parse_address(&addr).unwrap());
    let open = || {
        let mut m = TonexManager::new(egui::Context::default());
        m.keep_bank_files = true;
        m
    };
    let mut m = open();
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 4.0, |_| false);
    let slot = 3;
    m.apply(TonexIntent::SelectSlot(slot));
    run(&mut m, 2.5, |_| false);
    m.apply(TonexIntent::SaveSlot(slot)); // app and Pi have different factory presets here
    run(&mut m, 2.0, |_| false);
    let first_sound = m.live_snapshot();
    assert!(!m.is_slot_dirty(slot));
    for (block, extra) in [(FX_MOD, [5, 6, 22, 7]), (FX_MOD2, [5, 4, 23, 2])] {
        m.apply(TonexIntent::PlayPiType { block, model: fx_encode_model(block, FX_DYNEQ, FXEXT_LOADED), params: [9, 8, 126, 6], extra });
        run(&mut m, 1.2, |_| false);
        m.apply(TonexIntent::SetFxEnable { block, enabled: true });
        run(&mut m, 1.2, |_| false);
        m.apply(TonexIntent::SetBlockLane { block, lane: if block == FX_MOD { 1 } else { 2 } });
        run(&mut m, 1.2, |_| false);
    }
    m.apply(TonexIntent::SetSplitCfg(TonexSplitCfg { enabled: true, blend_cc: 40, ..m.split }));
    run(&mut m, 2.0, |_| false);
    let edited_sound = m.live_snapshot();
    let (file, bank) = (m.draft_file(), m.setlists.clone());
    drop(m);
    std::thread::sleep(Duration::from_secs(2));
    let mut m = open();
    m.setlists = bank;
    m.restore_drafts(file);
    m.try_connect();
    assert!(run(&mut m, 6.0, |m| m.is_connected()), "{:?}", m.error);
    run(&mut m, 5.0, |_| false);
    assert_eq!((m.active_slot, m.live_snapshot() == edited_sound, m.is_slot_dirty(slot)), (slot, true, true), "the edits are back");
    m.apply(TonexIntent::OpenSaveAs(None));
    assert!(m.dup_modal.as_ref().is_some_and(|d| d.save_as && d.src_slot == slot && d.replace.is_none()));
    m.dup_modal = None;
    m.apply(TonexIntent::DuplicateSlot { src_slot: slot, dst_setlist: m.active_setlist, dst_slot: 12, name: "A copy".into() });
    run(&mut m, 3.0, |_| false);
    let is = |m: &TonexManager, s: u8, want: &SavedSnapshot| {
        let have = SavedSnapshot { slot: want.slot, ..m.live_snapshot() };
        let (a, b) = (format!("{want:#?}"), format!("{have:#?}"));
        let d: Vec<_> = a.lines().zip(b.lines()).filter(|(x, y)| x != y).take(6).collect();
        assert!(m.active_slot == s && have == *want && !m.is_slot_dirty(s), "slot {s} plays {}, edited {}: {d:?}", m.active_slot, m.is_slot_dirty(s));
    };
    is(&m, 12, &edited_sound);
    for (s, want) in [(slot, &first_sound), (12, &edited_sound), (slot, &first_sound)] {
        m.apply(TonexIntent::SelectSlot(s));
        run(&mut m, 2.5, |_| false);
        is(&m, s, want);
    }
    assert!(m.slot_holds_a_preset(12) && m.slot_holds_a_preset(slot) && !m.slot_holds_a_preset(40));
}
