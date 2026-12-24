// Raw deflate (RFC 1951) into a buffer of known size. Returns the bytes written, or 0 when damaged.
#ifndef RIG_INFLATE_H
#define RIG_INFLATE_H
namespace Inflate {
struct Bits {
	const unsigned char *p,*end;
	unsigned hold=0,count=0;
	bool bad=false;
	unsigned Get (unsigned n)
	{
		while(count<n) {
			if(p==end) {bad=true;return 0;}
			hold|=unsigned(*p++)<<count;count+=8;
		}
		unsigned v=hold&((1u<<n)-1);
		hold>>=n;count-=n;
		return v;
	}
};
struct Code { // canonical Huffman code: how many symbols of each length, then the symbols in order
	unsigned short count[16],symbol[288];
	bool Set (const unsigned char *length,unsigned n)
	{
		for(auto &c:count) c=0;
		for(unsigned i=0;i<n;i++) count[length[i]]++;
		int left=1;
		for(unsigned l=1;l<16;l++) {left=left*2-count[l];if(left<0) return false;}
		unsigned short at[16];
		at[1]=0;
		for(unsigned l=1;l<15;l++) at[l+1]=at[l]+count[l];
		for(unsigned i=0;i<n;i++) if(length[i]) symbol[at[length[i]]++]=i;
		return true;
	}
	int Read (Bits &b) const
	{
		int code=0,first=0,index=0;
		for(unsigned l=1;l<16;l++) {
			code|=b.Get(1);
			if(b.bad) return -1;
			int c=count[l];
			if(code-c<first) return symbol[index+code-first];
			index+=c;first=(first+c)<<1;code<<=1;
		}
		return -1;
	}
};
inline unsigned Run (const unsigned char *in,unsigned inSize,unsigned char *out,unsigned outSize)
{
	static const unsigned short lbase[]={3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
	static const unsigned char lextra[]={0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
	static const unsigned short dbase[]={1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
	static const unsigned char dextra[]={0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
	static const unsigned char order[]={16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
	Bits b;b.p=in;b.end=in+inSize;
	unsigned n=0;
	Code lit,dist;
	for(bool last=false;!last;)
	{
		last=b.Get(1);
		unsigned type=b.Get(2);
		if(b.bad || type==3) return 0;
		if(type==0)
		{
			b.hold=b.count=0;
			if(b.end-b.p<4) return 0;
			unsigned len=b.p[0]|b.p[1]<<8;
			b.p+=4;
			if(len>unsigned(b.end-b.p) || len>outSize-n) return 0;
			while(len--) out[n++]=*b.p++;
			continue;
		}
		unsigned char length[320];
		if(type==1)
		{
			for(unsigned i=0;i<288;i++) length[i]=i<144?8:i<256?9:i<280?7:8;
			lit.Set(length,288);
			for(unsigned i=0;i<30;i++) length[i]=5;
			dist.Set(length,30);
		}
		else
		{
			unsigned nl=b.Get(5)+257,nd=b.Get(5)+1,nc=b.Get(4)+4;
			if(b.bad || nl>286 || nd>30) return 0;
			for(unsigned i=0;i<19;i++) length[order[i]]=i<nc?b.Get(3):0;
			if(b.bad || !lit.Set(length,19)) return 0;
			for(unsigned i=0;i<nl+nd;)
			{
				int s=lit.Read(b);
				if(s<0) return 0;
				if(s<16) {length[i++]=s;continue;}
				unsigned char v=0;
				if(s==16) {if(!i) return 0;v=length[i-1];}
				unsigned r=s==16?3+b.Get(2):s==17?3+b.Get(3):11+b.Get(7);
				if(b.bad || i+r>nl+nd) return 0;
				while(r--) length[i++]=v;
			}
			if(!dist.Set(length+nl,nd) || !lit.Set(length,nl)) return 0;
		}
		for(;;)
		{
			int s=lit.Read(b);
			if(s<0) return 0;
			if(s==256) break;
			if(s<256) {if(n==outSize) return 0;out[n++]=s;continue;}
			s-=257;
			if(s>=29) return 0;
			unsigned len=lbase[s]+b.Get(lextra[s]);
			int d=dist.Read(b);
			if(d<0 || d>=30) return 0;
			unsigned back=dbase[d]+b.Get(dextra[d]);
			if(b.bad || back>n || len>outSize-n) return 0;
			while(len--) {out[n]=out[n-back];n++;}
		}
	}
	return n;
}
}
#endif
