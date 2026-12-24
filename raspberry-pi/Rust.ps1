param([switch]$HostTest)
$ErrorActionPreference='Stop'
$work=(Resolve-Path "$PSScriptRoot/../../../work").Path
$rust="$work/rust/bin/rustc.exe"
$src=Get-Content "$PSScriptRoot/../core/crates/openrig-fx/src/math.rs" -Raw
# Only the four scalar helpers needed by filter.rs. No half, serde or allocator.
$env:PI_MATH="$work/pi-math.rs"
$helpers=foreach($fn in 'f_abs','fast_tanh','fast_exp2','lfo_sin_approx','fast_log2','db_to_lin_approx','lin_to_db_approx','coef_ms','one_pole_alpha','f_to_q15','q15_to_f'){
 $m=[regex]::Match($src,"(?ms)^pub fn $fn\(.*?^\}")
 if(!$m.Success){throw "Missing $fn"}
 $m.Value
}
@('pub type Buf = [f32;48];') + $helpers | Set-Content -Encoding ascii $env:PI_MATH
$base="$PSScriptRoot/../core/crates/openrig-fx/src/dsp"
# Adapt the upstream storage to one statically allocated rack. Keep the sample loops.
foreach($name in 'modulation','delay','plate','cab'){
 $t=(Get-Content "$base/$name.rs" -Raw).Replace("`r`n","`n")
 if($name -eq 'cab'){
  $t=$t.Substring($t.IndexOf('pub const CAB_IR_SAMPLES'))
  $t=$t.Substring(0,$t.IndexOf('struct Tables'))+$t.Substring($t.IndexOf('fn bq_run_ir'))
  $t=$t.Substring(0,$t.IndexOf('/// A user impulse response prepared'))
  $t += @"
pub fn make(n:u8)->Ir {
 let mut s=Synth{ir:[0.;1024],m1:[0.;1024],m2:[0.;1024]};
 synthesize(&mut s,n,&CabMic::default()); s.ir
}
"@
 }
 if($name -eq 'modulation'){
  $t=$t.Replace('Box<[i16; MOD_BUF_LEN]>','[i16; MOD_BUF_LEN]').Replace('Box::new([0; MOD_BUF_LEN])','[0; MOD_BUF_LEN]').Replace('&mut *self.m','&mut self.m')
 }
 if($name -eq 'plate'){
  $t=$t.Replace('fast: Vec<f32>','fast: [f32; PLATE_FAST_SAMPLES]').Replace('slow: Vec<f32>','slow: [f32; PLATE_SLOW_SAMPLES]').Replace('shim: Vec<f32>','shim: [f32; 2 * SHIM_N]').Replace('vec![','[')
 }
 if($name -eq 'delay'){
  $t=$t.Replace('std::','core::').Replace('Fxs::ZERO','0.0').Replace('Vec<Fxs>',"&'static mut [Fxs]").Replace('Clone, Debug','Debug')
  $t=$t.Replace('Self { buf_l: vec![ZERO; RING], buf_r: vec![ZERO; RING], ..Self::state0() }','Self::state0()')
  $t=$t.Substring(0,$t.IndexOf('    pub fn reset('))+$t.Substring($t.IndexOf('    fn state0('))
  $t=$t.Replace('buf_l: Vec::new()', 'buf_l: unsafe { &mut *core::ptr::addr_of_mut!(LEFT) }').Replace('buf_r: Vec::new()', 'buf_r: unsafe { &mut *core::ptr::addr_of_mut!(RIGHT) }')
  $t=$t.Replace('v.round()', '(v+0.5)').Replace('(share * MTAP_SYNC_ONE as f32).round()', '(share * MTAP_SYNC_ONE as f32 + 0.5)')
  $t+="`nstatic mut LEFT:[Fxs;RING]=[0.;RING];`nstatic mut RIGHT:[Fxs;RING]=[0.;RING];"
 }
 $t=$t.Replace(', serde::Serialize, serde::Deserialize','') -replace '(?m)^//!','//' -replace '(?m)^#!\[.*$',''
 [IO.File]::WriteAllText("$work/rig-$name.rs",$t)
}
$env:RIG_BUILD=$work.Replace('\','/')
$flags=@('--edition=2021','--crate-type=staticlib','-Clto=fat','-Ccodegen-units=1','-Cpanic=abort','-Copt-level=3',"$PSScriptRoot/dsp.rs")
if($HostTest){
 & $rust --edition=2021 --crate-type=cdylib -Cpanic=abort -Copt-level=3 --target=wasm32-unknown-unknown "$PSScriptRoot/dsp.rs" -o "$work/rig03.wasm"
}else{
 & $rust @flags --target=aarch64-unknown-none -Ctarget-cpu=cortex-a72 -o "$PSScriptRoot/librig.a"
}
if($LASTEXITCODE){throw 'DSP compilation failed'}
