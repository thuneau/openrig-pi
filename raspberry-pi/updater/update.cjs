// Behind the .cmd files in this folder: update, report, wifi, keep.
// Signs with the project's own key where it is. The key is never copied, shown or sent.
const fs = require('node:fs'), path = require('node:path'), os = require('node:os'), dgram = require('node:dgram')
const crypto = require('node:crypto'), readline = require('node:readline/promises'), net = require('node:net')
const here = __dirname
const project = path.join(os.homedir(), 'Documents', 'Codex', '2026-12-21', 'i-have-tonex-one-pedal-running')
const rigFile = path.join(project, 'outputs', 'openrig-pi', 'raspberry-pi', 'rig.cjs')
const keyFile = path.join(project, 'work', 'rig-owner.pem')
const addressFile = path.join(here, 'pi-address.txt'), reportFile = path.join(here, 'pi-report.txt')
const rl = readline.createInterface({input: process.stdin, output: process.stdout})
const sleep = ms => new Promise(r => setTimeout(r, ms))
const ask = async q => (await rl.question(q)).trim()
const online = s => s.net === 'wifi' ? ', on WiFi' : s.net === 'cable' ? ', on the cable' : ''
const say = s => `v${s.version} ${s.trial ? 'TRIAL' : 'installed'}${online(s)}, DSP ${(s.load / 10).toFixed(1)}%, max ${s.max} us, ` +
  `>=1ms ${s.late}, ${s.between === undefined ? '' : `between ${s.between} us, `}underruns ${s.underruns}, dropped ${s.dropped}, ${s.mhz ?? '?'} MHz, ${s.celsius ?? '?'} C${s.store ? `, presets: ${s.store}` : ''}`
const newer = (s, v) => { const [a, b] = [s.version, v].map(x => x.split('.').map(Number)); for (let i = 0; i < 3; i++) if (a[i] !== b[i]) return a[i] > b[i]; return true }
const log = t => fs.appendFileSync(reportFile, `${new Date().toISOString()} ${t}\n`)
const save = (what, s) => log(`${what}: ${say(s)}\n  ${JSON.stringify(s)}`)
let rig

// Commands newer than the project's rig.cjs (17 WiFi, 18 keep, 19 restart).
async function op(address, id, data = Buffer.alloc(0)) {
  const {nonce} = await rig.request(address, '/challenge')
  return rig.request(address, '/rig', rig.packet(Buffer.concat([Buffer.from([id]), data]), nonce, fs.readFileSync(keyFile)))
}
// Every Pi that answers on any network this computer is on (v0.7.0 or later).
function discover(ms = 1500) {
  return new Promise(done => {
    const found = new Set(), s = dgram.createSocket('udp4')
    const to = ['255.255.255.255']
    for (const list of Object.values(os.networkInterfaces())) for (const i of list ?? [])
      if (i.family === 'IPv4' && !i.internal) {
        const m = i.netmask.split('.').map(Number)
        to.push(i.address.split('.').map((b, k) => (Number(b) | ~m[k]) & 255).join('.'))
      }
    const call = () => { for (const a of to) s.send('OPENRIG?', 5504, a, () => {}) }
    s.on('error', () => {})
    s.on('message', (m, from) => { if (m.toString().startsWith('OPENRIG! ')) found.add(from.address) })
    s.bind(0, () => { s.setBroadcast(true); call(); setTimeout(call, ms / 2) })
    setTimeout(() => { s.close(); done([...found]) }, ms)
  })
}
const quick = a => Promise.race([rig.run(a, 'status'), sleep(4000).then(() => { throw Error('slow') })])
function remember(a) { fs.writeFileSync(addressFile, a + '\n') }

async function find() {
  let a = fs.existsSync(addressFile) ? fs.readFileSync(addressFile, 'utf8').trim() : ''
  if (net.isIPv4(a)) try { return [a, await quick(a)] } catch { /* moved */ }
  console.log('Looking for the Pi...')
  for (const b of await discover()) try { const s = await quick(b); remember(b); return [b, s] } catch { /* next */ }
  for (;;) {
    a = await ask("Type the address on the Pi's screen, for example 192.168.1.213: ")
    if (net.isIPv4(a)) try { const s = await quick(a); remember(a); return [a, s] } catch (e) { console.log(`No answer from ${a} (${e.message}).`) }
  }
}
// After a restart: the Pi, at its old address or a new one, once `good` says so.
async function comeBack(old, good, seconds) {
  let seen = null
  process.stdout.write('Restarting')
  await sleep(4000) // it answers for another second or so before it goes down
  for (const end = Date.now() + seconds * 1000; Date.now() < end;) {
    process.stdout.write('.')
    for (const a of new Set([old, ...await discover(1200)])) try {
      const s = await quick(a)
      seen = [a, s]
      if (good(s)) { console.log(); remember(a); return {address: a, status: s} }
    } catch { /* not yet */ }
    await sleep(1000)
  }
  console.log()
  return {seen}
}
const quiet = 'TURN THE MONITORS DOWN and take headphones off. Then press Enter to restart the Pi (or close this window to stop here). '

