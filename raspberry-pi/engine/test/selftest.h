// Feeds a decaying tone to the DSP core through the same ring the USB callbacks use, sends every
// command, and reports on the log. Speed is not checked: an emulator says nothing about that.
static TShutdownMode SelfTest (CLogger *log,CScheduler *scheduler)
{
	unsigned h=0,t=0,write=0,read=0,seed=1,fails=0;
	float amp=0.f,phase=0.f;
	auto play=[&](unsigned blocks,bool sound)->unsigned // of 1 ms
	{
		unsigned peak=0;
		blocks*=48/PI_BLOCK;
		for(unsigned b=0;b<blocks;b++)
		{
			for(unsigned i=0;i<PI_BLOCK;i++,h++)
			{
				if(h%12000==0) amp=0.3f;
				amp*=0.9998f;phase+=0.02f;if(phase>1.f)phase-=2.f;
				audio.slots[write/PI_BLOCK].in[write%PI_BLOCK]=sound?(s32)(phase*amp*8388607.f):0;
				write=(write+1)%768;
			}
			Store(audio.head,h);
			asm volatile("dsb ishst\nsev" ::: "memory");
			unsigned spins=0;
			while(Load(audio.done)-t<PI_BLOCK) if(++spins>400000000u) {log->Write("selftest",LogError,"DSP core stopped");return ~0u;}
			for(unsigned i=0;i<PI_BLOCK;i++,t++)
			{
				for(unsigned c=0;c<2;c++) Peak(peak,audio.slots[read/PI_BLOCK].out[2*(read%PI_BLOCK)+c]);
				read=(read+1)%768;
			}
			Store(audio.tail,t);
		}
		return peak;
	};
	auto check=[&](bool ok,const char *what){ if(!ok){++fails;log->Write("selftest",LogError,"FAIL %s",what);} };
	unsigned dry=play(200,true);
	check(dry>100000 && dry!=~0u,"dry level");
	for(unsigned p=1;p<=4;p++)
	{
		check(Post(PI_CMD_PRESET,p),"queue");
		play(300,true);
		unsigned peak=play(600,true);
		pi_status_t s=Status();
		log->Write("selftest",LogNotice,"preset %u %s nam %u blocks %02X peak %u",p,s.name,s.nam_ready,s.control&255,peak);
		check(((s.control>>8)&3)==p-1 && !(s.control&Bypass) && s.nam_ready,"preset");
		check(peak>20000 && peak<8000000,"level");
	}
	for(unsigned k=0;k<300;k++)
	{
		seed=seed*1664525u+1013904223u;
		unsigned op=(seed>>8)%12,v=seed>>20;
		Post(op,op==0?1+v%4:op==1?v%17:op==2?v%128:v&1);
		if(play(1+v%5,true)==~0u) break;
	}
	Post(PI_CMD_DUAL,0);play(600,true); // two captures: core 2 must take one of them in every block
	for(unsigned n=0;n<6;n++)
	{
		pi_par_want(!(n&1));play(2,true);
		unsigned j=pi_par_jobs(),t=CTimer::GetClockTicks(),peak=play(500,true);
		t=CTimer::GetClockTicks()-t;j=pi_par_jobs()-j;
		log->Write("selftest",LogNotice,"two captures, %u cores: %u of 1000 shared, peak %u, %u us per ms",n&1?1u:2u,j,peak,t/500);
		check(peak!=~0u && peak>10000 && (n&1?j==0:j>=998),"shared captures");
	}
	pi_par_want(1);
	Post(PI_CMD_LEVEL,8);Post(PI_CMD_BYPASS,1);play(100,false);
	// Delay and reverb tails ring on in bypass, as on the pedal. They must die away.
	unsigned early=play(1000,false);play(14000,false);unsigned late=play(200,false);
	log->Write("selftest",LogNotice,"tail after bypass: peak %u, 15 s later %u",early,late);
	check(late<100,"silence");
	pi_status_t s=Status();
	check((s.control&Bypass)!=0 && ((s.control>>12)&31)==8,"final state");
	scheduler->MsSleep(50);
	log->Write("selftest",LogNotice,fails?"FAILED %u":"PASSED, %u failures",fails);
	return ShutdownHalt;
}

