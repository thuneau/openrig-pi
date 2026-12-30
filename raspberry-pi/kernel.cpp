//
// kernel.cpp
//
// Circle - A C++ bare metal environment for Raspberry Pi
// Copyright (C) 2014-2023  R. Stange <rsta2@o2online.de>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <http://www.gnu.org/licenses/>.
//
#include "kernel.h"
#include <circle/util.h>
#include <circle/nulldevice.h>
#include <assert.h>

static const char FromKernel[] = "kernel";

CKernel::CKernel (void)
:	m_Screen (m_Options.GetWidth (), m_Options.GetHeight ()),
	m_HasScreen (FALSE),
	m_Timer (&m_Interrupt),
	m_Logger (m_Options.GetLogLevel (), &m_Timer),
	m_USBHCI (&m_Interrupt, &m_Timer, TRUE)	// plug and play
{
	m_ActLED.Blink (5);	// show we are alive
}

CKernel::~CKernel (void)
{
}

boolean CKernel::Initialize (void)
{
	boolean bOK = TRUE;

	if (bOK)
	{
#ifndef RIG_NO_SCREEN	// for the test: as if nothing were on HDMI
		m_HasScreen = m_Screen.Initialize ();	// the Pi 4 has no display to set up then
#endif
	}

	if (bOK)
	{
		bOK = m_Serial.Initialize (115200);
	}

	if (bOK)
	{
		CDevice *pTarget = m_DeviceNameService.GetDevice (m_Options.GetLogDevice (), FALSE);
		if (pTarget == 0)
		{
			pTarget = m_HasScreen ? static_cast<CDevice *> (&m_Screen) : new CNullDevice;
		}

		bOK = m_Logger.Initialize (pTarget);
	}

	if (bOK)
	{
		bOK = m_Interrupt.Initialize ();
	}

	if (bOK)
	{
		bOK = m_Timer.Initialize ();
	}

	return bOK && m_USBHCI.Initialize ();
}


#include <circle/usb/usbkeyboard.h>
#include <circle/string.h>

static void Bar (char *s, unsigned peak)
{
	// 3 dB steps, 0 dBFS at the right edge.
	unsigned threshold=8388608;
	for (int i=23; i>=0; --i)
	{
		s[i]=peak>=threshold ? '#' : '.';
		threshold=threshold*181/256;
	}
	s[24]=0;
}


#include <circle/multicore.h>
#include <circle/net/httpdaemon.h>
#include <circle/net/netsubsystem.h>
#include <circle/net/ipaddress.h>

#include <circle/cputhrottle.h>
#include "engine/pi_engine.h"

static const char VersionMark[] = "OpenRigPi4:version:0.24.3"; // the app reads it from the image
static const char *const Version = VersionMark+19;
static const unsigned Bypass=1024;

#include "audio.h"

// Only core 1 touches the engine. Core 0 (keyboard interrupt and network task) queues commands here.
static unsigned commands[64], commandHead=0, commandTail=0;
static bool Post (unsigned op, unsigned value)
{
	EnterCritical (IRQ_LEVEL);
	unsigned h=commandHead;
	bool room=h-Load(commandTail)<64;
	if(room)
	{
		commands[h&63]=op<<8 | value;
		Store(commandHead,h+1);
	}
	LeaveCritical ();
	return room;
}

// Core 1 fills the unused copy, then points core 0 to it. It flips at most every 20 ms.
static pi_status_t snapshot[2];
static unsigned snapshotNow=0;
static pi_status_t Status ()
{
	pi_status_t s;
	memcpy(&s,&snapshot[Load(snapshotNow)&1],sizeof s);
	s.name[sizeof s.name-1]=0;
	return s;
}

