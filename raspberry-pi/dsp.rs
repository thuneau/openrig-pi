// SPDX-License-Identifier: MIT OR Apache-2.0
#![no_std]
#![allow(dead_code)]
mod math {
    include!(env!("PI_MATH"));
    pub type Fxs = f32;
    pub fn fxs_ld(x: f32) -> f32 {
        x
    }
    pub fn fxs_st(x: f32) -> f32 {
        x.clamp(-0.999, 0.999)
    }
}
mod block {
    use crate::math::Buf;
    #[derive(Clone, Copy)]
    pub struct FxBlock {
        pub sub: u8,
        pub p: [u8; 4],
    }
    impl FxBlock {
        pub fn new(sub: u8, p: [u8; 4]) -> Self {
            Self { sub, p }
        }
    }
    pub struct BlockCtx<'a> {
        pub dry: &'a Buf,
        pub time_lvl: f32,
        pub time_lvl_inv: f32,
        pub input_en: bool,
    }
    #[derive(Clone, Copy)]
    pub struct ToneCfg {
        pub dly_lo_cc: u8,
        pub dly_hi_cc: u8,
        pub dly_duck_cc: u8,
    }
    impl Default for ToneCfg {
        fn default() -> Self {
            Self {
                dly_lo_cc: 10,
                dly_hi_cc: 94,
                dly_duck_cc: 22,
            }
        }
    }
    impl ToneCfg {
        pub fn kill_dry(&self) -> bool {
            false
        }
        pub fn sanitized(&self) -> Self {
            *self
        }
        pub fn comp_hiss_guard(&self) -> bool {
            true
        }
        pub fn gate_sidechain(&self) -> bool {
            true
        }
    }
}
#[path = "../core/crates/openrig-fx/src/dsp/amp_sim.rs"]
mod amp_sim;
#[path = "../core/crates/openrig-fx/src/dsp/comp.rs"]
mod comp;
#[path = "../core/crates/openrig-fx/src/dsp/drive.rs"]
mod drive;
#[path = "../core/crates/openrig-fx/src/dsp/gate.rs"]
mod gate;
mod cab {
    include!(concat!(env!("RIG_BUILD"), "/rig-cab.rs"));
}
mod modulation {
    include!(concat!(env!("RIG_BUILD"), "/rig-modulation.rs"));
}
mod delay {
    include!(concat!(env!("RIG_BUILD"), "/rig-delay.rs"));
}
mod plate {
    include!(concat!(env!("RIG_BUILD"), "/rig-plate.rs"));
}
#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    #[cfg(target_arch = "wasm32")]
    core::arch::wasm32::unreachable();
    #[cfg(not(target_arch = "wasm32"))]
    loop {
        core::hint::spin_loop()
    }
}

use block::{BlockCtx, FxBlock as Fx, ToneCfg};
use core::mem::MaybeUninit;
use math::Buf;

struct Rack {
    gate: gate::Gate,
    comp: comp::Comp,
    drive: drive::Drive,
    amp: amp_sim::AmpSim,
    chorus: modulation::Modulation,
    delay: delay::Delay,
    plate: plate::Plate,
    ir: [[f32; 1024]; 4],
    history: [f32; 1072],
    active: u32,
    plate_mix: f32,
    fade: f32,
    gain: f32,
}

static mut STATE: MaybeUninit<Rack> = MaybeUninit::uninit();

// Called once, exclusively on the DSP core before enabling the stream.
#[no_mangle]
pub unsafe extern "C" fn rig_init() {
    core::ptr::addr_of_mut!(STATE).write(MaybeUninit::new(Rack {
        gate: gate::Gate::new(),
        comp: comp::Comp::new(),
        drive: drive::Drive::new(),
        amp: amp_sim::AmpSim::new(),
        chorus: modulation::Modulation::new(),
        delay: delay::Delay::new(),
        plate: plate::Plate::new(),
        ir: [cab::make(8), cab::make(2), cab::make(1), cab::make(11)],
        history: [0.; 1072],
        active: 0,
        plate_mix: 0.,
        fade: 0.,
        gain: 0.25,
    }));
}

