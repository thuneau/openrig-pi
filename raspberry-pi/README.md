# OpenRig on the Pi: how it works

For using it, see the [main page](../README.md). This is for people who want to read or change the code.

The ToneX pedal's own sound engine (`tonex-one/nam-a2/fw`, firmware v1.4.16) runs on a bare-metal Raspberry Pi 4B, on top of [Circle](https://github.com/rsta2/circle). `engine/` runs the pedal's firmware files with edits guarded by `OPENRIG_PI`; pedal builds are not affected. NAM captures run on TONE3000's AArch64 engine (`engine/deps`, MIT).

| Core | Does |
|---|---|
| 0 | USB, screen, network, SD card |
| 1 | The engine, in blocks of 24 samples (0.5 ms). Between blocks: messages, preset changes |
| 2 | The second of two captures that play side by side, within the same block (`engine/pi_par.h`) |
| 3 | The long part of a reverb from an impulse response (`engine/pi_ir.c`) |

Measured on a Pi 4B with an RME Babyface Pro: two A2-Full captures in series and Lush Sky, 37.3 % of core 1, slowest block 297 of 500 us, no dropouts. That was at 1.5 GHz. `arm_boost=1` in `config.txt` and `tryboot.txt` lets boards with the newer power supply (revision 1.4 on) run at 1.8 GHz; `board` and `mhz` in `/status.json` tell. The clock stays at its highest, except from 77 °C until the Pi has cooled down to 68 °C.

## The chain

The pedal has 14 blocks: two amps, two cabs and ten effects. The Pi has six effects more (`FX_X1` to `FX_X6` in `fx.h`, blocks 14 to 19), which take any type.

- **On the card** a preset keeps the layout of a 14-block one, and the six are in bytes that used to be free (`ps_disk_t` in `preset_store.c`). Older versions read it, without the six.
- **In files** the lists are 14 long while nobody uses the six (`per_block` in `pod-midi`), so OpenRig for ToneX reads them.
- `5D 00` tells the app how many blocks a Pi has. The app doesn't edit a Pi with another number; it offers to update it.
- A knob target can't be one of the six, and the onboard MIDI map can't switch the type of blocks 16 to 19: their numbers don't fit there. The app does the latter itself.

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

## Reverbs from impulse responses

`engine/pi_ir.c`. The app turns a WAV (1, 2 or 4 channels, any rate) into a library file: 48 kHz, at most 10 s, without the pause before the sound, all equally loud (`pod-midi/src/pi_ir.rs`). The Pi keeps up to 100 as `ir/1.rir` to `ir/100.rir` on the card and all of them in memory. A preset holds only the number, in the reverb block's fourth extra setting; the third is 7 and the type Hall, which is what a ToneX plays. Settings 1 and 2 are Low cut and Pre-delay.

The engine's core plays the first 12 ms sample by sample, so the reverb adds no latency. Core 3 calculates the rest ahead: blocks of 256 samples up to 0.18 s, then of 4096, a small piece every half millisecond. In one go they pushed the captures out of the cache the cores share, and the amps were late (v0.21.0). A changed Decay or file is prepared there too and faded in. `/status.json` has its load (`tail`, tenths of a percent) and how many blocks weren't ready in time (`taillate`; should stay 0). `calmmax` and `calmlate` are the slowest block and the late ones without the second after a change of preset or reverb. Tests: `engine/test/ir_test.c` against a plain convolution, `irfx_test.c` in the engine, and `a_reverb_file_is_kept` and `every_reverb_file_arrives` in the app.

## Modulation effects of the Pi's own

`engine/fx_sweep.c`, one instance for every block. Modulation 1's third extra setting (1 to 4) chooses them:

| | Stored as, and played by a ToneX as | Extra settings 1, 2 and 4 |
|---|---|---|
| Lush Chorus: 2 to 8 voices | Tri-Chorus | Tone, Voices, Spacing |
| Wide Chorus: two delays a side, resting at the ends | Stereo Chorus | Tone, Delay |
| True TZF: a flanger through zero, without latency | Jet Thru-Zero Flanger | Tone, Stereo, silent at zero |
| Endless Flanger: barber pole | Classic Flanger | Tone, Stereo, rising |

Rate runs from 0.03 to 8 Hz in even steps of pitch, so a ToneX plays the preset at another speed. Test: `engine/test/sweep_test.c`.

