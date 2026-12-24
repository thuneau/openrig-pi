// The OpenRig app's connection: raw MIDI messages over TCP, carried to and from core 1's rings
// (engine/pi_link.h). Included by kernel.cpp. Core 0 only. One app at a time: a new one takes over.
#include <circle/net/socket.h>
#include <circle/net/in.h>
#include <circle/netdevice.h>
#include <circle/sched/task.h>
#include "engine/pi_link.h"

namespace Link {
static CSocket *waiting=nullptr;
static bool connected=false;

class Listener final : public CTask
{
public:
	Listener (CNetSubSystem *n): net(n) {}
	void Run () override
	{
		CSocket *server=new CSocket(net,IPPROTO_TCP);
		if(server->Bind(PI_LINK_PORT)<0 || server->Listen(4)<0) { delete server;return; }
		for(;;)
		{
			CIPAddress from;
			u16 port;
			CSocket *s=server->Accept(&from,&port);
			if(!s) { CScheduler::Get()->MsSleep(100);continue; }
			CSocket *old=waiting;
			waiting=s;
			delete old;
		}
	}
private:
	CNetSubSystem *net;
};

class Service final : public CTask
{
public:
	void Run () override
	{
		CSocket *s=nullptr;
		static u8 buffer[FRAME_BUFFER_SIZE];
		for(;;)
		{
			if(waiting)
			{
				if(s) { pi_link_close();delete s; }
				s=waiting;waiting=nullptr;
				s->SetOptionSendTimeout(2000000); // an app that vanished stops reading: let go of it
				pi_link_open();
				connected=true;
			}
			if(!s) { CScheduler::Get()->MsSleep(20);continue; }
			bool ok=true,moved=false;
			// A received packet can't be put back: take one only when all of it fits.
			for(unsigned i=0;ok && i<8 && pi_link_rx_room()>=sizeof buffer;i++)
			{
				int n=s->Receive(buffer,sizeof buffer,MSG_DONTWAIT);
				if(n<0) ok=false;
				if(n<=0) break;
				pi_link_rx_put(buffer,n);
				asm volatile("dsb ishst\nsev" ::: "memory");
				moved=true;
			}
			for(unsigned i=0;ok && i<8;i++)
			{
				unsigned n=pi_link_tx_take(buffer,1400);
				if(!n) break;
				ok=s->Send(buffer,n,0)==int(n);
				moved=true;
			}
			if(!ok) { pi_link_close();delete s;s=nullptr;connected=false; }
			else if(moved) CScheduler::Get()->Yield();
			else CScheduler::Get()->MsSleep(1);
		}
	}
};
}
