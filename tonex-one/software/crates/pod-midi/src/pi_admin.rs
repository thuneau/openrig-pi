//! Looking after a Raspberry Pi with OpenRig: status, pairing, WiFi, versions and restarts, over the
//! signed HTTP commands of `raspberry-pi/remote.h`. Everything here blocks: off the UI thread.

use ed25519_compact::{KeyPair, Noise, Seed};
use std::io::{Read, Write};
use std::net::TcpStream;
use std::time::Duration;

pub type Res<T> = Result<T, String>;

const UPLOAD: u8 = 12;
const TRIAL: u8 = 13;
const ROLLBACK: u8 = 14;
const WIFI: u8 = 17;
const KEEP: u8 = 18;
const RESTART: u8 = 19;
const PAIR: u8 = 20;
const HELLO: u8 = 21;
const AUDIO: u8 = 22;
const CORES: u8 = 23;
const EFFECT: u8 = 24;
const EFFECT_OFF: u8 = 25;
/// In every Pi 4 image.
const IMAGE_MARK: &[u8] = b"OpenRigPi4:image:v1";
/// What the Pi takes in one upload.
const IMAGE_MAX: usize = 2 * 1024 * 1024;

#[derive(Debug, Clone, Default, PartialEq, serde::Deserialize)]
#[serde(default)]
pub struct PiStatus {
    pub version: String,
    /// Running a new version once: switching off goes back to the installed one.
    pub trial: u8,
    pub staged: u8,
    /// Tenths of a percent of the audio core.
    pub load: u32,
    /// The slowest audio block and the longest job between two, in us.
    pub max: u32,
    pub between: u32,
    /// Why it refused the last effect.
    pub fxwhy: String,
    pub late: u32,
    pub underruns: u32,
    pub dropped: u32,
    pub celsius: u32,
    pub mhz: u32,
    /// "cable", "wifi" or "none".
    pub net: String,
    pub wifi: String,
    pub wifiname: String,
    pub store: String,
    /// Cores for the captures, 1 or 2 (0 = before v0.11.0), and whether both had work just now.
    pub cores: u8,
    pub shared: u8,
    /// Time per audio block in us (0 = before v0.12.0: 1000).
    pub block: u32,
}

impl PiStatus {
    pub fn at_least(&self, v: (u32, u32, u32)) -> bool {
        parse_version(&self.version).is_some_and(|m| m >= v)
    }
}

pub fn parse_version(s: &str) -> Option<(u32, u32, u32)> {
    let mut n = s.trim().split('.').map(|p| p.parse().ok());
    Some((n.next()??, n.next()??, n.next()??))
}

/// The version an image says it is, or why it isn't one for the Pi.
pub fn image_version(image: &[u8]) -> Res<String> {
    if image.len() < 65536 || image.len() > IMAGE_MAX || !image.windows(IMAGE_MARK.len()).any(|w| w == IMAGE_MARK) {
        return Err("This isn't an OpenRig image for the Raspberry Pi 4".into());
    }
    let mark = b"OpenRigPi4:version:";
    let at = image.windows(mark.len()).position(|w| w == mark).map(|i| i + mark.len());
    let v = at.map(|i| image[i..].iter().take(12).take_while(|&&b| b == b'.' || b.is_ascii_digit()).map(|&b| b as char).collect::<String>());
    v.filter(|v| parse_version(v).is_some()).ok_or_else(|| "This image is older than v0.9.0".into())
}

/// This app's own key. Its public half is what a Pi remembers.
pub struct OwnerKey(KeyPair);

impl OwnerKey {
    pub const SEED_LEN: usize = 32;
    pub fn from_seed(seed: &[u8]) -> Option<Self> {
        Some(Self(KeyPair::from_seed(Seed::from_slice(seed).ok()?)))
    }
    pub fn new_seed() -> [u8; Self::SEED_LEN] {
        *Seed::generate()
    }
}

