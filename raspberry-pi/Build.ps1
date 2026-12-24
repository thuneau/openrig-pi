$ErrorActionPreference='Stop'
$outputs=(Resolve-Path "$PSScriptRoot/../..").Path
$work=(Resolve-Path "$outputs/../work").Path
$old=$env:Path
Push-Location $work
try {
 $env:Path="$work\bin;$work\xpack-windows-build-tools-4.4.1-3\bin;$old"
 if(!(Test-Path circle03/Rules.mk)){
  git -C "$outputs/circle" archive --format=tar --output="$work/circle03.tar" 1d425d1
  if($LASTEXITCODE){throw 'Circle archive'}
  New-Item circle03 -ItemType Directory -Force | Out-Null
  tar.exe -xf circle03.tar -C circle03
  if($LASTEXITCODE){throw 'Circle unpack'}
 }
 foreach($dir in 'lib','lib/sched','lib/sound','lib/usb','lib/input','lib/fs','lib/net'){
  & make.exe -j6 -C "circle03/$dir" 'SHELL=sh.exe' 'AARCH=64' 'RASPPI=4' 'OPTIMIZE=-O2 -DREALTIME -DARM_ALLOW_MULTI_CORE -DKERNEL_STACK_SIZE=0x200000'
  if($LASTEXITCODE){throw $dir}
 }
 Set-Location $PSScriptRoot
 & ./Rust.ps1
 & make.exe -B -j6 'SHELL=sh.exe' 'AARCH=64' 'RASPPI=4' 'OPTIMIZE=-O2 -DREALTIME -DARM_ALLOW_MULTI_CORE -DKERNEL_STACK_SIZE=0x200000'
 if($LASTEXITCODE){throw 'Kernel build'}
 Set-Location $outputs
 $dest=New-Item -ItemType Directory -Force Boot-v0.3.1
 Copy-Item Boot-v0.2/* $dest.FullName -Force
 Copy-Item openrig-pi/raspberry-pi/kernel8-rpi4.img $dest.FullName -Force
 Compress-Archive -Path Boot-v0.3.1/* -DestinationPath OpenRig-Pi-v0.3.1.zip -Force
}finally{Pop-Location;$env:Path=$old}
