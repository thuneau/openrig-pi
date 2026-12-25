# OpenRig Pi v0.17.0 (trial)

The ToneX One pedal's own sound engine (`tonex-one/nam-a2/fw`, firmware v1.4.14) running on a bare-metal Raspberry Pi 4B with an Audient EVO 4. It replaces the four fixed rigs of v0.4.1. v0.5.0 ran on the Pi 4B at 4 to 5.6% DSP load, 127 us at most, with no late blocks. v0.5.1 added A2-Full captures (14 to 16% on the Pi 4B, 286 us at most). v0.6.0 answers the OpenRig app over Ethernet (17.7% with the whole ambient preset, 303 us at most). v0.7.0 added WiFi (15.2%, 283 us, no errors on the Pi 4B). v0.8.0 keeps presets on the SD card (350 us at most on the Pi 4B). v0.9.0 pairs with the app: the app's Pi button shows the status and does WiFi, updates, "Keep this version", going back and restarting, after a one-time code from the Pi's screen (`remote.h`, `pi_admin.rs`, `pi_menu.rs`). v0.10.0 plays through any class compliant USB audio interface at 48 kHz (`interface.h`, `pcm.h`, `usb/circle.patch`), with the guitar input and outputs chosen in the app; `usbsoundchannels` and `soundopt` in cmdline.txt no longer matter. v0.10.0 ran an RME Babyface Pro (12 in, 12 out) and two A2-Full captures on one core at 31.7%, 630 us at most. v0.11.0 plays one of two captures on core 2 within the same block (`engine/pi_par.h`; `par_test.c` checks that the samples are the same), with a switch in the app. On the Pi 4B: 18.8% and 427 us at most for the same preset. v0.12.0 works in blocks of 24 samples and holds 144, 96 or 64 samples in reserve, chosen in the app and kept for each interface (`audio.h`). On the Pi 4B all three reserves played without dropouts (64: 293 of 500 us at most over 15 minutes). v0.12.1 shares only captures that play side by side; one feeding the other is faster on one core (30% against 40%). Everything below "Older notes: v0.4.1" describes the previous version; its network, trial boot, rollback and EVO recall parts still apply. v0.13.0 takes MIDI controllers on the Pi's USB ports and fits the app's texts and controls to the Pi. v0.14.0 brings the riff recorder back. v0.15.0 adds the first reverbs of its own. v0.16.0 adds Lush Bloom, Choir and Sky, and starts the extended effects (Galactic, Lo-Fi, Bitcrusher, Tape, Sag, Slicer, Auto Swell, Grabber, Resonator...), which no earlier version did. v0.17.0 tunes the lush reverbs after listening: a shorter way for Damping, clearer vowels, and a Sky without wobble.

## Lush reverbs

`engine/fx_lush.c`: 48 kHz, stereo in and out, 16 delay lines whose lengths drift, up to 250 ms pre-delay. Two can play at once.

| Reverb | Stored in a preset as (what a ToneX plays) | Its own knob |
|---|---|---|
| Lush Hall | Hall | Bass decay |
| Lush Plate | Studio Plate | Bass decay |
| Lush Room | Studio Room | Bass decay |
| Lush Bloom: comes up behind the note | Cloud | Swell |
| Lush Choir: the tail sings | Ambient Shimmer | Vowel |
| Lush Sky: the tail climbs | Shimmer Plate | Bass decay; Width is Shimmer |

The reverb block's third extra setting (1 to 6, in this order) chooses it; 1, 2 and 4 are Modulation, Pre-delay and its own knob, 0 = the reverb's own value.

`engine/rig_fx.h` is the interface they are written to. It is meant to become the format for effects loaded while the Pi runs, and is not final. Tests: `engine/test/lush_test.c`, and `effects_test.c`, which plays through every effect type and fails if one does nothing.

## Riff recorder

The Pi records up to 30 s of the dry guitar in memory (before the input trim) and loops it in the guitar's place, so a sound can be adjusted hands-free (`engine/pi_riff.c`). The app sends commands (`5D 07`), gets a copy as it is recorded, trims it, and saves and loads WAV files on the computer. The Pi keeps no riffs itself, and stops looping when the app goes away. Tests: `engine/test/riff_test.c`, and `the_riff_recorder_works` in the app.

