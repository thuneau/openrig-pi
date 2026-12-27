// The Pi side of engine/pi_fx.h: effects' files, fx/1.rfx to fx/50.rfx on the SD card, memory that may hold code, and
// the task that loads them after the start. Included by kernel.cpp. Core 0 only.
#include "engine/pi_fx.h"

namespace Effects {
constexpr uintptr page=0x10000; // Circle's page size
static struct {u8 *raw;uintptr at,size;} taken[PI_FX_COUNT+4];
static unsigned prepared=0; // ms, for /status.json
static char why[48]=""; // the last command was refused because...
static const char tryingFile[]="SD:/fx/trying.bin",fresh[]="SD:/fx/new.tmp";

// Memory is made so that no code runs in it (Circle's translationtable64.cpp). For an effect's pages that changes.
static void Executable (uintptr from,uintptr size,bool on)
{
	u64 table;
	asm volatile("mrs %0, ttbr0_el1" : "=r"(table));
	const u64 *level2=reinterpret_cast<const u64 *>(table & 0xFFFFFFFFF000ULL);
	for(uintptr a=from;a<from+size;a+=page)
	{
		u64 *level3=reinterpret_cast<u64 *>(level2[a>>29] & 0xFFFFFFFF0000ULL);
		u64 &entry=level3[(a>>16)&8191];
		if(on) entry&=~(1ULL<<53); else entry|=1ULL<<53; // PXN
		asm volatile("dc cvac, %0" :: "r"(&entry));
	}
	asm volatile("dsb ish\n tlbi vmalle1is\n dsb ish\n isb" ::: "memory");
}
static void Ready (void *memory,u32 bytes)
{
	const uintptr from=reinterpret_cast<uintptr>(memory);
	for(uintptr a=from;a<from+bytes;a+=64) asm volatile("dc cvau, %0" :: "r"(a));
	asm volatile("dsb ish");
	for(uintptr a=from;a<from+bytes;a+=64) asm volatile("ic ivau, %0" :: "r"(a));
	asm volatile("dsb ish\n isb");
	Executable(from,(bytes+page-1)&~(page-1),true);
}
static void *Take (u32 bytes)
{
	const uintptr size=(bytes+page-1)&~(page-1);
	for(auto &t:taken) if(!t.raw)
	{
		t.raw=new u8[size+page];
		if(!t.raw) return nullptr;
		t.at=(reinterpret_cast<uintptr>(t.raw)+page-1)&~(page-1);
		t.size=size;
		return reinterpret_cast<void *>(t.at);
	}
	return nullptr;
}
static void Give (void *memory)
{
	for(auto &t:taken) if(t.raw && t.at==reinterpret_cast<uintptr>(memory))
	{
		Executable(t.at,t.size,false);
		delete [] t.raw;
		t.raw=nullptr;
		return;
	}
}
// The first new file after a start makes FatFs look for free room all over the card, which can take seconds on a big
// one, and nothing else runs on this core meanwhile. So it does that now, and the folders are there.
static void Prepare ()
{
	FIL file;
	UINT put;
	const unsigned t=CTimer::GetClockTicks();
	f_mkdir("SD:/ir");f_mkdir("SD:/fx"); // they may be there already
	if(f_open(&file,"SD:/fx/start.tmp",FA_CREATE_ALWAYS|FA_WRITE)==FR_OK)
	{
		f_write(&file,"x",1,&put);
		f_close(&file);
		f_unlink("SD:/fx/start.tmp");
	}
	prepared=(CTimer::GetClockTicks()-t)/1000;
}
static const char *Name (int n) {static char name[24];CString s;s.Format("SD:/fx/%d.rfx",n);strcpy(name,s);return name;}
static u32 Size (int n)
{
	FILINFO info;
	return f_stat(Name(n),&info)==FR_OK?u32(info.fsize):0;
}
static bool Get (const char *name,void *to,UINT most,UINT &got)
{
	FIL file;
	got=0;
	if(f_open(&file,name,FA_READ)!=FR_OK) return false;
	const bool ok=f_read(&file,to,most,&got)==FR_OK;
	f_close(&file);
	return ok;
}
static bool Put (const char *name,const void *from,UINT bytes)
{
	FIL file;
	UINT put=0;
	f_mkdir("SD:/fx"); // it may be there already
	if(f_open(&file,fresh,FA_CREATE_ALWAYS|FA_WRITE)!=FR_OK) return false;
	bool ok=f_write(&file,from,bytes,&put)==FR_OK && put==bytes && f_sync(&file)==FR_OK;
	ok=f_close(&file)==FR_OK && ok;
	if(!ok) {f_unlink(fresh);return false;}
	const FRESULT r=f_unlink(name);
	return (r==FR_OK || r==FR_NO_FILE) && f_rename(fresh,name)==FR_OK;
}
static int Read (int n,void *to,u32 bytes) {UINT got;return Get(Name(n),to,bytes,got) && got==bytes;}
static int Mark (const u8 *files,unsigned n)
{
	if(n) return Put(tryingFile,files,n);
	f_unlink(tryingFile);
	return 1;
}
static int Marked (u8 *files,unsigned most) {UINT got;return Get(tryingFile,files,most,got)?int(got):0;}
// The sound has stopped and only a restart brings it back. The effect stays out then.
static void Hung (int n)
{
	CLogger::Get()->Write("effects",LogError,"effect %d hangs",n);
	Remote::Again();
}
static u32 Seconds () {return CTimer::Get()->GetUptime();}

// From a paired app (remote.h): number and file = install, number alone = try it again; or remove.
static bool No (const char *reason) {strncpy(why,reason,sizeof why-1);return false;}
static bool Command (const u8 *data,unsigned size,bool remove)
{
	why[0]=0;
	if(size<1 || data[0]<1 || data[0]>PI_FX_COUNT) return No("no such number");
	const int n=data[0];
	const bool card=Remote::Mount();
	if(remove)
	{
		if(size!=1) return false;
		if(card && Size(n) && f_unlink(Name(n))!=FR_OK) return No("the card didn't let go of it");
		return pi_fx_put(n,nullptr,0);
	}
	if(size==1) return pi_fx_again(n);
	u8 *file=new u8[size]; // the packet's file doesn't start at an even address
	if(!file) return No("no memory");
	memcpy(file,data+1,size-1);
	const char *wrong=pi_fx_wrong(file,size-1);
	bool ok=!wrong;
	if(wrong) No(wrong);
	else if(card && !Put(Name(n),file,size-1)) ok=No("the card didn't take it");
	else if(!pi_fx_put(n,file,size-1)) ok=No("it isn't built right");
	delete [] file;
	if(ok) pi_fx_again(n);
	return ok;
}

class Task final : public CTask
{
public:
	void Run () override
	{
		const pi_fx_io_t io={Size,Read,Take,Give,Ready,Mark,Marked,Seconds,Hung,Remote::Mount()};
		if(io.keeps) Prepare();
		pi_fx_open(&io);
		for(;;) CScheduler::Get()->MsSleep(pi_fx_step()?1:20);
	}
};
}