static void Keys (unsigned char, const unsigned char keys[6])
{
	static u8 last[6]={};
	const unsigned c=Status().control;
	for(unsigned i=0;i<6;i++)
	{
		unsigned key=keys[i];
		if(!key) continue;
		bool held=false;
		for(auto k:last) if(k==key) held=true;
		if(held) continue;
		const unsigned mix=(c>>17)&127;
		if(key>=30 && key<=33) Post(PI_CMD_PRESET,key-29);
		else if(key==47) { if(mix) Post(PI_CMD_MIX,mix-1); } // [
		else if(key==48) { if(mix<127) Post(PI_CMD_MIX,mix+1); } // ]
		else if(key==79 || key==80) Post(PI_CMD_STEP,key==79); // right, left
		else if(key==44) Post(PI_CMD_BYPASS,c&Bypass?0:1);
		else if(key==5) Post(PI_CMD_BYPASS,1);
		else if(key==46 || key==87) Post(PI_CMD_OUT,1);
		else if(key==45 || key==86) Post(PI_CMD_OUT,0);
		else
		{
			const unsigned usages[]={10,6,7,4,12,16,23,21}; // G C D A I M T R
			for(unsigned j=0;j<8;j++) if(key==usages[j]) Post(PI_CMD_GATE+j,c&(1u<<j)?0:1);
		}
	}
	memcpy(last,keys,6);
}

static void Peak (unsigned &peak,s32 value)
{
	unsigned a=value<0 ? -value : value;
	if(a>Load(peak)) Store(peak,a);
}

static Audio audio;
// 1 or 2 cores for the captures. The numbers start again, to compare. Core 1 may add one old block.
static void Cores (unsigned n)
{
	pi_par_want(n==2);
	Store(audio.worst,0);Store(audio.calmWorst,0);Store(audio.calmLate,0);Store(audio.between,0);Store(audio.late,0);
}

class Engine final : public CMultiCoreSupport
{
public:
	Engine (void *p): CMultiCoreSupport (CMemorySystem::Get ()),pool(p) {}
	unsigned state=0; // 1 running, 2 failed to start
	void Run (unsigned core) override
	{
		if(core==2) pi_par_worker();
		if(core==3) pi_ir_worker();
		if(core!=1) { for(;;) asm volatile("wfe"); }
		unsigned pos=0,seq=0;
		// Started here because the floating-point setup belongs to this core.
		int ok=pi_engine_init(pool,PI_POOL_BYTES);
		if(ok) Publish();
		Store(state,ok?1:2);
		if(!ok) { for(;;) asm volatile("wfe"); }
		for(;;)
		{
			while(Load(audio.head)-pos<PI_BLOCK)
			{
				unsigned t=CTimer::GetClockTicks();
				if(!pi_engine_idle()) {asm volatile("wfe");continue;} // preset changes finish between blocks
				t=CTimer::GetClockTicks()-t;
				if(t>Load(audio.between)) Store(audio.between,t);
			}
			auto &slot=audio.slots[seq++%Audio::count];
			unsigned start=CTimer::GetClockTicks();
			for(unsigned t=commandTail;t!=Load(commandHead);)
			{
				unsigned c=commands[t&63];
				Store(commandTail,++t);
				pi_engine_command(c>>8,c&255);
			}
			pi_engine_process(slot.in,slot.out);
			unsigned dt=CTimer::GetClockTicks()-start;
			pos+=PI_BLOCK;
			Store(audio.done,pos);
			Store(audio.busy,Load(audio.busy)+dt);
			Store(audio.blocks,Load(audio.blocks)+1);
			if(dt>Load(audio.worst)) Store(audio.worst,dt);
			if(pi_engine_calm()) // what playing itself costs, without changes of preset or reverb
			{
				if(dt>Load(audio.calmWorst)) Store(audio.calmWorst,dt);
				if(dt>=PI_BLOCK_US) Store(audio.calmLate,Load(audio.calmLate)+1);
			}
			if(dt>=PI_BLOCK_US) Store(audio.late,Load(audio.late)+1);
			if(seq%40==0) Publish();
		}
	}
private:
	void *pool;
	static void Publish ()
	{
		unsigned n=(snapshotNow+1)&1;
		pi_engine_status(&snapshot[n]);
		Store(snapshotNow,n);
	}
};