fn http(host: &str, path: &str, body: Option<(&str, &[u8])>, wait: Duration, progress: &dyn Fn(f32)) -> Res<Vec<u8>> {
    let gone = |e: std::io::Error| format!("The Pi at {host} didn't answer ({e})");
    let addr = std::net::ToSocketAddrs::to_socket_addrs(&(host, 80u16)).map_err(gone)?.next().ok_or("No such address")?;
    let mut s = TcpStream::connect_timeout(&addr, Duration::from_secs(3)).map_err(gone)?;
    let _ = s.set_nodelay(true);
    s.set_read_timeout(Some(wait)).map_err(gone)?;
    s.set_write_timeout(Some(Duration::from_secs(20))).map_err(gone)?;
    let head = match body {
        None => format!("GET {path} HTTP/1.1\r\nHost: {host}\r\nConnection: close\r\n\r\n"),
        Some((kind, b)) => format!("POST {path} HTTP/1.1\r\nHost: {host}\r\nConnection: close\r\nContent-Type: {kind}\r\nContent-Length: {}\r\n\r\n", b.len()),
    };
    s.write_all(head.as_bytes()).map_err(gone)?;
    if let Some((_, b)) = body {
        // The Pi's receive window is small: a steady pace gets through best.
        let total = b.len();
        for (i, piece) in b.chunks(1024).enumerate() {
            s.write_all(piece).map_err(gone)?;
            if total > 4096 {
                std::thread::sleep(Duration::from_millis(4));
                progress(((i + 1) * 1024) as f32 / total as f32);
            }
        }
    }
    let mut r = Vec::new();
    let mut buf = [0u8; 2048];
    loop {
        match s.read(&mut buf) {
            Ok(0) => break,
            Ok(n) => r.extend_from_slice(&buf[..n]),
            Err(_) if complete(&r).is_some() => break,
            Err(e) => return Err(gone(e)),
        }
        if complete(&r).is_some() || r.len() > 65536 {
            break;
        }
    }
    let (code, body) = complete(&r).ok_or("The Pi's answer broke off")?;
    match code {
        200 => Ok(body),
        400 => Err("REFUSED".into()),
        c => Err(format!("The Pi answered with error {c}")),
    }
}

/// Status code and body once the whole answer is here.
fn complete(r: &[u8]) -> Option<(u16, Vec<u8>)> {
    let end = r.windows(4).position(|w| w == b"\r\n\r\n")? + 4;
    let head = std::str::from_utf8(&r[..end]).ok()?;
    let code = head.split_whitespace().nth(1)?.parse().ok()?;
    let len = head.lines().find_map(|l| l.to_ascii_lowercase().strip_prefix("content-length:").and_then(|v| v.trim().parse::<usize>().ok()));
    match len {
        Some(n) if r.len() < end + n => None,
        Some(n) => Some((code, r[end..end + n].to_vec())),
        None => Some((code, r[end..].to_vec())),
    }
}

const QUICK: Duration = Duration::from_secs(5);

pub fn status(host: &str) -> Res<PiStatus> {
    let b = http(host, "/status.json", None, QUICK, &|_| {})?;
    serde_json::from_slice(&b).map_err(|_| "The Pi's status isn't readable".into())
}

/// The USB audio interface on the Pi (v0.10.0).
#[derive(Debug, Clone, Default, PartialEq, serde::Deserialize)]
#[serde(default)]
pub struct PiAudio {
    /// "playing", "none", "driver-mode" (it only speaks its maker's own language now) or "unsupported".
    pub state: String,
    pub name: String,
    /// USB vendor and product, "2a39:3fb0".
    pub id: String,
    pub ins: u32,
    pub outs: u32,
    pub inbits: u32,
    pub outbits: u32,
    /// The guitar's input, from 1.
    pub input: u32,
    /// Bit 0 = outputs 1 and 2, bit 1 = 3 and 4...
    pub pairs: u32,
    /// Samples held against dropouts: 144, 96 or 64 (0 = before v0.12.0, fixed at 144).
    pub reserve: u32,
    /// Its USB packets are a whole millisecond: only 144 works.
    pub slow: u8,
    /// The highest level at each input since the last question, 0 to 8388607.
    pub peaks: Vec<u32>,
}

pub fn audio(host: &str) -> Res<PiAudio> {
    let b = http(host, "/audio.json", None, QUICK, &|_| {})?;
    serde_json::from_slice(&b).map_err(|_| "The Pi's answer about its interface isn't readable".into())
}

/// Which input is the guitar, which outputs play, and the reserve (0 on a Pi before v0.12.0). The Pi remembers it for this interface.
pub fn set_audio(host: &str, key: &OwnerKey, id: &str, input: u32, pairs: u32, reserve: u32) -> Res<()> {
    let mut text = format!("{id} {input} {pairs}");
    if reserve > 0 {
        text += &format!(" {reserve}");
    }
    command(host, key, AUDIO, text.as_bytes(), QUICK, &|_| {}).map_err(|e| plain(e, "this input and output"))
}

