// Feeds a decaying tone to the DSP core through the same ring the USB callbacks use, sends every
// command, and reports on the log. Speed is not checked: an emulator says nothing about that.
static TShutdownMode SelfTest (CLogger *log,CScheduler *scheduler)
{
	unsigned h=0,t=0,write=0,read=0,seed=1,fails=0;
	float amp=0.f,phase=0.f;
	auto play=[&](unsigned blocks,bool sound)->unsigned
	{
		unsigned peak=0;
		for(unsigned b=0;b<blocks;b++)
		{
			for(unsigned i=0;i<48;i++,h++)
			{
				if(h%12000==0) amp=0.3f;
				amp*=0.9998f;phase+=0.02f;if(phase>1.f)phase-=2.f;
				audio.slots[write/48].in[write%48]=sound?(s32)(phase*amp*8388607.f):0;
				write=(write+1)%768;
			}
			Store(audio.head,h);
			asm volatile("dsb ishst\nsev" ::: "memory");
			unsigned spins=0;
			while(Load(audio.done)-t<48) if(++spins>400000000u) {log->Write("selftest",LogError,"DSP core stopped");return ~0u;}
			for(unsigned i=0;i<48;i++,t++)
			{
				for(unsigned c=0;c<2;c++) Peak(peak,audio.slots[read/48].out[2*(read%48)+c]);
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
