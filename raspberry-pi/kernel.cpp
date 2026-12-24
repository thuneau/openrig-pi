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

extern "C" void rig_init ();
extern "C" void rig_process (s32 *pcm, unsigned mode);
static volatile unsigned mode = 0;

// USB HID usage codes. Ignore repeat reports until the relevant key is released.
static void Keys (unsigned char, const unsigned char keys[6])
{
	static unsigned previous = 0, last = 1;
	unsigned pressed = 0;
	for (unsigned i = 0; i < 6; ++i)
	{
		switch (keys[i])
		{
		case 0x05: pressed |= 1; break; // B
		case 0x1A: pressed |= 2; break; // W
		case 0x0F: pressed |= 4; break; // L
		case 0x2C: pressed |= 8; break; // Space
		}
	}
	const unsigned down = pressed & ~previous;
	previous = pressed;
	if (down & 1) mode = 0;
	else if (down & 2) mode = last = 1;
	else if (down & 4) mode = last = 2;
	else if (down & 8) mode = mode ? 0 : last;
}

static void Peak (volatile unsigned &peak, s32 v)
{
	unsigned a = v < 0 ? -v : v;
	if (a > peak) peak = a;
}

// The USB IRQ serializes RX and TX. Process one 1 ms block as soon as
// it fills. Partial blocks count toward total occupancy but cannot play yet.
class Monitor final : public CUSBSoundBaseDevice
{
public:
	Monitor () : CUSBSoundBaseDevice (48000, DeviceModeTXRX) {}
	volatile unsigned rx=0, tx=0, underruns=0, dropped=0, malformed=0, level=0;
	volatile unsigned inPeak=0, outPeak=0, blocks=0, busy=0, worst=0, late=0;
private:
	static constexpr unsigned Capacity=512, Block=48;
	s32 stage[Block], fifo[Capacity];
	unsigned used=0, head=0, tail=0;
	bool primed=false;

	void PutChunk (const u32 *p, unsigned count) override
	{
		if (count % 4) { ++malformed; return; }
		for (unsigned i=0; i<count; i+=4)
		{
			++rx;
			if (head-tail+used >= Capacity) { ++dropped; continue; }
			stage[used++] = static_cast<s32> (p[i]);
			Peak (inPeak, stage[used-1]);
			if (used != Block) continue;
			const unsigned start = CTimer::GetClockTicks ();
			rig_process (stage, mode);
			const unsigned elapsed = CTimer::GetClockTicks () - start;
			busy += elapsed;
			++blocks;
			if (elapsed > worst) worst = elapsed;
			if (elapsed >= 1000) ++late;
			for (auto v : stage)
			{
				Peak (outPeak, v);
				fifo[head++ % Capacity] = v;
			}
			used = 0;
		}
		level = head-tail+used;
	}

	unsigned GetChunk (u32 *p, unsigned count) override
	{
		if (count % 4) { ++malformed; return 0; }
		if (!primed && head-tail >= 144) primed=true;
		if (primed && head-tail < count/4) { ++underruns; primed=false; }
		for (unsigned i=0; i<count; i+=4)
		{
			p[i]=p[i+1]=primed ? fifo[tail++ % Capacity] : 0;
			p[i+2]=p[i+3]=0;
			++tx;
		}
		return count;
	}
};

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

TShutdownMode CKernel::Run ()
{
	Monitor monitor;
	auto keyboard = static_cast<CUSBKeyboardDevice *> (m_DeviceNameService.GetDevice ("ukbd1", FALSE));
	if (keyboard) keyboard->RegisterKeyStatusHandlerRaw (Keys);
	rig_init ();
	if (m_Options.GetSoundOption () != 32 || monitor.GetHWRXChannels () != 4
	    || monitor.GetHWTXChannels () != 4 || !monitor.Start ())
	{
		m_Logger.Write (FromKernel, LogError, "Need 4x4 USB, soundopt=32, 48000 Hz");
		return ShutdownHalt;
	}
	// Reserve only the lower rows. Keep recent enumeration messages above.
	m_Screen.Write ("\n\n\n\n\n\n\n\n\n\n",10);
	unsigned row = m_Screen.GetRows () > 10 ? m_Screen.GetRows ()-10 : 1;
	unsigned prevTime=0, prevBlocks=0;
	const char *labels[]={"DRY BYPASS     ","AUTO-WAH       ","LFO AUTO-FILTER"};
	while (monitor.IsActive ())
	{
		m_Scheduler.MsSleep (100);
		unsigned peakIn=__atomic_exchange_n (&monitor.inPeak,0,__ATOMIC_RELAXED);
		unsigned peakOut=__atomic_exchange_n (&monitor.outPeak,0,__ATOMIC_RELAXED);
		char in[25], out[25];
		Bar (in,peakIn);
		Bar (out,peakOut);
		unsigned time=monitor.busy, blocks=monitor.blocks;
		unsigned n=blocks-prevBlocks, tenths=n ? (time-prevTime)/n : 0;
		prevTime=time; prevBlocks=blocks;
		CString page;
		page.Format ("\033[%u;1HOpenRig Pi v0.2  |  OpenRig 1.6.0  |  EVO 4  48 kHz  24 bit\033[K\n"
			     "%s    USB keyboard: %s\033[K\n"
			     "B dry   W auto-wah   L LFO   Space toggle bypass\033[K\n"
			     " IN  [%s] %s\033[K\n"
			     "OUT  [%s] %s\033[K\n"
			     "RX %u   TX %u   FIFO %u frames\033[K\n"
			     "Underruns %u   Dropped %u   Malformed %u\033[K\n"
			     "Rust DSP %u.%u%% of 1 ms   Max %u us   >=1 ms %u\033[K\n"
			     "Input 1 -> stereo 1/2   -12 dB   Block 48 frames\033[K",
			     row, labels[mode], keyboard ? "ready" : "absent",
			     in,peakIn>=8388607 ? "CLIP" : "",out,peakOut>=8388607 ? "CLIP" : "",
			     monitor.rx,monitor.tx,monitor.level,monitor.underruns,monitor.dropped,
			     monitor.malformed,tenths/10,tenths%10,monitor.worst,monitor.late);
		m_Screen.Write ((const char *)page,page.GetLength ());
	}
	m_Logger.Write (FromKernel, LogError, "USB stream stopped");
	return ShutdownHalt;
}
