# OpenRig Pi v0.2 hardware test

Upstream OpenRig v1.6.0 (8a1a9ea), Circle evo4 (1d425d1), Pi 4B, Audient EVO 4. This is an experimental bare-metal filter test. The existing OpenRig editor, presets, NAM and MIDI are not integrated.

## Update the tested v0.1 card

1. Turn the EVO output down, power off the Pi and insert the card in the laptop.
2. Confirm the FAT partition shows dietpi-original and kernel8-rpi4.img. Replace only kernel8-rpi4.img with the file of that name from Boot-v0.2. Keep config.txt, cmdline.txt and dietpi-original unchanged. The zip is a boot-file archive, not a disk image.
3. Eject the card safely. Attach HDMI0, EVO 4 and a wired USB keyboard before applying power. Set the EVO monitor mix to USB playback. Start at low volume.
4. Look for the v0.2 banner and keyboard ready. Dry boot uses input 1 and mirrors the result to outputs 1 and 2 with the same quarter gain as v0.1. Outputs 3 and 4 remain silent.
5. Play dry, then press W for envelope Auto-Wah. Try L for the continuously sweeping LFO Auto-Filter. Space toggles the last effect against dry. B always selects dry. A missing keyboard leaves the system in dry bypass.
6. Check for clicks while switching, changing level bars, RX and TX advancing roughly 48,000 per second, FIFO near the previous range and all fault counters at zero. Photograph the dashboard after playing. If the monitor stays blank, power off and retest without the keyboard as in v0.1.
7. To roll back, replace only kernel8-rpi4.img with the original from Boot or v0.1-passthrough.zip. The known-good kernel SHA256 is C881F1799D11C0572D466AD71E3B76AB8CFDDB3922EAE49B19B088E0A4010B65.

## Interpreting the measurements

The lower screen refreshes about ten times per second. Bars show peak levels in approximately 3 dB steps. The last boot messages remain above. FIFO includes any samples waiting for the next 48-frame block. Priming remains at 144 frames. This does not measure end-to-end latency.

Rust DSP shows average elapsed time in the Rust function divided by the 1 ms block duration. Max is the longest individual call in microseconds. Both filters run continuously for smooth changes, including in bypass. This is not total CPU load. USB deadlines are shorter than 1 ms, so monitor the other counters and listen even when this percentage is low.

## Build on this laptop

Keep the project work and outputs directories together. Run Build-v0.2.ps1 from outputs with PowerShell. It uses the local Rust 1.88.0 compiler for aarch64-unknown-none and the v0.1 Circle toolchain. Run raspberry-pi/Test-Dsp.ps1 in a fresh PowerShell process for the Windows DSP test. The source includes the original filter.rs by path and extracts its four math helpers at build time. This avoids the desktop crate dependencies. The only mutable DSP state belongs to the serialized RX callback.

The Circle-derived kernel files retain their GPL notices. Keep corresponding source and notices with releases. The original DietPi backup is private and must stay outside the source tree.