#include "pcm.h"
class Monitor final : public CUSBSoundBaseDevice
{
public:
	Monitor (unsigned device,unsigned rx,unsigned tx): CUSBSoundBaseDevice(48000,DeviceModeTXRX,device),rxBytes(rx),txBytes(tx) {}
private:
	const unsigned rxBytes,txBytes;
	void PutChunk(const s16 *p,unsigned count) override {Take(p,count);}
	void PutChunk(const u32 *p,unsigned count) override {Take(p,count);}
	unsigned GetChunk(s16 *p,unsigned count) override {return Give(p,count);}
	unsigned GetChunk(u32 *p,unsigned count) override {return Give(p,count);}
	void Take(const void *p,unsigned count);
	unsigned Give(void *p,unsigned count);
};
#include "remote.h"
#include "store.h"
#include "library.h"
#include "effects.h"
#include "interface.h"

void Monitor::Take(const void *p,unsigned count)
{
	const unsigned channels=GetHWRXChannels(),guitar=Load(Interface::input);
	if(!channels || count%channels){++audio.malformed;return;}
	for(unsigned i=0;i<count;i+=channels)
	{
		s32 v=0;
		for(unsigned c=0;c<channels;c++)
		{
			const s32 x=Pcm::Get(p,i+c,rxBytes);
			if(c==guitar) v=x;
			if(c<Interface::maxChannels) Peak(Interface::peaks[c],x);
		}
		++audio.rx;
		Peak(audio.inPeak,v);
		audio.In(v);
	}
	audio.level=audio.head-Load(audio.tail);
	audio.Wake();
}
unsigned Monitor::Give(void *p,unsigned count)
{
	const unsigned channels=GetHWTXChannels(),pairs=Load(Interface::pairs);
	if(!channels || count%channels){++audio.malformed;return 0;}
	audio.Begin(count/channels);
	for(unsigned i=0;i<count;i+=channels)
	{
		s32 left,right;
		audio.Next(left,right);
		Peak(audio.outPeak,left);Peak(audio.outPeak,right);
		for(unsigned c=0;c<channels;c++) Pcm::Put(p,i+c,txBytes,Pcm::Out(c,pairs,left,right));
		++audio.tx;
	}
	return count;
}
// Without an interface the engine goes on playing silence, so that the app can still work on presets.
class Silence final : public CTask
{
public:
	bool on=true;
	void Run () override
	{
		unsigned last=CTimer::GetClockTicks();
		for(;;)
		{
			CScheduler::Get()->MsSleep(2);
			const unsigned now=CTimer::GetClockTicks();
			if(!on || now-last>50000) {last=now;continue;}
			for(;now-last>=PI_BLOCK_US;last+=PI_BLOCK_US)
			{
				s32 l,r;
				while(Load(audio.done)-audio.tail>0) audio.Out(l,r);
				if(audio.head-audio.tail>240) continue;
				for(unsigned i=0;i<PI_BLOCK;i++) audio.In(0);
				audio.Wake();
			}
		}
	}
};
// Plugging in and pulling out. Attach() gives the stream of the first device with inputs and outputs.
static Silence *silence;
static Monitor *monitor;
static const void *failed; // didn't start: leave it alone until something is plugged in or out
static unsigned tries;
static void Attach (CLogger *log)
{
	for(unsigned d=0;d<4 && !monitor;d++)
	{
		CUSBAudioStreamingDevice *in=nullptr,*out=nullptr;
		for(unsigned k=1;k<9;k++)
		{
			CString id;
			id.Format("uaudio%u-%u",d+1,k);
			auto s=static_cast<CUSBAudioStreamingDevice *>(CDeviceNameService::Get()->GetDevice(id,FALSE));
			if(!s) break;
			auto &which=s->GetDeviceInfo().IsOutput?out:in;
			if(!which) which=s;
		}
		if(!in || !out || in->GetDevice()==failed) continue;
		const Interface::Seen *seen=nullptr;
		for(auto &s:Interface::seen) if(s.device==in->GetDevice()) seen=&s;
		if(!seen) continue;
		const auto rx=in->GetDeviceInfo(),tx=out->GetDeviceInfo();
		Evo::Init(in);
		silence->on=false;
		audio.Drain();
		audio.underruns=audio.dropped=audio.malformed=0;
		Interface::Using(*seen,rx.NumChannels,tx.NumChannels,rx.BitResolution,tx.BitResolution);
		monitor=new Monitor(d,rx.SubframeSize,tx.SubframeSize);
		if(monitor->Start()) return;
		log->Write(FromKernel,LogError,"%s did not start",seen->name);
		delete monitor;monitor=nullptr;
		silence->on=true;
		Evo::dev=nullptr;
		if(++tries>=3) failed=in->GetDevice();
	}
	Interface::NotPlaying();
}
static void Detach ()
{
	delete monitor;monitor=nullptr;
	Evo::dev=nullptr;
	silence->on=true;
	Interface::NotPlaying();
}
static char statusJson[2048]="{}";
static const char site[] =
#include "dashboard.h"
;
class Web final : public CHTTPDaemon
{
public:
	Web(CNetSubSystem *net, CSocket *s=nullptr):CHTTPDaemon(net,s,8192,HTTP_PORT,Remote::limit+1024,10){}
	CHTTPDaemon *CreateWorker(CNetSubSystem *n,CSocket *s) override {return new Web(n,s);}
	THTTPStatus GetContent(const char *path,const char *,const char *,u8 *buffer,
				unsigned *length,const char **type) override
	{
		const char *content=site;
		CString reply;
		if(!strcmp(path,"/challenge")){
			reply.Format("{\"nonce\":\"%s\"}",Remote::challenge);
			content=reply;*type="application/json";
		}
		else if(!strcmp(path,"/pair")){ // show a code on the screen
			Remote::NewCode();
			reply="{\"ok\":true}";
			content=reply;*type="application/json";
		}
		else if(!strcmp(path,"/rig")){
			const char *header;
			const u8 *packet;
			unsigned bytes;
			if(!GetMultipartFormPart(&header,&packet,&bytes) || !Remote::Apply(packet,bytes,reply))
				return HTTPBadRequest;
			if(!reply.GetLength()) reply.Format("{\"ok\":true,\"control\":%u,\"staged\":%u,\"restarting\":%u}",
				Status().control,unsigned(Remote::staged),unsigned(Remote::restart!=0));
			content=reply;*type="application/json";
		}
		else if(!strcmp(path,"/audio.json")){
			Interface::Json(reply);
			content=reply;*type="application/json";
		}
		else if(!strcmp(path,"/usb")){
			Interface::Describe(reply);
			content=reply;*type="text/plain";
		}
		else if(!strcmp(path,"/status.json")) {content=statusJson;*type="application/json";}
		else if(strcmp(path,"/") && strcmp(path,"/index.html")) return HTTPNotFound;
		unsigned size=strlen(content);
		if(size>*length) return HTTPInternalServerError;
		memcpy(buffer,content,size); *length=size;
		return HTTPOK;
	}
};
static_assert(sizeof site<8192,"dashboard too large");

