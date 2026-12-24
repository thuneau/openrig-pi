throw 'v0.5.0 is built on Linux with build.sh. This Windows script still describes v0.4.1 and needs updating for the new engine.'
$ErrorActionPreference='Stop'
$outputs=(Resolve-Path "$PSScriptRoot/../..").Path
$work=(Resolve-Path "$outputs/../work").Path
$old=$env:Path
Push-Location $work
try {
 $env:Path="$work\bin;$work\xpack-windows-build-tools-4.4.1-3\bin;$old"
 if(!(Test-Path circle04/Rules.mk)){
  git -C "$outputs/circle" archive --format=tar --output="$work/circle04.tar" 1d425d1
  if($LASTEXITCODE){throw 'Circle archive'}
  New-Item circle04 -ItemType Directory -Force | Out-Null
  tar.exe -xf circle04.tar -C circle04
  if($LASTEXITCODE){throw 'Circle unpack'}
 }
 # A disconnected multipart client must not leave a stale data pointer.
 $http='circle04/lib/net/httpdaemon.cpp'
 $source=Get-Content $http -Raw
 if(!$source.Contains('m_pMultipartPointer = 0; // rig reset')){
  $line='m_bMultipartFormDataAvailable = FALSE;'
  if(!$source.Contains($line)){throw 'Unexpected Circle HTTP parser'}
  Set-Content $http ($source.Replace($line,"$line\n\tm_pMultipartPointer = 0; // rig reset".Replace('\n',[Environment]::NewLine).Replace('\t','    '))) -NoNewline -Encoding ascii
 }
 foreach($dir in 'lib','lib/sched','lib/sound','lib/usb','lib/input','lib/fs','lib/net','addon/SDCard','addon/fatfs'){
  & make.exe -j6 -C "circle04/$dir" 'SHELL=sh.exe' 'AARCH=64' 'RASPPI=4' 'OPTIMIZE=-O2 -DREALTIME -DARM_ALLOW_MULTI_CORE -DKERNEL_STACK_SIZE=0x200000 -DHEAP_BLOCK_BUCKET_SIZES=0x40,0x400,0x1000,0x4000,0x10000,0x40000,0x80000,0x100000,0x210000'
  if($LASTEXITCODE){throw $dir}
 }
 Set-Location $PSScriptRoot
 & node rig.cjs --prepare
 if($LASTEXITCODE){throw 'Owner key'}
 & ./Rust.ps1
 & make.exe -B -j6 'SHELL=sh.exe' 'AARCH=64' 'RASPPI=4' 'OPTIMIZE=-O2 -DREALTIME -DARM_ALLOW_MULTI_CORE -DKERNEL_STACK_SIZE=0x200000 -DHEAP_BLOCK_BUCKET_SIZES=0x40,0x400,0x1000,0x4000,0x10000,0x40000,0x80000,0x100000,0x210000'
 if($LASTEXITCODE){throw 'Kernel build'}
 Set-Location $outputs
 $dest=New-Item -ItemType Directory -Force Boot-v0.4.1
 Copy-Item Boot-v0.2/* $dest.FullName -Force
 Copy-Item openrig-pi/raspberry-pi/kernel8-rpi4.img $dest.FullName -Force
 $config=(Get-Content "$dest/config.txt" -Raw).Replace('kernel=kernel8-rpi4.img',"kernel=rigtest.img\rcmdline=trial.txt".Replace('\r',[Environment]::NewLine))
 Set-Content "$dest/tryboot.txt" $config.TrimEnd() -Encoding ascii
 Set-Content "$dest/trial.txt" ((Get-Content "$dest/cmdline.txt" -Raw).Trim()+' rigtrial=1') -Encoding ascii
 & node openrig-pi/raspberry-pi/test-remote.cjs
 if($LASTEXITCODE){throw 'Remote tests'}
 Compress-Archive -Path Boot-v0.4.1/* -DestinationPath OpenRig-Pi-v0.4.1.zip -Force
}finally{Pop-Location;$env:Path=$old}
