$ErrorActionPreference='Stop'
$outputs=(Resolve-Path "$PSScriptRoot/../..").Path
$work=(Resolve-Path "$outputs/../work").Path
$old=$env:Path
Push-Location $outputs
try {
 $env:Path="$work\bin;$work\xpack-windows-build-tools-4.4.1-3\bin;$old"
 & ./Test.ps1
 & ./openrig-pi/raspberry-pi/Rust.ps1
 foreach($dir in 'circle/lib','circle/lib/sched','circle/lib/sound','circle/lib/usb','circle/lib/input','circle/lib/fs','openrig-pi/raspberry-pi'){
   & make.exe -j6 -C $dir 'SHELL=sh.exe' 'AARCH=64' 'RASPPI=4' 'EXTRAINCLUDE=-DREALTIME'
   if($LASTEXITCODE){throw "Build failed in $dir"}
 }
 $dest=New-Item -ItemType Directory -Force Boot-v0.2
 Copy-Item Boot/* $dest.FullName -Force
 Copy-Item openrig-pi/raspberry-pi/kernel8-rpi4.img $dest.FullName -Force
 Compress-Archive -Path Boot-v0.2/* -DestinationPath OpenRig-Pi-v0.2.zip -Force
} finally {Pop-Location; $env:Path=$old}
