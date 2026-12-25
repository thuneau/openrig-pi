// USB audio samples to and from the engine's signed 24-bit samples. No Circle types: tested on the
// host (engine/test/usb_test.cpp). Four-byte samples arrive as numbers already (Circle unpacks them).
#ifndef RIG_PCM_H
#define RIG_PCM_H
#include <stdint.h>
namespace Pcm {
static inline int32_t Get(const void *p,unsigned i,unsigned bytes)
{
	if(bytes==4) return static_cast<const int32_t *>(p)[i];
	if(bytes==2) return static_cast<const int16_t *>(p)[i]*256;
	const uint8_t *b=static_cast<const uint8_t *>(p)+3*i;
	return static_cast<int32_t>(uint32_t(b[0])<<8 | uint32_t(b[1])<<16 | uint32_t(b[2])<<24)>>8;
}
static inline void Put(void *p,unsigned i,unsigned bytes,int32_t v)
{
	if(bytes==4) {static_cast<int32_t *>(p)[i]=v;return;}
	if(bytes==2)
	{
		v=(v+128)>>8;
		static_cast<int16_t *>(p)[i]=static_cast<int16_t>(v>32767?32767:v);
		return;
	}
	uint8_t *b=static_cast<uint8_t *>(p)+3*i;
	b[0]=uint8_t(v);b[1]=uint8_t(v>>8);b[2]=uint8_t(v>>16);
}
// What goes to output channel `ch`: outputs are pairs, bit 0 of `pairs` is 1 and 2.
static inline int32_t Out(unsigned ch,uint32_t pairs,int32_t left,int32_t right)
{
	return (pairs>>(ch/2))&1 ? (ch&1?right:left) : 0;
}
}
#endif