## MIDI controllers

Any class-compliant USB MIDI device on a USB port of the Pi (`controller.h`): a cable, a pedalboard, the MIDI input of an audio interface. It can be plugged in at any time. What it sends goes to core 1, where the MIDI map of the pedal firmware runs it, with or without the app. The app hears each message too (`5D 04 <status> <data 1> <data 2>`, `5D 05 <names>`), so that Controllers > Footswitch and knobs can learn it. While it learns (`5D 06 1`, ends by itself after 30 s) nothing runs. Lights are not sent back to the controller yet. Test: `engine/test/pi_host.c` with `PI_HOST_MIDI`, and `a_controller_on_the_pi_works` in the app.

## What changed

- `engine/` runs the pedal's firmware files unchanged, apart from edits guarded by `OPENRIG_PI` (`board.h`, `dsp.h`, `fx.c`, `chip_uid.h`, `main.c`). Pedal builds are not affected.
- NAM captures run on TONE3000's AArch64 engine (`engine/deps`, MIT).
- Presets 1 to 4 are the pedal's factory presets on its factory capture. Preset 1 also switches on the built-in 4x12 V30 cab.
- The CPU runs at full speed (v0.4.1 never raised Circle's 600 MHz default). It slows down at 77 C until it is back at 68 C, and the screen says so.
- Commands reach the engine through a queue, and only core 1 touches it.
- **A** switches the NAM amp, **R** the reverb, **[** and **]** the reverb mix. The other keys are as before.

## The OpenRig app

`tonex-one/software` is the same app for the pedal and the Pi. `--pi`, `--pi <address>` or a program file whose name starts with `OpenRig-Pi` opens it for a Pi: it asks for the address on the Pi's screen, keeps its setlists in its own folder (`pedals/raspberry-pi`) and never looks at USB.

- The Pi listens on TCP port 5504 (`link.h`) and speaks the pedal's own SysEx protocol as a plain stream. `engine/pi_main.c` includes the pedal's `main.c` whole and stands in for its hardware. One app at a time: a new connection takes over.
- There is no login on this port: anyone on the same network can change sounds. Uploading a new program still needs your key.
- Commands for the pedal's flash, update mode and test probes are refused.
- Command 0x5D is the Pi's own: what it can do, and A2-Full weights (`pi_main.c`).
- The Pi reports itself like an installed pedal: Save, Push and auto-save write its card.

## Saving on the SD card

The pedal's firmware saves to its boot flash. On the Pi a piece of memory stands in for that flash, so saving is instant and never stops the audio, and core 0 copies what changed to `store0.bin` and `store1.bin` (11.6 MB each) on the card. Each file is a whole state with a CRC per 4 KB. They are written in turn and the header goes last, so a power cut costs at most the save under way (`engine/pi_store.c`; `engine/test/store_test.c` cuts the power 400 times). The screen's "Presets:" line says when everything is on the card.

Kept: presets, captures in both sizes, IRs, the MIDI map, the global settings, the output level and the preset last played. With saved presets the Pi starts playing, not in bypass. Two unusable files are set aside as `store0.bad` and `store1.bad`. Delete `store0.bin` and `store1.bin` to start afresh.

"Between" on the screen is the longest piece of work between two audio blocks (messages, saving, preset changes). It must stay well under the 3 ms audio reserve.

## WiFi

The Pi joins an existing WPA2 network (`network.h`, Circle's `addon/wlan`). Its settings are `wifi.cfg` on the SD card, in wpa_supplicant's format, sent with the signed command `wifi` or written there on a computer. The Pi reads it at start:

- no `wifi.cfg`: the cable.
- `wifi.cfg`: WiFi once it is connected. If it isn't after 30 seconds and a cable is in, the cable, until the next start.

A `country=` line is needed. `#name=` repeats the network's name for the screen. The WiFi chip's own program (Cypress / Broadcom, redistributable, not GPL) is fetched by `build.sh` and packed into the image (`wifi/`).

The app finds the Pi by itself: it sends `OPENRIG?` to everyone on UDP port 5504 and the Pi answers.

More signed commands: `keep` makes the running trial the installed version (the one before stays as `kernel8-old.img`), `restart` starts the same version again.

## A2-Full captures

An A2 `.nam` file holds two sizes of the same capture. The pedal can only run A2-Lite. The Pi runs either (`engine/pi_nam.c`). The app sends A2-Full unless the NAM block is set to A2-Lite; the choice is kept in the preset. Lite saves CPU, not latency.

Give the build a capture and it puts the Full size on preset 1, the Lite size on preset 2 with otherwise equal settings, and the Full size through the ambient effects on preset 3:

    ./build.sh ../../circle capture.nam

Captures belong to their makers: keep them out of the repository.

## Not there yet

Lower latency, more than 14 blocks, more reverbs (algorithmic and IR) and time-based effects. An A2-Full capture can't be read back from the Pi into the app.

## Build and test (Linux)

    ./build.sh ../../circle            # kernel8-rpi4.img
    ./engine/test/run.sh               # the engine under emulation: sound, switching, silence
    ./engine/test/selftest.sh          # boots the kernel on an emulated Pi 3
    sudo ./engine/test/nettest.sh      # the same with a network: the app can connect to 10.99.0.2

`engine/test/pi_host.c` is the engine and its connection as a Linux program. `app/src/tonex/pi_link_test.rs` runs the real app against either.

Emulation checks behaviour, never speed. Read the CPU load on the Pi: "DSP" is the share of each 1 ms block, "Max" the longest block.

# Older notes: v0.4.1

Pi 4B, Audient EVO 4, 48 kHz, 24-bit USB audio. Based on OpenRig v1.6.0 and Circle evo4 commit 1d425d1. Hardware tested on the Pi 4B and EVO 4.

## Installation and listening

Power off the Pi with monitoring turned down. On the tested v0.3 FAT boot partition, back up the old kernel on the laptop. Copy tryboot.txt and trial.txt from Boot-v0.4.1, then replace kernel8-rpi4.img from the same folder. The zip contains individual files. Do not flash it as a disk image. Leave dietpi-original and kernel8-v01.img alone. Eject safely. Roll back by restoring the kernel from Boot-v0.3.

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

Preset accepts 1 through 4, level 0 through 16 and mix 0 through 127. Use 0 or 1 for bypass, gate, comp, drive, amp, cab, chorus, delay and plate. The same preset defaults apply to the keyboard and LAN. The desktop Pi mode supports these controls.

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

## EVO 4 settings recall (v0.4.1)

Set the EVO 4 hardware controls, then use Read EVO to check the values and Save EVO to keep them. The signed CLI equivalents are **evo** and **evo-save**. Save reads the hardware again. The last saved values are restored before USB streaming on every compatible boot. Later dial changes require another save. Mute, phantom power and routing are untouched.

The profile covers both input gains, direct monitor blend (127 means computer only) and both channels of the current output. It is independent of presets. The display shows the left output value. The headphone test passed on an EVO 4 (2708:0006) with a full computer return. Intermediate blend settings and speaker operation need testing. The two files evo0.bin and evo1.bin alternate, with revision, sequence, range and digest checks. The profile matches the device model and firmware revision, not the unit serial or the connected listening equipment. Remove headphones and mute speakers before rebooting, especially when switching devices. The previous output level may return immediately. Back up both profiles before changing the card.

A trial reverts to the normal kernel on the next ordinary reboot. v0.4 BASE ignores these profiles. Install v0.4.1 as the normal image to recall after a cold start. Preserve v0.4 as a backup. Never interrupt SD writes.

USB references for the independent implementation include [OpenEvo](https://github.com/saikhurana98/OpenEvo/blob/HEAD/PROTOCOL.md) and [audient-evo-py](https://github.com/vanzaho/audient-evo-py/blob/HEAD/evo/controller.py).

## Local build

Run Build.ps1 in this directory using the existing Windows workspace. The script uses the sibling circle checkout and extracts its pinned revision to work/circle04 to keep multicore objects separate from earlier builds. It expects the project-local Arm GNU 14.3, xPack make 4.4.1 and Rust 1.88 tools and Boot-v0.2 firmware. Test-Dsp.ps1 uses the wasm32-unknown-unknown Rust target and Node to check the same DSP on the laptop and the dashboard logic against simulated readings. Keep Circle source and notices with any binary distribution. Exclude private SD backups from Git.
