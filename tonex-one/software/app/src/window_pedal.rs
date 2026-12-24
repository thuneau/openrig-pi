//! One OpenRig window per pedal (multi-instance). Every window is a whole OpenRig of its own,
//! with its own setlists, settings and everything else, for one pedal: any mix of models, two of
//! the same model too.
//!
//! - **Which pedal:** chip IDs (`tonex_sdp::units`, from the USB serial of firmware v1.3.74-pedal.5
//!   and later, and PING bytes 26..41). Pedals without one (older firmware, IK's firmware, the
//!   loader) all belong to the first pedal's window.
//! - **Whose data:** the first pedal keeps the app's folder as it always was ([`Profile::Base`]); its
//!   chip ID is written to `primary_pedal.txt` there the first time a window sees it. Every other
//!   pedal gets `pedals/<chip id>/` (`pod_store::set_pedal_profile`).
//! - **One window per pedal:** a window claims its profile with core's cross-process device lock
//!   (`openrig_core::device_claim`). A new window takes the first free one, the first pedal's
//!   first ([`candidates`]); `--pedal <chip id>` asks for one. With every plugged-in pedal taken it
//!   brings the open window forward and exits, as the app always did.
//! - **The right ports:** the window connects to pedal after pedal (`TonexMidi::connect_nth`) until
//!   PING names one it [`accepts`].

use openrig_core::device_claim::{self as claim, DeviceClaimGuard};
use std::sync::{Mutex, OnceLock};
use tonex_sdp::units::{chip_uid_hex, chip_uid_of_serial, openrig_units};

/// The command-line switch that opens a window for one pedal: `--pedal <chip id hex>`.
pub const PEDAL_ARG: &str = "--pedal";
const CLAIM_PREFIX: &str = "openrig-tonex-one:";
const PRIMARY_FILE: &str = "primary_pedal.txt";
const PI_FOLDER: &str = "raspberry-pi";
/// Opens the Raspberry Pi's window: `--pi`, or `--pi <address>`. A program file whose name starts with
/// "OpenRig-Pi" does so by itself.
pub const PI_ARG: &str = "--pi";

/// Whose data a window has.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Profile {
    /// The app's own folder: the first pedal (and any pedal that doesn't report a chip ID).
    Base,
    /// `pedals/<chip id>`: one more pedal.
    Pedal(u64),
    /// `pedals/raspberry-pi`: OpenRig on a Raspberry Pi, over the network ([`crate::pi_window`]).
    Pi,
}

impl Profile {
    /// The cross-process lock name for this profile.
    pub fn claim_key(self) -> String {
        match self {
            Profile::Base => format!("{CLAIM_PREFIX}base"),
            Profile::Pedal(uid) => format!("{CLAIM_PREFIX}{}", chip_uid_hex(uid)),
            Profile::Pi => format!("{CLAIM_PREFIX}{PI_FOLDER}"),
        }
    }
}

static WINDOW: OnceLock<Profile> = OnceLock::new();
static GUARD: Mutex<Option<DeviceClaimGuard>> = Mutex::new(None);

/// This window's profile ([`Profile::Base`] until [`claim_window`] ran, and in screenshot runs).
pub fn profile() -> Profile {
    WINDOW.get().copied().unwrap_or(Profile::Base)
}

/// The profile `uid`'s data lives in.
pub fn profile_of(uid: Option<u64>, primary: Option<u64>) -> Profile {
    match (uid, primary) {
        (Some(u), Some(p)) if u != p => Profile::Pedal(u),
        (Some(u), None) => Profile::Pedal(u),
        _ => Profile::Base,
    }
}

/// The profiles a new window tries, in order. `requested` (`--pedal`) alone when given. Otherwise
/// the first pedal's window first: when that pedal is plugged in, when a pedal without a chip ID
/// is, when no first pedal is known yet, or when nothing is plugged in; then every other pedal,
/// by chip ID.
pub fn candidates(requested: Option<u64>, plugged: &[Option<u64>], primary: Option<u64>) -> Vec<Profile> {
    if let Some(r) = requested {
        return vec![if Some(r) == primary { Profile::Base } else { Profile::Pedal(r) }];
    }
    let mut out = Vec::new();
    let base_first = plugged.is_empty()
        || primary.is_none()
        || plugged.iter().any(|u| u.is_none() || *u == primary);
    if base_first {
        out.push(Profile::Base);
    }
    for &uid in plugged.iter().flatten() {
        let p = profile_of(Some(uid), primary);
        if !out.contains(&p) {
            out.push(p);
        }
    }
    out
}

