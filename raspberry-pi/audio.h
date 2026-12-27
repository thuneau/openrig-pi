// Between the USB interrupt (core 0) and the engine (core 1): the samples waiting to be played, and the
// reserve against dropouts. No Circle calls: engine/test/audio_test.cpp runs it on a PC.
#ifndef RIG_AUDIO_H
#define RIG_AUDIO_H
static unsigned Load (const unsigned &x) { return __atomic_load_n (&x,__ATOMIC_ACQUIRE); }
static void Store (unsigned &x, unsigned n) { __atomic_store_n (&x,n,__ATOMIC_RELEASE); }

// USB owns head/tail. Core 1 owns done. Publish complete frames with release
// ordering. The slot index wraps independently of the 32-bit frame clock.
struct Audio
{
	static constexpr unsigned size=768,count=size/PI_BLOCK;
	struct Slot { s32 in[PI_BLOCK],out[2*PI_BLOCK]; } slots[count];
	alignas(64) unsigned head=0,tail=0,rx=0,tx=0,inPeak=0,outPeak=0;
	unsigned underruns=0,dropped=0,malformed=0,level=0;
	alignas(64) unsigned done=0,blocks=0,busy=0,worst=0,late=0,between=0,calmWorst=0,calmLate=0;
	unsigned write=0,read=0; // places in slots
	bool primed=false;
	unsigned reserve=144;	// samples held against dropouts, as wanted and as playing now
	unsigned holding=144,fade=0; // fade: 0 silent to 240 full, around a change
	// Core 0's side, from the USB interrupt or, without an interface, from the Silence task.
	void In (s32 v)
	{
		if(head-tail>=size) {++dropped;return;}
		slots[write/PI_BLOCK].in[write%PI_BLOCK]=v;
		write=(write+1)%size;
		Store(head,head+1);
	}
	void Wake ()
	{
#ifdef __aarch64__
		asm volatile("dsb ishst\nsev" ::: "memory");
#endif
	}
	void Out (s32 &left,s32 &right)
	{
		auto pair=&slots[read/PI_BLOCK].out[2*(read%PI_BLOCK)];
		left=pair[0];right=pair[1];
		read=(read+1)%size;
		Store(tail,tail+1);
	}
	// Before each packet of `frames` to the interface: is there sound for it?
	void Begin (unsigned frames)
	{
		const unsigned wanted=Load(reserve);
		if(wanted!=holding && (!primed || !fade)) {holding=wanted;primed=false;}
		unsigned ready=Load(done)-tail;
		if(!primed)
		{
			// Exactly the reserve, no more: what is older goes, also after the engine fell behind.
			unsigned have=Load(head)-tail;
			s32 l,r;
			for(;have>holding && ready;have--,ready--) Out(l,r);
			if(have==holding && ready>=holding-2*PI_BLOCK) {primed=true;fade=0;}
		}
		if(primed && ready<frames) {++underruns;primed=false;}
	}
	// One frame of it. A change of reserve fades out, a start fades in (5 ms each).
	void Next (s32 &left,s32 &right)
	{
		left=right=0;
		if(!primed) return;
		Out(left,right);
		if(Load(reserve)!=holding) {if(fade) fade--;}
		else if(fade<240) fade++;
		if(fade<240) {left=s32((long long)left*fade/240);right=s32((long long)right*fade/240);}
	}
	void Drain () {s32 l,r;while(Load(done)-tail>0) Out(l,r);primed=false;} // before a new start: no old sound, no extra delay
};
#endif
