// Private stdio transport for the native editor. No listener, no firmware commands.
const {run}=require('./rig.cjs')
const readline=require('node:readline')
const host=process.argv[2]
const allowed=new Set('status preset level mix bypass gate comp drive amp cab chorus delay plate evo evo-save'.split(' '))
async function main(){
  for await(const line of readline.createInterface({input:process.stdin,terminal:false})){
    try{
      const [cmd,value,extra]=line.split(' ')
      if(!allowed.has(cmd)||extra!==undefined)throw Error('Unsupported editor command')
      const response=await run(host,cmd,value)
      if(cmd==='status' && (!/^0\.4(\.|$)/.test(response.version)||!Number.isInteger(response.control)))
        throw Error('Unsupported firmware')
      console.log(JSON.stringify(response))
    }catch(e){console.log(JSON.stringify({error:e.message}))}
  }
}
main().catch(()=>process.exitCode=1)