/// One or two cores for the captures. Also starts the Pi's numbers again.
pub fn set_cores(host: &str, key: &OwnerKey, cores: u8) -> Res<()> {
    command(host, key, CORES, &[cores], QUICK, &|_| {}).map_err(|e| plain(e, "this number of cores"))
}

/// Installs an effect as `number`. It is real code, so the Pi takes it only from a paired app.
pub fn install_effect(host: &str, key: &OwnerKey, number: u8, file: &[u8], progress: &dyn Fn(f32)) -> Res<()> {
    let mut d = vec![number];
    d.extend_from_slice(file);
    let send = || command(host, key, EFFECT, &d, Duration::from_secs(20), progress);
    // The same file twice does no harm, so a pause in the network gets a second chance.
    let r = send().or_else(|e| if e == "REFUSED" { Err(e) } else { std::thread::sleep(Duration::from_secs(1)); send() });
    r.map_err(|e| {
        let why = status(host).map(|s| s.fxwhy).unwrap_or_default();
        if e == "REFUSED" && !why.is_empty() { format!("The Pi refused this effect: {why}") } else { plain(e, "this effect") }
    })
}
/// Lets an effect play again that was stopped.
pub fn retry_effect(host: &str, key: &OwnerKey, number: u8) -> Res<()> {
    command(host, key, EFFECT, &[number], QUICK, &|_| {}).map_err(|e| plain(e, "to try this effect again"))
}
pub fn remove_effect(host: &str, key: &OwnerKey, number: u8) -> Res<()> {
    command(host, key, EFFECT_OFF, &[number], QUICK, &|_| {}).map_err(|e| plain(e, "to remove this effect"))
}

/// What the interface says about itself, for finding out why one doesn't work.
pub fn usb_details(host: &str) -> Res<String> {
    http(host, "/usb", None, QUICK, &|_| {}).map(|b| String::from_utf8_lossy(&b).into_owned())
}

fn nonce(host: &str) -> Res<[u8; 32]> {
    let v: serde_json::Value = serde_json::from_slice(&http(host, "/challenge", None, QUICK, &|_| {})?).map_err(|e| e.to_string())?;
    v["nonce"].as_str().and_then(|s| s.as_bytes().try_into().ok()).ok_or_else(|| "The Pi's challenge isn't readable".into())
}

fn post(host: &str, sig: &[u8], message: &[u8], wait: Duration, progress: &dyn Fn(f32)) -> Res<()> {
    let mark = "rig5e1d0c2f7a9b4386";
    let mut b = format!("--{mark}\r\nContent-Disposition: form-data; name=\"rig\"\r\n\r\n").into_bytes();
    b.extend_from_slice(sig);
    b.extend_from_slice(message);
    b.extend_from_slice(format!("\r\n--{mark}--\r\n").as_bytes());
    http(host, "/rig", Some((&format!("multipart/form-data; boundary={mark}"), &b)), wait, progress).map(|_| ())
}

/// One command at a time: the Pi has one challenge, and another command in between makes it a new one.
static ONE: std::sync::Mutex<()> = std::sync::Mutex::new(());

fn command(host: &str, key: &OwnerKey, op: u8, data: &[u8], wait: Duration, progress: &dyn Fn(f32)) -> Res<()> {
    let _one = ONE.lock().unwrap_or_else(|e| e.into_inner());
    let r = command_once(host, key, op, data, wait, progress);
    // Another app may have come in between.
    if r.as_ref().is_err_and(|e| e == "REFUSED") && data.len() < 300_000 {
        std::thread::sleep(Duration::from_millis(300));
        return command_once(host, key, op, data, wait, progress);
    }
    r
}
fn command_once(host: &str, key: &OwnerKey, op: u8, data: &[u8], wait: Duration, progress: &dyn Fn(f32)) -> Res<()> {
    let mut m = nonce(host)?.to_vec();
    m.push(op);
    m.extend_from_slice(data);
    let sig = key.0.sk.sign(&m, Some(Noise::generate()));
    post(host, &*sig, &m, wait, progress)
}

fn plain(e: String, what: &str) -> String {
    if e == "REFUSED" { format!("The Pi refused {what}") } else { e }
}

/// Whether the Pi takes commands from this app.
pub fn is_paired(host: &str, key: &OwnerKey) -> Res<bool> {
    match command(host, key, HELLO, &[], QUICK, &|_| {}) {
        Ok(()) => Ok(true),
        Err(e) if e == "REFUSED" => Ok(false),
        Err(e) => Err(e),
    }
}

