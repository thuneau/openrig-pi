# Build the actual OpenRig desktop binary with the optional --pi mode.
$ErrorActionPreference='Stop'
$out=(Resolve-Path "$PSScriptRoot/../..").Path
$work=(Resolve-Path "$out/../work").Path
$manifest="$PSScriptRoot/../tonex-one/software/Cargo.toml"
$old=@{}
foreach($name in 'Path','CARGO_HOME','CARGO_TARGET_DIR','CARGO_PROFILE_DEV_DEBUG'){
 $old[$name]=[Environment]::GetEnvironmentVariable($name,'Process')
}
try {
 $env:Path="$work\rust\bin;$work\mingw64\bin;$env:Path"
 $env:CARGO_HOME="$work/cargo"
 $env:CARGO_TARGET_DIR="$work/editor-target"
 $env:CARGO_PROFILE_DEV_DEBUG='0'
 & cargo build --config 'profile.dev.package."*".opt-level=0' -j6 --locked --offline --manifest-path $manifest -p tonex-one-software --bin openrig-tonex-one
 if($LASTEXITCODE){throw 'Desktop build failed'}
 Copy-Item "$env:CARGO_TARGET_DIR/debug/openrig-tonex-one.exe" "$out/OpenRig-Pi.exe" -Force
} finally {
 foreach($name in $old.Keys){[Environment]::SetEnvironmentVariable($name,$old[$name],'Process')}
}