#ifdef RIG_NETTEST // test/nettest.sh: the app's connection on the emulated Pi's network, with a tone playing
#include <circle/memio.h>
#include <circle/netdevice.h>
#include <circle/macaddress.h>
// Circle's USB network driver finds nothing to talk to in current QEMU, so frames go over the
// emulated second serial port (SLIP framing) to netcable.py.
class SerialNet final : public CNetDevice
{
public:
	SerialNet ()
	{
		static const u8 address[]={2,0,0,0,0,0x64};
		mac.Set(address);
		write32(ARM_AUX_ENABLE,1);write32(ARM_AUX_BASE+0x4C,3);write32(ARM_AUX_BASE+0x60,3);
		AddNetDevice();
	}
	const CMACAddress *GetMACAddress () const override {return &mac;}
	boolean SetMulticastFilter (const u8 [][MAC_ADDRESS_SIZE]) override {return TRUE;}
	boolean SendFrame (const void *p,unsigned n) override
	{
		const u8 *d=(const u8 *)p;
		while(n--) {
			if(*d==0xC0) {Put(0xDB);Put(0xDC);} else if(*d==0xDB) {Put(0xDB);Put(0xDD);} else Put(*d);
			d++;
		}
		Put(0xC0);
		return TRUE;
	}
	boolean ReceiveFrame (void *p,unsigned *n) override
	{
		for(unsigned idle=0;idle<50;)
		{
			if(!(read32(ARM_AUX_BASE+0x54)&1)) {idle++;continue;}
			idle=0;
			u8 b=(u8)read32(ARM_AUX_BASE+0x40);
			if(b==0xC0)
			{
				unsigned len=got;
				got=0;escaped=false;
				if(len<14 || len>FRAME_BUFFER_SIZE) continue;
				memcpy(p,frame,len);*n=len;
				return TRUE;
			}
			if(b==0xDB) {escaped=true;continue;}
			if(escaped) {b=b==0xDC?0xC0:0xDB;escaped=false;}
			if(got<sizeof frame) frame[got++]=b;
		}
		return FALSE;
	}
private:
	void Put (u8 b) {while(!(read32(ARM_AUX_BASE+0x54)&0x20)) {} write32(ARM_AUX_BASE+0x40,b);}
	CMACAddress mac;
	u8 frame[FRAME_BUFFER_SIZE];
	unsigned got=0;
	bool escaped=false;
};
static void snprintf_status () // what rig.cjs and the update script look at
{
	CString s;
	s.Format("{\"version\":\"%s\",\"trial\":%u,\"staged\":%u,\"load\":0,\"max\":0,\"late\":0,\"underruns\":0,\"dropped\":0,\"blocks\":1,"
		"\"net\":\"cable\",\"wifi\":\"%s\",\"store\":\"test\",\"wifiname\":\"%s\",\"mhz\":700,\"celsius\":41,\"cores\":%u,\"shared\":1}",Version,unsigned(Remote::trial),unsigned(Remote::staged),Net::State(),Net::wifiName,pi_par_wanted()?2u:1u);
	strcpy(statusJson,(const char *)s);
}
static TShutdownMode NetTest (CLogger *log,CScheduler *scheduler,CNetSubSystem *net,bool online)
{
	if(!online) {log->Write("nettest",LogError,"FAILED: no network");return ShutdownHalt;}
	while(!net->IsRunning()) {Net::Choose();scheduler->MsSleep(50);}
	new Web(net);new Link::Service;new Link::Listener(net);new Net::Finder(net,Version);
	snprintf_status();
	log->Write("nettest",LogNotice,"WiFi wanted %u, name \"%s\"",unsigned(Net::wifiWanted),Net::wifiName);
	log->Write("nettest",LogNotice,"listening, DSP load is not real time here");
	pi_set_celsius(41);
	Remote::LoadOwners();
	log->Write("nettest",LogNotice,"presets: %s",Card::state);
	if(Card::open) new Card::Task;
	new Library::Task;
	new Effects::Task;
	{ // a pretend interface, to try the choice of input and outputs
		static const u8 config[]={9,2,18,0,1,1,0,128,50,9,4,1,1,1,1,2,32,0};
		static int device;
		Interface::Load();
		usb_device_found(&device,0x2a39,0x3fb0,"RME","Babyface Pro (70000001)",config,sizeof config,0);
		Interface::Using(Interface::seen[0],12,12,24,24);
	}
	unsigned h=0,write=0;
	bool was=false;
	for(unsigned n=0;;n++)
	{
		for(unsigned i=0;i<PI_BLOCK;i++,h++)
		{
			audio.slots[write/PI_BLOCK].in[write%PI_BLOCK]=((h/109)&1)?1000000:-1000000;
			write=(write+1)%768;
		}
		Store(audio.head,h);
		asm volatile("dsb ishst\nsev" ::: "memory");
		while(h-Load(audio.done)>=PI_BLOCK) scheduler->Yield();
		scheduler->Yield();
		static char shown[7]="";
		if(strcmp(shown,Remote::Code())) {strcpy(shown,Remote::Code());log->Write("nettest",LogNotice,"code [%s]",shown);}
		if(Link::connected!=was) {was=Link::connected;log->Write("nettest",LogNotice,was?"app connected":"app gone");}
		if(n%200==0) snprintf_status();
		Peak(Interface::peaks[2],600000+(n*997)%2000000);for(unsigned c=0;c<12;c++) Peak(Interface::peaks[c],200+37*c);
		static unsigned io=~0u;
		if(io!=(Interface::input<<16 | Interface::pairs)) {io=Interface::input<<16 | Interface::pairs;log->Write("nettest",LogNotice,"guitar in %u, outputs %x",Interface::input+1,Interface::pairs);}
		if(n%2000==0) {pi_status_t s=Status();log->Write("nettest",LogNotice,"%u blocks, slot %u %s nam %u, %s, save %u",n,s.slot,s.name,s.nam_ready,Card::state,pi_store_saves());}
	}
}
#endif