/// Puts a pairing code on the Pi's screen for two minutes.
pub fn show_code(host: &str) -> Res<()> {
    http(host, "/pair", None, QUICK, &|_| {}).map(|_| ())
}

/// `code` is what the Pi's screen shows. One try per code.
pub fn pair(host: &str, key: &OwnerKey, code: &str) -> Res<()> {
    let code: String = code.chars().filter(|c| !c.is_whitespace()).collect();
    if code.len() != 6 || !code.bytes().all(|b| b.is_ascii_digit()) {
        return Err("The code has six digits".into());
    }
    let mut m = nonce(host)?.to_vec();
    m.push(PAIR);
    m.extend_from_slice(&*key.0.pk);
    let mut signed = m.clone();
    signed.extend_from_slice(code.as_bytes());
    let sig = key.0.sk.sign(&signed, Some(Noise::generate()));
    post(host, &*sig, &m, QUICK, &|_| {}).map_err(|e| if e == "REFUSED" { "That wasn't the code, or it ran out. Ask for a new one.".into() } else { e })
}

pub fn keep(host: &str, key: &OwnerKey) -> Res<()> {
    command(host, key, KEEP, &[], Duration::from_secs(45), &|_| {}).map_err(|e| plain(e, "to keep this version"))
}
/// Starts the same version again (a trial stays a trial).
pub fn restart(host: &str, key: &OwnerKey) -> Res<()> {
    command(host, key, RESTART, &[], QUICK, &|_| {}).map_err(|e| plain(e, "to restart"))
}
/// From a trial back to the installed version.
pub fn rollback(host: &str, key: &OwnerKey) -> Res<()> {
    command(host, key, ROLLBACK, &[], QUICK, &|_| {}).map_err(|e| plain(e, "to go back"))
}

/// Sends a new version and starts it as a trial once the Pi has read it back whole.
pub fn update(host: &str, key: &OwnerKey, image: &[u8], progress: &dyn Fn(f32)) -> Res<()> {
    image_version(image)?;
    command(host, key, UPLOAD, image, Duration::from_secs(60), progress).map_err(|e| plain(e, "the new version"))?;
    if status(host)?.staged != 1 {
        return Err("The Pi didn't confirm the new version. It wasn't restarted.".into());
    }
    command(host, key, TRIAL, &[], QUICK, &|_| {}).map_err(|e| plain(e, "to start the new version"))
}

/// Saves the network to join from the next start on. The password stays here: the Pi gets the key
/// WiFi itself makes from it.
pub fn set_wifi(host: &str, key: &OwnerKey, name: &str, password: &str, country: &str) -> Res<()> {
    let text = wifi_settings(name, password, country)?;
    command(host, key, WIFI, text.as_bytes(), Duration::from_secs(15), &|_| {}).map_err(|e| plain(e, "the WiFi settings"))
}
pub fn forget_wifi(host: &str, key: &OwnerKey) -> Res<()> {
    command(host, key, WIFI, &[], Duration::from_secs(15), &|_| {}).map_err(|e| plain(e, "to forget its WiFi"))
}

