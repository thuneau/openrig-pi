# Changes

The history of OpenRig for ToneX One, which this is made from, is in [tonex-one/CHANGELOG.md](tonex-one/CHANGELOG.md). This version is based on its v1.6.2 (firmware v1.4.16).

## v0.24.3, 2026-12-29

- **Fixed: the Pi could fail to start without a screen.** If it found no screen to set up at power-on, it stopped. Now it starts and plays without one.
- Everything that is new in OpenRig v1.6.1 and v1.6.2, on the Pi:
  - Preset changes without a gap: what two presets share plays on, and one amp goes over into the next. The NAM pedal and the Pi's own reverbs take part.
  - Knobs, sliders and the A/B blend move without steps under an expression pedal, and nearly every setting of a block can have a controller.
  - Twin Echo, a delay with two lines.
  - Swap with…: a preset trades places with one in any setlist.
  - Reset, Undo and A/B play the capture they bring back, at its own level.
  - Bypass fades, and what rings on is heard to its end.
- Save as…: puts what plays now, with its edits, into another preset, and the one it was made from stays as it was saved. Before, copying an edited preset could lose the split and some effects, change the original, and be gone after a restart of the Pi. A place that is taken is never replaced without asking.
- Rotary Speaker, a new effect to load: a tube amp, a turning horn and drum, and two microphones. A foot switch goes from slow to fast, and horn and drum each take their own time.
- Loaded effects are in Extended FX now, and as many blocks as you like can play one. Presets from v0.22 move there by themselves when they are played; save them to keep that.
- Loaded effects can have meters in the app, and one stays in its block when an older answer from the Pi arrives after it.
- The Pi's numbers tell late blocks, which the reserve covers, from gaps you can hear.
- The app shows a MIDI controller that was plugged into the Pi before the app connected.
- For those who write effects: up to 4 MB for recordings, buttons, meters, the tempo and the beat. Effects built for v0.22 still work; the new Rotary Speaker needs this version.

## v0.22.3, 2026-12-27

- Effects you can load: the Modulation 1 block installs effects from files (.rfx) on the Pi, after asking, from a paired app. An effect that crashes or takes too long is stopped, and one that hangs the Pi is left out after a restart.
- Stage Phaser, the first of them: 4 to 12 stages in stereo, four shapes of the sweep.
- IR Reverb, a new type in the reverb block: plays impulse responses from WAV files, up to 10 seconds in stereo, with Decay, High cut, Low cut, Width and Pre-delay. The Pi keeps up to 100 files for all presets. The long part of the reverb runs on a processor core of its own. With two A2-Full amps, the NAM pedal then plays A2-Lite: a third full capture is too much.
- Lush Chorus: the Voices slider stands on whole voices only.
- Edits that aren't saved yet are kept when the network drops out for a moment. They were gone before, and the saved preset played.
- New cards run the processor at 1.8 GHz on the boards made for it (Raspberry Pi 4B from revision 1.4 on). For a card you have already, copy `config.txt` and `tryboot.txt` from the SD card zip onto it.

## v0.20.1, 2026-12-27

- Four modulation effects of the Pi's own, in the Modulation 1 section:
  - Lush Chorus: 2 to 8 voices from left to right, each drifting in its own way.
  - Wide Chorus: a studio rack chorus that opens up the sides and leaves the middle clear.
  - True TZF: a flanger whose sweep rushes right through zero, as with two tape machines, and adds no latency.
  - Endless Flanger: a barber pole, falling or rising for ever.
- The app shows this project's version in its title, no longer that of the OpenRig app it is made from, and tells you when a newer release is on GitHub.
- Fixed: a click when changing presets with a chorus, flanger or phaser behind a delay or reverb.

A ToneX plays the nearest ordinary type instead.

## v0.19.1, 2026-12-26

- A NAM pedal: a Drive block can play a capture of its own, beside the two NAM amps, as A2-Full or A2-Lite. One per preset. A ToneX plays the Green 808 there instead.
- The output level is set in the app, under Output, up to 0 dB. It could reach -6 dB at most before. A new Pi still starts at -12 dB.
- Blocks switch on, off and to another type without a click.
- Fixed: a cut-off sound when changing presets with a drive or an amp behind a delay or reverb.
- Fixed: a lush reverb could turn into an ordinary one for a moment while its preset faded out.

Going back to v0.18.1 is possible, but presets lose their NAM pedal's capture there.

## v0.18.1, 2026-12-25

First public version.

- Up to 20 blocks in a chain: two amps, two cabs and 16 effects.
- Fixed: after switching the Pi off and on, a preset could come back as it was before the last save.
- The Showcase presets are set up anew for the Pi and its lush reverbs, and none of them clips any more.

## Before

- v0.15 to v0.17: Lush Hall, Plate, Room, Bloom, Choir and Sky.
- v0.14: the riff recorder.
- v0.13: MIDI controllers on the Pi's USB ports.
- v0.12: latency setting, 144, 96 or 64 samples.
- v0.11: a second core for a second capture.
- v0.10: any class compliant USB audio interface.
- v0.9: pairing, WiFi and updates from the app.
- v0.8: presets on the SD card.
- v0.6 and v0.7: the OpenRig app over the network.
- v0.5: the pedal's engine on the Pi, with A2-Full captures.
