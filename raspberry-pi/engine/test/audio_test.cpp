// The reserve, simulated: USB packets in and out every 125 us, an engine that takes its time, and
// changes of the reserve while it plays. The "engine" copies its input, so the delay shows.
#include <cstdio>
#include <cstdlib>
typedef int s32;
#include "../pi_engine.h"
#include "../../audio.h"
static int fails;
#define CHECK(c,...) do{ if(!(c)) {fails++;printf("FAIL: " __VA_ARGS__);printf("\n");} }while(0)
static Audio a;
static unsigned t,frameIn,frameOut,seq;     // t in us
static unsigned busyUntil,startedAt;static bool busy;
static unsigned worst;                      // the engine's slowest block, us
static bool jump;static s32 last;static unsigned delay,moved;
static void step(bool in=true)
{
	t+=125;
	// engine: one block at a time, each takes up to `worst`
	for(;;)
	{
		if(busy) {
			if(busyUntil>t) break;
			auto &s=a.slots[seq++%Audio::count];
			for(unsigned i=0;i<PI_BLOCK;i++) s.out[2*i]=s.out[2*i+1]=s.in[i];
			Store(a.done,a.done+PI_BLOCK);busy=false;startedAt=busyUntil;
		}
		if(a.head-a.done<PI_BLOCK) {startedAt=t;break;}
		busy=true;busyUntil=(startedAt>t-125?startedAt:t-125)+worst/2+rand()%(worst/2+1);
	}
	if(in) for(int i=0;i<6;i++) a.In((s32)(++frameIn)*100);
	a.Begin(6);
	for(int i=0;i<6;i++)
	{
		s32 l,r;a.Next(l,r);frameOut++;
		CHECK(l==r,"sides differ");
		if(a.primed && a.fade==240) { unsigned d=frameOut-(unsigned)l/100;if(d!=delay) {delay=d;moved++;} }
		// full to silence only through the fade
		if(last>1000 && l==0 && frameIn*100u-(unsigned)last<40000 && a.underruns==0) jump=true;
		last=a.primed?s32((long long)l*1000/(frameIn*100+1)):l;
	}
}
int main()
{
	// how slow may the engine be at each reserve?
	const struct {unsigned reserve,us;} c[]={{144,480},{96,480},{64,430}};
	for(auto &k:c) for(int turn=0;turn<20;turn++)
	{
		a=Audio();t=frameIn=frameOut=seq=0;busy=false;a.reserve=k.reserve;worst=k.us;delay=moved=0;
		srand(turn);
		for(int i=0;i<80000;i++) step(); // 10 s
		CHECK(a.underruns==0 && a.dropped==0,"reserve %u, engine %u us: %u underruns",k.reserve,k.us,a.underruns);
		CHECK(moved==1 && delay>=k.reserve-6 && delay<=k.reserve+6,"reserve %u gives a delay of %u, moved %u times",k.reserve,delay,moved);
		if(!turn) printf("reserve %3u: delay %u samples, no dropouts with blocks of up to %u of %u us\n",k.reserve,delay,k.us,PI_BLOCK_US);
	}
	// changes while playing
	a=Audio();t=frameIn=frameOut=seq=0;busy=false;worst=300;
	const unsigned all[]={144,96,64};
	for(int i=0;i<4000;i++) step();
	jump=false;
	for(int n=0;n<3000;n++)
	{
		Store(a.reserve,all[rand()%3]);
		for(int i=rand()%400;i>0;i--) step();
	}
	Store(a.reserve,96);for(int i=0;i<2000;i++) step();
	CHECK(a.underruns==0 && a.dropped==0,"changes: %u underruns, %u dropped",a.underruns,a.dropped);
	CHECK(a.head-a.tail>=90 && a.head-a.tail<=102 && a.fade==240 && a.primed,"after changes: holds %u",a.head-a.tail);
	CHECK(!jump,"a change jumped to silence");
	// the engine stalls once: a dropout is counted, then the reserve is back to what was asked
	worst=30000;for(int i=0;i<200;i++) step();
	worst=300;for(int i=0;i<4000;i++) step();
	CHECK(a.underruns>0,"a stall must count");
	CHECK(a.primed && a.fade==240 && a.head-a.tail>=90 && a.head-a.tail<=102,"after a stall: holds %u",a.head-a.tail);
	printf(fails?"audio_test: FAILED\n":"audio_test: passed\n");
	return fails!=0;
}
