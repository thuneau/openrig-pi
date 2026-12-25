// Host test: which setting of a USB audio interface is used, and the sample conversion.
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <vector>
#include "../../pcm.h"
#include "usbaudioselect.h"
typedef std::vector<unsigned char> D;
static int fails;
#define CHECK(c) do{ if(!(c)) {fails++;printf("FAIL line %d: %s\n",__LINE__,#c);} }while(0)
static void add(D &d,std::initializer_list<int> l) {for(int x:l) d.push_back((unsigned char)x);}
static void start(D &d) {add(d,{9,2,0,0,3,1,0,128,250, 9,4,0,0,0,1,1,32,0});}
static void idle(D &d,int i,int proto) {add(d,{9,4,i,0,0,1,2,proto,0});}
static void v2(D &d,int i,int alt,bool in,int ch,int bytes,int bits,int size,int interval,bool feedback=true,int pcm=1)
{
	bool fb=!in && feedback;
	add(d,{9,4,i,alt,fb?2:1,1,2,32,0, 16,0x24,1,2,0,1,pcm,0,0,0,ch,3,0,0,0,0, 6,0x24,2,1,bytes,bits,
		7,5,in?0x82:1,5,size&255,size>>8,interval, 8,0x25,1,0,0,0,0,0});
	if(fb) add(d,{7,5,0x81,0x11,4,0,4});
}
static void v1(D &d,int i,int alt,bool in,int ch,int bytes,int bits,int size,std::initializer_list<int> rates,bool range=false)
{
	add(d,{9,4,i,alt,1,1,2,0,0, 7,0x24,1,1,1,1,0});
	add(d,{int(8+3*rates.size()),0x24,2,1,ch,bytes,bits,range?0:int(rates.size())});
	for(int r:rates) add(d,{r&255,(r>>8)&255,r>>16});
	add(d,{9,5,in?0x82:2,in?5:9,size&255,size>>8,1,0,0, 7,0x25,1,1,0,0,0});
}
static USBAudioSelect::TFormat best(D &d,int i,bool fs) {d[2]=d.size()&255;d[3]=d.size()>>8;return USBAudioSelect::Best(d.data(),d.size(),i,fs);}
int main()
{
	{ // four channels in four-byte slots, one setting (like the EVO 4)
		D d;start(d);idle(d,1,32);v2(d,1,1,false,4,4,24,112,1);idle(d,2,32);v2(d,2,1,true,4,4,24,112,1);
		auto o=best(d,1,false),i=best(d,2,false);
		CHECK(o.nScore && !o.bInput && o.nAlternate==1 && o.nChannels==4 && o.nBytes==4 && o.nBits==24);
		CHECK(i.nScore && i.bInput && i.nChannels==4);
		CHECK(!best(d,0,false).nScore && !best(d,7,false).nScore);
	}
	{ // twelve channels in three bytes, and a two-channel setting for tablets first (like a Babyface Pro)
		D d;start(d);idle(d,1,32);v2(d,1,1,false,2,3,24,150,1);v2(d,1,2,false,12,3,24,252,1);
		auto o=best(d,1,false);
		CHECK(o.nAlternate==2 && o.nChannels==12 && o.nBytes==3 && o.nBits==24);
	}
	{ // 24 bit wins over 16 bit and over DSD, in any order; no feedback endpoint
		D d;start(d);idle(d,1,32);v2(d,1,1,false,2,4,32,200,1,false,0);v2(d,1,2,false,2,3,24,200,1,false);v2(d,1,3,false,4,2,16,200,1,false);
		CHECK(best(d,1,false).nAlternate==2);
	}
	{ // class 1, full speed: the setting must have 48 kHz and room for it
		D d;start(d);idle(d,1,0);v1(d,1,1,true,2,3,24,300,{44100});v1(d,1,2,true,2,2,16,200,{44100,48000});v1(d,1,3,true,2,3,24,200,{44100,48000});
		auto i=best(d,1,true);
		CHECK(i.nAlternate==2 && i.nBytes==2 && i.bInput);
		D e;start(e);idle(e,1,0);v1(e,1,1,true,1,2,16,100,{8000,96000},true);
		CHECK(best(e,1,true).nChannels==1); // a mono input in a range
		D m;start(m);idle(m,1,0);v1(m,1,1,false,1,2,16,100,{48000});
		CHECK(!best(m,1,true).nScore); // mono output: no
	}
	{ // damaged descriptors must not hang or read outside
		D d;start(d);idle(d,1,32);v2(d,1,1,false,12,3,24,252,1);idle(d,2,0);v1(d,2,1,true,2,3,24,300,{44100,48000});best(d,1,false);
		srand(1);
		for(int n=0;n<300000;n++) {
			size_t len=1+rand()%d.size();
			unsigned char *p=(unsigned char *)malloc(len);
			memcpy(p,d.data(),len);
			for(int k=rand()%4;k>0;k--) p[rand()%len]=rand();
			for(int i=0;i<4;i++) USBAudioSelect::Best(p,len,i,n&1);
			free(p);
		}
	}
	const int32_t v[]={0,1,-1,8388607,-8388608,123456,-654321};
	for(int bytes=2;bytes<=4;bytes++)
	{
		alignas(4) unsigned char b[7*4+1];
		memset(b,0xAA,sizeof b);
		for(int i=0;i<7;i++) Pcm::Put(b,i,bytes,v[i]);
		CHECK(b[7*bytes]==0xAA);
		for(int i=0;i<7;i++) {int32_t e=Pcm::Get(b,i,bytes)-v[i];CHECK(bytes==2?(e>=-255 && e<=255):e==0);}
	}
	CHECK(Pcm::Out(0,1,5,6)==5 && Pcm::Out(1,1,5,6)==6 && !Pcm::Out(2,1,5,6) && Pcm::Out(3,3,5,6)==6 && Pcm::Out(2,2,5,6)==5 && !Pcm::Out(0,2,5,6));
	printf(fails?"usb_test: %d FAILED\n":"usb_test: passed\n",fails);
	return fails!=0;
}
