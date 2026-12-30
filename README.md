# OpenRig for Raspberry Pi

A guitar amp and effects processor that runs on a bare Raspberry Pi 4 with a USB audio interface, and a Windows app to edit it over your network.

It is [OpenRig for ToneX One](https://github.com/askitcommv-bit/openrig-tonex-one) by [askit.fun](https://askit.fun), moved from the pedal's processor to the Pi: the same app, presets and effects, on a computer that has room for full-size NAM captures, three of them if you like, and for bigger reverbs including convolution reverbs up to ten seconds in length. There is no Linux on the Pi. The engine is the only program running on it.

![The app with a full chain of 20 blocks](docs/app.png)

> [!NOTE]
> This is young software, written with AI help and tested by one guitarist on one Raspberry Pi 4B. It works well there. Expect rough edges elsewhere, and please report them under **Issues** here, not to the OpenRig for ToneX One project: they didn't make this version and can't help with it.

## What it does

- **Two NAM captures at once, in A2-Full or A2-Lite.** Load `.nam` or `.namb` files (NAM A2 captures) from the app, or use one of 16 built-in amp models.
- **A NAM pedal in front of them**: a Drive block can play a third capture, of an overdrive, fuzz or preamp, with gain, tone, level and clean blend.
- **Two cabs**: your own IRs as `.wav`, or 16 built-in cabinets with two movable mics.
- **A chain of up to 20 blocks** in any order: two amps, two cabs and 16 effects, in one line or split into two paths.
- **Effects**: gates, compressors, drives, boosts, fuzz, EQs, dynamic EQ, wah and filters, pitch, chorus, flanger, phaser, rotary, tremolo, delays, reverbs, freeze, feedback, lo-fi and more. Up to two each of delay, reverb, pitch and Mod 1.
- **Six reverbs that exist only here**: Lush Hall, Lush Plate, Lush Room, Lush Bloom, Lush Choir and Lush Sky.
- **Reverbs from impulse responses**: load WAV files of real halls, plates and springs, up to 10 seconds in stereo. The Pi keeps up to 100 of them for all presets.
- **Four modulation effects that exist only here**: Lush Chorus with up to eight voices, Wide Chorus, True TZF (a flanger that sweeps right through zero), and the barber pole Endless Flanger.
- **Effects you can load** from files, as you load captures: a rotary speaker and a multi-stage phaser come with it, as many of them in a preset as you like. [You can write your own.](raspberry-pi/effects/README.md)
- **150 presets** on the SD card that follow each other without a gap, setlists, a looper, a tuner and tap tempo.
- **A riff recorder**: record up to 30 seconds of dry guitar and let the Pi loop it while you turn knobs.
- **MIDI controllers** on the Pi's USB ports or through the audio interface, with learning in the app, for nearly every knob. They also work without the app.
- **Cable or WiFi.** The app finds the Pi by itself, installs updates over the network, and can go back to the version before.

How much it can carry: two A2-Full amps, an A2-Full pedal and Lush Sky play without dropouts on a Pi 4B. With a reverb from an impulse response the pedal plays A2-Lite instead; the app sees to that. Boards from revision 1.4 on run at 1.8 GHz, which gives heavy presets more room.

## What you need

- A **Raspberry Pi 4 Model B**, any memory size, with a good power supply and some cooling. Other models won't work, or haven't been tried (Pi 400, Compute Module 4).
- A **class-compliant USB audio interface** that runs at 48 kHz.
- A **microSD card**, an **HDMI screen** (to see the pairing code once) and a **network cable** for the first start.
- A **Windows PC** (64-bit) on the same network for the app.

| Interface | Tested |
|---|---|
| RME Babyface Pro (class-compliant mode) | Yes, daily use |
| Audient EVO 4 | Yes |
| Others that are class compliant at 48 kHz | Should work. Tell us. |

## Install

Get the two files from [Releases](https://github.com/thuneau/openrig-pi/releases): `OpenRig-Pi-SD-card-….zip` and `OpenRig-Pi-….exe`.

1. **Turn your speakers or headphones down.** Keep them down until you know how loud it is.
2. Format the SD card as **FAT32** (this erases it) and copy everything inside the zip onto it. Copy the files themselves, not a folder.
3. Put the card in the Pi. Connect the audio interface, the HDMI screen (the port next to the power socket) and the network cable, then power it on. After a few seconds the screen shows the status and the Pi's address.
4. Start the app. Windows may warn you, because the app isn't signed: **More info**, then **Run anyway**. The app looks for the Pi. If it doesn't find it, type the address from the Pi's screen.
5. Press **Pi** at the top, then **Show the code**, and type the code from the Pi's screen. That pairs this computer. After that you can choose the guitar input, the outputs and the latency there, and set up WiFi.
6. A new Pi starts in bypass, so you hear the dry guitar. Click **Bypass: ON** above the chain to hear the preset.

**To load an effect** such as `Stage-Phaser.rfx` from the release, choose **Load effect…** in an Extended FX block. For your own reverbs, choose **IR Reverb** in a reverb block and load a WAV file.

Later versions install from the app. It carries the matching version for the Pi: press **Pi**, then **Update to v…**. The new version starts as a trial. If it's good, press **Keep this version**. If not, switch the Pi off and on, and the old one is back.

## Good to know

- **Latency** is a setting: the Pi holds 144, 96 or 64 samples in reserve (3, 2 or 1.3 ms). The interface and USB add their own.
- **Presets from OpenRig for ToneX One** load here. Presets made here load there too, as long as they use no more than the pedal's 14 blocks. A lush reverb or modulation effect plays there as the ordinary one nearest to it, a NAM pedal as the Green 808 overdrive.
- **Output level**: a new Pi starts quietly, at -12 dB. Turn it up under **Output**, below the limiter: at 0 dB the interface gets the full level.
- **Older NAM captures** (made before A2) are too big for this engine.
- **Security**: changing the Pi itself (updates, WiFi, restart, installing effects) takes a paired app. Changing sounds doesn't: anyone on your network can. Don't open its ports to the internet.
- **Browsing TONE3000 inside the app** needs a TONE3000 key of your own. Files you downloaded there load as usual.

## Not there yet

Lights on MIDI controllers, pairing without a screen, macOS and Linux versions of the app that someone has tried.

## Build it yourself

**The Pi**, on Linux with `gcc-aarch64-linux-gnu`, `g++-aarch64-linux-gnu`, Python 3 and `patch`:

```sh
git clone https://github.com/thuneau/openrig-pi
git clone --branch evo4 https://github.com/thuneau/circle
cd openrig-pi/raspberry-pi
./build.sh ../../circle                       # makes kernel8-rpi4.img
./sdcard.sh kernel8-rpi4.img /tmp/sdcard      # adds the Raspberry Pi's start files
```

**The app**, with Rust, on Windows:

```sh
set OPENRIG_PI_IMAGE=C:\path\to\kernel8-rpi4.img
cargo build --release --manifest-path tonex-one/software/Cargo.toml -p tonex-one-software --bin openrig-tonex-one
```

Name the program `OpenRig-Pi.exe`, or start it with `--pi`: that is how it knows it's for a Pi.

How it works inside, and the tests: [raspberry-pi/README.md](raspberry-pi/README.md).

| Folder | What it is |
|---|---|
| `raspberry-pi/` | Everything that is only for the Pi: start-up, USB audio, network, SD card, lush reverbs and modulation |
| `tonex-one/nam-a2/fw/` | The pedal's firmware. The Pi runs its engine; changes for the Pi are marked `OPENRIG_PI` |
| `tonex-one/software/`, `core/` | The app |

The pages in `tonex-one/` and `core/` come from OpenRig for ToneX One and describe the pedal.

## Authors

- **[thuneau](https://github.com/thuneau)**: the idea, the direction, all the testing and listening.
- **Codex** (OpenAI): v0.1 to v0.4.1. The first sound on the Pi, USB audio with the EVO 4, the amps and effects of the first rigs, network control, and trying a new version with a way back, which updates still use.
- **Claude** (Anthropic): from v0.5 on. The pedal's whole engine, A2-Full captures, the connection to the OpenRig app, WiFi, saving, other interfaces and the lush reverbs and modulation.

## Thanks and licenses

- [OpenRig for ToneX One](https://github.com/askitcommv-bit/openrig-tonex-one) by askit.fun: the engine, the effects and the app. MIT. If you like this, [support them](https://askit.fun/openrig/support/).
- [Circle](https://github.com/rsta2/circle) by Rene Stange: what replaces an operating system on the Pi. GPL v3.
- [Neural Amp Modeler](https://github.com/sdatkinson/neural-amp-modeler) by Steven Atkinson, and [TONE3000's A2 engines](https://github.com/tone-3000/embedded). MIT.
- [Monocypher](https://monocypher.org) by Loup Vaillant, [hostap](https://github.com/rsta2/hostap) for WiFi (BSD), and the start files and WiFi firmware for the Raspberry Pi by Broadcom, Cypress and Raspberry Pi Ltd, under their own licenses.

The source in this repository is under the [MIT License](LICENSE), except where a file says otherwise. The finished program for the Pi (`kernel8-rpi4.img`) contains Circle, so it is distributed under the [GNU GPL v3](raspberry-pi/LICENSE-GPL-3.0.txt). This repository, together with [thuneau/circle](https://github.com/thuneau/circle/tree/evo4), is its source.

**No warranty.** Software like this can make sudden loud noises. Protect your ears and speakers. You use it at your own risk.

An independent project, not affiliated with askit.fun, IK Multimedia, Raspberry Pi Ltd, RME, Audient, Lexicon or any other company named here. The names belong to their owners.