#include "link.h"
#include "network.h"
#include "controller.h"

#ifdef RIG_SELFTEST // test/selftest.sh: emulated Pi, no USB. Core 0 plays the USB side.
#include "engine/test/selftest.h"
#endif

TShutdownMode CKernel::Run ()
{
	Remote::card=new CEMMCDevice(&m_Interrupt,&m_Timer,&m_ActLED);
	Remote::trial=m_Options.GetAppOptionDecimal("rigtrial",0)==1;
	Remote::Rotate();
	Interface::Load();
	CUSBKeyboardDevice *keyboard=nullptr;
#ifdef RIG_NETTEST
	static const u8 ip4[]={10,99,0,2},mask4[]={255,255,255,0},gate4[]={10,99,0,1};
	new SerialNet;
	new Net::Switch;
	auto net=new CNetSubSystem(ip4,mask4,gate4,gate4,"openrig-pi",NetDeviceTypeUnknown);
#else
	new Net::Switch;
	auto net=new CNetSubSystem(nullptr,nullptr,nullptr,nullptr,"openrig-pi",NetDeviceTypeUnknown);
#endif
	#if defined RIG_SELFTEST && !defined RIG_NETTEST
	bool online=false,serving=false; (void)serving;
#else
	bool online=net->Initialize(FALSE),serving=false;
#endif
	Remote::LoadOwners();
	Net::ReadSettings();
	Card::Open();
	// Circle leaves the Pi 4 at its lowest clock (600 MHz) unless asked.
	auto speed=new CCPUThrottle(CPUSpeedMaximum);
	m_Logger.Write(FromKernel,LogNotice,"CPU %u MHz",speed->GetClockRate()/1000000);
	TPropertyTagSerial serial={};
	CBcmPropertyTags tags;
	TPropertyTagSimple revision={};
	const unsigned board=tags.GetTag(PROPTAG_GET_BOARD_REVISION,&revision,sizeof revision)?revision.nValue:0;
	if(tags.GetTag(PROPTAG_GET_BOARD_SERIAL,&serial,sizeof serial)) pi_set_serial(serial.Serial[1],serial.Serial[0]);
	auto raw=reinterpret_cast<uintptr>(new u8[PI_POOL_BYTES+64]);
	auto engine=new Engine(reinterpret_cast<void *>((raw+63)&~uintptr(63)));
	if(!engine->Initialize()) {m_Logger.Write(FromKernel,LogError,"Core start failed");return ShutdownHalt;}
	for(unsigned i=0;i<100 && !Load(engine->state);i++) m_Scheduler.MsSleep(100);
	if(Load(engine->state)!=1) {m_Logger.Write(FromKernel,LogError,"OpenRig engine did not start");return ShutdownHalt;}
#ifdef RIG_NETTEST
	return NetTest(&m_Logger,&m_Scheduler,net,online);
#elif defined RIG_SELFTEST
	return SelfTest(&m_Logger,&m_Scheduler);
#endif
	if(Card::open) new Card::Task;
	new Library::Task;
	new Effects::Task;
	silence=new Silence;
	Attach(&m_Logger);
	m_Logger.SetNewTarget(nullptr);
	if(m_HasScreen) m_Screen.Write("\033[H\033[J",6);
#ifndef RIG_SELFTEST
	if(online && Net::wifiWanted) new Net::WiFi;
#endif
	unsigned prevTime=0,prevBlocks=0,ticks=0,mhz=0,celsius=0;
	bool hot=false;
	for(;;)
	{
		m_Scheduler.MsSleep(100);
		if(!Remote::restart)
		{
			if(m_USBHCI.UpdatePlugAndPlay()) {failed=nullptr;tries=0;}
			if(monitor && !monitor->IsActive()) Detach();
			if(!monitor) Attach(&m_Logger);
			auto k=static_cast<CUSBKeyboardDevice *>(m_DeviceNameService.GetDevice("ukbd1",FALSE));
			if(k && k!=keyboard) k->RegisterKeyStatusHandlerRaw(Keys);
			keyboard=k;
			Controller::Update();
		}
		Net::Choose();
		static unsigned held=0; // a save under way finishes first
		if(Remote::restart==1 && Card::open && Card::busy && held++<100) continue;
		if(Remote::restart && !--Remote::restart){
			if(monitor) monitor->Cancel();
			m_Scheduler.MsSleep(100);
			return ShutdownReboot;
		}
		CString ip;
		if(online && net->IsRunning())
		{
			if(!serving){new Web(net);new Link::Service;new Link::Listener(net);new Net::Finder(net,Version);serving=true;}
			net->GetConfig()->GetIPAddress()->Format(&ip);
		}
		if(ticks++%20==0) // every 2 s. Slow down well before the firmware would (80 C).
		{
			mhz=speed->GetClockRate()/1000000;
			celsius=speed->GetTemperature();
			pi_set_celsius(celsius);
			if(!hot && celsius>=77) { hot=true;speed->SetSpeed(CPUSpeedLow,FALSE); }
			else if(hot && celsius<=68) { hot=false;speed->SetSpeed(CPUSpeedMaximum,FALSE); }
		}
		const pi_status_t st=Status();
		unsigned c=st.control;
		unsigned pi=__atomic_exchange_n(&audio.inPeak,0,__ATOMIC_RELAXED);
		unsigned po=__atomic_exchange_n(&audio.outPeak,0,__ATOMIC_RELAXED);
		char in[25],out[25];Bar(in,pi);Bar(out,po);
		unsigned blocks=Load(audio.blocks),time=Load(audio.busy),n=blocks-prevBlocks;
		unsigned tenths=n?(time-prevTime)*(1000/PI_BLOCK_US)/n:0;
		prevTime=time;prevBlocks=blocks;
		const char *fx[]={"Gate","Comp","Drive","NAM","Cab","Chorus","Delay","Reverb"};
		const char *keys="GCDAIMTR";
		CString line[2];
		for(unsigned i=0;i<8;i++){
			CString item;
			item.Format("%c %s [%c]  ",keys[i],fx[i],c&(1u<<i)?'X':'-');
			line[i/4].Append(item);
		}
		static unsigned lastJobs=0,lastTail=0; // core 3, in tenths of a percent like the load
		const unsigned tailNow=pi_ir_busy(),tail=n?(tailNow-lastTail)*(1000/PI_BLOCK_US)/n:0;
		lastTail=tailNow;
		const unsigned jobs=pi_par_jobs();
		const bool shared=jobs!=lastJobs;
		lastJobs=jobs;
		CString json;
		json.Format("{\"name\":\"%s\",\"control\":%u,\"input\":%u,\"output\":%u,"
			"\"fifo\":%u,\"load\":%u,\"max\":%u,\"underruns\":%u,\"dropped\":%u,"
			"\"malformed\":%u,\"late\":%u,\"blocks\":%u,\"version\":\"%s\",\"trial\":%u,\"staged\":%u,"
			"\"mhz\":%u,\"celsius\":%u,\"nam\":%u,\"slot\":%u,\"app\":%u,\"net\":\"%s\",\"wifi\":\"%s\",\"between\":%u,\"store\":\"%s\",\"wifiname\":\"%s\",\"cores\":%u,\"shared\":%u,\"block\":%u,\"tail\":%u,\"taillate\":%u,\"calmmax\":%u,\"calmlate\":%u,\"prepared\":%u,\"board\":\"%x\",\"fxwhy\":\"%s\",\"long\":[\"",
			st.name,c,pi,po,audio.level,tenths,Load(audio.worst),audio.underruns,
			audio.dropped,audio.malformed,Load(audio.late),blocks,Version,unsigned(Remote::trial),unsigned(Remote::staged),
			mhz,celsius,st.nam_ready,st.slot,unsigned(Link::connected),
			!Net::active?"none":Net::active==Net::cable?"cable":"wifi",Net::State(),Load(audio.between),Card::state,Net::wifiName,pi_par_wanted()?2u:1u,unsigned(shared),PI_BLOCK_US,tail,unsigned(pi_ir_late()),Load(audio.calmWorst),Load(audio.calmLate),Effects::prepared,board,Effects::why);
		for(int w=0;w<3;w++){ // the longest audio block, the latest past 400 us and the usual one (engine/pi_engine.h)
			uint32_t v[8];uint16_t us[20];CString t;
			if(w) json.Append("\",\"");
			if(!dsp_pi_long_block(w,v,us)) continue;
			t.Format("%u %u %u s%u c%u b%u t%u r%u:",v[0],v[1],v[2],v[3],v[4],v[5],v[6],v[7]);json.Append(t);
			for(int b=0;b<20;b++) if(us[b]) {t.Format(" %d=%u",b,us[b]);json.Append(t);}
		}
		json.Append("\"]}");
		// HTTP workers and screen task are cooperative on core zero.
		if(json.GetLength()<sizeof statusJson) strcpy(statusJson,(const char *)json);
		CString io;
		if(monitor) io.Format("%s, guitar in %u of %u, %u outputs, %u bit",Interface::name,Interface::input+1,Interface::ins,Interface::outs,Interface::inBits);
		else if(Interface::name[0]) io.Format("%s can't play: %s",Interface::name,strcmp(Interface::state,"unsupported")?"switch it to class compliant mode":"not supported yet");
		else io="none. Plug in a class compliant USB audio interface";
		CString level;
		if(st.out_cut==PI_OUT_OFF) level="off";
		else level.Format("%s%u.%u dB",st.out_cut?"-":"",st.out_cut/2,st.out_cut%2*5);
		CString page;
		page.Format("\033[1;1HOPENRIG PI   v%s %s   48 kHz   DSP cores %s\033[K\n"
			"Interface: %s\033[K\n"
			"Reverb mix %u/127    [ decrease   ] increase\033[K\n%u  %s   |   %s   |   Level %s\033[K\n"
			"1-4 presets   Left / right: previous / next   NAM size now: %s\033[K\n"
			"%s\033[K\n%s\033[K\n"
			"Space bypass   B dry   +/- level    Keyboard %s\033[K\n"
			" IN [%s] %s\033[K\nOUT [%s] %s\033[K\n"
			"RX %u  TX %u  FIFO %u of %u\033[K\n"
			"Underruns %u  Dropped %u  Malformed %u\033[K\n"
			"DSP %u.%u%%  Max %u of 500 us  Late %u  Between %u us  Blocks %u   CPU %u MHz %u C%s\033[K\n"
			"%s%s\033[K\n"
			"OpenRig app  %s  %s\033[K\n"
			"Network: %s   WiFi: %s %s\033[K\n"
			"Presets: %s   MIDI: %s\033[K\n"
			"%s%s\033[K",
			Version,Remote::trial?"TRIAL":"BASE",!pi_par_wanted()?"1":shared?"1 and 2, sharing the captures":"1 and 2",(const char *)io,(c>>17)&127,st.slot+1,st.name,c&Bypass?"BYPASS":"ACTIVE",(const char *)level,
			st.nam_ready==2?"A2-FULL":st.nam_ready==1?"A2-LITE":"none",(const char*)line[0],(const char*)line[1],
			keyboard?"ready":"absent",in,pi>=8388607?"CLIP":"",out,po>=8388607?"CLIP":"",
			audio.rx,audio.tx,audio.level,audio.reserve,audio.underruns,audio.dropped,audio.malformed,
			tenths/10,tenths%10,Load(audio.worst),Load(audio.late),Load(audio.between),blocks,mhz,celsius,hot?" SLOWED: HOT":"",
			ip.GetLength()?"LAN monitor  http://":"LAN  ",ip.GetLength()?(const char*)ip:(online?"waiting for DHCP":"unavailable"),
			ip.GetLength()?(const char*)ip:"-",Link::connected?"CONNECTED":"not connected",
			!Net::active?"none yet":Net::active==Net::cable?"cable":"WiFi",Net::State(),Net::wifiName,Card::state,Controller::name[0]?Controller::name:"none",
			Remote::Code()[0]?"PAIRING CODE FOR THE APP: ":"",Remote::Code());
		if(m_HasScreen) m_Screen.Write((const char*)page,page.GetLength());
	}
}
