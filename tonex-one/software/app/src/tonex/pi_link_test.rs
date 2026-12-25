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
