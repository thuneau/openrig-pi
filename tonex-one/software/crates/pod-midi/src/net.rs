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
