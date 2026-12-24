// SPDX-License-Identifier: MIT OR Apache-2.0
#![no_std]
#![allow(dead_code)]
mod math { include!(env!("PI_MATH")); }
mod block {
    pub struct BlockCtx;
    pub struct FxBlock { pub sub: u8, pub p: [u8; 4] }
}
#[path = "../core/crates/openrig-fx/src/dsp/filter.rs"]
mod filter;

use core::mem::MaybeUninit;
use filter::Filter;
use block::{BlockCtx, FxBlock};

struct Rack { wah: Filter, lfo: Filter, blend: [f32; 2] }
static mut STATE: MaybeUninit<Rack> = MaybeUninit::uninit();

// Initialize before enabling streaming. The RX callback is the only subsequent owner.
#[no_mangle]
pub unsafe extern "C" fn rig_init() {
    core::ptr::addr_of_mut!(STATE).write(MaybeUninit::new(Rack {
        wah: Filter::new(), lfo: Filter::new(), blend: [0.0; 2],
    }));
}

// One mono block in place. Exactly 48 signed, right-justified PCM24 samples.
// Mode 0 dry, 1 envelope, 2 LFO. Both filters stay warm through a 5 ms fade.
#[no_mangle]
pub unsafe extern "C" fn rig_process(p: *mut [i32;48], mode: u32) {
    let rack = &mut *core::ptr::addr_of_mut!(STATE).cast::<Rack>();
    let pcm = &mut *p;
    let dry = pcm.map(|v| v as f32 * (1.0 / 8388608.0));
    let mut wah = dry;
    let mut lfo = dry;
    let mut right = dry;
    rack.wah.process(&mut wah, &mut right, &FxBlock{sub:0,p:[68,54,83,108]}, &BlockCtx);
    right = dry;
    rack.lfo.process(&mut lfo, &mut right, &FxBlock{sub:4,p:[13,54,83,108]}, &BlockCtx);
    let target = [if mode == 1 {1.0} else {0.0}, if mode == 2 {1.0} else {0.0}];
    for i in 0..48 {
        for (g, t) in rack.blend.iter_mut().zip(target) {
            *g += (t - *g).clamp(-1.0/240.0, 1.0/240.0);
        }
        let y = dry[i] + (wah[i]-dry[i])*rack.blend[0] + (lfo[i]-dry[i])*rack.blend[1];
        pcm[i] = (y * 2097152.0).clamp(-8388608.0,8388607.0) as i32;
    }
}
#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! { loop { core::hint::spin_loop() } }

// Windows test DLL links without a C runtime.
#[cfg(windows)]
#[no_mangle]
unsafe extern "C" fn memcpy(dst:*mut u8, src:*const u8, n:usize) -> *mut u8 {
    for i in 0..n { dst.add(i).write_volatile(src.add(i).read_volatile()); }
    dst
}
