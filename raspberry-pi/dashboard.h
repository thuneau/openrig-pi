R"PI(<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>OpenRig Pi | Live monitor</title>
<style>
*{box-sizing:border-box}body{margin:0;background:#121418;color:#e6e8ec;font:16px system-ui,sans-serif}
main{max-width:1060px;margin:auto;padding:5vw 4vw}header,.row,footer{display:flex;align-items:center;justify-content:space-between;gap:12px;flex-wrap:wrap}
header{border-bottom:1px solid #333843;padding-bottom:20px}strong{font-size:21px;letter-spacing:-1px}
small,footer,label,#chain,#badge{font:12px ui-monospace,monospace;text-transform:uppercase;letter-spacing:1px;color:#8a919e}
em{font-style:normal;color:#4cd17a}#badge{border:1px solid;padding:8px 13px;border-radius:24px}
h1{font-size:clamp(30px,6vw,60px);letter-spacing:-.05em;margin:12px 0 20px}
section{margin:32px 0}#chain{display:grid;grid-template-columns:repeat(8,1fr);gap:6px;margin-top:14px}
#chain span,article{padding:17px 12px;background:#22262e;border-radius:6px}#chain span{border-top:3px solid #475357;text-align:center}
#chain .on{border-color:#4cd17a;background:#1a1d23;color:#4bd7eb}
#chain b{display:block;font-size:18px;margin-bottom:12px}.meters{display:grid;grid-template-columns:60px 1fr 84px;align-items:center;gap:12px}
.meters div{height:14px;background:#263236;position:relative;overflow:hidden}
i{display:block;height:100%;background:linear-gradient(90deg,#4aaf90,#8be9be 75%,#f5c36d 90%,#f26b55)}
.meters div:after{content:'';position:absolute;inset:0;background:repeating-linear-gradient(90deg,transparent 0 1.8%,#121418 1.8% 2%)}
output{font:13px monospace;text-align:right}#stats{display:grid;grid-template-columns:repeat(4,1fr);gap:9px}
article b{display:block;font-size:24px;margin-top:10px;font-variant-numeric:tabular-nums}footer{border-top:1px solid #333843;padding-top:20px;line-height:1.7}
.warn{color:#f2b13c}.ok{color:#4cd17a}
@media(max-width:750px){#chain{grid-template-columns:repeat(4,1fr)}#stats{grid-template-columns:repeat(2,1fr)}#chain span{padding:12px 2px;font-size:10px}}
</style>
<main><header><strong>OpenRig <em>Pi</em></strong><small id="link" role="status">Connecting</small></header>
<section><div class="row"><small id="slot">Preset</small><span id="badge">Waiting</span></div>
<h1 id="name">Live monitor</h1><div class="row"><small>Signal chain</small><small id="vol"></small></div><div id="chain"></div></section>
<section class="meters"><label>Input</label><div><i id="im"></i></div><output id="iv"></output>
<label>Output</label><div><i id="om"></i></div><output id="ov"></output></section>
<section id="stats"></section><footer>Audient EVO 4 &middot; 48 kHz / 24 bit &middot; v0.5.1 <span>Read only &middot; Controls on Pi keyboard</span></footer></main>
<script>
const el=id=>document.getElementById(id), fx=['Gate','Comp','Drive','NAM','Cab','Chorus','Delay','Reverb'];
el('chain').innerHTML=fx.map((f,i)=>'<span id="f'+i+'"><b>'+'GCDAIMTR'[i]+'</b>'+f+'</span>').join('');
el('stats').innerHTML=['DSP / core 1','Peak DSP','FIFO','Output faults','Underruns','Dropped','Malformed','DSP >= 1 ms'].map((s,i)=>'<article><small>'+s+'</small><b id="s'+i+'">-</b></article>').join('');
function meter(k,n){
 const db=20*Math.log10(n/8388608);
 el(k+'m').style.width=Math.max(0,Math.min(100,100+db*100/72))+'%';
 el(k+'v').textContent=(n?db.toFixed(1):'-inf')+' dBFS';
}
let last;
function show(d){
 if(!Number.isInteger(d.blocks))throw Error();
 const c=d.control,bypass=c&1024,live=last!==d.blocks;last=d.blocks;
 el('link').textContent=live?'Live / Ethernet':'DSP stalled';el('link').className=live?'ok':'warn';
 el('name').textContent=d.name;el('slot').textContent='Preset 0'+(1+((c>>8)&3));
 el('badge').textContent=bypass?'Dry bypass':'Active';el('badge').className=bypass?'warn':'ok';
 el('vol').textContent='Level '+((c>>12)&31)+'/16 | Reverb mix '+((c>>17)&127)+'/127 | CPU '+d.mhz+' MHz '+d.celsius+' C | NAM '+['none','A2-Lite','A2-Full'][d.nam];
 fx.forEach((_,i)=>el('f'+i).className=(c&(1<<i))?'on':'');
 meter('i',d.input);meter('o',d.output);
 const errors=d.underruns+d.malformed+d.dropped;
 [(d.load/10).toFixed(1)+'%',d.max+' us',d.fifo+' fr',errors,d.underruns,d.dropped,d.malformed,d.late].forEach((v,i)=>{
 el('s'+i).textContent=v;el('s'+i).className=i>=3&&v?'warn':''});
}
async function poll(){
 const a=new AbortController(),timeout=setTimeout(()=>a.abort(),2500);
 try{const r=await fetch('/status.json',{cache:'no-store',signal:a.signal});show(await r.json())}
 catch{el('link').textContent='Offline / last reading';el('link').className='warn'}
 finally{clearTimeout(timeout);setTimeout(poll,500)}
}
poll();
</script></html>)PI"
