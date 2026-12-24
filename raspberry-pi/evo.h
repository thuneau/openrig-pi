// EVO 4 only. UAC2 CUR on interface 0. No phantom power or mute writes.
#include <circle/usb/usbaudiostreaming.h>
#include <circle/usb/usbhostcontroller.h>
#include <circle/usb/usbdevice.h>
namespace Evo {
struct Field {u16 index,value,length; int low,high;};
constexpr Field fields[]={
	{0x0b00,0x201,2,-8*256,50*256},{0x0b00,0x202,2,-8*256,50*256},
	{0x3800,0,4,0,127},
	{0x0a00,0x201,2,-96*256,0},{0x0a00,0x202,2,-96*256,0}
};
struct Profile {
	u32 magic,revision,sequence;
	int values[5];
	u8 digest[32];
};
static_assert(sizeof(Profile)==64);
static CUSBAudioStreamingDevice *dev;
static unsigned revision;
static Profile saved={};
static const char *state="none";
static const char *files[]={"SD:/evo0.bin","SD:/evo1.bin"};

static bool Transfer(unsigned i,int &value,bool write)
{
	const auto &f=fields[i];
	alignas(64) u32 v=write ? (u32)value : 0;
	int n=dev->GetHost()->ControlMessage(dev->GetEndpoint0(),write?0x21:0xa1,1,
		f.value,f.index,&v,f.length);
	if(write)return n>=0;
	if(n!=f.length)return false;
	value=f.length==2?(s16)v:(int)v;
	return true;
}
static unsigned Read(Profile &p)
{
	unsigned mask=0;
	if(dev) for(unsigned i=0;i<5;i++)
		if(Transfer(i,p.values[i],false)) mask|=1u<<i;
	return mask;
}
static bool Valid(const Profile &p)
{
	if(p.magic!=0x314f5645 || p.revision!=revision || !p.sequence)return false;
	for(unsigned i=0;i<5;i++)
		if(p.values[i]<fields[i].low || p.values[i]>fields[i].high)return false;
	u8 hash[32];
	crypto_blake2b(hash,32,(const u8*)&p,32);
	return !memcmp(hash,p.digest,32);
}
static bool LoadFile(unsigned slot,Profile &p)
{
	FIL file;UINT n=0;
	if(f_open(&file,files[slot],FA_READ)!=FR_OK)return false;
	bool ok=f_size(&file)==sizeof p && f_read(&file,&p,sizeof p,&n)==FR_OK && n==sizeof p;
	return f_close(&file)==FR_OK && ok && Valid(p);
}
static bool Capture(Profile p)
{
	p.magic=0x314f5645;p.revision=revision;p.sequence=saved.sequence+1;
	crypto_blake2b(p.digest,32,(const u8*)&p,32);
	if(!Valid(p) || !Remote::Mount())return false;
	if(saved.sequence && !memcmp(saved.values,p.values,sizeof p.values))return true;
	unsigned slot=p.sequence&1;
	FIL file;UINT n=0;
	if(f_open(&file,files[slot],FA_WRITE|FA_CREATE_ALWAYS)!=FR_OK)return false;
	bool ok=f_write(&file,&p,sizeof p,&n)==FR_OK && n==sizeof p && f_sync(&file)==FR_OK;
	Profile check;
	if(f_close(&file)!=FR_OK || !ok || !LoadFile(slot,check) || memcmp(&check,&p,sizeof p))return false;
	saved=p;state="saved";
	return true;
}
static void Init(CDeviceNameService &devices)
{
	auto stream=static_cast<CUSBAudioStreamingDevice*>(devices.GetDevice("uaudio1-1",FALSE));
	if(!stream)return;
	auto desc=stream->GetDevice()->GetDeviceDescriptor();
	if(!desc || desc->idVendor!=0x2708 || desc->idProduct!=6)return;
	dev=stream;revision=desc->bcdDevice;
	if(!Remote::Mount()){state="no-card";return;}
	for(unsigned i=0;i<2;i++){
		Profile p;
		if(LoadFile(i,p) && p.sequence>saved.sequence)saved=p;
	}
	if(!saved.sequence)return;
	Profile before={};
	state="read-error";
	if(Read(before)!=31)return;
	state="restore-error";
	// Lower outputs first if needed. Raise them only after gain and blend are set.
		const unsigned order[]={3,4,0,1,2,3,4};
	for(unsigned step=0;step<7;step++){
		unsigned i=order[step];
		if(i>=3 && saved.values[i]>before.values[i] && step<2)continue;

		if(before.values[i]==saved.values[i])continue;
		int check=0;
		if(!Transfer(i,saved.values[i],true) || !Transfer(i,check,false) || check!=saved.values[i])return;
		before.values[i]=check;
	}
	Profile after={};
	if(Read(after)==31 && !memcmp(after.values,saved.values,sizeof after.values))state="restored";
}
static bool Command(unsigned op,CString &reply)
{
	Profile p={};
	unsigned mask=Read(p);
	if(op==16 && (mask!=31 || !Capture(p)))return false;
	reply.Format("{\"ok\":true,\"mask\":%u,\"gain256\":[%d,%d],\"blend\":%d,"
		"\"out256\":[%d,%d],\"profile\":\"%s\",\"sequence\":%u}",
		mask,p.values[0],p.values[1],p.values[2],p.values[3],p.values[4],state,saved.sequence);
	return true;
}
}
