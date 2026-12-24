// Node 20+. The signing key never travels to the Pi.
const fs = require('node:fs'), path = require('node:path'), crypto = require('node:crypto')
const http = require('node:http'), net = require('node:net')
const keyFile = path.resolve(__dirname, '../../../work/rig-owner.pem')
const commands = ['preset','level','mix','bypass','gate','comp','drive','amp','cab','chorus','delay','plate','upload','trial','rollback','evo','evo-save','wifi','keep','restart']
function prepare(){
  if(!fs.existsSync(keyFile)){
    const {privateKey} = crypto.generateKeyPairSync('ed25519')
    fs.writeFileSync(keyFile,privateKey.export({format:'pem',type:'pkcs8'}),{flag:'wx',mode:0o600})
  }
  const pub = crypto.createPublicKey(fs.readFileSync(keyFile))
  if(pub.asymmetricKeyType!=='ed25519') throw Error('Wrong key type')
  const bytes=pub.export({format:'der',type:'spki'}).subarray(-32)
  fs.writeFileSync(path.join(__dirname,'owner.h'),'static const unsigned char ownerKey[32]={'+Array.from(bytes).join(',')+'};\n')
}
function payload(cmd,arg){
  const id=commands.indexOf(cmd)
  if(id<0) throw Error('Commands: status, '+commands.join(', '))
  if(id===17){ // a wpa_supplicant file to save, or nothing: forget the saved one
    const text=arg===undefined?Buffer.alloc(0):fs.readFileSync(arg)
    if(text.length>1024) throw Error('WiFi settings are too long')
    return Buffer.concat([Buffer.from([id]),text])
  }
  if(id>=13 && arg===undefined) return Buffer.from([id])
  if(id===12){
    const image=fs.readFileSync(arg)
    if(image.length<65536 || image.length>2097152 || !image.includes('OpenRigPi4:image:v1')) throw Error('Expected a supported Pi 4 kernel image')
    return Buffer.concat([Buffer.from([id]),image])
  }
  if(id>=13 || !/^(0|[1-9]\d{0,2})$/.test(arg) || Number(arg)<(id===0?1:0) || Number(arg)>([4,16,127][id]??1)) throw Error('Invalid argument for '+cmd)
  return Buffer.from([id,Number(arg)])
}
function packet(data,nonce,key){
  if(!/^[0-9a-f]{32}$/.test(nonce)) throw Error('Expected a v0.4 challenge')
  const message=Buffer.concat([Buffer.from(nonce),data])
  return Buffer.concat([crypto.sign(null,message,key),message])
}
function request(host,route,packet,port=80){
  const boundary='rig'+crypto.randomBytes(16).toString('hex')
  const body=packet && Buffer.concat([Buffer.from('--'+boundary+'\r\nContent-Disposition: form-data; name="rig"\r\n\r\n'),packet,Buffer.from('\r\n--'+boundary+'--\r\n')])
  return new Promise((resolve,reject)=>{
    const req=http.request({host,port,path:route,method:body?'POST':'GET',agent:false,headers:body?{
      'Content-Type':'multipart/form-data; boundary='+boundary,'Content-Length':body.length
    }:{}},res=>{
      let s=''
      res.on('data',x=>{s+=x;if(s.length>8192) req.destroy(Error('Oversize response'))})
      res.on('error',reject)
      res.on('end',()=>{
        if(res.statusCode!==200) return reject(Error('Pi rejected request (HTTP '+res.statusCode+')'))
        try{resolve(JSON.parse(s))}catch(e){reject(e)}
      })
    })
    req.on('error',reject)
    req.setTimeout(45000,()=>req.destroy(Error('Timed out. Check Pi before retrying.')))
    // Pace large transfers for Circle's small TCP receive window.
    if(!body || body.length<=1024) return req.end(body)
    let offset=0
    function sendNext(){
      if(req.destroyed)return
      if(offset+1024>=body.length)return req.end(body.subarray(offset))
      req.write(body.subarray(offset,offset+1024),()=>setTimeout(sendNext,5))
      offset+=1024
    }
    sendNext()
  })
}
async function run(host,cmd='status',arg,...extra){
  if(!net.isIPv4(host)||extra.length) throw Error('Usage: node rig.cjs IP command [value]')
  if(cmd==='status') return request(host,'/status.json')
  const data=payload(cmd,arg)
  const {nonce}=await request(host,'/challenge')
  return request(host,'/rig',packet(data,nonce,fs.readFileSync(keyFile)))
}
module.exports={packet,payload,run,request}
if(require.main===module){
  if(process.argv[2]==='--prepare') prepare()
  else run(...process.argv.slice(2)).then(console.log).catch(e=>{console.error(e.message);process.exitCode=1})
}
