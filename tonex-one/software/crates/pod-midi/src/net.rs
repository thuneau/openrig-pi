//! OpenRig on a Raspberry Pi (`raspberry-pi/` in this repository): the pedal protocol over TCP.
//!
//! The Pi runs the pedal's own firmware engine and message handling, so everything above the port
//! layer is as for a pedal. The connection is a plain stream of MIDI messages. [`Net`] is the port
//! layer: one "port" named by the address, opened once each way on the same socket.

use openrig_midi::framer::MidiFramer;
use openrig_midi::{Backend, InputConnection, InputSink, OutputPort};
use std::io::{Read, Write};
use std::net::{Shutdown, TcpStream, ToSocketAddrs};
use std::time::Duration;

/// The port the Pi listens on.
pub const PI_PORT: u16 = 5504;
/// The Pi sends its meters many times a second while the app is there: this long without a byte
/// means it is gone (switched off, cable out), which TCP alone would notice only much later.
const SILENCE: Duration = Duration::from_secs(5);
const CONNECT_WAIT: Duration = Duration::from_secs(3);

/// What the user typed as `host:port`, or why it can't be an address.
pub fn parse_address(text: &str) -> Result<String, String> {
    let t = text.trim().trim_start_matches("http://").trim_end_matches('/');
    if t.is_empty() {
        return Err("Type the address shown on the Pi's screen".into());
    }
    let ok = |c: char| c.is_ascii_alphanumeric() || matches!(c, '.' | '-' | ':');
    if !t.chars().all(ok) {
        return Err(format!("\"{t}\" is not an address"));
    }
    match t.split_once(':') {
        None => Ok(format!("{t}:{PI_PORT}")),
        Some((h, p)) if !h.is_empty() && p.parse::<u16>().is_ok_and(|p| p != 0) => Ok(t.to_string()),
        _ => Err(format!("\"{t}\" is not an address")),
    }
}

/// Asks everyone on the network for a Pi with OpenRig: its `host:port`. Blocks for up to `wait`.
/// The Pi answers only when asked, so a firewall lets the answer in.
pub fn discover(wait: Duration) -> Option<String> {
    use std::net::{IpAddr, Ipv4Addr, UdpSocket};
    let s = UdpSocket::bind((Ipv4Addr::UNSPECIFIED, 0)).ok()?;
    s.set_broadcast(true).ok()?;
    let mut to = vec![Ipv4Addr::BROADCAST];
    // The way to the internet is the usual way to the Pi: ask that network by its own address too.
    // Connecting a UDP socket sends nothing.
    if let Ok(probe) = UdpSocket::bind((Ipv4Addr::UNSPECIFIED, 0)) {
        if probe.connect((Ipv4Addr::new(192, 0, 2, 1), 9)).is_ok() {
            if let Ok(IpAddr::V4(own)) = probe.local_addr().map(|a| a.ip()) {
                let [a, b, c, _] = own.octets();
                to.push(Ipv4Addr::new(a, b, c, 255));
            }
        }
    }
    let end = std::time::Instant::now() + wait;
    let mut buf = [0u8; 200];
    while std::time::Instant::now() < end {
        for ip in &to {
            let _ = s.send_to(b"OPENRIG?", (*ip, PI_PORT));
        }
        let _ = s.set_read_timeout(Some(Duration::from_millis(400)));
        while let Ok((n, from)) = s.recv_from(&mut buf) {
            if buf[..n].starts_with(b"OPENRIG! ") {
                return Some(format!("{}:{PI_PORT}", from.ip()));
            }
        }
    }
    None
}

pub struct Net {
    stream: TcpStream,
}

impl Net {
    /// Connects to `address` ([`parse_address`]). Blocks for up to a few seconds: off the UI thread.
    pub fn connect(address: &str) -> std::io::Result<Net> {
        let mut last = std::io::Error::new(std::io::ErrorKind::NotFound, "no such address");
        for a in address.to_socket_addrs()? {
            match TcpStream::connect_timeout(&a, CONNECT_WAIT) {
                Ok(stream) => {
                    stream.set_nodelay(true)?;
                    stream.set_write_timeout(Some(Duration::from_secs(2)))?;
                    stream.set_read_timeout(Some(SILENCE))?;
                    return Ok(Net { stream });
                }
                Err(e) => last = e,
            }
        }
        Err(last)
    }
}

struct Out(TcpStream);

impl OutputPort for Out {
    fn send(&mut self, bytes: &[u8]) -> bool {
        self.0.write_all(bytes).is_ok()
    }
}

/// Dropping it ends the connection, which ends the reader thread.
struct In(TcpStream);

impl Drop for In {
    fn drop(&mut self) {
        let _ = self.0.shutdown(Shutdown::Both);
    }
}

impl Backend for Net {
    fn inputs(&mut self) -> Vec<(String, String)> {
        vec![("net".into(), crate::tonex::Board::Pi.usb_name().into())]
    }
    fn outputs(&mut self) -> Vec<(String, String)> {
        self.inputs()
    }
    fn open_input(&mut self, _key: &str, mut sink: InputSink) -> Result<InputConnection, String> {
        let mut rx = self.stream.try_clone().map_err(|e| e.to_string())?;
        let guard = self.stream.try_clone().map_err(|e| e.to_string())?;
        std::thread::Builder::new()
            .name("pi-link".into())
            .spawn(move || {
                let mut framer = MidiFramer::new();
                let mut buf = [0u8; 4096];
                while let Ok(n) = rx.read(&mut buf) {
                    if n == 0 {
                        break;
                    }
                    framer.push(&buf[..n], |m| sink(m));
                }
                // The next send fails, and the app takes the Pi as unplugged.
                let _ = rx.shutdown(Shutdown::Both);
            })
            .map_err(|e| e.to_string())?;
        Ok(Box::new(In(guard)))
    }
    fn open_output(&mut self, _key: &str) -> Result<Box<dyn OutputPort>, String> {
        Ok(Box::new(Out(self.stream.try_clone().map_err(|e| e.to_string())?)))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Needs a network that carries broadcasts, so not part of a normal run.
    #[test]
    #[ignore = "needs a network"]
    fn finds_a_pi() {
        let pi = std::net::UdpSocket::bind(("0.0.0.0", PI_PORT)).unwrap();
        std::thread::spawn(move || {
            let mut b = [0u8; 100];
            while let Ok((n, from)) = pi.recv_from(&mut b) {
                assert_eq!(&b[..n], b"OPENRIG?");
                let _ = pi.send_to(b"OPENRIG! 0.7.0", from);
            }
        });
        let a = discover(Duration::from_millis(1500)).expect("an answer");
        assert!(a.ends_with(":5504") && parse_address(&a).is_ok(), "{a}");
    }

    #[test]
    fn addresses() {
        assert_eq!(parse_address(" 192.168.1.213 ").unwrap(), "192.168.1.213:5504");
        assert_eq!(parse_address("http://192.168.1.213/").unwrap(), "192.168.1.213:5504");
        assert_eq!(parse_address("openrig-pi").unwrap(), "openrig-pi:5504");
        assert_eq!(parse_address("127.0.0.1:5599").unwrap(), "127.0.0.1:5599");
        for bad in ["", "  ", "a b", "1.2.3.4:", ":5504", "1.2.3.4:0", "1.2.3.4:99999", "x/y"] {
            assert!(parse_address(bad).is_err(), "{bad}");
        }
    }
}
