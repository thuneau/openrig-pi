const fs = require("fs"), assert = require("assert");
const mod = new WebAssembly.Module(fs.readFileSync(process.argv[2]));
function run(mode, blocks=1200, silent=false) {
 const r=new WebAssembly.Instance(mod).exports;
 r.rig_init();
 const p=Number(r.BUFFER.value), data=new Int32Array(r.memory.buffer,p,144);
 let seed=321, peak=0,power=0,diff=0,tail=0,errors=0;
 for(let n=0;n<blocks;n++){
  for(let i=0;i<48;i++) {
   seed=(Math.imul(seed,1664525)+1013904223)|0;
   data[i]=silent||n>=600?0:seed>>10;
  }
  r.rig_process(p,p+192,mode|(8<<12)|(((mode&768)===768?57:24)<<17));
  for(let i=48;i<144;i++){
   const x=data[i]; assert(x>=-8388608 && x<8388608);
   if(mode&1024)assert.equal(x,Math.trunc(data[(i-48)>>1]/4));
   peak=Math.max(peak,Math.abs(x));power+=x*x; if(n>=800)tail+=x*x;
   if(i%2 && x!==data[i-1])diff++;
   if(x===8388607||x===-8388608)errors++;
  }
 }
 return {peak,rms:Math.round(Math.sqrt(power/(blocks*96))),diff,tail:Math.round(Math.sqrt(tail/(400*96))),errors};
}
assert.equal(run(255,100,true).peak,0);
for(const mode of [1024+155,155,1*256+157,2*256+159,3*256+250,255]){
 const a=run(mode);console.log(mode,a);assert(a.peak>0);assert(!a.errors);
 if(mode===1018)assert(a.diff>0&&a.tail>0);
}
// Simulate key changes on one continuous instance, including mute and dry recovery.
const r=new WebAssembly.Instance(mod).exports;r.rig_init();
const p=Number(r.BUFFER.value), pcm=new Int32Array(r.memory.buffer,p,144);
for(const c of [155,413,671,1018,255,...Array.from({length:8},(_,i)=>255^(1<<i)),0,1024+255]){
 for(let j=0;j<32;j++){
  pcm.fill(170003,0,48);r.rig_process(p,p+192,c===0?0:c|(8<<12));
  if(j===31 && (c===0||c&1024))assert(pcm.subarray(48).every(x=>x===(c===0?0:42500)));
 }
}
const vm=require('vm'), dom={}, ui=fs.readFileSync(__dirname+'/dashboard.h','utf8').split('<script>')[1].split('</script>')[0];
const env={document:{getElementById:id=>dom[id]??={style:{}}}};
vm.runInNewContext(ui.slice(0,ui.lastIndexOf('poll();')),env);
env.show({blocks:417,name:'Ambient / JC-120',control:1018|(8<<12),input:400000,output:600000,load:184,max:245,fifo:151,underruns:0,dropped:0,malformed:0,late:0});
assert.equal(dom.name.textContent,'Ambient / JC-120');assert.equal(dom.s0.textContent,'18.4%');
assert.equal(dom.f7.className,'on');assert.equal(dom.badge.textContent,'Active');
console.log('Switching, mute, dry recovery and dashboard render logic passed.');
// At minimum mix the wet stage must leave the pre-plate signal intact.
function plateTest(mode, mix){
 const r=new WebAssembly.Instance(mod).exports;r.rig_init();
 const p=Number(r.BUFFER.value), b=new Int32Array(r.memory.buffer,p,144);
 const result=new Int32Array(96*400);
 for(let i=0;i<400;i++){
   b.fill(0,0,48);if(i===12)b[0]=3400000;
   r.rig_process(p,p+192,mode|(8<<12)|(mix<<17));
   result.set(b.subarray(48),96*i);
 }
 return result;
}
const direct=plateTest(0,0);
assert.deepEqual(plateTest(128,0),direct);
const quiet=plateTest(128,24), loud=plateTest(128,57);
const energy=a=>a.subarray(96*15).reduce((sum,x)=>sum+x*x,0);
assert(energy(quiet)>0&&energy(loud)>energy(quiet));
env.show({blocks:418,name:'Ambient / JC-120',control:1018|(7<<12)|(57<<17),input:0,output:0,load:201,max:349,fifo:150,underruns:0,dropped:0,malformed:0,late:0});
assert.equal(dom.vol.textContent,'Level 7/16 | Plate mix 57/127');
console.log('Zero mix null test, wet level ordering and dashboard passed.');