/// Is the pedal PING calls `uid` this window's? A pedal window takes only its own. The first
/// pedal's window takes its pedal and any pedal without a chip ID; while no first pedal is known
/// yet, any pedal no other window has claimed (`claimed_elsewhere`).
pub fn accepts(profile: Profile, uid: Option<u64>, primary: Option<u64>, claimed_elsewhere: impl Fn(&str) -> bool) -> bool {
    match (profile, uid, primary) {
        (Profile::Pedal(t), u, _) => u == Some(t),
        (Profile::Pi, _, _) => false, // it never looks at USB
        (Profile::Base, None, _) => true,
        (Profile::Base, Some(u), Some(p)) => u == p,
        (Profile::Base, Some(u), None) => !claimed_elsewhere(&Profile::Pedal(u).claim_key()),
    }
}

/// [`accepts`] for this window, against the other windows' locks.
pub fn window_accepts(uid: Option<u64>) -> bool {
    let own = profile().claim_key();
    accepts(profile(), uid, primary(), |key| claim::is_claimed_elsewhere(key, Some(&own)))
}

/// The first pedal's chip ID, once a window has seen it.
pub fn primary() -> Option<u64> {
    let text = std::fs::read_to_string(pod_store::base_data_dir().join(PRIMARY_FILE)).ok()?;
    chip_uid_of_serial(text.trim())
}

/// The first pedal's window met its pedal: from now on its chip ID owns the app's own folder.
/// Writes once; later calls change nothing.
pub fn note_primary(uid: u64) {
    if profile() != Profile::Base || primary().is_some() {
        return;
    }
    let dir = pod_store::base_data_dir();
    let _ = std::fs::create_dir_all(&dir);
    let _ = std::fs::write(dir.join(PRIMARY_FILE), chip_uid_hex(uid));
}

#[cfg(test)]
pub(crate) fn be_the_pi_window() {
    let _ = WINDOW.set(Profile::Pi);
}

/// This window is the Raspberry Pi's.
pub fn is_pi() -> bool {
    profile() == Profile::Pi
}

fn pi_requested() -> bool {
    std::env::args().any(|a| a == PI_ARG)
        || std::env::current_exe()
            .ok()
            .and_then(|p| p.file_stem().map(|s| s.to_string_lossy().to_lowercase()))
            .is_some_and(|s| s.starts_with("openrig-pi"))
}

/// `--pedal <chip id>` from the command line.
fn requested_pedal() -> Option<u64> {
    let mut args = std::env::args().skip_while(|a| a != PEDAL_ARG).skip(1);
    args.next().and_then(|v| chip_uid_of_serial(&v))
}

/// Picks and locks this window's profile, and points the data folder at it. Call first thing at
/// start-up, before anything reads the data folder. `false`: every plugged-in pedal already has
/// its window (that window is brought forward) and this process should exit.
pub fn claim_window(window_title_match: &str) -> bool {
    if pi_requested() {
        let Some(guard) = claim::try_claim(&Profile::Pi.claim_key()) else {
            claim::focus_device_window(crate::app::PI_PRODUCT_NAME);
            return false;
        };
        pod_store::set_pedal_profile(PI_FOLDER);
        let _ = WINDOW.set(Profile::Pi);
        if let Ok(mut g) = GUARD.lock() {
            *g = Some(guard);
        }
        return true;
    }
    let plugged: Vec<Option<u64>> = openrig_units().into_iter().map(|u| u.chip_uid).collect();
    for p in candidates(requested_pedal(), &plugged, primary()) {
        if let Some(guard) = claim::try_claim(&p.claim_key()) {
            if let Profile::Pedal(uid) = p {
                pod_store::set_pedal_profile(&chip_uid_hex(uid));
            }
            let _ = WINDOW.set(p);
            if let Ok(mut g) = GUARD.lock() {
                *g = Some(guard);
            }
            return true;
        }
    }
    claim::focus_device_window(window_title_match);
    false
}

/// What the Pedals menu and the title need, kept fresh by [`start_watch`] off the UI thread.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Others {
    /// Plugged-in pedals with no window yet, by chip ID.
    pub free: Vec<u64>,
    /// More than one OpenRig pedal is plugged in (this window's included).
    pub several: bool,
}

static OTHERS: Mutex<Option<Others>> = Mutex::new(None);

/// The latest [`Others`] (empty until the watch's first look).
pub fn others() -> Others {
    OTHERS.lock().ok().and_then(|o| o.clone()).unwrap_or_default()
}

/// Looks at USB every 2 s on its own thread (a device list and a lock probe: a few ms, never on
/// the UI thread) and wakes the UI when the answer changes. Desktop only; once per process.
pub fn start_watch(ctx: &eframe::egui::Context) {
    static STARTED: std::sync::Once = std::sync::Once::new();
    if cfg!(target_os = "android") {
        return;
    }
    let ctx = ctx.clone();
    STARTED.call_once(|| {
        let _ = std::thread::Builder::new().name("pedal-watch".into()).spawn(move || loop {
            let now = Others { several: openrig_units().len() > 1, free: free_pedals() };
            let changed = OTHERS.lock().map(|mut o| (o.as_ref() != Some(&now)).then(|| *o = Some(now)).is_some()).unwrap_or(false);
            if changed {
                ctx.request_repaint();
            }
            std::thread::sleep(std::time::Duration::from_secs(2));
        });
    });
}

