// Takes the place of Circle's addon/wlan/p9chan.cpp (build.sh): the WiFi chip's own program comes
// out of the kernel image instead of files on the SD card.
#include <circle/util.h>
#include <assert.h>
#include "p9chan.h"
#include "p9error.h"
#include "rig_inflate.h"

extern const u8 rig_wifi_firmware[];
static const struct {const char *name;unsigned at,packed,size,crc;} files[]={
#include "rig_firmware.h"
};
static u8 *current;
static unsigned currentSize;

Chan *namec (const char *name, unsigned, unsigned, unsigned)
{
	for(auto &f:files)
	{
		if(strcmp(name,f.name)) continue;
		u8 *data=new u8[f.size];
		unsigned crc=~0u,n=Inflate::Run(rig_wifi_firmware+f.at,f.packed,data,f.size);
		for(unsigned i=0;i<n;i++) {
			crc^=data[i];
			for(unsigned k=0;k<8;k++) crc=(crc>>1)^(0xEDB88320u&(0u-(crc&1u)));
		}
		if(n!=f.size || ~crc!=f.crc) {delete [] data;break;}
		assert(!current); // the driver opens one at a time
		current=data;currentSize=n;
		Chan *c=new Chan;
		c->type=0;c->open=1;c->offset=0;
		return c;
	}
	error(Enonexist);
	return 0;
}
void cclose (Chan *c)
{
	if(!c) return;
	delete [] current;current=0;currentSize=0;
	delete c;
}
static int readchan (Chan *, void *buf, size_t len, ulong offset)
{
	if(offset>=currentSize) return 0;
	unsigned n=currentSize-offset;
	if(n>len) n=len;
	memcpy(buf,current+offset,n);
	return n;
}
static struct device_t devchan={readchan};
struct device_t *devtab[1]={&devchan};
void p9chan_init (const char *) {}
