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

extern "C" void rig_init ();
extern "C" void rig_process (const s32 *, s32 *, unsigned);
static const unsigned presets[] = {155,157,159,250};
static const char *names[] = {"Clean / Twin","Crunch / Plexi","High gain / 5150","Ambient / JC-120"};
static const unsigned Bypass=1024;
static unsigned control=155 | Bypass | (8<<12) | (24<<17);
static unsigned Load (const unsigned &x) { return __atomic_load_n (&x,__ATOMIC_ACQUIRE); }
static void Store (unsigned &x, unsigned n) { __atomic_store_n (&x,n,__ATOMIC_RELEASE); }

static unsigned Preset(unsigned c,unsigned index)
{
	return (c&0x1F000) | (index<<8) | presets[index] | ((index==3 ? 57u : 24u)<<17);
}

static void Keys (unsigned char, const unsigned char keys[6])
{
	static u8 last[6]={};
	unsigned c=Load(control);
	for(unsigned i=0;i<6;i++)
	{
		unsigned key=keys[i];
		if(!key) continue;
		bool held=false;
		for(auto k:last) if(k==key) held=true;
		if(held) continue;
		if(key>=30 && key<=33)
		{
			unsigned index=key-30;
			c=Preset(c,index);
		}
		else if(key==47) { if(c>>17) c-=1u<<17; } // [
        else if(key==48) { if((c>>17)<127) c+=1u<<17; } // ]
        else if(key==44) c^=Bypass;
		else if(key==5) c|=Bypass;
		else if(key==46 || key==87) { if(((c>>12)&31)<16) c+=4096; }
		else if(key==45 || key==86) { if((c>>12)&31) c-=4096; }
		else
		{
			const unsigned usages[]={10,6,7,4,12,16,23,21}; // G C D A I M T R
			for(unsigned j=0;j<8;j++) if(key==usages[j]) c^=1u<<j;
		}
	}
	memcpy(last,keys,6);
	Store(control,c);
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
	alignas(64) unsigned done=0,blocks=0,busy=0,worst=0,late=0;
};
static Audio audio;

