// Included by kernel.cpp after the audio engine. Only core 0 handles requests.
#include <circle/bcmrandom.h>
#include <circle/bcmpropertytags.h>
#include <circle/synchronize.h>
#include <SDCard/emmc.h>
#include <fatfs/ff.h>
#include "vendor/monocypher-ed25519.h"
#if !defined RIG_PUBLIC && __has_include("owner.h")
#include "owner.h" // your own public key, for rig.cjs
#else
static const unsigned char ownerKey[32]={0}; // nobody's: apps pair with the code on the screen
#endif

namespace Remote {
constexpr unsigned limit=2*1024*1024;
constexpr char marker[]="OpenRigPi4:image:v1";
static CEMMCDevice *card;
static FATFS volume;
static bool mounted=false, busy=false, staged=false, trial=false, uploaded=false;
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
	uploaded=true;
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

// WiFi settings (wpa_supplicant's format, made on the owner's computer); nothing = forget them.
// Read at the next start.
static bool SaveWiFi(const u8 *text,unsigned size)
{
	const char *target="SD:/wifi.cfg";
	if(size>1024 || !Mount()) return false;
	if(!size)
	{
		FRESULT r=f_unlink(target);
		return r==FR_OK || r==FR_NO_FILE;
	}
	FIL file;
	UINT count=0;
	if(f_open(&file,"SD:/wifi.new",FA_CREATE_ALWAYS|FA_WRITE)!=FR_OK) return false;
	bool ok=f_write(&file,text,size,&count)==FR_OK && count==size && f_sync(&file)==FR_OK;
	if(f_close(&file)!=FR_OK || !ok) return false;
	FRESULT r=f_unlink(target);
	return (r==FR_OK || r==FR_NO_FILE) && f_rename("SD:/wifi.new",target)==FR_OK;
}
static bool Same(const char *a,const char *b)
{
	static u8 x[16384],y[16384];
	FIL f,g;
	if(f_open(&f,a,FA_READ)!=FR_OK) return false;
	if(f_open(&g,b,FA_READ)!=FR_OK) {f_close(&f);return false;}
	bool ok=f_size(&f)==f_size(&g) && f_size(&f)>=65536;
	for(UINT n=1,m=0;ok && n;)
		ok=f_read(&f,x,sizeof x,&n)==FR_OK && f_read(&g,y,sizeof y,&m)==FR_OK && n==m && !memcmp(x,y,n);
	f_close(&f);f_close(&g);
	return ok;
}
// Makes the trial that is running the installed version. The one before stays on the card as
// kernel8-old.img. The new file is complete and compared before the names change.
static bool Keep()
{
	const char *from="SD:/rigtest.img",*fresh="SD:/kernel8-new.img",*base="SD:/kernel8-rpi4.img",*old="SD:/kernel8-old.img";
	if(!trial || uploaded || !Mount()) return false; // after an upload rigtest.img isn't what runs
	if(Same(from,base)) return true; // already: leave the older version where it is
	static u8 b[16384];
	FIL f,g;
	if(f_open(&f,from,FA_READ)!=FR_OK) return false;
	if(f_open(&g,fresh,FA_CREATE_ALWAYS|FA_WRITE)!=FR_OK) {f_close(&f);return false;}
	bool ok=true;
	for(UINT n=1,m=0;ok && n;)
		ok=f_read(&f,b,sizeof b,&n)==FR_OK && f_write(&g,b,n,&m)==FR_OK && n==m;
	ok=f_sync(&g)==FR_OK && ok;
	f_close(&f);
	ok=f_close(&g)==FR_OK && ok;
	if(!ok || !Same(from,fresh)) {f_unlink(fresh);return false;}
	FRESULT r=f_unlink(old);
	if((r!=FR_OK && r!=FR_NO_FILE) || f_rename(base,old)!=FR_OK) return false;
	if(f_rename(fresh,base)!=FR_OK) {f_rename(old,base);return false;}
	return Same(from,base);
}

}
#include "evo.h"
namespace Interface {static bool Command(const u8 *data,unsigned size);}
namespace Effects {static bool Command(const u8 *data,unsigned size,bool remove);}
namespace Remote {
// Who may command this Pi: the key it was built with, if any, and up to four paired apps, whose
// public keys are in owners.key on the card. An app pairs by naming the code on the Pi's screen.
static u8 owners[4][32];
static unsigned ownerCount=0;
static char code[7]="";
static unsigned codeUntil=0;
static const char ownersFile[]="SD:/owners.key";

static void LoadOwners()
{
	FIL file;
	UINT n=0;
	if(!Mount() || f_open(&file,ownersFile,FA_READ)!=FR_OK) return;
	if(f_read(&file,owners,sizeof owners,&n)==FR_OK) ownerCount=n/32;
	f_close(&file);
}
static bool SaveOwners()
{
	FIL file;
	UINT n=0;
	if(!Mount() || f_open(&file,ownersFile,FA_CREATE_ALWAYS|FA_WRITE)!=FR_OK) return false;
	bool ok=f_write(&file,owners,ownerCount*32,&n)==FR_OK && n==ownerCount*32;
	return f_close(&file)==FR_OK && ok;
}
// The code to show on the screen now, or nothing.
static const char *Code()
{
	if(code[0] && CTimer::Get()->GetUptime()>=codeUntil) code[0]=0;
	return code;
}
static void NewCode()
{
	if(Code()[0]) return; // asking again doesn't change the one on the screen
	CBcmRandomNumberGenerator rng;
	for(unsigned i=0;i<6;i++) {
		unsigned n;
		do n=rng.GetNumber()&15; while(n>9);
		code[i]='0'+n;
	}
	code[6]=0;
	codeUntil=CTimer::Get()->GetUptime()+120;
}
// signature, nonce, 20, the app's public key. The signature covers the code too, which isn't sent.
// One try per code.
static bool Pair(const u8 *packet)
{
	if(!Code()[0]) return false;
	u8 signedText[32+1+32+6];
	memcpy(signedText,packet+64,65);
	memcpy(signedText+65,code,6);
	code[0]=0;
	const u8 *key=packet+97;
	if(crypto_ed25519_check(packet,key,signedText,sizeof signedText)!=0) return false;
	for(unsigned i=0;i<ownerCount;i++) if(!memcmp(owners[i],key,32)) return true;
	if(ownerCount==4) {memmove(owners[0],owners[1],3*32);ownerCount=3;} // the oldest makes room
	memcpy(owners[ownerCount++],key,32);
	if(SaveOwners()) return true;
	ownerCount--;
	return false;
}
static bool FromOwner(const u8 *packet,unsigned size)
{
	u8 any=0;
	for(u8 b:ownerKey) any|=b;
	if(any && crypto_ed25519_check(packet,ownerKey,packet+64,size-64)==0) return true;
	for(unsigned i=0;i<ownerCount;i++) if(crypto_ed25519_check(packet,owners[i],packet+64,size-64)==0) return true;
	return false;
}
// Start again as now: a trial stays a trial.
static bool Again()
{
	if(trial){
		// SET_REBOOT_FLAGS, bit 0 = one-shot tryboot. A set can return zero bytes.
		TPropertyTagSimple flags={{0x38064,4,4},1};
		CBcmPropertyTags tags;
		if(!tags.GetTags(&flags,sizeof flags) || !(flags.Tag.nValueLength & VALUE_LENGTH_RESPONSE)) return false;
	}
	restart=12;
	return true;
}
static bool Apply(const u8 *packet,unsigned size,CString &reply)
{
	if(busy || restart || size<97 || size>limit+97 || memcmp(packet+64,challenge,32)) return false;
	if(packet[96]==20 && size==129) {Rotate();return Pair(packet);}
	if(!FromOwner(packet,size)) return false;
	Rotate();
	unsigned op=packet[96];
	if(op==21) return size==97; // "am I paired?"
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
	if(op==17){
		busy=true;
		bool ok=SaveWiFi(packet+97,size-97);
		busy=false;
		return ok;
	}
	if(op==22){ // guitar input and outputs of the USB interface
		busy=true;
		bool ok=Interface::Command(packet+97,size-97);
		busy=false;
		return ok;
	}
	if(op==24 || op==25){ // a loaded effect: real code, so only from here (effects.h)
		busy=true;
		bool ok=Effects::Command(packet+97,size-97,op==25);
		busy=false;
		return ok;
	}
	if(op==23 && size==98){ // cores for the captures; also restarts the numbers
		if(packet[97]!=1 && packet[97]!=2) return false;
		Cores(packet[97]);
		return true;
	}
	if(op==18 && size==97){
		busy=true;
		bool ok=Keep();
		busy=false;
		return ok;
	}
	if(op==13 || op==14 || op==19){
		// 19 = start again as now: a trial stays a trial.
		if(size!=97 || (op==13 && !staged) || (op==14 && !trial) || (op==19 && trial && uploaded)) return false;
		if(op==13 || (op==19 && trial)){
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
	if(!Post(op,v)) return false;
	return true;
}
}