`engine/rig_fx.h` is the interface these and the reverbs are written to, and loaded effects too. Tests: `engine/test/lush_test.c`, and `effects_test.c`, which plays through every effect type and fails if one does nothing.

## Effects from files

[`effects/`](effects/README.md) has the format, the tool that builds them and the first one, a phaser. `engine/pi_fx.c` loads them, `effects.h` stores them (`fx/1.rfx` to `fx/50.rfx`) and makes their memory executable, and `engine/pi_guard.S` ends a call that crashes. Installing and removing are signed commands (24 and 25, `remote.h`); the list goes over the app's connection (`5D 10`, `5D 11`).

## Riff recorder

The Pi records up to 30 s of the dry guitar in memory (before the input trim) and loops it in the guitar's place, so a sound can be adjusted hands-free (`engine/pi_riff.c`). The app sends commands (`5D 07`), gets a copy as it is recorded, trims it, and saves and loads WAV files on the computer. The Pi keeps no riffs itself, and stops looping when the app goes away. Tests: `engine/test/riff_test.c`, and `the_riff_recorder_works` in the app.

## MIDI controllers

Any class-compliant USB MIDI device on a USB port of the Pi (`controller.h`): a cable, a pedalboard, the MIDI input of an audio interface. It can be plugged in at any time. What it sends goes to core 1, where the MIDI map of the pedal firmware runs it, with or without the app. The app hears each message too (`5D 04 <status> <data 1> <data 2>`, `5D 05 <names>`), so that Controllers > Footswitch and knobs can learn it. While it learns (`5D 06 1`, ends by itself after 30 s) nothing runs. Lights are not sent back to the controller yet. Test: `engine/test/pi_host.c` with `PI_HOST_MIDI`, and `a_controller_on_the_pi_works` in the app.

## The OpenRig app

`tonex-one/software` is the same app for the pedal and the Pi. `--pi`, `--pi <address>` or a program file whose name starts with `OpenRig-Pi` opens it for a Pi: it asks for the address on the Pi's screen, keeps its setlists in its own folder (`pedals/raspberry-pi`) and never looks at USB.

- The Pi listens on TCP port 5504 (`link.h`) and speaks the pedal's own SysEx protocol as a plain stream. `engine/pi_main.c` includes the pedal's `main.c` whole and stands in for its hardware. One app at a time: a new connection takes over.
- There is no login on this port: anyone on the same network can change sounds. Changing the Pi itself needs a paired app.
- Commands for the pedal's flash, update mode and test probes are refused.
- Command 0x5D is the Pi's own: what it can do, and A2-Full weights (`pi_main.c`).
- The Pi reports itself like an installed pedal: Save, Push and auto-save write its card.

## Saving on the SD card

The pedal's firmware saves to its boot flash. On the Pi a piece of memory stands in for that flash, so saving is instant and never stops the audio, and core 0 copies what changed to `store0.bin` and `store1.bin` (11.6 MB each) on the card. Each file is a whole state with a CRC per 4 KB. A CRC only tells whether a sector is damaged, not whether two are the same: presets end with a CRC of their own, and then every one of them has the same (up to v0.17.0 that could bring back an older preset after a restart). They are written in turn and the header goes last, so a power cut costs at most the save under way (`engine/pi_store.c`; `engine/test/store_test.c` cuts the power hundreds of times). The screen's "Presets:" line says when everything is on the card.

Kept: presets, captures in both sizes, IRs, the MIDI map, the global settings, the output level and the preset last played. With saved presets the Pi starts playing, not in bypass. Two unusable files are set aside as `store0.bad` and `store1.bad`. Delete `store0.bin` and `store1.bin` to start afresh.

"Between" on the screen is the longest piece of work between two audio blocks (messages, saving, preset changes). It must stay well under the 3 ms audio reserve.

## WiFi