class Engine final : public CMultiCoreSupport
{
public:
	Engine (): CMultiCoreSupport (CMemorySystem::Get ()) {}
	void Run (unsigned core) override
	{
		if(core!=1) { for(;;) asm volatile("wfe"); }
		unsigned pos=0,seq=0;
		for(;;)
		{
			while(Load(audio.head)-pos<48) asm volatile("wfe");
			auto &slot=audio.slots[seq++ & 15];
			unsigned start=CTimer::GetClockTicks();
			rig_process(slot.in,slot.out,Load(control));
			unsigned dt=CTimer::GetClockTicks()-start;
			pos+=48;
			Store(audio.done,pos);
			Store(audio.busy,Load(audio.busy)+dt);
			Store(audio.blocks,Load(audio.blocks)+1);
			if(dt>Load(audio.worst)) Store(audio.worst,dt);
			if(dt>=1000) Store(audio.late,Load(audio.late)+1);
		}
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
static char statusJson[768]="{}";
static const char site[] =
#include "dashboard.h"
;
class Web final : public CHTTPDaemon
{
public:
	Web(CNetSubSystem *net, CSocket *s=nullptr):CHTTPDaemon(net,s,8192,HTTP_PORT,Remote::limit+1024,3){}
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
		else if(!strcmp(path,"/rig")){
			const char *header;
			const u8 *packet;
			unsigned bytes;
			if(!GetMultipartFormPart(&header,&packet,&bytes) || !Remote::Apply(packet,bytes,reply))
				return HTTPBadRequest;
			if(!reply.GetLength()) reply.Format("{\"ok\":true,\"control\":%u,\"staged\":%u,\"restarting\":%u}",
				Load(control),unsigned(Remote::staged),unsigned(Remote::restart!=0));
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

TShutdownMode CKernel::Run ()
{
	Remote::card=new CEMMCDevice(&m_Interrupt,&m_Timer,&m_ActLED);
	Remote::trial=m_Options.GetAppOptionDecimal("rigtrial",0)==1;
	Remote::Rotate();
    Evo::Init(m_DeviceNameService);
	auto keyboard=static_cast<CUSBKeyboardDevice *>(m_DeviceNameService.GetDevice("ukbd1",FALSE));
	if(keyboard) keyboard->RegisterKeyStatusHandlerRaw(Keys);
	auto net=new CNetSubSystem(nullptr,nullptr,nullptr,nullptr,"openrig-pi");
	bool online=net->Initialize(FALSE),serving=false;
	auto engine=new Engine;
	rig_init();
	if(!engine->Initialize()) {m_Logger.Write(FromKernel,LogError,"Core start failed");return ShutdownHalt;}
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
	unsigned prevTime=0,prevBlocks=0;
	while(monitor->IsActive())
	{
		m_Scheduler.MsSleep(100);
		if(Remote::restart && !--Remote::restart){
			monitor->Cancel();
			m_Scheduler.MsSleep(100);
			return ShutdownReboot;
		}
		CString ip;
		if(online && net->IsRunning())
		{
			if(!serving){new Web(net);serving=true;}
			net->GetConfig()->GetIPAddress()->Format(&ip);
		}
		unsigned c=Load(control),idx=(c>>8)&3;
		unsigned pi=__atomic_exchange_n(&audio.inPeak,0,__ATOMIC_RELAXED);
		unsigned po=__atomic_exchange_n(&audio.outPeak,0,__ATOMIC_RELAXED);
		char in[25],out[25];Bar(in,pi);Bar(out,po);
		unsigned blocks=Load(audio.blocks),time=Load(audio.busy),n=blocks-prevBlocks;
		unsigned tenths=n?(time-prevTime)/n:0;
		prevTime=time;prevBlocks=blocks;
		const char *fx[]={"Gate","Comp","Drive","Amp","Cab","Chorus","Delay","Plate"};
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
			"\"malformed\":%u,\"late\":%u,\"blocks\":%u,\"version\":\"0.4.1\",\"trial\":%u,\"staged\":%u}",
			names[idx],c,pi,po,audio.level,tenths,Load(audio.worst),audio.underruns,
			audio.dropped,audio.malformed,Load(audio.late),blocks,unsigned(Remote::trial),unsigned(Remote::staged));
		// HTTP workers and screen task are cooperative on core zero.
		if(json.GetLength()<sizeof statusJson) strcpy(statusJson,(const char *)json);
		CString page;
		page.Format("\033[1;1HOPENRIG PI   v0.4.1 %s   EVO 4  48 kHz / 24 bit   DSP core 1\033[K\n"
			"Plate mix %u/127    [ decrease   ] increase\033[K\n%u  %s   |   %s   |   Level %u/16\033[K\n"
			"1 Clean   2 Crunch   3 High gain   4 Ambient\033[K\n"
			"%s\033[K\n%s\033[K\n"
			"Space bypass   B dry   +/- level    Keyboard %s\033[K\n"
			" IN [%s] %s\033[K\nOUT [%s] %s\033[K\n"
			"RX %u  TX %u  FIFO %u frames\033[K\n"
			"Underruns %u  Dropped %u  Malformed %u\033[K\n"
			"DSP %u.%u%%  Max %u us  >=1ms %u  Blocks %u\033[K\n"
			"%s%s\033[K",
			Remote::trial?"TRIAL":"BASE",c>>17,idx+1,names[idx],c&Bypass?"BYPASS":"ACTIVE",(c>>12)&31,(const char*)line[0],(const char*)line[1],
			keyboard?"ready":"absent",in,pi>=8388607?"CLIP":"",out,po>=8388607?"CLIP":"",
			audio.rx,audio.tx,audio.level,audio.underruns,audio.dropped,audio.malformed,
			tenths/10,tenths%10,Load(audio.worst),Load(audio.late),blocks,
			ip.GetLength()?"LAN monitor  http://":"LAN  ",ip.GetLength()?(const char*)ip:(online?"waiting for DHCP":"unavailable"));
		m_Screen.Write((const char*)page,page.GetLength());
	}
	m_Logger.SetNewTarget(logTarget);
	m_Logger.Write(FromKernel,LogError,"USB stream stopped");
	return ShutdownHalt;
}
