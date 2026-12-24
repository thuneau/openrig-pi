# OpenRig Pi v0.4

Pi 4B, Audient EVO 4, 48 kHz, 24-bit USB audio. Based on OpenRig v1.6.0 and Circle evo4 commit 1d425d1. Hardware tested on the Pi 4B and EVO 4.

## Installation and listening

Power off the Pi with monitoring turned down. On the tested v0.3 FAT boot partition, back up the old kernel on the laptop. Copy tryboot.txt and trial.txt from Boot-v0.4, then replace kernel8-rpi4.img from the same folder. The zip contains individual files. Do not flash it as a disk image. Leave dietpi-original and kernel8-v01.img alone. Eject safely. Roll back by restoring the kernel from Boot-v0.3.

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

The HDMI screen displays the DHCP address when the link is up. On the same trusted LAN open the displayed HTTP address. The browser reads /status.json twice a second. The dashboard is read-only. Port 80 also accepts signed commands. HTTP status and traffic are visible to LAN peers. Leave Ethernet unplugged for offline use. Do not expose this service to the internet.

## Signed control and trial boots

Build.ps1 requires Node 20+ and creates work/rig-owner.pem once. Keep this private key on the laptop and back it up securely. Only its public key goes into the kernel. Build your own image for each owner. Losing the key requires another SD installation. The kernel uses [Monocypher 4.0.2](https://github.com/LoupVaillant/Monocypher/tree/4.0.2/src) with its Ed25519 module. See vendor for license notices.

Run from raspberry-pi with the current HDMI address. Commands change live state only.

~~~powershell
node rig.cjs 192.168.1.213 status
node rig.cjs 192.168.1.213 preset 1
node rig.cjs 192.168.1.213 mix 24
node rig.cjs 192.168.1.213 bypass 1
~~~

Preset accepts 1 through 4, level 0 through 16 and mix 0 through 127. Use 0 or 1 for bypass, gate, comp, drive, amp, cab, chorus, delay and plate. The same preset defaults apply to the keyboard and LAN. Full OpenRig editor integration is pending.

GET /challenge returns a 32-character hex nonce. POST /rig accepts one multipart part containing a 64-byte Ed25519 signature followed by the signed bytes (ASCII nonce, one opcode byte and the payload). See rig.cjs for opcode order starting at zero. The Pi rotates its nonce after signature verification. Send one request at a time. The protocol authenticates commands only. Responses are unauthenticated.

For updates, stop playing and turn down monitoring. Keep power connected throughout the write. Upload only a trusted build made with your own key. The staging operation can interrupt audio.

~~~powershell
node rig.cjs 192.168.1.213 upload kernel8-rpi4.img
node rig.cjs 192.168.1.213 trial
~~~

Wait for staged=1 before trial. The Pi writes only rigtest.img, closes it and compares it byte for byte. Trial requires a successful upload during this boot. It uses the [firmware tryboot flag](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html#tryboot) and reboots once. Confirm TRIAL on HDMI and check status at the current DHCP address. Run node rig.cjs 192.168.1.213 rollback from a working trial or power cycle a failed trial to return to BASE. There is no automatic hang detection or permanent promotion. A new trial can be staged from a running trial. Normal startup always selects kernel8-rpi4.img. The SD recovery path for a broken BASE remains the laptop copy of v0.3.

Build.ps1 runs test-remote.cjs against a loopback mock, including the actual kernel payload. The Pi 4B passed a live plate mix change (24 to 23 and back), a 511,568-byte same-image upload with SD readback, a TRIAL boot, a signed bypass command and rollback to BASE. All sampled audio error counters were zero. The first unpaced upload disconnected before staging. The client now sends large requests in 1024-byte chunks with a short delay. If an upload disconnects, check status before retrying. A trial is temporary and both restarts interrupt audio.

## First test

1. Check bypass, then play each preset. Start with the volume low and compare the levels by ear.
2. Check the stereo field on preset 4 and try individual toggles. The status bars display input and the higher of the two output peaks.
3. Compare FIFO and errors before and after opening the web page. Note the maximum DSP time, sustained load, dropped frames, underruns, malformed packets and blocks at or over 1 ms. The 144-frame reserve is a startup target. FIFO counts all queued frames including unfinished DSP.
4. If the Pi fails to boot, photograph the last screen. If it starts with no IP, audio should still work. If a problem develops only on Ethernet, try booting once with Ethernet disconnected.

## Implementation

Core 0 handles USB, keyboard, screen, HTTP and DHCP. Core 1 consumes complete 48-frame blocks and publishes stereo results using acquire/release counters. Cores 2 and 3 wait. The load meter times Rust processing only. Bypass still processes the selected chain. It ramps between paths and keeps the original quarter-gain dry reference at level 8.

The gate, compressor, drive and amp use upstream modules directly. Rust.ps1 adapts the stereo chorus, delay and studio plate for fixed storage. Delay uses float32 instead of half floats. The four built-in speaker/mic responses are synthesized once at boot and convolved with a direct 1024-tap FIR. These are algorithmic amp models. NAM, user IR loading, MIDI, full parameter editing, saved presets and a new premium reverb are future work.

## Local build

Run Build.ps1 in this directory using the existing Windows workspace. The script uses the sibling circle checkout and extracts its pinned revision to work/circle04 to keep multicore objects separate from earlier builds. It expects the project-local Arm GNU 14.3, xPack make 4.4.1 and Rust 1.88 tools and Boot-v0.2 firmware. Test-Dsp.ps1 uses the wasm32-unknown-unknown Rust target and Node to check the same DSP on the laptop and the dashboard logic against simulated readings. Keep Circle source and notices with any binary distribution. Exclude private SD backups from Git.
