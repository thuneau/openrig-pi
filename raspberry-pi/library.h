// The SD card side of engine/pi_ir.h: the reverbs' files, ir/1.rir to ir/100.rir, and the task that loads
// them after the start and stores new ones. Included by kernel.cpp. Core 0 only.
#include "engine/pi_ir.h"

namespace Library {
static FIL file;
static int opened=0; // the file number `file` reads, negative while it writes
static const char fresh[]="SD:/ir/new.tmp";

static void Close () {if(opened) f_close(&file);opened=0;}
static const char *Name (int n) {static char name[24];CString s;s.Format("SD:/ir/%d.rir",n);strcpy(name,s);return name;}
static u32 Size (int n)
{
	FILINFO info;
	return f_stat(Name(n),&info)==FR_OK && info.fsize<=PI_IR_MAX?u32(info.fsize):0;
}
static int Read (int n,u32 at,void *to,u32 count)
{
	UINT got=0;
	if(opened!=n) {Close();if(f_open(&file,Name(n),FA_READ)!=FR_OK) return 0;opened=n;}
	const bool ok=(f_tell(&file)==at || f_lseek(&file,at)==FR_OK) && f_read(&file,to,count,&got)==FR_OK && got==count;
	if(!ok || at+count>=f_size(&file)) Close();
	return ok;
}
static int Write (int n,u32 at,const void *from,u32 count)
{
	UINT put=0;
	if(!at)
	{
		Close();
		f_mkdir("SD:/ir"); // it may be there already
		if(f_open(&file,fresh,FA_CREATE_ALWAYS|FA_WRITE)!=FR_OK) return 0;
		opened=-n;
	}
	if(opened!=-n) return 0;
	if(f_write(&file,from,count,&put)==FR_OK && put==count) return 1;
	Close();f_unlink(fresh);
	return 0;
}
static int Finish (int n)
{
	if(opened!=-n) return 0;
	const bool ok=f_sync(&file)==FR_OK;
	opened=0;
	if(f_close(&file)!=FR_OK || !ok) {f_unlink(fresh);return 0;}
	const FRESULT r=f_unlink(Name(n));
	return (r==FR_OK || r==FR_NO_FILE) && f_rename(fresh,Name(n))==FR_OK;
}
static int Drop (int n) {Close();return f_unlink(Name(n))==FR_OK;}
static void *Take (u32 bytes) {return new u8[bytes];} // the allocator aligns to 16 or more
static void Give (void *p) {delete [] static_cast<u8 *>(p);}

class Task final : public CTask
{
public:
	void Run () override
	{
		const pi_ir_io_t io={Size,Read,Write,Finish,Drop,Take,Give,Remote::Mount()};
		pi_ir_open(&io);
		for(;;) if(pi_ir_step()) CScheduler::Get()->Yield(); else CScheduler::Get()->MsSleep(20);
	}
};
}
