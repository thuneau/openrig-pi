#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod pi;
fn main() -> eframe::Result {
    let mut args = std::env::args().skip(1);
    if args.next().as_deref() == Some("--pi") {
        if let Some(ip) = args.next().and_then(|s| s.parse().ok()) {
            return pi::run(ip);
        }
        eprintln!("Expected --pi IPv4-address");
        std::process::exit(2);
    }
    tonex_one_software::run_desktop()
}
