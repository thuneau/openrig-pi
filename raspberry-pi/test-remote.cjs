const assert=require('node:assert/strict'), fs=require('node:fs'), http=require('node:http')
const crypto=require('node:crypto'), {packet,payload,request}=require('./rig.cjs')
process.chdir(__dirname)
const key=fs.readFileSync('../../../work/rig-owner.pem')
const pub=crypto.createPublicKey(key)
const raw=pub.export({format:'der',type:'spki'}).subarray(-32)
const boot='../../Boot-v0.4.1/'
const img=fs.readFileSync(boot+'kernel8-rpi4.img')
assert(img.includes(raw))
assert(!img.includes(key))
assert.match(fs.readFileSync(boot+'config.txt','utf8'),/kernel=kernel8-rpi4\.img/)
assert.match(fs.readFileSync(boot+'tryboot.txt','utf8'),/kernel=rigtest\.img\r?\ncmdline=trial.txt/)
assert.equal(fs.readFileSync(boot+'trial.txt','utf8').trim(),fs.readFileSync(boot+'cmdline.txt','utf8').trim()+' rigtrial=1')
for(const [cmd,v] of [['preset','0'],['preset','5'],['mix','128'],['level','17'],['cab','2'],['trial','1'],['bad','0']])
  assert.throws(()=>payload(cmd,v))
let nonce=crypto.randomBytes(16).toString('hex'), expected
const server=http.createServer(async(req,res)=>{
  if(req.url==='/challenge')return res.end(JSON.stringify({nonce}))
  assert.equal(req.method,'POST')
  assert.equal(req.url,'/rig')
  assert(req.rawHeaders.includes('Content-Type') && req.rawHeaders.includes('Content-Length'))
  const chunks=[]
  for await(const c of req)chunks.push(c)
  const buf=Buffer.concat(chunks), boundary=req.headers['content-type'].split('boundary=')[1]
  const begin=buf.indexOf('\r\n\r\n')+4, end=buf.indexOf(boundary,begin)-4
  const p=buf.subarray(begin,end)
  if(p.subarray(64,96).toString()!==nonce || !crypto.verify(null,p.subarray(64),pub,p.subarray(0,64))){
    res.writeHead(400);return res.end()
  }
  assert.deepEqual(p.subarray(96),expected)
  nonce=crypto.randomBytes(16).toString('hex')
  res.end('{"ok":true}')
})
server.listen(0,'127.0.0.1',async()=>{
  const send=p=>request('127.0.0.1',p?'/rig':'/challenge',p,server.address().port)
  try{
    const commands='preset level mix bypass gate comp drive amp cab chorus delay plate upload trial rollback evo evo-save'.split(' ')
    for(const [id,cmd] of commands.entries()){
      const v=[4,16,127][id]??1
      expected=id<12?Buffer.from([id,v]):id===12?Buffer.concat([Buffer.from([12]),img]):Buffer.from([id])
      const data=payload(cmd,id<12?String(v):id===12?'kernel8-rpi4.img':undefined)
      const p=packet(data,(await send()).nonce,key)
      const tampered=Buffer.from(p)
      tampered[tampered.length-1]^=1
      await assert.rejects(send(tampered),/400/)
      assert.equal((await send(p)).ok,true)
      await assert.rejects(send(p),/400/)
    }
    console.log('Mock HTTP: all 17 commands, full kernel, tamper, replay and boot package checks passed')
  }finally{server.close()}
})
