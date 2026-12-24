// Included by kernel.cpp after the audio engine. Only core 0 handles requests.
#include <circle/bcmrandom.h>
#include <circle/bcmpropertytags.h>
#include <circle/synchronize.h>
#include <SDCard/emmc.h>
#include <fatfs/ff.h>
#include "vendor/monocypher-ed25519.h"
#include "owner.h"

namespace Remote {
constexpr unsigned limit=2*1024*1024;
constexpr char marker[]="OpenRigPi4:image:v1";
static CEMMCDevice *card;
static FATFS volume;
static bool mounted=false, busy=false, staged=false, trial=false;
static unsigned restart=0;
static char challenge[33];

static void Rotate()
{
	CBcmRandomNumberGenerator rng;
	for(unsigned i=0;i<32;i+=8){
		unsigned n=rng.GetNumber();
		for(unsigned j=0;j<8;j++,n>>=4) challenge[i+j]="0123456789abcdef"[n&15];
	}
}

static bool Mount()
{
    if(!card) return false;
	if(!mounted){
		if(!card->Initialize() || f_mount(&volume,"SD:",1)!=FR_OK){
			card=nullptr; // retry only after a fresh boot
			return false;
		}
		mounted=true;
	}
	return true;
}
static bool Save(const u8 *image,unsigned size)
{
	if(size<65536 || size>limit) return false;
	bool found=false;
	for(unsigned i=0;i+sizeof marker<=size;i++)
		if(image[i]==marker[0] && !memcmp(image+i,marker,sizeof marker)){found=true;break;}
	if(!found) return false;
	staged=false;
	if(!Mount())return false;
    FIL file;
	const char *target="SD:/rigtest.img";
	if(f_open(&file,target,FA_CREATE_ALWAYS|FA_WRITE)!=FR_OK) return false;
	UINT count=0;
	bool ok=f_write(&file,image,size,&count)==FR_OK && count==size && f_sync(&file)==FR_OK;
	if(f_close(&file)!=FR_OK || !ok) return false;
	if(f_open(&file,target,FA_READ)!=FR_OK) return false;
	static u8 scratch[16384];
	ok=f_size(&file)==size;
	for(unsigned pos=0;ok && pos<size;pos+=sizeof scratch){
		unsigned n=size-pos;
		if(n>sizeof scratch) n=sizeof scratch;
		ok=f_read(&file,scratch,n,&count)==FR_OK && count==n && !memcmp(scratch,image+pos,n);
	}
	staged=f_close(&file)==FR_OK && ok;
	return staged;
}

}
#include "evo.h"
namespace Remote {
static bool Apply(const u8 *packet,unsigned size,CString &reply)
{
	if(busy || restart || size<97 || size>limit+97 || memcmp(packet+64,challenge,32)) return false;
	if(crypto_ed25519_check(packet,ownerKey,packet+64,size-64)!=0) return false;
	Rotate();
	unsigned op=packet[96];
	if((op==15 || op==16) && size==97){
		busy=true;
		bool ok=Evo::Command(op,reply);
		busy=false;
		return ok;
	}
	if(op==12){
		busy=true;
		bool ok=Save(packet+97,size-97);
		busy=false;
		return ok;
	}
	if(op==13 || op==14){
		if(size!=97 || (op==13 && !staged) || (op==14 && !trial)) return false;
		if(op==13){
			// SET_REBOOT_FLAGS, bit 0 = one-shot tryboot. A set can return zero bytes.
			TPropertyTagSimple flags={{0x38064,4,4},1};
			CBcmPropertyTags tags;
			if(!tags.GetTags(&flags,sizeof flags) || !(flags.Tag.nValueLength & VALUE_LENGTH_RESPONSE)) return false;
		}
		restart=12; // allow HTTP response to drain before reboot
		return true;
	}
	if(size!=98 || op>11) return false;
	unsigned v=packet[97];
	if(op==0 ? (v<1 || v>4) : v>(op==1?16u:op==2?127u:1u)) return false;
	EnterCritical(FIQ_LEVEL);
	unsigned c=Load(control);
	if(op==0) c=Preset(c,v-1);
	else if(op==1) c=(c&~(31u<<12))|(v<<12);
	else if(op==2) c=(c&~(127u<<17))|(v<<17);
	else {
		unsigned bit=op==3?Bypass:1u<<(op-4);
		c=v?c|bit:c&~bit;
	}
	Store(control,c);
	LeaveCritical();
	return true;
}
}
