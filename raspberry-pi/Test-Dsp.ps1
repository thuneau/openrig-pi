$ErrorActionPreference='Stop'
& "$PSScriptRoot/Rust.ps1" -HostTest
& node.exe "$PSScriptRoot/test.cjs" "$PSScriptRoot/../../../work/rig03.wasm"
if($LASTEXITCODE){throw 'DSP and UI checks failed'}
