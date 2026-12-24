// Cable or WiFi. Circle's network takes one device, so it gets this switch, which picks once per start:
// - no WiFi saved: the cable
// - WiFi saved: WiFi, as soon as it is connected. If it isn't after 30 s and a cable is in: the cable.
// Included by kernel.cpp. Core 0 only.
#include <circle/netdevice.h>
#include <circle/sched/task.h>
#include <circle/net/in.h>
#ifndef RIG_SELFTEST
#include <wlan/bcm4343.h>
#include <wlan/hostap/wpa_supplicant/wpasupplicant.h>
#endif

namespace Net {
static const char wifiFile[]="SD:/wifi.cfg"; // wpa_supplicant's format; written by Remote (op 17)
static CNetDevice *cable=nullptr,*wifi=nullptr,*active=nullptr;
static bool wifiWanted=false;
static const char *wifiState="not set up";
static char wifiName[33]="";

class Switch final : public CNetDevice
{
public:
	Switch () {AddNetDevice();}
	TNetDeviceType GetType () override {return NetDeviceTypeUnknown;}
	const CMACAddress *GetMACAddress () const override {CNetDevice *d=Device();return d?d->GetMACAddress():nullptr;}
	boolean IsSendFrameAdvisable () override {CNetDevice *d=Device();return d && d->IsSendFrameAdvisable();}
	boolean SendFrame (const void *p,unsigned n) override
	{
		CNetDevice *d=Device();
		// The WiFi sign-in goes on trying behind the cable's back: its frames don't belong there.
		if(d && d==cable && n>13 && ((const u8 *)p)[12]==0x88 && ((const u8 *)p)[13]==0x8E) return TRUE;
		return d && d->SendFrame(p,n);
	}
	boolean ReceiveFrame (void *p,unsigned *n) override {CNetDevice *d=Device();return d && d->ReceiveFrame(p,n);}
	boolean IsLinkUp () override {return active && active->IsLinkUp();}
	TNetDeviceSpeed GetLinkSpeed () override {return active?active->GetLinkSpeed():NetDeviceSpeedUnknown;}
	boolean UpdatePHY () override {if(cable) cable->UpdatePHY();return TRUE;}
	boolean SetMulticastFilter (const u8 g[][MAC_ADDRESS_SIZE]) override {if(cable) cable->SetMulticastFilter(g);return TRUE;}
private:
	// Before the choice, WiFi's frames must pass: they are its sign-in.
	static CNetDevice *Device () {return active?active:wifiWanted?wifi:nullptr;}
};

static void Choose () // about every 100 ms
{
	static unsigned start=0;
	unsigned now=CTimer::Get()->GetUptime();
	if(!start) start=now+1;
	if(!cable) cable=CNetDevice::GetNetDevice(NetDeviceTypeEthernet);
	if(active) return;
	if(!wifiWanted) active=cable;
	else if(wifi && wifi->IsLinkUp()) active=wifi;
	else if(now+1-start>=30 && cable && cable->IsLinkUp()) active=cable;
}

#ifndef RIG_SELFTEST
// A task of its own, started once the audio runs: the chip takes a few seconds, and a failure here
// must not cost the sound.
class WiFi final : public CTask
{
public:
	WiFi (): CTask(0x10000) {}
	void Run () override
	{
		wifiState="starting";
		auto chip=new CBcm4343Device("");
		if(!chip->Initialize()) {wifiState="chip did not start";return;}
		wifiState="connecting";
		(new CWPASupplicant(wifiFile))->Initialize();
		wifi=chip;
	}
};
#endif
static const char *State ()
{
	return wifi && wifi->IsLinkUp()?"connected":wifiState;
}

static void ReadSettings ()
{
	FIL file;
	if(!Remote::Mount() || f_open(&file,wifiFile,FA_READ)!=FR_OK) return;
	static char text[1025];
	UINT n=0;
	bool ok=f_read(&file,text,1024,&n)==FR_OK && n;
	f_close(&file);
	if(!ok) return;
	text[n]=0;
	wifiWanted=true;wifiState="starting";
	// "#name=" repeats the network's name as plain text for the screen.
	char *p=strstr(text,"#name=");
	if(!p) return;
	p+=6;
	unsigned i=0;
	for(;i<32 && p[i]>=' ' && p[i]<127;i++) wifiName[i]=(p[i]=='"' || p[i]=='\\' || p[i]=='%')?'?':p[i];
	wifiName[i]=0;
}

// Answers "OPENRIG?" sent to everyone on the network, so that the app finds the Pi by itself.
class Finder final : public CTask
{
public:
	Finder (CNetSubSystem *n,const char *v): net(n),version(v) {}
	void Run () override
	{
		CSocket s(net,IPPROTO_UDP);
		if(s.Bind(PI_LINK_PORT)<0 || s.SetOptionBroadcast(TRUE)<0) return;
		for(;;)
		{
			u8 b[FRAME_BUFFER_SIZE];
			CIPAddress from;
			u16 port;
			int n=s.ReceiveFrom(b,sizeof b,0,&from,&port);
			if(n<0) {CScheduler::Get()->MsSleep(1000);continue;}
			if(n!=8 || memcmp(b,"OPENRIG?",8)) continue;
			CString reply;
			reply.Format("OPENRIG! %s",version);
			s.SendTo((const char *)reply,reply.GetLength(),MSG_DONTWAIT,from,port);
		}
	}
private:
	CNetSubSystem *net;
	const char *version;
};
}
