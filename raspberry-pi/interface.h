// The USB audio interface: what is plugged in, which input is the guitar and which outputs play.
// The choice is remembered for each interface in audio.cfg on the card: "vvvv:pppp input outputs
// reserve" per line: input from 1, outputs as a bit mask of pairs, the reserve in samples (144 if missing). Included by kernel.cpp. Core 0 only.
namespace Interface {
struct Seen {const void *device=nullptr;u16 vendor=0,product=0;char name[48]="";u8 *config=nullptr;unsigned length=0;bool audio=false,midi=false,fullSpeed=false;};
static Seen seen[6];
static u16 vendor=0,product=0;          // the one in use
static char name[48]="";
static const char *state="none";        // none, playing, driver-mode, unsupported
static unsigned ins=0,outs=0,inBits=0,outBits=0;
static unsigned input=0,pairs=1;        // read by the USB interrupt
static constexpr unsigned maxChannels=32;
static unsigned peaks[maxChannels];
struct Choice {u16 vendor,product;u8 input;u32 pairs;u8 reserve;};
static bool slow=false;                 // full speed USB: a packet is a whole millisecond
static Choice choices[16];
static unsigned count=0;
static const char file[]="SD:/audio.cfg";

static bool Interesting(const u8 *c,unsigned n,bool &audio,bool &midi)
{
	bool any=false;audio=midi=false;
	for(unsigned i=0;i+2<=n && c[i]>=2 && i+c[i]<=n;i+=c[i])
		if(c[i+1]==4 && c[i]>=9)
		{
			if(c[i+5]==1 && c[i+6]==2) any=audio=true;
			if(c[i+5]==1 && c[i+6]==3) any=midi=true;
			if(c[i+5]==0xFF) any=true;
		}
	return any;
}
static void Name(char *to,const char *vendor,const char *product)
{
	CString s;
	// Many products repeat the maker's name.
	if(*vendor && strncmp(vendor,product,strlen(vendor))) {s=vendor;s.Append(" ");}
	s.Append(product);
	// RME adds the serial number: "Babyface Pro (12345678)".
	const char *from=s;
	unsigned end=strlen(from);
	if(end && from[end-1]==')')
	{
		unsigned k=end-1;
		while(k && from[k-1]>='0' && from[k-1]<='9') k--;
		if(k>=2 && k<end-1 && from[k-1]=='(' && from[k-2]==' ') end=k-2;
	}
	unsigned i=0;
	for(;i<end && i<47;i++) to[i]=(from[i]<' ' || from[i]>126 || from[i]=='"' || from[i]=='\\' || from[i]=='%')?'?':from[i];
	to[i]=0;
}
static Choice *Find(u16 v,u16 p)
{
	for(unsigned i=0;i<count;i++) if(choices[i].vendor==v && choices[i].product==p) return &choices[i];
	return nullptr;
}
static bool Number(const char *&s,unsigned base,unsigned &n)
{
	unsigned digits=0;
	for(n=0;digits<10;s++,digits++)
	{
		unsigned d=*s>='0' && *s<='9'?*s-'0':*s>='a' && *s<='f'?*s-'a'+10:99;
		if(d>=base) break;
		n=n*base+d;
	}
	return digits>0;
}
static bool Parse(const char *&s,Choice &c)
{
	unsigned v,p,i,o;
	if(!Number(s,16,v) || *s++!=':' || !Number(s,16,p) || *s++!=' ' || !Number(s,10,i) || *s++!=' ' || !Number(s,10,o)) return false;
	if(v>0xFFFF || p>0xFFFF || i<1 || i>maxChannels) return false;
	unsigned r=144;
	if(*s==' ')
	{
		s++;
		if(!Number(s,10,r)) return false;
	}
	if(r!=144 && r!=96 && r!=64) return false;
	c={u16(v),u16(p),u8(i-1),o,u8(r)};
	return true;
}
static void Remember(const Choice &c)
{
	Choice *old=Find(c.vendor,c.product);
	if(!old)
	{
		if(count==16) {memmove(choices,choices+1,15*sizeof *choices);count=15;}
		old=&choices[count++];
	}
	*old=c;
}
static void Load()
{
	FIL f;
	UINT n=0;
	static char text[1025];
	if(!Remote::Mount() || f_open(&f,file,FA_READ)!=FR_OK) return;
	if(f_read(&f,text,1024,&n)!=FR_OK) n=0;
	f_close(&f);
	text[n]=0;
	for(const char *s=text;*s;)
	{
		Choice c;
		if(Parse(s,c)) Remember(c);
		while(*s && *s++!='\n') {}
	}
}
static bool Save()
{
	CString text;
	for(unsigned i=0;i<count;i++)
	{
		CString line;
		line.Format("%04x:%04x %u %u %u\n",choices[i].vendor,choices[i].product,choices[i].input+1u,choices[i].pairs,unsigned(choices[i].reserve));
		text.Append(line);
	}
	FIL f;
	UINT n=0;
	if(!Remote::Mount() || f_open(&f,"SD:/audio.new",FA_CREATE_ALWAYS|FA_WRITE)!=FR_OK) return false;
	bool ok=f_write(&f,(const char *)text,text.GetLength(),&n)==FR_OK && n==text.GetLength() && f_sync(&f)==FR_OK;
	if(f_close(&f)!=FR_OK || !ok) return false;
	FRESULT r=f_unlink(file);
	return (r==FR_OK || r==FR_NO_FILE) && f_rename("SD:/audio.new",file)==FR_OK;
}
static bool Fits(const Choice &c)
{
	return c.input<ins && c.pairs && (c.reserve==144 || !slow) && !(outs/2<32 && c.pairs>>(outs/2));
}
static void Apply()
{
	Choice *c=Find(vendor,product);
	bool ok=c && Fits(*c);
	::Store(input,ok?c->input:0);
	::Store(pairs,ok?c->pairs:1);
	::Store(audio.reserve,ok?c->reserve:144);
}
// From the app: one line as in the file, for the interface that is plugged in.
static bool Command(const u8 *data,unsigned size)
{
	char text[40];
	if(!size || size>=sizeof text) return false;
	memcpy(text,data,size);text[size]=0;
	const char *s=text;
	Choice c;
	if(!Parse(s,c) || *s || c.vendor!=vendor || c.product!=product || !ins || !Fits(c)) return false;
	Remember(c);
	Apply();
	return Save();
}
static void Using(const Seen &s,unsigned rx,unsigned tx,unsigned rxBits,unsigned txBits)
{
	vendor=s.vendor;product=s.product;strcpy(name,s.name);
	slow=s.fullSpeed;ins=rx;outs=tx;inBits=rxBits;outBits=txBits;
	for(auto &p:peaks) p=0;
	Apply();
	state="playing";
}
static void NotPlaying()
{
	ins=outs=0;vendor=product=0;name[0]=0;state="none";
	for(auto &s:seen) if(s.device)
	{
		// RME: class compliant mode is another product number, without a vendor interface.
		const char *now=s.audio?"unsupported":"driver-mode";
		if(!s.audio && (name[0] || s.midi)) continue; // a MIDI cable is no audio interface
		strcpy(name,s.name);vendor=s.vendor;product=s.product;state=now;
	}
}
static void Json(CString &reply)
{
	CString list;
	for(unsigned i=0;i<ins;i++)
	{
		CString n;
		n.Format(i?",%u":"%u",__atomic_exchange_n(&peaks[i],0,__ATOMIC_RELAXED));
		list.Append(n);
	}
	reply.Format("{\"state\":\"%s\",\"name\":\"%s\",\"id\":\"%04x:%04x\",\"ins\":%u,\"outs\":%u,\"inbits\":%u,\"outbits\":%u,"
		"\"input\":%u,\"pairs\":%u,\"reserve\":%u,\"slow\":%u,\"peaks\":[%s]}",state,name,vendor,product,ins,outs,inBits,outBits,
		input+1,pairs,audio.reserve,unsigned(slow),(const char *)list);
}
// Everything about the devices, to find out why one doesn't work.
static void Describe(CString &reply)
{
	for(auto &s:seen) if(s.device)
	{
		CString line;
		line.Format("%04x:%04x \"%s\" %s %u bytes\n",s.vendor,s.product,s.name,s.fullSpeed?"full speed":"high speed",s.length);
		reply.Append(line);
		static char hex[2*1024+1];
		const unsigned n=s.length<1024?s.length:1024;
		for(unsigned i=0;i<n;i++) {hex[2*i]="0123456789abcdef"[s.config[i]>>4];hex[2*i+1]="0123456789abcdef"[s.config[i]&15];}
		hex[2*n]=0;
		reply.Append(hex);reply.Append("\n");
	}
	if(!reply.GetLength()) reply="nothing plugged in\n";
}
}
// Called by Circle's USB driver for every device (usbdevice.cpp).
extern "C" void usb_device_found(const void *device,unsigned vendor,unsigned product,const char *maker,const char *name,
				 const void *config,unsigned length,int fullSpeed)
{
	bool audio,midi;
	if(!Interface::Interesting(static_cast<const u8 *>(config),length,audio,midi)) return;
	for(auto &s:Interface::seen) if(!s.device)
	{
		s.device=device;s.vendor=vendor;s.product=product;s.audio=audio;s.midi=midi;s.fullSpeed=fullSpeed;
		Interface::Name(s.name,maker,name);
		if(!s.name[0]) strcpy(s.name,"USB device without a name");
		s.config=new u8[length];s.length=length;
		memcpy(s.config,config,length);
		return;
	}
}
extern "C" void usb_device_gone(const void *device)
{
	for(auto &s:Interface::seen) if(s.device==device) {s.device=nullptr;delete [] s.config;s.config=nullptr;}
}