async function update(address, before) {
  const next = JSON.parse(fs.readFileSync(path.join(here, 'next-version.json'), 'utf8'))
  const file = path.join(here, path.basename(next.image)), image = fs.readFileSync(file)
  if (crypto.createHash('sha256').update(image).digest('hex') !== next.sha256)
    throw Error('The file for the new version is damaged or incomplete. Nothing was sent.')
  if (before.version === next.version && (await ask(`\nThe Pi already runs v${next.version}. Send it again? (y/N) `)).toLowerCase() !== 'y') return
  console.log(`\nSending v${next.version}. This takes about 10 to 30 seconds and can interrupt the sound...`)
  await rig.run(address, 'upload', file)
  if ((await rig.run(address, 'status')).staged !== 1) throw Error('The Pi did not confirm the file. It was not restarted.')
  console.log('The Pi has it and checked it.\n')
  await ask(quiet)
  await rig.run(address, 'trial')
  const {address: now, status, seen} = await comeBack(address, s => s.version === next.version && s.trial && !s.staged, 100)
  if (!status) {
    log(`update to v${next.version} NOT confirmed. Last answer: ${seen ? seen[0] + ' ' + say(seen[1]) : 'none'}`)
    throw Error(`The Pi did not come back as v${next.version} within 100 seconds. Look at its screen: if it runs, run this again. ` +
      'If not, switch it off and on to get the installed version back, and tell Claude.')
  }
  await sleep(5000)
  const after = await rig.run(now, 'status')
  save('after update', after)
  console.log(`Done, at ${now}: ${say(after)}\n\nPlay for a while, then double-click "Save Pi numbers".`)
}

function wifiText(name, password, country) {
  const ssid = Buffer.from(name)
  if (!ssid.length || ssid.length > 32) throw Error('A network name has 1 to 32 characters.')
  if (!/^[A-Z]{2}$/.test(country)) throw Error('The country is two letters, for example US.')
  if (!/^[\x20-\x7e]{8,63}$/.test(password)) throw Error('A WiFi password has 8 to 63 plain characters.')
  // What WiFi itself uses in place of the password: worked out here, so the password stays here.
  const key = crypto.pbkdf2Sync(password, ssid, 4096, 32, 'sha1').toString('hex')
  return `#name=${name.replace(/[\r\n]/g, ' ')}\ncountry=${country}\nnetwork={\n\tssid=${ssid.toString('hex')}\n\tpsk=${key}\n\tproto=WPA2\n\tkey_mgmt=WPA-PSK\n}\n`
}
async function wifi(address, before) {
  if (!newer(before, '0.7.0')) throw Error('WiFi needs v0.7.0 or later. Double-click "Update Pi" first.')
  console.log('\nYour password is typed here only. It is not saved on this computer, and the Pi gets a key made from it instead.')
  const name = await ask('WiFi name (exactly as shown on your phone; nothing = forget the saved WiFi): ')
  let text = Buffer.alloc(0)
  if (name) {
    const password = await rl.question('WiFi password: ')
    text = Buffer.from(wifiText(name, password, (await ask('Country, two letters [US]: ') || 'US').toUpperCase()))
  }
  await op(address, 17, text)
  console.log(name ? 'Saved on the Pi.\n' : 'The Pi has forgotten its WiFi.\n')
  await ask(quiet)
  await op(address, 19)
  const want = name ? 'wifi' : 'cable'
  const {address: now, status, seen} = await comeBack(address, s => s.net === want, 100)
  if (!status) {
    log(`WiFi NOT confirmed. Last answer: ${seen ? seen[0] + ' ' + JSON.stringify(seen[1]) : 'none'}`)
    throw Error(seen && seen[1].net === 'cable' ? `The Pi is back on the cable. Its WiFi says "${seen[1].wifi}". Check the name and password and run this again.`
      : 'The Pi did not answer. Look at the last line on its screen, and tell Claude what it says.')
  }
  save('after WiFi setup', status)
  console.log(`Done. The Pi is on ${want === 'wifi' ? 'WiFi' : 'the cable'} at ${now}.` + (want === 'wifi' ? ' You can unplug its network cable. The app finds it by itself.' : ''))
}
async function keep(address, before) {
  if (!newer(before, '0.7.0') || !before.trial) throw Error('There is no trial of v0.7.0 or later running, so nothing to keep.')
  console.log(`\nThis makes v${before.version} the version the Pi starts with. The one before stays on the card as kernel8-old.img.`)
  console.log('Keep the power on until it is done.')
  if ((await ask('Go ahead? (y/N) ')).toLowerCase() !== 'y') return
  await op(address, 18)
  log(`kept v${before.version}`)
  console.log(`Done. v${before.version} now starts when you switch the Pi on.`)
}

async function main() {
  for (const f of [rigFile, keyFile]) if (!fs.existsSync(f)) throw Error('Cannot find ' + f)
  rig = require(rigFile)
  const [address, before] = await find()
  console.log(`Pi at ${address}: ${say(before)}`)
  const what = process.argv[2] ?? 'update'
  if (what === 'report') {
    save('after playing', before)
    // v0.10.0: the USB interface, as the Pi sees it
    if (newer(before, '0.10.0')) for (const page of ['audio.json', 'usb'])
      log(await fetch(`http://${address}/${page}`, {signal: AbortSignal.timeout(5000)}).then(r => r.text()).catch(e => `${page}: ${e.message}`))
    console.log('\nSaved. Tell Claude the numbers are there.')
  }
  else await {update, wifi, keep}[what](address, before)
}
if (require.main === module) main().catch(e => { console.error('\n' + e.message); process.exitCode = 1 }).finally(() => rl.close())
else { rl.close(); module.exports = {wifiText, newer} }
