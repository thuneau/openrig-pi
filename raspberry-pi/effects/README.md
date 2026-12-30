# Effects you can load

An effect for OpenRig on the Raspberry Pi is one file (`.rfx`). The app installs it with **Load effect…** in an Extended FX block, the Pi keeps up to 50 on its card, and the block shows the knobs the effect asks for.

**The format isn't final yet.** Until it is, a new version of OpenRig may need effects to be built again.

## An effect is a program

It runs directly on the Pi, without anything in between, and can do anything there. So only an app that is paired with the Pi can install one, and it asks first. Install only what you trust.

Mistakes are caught as far as possible: an effect that crashes, takes more than half of the time there is for a block, or puts out something that isn't sound is stopped, and its block passes the signal on. One that never returns is noticed after two seconds; the Pi then restarts without it. What isn't caught: an effect that writes into memory that isn't its own.

## Write one

`phaser.c` is a whole one, and `rotary.c` one with a button and meters. `maths.h` has the roots, sines and powers it needs. The rules are in [`rig_fx.h`](../engine/rig_fx.h):

- plain C, 48 kHz, stereo in, the effect alone out: the block mixes it with the guitar
- `const rig_fx_t rig_fx` names the effect, its author, up to 6 knobs and how much memory it needs (up to 256 KB)
- `more` asks for up to 4 MB besides, for recordings: over 10 seconds in stereo. `rig_fx_more()` says where it is. It isn't zero at the start, so remember how much you have written
- everything that changes lives in that memory. No global variables: several blocks can play the same effect
- no library: no `sin`, no `malloc`. `memset` and `memcpy` are there
- `process` has 500 µs for everything in the preset. Knobs may jump, so follow them softly
- a knob with the choices `Off|On` is a button. Among the first three knobs, a foot switch can press it: it sends 127 and 0 to that knob
- `shows` names up to 4 meters. The memory then begins with a `rig_fx_show_t`, where the effect puts their levels
- `knob[RIG_FX_BPM]` is the tempo, `knob[RIG_FX_BEAT]` the beat at the start of the block, from 0 to 24 and over again
- a first knob in `Hz` follows the tempo when the player wants that

```sh
sudo apt install gcc-aarch64-linux-gnu
python3 build.py my_effect.c        # -> my_effect.rfx
```

## In a preset

A loaded effect is an Extended FX of type 7, which a ToneX leaves out, with 20 + its number as the third extra setting. (In v0.22 it was a Stereo Chorus; that still plays, and the app moves it.) Every block that plays one has memory of its own. Its knobs 1, 2 and 3 are the block's knobs 1, 2 and 4, its knobs 4 to 6 the extra settings 1, 2 and 4. A preset holds only the number, so on another Pi the effect has to have the same one.

Tests: `engine/test/fxload_test.c` (a file through the loader), and in the app `effects_are_installed` and `a_hanging_effect_is_left_out` on the emulated Pi.