The Pi joins an existing WPA2 network (`network.h`, Circle's `addon/wlan`). Its settings are `wifi.cfg` on the SD card, in wpa_supplicant's format, sent with the signed command `wifi` or written there on a computer. The Pi reads it at start:

- no `wifi.cfg`: the cable.
- `wifi.cfg`: WiFi once it is connected. If it isn't after 30 seconds and a cable is in, the cable, until the next start.

A `country=` line is needed. `#name=` repeats the network's name for the screen. The WiFi chip's own program (Cypress / Broadcom, redistributable, not GPL) is fetched by `build.sh` and packed into the image (`wifi/`).

The app finds the Pi by itself: it sends `OPENRIG?` to everyone on UDP port 5504 and the Pi answers.

## When the connection drops

The app keeps edits that aren't saved yet and plays them again once the Pi is back. A pedal on USB starts from its saved presets instead. Test: `an_effect_survives_a_bad_line`.

## Pairing and updates

Port 80 takes signed commands (`remote.h`; Ed25519, [Monocypher](https://monocypher.org)). `GET /challenge` returns a 32-character nonce; `POST /rig` takes one multipart part with the signature, the nonce, one byte for the command and its data. The Pi obeys up to four paired apps (`owners.key` on the card). To pair, the app signs the code on the Pi's screen; the code itself isn't sent, and works for one try. A build with `owner.h` also obeys that key, for `rig.cjs`. Answers are not signed, and sounds (port 5504) need no pairing.

An update is written to `rigtest.img`, read back and compared, and started once with the Raspberry Pi's [tryboot](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html#tryboot). `keep` makes it `kernel8-rpi4.img`; the one before stays as `kernel8-old.img`. If a card doesn't start any more, copy `kernel8-rpi4.img` from the release onto it.

## Audio interfaces

`interface.h`, `pcm.h` and `usb/circle.patch`: any class compliant USB audio interface with inputs and outputs at 48 kHz. The guitar input, the outputs and the reserve (144, 96 or 64 samples) are kept for each interface. For an Audient EVO 4 the Pi also saves and restores the unit's own gain and mix settings (`evo.h`, `evo0.bin` and `evo1.bin`), with thanks to [OpenEvo](https://github.com/saikhurana98/OpenEvo) and [audient-evo-py](https://github.com/vanzaho/audient-evo-py) for what they found out.

## The NAM pedal

A third capture in a preset, played by a Drive block (`run_ped` in `dsp.c`). In presets and messages it is the first Drive type, TS808, with `1` as the block's third extra setting: a pedal ignores that and plays the TS808. It loads like the amps' captures, as unit 2 (`13 <preset> 02`), and `5D 09` and `5D 0A` ask for it and take it out. It has two engines of its own, so the next preset's capture is warm before the fade, whatever the amps do. On the card, its place and checksum are in bytes that were free; a version that doesn't know them may use the capture's place for something else, and the checksum tells. Test: `engine/test/ped_test.c`, and `a_nam_pedal_is_kept` in the app.

Three A2-Full captures and a reverb from an impulse response together were late now and then, even at 1.8 GHz (543 of 500 us). So the app sets the pedal to A2-Lite when both amps are full and such a reverb is in the chain (`hold_nam_pedal_lite`). Only the app does this: the Pi plays a preset as it was saved.

## Output level

The last thing before the interface, after the output limiter: 0 to -60 dB in steps of 0.5, or off, for all presets (`5D 0B`; + and - on the keyboard). The old number, 0 to 16, is kept beside it for older versions and is what the signed command `level` sets.

## A2-Full captures

An A2 `.nam` file holds two sizes of the same capture. The pedal can only run A2-Lite. The Pi runs either (`engine/pi_nam.c`). The app sends A2-Full unless the NAM block is set to A2-Lite; the choice is kept in the preset. Lite saves CPU, not latency.

To test with a capture, give it to the build and it puts the Full size on preset 1, the Lite size on preset 2 with otherwise equal settings, and the Full size through the ambient effects on preset 3:

    ./build.sh ../../circle capture.nam

Captures belong to their makers: keep them out of the repository.

## Build and test (Linux)

    ./build.sh ../../circle            # kernel8-rpi4.img; the fork thuneau/circle, branch evo4, beside this repository
    ./sdcard.sh kernel8-rpi4.img folder # the files for a new SD card
    ./engine/test/run.sh               # the engine under emulation: sound, switching, silence
    ./engine/test/selftest.sh          # boots the kernel on an emulated Pi 3
    sudo ./engine/test/nettest.sh      # the same with a network: the app can connect to 10.99.0.2

`engine/test/pi_host.c` is the engine and its connection as a Linux program. `app/src/tonex/pi_link_test.rs` runs the real app against either.

Emulation checks behaviour, never speed. Read the CPU load on the Pi: "DSP" is the share of each block, "Max" the longest block.