/// The window title's document part for this window's pedal (branding: `<doc> · <Product> …`):
/// its name, when telling pedals apart matters (another pedal plugged in, or a pedal window).
pub fn title_doc(model: Option<&str>, uid: Option<u64>, others: &Others) -> Option<String> {
    let uid = uid?;
    (others.several || matches!(profile(), Profile::Pedal(_))).then(|| pedal_label(model.unwrap_or("Pedal"), uid))
}

/// Switches this window to pedal `uid`: opens its window, then closes this one (each window is
/// its own process, so its data is saved and its lock released on the way out).
pub fn switch_to(ctx: &eframe::egui::Context, uid: u64) {
    if open_window_for(uid).is_ok() {
        ctx.send_viewport_cmd(eframe::egui::ViewportCommand::Close);
    }
}

/// The other pedals plugged in that have no window yet, by chip ID: what "Open another pedal" offers.
fn free_pedals() -> Vec<u64> {
    let own = profile().claim_key();
    let primary = primary();
    openrig_units()
        .into_iter()
        .filter_map(|u| u.chip_uid)
        .filter(|&uid| {
            let key = profile_of(Some(uid), primary).claim_key();
            key != own && !claim::is_claimed_elsewhere(&key, Some(&own))
        })
        .collect()
}

/// Opens a new OpenRig window for pedal `uid` (a new process: each window is a whole app).
pub fn open_window_for(uid: u64) -> std::io::Result<()> {
    let exe = std::env::current_exe()?;
    std::process::Command::new(exe).arg(PEDAL_ARG).arg(chip_uid_hex(uid)).spawn().map(|_| ())
}

/// A short name for pedal `uid` in titles and menus: its model and the last 4 digits of its chip ID.
pub fn pedal_label(model: &str, uid: u64) -> String {
    let hex = chip_uid_hex(uid);
    format!("{model} …{}", &hex[hex.len() - 4..])
}

#[cfg(test)]
mod tests {
    use super::*;
    use Profile::{Base, Pedal};

    #[test]
    fn the_first_pedal_keeps_the_apps_own_folder() {
        assert_eq!(profile_of(Some(7), Some(7)), Base);
        assert_eq!(profile_of(Some(8), Some(7)), Pedal(8));
        assert_eq!(profile_of(None, Some(7)), Base, "older firmware: the first window");
    }

    #[test]
    fn a_new_window_takes_the_first_pedal_then_the_others() {
        assert_eq!(candidates(None, &[], None), vec![Base], "nothing plugged in");
        assert_eq!(candidates(None, &[Some(9), Some(7)], Some(7)), vec![Base, Pedal(9)]);
        assert_eq!(candidates(None, &[Some(9), Some(8)], Some(7)), vec![Pedal(9), Pedal(8)], "first pedal unplugged");
        assert_eq!(candidates(None, &[Some(9), None], Some(7)), vec![Base, Pedal(9)], "older firmware is the first's");
        assert_eq!(candidates(None, &[Some(9), Some(8)], None), vec![Base, Pedal(9), Pedal(8)], "no first pedal yet");
        assert_eq!(candidates(Some(9), &[Some(9), Some(7)], Some(7)), vec![Pedal(9)], "--pedal");
        assert_eq!(candidates(Some(7), &[], Some(7)), vec![Base], "--pedal for the first pedal");
    }

    #[test]
    fn a_window_only_takes_its_own_pedal() {
        let none_claimed = |_: &str| false;
        assert!(accepts(Pedal(9), Some(9), Some(7), none_claimed));
        assert!(!accepts(Pedal(9), Some(7), Some(7), none_claimed));
        assert!(!accepts(Pedal(9), None, Some(7), none_claimed), "no chip ID: not this one's");
        assert!(accepts(Base, Some(7), Some(7), none_claimed));
        assert!(!accepts(Base, Some(9), Some(7), none_claimed));
        assert!(accepts(Base, None, Some(7), none_claimed));
        // No first pedal yet: any pedal no other window has.
        let nine_taken = |k: &str| k == Pedal(9).claim_key();
        assert!(!accepts(Base, Some(9), None, nine_taken));
        assert!(accepts(Base, Some(8), None, nine_taken));
    }

    #[test]
    fn pedal_labels_end_in_the_chip_ids_last_digits() {
        assert_eq!(pedal_label("ToneX Pedal", 0x1F48_71D7_68E2_B989), "ToneX Pedal …B989");
        assert_eq!(Pedal(0xB989).claim_key(), "openrig-tonex-one:000000000000B989");
    }
}
