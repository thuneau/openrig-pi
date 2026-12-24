# OpenRig Pi v0.3.1 • hardware test

Pi 4B, Audient EVO 4, 48 kHz, 24-bit USB audio. Based on OpenRig v1.6.0 and Circle evo4 commit 1d425d1. This build needs a Pi test. The last hardware-tested local tag is v0.3-rig.

## Installation and listening

Power off the Pi with monitoring turned down. On the tested v0.3 FAT boot partition, preserve the old kernel and replace only kernel8-rpi4.img with the version from Boot-v0.3.1. The zip contains individual files. Do not flash it as a disk image. Leave dietpi-original and kernel8-v01.img alone. Eject safely. Roll back by restoring the kernel from Boot-v0.3.

Attach HDMI0, a wired USB keyboard, the EVO 4, and optionally Ethernet to a trusted LAN. Plug the instrument into input 1. Set the monitor mix to USB playback. Keep the output low at first, particularly when disabling the cabinet. The rig starts in dry bypass with the clean preset selected at 8/16 (quarter gain). Select a preset to activate the chain.

| Key | Rig | Amp and cab | Active effects |
|---|---|---|---|
| 1 | Clean | Twin 2x12 | Gate, compressor, amp, cab, plate |
| 2 | Crunch | Plexi and Greenback 4x12 | Gate, drive, amp, cab, plate |
| 3 | High gain | 5150 and V30 4x12 | Gate, compressor, drive, amp, cab, plate |
| 4 | Ambient | JC-120 2x12 | Compressor, amp, cab, chorus, ping-pong delay, plate |

G gate, C compressor, D drive, A amp, I cabinet, M stereo chorus, T delay, R plate. B forces dry. Space toggles bypass. Plus and minus adjust level from 0 to 16. Presets reload defaults. Changes are temporary. The v0.2 wah test keys are retired in this build.

## Plate mix

[ lowers and ] raises the plate mix by one OpenRig control step per press. The wet return is added to the dry guitar. The default is 24/127 on presets 1 through 3 and 57/127 on preset 4. Selecting a preset restores its default. R toggles the plate. Startup logs clear after audio starts. During playback the logger keeps its internal buffer and stops printing over the meters.

## Browser monitor

The HDMI screen displays the DHCP address when the link is up. On the same trusted LAN open the displayed HTTP address. The browser reads /status.json twice a second. This is an unauthenticated, read-only service on port 80 for rig status, levels and counters. It has no audio stream, settings writes or remote update function. Leave Ethernet unplugged for offline use. Do not expose this service to the internet.

## First test

1. Check bypass, then play each preset. Start with the volume low and compare the levels by ear.
2. Check the stereo field on preset 4 and try individual toggles. The status bars display input and the higher of the two output peaks.
3. Compare FIFO and errors before and after opening the web page. Note the maximum DSP time, sustained load, dropped frames, underruns, malformed packets and blocks at or over 1 ms. The 144-frame reserve is a startup target. FIFO counts all queued frames including unfinished DSP.
4. If the Pi fails to boot, photograph the last screen. If it starts with no IP, audio should still work. If a problem develops only on Ethernet, try booting once with Ethernet disconnected.

## Implementation

Core 0 handles USB, keyboard, screen, HTTP and DHCP. Core 1 consumes complete 48-frame blocks and publishes stereo results using acquire/release counters. Cores 2 and 3 wait. The load meter times Rust processing only. Bypass still processes the selected chain. It ramps between paths and keeps the original quarter-gain dry reference at level 8.

The gate, compressor, drive and amp use upstream modules directly. Rust.ps1 adapts the stereo chorus, delay and studio plate for fixed storage. Delay uses float32 instead of half floats. The four built-in speaker/mic responses are synthesized once at boot and convolved with a direct 1024-tap FIR. These are algorithmic amp models. NAM, user IR loading, MIDI, parameter editing, saved presets and a new premium reverb are future work.

## Local build

Run Build.ps1 in this directory using the existing Windows workspace. The script uses the sibling circle checkout and extracts its pinned revision to work/circle03 to keep multicore objects separate from earlier builds. It expects the project-local Arm GNU 14.3, xPack make 4.4.1 and Rust 1.88 tools and Boot-v0.2 firmware. Test-Dsp.ps1 uses the wasm32-unknown-unknown Rust target and Node to check the same DSP on the laptop and the dashboard logic against simulated readings. Keep Circle source and notices with any binary distribution. Exclude private SD backups from Git.