// Fixed speaker and mic IRs, synthesized by OpenRig once at boot.
// Inner loop runs across output samples to permit SIMD without reassociating sums.
fn convolve(hist: &mut [f32; 1072], ir: &[f32; 1024], x: &mut Buf) {
    hist.copy_within(48..1072, 0);
    hist[1024..].copy_from_slice(x);
    x.fill(0.);
    for (tap, &coef) in ir.iter().enumerate() {
        for i in 0..48 {
            x[i] += coef * hist[1024 - tap + i];
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn rig_process(
    input: *const [i32; 48],
    output: *mut [i32; 96],
    control: u32,
) {
    let rack = &mut *core::ptr::addr_of_mut!(STATE).cast::<Rack>();
    let pcm = &mut *output;
    let dry = (*input).map(|v| v as f32 / 8388608.);
    let mut l = dry;
    let mut r = dry;
    let tone = ToneCfg::default();
    let ctx = BlockCtx {
        dry: &dry,
        time_lvl: 1.,
        time_lvl_inv: 1.,
        input_en: true,
    };
    // Ramp to dry before changing routing. Then bring up the requested rig.
    let requested = control & 0x3ff;
    if rack.fade == 0. && requested != rack.active {
        if (requested ^ rack.active) & 0x300 != 0 {
            rack.amp.reset();
            rack.history.fill(0.);
        }
        // Do not replay an old frozen delay or reverb when a block returns.
        let changed = requested ^ rack.active;
        if changed & 4 != 0 {
            rack.drive.reset();
        }
        if changed & 8 != 0 {
            rack.amp.reset();
        }
        if changed & 16 != 0 {
            rack.history.fill(0.);
        }
        if changed & 32 != 0 {
            rack.chorus.reset();
        }
        if changed & 64 != 0 {
            rack.delay.request_clear();
        }
        if changed & 128 != 0 {
            rack.plate.reset();
            rack.plate_mix = 0.;
        }
        rack.active = requested;
    }
    let bits = rack.active;
    let index = (bits >> 8) as usize;
    let ambient = index == 3;
    if bits & 1 != 0 {
        rack.gate
            .process(&mut l, &mut r, &Fx::new(0, [37, 47, 42, 0]), &tone, &ctx);
    }
    if bits & 2 != 0 {
        rack.comp
            .process(&mut l, &mut r, &Fx::new(4, [42, 72, 64, 60]), &ctx);
    }
    if bits & 4 != 0 {
        rack.drive
            .process(&mut l, &mut r, &Fx::new(0, [22, 58, 57, 9]), &ctx);
    }
    if bits & 8 != 0 {
        let (model, gain, level) = [(1, 33, 93), (6, 66, 19), (11, 80, 43), (3, 31, 77)][index];
        rack.amp
            .process(&mut l, &mut r, &Fx::new(model, [gain, 61, 60, level]));
    }
    if bits & 16 != 0 {
        convolve(&mut rack.history, &rack.ir[index], &mut l);
        r = l;
    }
    if bits & 32 != 0 {
        rack.chorus
            .process(&mut l, &mut r, &Fx::new(0, [16, 46, 42, 12]), &ctx);
    }
    if bits & 64 != 0 {
        rack.delay.process(
            &mut l,
            &mut r,
            &Fx::new(
                1,
                [
                    49,
                    if ambient { 69 } else { 45 },
                    if ambient { 46 } else { 28 },
                    80,
                ],
            ),
            &tone,
            None,
            &ctx,
        );
    }
    if bits & 128 != 0 {
        let mut mono = [0.; 48];
        let mut a = [0.; 48];
        let mut b = a;
        for i in 0..48 {
            mono[i] = (l[i] + r[i]) * 0.25;
        }
        rack.plate.block(
            plate::PlateMode::Plate,
            &mono,
            &mut a,
            &mut b,
            if ambient { 0.8 } else { 0.48 },
            0.56,
            0.,
            0,
        );
        // Match OpenRig plate_inner at full width, with an additive wet return.
        let target_mix = ((control >> 17) & 127) as f32 * (0.78 / 127.0);
        for i in 0..48 {
            rack.plate_mix += 0.008 * (target_mix - rack.plate_mix);
            l[i] += rack.plate_mix * a[i];
            r[i] += rack.plate_mix * b[i];
        }
    }
    let target = if requested != bits || control & 1024 != 0 {
        0.
    } else {
        1.
    };
    let gain = ((control >> 12) & 31).min(16) as f32 / 32.;
    for i in 0..48 {
        rack.fade += (target - rack.fade).clamp(-0.005, 0.005);
        rack.gain += (gain - rack.gain).clamp(-0.001, 0.001);
        for (ch, v) in [l[i], r[i]].into_iter().enumerate() {
            let x = if rack.fade == 0. {
                dry[i]
            } else {
                dry[i] + rack.fade * (v - dry[i])
            };
            pcm[2 * i + ch] = (x * rack.gain * 8388608.).clamp(-8388608., 8388607.) as i32;
        }
    }
}

#[cfg(target_arch = "wasm32")]
#[no_mangle]
pub static mut BUFFER: [i32; 144] = [0; 144];
