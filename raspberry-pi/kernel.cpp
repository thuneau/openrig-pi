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
#include <assert.h>

static const char FromKernel[] = "kernel";

CKernel::CKernel (void)
:	m_Screen (m_Options.GetWidth (), m_Options.GetHeight ()),
	m_Timer (&m_Interrupt),
	m_Logger (m_Options.GetLogLevel (), &m_Timer),
	m_USBHCI (&m_Interrupt, &m_Timer, FALSE)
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
		bOK = m_Screen.Initialize ();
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
			pTarget = &m_Screen;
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

static const char VersionMark[] = "OpenRigPi4:version:0.9.0"; // the app reads it from the image
static const char *const Version = VersionMark+19;
static const unsigned Bypass=1024;
static unsigned Load (const unsigned &x) { return __atomic_load_n (&x,__ATOMIC_ACQUIRE); }
static void Store (unsigned &x, unsigned n) { __atomic_store_n (&x,n,__ATOMIC_RELEASE); }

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
		const unsigned level=(c>>12)&31,mix=(c>>17)&127;
		if(key>=30 && key<=33) Post(PI_CMD_PRESET,key-29);
		else if(key==47) { if(mix) Post(PI_CMD_MIX,mix-1); } // [
		else if(key==48) { if(mix<127) Post(PI_CMD_MIX,mix+1); } // ]
		else if(key==79 || key==80) Post(PI_CMD_STEP,key==79); // right, left
		else if(key==44) Post(PI_CMD_BYPASS,c&Bypass?0:1);
		else if(key==5) Post(PI_CMD_BYPASS,1);
		else if(key==46 || key==87) { if(level<16) Post(PI_CMD_LEVEL,level+1); }
		else if(key==45 || key==86) { if(level) Post(PI_CMD_LEVEL,level-1); }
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

// USB owns head/tail. Core 1 owns done. Publish complete frames with release
// ordering. The 16-slot index wraps independently of the 32-bit frame clock.
struct Audio
{
	struct Slot { s32 in[48],out[96]; } slots[16];
	alignas(64) unsigned head=0,tail=0,rx=0,tx=0,inPeak=0,outPeak=0;
	unsigned underruns=0,dropped=0,malformed=0,level=0;
	alignas(64) unsigned done=0,blocks=0,busy=0,worst=0,late=0,between=0;
};
static Audio audio;

