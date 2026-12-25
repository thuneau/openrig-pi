// The SD card side of engine/pi_store.h: two files and the task that brings them up to date.
// Included by kernel.cpp. Core 0 only.
#include "engine/pi_store.h"

namespace Card {
static FIL files[2];
static const char *state="not kept: no card";
static bool open=false,busy=false;

static int Read (int f,u32 at,void *to,u32 n)
{
	UINT got=0;
	return f_lseek(&files[f],at)==FR_OK && f_read(&files[f],to,n,&got)==FR_OK && got==n;
}
static int Write (int f,u32 at,const void *from,u32 n)
{
	UINT put=0;
	return f_lseek(&files[f],at)==FR_OK && f_write(&files[f],from,n,&put)==FR_OK && put==n;
}
static int Sync (int f) {return f_sync(&files[f])==FR_OK;}

// Full size from the start: saving can then never run out of card.
static bool Prepare (int f,const char *name)
{
	if(f_open(&files[f],name,FA_OPEN_ALWAYS|FA_READ|FA_WRITE)!=FR_OK) return false;
	if(f_size(&files[f])>=PI_STORE_FILE) return true;
	static const u8 blank[512]={}; // what the card held here before must not look like a state
	if(f_lseek(&files[f],PI_STORE_FILE)==FR_OK && f_size(&files[f])==PI_STORE_FILE
	   && Write(f,0,blank,sizeof blank) && Sync(f)) return true;
	f_close(&files[f]);f_unlink(name);
	return false;
}

// Before the engine starts. Without a card, or room on it, everything works but nothing is kept.
static void Open ()
{
	static const char *names[]={"SD:/store0.bin","SD:/store1.bin"},*bad[]={"SD:/store0.bad","SD:/store1.bad"};
	static const pi_store_io_t io={Read,Write,Sync};
	if(!Remote::Mount()) return;
	auto raw=reinterpret_cast<uintptr>(new u8[PI_STORE_BYTES+64]);
	void *memory=reinterpret_cast<void *>((raw+63)&~uintptr(63));
	memset(memory,0,PI_STORE_BYTES);
	for(unsigned again=0;again<2;again++)
	{
		if(!Prepare(0,names[0])) {state="not kept: no room on the card";return;}
		if(!Prepare(1,names[1])) {f_close(&files[0]);state="not kept: no room on the card";return;}
		pi_store_attach(memory);
		int r=pi_store_open(&io);
		if(r>=0) {open=true;state=r?"loaded from the card":"nothing saved yet";return;}
		// Neither file is usable. Set them aside, not overwritten, and start afresh.
		for(unsigned f=0;f<2;f++) {f_close(&files[f]);f_unlink(bad[f]);f_rename(names[f],bad[f]);}
	}
	pi_store_attach(nullptr);
	state="not kept: card error";
}

class Task final : public CTask
{
public:
	void Run () override
	{
		unsigned saves=0;
		while(open)
		{
			int r=pi_store_step();
			busy=r>0;
			if(r<0) {state="NOT KEPT: CARD ERROR";open=false;break;}
			if(pi_store_saves()!=saves) {saves=pi_store_saves();state="saved on the card";}
			else if(r) state="saving...";
			if(r) CScheduler::Get()->Yield(); else CScheduler::Get()->MsSleep(50);
		}
	}
};
}
