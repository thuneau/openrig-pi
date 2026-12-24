$ErrorActionPreference='Stop'
& "$PSScriptRoot/Rust.ps1" -HostTest
$dll=(Resolve-Path "$PSScriptRoot/../../../work/rig.dll").Path
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class RigCheck {
 [DllImport(@"$dll")] static extern void rig_init();
 [DllImport(@"$dll")] static extern void rig_process([In,Out] int[] p, uint mode);
 public static string Run() {
   var rng=new Random(17);
   int[] b=new int[48], x=new int[48];
   rig_init();
   long[] changed=new long[3];
   int peak=0;
   for(int k=0;k<5000;k++){
     uint mode=k<1000 || k>=4000 ? 0u : k<2500 ? 1u : 2u;
     for(int i=0;i<48;i++) b[i]=x[i]=rng.Next(-8388608,8388608);
     b[0]=x[0]=-8388608; b[1]=x[1]=8388607;
     rig_process(b,mode);
     for(int i=0;i<48;i++){
       if(b[i]<-8388608 || b[i]>8388607) throw new Exception("PCM overflow");
       peak=Math.Max(peak,Math.Abs(b[i]));
       if(b[i]!=x[i]/4 && (k<4000 || k>=4006))changed[mode]++;
     }
   }
   if(changed[0]!=0 || changed[1]<60000 || changed[2]<60000) throw new Exception("Mode or bypass failure");
   rig_init();
   Array.Clear(b,0,48);
   for(uint mode=0;mode<3;mode++){
      rig_process(b,mode);
      foreach(var v in b)if(v!=0)throw new Exception("Noise with zero input");
   }
   return "240000 samples, dry mismatches 0, changed wah/LFO "+changed[1]+"/"+changed[2]+", peak "+peak+", silence OK";
 }
}
"@
[RigCheck]::Run()
