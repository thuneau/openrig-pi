param([switch]$HostTest)
$ErrorActionPreference='Stop'
$work=(Resolve-Path "$PSScriptRoot/../../../work").Path
$rust="$work/rust/bin/rustc.exe"
$src=Get-Content "$PSScriptRoot/../core/crates/openrig-fx/src/math.rs" -Raw
# Only the four scalar helpers needed by filter.rs. No half, serde or allocator.
$env:PI_MATH="$work/pi-math.rs"
$helpers=foreach($fn in 'f_abs','fast_tanh','fast_exp2','lfo_sin_approx'){
 $m=[regex]::Match($src,"(?ms)^pub fn $fn\(.*?^\}")
 if(!$m.Success){throw "Missing $fn"}
 $m.Value
}
@('pub type Buf = [f32;48];') + $helpers | Set-Content -Encoding ascii $env:PI_MATH
$flags=@('--edition=2021','--crate-type=lib','--emit=obj','-Cpanic=abort','-Copt-level=3',"$PSScriptRoot/dsp.rs")
if($HostTest){
 & $rust @flags -o "$work/host.obj"
 if($LASTEXITCODE){throw 'Host compilation failed'}
 & "$work/rust/lib/rustlib/x86_64-pc-windows-gnu/bin/gcc-ld/lld-link.exe" /dll /noentry /nodefaultlib /export:rig_process /export:rig_init "$work/host.obj" "/out:$work/rig.dll"
 if($LASTEXITCODE){throw 'Host link failed'}
}else{
 & $rust @flags --target=aarch64-unknown-none -Ctarget-cpu=cortex-a72 -o "$PSScriptRoot/dsp.o"
 if($LASTEXITCODE){throw 'AArch64 DSP build failed'}
}
