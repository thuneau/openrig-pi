// MIDI controllers on the Pi's USB ports: a USB MIDI cable, a pedalboard, an audio interface's MIDI
// input. What they send goes to core 1, where the MIDI map runs it. Included by kernel.cpp. Core 0 only.
#include <circle/usb/usbmidi.h>
namespace Controller {
static CDevice *known[8];
static char name[64]="";
static void Packet (unsigned,u8 *packet,unsigned length)
{
	pi_controller_put(packet,length);
	asm volatile("dsb ishst\nsev" ::: "memory");
}
static void Removed (CDevice *device,void *)
{
	for(auto &d:known) if(d==device) d=nullptr;
}
static void Update () // from the main loop
{
	bool any=false;
	for(unsigned i=0;i<8;i++)
	{
		CDevice *d=CDeviceNameService::Get()->GetDevice("umidi",i+1,FALSE);
		if(!d) continue;
		any=true;
		bool old=false;
		for(auto k:known) if(k==d) old=true;
		if(old) continue;
		for(auto &k:known) if(!k)
		{
			k=d;
			static_cast<CUSBMIDIDevice *>(d)->RegisterPacketHandler(Packet);
			d->RegisterRemovedHandler(Removed,nullptr);
			break;
		}
	}
	char now[64]="";
	unsigned n=0;
	if(any) for(auto &s:Interface::seen) if(s.device && s.midi)
	{
		if(n && n<60) {now[n++]=',';now[n++]=' ';}
		for(const char *c=s.name;*c && n<63;c++) now[n++]=*c;
		now[n]=0;
	}
	if(!strcmp(now,name)) return;
	// Core 1 may still read the old text: it stays in the other half.
	static char text[2][64];
	static unsigned which=0;
	which^=1;
	strcpy(text[which],now);
	strcpy(name,now);
	pi_controller_name(text[which]);
}
}