pub fn wifi_settings(name: &str, password: &str, country: &str) -> Res<String> {
    if name.is_empty() || name.len() > 32 || name.contains(['\r', '\n']) {
        return Err("A network name has 1 to 32 characters".into());
    }
    if country.len() != 2 || !country.bytes().all(|b| b.is_ascii_uppercase()) {
        return Err("The country is two letters, for example US".into());
    }
    if !(8..=63).contains(&password.len()) || !password.bytes().all(|b| (0x20..0x7F).contains(&b)) {
        return Err("A WiFi password has 8 to 63 plain characters".into());
    }
    let hex = |b: &[u8]| b.iter().map(|x| format!("{x:02x}")).collect::<String>();
    let mut psk = [0u8; 32];
    pbkdf2::pbkdf2_hmac::<sha1::Sha1>(password.as_bytes(), name.as_bytes(), 4096, &mut psk);
    Ok(format!(
        "#name={name}\ncountry={country}\nnetwork={{\n\tssid={}\n\tpsk={}\n\tproto=WPA2\n\tkey_mgmt=WPA-PSK\n}}\n",
        hex(name.as_bytes()),
        hex(&psk)
    ))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn wifi_key_is_the_published_one() {
        // IEEE 802.11i H.4
        let t = wifi_settings("IEEE", "password", "US").unwrap();
        assert!(t.contains("psk=f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e"), "{t}");
        assert!(!t.contains("password"));
        for (n, p, c) in [("", "12345678", "US"), ("x", "1234567", "US"), ("x", "12345678", "usa"), ("a\nb", "12345678", "US")] {
            assert!(wifi_settings(n, p, c).is_err());
        }
    }

    #[test]
    fn answers_are_read_whole() {
        let a = b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhel";
        assert!(complete(a).is_none());
        assert_eq!(complete(b"HTTP/1.1 400 Bad\r\nContent-Length: 2\r\n\r\nno"), Some((400, b"no".to_vec())));
    }

    #[test]
    fn images_say_their_version() {
        let mut img = vec![0u8; 70000];
        assert!(image_version(&img).is_err());
        img[100..119].copy_from_slice(IMAGE_MARK);
        assert!(image_version(&img).is_err());
        img[300..325].copy_from_slice(b"OpenRigPi4:version:0.9.0\0");
        assert_eq!(image_version(&img).unwrap(), "0.9.0");
        assert!(parse_version("0.10.0") > parse_version("0.9.9"));
    }

    /// `OPENRIG_PI_ADDR` is the emulated Pi of nettest.sh with a card, `OPENRIG_PI_LOG` its log.
    #[test]
    #[ignore = "needs a Pi to look after"]
    fn looks_after_a_pi() {
        let host = std::env::var("OPENRIG_PI_ADDR").unwrap();
        let log = std::env::var("OPENRIG_PI_LOG").unwrap();
        let screen_code = || {
            std::thread::sleep(Duration::from_millis(1500));
            let t = String::from_utf8_lossy(&std::fs::read(&log).unwrap()).into_owned();
            let c = t.rsplit("code [").next().unwrap()[..6].to_string();
            c
        };
        let key = OwnerKey::from_seed(&OwnerKey::new_seed()).unwrap();
        println!("{:?}", status(&host).unwrap());
        assert!(!is_paired(&host, &key).unwrap());
        assert!(keep(&host, &key).is_err(), "strangers can't");
        assert!(pair(&host, &key, "123456").is_err(), "no code was asked for");
        show_code(&host).unwrap();
        let right = screen_code();
        let wrong = if right == "000000" { "000001" } else { "000000" };
        assert!(pair(&host, &key, wrong).is_err());
        assert!(pair(&host, &key, &right).is_err(), "one try per code");
        show_code(&host).unwrap();
        pair(&host, &key, &screen_code()).unwrap();
        assert!(is_paired(&host, &key).unwrap());
        set_wifi(&host, &key, "Test Net", "some password", "US").unwrap();
        forget_wifi(&host, &key).unwrap();
        set_wifi(&host, &key, "Test Net", "some password", "US").unwrap();
        keep(&host, &key).unwrap();
        let other = OwnerKey::from_seed(&[7u8; 32]).unwrap();
        assert!(!is_paired(&host, &other).unwrap());
        let a = audio(&host).unwrap();
        println!("{a:?}");
        assert_eq!((a.state.as_str(), a.name.as_str(), a.ins, a.outs), ("playing", "RME Babyface Pro", 12, 12));
        assert_eq!(a.reserve, 144);
        set_audio(&host, &key, &a.id, 3, 3, 96).unwrap();
        let b = audio(&host).unwrap();
        assert_eq!((b.input, b.pairs, b.reserve, b.peaks.len()), (3, 3, 96, 12));
        assert!(set_audio(&host, &key, &a.id, 3, 3, 48).is_err());
        for (id, i, p) in [(a.id.as_str(), 13, 1), (&a.id, 0, 1), (&a.id, 1, 0), (&a.id, 1, 64), ("2708:0006", 1, 1)] {
            assert!(set_audio(&host, &key, id, i, p, 144).is_err(), "{id} {i} {p}");
        }
        assert!(set_audio(&host, &other, &a.id, 1, 1, 144).is_err());
        assert_eq!(audio(&host).unwrap().input, 3);
        set_cores(&host, &key, 1).unwrap();
        std::thread::sleep(Duration::from_secs(3));
        assert_eq!(status(&host).unwrap().cores, 1);
        set_cores(&host, &key, 2).unwrap();
        assert!(set_cores(&host, &key, 3).is_err());
        assert!(usb_details(&host).unwrap().starts_with("2a39:3fb0 \"RME Babyface Pro\""));
        if let Ok(f) = std::env::var("OPENRIG_PI_IMAGE") {
            let img = std::fs::read(f).unwrap();
            command(&host, &key, UPLOAD, &img, Duration::from_secs(60), &|_| {}).unwrap();
        }
    }
}