class Engine final : public CMultiCoreSupport
{
public:
	Engine (void *p): CMultiCoreSupport (CMemorySystem::Get ()),pool(p) {}
	unsigned state=0; // 1 running, 2 failed to start
	void Run (unsigned core) override
	{
		if(core!=1) { for(;;) asm volatile("wfe"); }
		unsigned pos=0,seq=0;
		// Started here because the floating-point setup belongs to this core.
		int ok=pi_engine_init(pool,PI_POOL_BYTES);
		if(ok) Publish();
		Store(state,ok?1:2);
		if(!ok) { for(;;) asm volatile("wfe"); }
		for(;;)
		{
			while(Load(audio.head)-pos<48)
			{
				unsigned t=CTimer::GetClockTicks();
				if(!pi_engine_idle()) {asm volatile("wfe");continue;} // preset changes finish between blocks
				t=CTimer::GetClockTicks()-t;
				if(t>Load(audio.between)) Store(audio.between,t);
			}
			auto &slot=audio.slots[seq++ & 15];
			unsigned start=CTimer::GetClockTicks();
			for(unsigned t=commandTail;t!=Load(commandHead);)
			{
				unsigned c=commands[t&63];
				Store(commandTail,++t);
				pi_engine_command(c>>8,c&255);
			}
			pi_engine_process(slot.in,slot.out);
			unsigned dt=CTimer::GetClockTicks()-start;
			pos+=48;
			Store(audio.done,pos);
			Store(audio.busy,Load(audio.busy)+dt);
			Store(audio.blocks,Load(audio.blocks)+1);
			if(dt>Load(audio.worst)) Store(audio.worst,dt);
			if(dt>=1000) Store(audio.late,Load(audio.late)+1);
			if(seq%20==0) Publish();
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

class Monitor final : public CUSBSoundBaseDevice
{
public:
	Monitor (): CUSBSoundBaseDevice(48000,DeviceModeTXRX) {}
private:
	unsigned write=0,read=0;
	bool primed=false;
	void PutChunk(const u32 *p,unsigned count) override
	{
		if(count%4){++audio.malformed;return;}
		unsigned h=Load(audio.head),t=Load(audio.tail);
		for(unsigned i=0;i<count;i+=4)
		{
			++audio.rx;
			if(h-t>=768){++audio.dropped;continue;}
			s32 v=static_cast<s32>(p[i]);
			Peak(audio.inPeak,v);
			audio.slots[write/48].in[write%48]=v;
			write=(write+1)%768;
			++h;
		}
		audio.level=h-t;
		Store(audio.head,h);
		asm volatile("dsb ishst\nsev" ::: "memory");
	}
	unsigned GetChunk(u32 *p,unsigned count) override
	{
		if(count%4){++audio.malformed;return 0;}
		unsigned t=Load(audio.tail),ready=Load(audio.done)-t;
		if(!primed && Load(audio.head)-t>=144 && ready>=96) primed=true;
		if(primed && ready<count/4){++audio.underruns;primed=false;}
		for(unsigned i=0;i<count;i+=4)
		{
			s32 left=0,right=0;
			if(primed)
			{
				auto pair=&audio.slots[read/48].out[2*(read%48)];
				left=pair[0];right=pair[1];
				read=(read+1)%768;
				++t;
			}
			Peak(audio.outPeak,left);Peak(audio.outPeak,right);
			p[i]=left;p[i+1]=right;p[i+2]=p[i+3]=0;
			++audio.tx;
		}
		Store(audio.tail,t);
		return count;
	}
};
#include "remote.h"
#include "store.h"
static char statusJson[1024]="{}";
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

#ifdef RIG_SELFTEST // test/selftest.sh: emulated Pi, no USB. Core 0 plays the USB side.
#include "engine/test/selftest.h"
#endif

TShutdownMode CKernel::Run ()
{
	Remote::card=new CEMMCDevice(&m_Interrupt,&m_Timer,&m_ActLED);
	Remote::trial=m_Options.GetAppOptionDecimal("rigtrial",0)==1;
	Remote::Rotate();
    Evo::Init(m_DeviceNameService);
	auto keyboard=static_cast<CUSBKeyboardDevice *>(m_DeviceNameService.GetDevice("ukbd1",FALSE));
	if(keyboard) keyboard->RegisterKeyStatusHandlerRaw(Keys);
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
	auto monitor=new Monitor;
	if(m_Options.GetSoundOption()!=32 || monitor->GetHWRXChannels()!=4
	   || monitor->GetHWTXChannels()!=4 || !monitor->Start())
	{
		m_Logger.Write(FromKernel,LogError,"Need EVO 4 with soundopt=32");
		return ShutdownHalt;
	}
	CDevice *logTarget=m_Logger.GetTarget();
	m_Logger.SetNewTarget(nullptr);
	m_Screen.Write("\033[H\033[J",6);
#ifndef RIG_SELFTEST
	if(online && Net::wifiWanted) new Net::WiFi;
#endif
	unsigned prevTime=0,prevBlocks=0,ticks=0,mhz=0,celsius=0;
	bool hot=false;
	while(monitor->IsActive())
	{
		m_Scheduler.MsSleep(100);
		Net::Choose();
		static unsigned held=0; // a save under way finishes first
		if(Remote::restart==1 && Card::open && Card::busy && held++<100) continue;
		if(Remote::restart && !--Remote::restart){
			monitor->Cancel();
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
		unsigned tenths=n?(time-prevTime)/n:0;
		prevTime=time;prevBlocks=blocks;
		const char *fx[]={"Gate","Comp","Drive","NAM","Cab","Chorus","Delay","Reverb"};
		const char *keys="GCDAIMTR";
		CString line[2];
		for(unsigned i=0;i<8;i++){
			CString item;
			item.Format("%c %s [%c]  ",keys[i],fx[i],c&(1u<<i)?'X':'-');
			line[i/4].Append(item);
		}
		CString json;
		json.Format("{\"name\":\"%s\",\"control\":%u,\"input\":%u,\"output\":%u,"
			"\"fifo\":%u,\"load\":%u,\"max\":%u,\"underruns\":%u,\"dropped\":%u,"
			"\"malformed\":%u,\"late\":%u,\"blocks\":%u,\"version\":\"%s\",\"trial\":%u,\"staged\":%u,"
			"\"mhz\":%u,\"celsius\":%u,\"nam\":%u,\"slot\":%u,\"app\":%u,\"net\":\"%s\",\"wifi\":\"%s\",\"between\":%u,\"store\":\"%s\",\"wifiname\":\"%s\"}",
			st.name,c,pi,po,audio.level,tenths,Load(audio.worst),audio.underruns,
			audio.dropped,audio.malformed,Load(audio.late),blocks,Version,unsigned(Remote::trial),unsigned(Remote::staged),
			mhz,celsius,st.nam_ready,st.slot,unsigned(Link::connected),
			!Net::active?"none":Net::active==Net::cable?"cable":"wifi",Net::State(),Load(audio.between),Card::state,Net::wifiName);
		// HTTP workers and screen task are cooperative on core zero.
		if(json.GetLength()<sizeof statusJson) strcpy(statusJson,(const char *)json);
		CString page;
		page.Format("\033[1;1HOPENRIG PI   v%s %s   EVO 4  48 kHz / 24 bit   DSP core 1\033[K\n"
			"Reverb mix %u/127    [ decrease   ] increase\033[K\n%u  %s   |   %s   |   Level %u/16\033[K\n"
			"1-4 presets   Left / right: previous / next   NAM size now: %s\033[K\n"
			"%s\033[K\n%s\033[K\n"
			"Space bypass   B dry   +/- level    Keyboard %s\033[K\n"
			" IN [%s] %s\033[K\nOUT [%s] %s\033[K\n"
			"RX %u  TX %u  FIFO %u frames\033[K\n"
			"Underruns %u  Dropped %u  Malformed %u\033[K\n"
			"DSP %u.%u%%  Max %u us  >=1ms %u  Between %u us  Blocks %u   CPU %u MHz %u C%s\033[K\n"
			"%s%s\033[K\n"
			"OpenRig app  %s  %s\033[K\n"
			"Network: %s   WiFi: %s %s\033[K\n"
			"Presets: %s\033[K\n"
			"%s%s\033[K",
			Version,Remote::trial?"TRIAL":"BASE",(c>>17)&127,st.slot+1,st.name,c&Bypass?"BYPASS":"ACTIVE",(c>>12)&31,
			st.nam_ready==2?"A2-FULL":st.nam_ready==1?"A2-LITE":"none",(const char*)line[0],(const char*)line[1],
			keyboard?"ready":"absent",in,pi>=8388607?"CLIP":"",out,po>=8388607?"CLIP":"",
			audio.rx,audio.tx,audio.level,audio.underruns,audio.dropped,audio.malformed,
			tenths/10,tenths%10,Load(audio.worst),Load(audio.late),Load(audio.between),blocks,mhz,celsius,hot?" SLOWED: HOT":"",
			ip.GetLength()?"LAN monitor  http://":"LAN  ",ip.GetLength()?(const char*)ip:(online?"waiting for DHCP":"unavailable"),
			ip.GetLength()?(const char*)ip:"-",Link::connected?"CONNECTED":"not connected",
			!Net::active?"none yet":Net::active==Net::cable?"cable":"WiFi",Net::State(),Net::wifiName,Card::state,
			Remote::Code()[0]?"PAIRING CODE FOR THE APP: ":"",Remote::Code());
		m_Screen.Write((const char*)page,page.GetLength());
	}
	m_Logger.SetNewTarget(logTarget);
	m_Logger.Write(FromKernel,LogError,"USB stream stopped");
	return ShutdownHalt;
}
