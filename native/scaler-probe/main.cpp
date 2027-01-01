// ScalerProbe v0.9.94 — isolate band-filter bypass from R reference.
#include <coreinit/screen.h>
#include <avm/tv.h>
#include <coreinit/foreground.h>
#include <coreinit/time.h>
#include <coreinit/thread.h>
#include <coreinit/dynload.h>
#include <coreinit/memorymap.h>
#include <coreinit/memory.h>
#include <proc_ui/procui.h>
#include <vpad/input.h>
#include <whb/sdcard.h>
#include <malloc.h>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <unistd.h>
#include <initializer_list>

static uint32_t save_callback(void*) { OSSavesDone_ReadyToRelease(); return 0; }
static unsigned page=13;
static unsigned patternPage=4; // matched full-width chroma chart
static unsigned rgb10Packing=0; // 0=stock, 18..29=code calibration candidates, 30=sweep
static unsigned rgb10SelectedLayout=18; // calibration row 1: previous sharp layout 8
static bool rgb10Raw8=false;
static int tvGridShift=0; // source raster translation, both axes; no timing/stride writes
static unsigned crcPairPattern=0;
// Legacy experimental MMIO controls disabled. One dedicated guarded TV chroma trial below.
static constexpr bool readOnly=true;
static const char* pageNames[]={"SCALER LAB","MAGENTA/GREEN","RED/GREEN","COLOUR TEST SIGNAL","CBC MONOCHROME","RGB/CMY RESOLUTION","CHROMA EDGE ALIGNMENT","CHROMA CHECKERBOARD","PIXEL IMPULSE","RGB GRADIENTS","MATCHED LUMA / PHASE","EDGE LAB - A CAPTURE / HOME EXIT","V ULTRA MATH - A REPORT / MINUS PAGE","QR COLOUR LAB - LEFT/RIGHT PROFILE / X APPLY / B STOCK"};
static void drawMathReference(decltype(SCREEN_TV) screen,unsigned w,unsigned h);
// The original OSScreen path uses a 1280x720 TV source and 854x480 DRC.
// TV pixel tests therefore require 720p output (not an upscaled 1080p signal).
static constexpr uint32_t chartGrey(unsigned v){return v*0x01010100u|255u;}
static constexpr uint32_t chartMagenta=0xFF00FFFFu,chartGreen=0x006600FFu;
// OSScreen API colour words (RGBA), not an assumption about digital wire packing.
static constexpr uint32_t packingRGB[]={0x000000FFu,0xFFFFFFFFu,0xFF0000FFu,0x00FF00FFu,
    0x0000FFFFu,0x00FFFFFFu,0xFF00FFFFu,0xFFFF00FFu};
static uint32_t packingPixel(unsigned x,unsigned y,unsigned w,unsigned h){
    const unsigned yy=y-72,hh=h-72;
    const unsigned col=x*8/w,row=yy*6/hh;
    const unsigned x0=(col*w+7)/8,x1=((col+1)*w+7)/8;
    const unsigned y0=(row*hh+5)/6,y1=((row+1)*hh+5)/6;
    const unsigned cw=x1-x0,ch=y1-y0,lx=x-x0,ly=yy-y0;
    const uint32_t colour=packingRGB[col];
    // Neutral dividers preserve geometry and help identify column boundaries.
    if(lx<2 || lx+2>=cw || ly<2 || ly+2>=ch)return chartGrey(41);
    if(row==0)return colour; // Solid, opaque
    if(row==1)return colour&0xFFFFFF00u; // Same colour, alpha zero
    if(row==2 || row==3){
        // Three widely spaced 1px impulses, each with the same absolute parity.
        // Row 3 even phase, row 4 odd phase. Reference block in each cell.
        if(ly<ch/5)return colour;
        const unsigned parity=row-2;
        for(unsigned i=1;i<=3;i++){
            const unsigned p=((x0+cw*i/4)&~1u)|parity;
            if(x==p)return colour;
        }
        return chartGrey(73);
    }
    if(row==4){
        // Upper half even pixels coloured, lower half odd pixels coloured.
        const unsigned phase=ly<ch/2?0u:1u;
        return (x&1u)==phase?colour:chartGrey(0);
    }
    // Component amplitude ramp. Alpha stays FF, RGB channels ramp independently.
    const unsigned v=lx*255/(cw-1);
    return (((colour>>24)&255u)*v/255u<<24) |
           (((colour>>16)&255u)*v/255u<<16) |
           (((colour>>8)&255u)*v/255u<<8) | 255u;
}
// Full-width intended reference. Each band has eight colour columns, solid
// upper section, then even-colour/odd-black and odd-colour/even-black rows.
static uint32_t pairTarget(unsigned x,unsigned y,unsigned w,unsigned h){
    const unsigned yy=y-72,hh=h-72;
    const unsigned col=x*8/w,row=yy*6/hh;
    const unsigned x0=(col*w+7)/8,x1=((col+1)*w+7)/8;
    const unsigned y0=(row*hh+5)/6,y1=((row+1)*hh+5)/6;
    const unsigned ly=yy-y0,ch=y1-y0;
    if(x<x0+2 || x+2>=x1 || ly<2 || ly+2>=ch)return chartGrey(41);
    if(ly<ch/2)return packingRGB[col];
    const unsigned phase=ly<ch*3/4?0u:1u;
    return (x&1u)==phase?packingRGB[col]:chartGrey(0);
}
static uint32_t pair565(uint32_t rgba,bool bgr=false){
    unsigned r=(rgba>>24)&255u,g=(rgba>>16)&255u,b=(rgba>>8)&255u;
    if(bgr){const unsigned t=r;r=b;b=t;}
    return ((r>>3)<<11)|((g>>2)<<5)|(b>>3);
}
static uint32_t pairSwap16(uint32_t v){return ((v&255u)<<8)|((v>>8)&255u);}
static unsigned pairClamp(int v){return v<0?0u:v>255?255u:unsigned(v);}
struct PairYuv {unsigned y,u,v;};
static PairYuv pairYuv(uint32_t rgba){
    const int r=int((rgba>>24)&255u),g=int((rgba>>16)&255u),b=int((rgba>>8)&255u);
    return {pairClamp((47*r+157*g+16*b+128)/256+16),
        pairClamp((-26*r-87*g+113*b+32768+128)/256),
        pairClamp((113*r-102*g-11*b+32768+128)/256)};
}
// Test only: two 16-bit candidates in each OSScreen RGBA input word.
// These are format hypotheses, not a claim about the hardware's bit layout.
static uint32_t pairedProbeWord(unsigned x,unsigned y,unsigned w,unsigned h){
    if(x>=w/2)return ((x/16)&1u)?0xFFFFFFFFu:0x00000000u;
    const unsigned row=(y-72)*6/(h-72);
    const uint32_t a=pairTarget(x*2,y,w,h),b=pairTarget(x*2+1,y,w,h);
    if(row<4){
        uint32_t p=pair565(a,row==3),q=pair565(b,row==3);
        if(row==1){const uint32_t t=p;p=q;q=t;}
        if(row==2){p=pairSwap16(p);q=pairSwap16(q);}
        return (p<<16)|q;
    }
    const PairYuv p=pairYuv(a),q=pairYuv(b);
    const unsigned u=(p.u+q.u+1)/2,v=(p.v+q.v+1)/2;
    return row==4?(p.y<<24)|(u<<16)|(q.y<<8)|v:(u<<24)|(p.y<<16)|(v<<8)|q.y;
}
static uint32_t chartPixel(unsigned x,unsigned y,unsigned w,unsigned h){
    const unsigned yy=y-72,hh=h-72;
    const uint32_t bars[]={0xFFFFFFFFu,0xFFFF00FFu,0x00FFFFFFu,0x00FF00FFu,0xFF00FFFFu,0xFF0000FFu,0x0000FFFFu,0x000000FFu};
    if(patternPage==9){
        // Fixed G; vary only R/B of one absolute horizontal phase.
        const bool changed=(crcPairPattern==1u && !(x&1u)) || (crcPairPattern==2u && (x&1u));
        return changed?0xC080C0FFu:0x408040FFu;
    }
    if(patternPage==8){
        // Twelve identical reference rows: eight neutral levels plus four intermediate colours.
        static constexpr unsigned greys[]={0,16,32,64,128,192,235,255};
        static constexpr uint32_t mids[]={0x804020FFu,0x208040FFu,0x402080FFu,0x80C040FFu};
        const unsigned col=x*12/w,row=yy*12/hh;
        const unsigned x0=(col*w+11)/12,x1=((col+1)*w+11)/12;
        const unsigned y0=(row*hh+11)/12,y1=((row+1)*hh+11)/12;
        if(x<x0+2||x+2>=x1||yy<y0+2||yy+2>=y1)return chartGrey(0);
        return col<8?chartGrey(greys[col]):mids[col-8];
    }
    if(patternPage==7){
        // Sixteen rows of identical intended colours: eight layouts, then eight RGB inversions.
        // GamePad remains the stock colour reference.
        const unsigned col=x*10/w,row=yy*16/hh;
        const unsigned x0=(col*w+9)/10,x1=((col+1)*w+9)/10;
        const unsigned y0=(row*hh+15)/16,y1=((row+1)*hh+15)/16;
        if(x<x0+2||x+2>=x1||yy<y0+2||yy+2>=y1)return chartGrey(41);
        return col<8?packingRGB[col]:chartGrey(col==8?73:29);
    }
    if(patternPage==6)return pairTarget(x,y,w,h);
    if(patternPage==5)return packingPixel(x,y,w,h);
    if(patternPage==0){
        unsigned band=yy*6/hh,v=x*255/(w-1);
        return band==0?bars[x*8/w]:band==1?chartGrey(v):band==2?(v<<24|255u):band==3?(v<<16|255u):band==4?(v<<8|255u):chartGrey((x*16/w)*17);
    }
    if(patternPage==1){
        // Columns: 1/2/4 source pixels. Rows: vertical/horizontal/checker.
        const unsigned col=x*3/w,row=yy*3/hh,step=1u<<col;
        const unsigned x0=(col*w+2)/3,y0=(row*hh+2)/3;
        const unsigned x1=((col+1)*w+2)/3,y1=((row+1)*hh+2)/3;
        const unsigned lx=x-x0,ly=yy-y0,cw=x1-x0,ch=y1-y0;
        if(lx<2||ly<2||lx+2>=cw||ly+2>=ch)return chartGrey(29);
        const bool mono=ly>=ch*3/4;
        const unsigned cy=mono?ly-ch*3/4:ly;
        const unsigned bit=(row==0?lx/step:row==1?cy/step:lx/step+cy/step)&1;
        return mono?(bit?chartGrey(255):chartGrey(0)):(bit?chartGreen:chartMagenta);
    }
    if(patternPage==2){
        static constexpr unsigned levels[2][16]={{0,1,2,3,4,6,8,10,12,15,16,17,18,20,24,32},{223,231,235,236,237,239,241,243,245,247,249,250,251,253,254,255}};
        const unsigned row=yy*3/hh;
        return chartGrey(row<2?levels[row][x*16/w]:x*255/(w-1));
    }
    if(patternPage==4){
        // Columns 1/2/4 px; rows V magenta, V green, H magenta, H green.
        // Each cell contains two isolated impulses with explicitly forced
        // absolute raster parity, on the same matched-luma gray background.
        const unsigned col=x*3/w,row=yy*4/hh,step=1u<<col;
        const unsigned x0=(col*w+2)/3,x1=((col+1)*w+2)/3;
        const unsigned y0=72+(row*hh+3)/4,y1=72+((row+1)*hh+3)/4;
        const unsigned cw=x1-x0,ch=y1-y0;
        if(x<x0+3||x+3>=x1||y<y0+3||y+3>=y1)return chartGrey(29);
        const bool horizontal=row>=2;
        const unsigned base=horizontal?y0:x0,extent=horizontal?ch:cw,along=horizontal?y:x;
        const unsigned even=(base+extent/4)&~1u;
        const unsigned odd=((base+3*extent/4)&~1u)|1u;
        if((along>=even && along<even+step)||(along>=odd && along<odd+step))
            return (row&1u)?chartGreen:chartMagenta;
        return chartGrey(73);
    }
    // Single-pixel colour impulses on near-matched Rec.709 luma gray.
    const unsigned col=x*2/w,row=yy*2/hh;
    const unsigned x0=(col*w+1)/2,y0=(row*hh+1)/2;
    const unsigned cw=((col+1)*w+1)/2-x0,ch=((row+1)*hh+1)/2-y0;
    const unsigned lx=x-x0,ly=yy-y0;
    if(lx<2||ly<2||lx+2>=cw||ly+2>=ch)return chartGrey(29);
    const unsigned along=row?ly:lx,extent=row?ch:cw;
    for(unsigned i=0;i<3;i++){
        const unsigned start=(i+1)*extent/4;
        if(along>=start && along<start+(1u<<i))return col?chartGreen:chartMagenta;
    }
    return chartGrey(73);
}
// 32 bits per full RGB pixel, no horizontal prepacking. Test both byte orders
// because OSScreen API words and Latte's raw graphics format may differ.
static uint32_t packRGB10(uint32_t rgba,unsigned layout);
static uint32_t swapTrialWord(uint32_t p){return ((p&0xFFu)<<24)|((p&0xFF00u)<<8)|((p>>8)&0xFF00u)|(p>>24);}
static uint32_t calibrationCode(unsigned v,unsigned variant){
    const uint32_t q=v*1023u/255u;
    switch(variant){
    case 2: case 7: return v<<2; // left-aligned 8 bits
    case 3: case 8: return v; // right-aligned 8 bits
    case 4: case 9: {uint32_t r=0;for(unsigned i=0;i<10;i++)r=(r<<1)|((q>>i)&1u);return r;}
    case 5: return ((q<<2)|(q>>8))&1023u;
    case 6: return ((q>>2)|(q<<8))&1023u;
    default: return q;
    }
}
static uint32_t packCalibration(uint32_t rgba,unsigned variant){
    if(variant==10)return rgba;
    if(variant==11)return swapTrialWord(rgba);
    const uint32_t r=calibrationCode((rgba>>24)&255u,variant),g=calibrationCode((rgba>>16)&255u,variant),b=calibrationCode((rgba>>8)&255u,variant);
    const bool layout4=variant==1 || (variant>=7 && variant<=9);
    return swapTrialWord(layout4?(0xC0000000u|(b<<20)|(g<<10)|r):((b<<22)|(g<<12)|(r<<2)|3u));
}
static uint32_t packRGB10(uint32_t rgba,unsigned layout){
    if(layout>=18u && layout<=29u)return packCalibration(rgba,layout-18u);
    if(layout>8u && layout<=16u){rgba^=0xFFFFFF00u;layout-=8u;}
    const uint32_t maxCode=rgb10Raw8?255u:1023u;
    const uint32_t r=((rgba>>24)&255u)*maxCode/255u,g=((rgba>>16)&255u)*maxCode/255u,b=((rgba>>8)&255u)*maxCode/255u;
    const unsigned group=(layout-1u)/2u;
    const uint32_t hi=(group&1u)?b:r,lo=(group&1u)?r:b;
    const uint32_t p=group<2u?(0xC0000000u|(hi<<20)|(g<<10)|lo):((hi<<22)|(g<<12)|(lo<<2)|3u);
    if((layout&1u)==0u)return ((p&0xFFu)<<24)|((p&0xFF00u)<<8)|((p>>8)&0xFF00u)|(p>>24);
    return p;
}
static void draw(const char* msg) {
 for(auto screen:{SCREEN_TV,SCREEN_DRC}) {
  const unsigned w=screen==SCREEN_TV?1280:854,h=screen==SCREEN_TV?720:480;
  OSScreenClearBufferEx(screen,0x242424FFu);
  for(unsigned y=72;y<h;y++)for(unsigned x=0;x<w;x++){
    const int shift=screen==SCREEN_TV?tvGridShift:0;
    const int sx=int(x)-shift,sy=int(y)-shift;
    const bool inside=sx>=0 && sx<int(w) && sy>=72 && sy<int(h);
    uint32_t rgba=!inside?chartGrey(29):patternPage==6 && screen==SCREEN_TV?pairedProbeWord(unsigned(sx),unsigned(sy),w,h):chartPixel(unsigned(sx),unsigned(sy),w,h);
    if(screen==SCREEN_TV && rgb10Packing)rgba=packRGB10(rgba,rgb10Packing==30u?18u+(y-72)*12/(h-72):rgb10Packing==17u?1u+(y-72)*16/(h-72):rgb10Packing);
    OSScreenPutPixelEx(screen,x,y,rgba);
  }
  const char* labels[]={"STANDARD RGB BARS","CHROMA 1/2/4 PX VERT/HORZ/CHECK","RGB RANGE: BLACK / WHITE / RAMP","EDGE IMPULSES 1/2/4 PX","PHASE 1/2/4: V M/G, H M/G","PACK: K W R G B C M Y","PAIR: K W R G B C M Y","RGB10 LAYOUTS: K W R G B C M Y GRAY DARK","CODE CAL: 0 16 32 64 128 192 235 255 | MID RGB","DCP PAIR FINGERPRINT"};
  char line[96];snprintf(line,sizeof(line),"%s %uX%u | %s",screen==SCREEN_TV?"TV":"DRC",w,h,labels[patternPage]);
  OSScreenPutFontEx(screen,1,0,line);
  OSScreenPutFontEx(screen,1,1,msg);
  OSScreenPutFontEx(screen,1,2,patternPage==8?"12 rows: choose neutral smooth ramp + correct last 4 colours":patternPage==7?"ROWS 1-8: layouts / 9-16: inverted | K W R G B C M Y gray dark":patternPage==6?"ROWS: 565 / SWAP / BYTE / BGR / YUYV / UYVY":patternPage==5?"ROWS: SOLID / A0 / EVEN / ODD / ALT / RAMP":"R reference | ZR R+band bypass | ZL mode0 | Y trace | B restore");
  OSScreenFlipBuffersEx(screen);
 }
}
static bool journal(FILE* f) { return fflush(f)==0 && fsync(fileno(f))==0; }
static bool chromaProbe(FILE* f) {
    const uintptr_t offsets[] = {0x613Cu,0x6140u,0x65B8u,0x65BCu,0x65C8u,0x65DCu};
    for (unsigned bank=0; bank<2; ++bank) {
        for (auto offset : offsets) {
            uintptr_t addr=0xFC200000u+bank*0x800u+offset;
            fprintf(f,"CHROMA BEFORE bank=%u addr=%08lX\n",bank,(unsigned long)addr);
            if (!journal(f)) return false;
            asm volatile("sync" ::: "memory");
            uint32_t value=*reinterpret_cast<volatile const uint32_t*>(addr);
            asm volatile("eieio" ::: "memory");
            fprintf(f,"CHROMA AFTER bank=%u addr=%08lX raw=%08lX\n",bank,(unsigned long)addr,(unsigned long)value);
            if(offset==0x613Cu) fprintf(f,"CHROMA mode=%u\n",(unsigned)(value&3u));
            if (!journal(f)) return false;
        }
    }
    fprintf(f,"CHROMA COMPLETE\n");
    return journal(f);
}
static bool probe(FILE* f) {
    const struct { const char* name; uintptr_t addr; } regs[] = {
        {"VIEWPORT",0xFC206580u},{"ENABLE",0xFC206590u},
        {"TAPS",0xFC206594u},{"AUTO",0xFC2065A4u},
        {"H_FILTER",0xFC2065B0u},{"V_FILTER",0xFC2065C0u}
    };
    for (const auto& r : regs) {
        char msg[96];
        snprintf(msg,sizeof(msg),"Reading %s %08lX",r.name,(unsigned long)r.addr);
        draw(msg);
        fprintf(f,"BEFORE %s %08lX\n",r.name,(unsigned long)r.addr);
        if (!journal(f)) return false;
        asm volatile("sync" ::: "memory");
        uint32_t value=*reinterpret_cast<volatile const uint32_t*>(r.addr);
        asm volatile("eieio" ::: "memory");
        fprintf(f,"AFTER %s %08lX\n",r.name,(unsigned long)value);
        if (!journal(f)) return false;
    }
    fprintf(f,"COMPLETE\n");
    return journal(f);
}
static constexpr uintptr_t H=0xFC2065B0u, V=0xFC2065C0u;
static uint32_t oldH=0, oldV=0;
static bool active=false;
static bool coeffActive=false;
static constexpr uintptr_t CI=0xFC206578u, CD=0xFC20657Cu;
static uint32_t savedIndex=0;
static uint32_t original[2][9][2]{};
static OSTime deadline=0;
static constexpr uintptr_t EN=0xFC206590u,TAP=0xFC206594u;
static bool expanded=false, backed=false;
static unsigned nPairs=0;
static uint32_t expandedStock[4][9][4]{};
static uint32_t expandedMode=0;
static unsigned countPairs(unsigned b) { return b==3?2:nPairs; }
static uint32_t rd(uintptr_t a) {
    asm volatile("sync" ::: "memory");
    uint32_t v=*reinterpret_cast<volatile const uint32_t*>(a);
    asm volatile("eieio" ::: "memory");
    return v;
}
static void wr(uintptr_t a,uint32_t v) {
    if(readOnly) return;
    *reinterpret_cast<volatile uint32_t*>(a)=v;
    asm volatile("eieio; sync" ::: "memory");
}
static bool readWord(uint32_t idx,uint32_t& value) {
    wr(CI,idx); if(rd(CI)!=idx) return false;
    value=rd(CD); return true;
}
// Read all selector candidates, including aliases; never write coefficient data.
static bool snapshot(uint32_t (&out)[4][9][4],uint32_t (&next)[4][9][4]) {
    for(unsigned b=0;b<4;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++) {
        if(!readWord((b<<16)|(p<<8)|k,out[b][p][k])) return false;
        next[b][p][k]=rd(CI);
    }
    return true;
}
static bool putField(uint32_t idx,uint32_t value,uint32_t strobe) {
    wr(CI,idx); if(rd(CI)!=idx) return false;
    wr(CD,(value&0x3fff3fffu)|strobe);
    return true;
}
static uint32_t baseline[4][9][4]{}, baselineNext[4][9][4]{};
static uint32_t baselineIndex=0;
static bool trialActive=false;
static OSTime trialEnd=0;
// Read-only candidate register window; names/encoding not yet established.
static void geometry(FILE* f,const char* stage) {
    for(uint32_t index=0x1960;index<=0x1976;index++) {
        uintptr_t addr=0xFC200000u+index*4u;
        fprintf(f,"GEOMETRY %s %04lX %08lX\n",stage,(unsigned long)index,(unsigned long)rd(addr));
    }
    journal(f);
}
// Candidate AVIVO LUT control addresses; no indexed data-port reads or writes.
// Only LUT interface selectors may be written. Never write LUT RAM or calibration controls.
// Read-only candidate transform snapshot. No selector or coefficient writes.
static bool matrixCapture(FILE* f) {
    constexpr uintptr_t base=0xFC200000u;
    const unsigned regs[]={0x184F,0x1850,0x1880,0x1881,0x1882,0x1883,0x1884,0x1885,0x1886,0x1887,0x1888,0x1889,0x188A,0x188B,0x188C,0x18E0,0x18E1,0x18E2,0x18E3,0x18E4,0x18E5,0x18E6,0x18E7,0x18E8,0x18E9,0x18EA,0x18EB,0x18EC};
    constexpr unsigned count=sizeof(regs)/sizeof(regs[0]);
    uint32_t values[2][2][count]{};
    unsigned mismatches=0;
    fprintf(f,"MATRIX CAPTURE BEGIN READ_ONLY 1\n");
    if(!journal(f)) return false;
    for(unsigned pass=0;pass<2;pass++) for(unsigned bank=0;bank<2;bank++) for(unsigned i=0;i<count;i++) {
        unsigned reg=regs[i]+bank*0x200;
        uintptr_t addr=base+4*reg;
        fprintf(f,"MATRIX BEFORE BANK %u PASS %u REG %04X ADDR %08lX\n",bank,pass,reg,(unsigned long)addr);
        if(!journal(f)) return false;
        values[pass][bank][i]=rd(addr);
        fprintf(f,"MATRIX AFTER BANK %u PASS %u REG %04X RAW %08lX\n",bank,pass,reg,(unsigned long)values[pass][bank][i]);
        if(!journal(f)) return false;
    }
    for(unsigned bank=0;bank<2;bank++) for(unsigned i=0;i<count;i++) {
        bool same=values[0][bank][i]==values[1][bank][i];
        if(!same) mismatches++;
        fprintf(f,"MATRIX COMPARE BANK %u REG %04X FIRST %08lX SECOND %08lX SAME %u\n",bank,regs[i]+bank*0x200,(unsigned long)values[0][bank][i],(unsigned long)values[1][bank][i],unsigned(same));
    }
    fprintf(f,"MATRIX CAPTURE END READS %u MISMATCHES %u WRITES 0\n",4*count,mismatches);
    return journal(f) && mismatches==0;
}

static bool colourCapture(FILE* f) {
    constexpr uintptr_t base=0xFC200000u;
    const unsigned regs[]={0x1920,0x1921,0x1922,0x1926};
    uint32_t saved[4]{}, table[2][2][256]{};
    for(unsigned j=0;j<4;j++) saved[j]=rd(base+4*regs[j]);
    if(saved[0]>1 || saved[1]>1 || saved[2]>255 || saved[3]>1) return false;
    auto select=[&](unsigned reg,uint32_t v) {
        if(reg!=0x1920 && reg!=0x1921 && reg!=0x1922 && reg!=0x1926) return false;
        *reinterpret_cast<volatile uint32_t*>(base+4*reg)=v;
        asm volatile("eieio; sync" ::: "memory");
        return rd(base+4*reg)==v;
    };
    fprintf(f,"LUT SELECTOR SNAPSHOT %08lX %08lX %08lX %08lX\n",(unsigned long)saved[0],(unsigned long)saved[1],(unsigned long)saved[2],(unsigned long)saved[3]);
    if(!journal(f)) return false;
    bool ok=true;
    for(unsigned bank=0;bank<2 && ok;bank++) {
        fprintf(f,"LUT READ BEGIN BANK %u\n",bank);
        if(!journal(f)){ok=false;break;}
        ok=select(0x1920,bank)&&select(0x1926,bank)&&select(0x1921,0);
        for(unsigned pass=0;pass<2 && ok;pass++) {
            ok=select(0x1922,0);
            for(unsigned i=0;i<256 && ok;i++) table[bank][pass][i]=rd(base+4*0x1925);
            fprintf(f,"LUT STREAM BANK %u PASS %u END_INDEX %08lX\n",bank,pass,(unsigned long)rd(base+4*0x1922));
        }
        if(ok) {
            ok=select(0x1921,1)&&select(0x1922,0);
            for(unsigned i=0;i<384 && ok;i++) {
                uint32_t v=rd(base+4*0x1924);
                fprintf(f,"LUT PWL BANK %u ACCESS %u RAW %08lX INDEX %08lX\n",bank,i,(unsigned long)v,(unsigned long)rd(base+4*0x1922));
            }
        }
    }
    bool restored=true;
    for(unsigned j=0;j<4;j++) if(!select(regs[j],saved[j])) restored=false;
    for(unsigned j=0;j<4;j++) if(rd(base+4*regs[j])!=saved[j]) restored=false;
    fprintf(f,"LUT SELECTORS RESTORED %u READ_OK %u\n",unsigned(restored),unsigned(ok));
    if(ok) for(unsigned bank=0;bank<2;bank++) {
        unsigned mismatch=0, nonzero=0, distinct=0;
        for(unsigned i=0;i<256;i++) {
            uint32_t v=table[bank][0][i];
            if(v!=table[bank][1][i]) mismatch++;
            if(v) nonzero++;
            if(i && v!=table[bank][0][i-1]) distinct++;
            fprintf(f,"LUT STOCK %u %u %08lX %08lX\n",bank,i,(unsigned long)v,(unsigned long)table[bank][1][i]);
        }
        fprintf(f,"LUT BANK %u MISMATCH %u NONZERO %u TRANSITIONS %u\n",bank,mismatch,nonzero,distinct);
        if(mismatch || !distinct) ok=false;
    }
    return journal(f)&&ok&&restored;
}

// GamePad-only chroma-zero trial; preserve stock luma and offsets.
static constexpr unsigned monoSlots[]={1,2,3,9,10,11};
static constexpr uint32_t monoStock[]={1,0x7020,0x80009A20,0x8000F5C0,0x02000000,0x2EA0,0x9CC0,0xFE0,0x86898000,0x8000E640,0x8000A9A0,0x7020,0x02000000};
static uint32_t monoTarget[13]{};
static bool monoActive=false,monoFault=false;
static OSTime monoEnd=0;
static uintptr_t monoAddr(unsigned i){return 0xFC200000u+4*(0x1AE0+i);}
static void monoWrite(unsigned i,uint32_t v){
    for(unsigned slot:monoSlots) if(i==slot) {
        *reinterpret_cast<volatile uint32_t*>(monoAddr(i))=v;
        asm volatile("eieio; sync" ::: "memory");
        return;
    }
}
static bool monoVerify(FILE* f,bool candidate){
    bool ok=true;
    for(unsigned i=0;i<13;i++){
        uint32_t want=monoStock[i];
        if(candidate) want=monoTarget[i];
        uint32_t got=rd(monoAddr(i));
        fprintf(f,"MONO VERIFY REG %04X WANT %08lX GOT %08lX\n",0x1AE0+i,(unsigned long)want,(unsigned long)got);
        ok=(want==got)&&ok;
    }
    return journal(f)&&ok;
}
static bool monoRestore(FILE* f){
    if(!monoActive) return !monoFault;
    for(unsigned slot:monoSlots) monoWrite(slot,monoStock[slot]);
    bool ok=monoVerify(f,false);
    monoActive=false; monoFault=!ok;
    fprintf(f,"MONO RESTORE VERIFIED %u\n",unsigned(ok));journal(f);
    return ok;
}
static const char* monoTest(FILE* f,unsigned percent){
    if(monoActive||monoFault) return "Mono refused";
    if(rd(0xFC206940u)!=1 || !monoVerify(f,false)||!monoVerify(f,false)) return "Mono stock guard refused";
    if(percent!=0 && percent!=65 && percent!=130 && percent!=175) return "Invalid saturation";
    for(unsigned i=0;i<13;i++) monoTarget[i]=monoStock[i];
    for(unsigned slot:monoSlots) {
        uint32_t raw=monoStock[slot];
        // Candidate sign-magnitude format, preserve sign and quantize to stock 32-unit granularity.
        uint32_t mag=raw&0x7fffffffu;
        uint32_t scaled=((mag/32*percent+50)/100)*32;
        if(scaled>0x1ffffu) return "Chroma range refused";
        monoTarget[slot]=scaled?((raw&0x80000000u)|scaled):0;
    }
    fprintf(f,"MONO BEGIN DRC ONLY 10 SECOND TRIAL SATURATION %u\n",percent);
    if(!journal(f)) return "Journal failed";
    monoActive=true;
    monoEnd=OSGetTime()+OSMillisecondsToTicks(10000);
    for(unsigned slot:monoSlots) monoWrite(slot,monoTarget[slot]);
    if(!monoVerify(f,true)) return monoRestore(f)?"Mono rejected - stock verified":"Mono restore failed - reboot";
    return percent==0?"Silver Screen 10s":percent==65?"Soft Cinema 10s":percent==130?"Vivid Natural 10s":"Technicolor 10s";
}

namespace linkedLab {
static FILE* logFile=nullptr;
static void colourWrite(uintptr_t a,uint32_t v) {
 const unsigned r=(a-0xFC200000u)/4;
 if(a<0xFC200000u || (a&3) || !(r==0x1920||r==0x1921||r==0x1922||r==0x1924||r==0x1926||r==0x1927||(r>=0x18E0&&r<=0x18EC)||(r>=0x1AE1&&r<=0x1AEC))) return;
 if(logFile) fprintf(logFile,"QR WRITE %04X %08lX\n",r,(unsigned long)v);
 *reinterpret_cast<volatile uint32_t*>(a)=v; asm volatile("eieio; sync" ::: "memory");
}
static constexpr uintptr_t lut(unsigned r) { return 0xFC200000u+4*r; }
 static uint32_t colourStock[2][384]{}, colourCurrent[384]{};
 static bool colourActive=false, colourFault=false, colourPending=false;
 static bool colourQueued=false;
 static unsigned pendingColour=0;
 static const char* colourStatus="Colour: stock";
 static bool colourTransfer(unsigned bank,uint32_t* data,bool write) {
   const unsigned regs[]={0x1920,0x1921,0x1922,0x1926,0x1927};
   uint32_t saved[5]; for(unsigned i=0;i<5;i++) saved[i]=rd(lut(regs[i]));
   if(saved[0]>1||saved[1]>1||saved[2]>255||saved[3]>1||saved[4]>63) {colourStatus="Colour: selector snapshot refused";return false;}
   if(bank>1||rd(lut(0x1930+bank*0x200))!=0x10101u) {colourStatus="Colour: LUT control mismatch";return false;}
   auto set=[](unsigned r,uint32_t v){colourWrite(lut(r),v);return rd(lut(r))==v;};
   bool ok=set(0x1920,bank)&&set(0x1926,bank)&&set(0x1921,1)&&set(0x1922,0);
   if(!ok) colourStatus="Colour: selector setup failed";
   if(write&&ok) ok=set(0x1927,63);
   if(ok) for(unsigned i=0;i<384;i++) {
     if(write) colourWrite(lut(0x1924),data[i]); else data[i]=rd(lut(0x1924));
   }
   if(rd(lut(0x1922))!=0) {colourStatus="Colour: LUT index did not wrap";ok=false;}
   for(unsigned i=0;i<5;i++) ok=set(regs[i],saved[i])&&ok;
   return ok;
 }
 static bool colourEqual(const uint32_t* a,const uint32_t* b) {
   for(unsigned i=0;i<384;i++) if(a[i]!=b[i]) return false;
   return true;
 }
 // Silver Screen: independently validated TV and DRC matrix configurations.
 static bool matrixActive=false, lutActive=false;
 static uint32_t matrixCurrent[2][13]{};
 static constexpr uint32_t matrixStock[2][13]={{0},{1,0x7020,0x80009A20,0x8000F5C0,0x02000000,0x2EA0,0x9CC0,0xFE0,0x86898000,0x8000E640,0x8000A9A0,0x7020,0x02000000}};
 static constexpr uint32_t matrixMono[2][13]={{1,0x5560,0x5540,0x5560,0,0x5560,0x5540,0x5560,0,0x5560,0x5540,0x5560,0},{1,0,0,0,0x02000000,0x2EA0,0x9CC0,0xFE0,0x86898000,0,0,0,0x02000000}};
 static constexpr unsigned matrixChroma[]={1,2,3,9,10,11};
 static uintptr_t matrixAddr(unsigned b,unsigned i){return lut(0x18E0+b*0x200+i);}
 static bool matrixMatch(const uint32_t (&want)[2][13]){
   bool ok=true;
   for(unsigned b=0;b<2;b++) for(unsigned i=0;i<13;i++) ok=(rd(matrixAddr(b,i))==want[b][i])&&ok;
   return ok;
 }
 static bool restoreMatrix(){
   colourWrite(matrixAddr(0,0),0);
   for(unsigned i=1;i<13;i++) colourWrite(matrixAddr(0,i),0);
   for(unsigned i=1;i<13;i++) if(rd(matrixAddr(1,i))!=matrixStock[1][i]) colourWrite(matrixAddr(1,i),matrixStock[1][i]);
   bool ok=matrixMatch(matrixStock);
   matrixActive=!ok;colourActive=matrixActive||lutActive;colourFault=!ok;
   colourStatus=ok?"Colour: both matrices stock verified":"Matrix recovery failed - reboot";
   return ok;
 }
 static bool applyMatrix(unsigned p){
   if(rd(lut(0x1850))!=0||rd(lut(0x1A50))!=1||!matrixMatch(matrixStock)||!matrixMatch(matrixStock)){
     colourStatus="Matrix: stock guard refused";return false;
   }
   for(unsigned b=0;b<2;b++) for(unsigned i=0;i<13;i++) matrixCurrent[b][i]=matrixMono[b][i];
   // Experimental signed fixed-point hypothesis: sign flag plus complemented fraction.
   if(p>=18 && p<=20){
     const double sat=p==18?0.65:p==19?1.15:1.30;
     for(unsigned row=0;row<3;row++) for(unsigned c=0;c<3;c++) {
       unsigned i=1+4*row+c;
       double v=sat*(row==c?1.0:0.0)+(1.0-sat)/3.0;
       int q=int(std::round(v*2048.0))*32;
       matrixCurrent[0][i]=q<0?(0x80000000u|uint32_t(65536+q)):uint32_t(q);
     }
     for(unsigned i:matrixChroma){uint32_t raw=matrixStock[1][i];int q=int(raw&0xffffu)-(raw&0x80000000u?65536:0);q=int(std::round(q*sat/32.0))*32;matrixCurrent[1][i]=q<0?(0x80000000u|uint32_t(65536+q)):uint32_t(q);}
   }
   matrixActive=true;colourActive=true;
   for(unsigned i=1;i<13;i++) colourWrite(matrixAddr(0,i),matrixCurrent[0][i]);
   colourWrite(matrixAddr(0,0),1);
   for(unsigned i:matrixChroma) colourWrite(matrixAddr(1,i),matrixCurrent[1][i]);
   if(!matrixMatch(matrixCurrent)){
     bool ok=restoreMatrix();
     if(ok) colourStatus="Matrix rejected - stock verified";
     return false;
   }
   colourStatus="Colour: both matrices verified";return true;
 }
 static bool rollbackColour() {
   uint32_t check[384]{};
   bool ok=true;
   for(unsigned b=0;b<2;b++) { bool wrote=colourTransfer(b,colourStock[b],true); ok=wrote&&ok; }
   for(unsigned b=0;b<2;b++) { bool verified=colourTransfer(b,check,false)&&colourEqual(check,colourStock[b]); ok=verified&&ok; }
   lutActive=!ok; colourActive=matrixActive||lutActive; colourFault=!ok;
   colourStatus=ok?"Colour: both stock verified":"Colour recovery failed - reboot";
   return ok;
 }
 static bool restoreColour() {
   if(!colourActive) return !colourFault;
   if(colourFault) return false;
   if(matrixActive) {
     if(!matrixMatch(matrixCurrent)){colourFault=true;colourStatus="Matrix changed externally - reboot";return false;}
     if(lutActive) { uint32_t check[384]{}; for(unsigned b=0;b<2;b++) if(!colourTransfer(b,check,false)||!colourEqual(check,colourCurrent)){colourFault=true;colourStatus="LUT changed externally - reboot";return false;} }
     if(!restoreMatrix()) return false;
     if(!lutActive) return true;
   }
   uint32_t check[384]{};
   for(unsigned b=0;b<2;b++) {
     if(!colourTransfer(b,check,false)||!colourEqual(check,colourCurrent)) {
       colourFault=true; colourStatus="Colour changed externally - reboot"; return false;
     }
   }
   return rollbackColour();
 }
 static bool applyColour(unsigned p) {
   if(colourFault||!restoreColour()) return false;
   if(!p) return true;
   if(p==15 || (p>=18 && p<=20)) return applyMatrix(p);
   if(p>21) return false;
   uint32_t check[384]{}, target[384]{};
   for(unsigned b=0;b<2;b++) {
     if(!colourTransfer(b,colourStock[b],false)||!colourTransfer(b,check,false)) return false;
     if(!colourEqual(check,colourStock[b])) {colourStatus="Colour: capture mismatch";return false;}
     for(unsigned i=0;i<384;i++) {
       unsigned j=i/3;
       uint32_t expected=((j==127?448u:512u)<<16)|(j*512u);
       if(colourStock[b][i]!=expected) {colourStatus="Colour: non-stock LUT refused";return false;}
     }
   }
   unsigned q[3][129]{};
   // Experimental RGB slot order; verify with a primary-colour test on both outputs.
   for(unsigned c=0;c<3;c++) {
   for(unsigned i=0;i<=128;i++) {
     double x=double(i)/128.0,y=x;
     if(p==1) y=std::pow(x,0.85);
     if(p==2) y=std::pow(x,1.15);
     if(p==3) y=x+0.20*x*(1-x)*(2*x-1);
     if(p==6) y=x*x*(3-2*x);
     if(p==21) y=x+0.65*x*(1-x)*(2*x-1);
     if(p==4||p==5) y=x+(p==4?0.30:0.55)*x*(1-x)*(1.5-x);
     if(p>=8 && p<=11) {
       static constexpr double shadow[4][3]={{0.65,0.25,-0.85},{-0.85,0.15,0.75},{0.45,-0.55,0.65},{-0.85,0.55,0.75}};
       static constexpr double light[4][3]={{0.85,0.35,-0.75},{-0.65,0.25,0.85},{0.75,0.15,0.35},{0.85,0.15,-0.75}};
       y=x+x*(1-x)*(shadow[p-8][c]*(1-x)+light[p-8][c]*x);
     }
     if(p>=12 && p<=14 && c==p-12) y=x*x*x;
     if(p==16 || p==17) { const double tone[3]={1.0,0.83,0.62}; y=(p==16?x:x*x*(3-2*x))*tone[c]; }
     if(!(y>=0.0 && y<=1.0)) { colourStatus="Colour: curve range rejected"; return false; }
     q[c][i]=unsigned(std::round(y*1023.0))*64u;
     if(i&&(q[c][i]<q[c][i-1] || q[c][i]-q[c][i-1]>65535u)) { colourStatus="Colour: curve slope rejected"; return false; }
   }
   }
   for(unsigned i=0;i<128;i++) for(unsigned c=0;c<3;c++) target[3*i+c]=((q[c][i+1]-q[c][i])<<16)|q[c][i];
   // Descending staircase with zero delta avoids assuming signed slope support.
   if(p==7) for(unsigned i=0;i<128;i++) for(unsigned c=0;c<3;c++) target[3*i+c]=(1023u-(i*1023u+63u)/127u)*64u;
   if((p==16||p==17)&&!applyMatrix(15)) return false;
   if(p==21&&!applyMatrix(19)) return false;
   lutActive=true;
   bool ok=true;
   for(unsigned b=0;b<2&&ok;b++) ok=colourTransfer(b,target,true);
   for(unsigned b=0;b<2;b++) { bool verified=colourTransfer(b,check,false)&&colourEqual(check,target); ok=verified&&ok; }
   if(!ok) {
     bool recovered=rollbackColour();
     if(matrixActive) {bool m=restoreMatrix(); recovered=m&&recovered; colourFault=!recovered;}
     colourStatus=recovered?"Colour rejected - both stock restored":"Colour recovery failed - reboot"; return false;
   }
   for(unsigned i=0;i<384;i++) colourCurrent[i]=target[i];
   colourActive=true; colourStatus="Colour: both LUTs verified"; return true;
 }
 
// Native dc.rpl diagonal path: gain .25, offset -512*.25.
static bool nativeTV(unsigned profile){
 if(colourFault||!restoreColour()||rd(lut(0x1850))!=0||rd(lut(0x1A50))!=1||!matrixMatch(matrixStock)) return false;
 for(unsigned b=0;b<2;b++) for(unsigned i=0;i<13;i++) matrixCurrent[b][i]=matrixStock[b][i];
 matrixCurrent[0][0]=1;
 for(unsigned row=0;row<3;row++){
   matrixCurrent[0][1+5*row]=profile>=23?0x10000:0x4000;
   matrixCurrent[0][4+4*row]=profile>=23?0x86000000:0x87800000;
 }
 if(profile>=24){
   // Preserve the original equal-weight Silver Screen transform.
   for(unsigned row=0;row<3;row++) for(unsigned c=0;c<3;c++)
     matrixCurrent[0][1+4*row+c]=matrixMono[0][1+4*row+c];
   for(unsigned i:matrixChroma) matrixCurrent[1][i]=matrixMono[1][i];
   // Equal-weight candidates: preserve native row sum or match TV unity sum.
   if(profile==25){matrixCurrent[1][5]=0x4920;matrixCurrent[1][6]=0x4900;matrixCurrent[1][7]=0x4920;}
   if(profile==26){matrixCurrent[1][5]=0x5560;matrixCurrent[1][6]=0x5540;matrixCurrent[1][7]=0x5560;}
   // Single-slot diagnostics preserve total native gain.
   if(profile>=27&&profile<=29) for(unsigned c=0;c<3;c++) matrixCurrent[1][5+c]=(c==profile-27?0xDB40:0);
 }
 fprintf(logFile,"NATIVE TV PROFILE %u DIAGONAL %08lX OFFSET %08lX DRC MONO IF PROFILE 24\n",profile,(unsigned long)matrixCurrent[0][1],(unsigned long)matrixCurrent[0][4]);
 if(!journal(logFile)) return false;
 matrixActive=true;colourActive=true;
 for(unsigned i=1;i<13;i++) colourWrite(matrixAddr(0,i),matrixCurrent[0][i]);
 colourWrite(matrixAddr(0,0),1);
 if(profile>=24) for(unsigned i=1;i<13;i++) if(matrixCurrent[1][i]!=matrixStock[1][i]) colourWrite(matrixAddr(1,i),matrixCurrent[1][i]);
 if(!matrixMatch(matrixCurrent)){restoreMatrix();return false;}
 colourStatus=profile==24?"Silver Screen linked matrix verified":"Native TV diagonal verified; DRC stock";return true;
}
static unsigned selected=25;
static OSTime end=0;
static char label[100];
static bool snapshot(FILE* f,const char* phase) {
 logFile=f; bool ok=true;
 fprintf(f,"QR SNAPSHOT %s PROFILE %u\n",phase,selected);
 for(unsigned b=0;b<2;b++){
  for(unsigned i=0;i<13;i++){
   uint32_t a=rd(matrixAddr(b,i)),v=rd(matrixAddr(b,i));
   fprintf(f,"MATRIX BANK %u SLOT %u RAW %08lX REPEAT %08lX\n",b,i,(unsigned long)a,(unsigned long)v);
   ok=(a==v)&&ok;
  }
  for(unsigned r=0x1930;r<=0x1936;r++) fprintf(f,"QR RANGE BANK %u REG %04X RAW %08lX\n",b,r+b*0x200,(unsigned long)rd(lut(r+b*0x200)));
 }
 fprintf(f,"DRC LUMA RAW SUM %lu\n",(unsigned long)(rd(matrixAddr(1,5))+rd(matrixAddr(1,6))+rd(matrixAddr(1,7))));
 return journal(f)&&ok;
}
static bool stop(FILE* f) {
 if(!colourActive) return !colourFault;
 logFile=f;
 bool ok=restoreColour();
 bool captured=snapshot(f,"RESTORED");
 fprintf(f,"QR RESTORE %u CAPTURE %u\n",unsigned(ok),unsigned(captured));journal(f);
 return ok&&captured;
}
static const char* run(FILE* f) {
 logFile=f;
 if(!stop(f)||colourFault||!snapshot(f,"BEFORE")) return "QR stock capture refused";
 bool ok=selected>=22?nativeTV(selected):applyColour(selected);
 bool captured=snapshot(f,"AFTER");
 fprintf(f,"QR APPLY %u CAPTURE %u STATUS %s\n",unsigned(ok),unsigned(captured),colourStatus);journal(f);
 if(!ok||!captured){stop(f);return "QR trial refused - see log";}
 end=OSGetTime()+OSMillisecondsToTicks(30000);
 snprintf(label,sizeof(label),"QR profile %u active - B restores",selected);return label;
}
}
static bool tvMonoActive=false,tvMonoFault=false;
static unsigned tvMode=0;
static void tvModeWrite(unsigned v){ *reinterpret_cast<volatile uint32_t*>(0xFC206140u)=v; asm volatile("eieio; sync" ::: "memory"); }
static OSTime tvMonoEnd=0;
static uint32_t tvMonoTarget[13]{};
static void tvMonoWrite(unsigned i,uint32_t v){
    if(i>=13) return;
    *reinterpret_cast<volatile uint32_t*>(0xFC206380u+4*i)=v;
    asm volatile("eieio; sync" ::: "memory");
}
static bool tvMonoVerify(FILE* f,bool candidate){
    bool ok=true;
    for(unsigned i=0;i<13;i++){
        uint32_t want=candidate?tvMonoTarget[i]:0;
        uint32_t got=rd(0xFC206380u+4*i);
        fprintf(f,"TV MONO REG %04X WANT %08lX GOT %08lX\n",0x18E0+i,(unsigned long)want,(unsigned long)got);
        ok=(want==got)&&ok;
    }
    uint32_t mode=rd(0xFC206140u);
    fprintf(f,"TV MODE WANT %u GOT %08lX\n",candidate?tvMode:0u,(unsigned long)mode);
    return journal(f)&&ok&&mode==(candidate?tvMode:0u);
}
static bool tvMonoRestore(FILE* f){
    if(!tvMonoActive) return !tvMonoFault;
    tvMonoWrite(0,0);
    tvModeWrite(0);
    for(unsigned i=1;i<13;i++) tvMonoWrite(i,0);
    bool ok=tvMonoVerify(f,false);
    tvMonoActive=false;tvMonoFault=!ok;
    fprintf(f,"TV MONO RESTORE VERIFIED %u\n",unsigned(ok));journal(f);
    return ok;
}
static uint32_t calGain=0x4000u;
static uint32_t calChroma=0x4000u;
static bool calChromaSelect=false;
static int calOffset=-128;
static bool calFine=false;
static char calStatus[128];
static const char* calLabel(bool active){
    snprintf(calStatus,sizeof(calStatus),"%s %s Y:%04lX C:%04lX O:%d %s",active?"TV ON":"STOCK",calChromaSelect?"C":"Y",(unsigned long)calGain,(unsigned long)calChroma,calOffset,calFine?"FINE":"COARSE");
    return calStatus;
}
static const char* tvMonoTest(FILE* f){
    if(tvMonoActive||tvMonoFault||rd(0xFC206140u)!=0||!tvMonoVerify(f,false)||!tvMonoVerify(f,false)) return "TV stock guard refused";
    for(unsigned i=0;i<13;i++) tvMonoTarget[i]=0;
    uint32_t off=calOffset<0?(0x80000000u|((uint32_t(4096+2*calOffset)&0xfffu)<<15)):(uint32_t(2*calOffset)<<15);
    // RGB-domain luma/chroma separation, Rec.709 weights; no DRC coefficients.
    const double w[3]={0.2126,0.7152,0.0722};
    tvMonoTarget[0]=1;
    for(unsigned row=0;row<3;row++) for(unsigned col=0;col<3;col++) {
        double v=double(calChroma)*(row==col?1.0:0.0)+(double(calGain)-double(calChroma))*w[col];
        int q=int(std::round(v/32.0));
        if(q< -4096||q>4095) return "Coefficient out of range";
        tvMonoTarget[1+4*row+col]=(uint32_t(q)&0xfffu)<<5;
        if(q<0) tvMonoTarget[1+4*row+col]|=0x80000000u;
    }
    tvMonoTarget[4]=tvMonoTarget[8]=tvMonoTarget[12]=off;
    fprintf(f,"TV CAL BEGIN LUMA %08lX CHROMA %08lX OFFSET %d RAW %08lX\n",(unsigned long)calGain,(unsigned long)calChroma,calOffset,(unsigned long)off);
    if(!journal(f)) return "Journal failed";
    tvMonoActive=true;tvMonoEnd=OSGetTime()+OSMillisecondsToTicks(30000);
    for(unsigned i=1;i<13;i++) tvMonoWrite(i,tvMonoTarget[i]);
    tvModeWrite(tvMode);
    tvMonoWrite(0,1);
    if(!tvMonoVerify(f,true)) return tvMonoRestore(f)?"TV rejected - stock verified":"TV restore failed - reboot";
    return calLabel(true);
}

static uint32_t negativeStock[2][384]{};


static bool negativeActive=false, negativeFault=false;
static OSTime negativeEnd=0;
static bool negativeTransfer(FILE* f,unsigned bank,uint32_t* data,bool write) {
    constexpr uintptr_t base=0xFC200000u;
    const unsigned regs[]={0x1920,0x1921,0x1922,0x1926,0x1927};
    uint32_t saved[5]{};
    for(unsigned i=0;i<5;i++) {saved[i]=rd(base+4*regs[i]);fprintf(f,"NEG SELECTOR %04X %08lX\n",regs[i],(unsigned long)saved[i]);}
    if(saved[0]>1||saved[1]>1||saved[2]>255||saved[3]>1||saved[4]>63) return false;
    auto lutWrite=[&](unsigned reg,uint32_t v){
        if(reg!=0x1920&&reg!=0x1921&&reg!=0x1922&&reg!=0x1926&&reg!=0x1927&&!(write&&reg==0x1924)) return;
        *reinterpret_cast<volatile uint32_t*>(base+4*reg)=v;
        asm volatile("eieio; sync" ::: "memory");
    };
    auto set=[&](unsigned reg,uint32_t v){lutWrite(reg,v);uint32_t got=rd(base+4*reg);fprintf(f,"NEG SET %04X WANT %08lX GOT %08lX\n",reg,(unsigned long)v,(unsigned long)got);return got==v;};
    bool ok=set(0x1920,bank)&&set(0x1926,bank)&&set(0x1921,1)&&set(0x1922,0);
    if(write&&ok) ok=set(0x1927,63);
    if(ok) ok=journal(f);
    if(ok) for(unsigned i=0;i<384;i++) {
        if(write) lutWrite(0x1924,data[i]); else data[i]=rd(base+4*0x1924);
        fprintf(f,"NEG %s BANK %u WORD %u RAW %08lX INDEX %08lX\n",write?"WRITE":"READ",bank,i,(unsigned long)data[i],(unsigned long)rd(base+4*0x1922));
    }
    ok=(rd(base+4*0x1922)==0)&&ok;
    for(unsigned i=0;i<5;i++) ok=set(regs[i],saved[i])&&ok;
    fprintf(f,"NEG TRANSFER OK %u\n",unsigned(ok));
    return journal(f)&&ok;
}
static bool negativeMatch(const uint32_t* a,const uint32_t* b) {
    for(unsigned i=0;i<384;i++) if(a[i]!=b[i]) return false;
    return true;
}
static bool negativeRestore(FILE* f) {
    if(!negativeActive) return !negativeFault;
    uint32_t check[384]{};
    bool ok=true;
    for(unsigned b=0;b<1;b++) {
        bool wrote=negativeTransfer(f,b,negativeStock[b],true);
        ok=wrote&&ok;
    }
    for(unsigned b=0;b<1;b++) {
        bool verified=negativeTransfer(f,b,check,false)&&negativeMatch(check,negativeStock[b]);
        fprintf(f,"NEG RESTORE BANK %u VERIFIED %u\n",b,unsigned(verified));
        ok=verified&&ok;
    }
    negativeActive=false; negativeFault=!ok;
    fprintf(f,"NEG TV RESTORE VERIFIED %u\n",unsigned(ok));journal(f);
    return ok;
}
static const char* negativeTest(FILE* f) {
    if(negativeActive||negativeFault) return "Negative refused";
    constexpr uintptr_t base=0xFC200000u;
    uint32_t check[384]{},target[384]{};
    for(unsigned b=0;b<1;b++) {
        if(rd(base+4*(0x1930+b*0x200))!=0x10101u) return "LUT control guard refused";
        if(!negativeTransfer(f,b,negativeStock[b],false)||!negativeTransfer(f,b,check,false)||!negativeMatch(check,negativeStock[b])) return "Negative capture failed";
        for(unsigned i=0;i<384;i++) {
            unsigned j=i/3;
            if(negativeStock[b][i]!=(((j==127?448u:512u)<<16)|(j*512u))) return "Negative non-stock LUT refused";
            target[i]=(1023u-(j*1023u+63u)/127u)*64u;
        }
    }
    fprintf(f,"NEG TV BEGIN 30 SECOND TRIAL\n"); if(!journal(f)) return "Journal failed";
    negativeActive=true;
    bool ok=true;
    for(unsigned b=0;b<1&&ok;b++) ok=negativeTransfer(f,b,target,true);
    for(unsigned b=0;b<1;b++) {
        bool verified=negativeTransfer(f,b,check,false)&&negativeMatch(check,target);
        fprintf(f,"NEG CANDIDATE BANK %u VERIFIED %u\n",b,unsigned(verified));
        ok=verified&&ok;
    }
    fprintf(f,"NEG TV CANDIDATE VERIFIED %u\n",unsigned(ok));journal(f);
    if(!ok) return negativeRestore(f)?"Negative rejected - TV stock verified":"Restore failed - reboot";
    negativeEnd=OSGetTime()+OSMillisecondsToTicks(30000);
    return "TV inversion reference 30s - B restores";
}

static uint32_t lanczosWord(unsigned taps,unsigned p,unsigned pair) {
    double w[8]{}, sum=0;
    int q[8]{};
    const double pi=3.14159265358979323846;
    for(unsigned j=0;j<taps;j++) {
        double x=double(j)-double(taps/2-1)-double(p)/16.0;
        double a=double(taps)/2;
        w[j]=std::abs(x)<1e-10?1.0:std::abs(x)>=a?0.0:std::sin(pi*x)*std::sin(pi*x/a)/(pi*pi*x*x/a);
        sum+=w[j];
    }
    int total=0;
    for(unsigned j=0;j<taps;j++) {
        bool center=j==taps/2-1 || j==taps/2;
        int step=center?32:8;
        q[j]=int(std::round(w[j]*4096.0/sum/step))*step;
        total+=q[j];
    }
    // Outer fields absorb the residual in units of eight, preserving midpoint symmetry.
    if(p==8) { q[0]+=(4096-total)/2; q[taps-1]+=(4096-total)/2; }
    else q[0]+=4096-total;
    return (uint32_t(q[pair*2])&0x3fffu)|((uint32_t(q[pair*2+1])&0x3fffu)<<16);
}

// All profiles use the validated 8H/6V layout and identical phase offsets.
static const char* profileName(unsigned profile) {
    const char* names[]={"High Detail Lanczos","Balanced Mitchell","Crisp Catmull-Rom","Reduced-ringing Lanczos","Soft B-spline","V Ultra Precision"};
    return names[profile];
}
static double cubicWeight(double x,double B,double C) {
    x=std::abs(x);
    if(x<1) return ((12-9*B-6*C)*x*x*x+(-18+12*B+6*C)*x*x+6-2*B)/6;
    if(x<2) return ((-B-6*C)*x*x*x+(6*B+30*C)*x*x+(-12*B-48*C)*x+8*B+24*C)/6;
    return 0;
}
static const int precision6[9][6]={{0,0,4096,0,0,0},{40,-128,4000,224,-40,0},{40,-224,3840,512,-80,8},{72,-304,3680,768,-128,8},{72,-352,3456,1088,-184,16},{104,-384,3200,1376,-232,32},{88,-392,2944,1696,-280,40},{80,-384,2656,2016,-328,56},{72,-360,2336,2336,-360,72}};
static const int precision8[9][8]={{0,0,0,4096,0,0,0,0},{-32,48,-136,4000,256,-56,16,0},{-8,88,-256,3840,512,-120,40,0},{-32,120,-344,3680,800,-184,64,-8},{-40,144,-408,3456,1120,-248,80,-8},{-8,160,-448,3200,1408,-304,104,-16},{-24,168,-464,2944,1728,-360,128,-24},{-16,168,-464,2656,2048,-408,144,-32},{-40,160,-440,2368,2368,-440,160,-40}};
static bool profileTable(unsigned taps,unsigned profile,uint32_t (&out)[9][4]) {
    if(profile>5 || (taps!=6 && taps!=8)) return false;
    for(unsigned p=0;p<9;p++) {
        if(profile==5) { for(unsigned k=0;k<taps/2;k++) { int a=taps==6?precision6[p][2*k]:precision8[p][2*k], b=taps==6?precision6[p][2*k+1]:precision8[p][2*k+1]; out[p][k]=(uint32_t(a)&0x3fff)|((uint32_t(b)&0x3fff)<<16); } }
        else if(!profile) {
            for(unsigned k=0;k<taps/2;k++) out[p][k]=lanczosWord(taps,p,k);
        } else {
            double w[8]{},sum=0; int q[8]{},total=0;
            for(unsigned j=0;j<taps;j++) {
                double x=double(j)-double(taps/2-1)-double(p)/16;
                if(profile==3) {
                    const double pi=3.14159265358979323846,a=double(taps)/2;
                    double l=std::abs(x)<1e-10?1:std::abs(x)>=a?0:std::sin(pi*x)*std::sin(pi*x/a)/(pi*pi*x*x/a);
                    w[j]=0.65*l+0.35*(std::abs(x)<1?1-std::abs(x):0);
                } else w[j]=cubicWeight(x,profile==1?1.0/3:profile==4?1:0,profile==1?1.0/3:profile==2?0.5:0);
                sum+=w[j];
            }
            if(!std::isfinite(sum)||sum<=0) return false;
            for(unsigned j=0;j<taps;j++) {
                int step=(j==taps/2-1||j==taps/2)?32:8;
                q[j]=int(std::round(w[j]*4096/sum/step))*step; total+=q[j];
            }
            int residual=4096-total;
            if(p==8) { if(residual%16) return false; q[0]+=residual/2; q[taps-1]+=residual/2; }
            else q[0]+=residual;
            for(unsigned k=0;k<taps/2;k++) out[p][k]=(uint32_t(q[2*k])&0x3fff)|((uint32_t(q[2*k+1])&0x3fff)<<16);
        }
        int total=0;
        for(unsigned j=0;j<taps;j++) {
            int v=(out[p][j/2]>>(16*(j%2)))&0x3fff;
            if(v&0x2000) v-=0x4000;
            bool center=j==taps/2-1||j==taps/2;
            if(center?(v<0||v>8160||v%32):(v< -2048||v>2040||v%8)) return false;
            total+=v;
            if(p==8) {
                unsigned m=taps-1-j;
                if(((out[p][j/2]>>(16*(j%2)))&0x3fff)!=((out[p][m/2]>>(16*(m%2)))&0x3fff)) return false;
            }
        }
        if(total!=4096) return false;
    }
    return true;
}


struct KernelMetrics { double over=0, under=0, hf=0; bool valid=false; };
static KernelMetrics kernelMetrics(unsigned taps,unsigned profile,FILE* f=nullptr) {
    KernelMetrics m;
    uint32_t table[9][4]{};
    if(!profileTable(taps,profile,table)) return m;
    m.valid=true;
    for(unsigned p=0;p<9;p++) {
        double accum=0,re=0,im=0;
        if(f) fprintf(f,"MATH taps=%u profile=%u phase=%u q=",taps,profile,p);
        for(unsigned j=0;j<taps;j++) {
            int q=(table[p][j/2]>>(16*(j%2)))&0x3fff;
            if(q&0x2000) q-=0x4000;
            double a=q/4096.0;
            accum+=a;
            if(accum>1 && accum-1>m.over) m.over=accum-1;
            if(accum<0 && -accum>m.under) m.under=-accum;
            double angle=2.0*3.14159265358979323846*0.4*j;
            re+=a*std::cos(angle); im+=a*std::sin(angle);
            if(f) fprintf(f,"%d,",q);
        }
        m.hf+=std::sqrt(re*re+im*im)/9.0;
        if(f) fprintf(f," sum=%.6f\n",accum);
    }
    if(f) fprintf(f,"MATH SUMMARY taps=%u profile=%u over=%.6f under=%.6f hf04=%.6f\n",taps,profile,m.over,m.under,m.hf);
    return m;
}
static void drawMathReference(decltype(SCREEN_TV) screen,unsigned w,unsigned h) {
    (void)w; (void)h;
    OSScreenPutFontEx(screen,1,0,"V ULTRA / QUANTIZED KERNEL REFERENCE");
    OSScreenPutFontEx(screen,1,3,"Profile / taps: overshoot undershoot HF");
    const char* names[]={"Lanczos","Mitchell","Catmull","Reduced","B-spline","Precision"};
    for(unsigned p=0;p<6;p++) for(unsigned axis=0;axis<2;axis++) {
        unsigned taps=axis?6:8;
        auto m=kernelMetrics(taps,p);
        char line[96];
        if(m.valid) snprintf(line,sizeof(line),"%s %u: %5.1f%% %5.1f%% %5.1f%%",names[p],taps,100*m.over,100*m.under,100*m.hf);
        else snprintf(line,sizeof(line),"%s %u: validation failed",names[p],taps);
        OSScreenPutFontEx(screen,1,4+p*2+axis,line);
    }
    OSScreenPutFontEx(screen,1,17,"HF: mean gain at 0.4 cycles/source pixel");
    OSScreenPutFontEx(screen,1,18,"A: log all phases | MINUS: next page");
    OSScreenPutFontEx(screen,1,19,"CPU model only - no register writes");
}
static bool mathReport(FILE* f) {
    fprintf(f,"MATH REFERENCE Q12 unity=4096 phases=0..8/16 HF=0.4\n");
    for(unsigned p=0;p<6;p++) for(unsigned taps:{8u,6u}) {
        fprintf(f,"MATH PROFILE %s\n",profileName(p));
        if(!kernelMetrics(taps,p,f).valid) fprintf(f,"MATH INVALID taps=%u profile=%u\n",taps,p);
    }
    return journal(f);
}

static bool verticalTrial=false, nearestTrial=false, combinedTrial=false;
static constexpr uintptr_t HP0=0xFC2065B8u, HP1=0xFC2065BCu;
static bool phaseTrial=false, vPhaseTrial=false;
static constexpr uintptr_t VP0=0xFC2065C8u;
static uint32_t vPhaseOld=0;
static OSTime cooldownUntil=0;
static uint32_t phaseOld0=0,phaseOld1=0;
static OSTime disabledAt=0;
static void disableTimed() { disabledAt=OSGetTime(); wr(EN,0); }
static void enableTimed(FILE* f,const char* stage) {
    wr(EN,1);
    auto elapsed=OSGetTime()-disabledAt;
    fprintf(f,"DISABLED %s ticks=%llu ms=%llu\n",stage,(unsigned long long)elapsed,(unsigned long long)OSTicksToMilliseconds(elapsed));
}
static constexpr uintptr_t D2=0xFC206D80u;
static bool drcTrial=false;
static uint32_t drcH=0,drcV=0;
static bool drcRestore(FILE* f) {
    wr(D2+0x30,drcH); wr(D2+0x40,drcV);
    bool ok=rd(D2+0x30)==drcH && rd(D2+0x40)==drcV;
    drcTrial=!ok; trialActive=!ok;
    cooldownUntil=OSGetTime()+OSMillisecondsToTicks(500);
    fprintf(f,"DRC RESTORE ok=%u\n",unsigned(ok)); journal(f);
    return ok;
}
static const char* drcProbe(FILE* f) {
    uint32_t a[23]{},b[23]{};
    for(unsigned i=0;i<23;i++) a[i]=rd(D2+i*4);
    OSSleepTicks(OSMillisecondsToTicks(32));
    for(unsigned i=0;i<23;i++) {
        b[i]=rd(D2+i*4);
        fprintf(f,"DRC REG %04X first=%08lX second=%08lX\n",0x1b60+i,(unsigned long)a[i],(unsigned long)b[i]);
    }
    if(!journal(f)) return "DRC journal failed";
    if(a[4]!=1 || b[4]!=1) return "DRC scaler inactive - capture saved";
    for(unsigned i:{1u,4u,5u,9u,12u,13u,16u,17u}) if(a[i]!=b[i]) return "DRC state unstable - capture only";
    if(!b[1] || !b[13] || !b[17] || (b[12]&1) || (b[16]&1)) return "DRC mode unknown - capture only";
    return "DRC active - capture saved";
}
static const char* drcNearest(FILE* f) {
    if(drcTrial || phaseTrial || vPhaseTrial || trialActive) return "DRC recovery required";
    uint32_t size=rd(D2+4), taps=rd(D2+0x14), mode=rd(D2+0x24);
    uint32_t hr=rd(D2+0x34),vr=rd(D2+0x44);
    drcH=rd(D2+0x30); drcV=rd(D2+0x40);
    if(rd(D2+0x10)!=1 || !size || !hr || !vr || (drcH&1) || (drcV&1)) return "DRC inactive or unknown - no writes";
    fprintf(f,"DRC BEFORE size=%08lX taps=%08lX auto=%08lX H=%08lX V=%08lX ratio=%08lX/%08lX\n",(unsigned long)size,(unsigned long)taps,(unsigned long)mode,(unsigned long)drcH,(unsigned long)drcV,(unsigned long)hr,(unsigned long)vr);
    if(!journal(f)) return "DRC journal failed";
    if(rd(D2+0x10)!=1 || rd(D2+4)!=size || rd(D2+0x14)!=taps || rd(D2+0x24)!=mode || rd(D2+0x34)!=hr || rd(D2+0x44)!=vr || rd(D2+0x30)!=drcH || rd(D2+0x40)!=drcV) return "DRC state changed - no writes";
    drcTrial=true; trialActive=true;
    wr(D2+0x30,drcH|1); wr(D2+0x40,drcV|1);
    trialEnd=OSGetTime()+OSMillisecondsToTicks(5000);
    bool ok=rd(D2+0x30)==(drcH|1) && rd(D2+0x40)==(drcV|1);
    fprintf(f,"DRC NEAREST ACTIVE ok=%u\n",unsigned(ok)); journal(f);
    if(!ok) return drcRestore(f)?"DRC write rejected - restored":"DRC restore failed - reboot";
    return "DRC nearest ACTIVE - watch GamePad";
}
static const char* nearestTest(FILE* f) {
    if(rd(EN)!=1 || rd(TAP)!=0x303 || rd(H)!=0 || rd(V)!=0x01000000u) return "Nearest refused";
    oldH=rd(H); oldV=rd(V);
    fprintf(f,"NEAREST BEFORE H=%08lX V=%08lX\n",(unsigned long)oldH,(unsigned long)oldV);
    if(!journal(f)) return "Journal failed";
    nearestTrial=true; trialActive=true;
    wr(H,oldH|1); wr(V,oldV|1);
    trialEnd=OSGetTime()+OSMillisecondsToTicks(5000);
    bool ok=rd(H)==(oldH|1) && rd(V)==(oldV|1);
    fprintf(f,"NEAREST ACTIVE ok=%u\n",unsigned(ok)); journal(f);
    if(!ok) { wr(H,oldH); wr(V,oldV); nearestTrial=false; trialActive=false; return "Nearest failed - reboot"; }
    return "Nearest reference ACTIVE";
}
static bool restoreLinear(FILE* f) {
    if(drcTrial) return drcRestore(f);
    if(nearestTrial) {
        wr(H,oldH); wr(V,oldV);
        bool ok=rd(H)==oldH && rd(V)==oldV;
        nearestTrial=false; trialActive=false;
        fprintf(f,"NEAREST RESTORE ok=%u\n",unsigned(ok)); journal(f); return ok;
    }
    geometry(f,"PRE_RESTORE");
    disableTimed();
    if(rd(EN)!=0) return false;
    wr(TAP,0x303);
    if(rd(TAP)!=0x303) return false;
    bool ok=true;
    if(phaseTrial) { wr(HP0,phaseOld0); wr(HP1,phaseOld1); ok=rd(HP0)==phaseOld0 && rd(HP1)==phaseOld1; }
    if(vPhaseTrial) { wr(VP0,vPhaseOld); ok=ok && rd(VP0)==vPhaseOld; }
    for(unsigned b=combinedTrial||verticalTrial?0u:2u;b<(combinedTrial?3u:verticalTrial?2u:3u);b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<(b<2?3u:4u);k++)
        if(!putField((b<<16)|(p<<8)|k,baseline[b][p][k],0x80008000u)) ok=false;
    uint32_t now[4][9][4]{}, next[4][9][4]{};
    ok=snapshot(now,next)&&ok;
    unsigned diffs=0;
    for(unsigned b=0;b<4;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++)
        if(now[b][p][k]!=baseline[b][p][k] || next[b][p][k]!=baselineNext[b][p][k]) {
            diffs++;
            fprintf(f,"LINEAR RESTORE DIFF %08lX before=%08lX after=%08lX\n",(unsigned long)((b<<16)|(p<<8)|k),(unsigned long)baseline[b][p][k],(unsigned long)now[b][p][k]);
        }
    wr(CI,baselineIndex);
    ok=ok && !diffs && rd(CI)==baselineIndex;
    if(ok) enableTimed(f,"restore");
    ok=ok && rd(EN)==1;
    if(phaseTrial) {
        ok=ok && rd(HP0)==phaseOld0 && rd(HP1)==phaseOld1;
        fprintf(f,"PHASE RESTORE p0=%08lX p1=%08lX ok=%u\n",(unsigned long)rd(HP0),(unsigned long)rd(HP1),unsigned(ok));
        if(ok) phaseTrial=false;
    }
    if(vPhaseTrial) { ok=ok && rd(VP0)==vPhaseOld; fprintf(f,"VPHASE RESTORE %08lX ok=%u\n",(unsigned long)rd(VP0),unsigned(ok)); if(ok) vPhaseTrial=false; }
    cooldownUntil=OSGetTime()+OSMillisecondsToTicks(500);
    trialActive=false;
    geometry(f,"RESTORED");
    fprintf(f,"LINEAR RESTORE diffs=%u ok=%u\n",diffs,unsigned(ok)); journal(f);
    return ok;
}
static const char* architecture(FILE* f,bool wide=true,bool lanczos=false,uint32_t phase=0) {
    if(phaseTrial || vPhaseTrial) return "Phase recovery required - reboot";
    if(wide && lanczos && !phase) phase=0x4D400u;
    if(phase && (!wide || !lanczos || (phase!=0x3D400u && phase!=0x4D400u && phase!=0x5D400u) || rd(HP0)!=0x2D400u || rd(HP1)!=0x2D400u || rd(0xFC2065B4u)!=0x00AAAAA0u)) return "Phase guard refused";
    combinedTrial=false; verticalTrial=false;
    if(rd(EN)!=1 || rd(TAP)!=0x303 || rd(H)!=0 || rd(V)!=0x01000000u || rd(0xFC2065A4u)!=0)
        return "Refused: expected stock 1080p state";
    geometry(f,"STOCK");
    baselineIndex=rd(CI);
    bool ok=snapshot(baseline,baselineNext); wr(CI,baselineIndex);
    if(!ok || rd(CI)!=baselineIndex || baseline[2][0][0]!=0x10000000 || baseline[2][8][1]!=0x3F000900)
        return "Stock capture failed - reboot";
    for(unsigned b=0;b<4;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++)
        fprintf(f,"LINEAR STOCK %08lX %08lX\n",(unsigned long)((b<<16)|(p<<8)|k),(unsigned long)baseline[b][p][k]);
    if(!journal(f)) return "Journal failed";
    const uint32_t mode=wide?0x703u:0x303u;
    uint32_t target[9][4]{};
    for(unsigned p=0;p<9;p++) {
        if(lanczos && wide) { for(unsigned k=0;k<4;k++) target[p][k]=lanczosWord(8,p,k); }
        else if(wide) { target[p][1]=(4096u-p*256u)<<16; target[p][2]=p*256u; }
        else { target[p][0]=(4096u-p*256u)<<16; target[p][1]=p*256u; }
    }
    if(phase) {
        phaseOld0=rd(HP0); phaseOld1=rd(HP1);
        fprintf(f,"PHASE TRIAL stock=%08lX %08lX target=%08lX\n",(unsigned long)phaseOld0,(unsigned long)phaseOld1,(unsigned long)phase);
        if(!journal(f)) return "Journal failed";
    }
    disableTimed();
    if(rd(EN)!=0) return "Disable failed - reboot";
    wr(TAP,mode); ok=rd(TAP)==mode;
    if(phase && ok) { phaseTrial=true; wr(HP0,phase); wr(HP1,phase); ok=rd(HP0)==phase && rd(HP1)==phase; }
    for(unsigned p=0;p<9 && ok;p++) for(unsigned k=0;k<(wide?4u:2u) && ok;k++) {
        uint32_t idx=0x20000u|(p<<8)|k;
        ok=putField(idx,target[p][k],0x80008000u);
    }
    uint32_t now[4][9][4]{}, next[4][9][4]{};
    ok=ok && snapshot(now,next);
    for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++) {
        fprintf(f,"LINEAR TABLE %08lX expected=%08lX got=%08lX\n",(unsigned long)(0x20000u|(p<<8)|k),(unsigned long)target[p][k],(unsigned long)now[2][p][k]);
        if(k<(wide?4u:2u) && now[2][p][k]!=target[p][k]) ok=false;
    }
    for(unsigned b=0;b<2;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++)
        if(now[b][p][k]!=baseline[b][p][k]) ok=false;
    wr(CI,baselineIndex);
    if(!ok || rd(CI)!=baselineIndex)
        return restoreLinear(f)?"Table mismatch - stock restored":"Stopped - reboot console";
    fprintf(f,"LINEAR VERIFIED candidate unity=4096\n");
    trialActive=true;
    trialEnd=OSGetTime()+OSMillisecondsToTicks(5000);
    enableTimed(f,"activate");
    if(rd(EN)!=1) return restoreLinear(f)?"Enable failed - restored":"Stopped - reboot console";
    if(phase) {
        bool phaseOK=rd(HP0)==phase && rd(HP1)==phase;
        fprintf(f,"PHASE ACTIVE target=%08lX p0=%08lX p1=%08lX ok=%u\n",(unsigned long)phase,(unsigned long)rd(HP0),(unsigned long)rd(HP1),unsigned(phaseOK));
        if(!phaseOK) return restoreLinear(f)?"Phase mismatch - restored":"Stopped - reboot console";
    }
    fprintf(f,"LINEAR ACTIVE taps=%08lX enable=%lu\n",(unsigned long)rd(TAP),(unsigned long)rd(EN)); journal(f);
    geometry(f,"WIDE_ACTIVE");
    if(phase) return phase==0x3D400u?"Lanczos H phase +1 ACTIVE":phase==0x4D400u?"Lanczos H phase +2 ACTIVE":"Lanczos H phase +3 ACTIVE";
    return lanczos?"Lanczos 4 horizontal ACTIVE":wide?"8-tap horizontal linear ACTIVE":"4-tap horizontal linear ACTIVE";
}
static const char* verticalMap(FILE* f) {
    if(rd(EN)!=1 || rd(TAP)!=0x303 || rd(H)!=0 || rd(V)!=0x01000000u || rd(0xFC2065A4u)!=0)
        return "Refused: expected stock 1080p state";
    baselineIndex=rd(CI);
    bool ok=snapshot(baseline,baselineNext);
    wr(CI,baselineIndex);
    if(!ok || rd(CI)!=baselineIndex) return "Capture failed";
    for(unsigned mode:{0x305u,0x307u}) {
        fprintf(f,"VERTICAL MAP BEGIN %08lX\n",(unsigned long)mode);
        if(!journal(f)) return "Journal failed";
        wr(EN,0);
        if(rd(EN)!=0) return "Disable failed - reboot";
        wr(TAP,mode);
        uint32_t now[4][9][4]{}, next[4][9][4]{};
        ok=rd(TAP)==mode && snapshot(now,next);
        for(unsigned b=0;b<4;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++)
            fprintf(f,"VERTICAL MAP %08lX stock=%08lX wide=%08lX next=%08lX\n",(unsigned long)((b<<16)|(p<<8)|k),(unsigned long)baseline[b][p][k],(unsigned long)now[b][p][k],(unsigned long)next[b][p][k]);
        wr(TAP,0x303);
        bool restored=rd(TAP)==0x303 && snapshot(now,next);
        unsigned diffs=0;
        for(unsigned b=0;b<4;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++)
            if(now[b][p][k]!=baseline[b][p][k] || next[b][p][k]!=baselineNext[b][p][k]) ++diffs;
        wr(CI,baselineIndex);
        restored=restored && !diffs && rd(CI)==baselineIndex;
        if(restored) wr(EN,1);
        restored=restored && rd(EN)==1;
        fprintf(f,"VERTICAL MAP END mode=%08lX read=%u diffs=%u restored=%u\n",(unsigned long)mode,unsigned(ok),diffs,unsigned(restored));
        bool logged=journal(f);
        if(!restored) return "Stopped - reboot console";
        if(!ok || !logged) return "Map incomplete - stock restored";
    }
    return "Vertical 6/8 map complete - stock verified";
}
static const char* verticalPrecision(FILE* f,bool lanczos=false) {
    if(phaseTrial || vPhaseTrial || rd(VP0)!=0x2D400u || rd(0xFC2065C4u)!=0x00AAAAA0u) return "Vertical phase guard refused";
    combinedTrial=false;
    if(rd(EN)!=1 || rd(TAP)!=0x303 || rd(H)!=0 || rd(V)!=0x01000000u || rd(0xFC2065A4u)!=0)
        return "Refused: expected stock 1080p state";
    baselineIndex=rd(CI);
    bool ok=snapshot(baseline,baselineNext); wr(CI,baselineIndex);
    if(!ok || rd(CI)!=baselineIndex || baseline[0][0][0]!=0x10000000u || baseline[0][8][1]!=0x3f000900u)
        return "Stock capture failed";
    for(unsigned b=0;b<4;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++)
        fprintf(f,"V6 STOCK %08lX %08lX\n",(unsigned long)((b<<16)|(p<<8)|k),(unsigned long)baseline[b][p][k]);
    if(!journal(f)) return "Journal failed";
    verticalTrial=true;
    vPhaseOld=rd(VP0);
    fprintf(f,"VPHASE STOCK %08lX target=0003D400\n",(unsigned long)vPhaseOld);
    if(!journal(f)) return "Journal failed";
    uint32_t target[9][3]{};
    for(unsigned p=0;p<9;p++) { if(lanczos) { for(unsigned k=0;k<3;k++) target[p][k]=lanczosWord(6,p,k); } else target[p][1]=(4096u-p*256u)|((p*256u)<<16); }
    disableTimed(); if(rd(EN)!=0) return "Disable failed - reboot";
    wr(TAP,0x305); ok=rd(TAP)==0x305;
    if(ok) { vPhaseTrial=true; wr(VP0,0x3D400u); ok=rd(VP0)==0x3D400u; }
    // Program both vertical banks with the same candidate kernel.
    for(unsigned b=0;b<2 && ok;b++) for(unsigned p=0;p<9 && ok;p++) for(unsigned k=0;k<3 && ok;k++)
        ok=putField((b<<16)|(p<<8)|k,target[p][k],0x80008000u);
    uint32_t now[4][9][4]{}, next[4][9][4]{};
    ok=ok && snapshot(now,next);
    for(unsigned b=0;b<4;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++) {
        uint32_t expected=b<2?target[p][k==3?2:k]:baseline[b][p][k];
        fprintf(f,"V6 TABLE %08lX expected=%08lX got=%08lX\n",(unsigned long)((b<<16)|(p<<8)|k),(unsigned long)expected,(unsigned long)now[b][p][k]);
        if(now[b][p][k]!=expected) ok=false;
    }
    wr(CI,baselineIndex);
    if(!ok || rd(CI)!=baselineIndex)
        return restoreLinear(f)?"V6 mismatch - stock restored":"Stopped - reboot console";
    fprintf(f,"V6 VERIFIED candidate unity=4096\n");
    trialActive=true;
    trialEnd=OSGetTime()+OSMillisecondsToTicks(5000);
    enableTimed(f,"activate");
    if(rd(EN)!=1) return restoreLinear(f)?"Enable failed - restored":"Stopped - reboot console";
    if(rd(VP0)!=0x3D400u) return restoreLinear(f)?"Vertical phase mismatch - restored":"Stopped - reboot console";
    fprintf(f,"VPHASE ACTIVE %08lX\n",(unsigned long)rd(VP0));
    fprintf(f,"V6 ACTIVE taps=%08lX enable=%lu\n",(unsigned long)rd(TAP),(unsigned long)rd(EN)); journal(f);
    return lanczos?"Lanczos 3 vertical ACTIVE":"6-tap vertical linear ACTIVE";
}

static const char* combinedTest(FILE* f,unsigned profile=0) {
    if(phaseTrial || vPhaseTrial || rd(HP0)!=0x2D400u || rd(HP1)!=0x2D400u || rd(VP0)!=0x2D400u || rd(0xFC2065B4u)!=0x00AAAAA0u || rd(0xFC2065C4u)!=0x00AAAAA0u) return "Combined phase guard refused";
    if(rd(EN)!=1 || rd(TAP)!=0x303 || rd(H)!=0 || rd(V)!=0x01000000u || rd(0xFC2065A4u)!=0)
        return "Combined refused: expected stock";
    baselineIndex=rd(CI);
    bool ok=snapshot(baseline,baselineNext); wr(CI,baselineIndex);
    if(!ok || rd(CI)!=baselineIndex || baseline[0][0][0]!=0x10000000u || baseline[2][0][0]!=0x10000000u || baseline[0][8][1]!=0x3f000900u || baseline[2][8][1]!=0x3f000900u)
        return "Combined capture failed";
    uint32_t target[3][9][4]{};
    for(unsigned b=0;b<3;b++) if(!profileTable(b<2?6:8,profile,target[b])) return "Profile coefficient validation failed";
    fprintf(f,"PROFILE %u %s\n",profile,profileName(profile));
    for(unsigned b=0;b<4;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++)
        fprintf(f,"COMBINED STOCK %08lX %08lX\n",(unsigned long)((b<<16)|(p<<8)|k),(unsigned long)baseline[b][p][k]);
    if(!journal(f)) return "Journal failed";
    combinedTrial=true; verticalTrial=false;
    phaseOld0=rd(HP0); phaseOld1=rd(HP1); vPhaseOld=rd(VP0);
    fprintf(f,"COMBINED PHASE STOCK %08lX %08lX %08lX\n",(unsigned long)phaseOld0,(unsigned long)phaseOld1,(unsigned long)vPhaseOld);
    if(!journal(f)) return "Journal failed";
    disableTimed();
    if(rd(EN)!=0) return "Disable failed - reboot";
    wr(TAP,0x705); ok=rd(TAP)==0x705;
    if(ok) { phaseTrial=true; vPhaseTrial=true; wr(HP0,0x4D400u); wr(HP1,0x4D400u); wr(VP0,0x3D400u); ok=rd(HP0)==0x4D400u && rd(HP1)==0x4D400u && rd(VP0)==0x3D400u; }
    for(unsigned b=0;b<3 && ok;b++) for(unsigned p=0;p<9 && ok;p++) for(unsigned k=0;k<(b<2?3u:4u) && ok;k++)
        ok=putField((b<<16)|(p<<8)|k,target[b][p][k],0x80008000u);
    uint32_t now[4][9][4]{}, next[4][9][4]{};
    ok=ok && snapshot(now,next);
    unsigned diffs=0;
    for(unsigned b=0;b<3;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++)
        if(now[b][p][k]!=target[b][p][b<2 && k==3?2:k]) ++diffs;
    wr(CI,baselineIndex);
    if(!ok || diffs || rd(CI)!=baselineIndex) {
        fprintf(f,"COMBINED mismatch=%u\n",diffs);
        return restoreLinear(f)?"Combined mismatch - restored":"Stopped - reboot console";
    }
    trialActive=true;
    enableTimed(f,"combined activate");
    if(rd(EN)!=1) return restoreLinear(f)?"Enable failed - restored":"Stopped - reboot console";
    trialEnd=OSGetTime()+OSMillisecondsToTicks(10000);
    if(rd(HP0)!=0x4D400u || rd(HP1)!=0x4D400u || rd(VP0)!=0x3D400u) return restoreLinear(f)?"Combined phase mismatch - restored":"Stopped - reboot console";
    fprintf(f,"COMBINED PHASE ACTIVE %08lX %08lX %08lX\n",(unsigned long)rd(HP0),(unsigned long)rd(HP1),(unsigned long)rd(VP0));
    fprintf(f,"COMBINED ACTIVE taps=%08lX enable=%lu diffs=%u\n",(unsigned long)rd(TAP),(unsigned long)rd(EN),diffs);
    for(unsigned b=0;b<4;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++)
        fprintf(f,"COMBINED TABLE %08lX expected=%08lX got=%08lX\n",(unsigned long)((b<<16)|(p<<8)|k),(unsigned long)(b<3?target[b][p][b<2 && k==3?2:k]:baseline[b][p][k]),(unsigned long)now[b][p][k]);
    journal(f); geometry(f,"COMBINED_ACTIVE");
    return profileName(profile);
}

// Experimental readback only: do not infer phase units from writable bits.
static const char* phaseProbe(FILE* f) {
    constexpr uintptr_t P0=0xFC2065B8u,P1=0xFC2065BCu;
    if(rd(EN)!=1 || rd(TAP)!=0x303 || rd(P0)!=0x2D400 || rd(P1)!=0x2D400 ||
       rd(H)!=0 || rd(V)!=0x01000000u || rd(0xFC2065A4u)!=0 ||
       rd(0xFC2065B4u)!=0x00AAAAA0u) return "Phase probe refused: stock guard";
    const uint32_t a=rd(P0),b=rd(P1);
    fprintf(f,"PHASE BEGIN %08lX %08lX\n",(unsigned long)a,(unsigned long)b);
    if(!journal(f)) return "Journal failed";
    uint32_t got[2][6]{},other[2][6]{};
    const unsigned bits[]={8,10,12,16,17,18};
    disableTimed();
    if(rd(EN)!=0) return "Disable failed - reboot";
    bool ok=true;
    for(unsigned i=0;i<2 && ok;i++) for(unsigned j=0;j<6 && ok;j++) {
        uintptr_t addr=i?P1:P0;
        uint32_t base=i?b:a;
        wr(addr,base^(1u<<bits[j]));
        got[i][j]=rd(addr); other[i][j]=rd(i?P0:P1);
        wr(P0,a); wr(P1,b);
        ok=rd(P0)==a && rd(P1)==b && rd(TAP)==0x303 && rd(EN)==0;
    }
    if(ok) enableTimed(f,"phase probe");
    ok=ok && rd(EN)==1 && rd(P0)==a && rd(P1)==b;
    for(unsigned i=0;i<2;i++) for(unsigned j=0;j<6;j++)
        fprintf(f,"PHASE TEST reg=%u bit=%u got=%08lX other=%08lX\n",i,bits[j],(unsigned long)got[i][j],(unsigned long)other[i][j]);
    fprintf(f,"PHASE END restored=%u\n",unsigned(ok)); journal(f);
    return ok?"Phase readback complete - stock verified":"Stopped - reboot console";
}

static bool homeCapture(FILE* f,const char* stage) {
    if(!f) return false;
    const uintptr_t regs[]={EN,TAP,H,V,HP0,HP1,VP0,0xFC206584u,0xFC2065A4u,0xFC2065B4u,0xFC2065C4u};
    fprintf(f,"HOME_CAPTURE %s ticks=%llu active=%u phase=%u vphase=%u\n",stage,(unsigned long long)OSGetTime(),unsigned(trialActive),unsigned(phaseTrial),unsigned(vPhaseTrial));
    for(auto a:regs) fprintf(f,"REG %08lX %08lX\n",(unsigned long)a,(unsigned long)rd(a));
    const uint32_t selector=rd(CI);
    uint32_t words[4][9][4]{},next[4][9][4]{};
    bool ok=snapshot(words,next);
    wr(CI,selector);
    ok=ok && rd(CI)==selector;
    fprintf(f,"SELECTOR %08lX ok=%u\n",(unsigned long)selector,unsigned(ok));
    for(unsigned b=0;b<4;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++)
      fprintf(f,"COEFF %u %u %u %08lX %08lX\n",b,p,k,(unsigned long)words[b][p][k],(unsigned long)next[b][p][k]);
    return journal(f)&&ok;
}
// DVO word indices and field definitions: GaryOderNichts/OpenDMCUFirm,
// source/dc_registers.h and source/dvo.c, commit 432e9479a78c49480ff6d1a153c3d5e5a477f05d.
// Convert word indices to the existing Espresso DC byte-address aperture.
// Native DVO bit semantics are a hypothesis until corroborated on hardware.
static bool captureOutputInterfaces(FILE* f) {
    struct Reg { const char* name; unsigned index; };
    static constexpr Reg regs[] = {
        {"DVOA_ENABLE",0x1C20u},{"DVOA_CONFIG",0x1C26u},
        {"DVOB_ENABLE",0x1C30u},{"DVOB_CONFIG",0x1C36u}
    };
    uint32_t samples[2][4]{};
    if(fprintf(f,"DVO_BEGIN READ_ONLY source=OpenDMCUFirm native_semantics=UNVERIFIED\n")<0 || !journal(f)) return false;
    for(unsigned t=0;t<2;t++){
        if(t) OSSleepTicks(OSMillisecondsToTicks(32));
        for(unsigned j=0;j<4;j++){
            const uintptr_t addr=0xFC200000u+4u*regs[j].index;
            // Journal the exact attempted address before touching new MMIO.
            if(fprintf(f,"DVO_READ sample=%u %s index=%04X addr=%08lX\n",t,regs[j].name,regs[j].index,(unsigned long)addr)<0 || !journal(f)) return false;
            samples[t][j]=rd(addr);
            if(fprintf(f,"DVO_VALUE sample=%u %s raw=%08lX\n",t,regs[j].name,(unsigned long)samples[t][j])<0 || !journal(f)) return false;
        }
    }
    for(unsigned port=0;port<2;port++){
        const unsigned j=port*2;
        const uint32_t en=samples[1][j],cfg=samples[1][j+1];
        fprintf(f,"DVO_SUMMARY %s enable=%08lX config=%08lX enabled_bit0=%u encoding_bit8=%u rgb_config_bit2=%u stable=%u\n",
            port?"B":"A",(unsigned long)en,(unsigned long)cfg,unsigned(en&1u),unsigned((en>>8)&1u),
            unsigned((cfg>>2)&1u),unsigned(samples[0][j]==en && samples[0][j+1]==cfg));
    }
    return fprintf(f,"DVO_END\n")>0 && !ferror(f) && journal(f);
}
// Use the validated native TVE probe signatures from QuickResolution's
// experiment/full-rgb-native branch. Only inspect mapped code/data; never call
// TVESetForceRGBMode, TVESetAll, I2C functions or resolution setters.
static bool tveReadWord(FILE* f,const char* name,uint32_t addr,uint32_t& value) {
    const bool valid=addr && !(addr&3u) && OSIsAddressValid(addr);
    if(fprintf(f,"TVE_READ %s addr=%08lX valid=%u\n",name,(unsigned long)addr,unsigned(valid))<0 || !journal(f) || !valid) return false;
    value=rd(addr);
    return fprintf(f,"TVE_WORD %s raw=%08lX\n",name,(unsigned long)value)>0 && journal(f);
}
static uint32_t tveExportImpl(FILE* f,OSDynLoad_Module module,const char* name) {
    void* ptr=nullptr;
    const int32_t rc=OSDynLoad_FindExport(module,OS_DYNLOAD_EXPORT_FUNC,name,&ptr);
    uint32_t addr=static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ptr));
    if(fprintf(f,"TVE_EXPORT %s rc=%ld addr=%08lX\n",name,(long)rc,(unsigned long)addr)<0 || !journal(f) || rc!=0) return 0;
    uint32_t op=0;
    if(!tveReadWord(f,name,addr,op)) return 0;
    if((op&0xFC000002u)==0x48000000u)
        addr+=static_cast<int32_t>((op&0x03FFFFFCu)<<6)>>6;
    return addr && !(addr&3u) && OSIsAddressValid(addr)?addr:0;
}
static bool tveFullPatchVerified=false;
static bool captureNativeHdmi(FILE* f) {
    tveFullPatchVerified=false;
    if(fprintf(f,"TVE_BEGIN READ_ONLY driver_cache_not_physical_signal\n")<0 || !journal(f)) return false;
    OSDynLoad_Module module{};
    const int32_t rc=OSDynLoad_Acquire("tve.rpl",&module);
    if(fprintf(f,"TVE_ACQUIRE rc=%ld\n",(long)rc)<0 || !journal(f) || rc!=0 || !module){
        if(rc==0 && module) OSDynLoad_Release(module);
        return fprintf(f,"TVE_END available=0\n")>0 && journal(f);
    }
    bool captured=false;
    // The original probe used these same relocated instruction signatures on
    // this console. Fail closed on any mismatch; no scanning unknown memory.
    do {
        const uint32_t impl=tveExportImpl(f,module,"TVESetForceRGBMode");
        uint32_t first=0,second=0;
        if(!impl || !tveReadWord(f,"impl0",impl,first) || !tveReadWord(f,"impl1",impl+4,second) ||
           (first&0xFFFF0000u)!=0x3D800000u ||
           ((second&0xFFFF0000u)!=0x906C0000u && (second&0xFFFF0000u)!=0x918C0000u)) break;
        const uint32_t delta=impl-0x020165FCu;
        uint32_t fmtOp=0,aviOp=0;
        if(!tveReadWord(f,"HD_format_instruction",delta+0x020166B4u,fmtOp) ||
           !tveReadWord(f,"HD_AVI_instruction",delta+0x02016944u,aviOp)) break;
        const bool stock=fmtOp==0x39800004u && aviOp==0x39000010u;
        const bool full=fmtOp==0x39800005u && aviOp==0x39000018u;
        fprintf(f,"TVE_PATCH_STATE %s\n",stock?"STOCK":full?"FULL_RGB":"UNKNOWN_OR_MIXED");
        if(!journal(f) || (!stock && !full)) break;
        uint32_t hi=0,lo=0,state=0,status=0;
        if(!tveReadWord(f,"state_lis",delta+0x02000F58u,hi) ||
           !tveReadWord(f,"state_lwz",delta+0x02000F60u,lo) ||
           (hi&0xFFFF0000u)!=0x3C800000u || (lo&0xFFFF0000u)!=0x80840000u) break;
        const uint32_t statePtr=((hi&0xFFFFu)<<16)+static_cast<int16_t>(lo&0xFFFFu);
        if(!tveReadWord(f,"state_pointer",statePtr,state) || !state || state>0xFFFFFF00u ||
           !tveReadWord(f,"state_status",state,status) || status!=6u) break;
        uint32_t in=0,out=0,avi=0;
        if(!tveReadWord(f,"input_format",state+0x78u,in) ||
           !tveReadWord(f,"output_format",state+0x7Cu,out) ||
           !tveReadWord(f,"AVI_packed",state+0xA4u,avi)) break;
        const uint32_t setAll=tveExportImpl(f,module,"TVESetAll");
        uint32_t mhi=0,mlo=0,mode=0;
        bool modeValid=false;
        if(setAll && tveReadWord(f,"mode_lis",setAll+0x28u,mhi) &&
           tveReadWord(f,"mode_lwzu",setAll+0x2Cu,mlo) &&
           (mhi&0xFFFF0000u)==0x3F600000u && (mlo&0xFFFF0000u)==0x841B0000u){
            const uint32_t modeAddr=((mhi&0xFFFFu)<<16)+static_cast<int16_t>(mlo&0xFFFFu)+8u;
            modeValid=tveReadWord(f,"cached_colour_mode",modeAddr,mode);
        }
        fprintf(f,"TVE_SUMMARY in=%lu out=%lu AVI_PB3=%02lX colour_mode_valid=%u colour_mode=%lu patch=%s\n",
            (unsigned long)in,(unsigned long)out,(unsigned long)((avi>>8)&0xFFu),unsigned(modeValid),
            (unsigned long)mode,full?"FULL":"STOCK");
        captured=journal(f);
        tveFullPatchVerified=captured && full;
    } while(false);
    OSDynLoad_Release(module);
    return fprintf(f,"TVE_END available=%u\n",unsigned(captured))>0 && !ferror(f) && journal(f);
}
// Only sample offsets used by dualCapture, chromaProbe and the colour lab.
// No coefficient or LUT data ports. Unknown fields remain raw observations.
static bool dualCapture(FILE* f,const char* stage,bool extended,unsigned seq) {
    static constexpr const char* labels[]={
        "VIEW_START","VIEW_SIZE","RAW_6588","RAW_658C","ENABLE","TAPS",
        "RAW_6598","RAW_659C","RAW_65A0","RAW_65A4","RAW_65A8","RAW_65AC",
        "H_CTRL","H_RATIO","H_PHASE0","H_PHASE1","V_CTRL","V_RATIO",
        "V_PHASE0","UPDATE","RAW_65D0","RAW_65D4","RAW_65D8","SELECTOR",
        "RAW_65DC","CHROMA_MODE","COLOUR_MODE","MATRIX_CTRL","LUT_CTRL",
        "GRPH_ENABLE","GRPH_CONTROL","GRPH_PITCH","GRPH_X_END","GRPH_Y_END",
        "OVL_ENABLE","OVL_CONTROL1","OVL_CONTROL2","OVL_KEY_CONTROL","GRPH_ALPHA","OVL_ALPHA"
    };
    static constexpr uintptr_t extra[]={0x65DC,0x613C,0x6140,0x6380,0x64C0,
        0x6100,0x6104,0x6120,0x6134,0x6138,0x6180,0x6184,0x6188,0x6300,0x6304,0x6308};
    constexpr unsigned count=sizeof(labels)/sizeof(*labels);
    static_assert(count==24+sizeof(extra)/sizeof(*extra));
    static uint32_t base[2][count]{},last[2][count]{},values[2][2][count]{};
    static bool seen[count]{};
    const unsigned n=extended?count:24;
    auto address=[](unsigned bank,unsigned j)->uintptr_t {
        return 0xFC200000u+bank*0x800u+(j<23?0x6580u+j*4u:j==23?0x6578u:extra[j-24]);
    };
    if(!f || fprintf(f,"BEGIN %u %s extended=%u\n",seq,stage,unsigned(extended))<0 || !journal(f)) return false;
    unsigned long long ticks[2]{};
    for(unsigned t=0;t<2;t++){
        if(t) OSSleepTicks(OSMillisecondsToTicks(32));
        ticks[t]=(unsigned long long)OSGetTime();
        for(unsigned j=0;j<n;j++) for(unsigned bank=0;bank<2;bank++)
            values[t][bank][j]=rd(address(bank,j));
    }
    fprintf(f,"DUAL_CAPTURE %s ticks=%llu second=%llu\n",stage,ticks[0],ticks[1]);
    for(unsigned bank=0;bank<2;bank++){
        const auto v=values[1][bank];
        fprintf(f,"PIPE %s viewport=%ux%u H_ratio_raw=%08lX V_ratio_raw=%08lX\n",
            bank?"DRC":"TV",unsigned(v[1]>>16),unsigned(v[1]&65535),(unsigned long)v[13],(unsigned long)v[17]);
    }
    for(unsigned j=0;j<n;j++){
        if(j<23) fprintf(f,"OFFSET %02X TV %08lX %08lX DRC %08lX %08lX\n",j*4,
            (unsigned long)values[0][0][j],(unsigned long)values[1][0][j],
            (unsigned long)values[0][1][j],(unsigned long)values[1][1][j]);
        for(unsigned bank=0;bank<2;bank++){
            uint32_t a=values[0][bank][j],b=values[1][bank][j];
            if(!seen[j]) base[bank][j]=last[bank][j]=b;
            fprintf(f,"MAP %s %08lX %s %08lX %08lX xor32ms=%08lX xorFirst=%08lX xorPrev=%08lX first=%u\n",
                bank?"DRC":"TV",(unsigned long)address(bank,j),labels[j],(unsigned long)a,(unsigned long)b,
                (unsigned long)(a^b),(unsigned long)(base[bank][j]^b),(unsigned long)(last[bank][j]^b),unsigned(!seen[j]));
            last[bank][j]=b;
        }
        seen[j]=true;
    }
    fprintf(f,"SELECTOR TV %08lX DRC %08lX (passive read only)\n",
        (unsigned long)values[1][0][23],(unsigned long)values[1][1][23]);
    if(extended && !captureOutputInterfaces(f)) return false;
    if(extended && !captureNativeHdmi(f)) return false;
    return !ferror(f) && fprintf(f,"END %u\n",seq)>0 && journal(f);
}
// Controlled fingerprint of the M56 colour subsample field, 0x613C.
// The existing log shows zero readback on both native pipes. Test only TV,
// only stock 720p geometry, and one candidate field value (1/2/3) at a time.
// Native Latte field semantics are not assumed verified until visual A/B.
static constexpr uintptr_t TV_CHROMA=0xFC20613Cu;
static bool chromaTrialActive=false,chromaTrialFault=false;
static OSTime chromaTrialDeadline=0;
static uint32_t chromaTrialOwnedMode=0;
static bool chromaTrialMatrixOwned=false;
static bool chromaTrialDigitalOwned=false;
static bool chromaTrialGapOwned=false;
static bool chromaTrialLutOwned=false;
// M76/RS780 D1GRPH_LUT_SEL bit 8 bypasses LUT for 2101010.
// Related chip register map; Latte support must be verified by readback.
static constexpr uintptr_t TV_TRIAL_LUT_SEL=0xFC206108u;
static constexpr uint32_t LUT_SEL_BYPASS=0x100u,LUT_SEL_KNOWN_STOCK_BITS=0x10001u;
static bool chromaTrialBypassOwned=false;
static bool chromaTrialDvoMapOwned=false;
static bool chromaTrialBandOwned=false;
// OpenDMCUFirm D1SCL_VERT_FILTER_CONTROL (0x1970), SCL_BAND_FILTER_BYPASS bit24.
// v0.9.93 traced exact zero stock on both pipes. TV only, no other filter bits touched.
static constexpr uintptr_t TV_TRIAL_BAND=0xFC2065C0u;
static constexpr uint32_t TV_BAND_BYPASS=0x01000000u;
static void writeTrialBand(uint32_t value){
    if(value!=0u && value!=TV_BAND_BYPASS)return;
    *reinterpret_cast<volatile uint32_t*>(TV_TRIAL_BAND)=value;
    asm volatile("eieio; sync" ::: "memory");
}
static bool restoreTrialBand(){
    if(rd(TV_TRIAL_BAND)==TV_BAND_BYPASS)writeTrialBand(0u);
    return rd(TV_TRIAL_BAND)==0u;
}
// OpenDMCUFirm: DVOA_CONFIG word index 0x1C26, DVO_NEW_PIXEL_MAP bit 0.
// Keep encoding, RGB, link/clock/sync bits and every other field unchanged.
static constexpr uintptr_t TV_TRIAL_DVO_MAP=0xFC207098u;
static constexpr uint32_t TV_DVO_MAP_STOCK=0xDu,TV_DVO_MAP_ALT=0xCu;
static void writeTrialDvoMap(uint32_t value){
    if(value!=TV_DVO_MAP_STOCK && value!=TV_DVO_MAP_ALT)return;
    *reinterpret_cast<volatile uint32_t*>(TV_TRIAL_DVO_MAP)=value;
    asm volatile("eieio; sync" ::: "memory");
}
static bool restoreTrialDvoMap(){
    if(rd(TV_TRIAL_DVO_MAP)==TV_DVO_MAP_ALT)writeTrialDvoMap(TV_DVO_MAP_STOCK);
    return rd(TV_TRIAL_DVO_MAP)==TV_DVO_MAP_STOCK;
}
static uint32_t chromaTrialLutSelStock=0u;
static bool lutSelStockValid(uint32_t value){return (value&~LUT_SEL_KNOWN_STOCK_BITS)==0u;}
static void writeTrialLutSel(uint32_t value){
    if(value&~(LUT_SEL_KNOWN_STOCK_BITS|LUT_SEL_BYPASS))return;
    *reinterpret_cast<volatile uint32_t*>(TV_TRIAL_LUT_SEL)=value;
    asm volatile("eieio; sync" ::: "memory");
}
static bool restoreTrialBypass(){
    const uint32_t before=rd(TV_TRIAL_LUT_SEL);
    if(before==(chromaTrialLutSelStock|LUT_SEL_BYPASS))writeTrialLutSel(chromaTrialLutSelStock);
    return rd(TV_TRIAL_LUT_SEL)==chromaTrialLutSelStock;
}
// M56 DC_LUTA_CONTROL: per-channel PWL index exponent 1 (8-bit input),
// exponent 3 (10-bit input). Same 128-entry table, no entry writes.
static constexpr uintptr_t TV_TRIAL_LUT=0xFC2064C0u;
static constexpr uint32_t TV_LUT8=0x00010101u,TV_LUT10=0x00030303u;
static void writeTrialLut(uint32_t value){
    if(value!=TV_LUT8 && value!=TV_LUT10)return;
    *reinterpret_cast<volatile uint32_t*>(TV_TRIAL_LUT)=value;
    asm volatile("eieio; sync" ::: "memory");
}
static bool restoreTrialLut(){
    if(rd(TV_TRIAL_LUT)==TV_LUT10)writeTrialLut(TV_LUT8);
    return rd(TV_TRIAL_LUT)==TV_LUT8;
}
// M56 section 2.7.25: shared DCP -> line buffer chunk gap @ 0x6CBC.
// Default 20bpp/30bpp fields 5/1; digital 32bpp requires 6/4.
// Latte mapping not proven. Require exact stock word before any write.
static constexpr uintptr_t DCP_TRIAL_GAP=0xFC206CBCu;
static constexpr uint32_t DCP_GAP_STOCK=0x15u,DCP_GAP_DIGITAL=0x46u;
static void writeTrialGap(uint32_t value){
    if(value!=DCP_GAP_STOCK && value!=DCP_GAP_DIGITAL)return;
    *reinterpret_cast<volatile uint32_t*>(DCP_TRIAL_GAP)=value;
    asm volatile("eieio; sync" ::: "memory");
}
static bool restoreTrialGap(){
    const uint32_t before=rd(DCP_TRIAL_GAP);
    if(before==DCP_GAP_DIGITAL)writeTrialGap(DCP_GAP_STOCK);
    return rd(DCP_TRIAL_GAP)==DCP_GAP_STOCK;
}
// M56 D1GRPH_CONTROL: 32bpp format bits 10:8, value 1 = ARGB2101010.
// Format 2 doubled the horizontal scanout and is no longer selectable.
// Preserve depth, tiling, address and pitch. Native behavior remains unverified.
static constexpr uintptr_t TV_TRIAL_GRPH=0xFC206104u;
static constexpr uint32_t TV_GRPH_STOCK=0x00100002u, TV_GRPH_RGB10=TV_GRPH_STOCK|0x100u;
// M56 32bpp format 3 is described as 8-bit ARGB2101010.
// Test native interpretation with stock LUT and unchanged 32-bit geometry.
static constexpr uint32_t TV_GRPH_RGB10_8=TV_GRPH_STOCK|0x300u;
static uint32_t chromaTrialOwnedGraphics=TV_GRPH_STOCK;
static void writeTrialGraphics(uint32_t value){
    if(value!=TV_GRPH_STOCK && value!=TV_GRPH_RGB10 && value!=TV_GRPH_RGB10_8)return;
    *reinterpret_cast<volatile uint32_t*>(TV_TRIAL_GRPH)=value;
    asm volatile("eieio; sync" ::: "memory");
}
static bool restoreTrialGraphics(){
    const uint32_t before=rd(TV_TRIAL_GRPH);
    if(before==chromaTrialOwnedGraphics && before!=TV_GRPH_STOCK)writeTrialGraphics(TV_GRPH_STOCK);
    return rd(TV_TRIAL_GRPH)==TV_GRPH_STOCK;
}
// Existing QuickResolution TV matrix path uses 0x6380 + 12 coefficient words
// and Q16 coefficients (rows normalized to 65536 in the production filter).
// Identity is a routing candidate: no intentional gain, offset or saturation.
static constexpr uintptr_t TV_TRIAL_MATRIX=0xFC206380u;
static constexpr uint32_t trialMatrixValue(unsigned i){return i==0?1u:(i==1||i==6||i==11)?0x10000u:0u;}
static bool trialMatrixMatches(bool identity){
    for(unsigned i=0;i<13;i++)if(rd(TV_TRIAL_MATRIX+4u*i)!=(identity?trialMatrixValue(i):0u))return false;
    return rd(0xFC206140u)==0u;
}
static void writeTrialMatrix(unsigned i,uint32_t value){
    if(!(i==0||i==1||i==6||i==11) || (value!=0u && value!=trialMatrixValue(i)))return;
    *reinterpret_cast<volatile uint32_t*>(TV_TRIAL_MATRIX+4u*i)=value;
    asm volatile("eieio; sync" ::: "memory");
}
static bool restoreTrialMatrix(){
    // Recognize only stock or our own values, including partial writes.
    if(rd(0xFC206140u)!=0u)return false;
    for(unsigned i=0;i<13;i++){
        const uint32_t v=rd(TV_TRIAL_MATRIX+4u*i);
        if(v!=0u && v!=trialMatrixValue(i))return false;
    }
    writeTrialMatrix(0,0);writeTrialMatrix(1,0);writeTrialMatrix(6,0);writeTrialMatrix(11,0);
    return trialMatrixMatches(false);
}
// OpenDMCUFirm D1CRTC_STATUS_POSITION index 0x1828, low 13 bits
// vertical count. Its native DVO enable routine synchronizes at count 2.
// Wait for a witnessed counter wrap, never assume a constant zero is vblank.
static constexpr uintptr_t TV_CRTC_POSITION=0xFC2060A0u;
static bool waitTvFrameBoundary(uint32_t& position) {
    const OSTime until=OSGetTime()+OSMillisecondsToTicks(50);
    bool sawActive=false;
    do {
        position=rd(TV_CRTC_POSITION);
        const uint32_t line=position&0x1FFFu;
        if(line>3u && line<8191u)sawActive=true;
        else if(sawActive && line<=3u)return true;
    } while(OSGetTime()<until);
    return false;
}
static bool snapshotChromaTrial(FILE* f,const char* stage) {
    if(!f)return false;
    // Read two banks without touching indexed ports or triggering a screen flip.
    const uint32_t tvChroma=rd(TV_CHROMA),drcChroma=rd(0xFC20693Cu);
    const uint32_t tvDvo=rd(0xFC207080u),drcDvo=rd(0xFC2070C0u);
    const uint32_t tvCfg=rd(0xFC207098u),drcCfg=rd(0xFC2070D8u);
    const uint32_t tvGrph=rd(0xFC206104u),drcGrph=rd(0xFC206904u);
    const uint32_t tvScl=rd(EN),drcScl=rd(D2+0x10);
    const uint32_t tvMatrix=rd(0xFC206380u),drcMatrix=rd(0xFC206B80u);
    return fprintf(f,"CHROMA_ACTIVE_SNAPSHOT %s TV_chroma=%08lX DRC_chroma=%08lX TV_DVO=%08lX DRC_DVO=%08lX TV_cfg=%08lX DRC_cfg=%08lX TV_GRPH=%08lX DRC_GRPH=%08lX TV_scaler=%08lX DRC_scaler=%08lX TV_matrix=%08lX DRC_matrix=%08lX\n",
        stage,(unsigned long)tvChroma,(unsigned long)drcChroma,(unsigned long)tvDvo,(unsigned long)drcDvo,
        (unsigned long)tvCfg,(unsigned long)drcCfg,(unsigned long)tvGrph,(unsigned long)drcGrph,
        (unsigned long)tvScl,(unsigned long)drcScl,(unsigned long)tvMatrix,(unsigned long)drcMatrix)>0 && journal(f);
}
static void writeTvChromaTrial(uint32_t value) {
    if(value>3u)return;
    *reinterpret_cast<volatile uint32_t*>(TV_CHROMA)=value;
    asm volatile("eieio; sync" ::: "memory");
}
static bool stopChromaTrial(FILE* f,const char* reason,bool frameSync=false) {
    if(!chromaTrialActive)return !chromaTrialFault;
    const uint32_t before=rd(TV_CHROMA);
    // Do not clobber an unexpected value owned by another display client.
    uint32_t pos=0;
    bool synced=false;
    if(frameSync)synced=waitTvFrameBoundary(pos);
    // Restore even if boundary polling fails; never leave trial active.
    const bool bandOK=!chromaTrialBandOwned || restoreTrialBand();
    const bool mapOK=!chromaTrialDvoMapOwned || restoreTrialDvoMap();
    const bool matrixOK=!chromaTrialMatrixOwned || restoreTrialMatrix();
    const bool digitalOK=!chromaTrialDigitalOwned || restoreTrialGraphics();
    const bool lutOK=!chromaTrialLutOwned || restoreTrialLut();
    const bool bypassOK=!chromaTrialBypassOwned || restoreTrialBypass();
    const bool gapOK=!chromaTrialGapOwned || restoreTrialGap();
    if(chromaTrialOwnedMode && before==chromaTrialOwnedMode && rd(TV_CHROMA)==chromaTrialOwnedMode)
        writeTvChromaTrial(0u);
    const uint32_t after=rd(TV_CHROMA);
    chromaTrialActive=false;
    chromaTrialOwnedMode=0;
    chromaTrialMatrixOwned=false;
    chromaTrialDigitalOwned=false;
    chromaTrialOwnedGraphics=TV_GRPH_STOCK;
    chromaTrialGapOwned=false;
    chromaTrialLutOwned=false;
    chromaTrialBypassOwned=false;
    chromaTrialDvoMapOwned=false;
    chromaTrialBandOwned=false;
    rgb10Packing=0;
    rgb10Raw8=false;
    tvGridShift=0;
    chromaTrialFault=after!=0u || !matrixOK || !digitalOK || !gapOK || !lutOK || !bypassOK || !mapOK || !bandOK;
    if(f){fprintf(f,"BAND_RESTORE verified=%u raw=%08lX\n",unsigned(bandOK),(unsigned long)rd(TV_TRIAL_BAND));journal(f);}
    if(f){fprintf(f,"RGB10_DVO_MAP_RESTORE verified=%u raw=%08lX\n",unsigned(mapOK),(unsigned long)rd(TV_TRIAL_DVO_MAP));journal(f);}
    if(f){fprintf(f,"RGB10_BYPASS_RESTORE verified=%u raw=%08lX\n",unsigned(bypassOK),(unsigned long)rd(TV_TRIAL_LUT_SEL));journal(f);}
    if(f){fprintf(f,"RGB10_LUT_RESTORE verified=%u raw=%08lX\n",unsigned(lutOK),(unsigned long)rd(TV_TRIAL_LUT));journal(f);}
    if(f){fprintf(f,"CHROMA_GAP_RESTORE verified=%u raw=%08lX\n",unsigned(gapOK),(unsigned long)rd(DCP_TRIAL_GAP));journal(f);}
    if(f){fprintf(f,"CHROMA_GRAPHICS_RESTORE verified=%u raw=%08lX\n",unsigned(digitalOK),(unsigned long)rd(TV_TRIAL_GRPH));journal(f);}
    if(f){fprintf(f,"CHROMA_MATRIX_RESTORE verified=%u\n",unsigned(matrixOK));journal(f);}
    if(f){fprintf(f,"CHROMA_TRIAL_RESTORE reason=%s before=%08lX after=%08lX verified=%u synced=%u pos=%08lX\n",
        reason,(unsigned long)before,(unsigned long)after,unsigned(!chromaTrialFault),unsigned(synced),(unsigned long)pos);journal(f);}
    return !chromaTrialFault;
}
// Passive trace of validated display controls and documented Wii U CRTC/DEINT
// registers. No indexed coefficient/LUT data ports, interrupt ACKs or blind MMIO sweep.
static bool haloTraceRunning=false;
static OSTime haloWriteTime=0;
static const char* haloStage="STOCK";
static bool captureHaloRegisters(FILE* f,const char* point){
    if(!f)return false;
    static constexpr uintptr_t pipeOffsets[]={
        0x6000,0x6004,0x6008,0x6020,0x6024,0x6028,0x6080,0x6084,0x6098,0x60A0,0x60E0,0x60EC,
        0x6100,0x6104,0x6108,0x6120,0x6134,0x6138,0x613C,0x6140,0x6144,
        0x6180,0x6184,0x6188,0x6300,0x6304,0x6308,
        0x6380,0x6384,0x6388,0x638C,0x6390,0x6394,0x6398,0x639C,0x63A0,0x63A4,0x63A8,0x63AC,0x63B0,
        0x64C0,0x64C4,0x64C8,0x64CC,0x64D0,0x64D4,0x64D8,
        0x6578,0x6580,0x6584,0x6588,0x658C,0x6590,0x6594,0x6598,0x659C,
        0x65A0,0x65A4,0x65A8,0x65AC,0x65B0,0x65B4,0x65B8,0x65BC,
        0x65C0,0x65C4,0x65C8,0x65CC,0x65D0,0x65D4,0x65D8,0x65DC
    };
    static constexpr uintptr_t commonOffsets[]={
        0x58A0,0x58C0,0x58C4,0x58C8, // OpenDMCUFirm DEINT config/timing
        0x66E8,0x66F0,0x66F4,0x66FC,0x6C80,0x6C84,0x6C90, // existing CRC checkpoints (read-only)
        0x6CBC,0x7080,0x7098,0x70C0,0x70D8, // gap, DVO A/B
        0x7E30,0x7EE0 // DVO A/B data masks (OpenDMCUFirm)
    };
    constexpr unsigned n=sizeof(pipeOffsets)/sizeof(*pipeOffsets),m=sizeof(commonOffsets)/sizeof(*commonOffsets);
    uint32_t p[2][n]{},g[m]{};
    const OSTime now=OSGetTime();
    // Read the whole snapshot first; no SD I/O between register reads.
    for(unsigned bank=0;bank<2;bank++)for(unsigned i=0;i<n;i++)p[bank][i]=rd(0xFC200000u+bank*0x800u+pipeOffsets[i]);
    for(unsigned i=0;i<m;i++)g[i]=rd(0xFC200000u+commonOffsets[i]);
    if(fprintf(f,"HALO_SNAPSHOT stage=%s point=%s ticks=%llu since_write_ms=%llu\n",haloStage,point,(unsigned long long)now,(unsigned long long)(haloWriteTime?OSTicksToMilliseconds(now-haloWriteTime):0))<0)return false;
    for(unsigned bank=0;bank<2;bank++)for(unsigned i=0;i<n;i++)
        fprintf(f,"HALO_REG %s %08lX %08lX\n",bank?"DRC":"TV",(unsigned long)(0xFC200000u+bank*0x800u+pipeOffsets[i]),(unsigned long)p[bank][i]);
    for(unsigned i=0;i<m;i++)fprintf(f,"HALO_REG COMMON %08lX %08lX\n",(unsigned long)(0xFC200000u+commonOffsets[i]),(unsigned long)g[i]);
    for(unsigned bank=0;bank<2;bank++){
        const uint32_t en=rd(0xFC206590u+bank*0x800u),v=rd(0xFC2065C0u+bank*0x800u);
        fprintf(f,"HALO_FILTER %s scl_en=%08lX vert_ctl=%08lX band_bypass_bit24=%u\n",bank?"DRC":"TV",(unsigned long)en,(unsigned long)v,unsigned((v>>24)&1u));
    }
    return fprintf(f,"HALO_SNAPSHOT_END\n")>0 && !ferror(f);
}
static bool startChromaTrial(FILE* f,uint32_t candidate,bool digital=false,bool gap=false,bool lut=false,bool format3=false,bool bypass=false,bool alternateMap=false,bool band=false) {
    const bool identity=false; // prior experiment retained but not selected
    if(band && (!digital || !bypass || alternateMap || candidate!=2u || rd(TV_TRIAL_BAND)!=0u)){
        if(f){fprintf(f,"BAND_REFUSED unexpected state raw=%08lX\n",(unsigned long)rd(TV_TRIAL_BAND));journal(f);}
        return false;
    }
    if(!f || chromaTrialActive || chromaTrialFault || candidate>3u || (!digital && candidate==0u) || gap || (digital && !rgb10Packing) || (lut && (!digital || candidate!=0u)) || (format3 && (!digital || lut || candidate!=0u)) || (bypass && (!digital || lut || format3 || candidate==1u)) || (alternateMap && (!bypass || (candidate!=0u && candidate!=2u))))return false;
    const uint32_t targetGraphics=format3?TV_GRPH_RGB10_8:TV_GRPH_RGB10;
    AVMTvResolution mode{};
    AVMTvAspectRatio aspect{};
    TVEPort port{};
    const bool avm=AVMGetTVScanMode(&mode) && AVMGetTVAspectRatio(&aspect) && AVMGetCurrentPort(&port);
    const uint32_t old=rd(TV_CHROMA),en=rd(EN),dvo=rd(0xFC207080u),cfg=rd(0xFC207098u),matrix=rd(0xFC206380u);
    fprintf(f,"CHROMA_TRIAL_PREFLIGHT avm=%u mode=%u aspect=%u port=%u chroma=%08lX scaler=%08lX dvo=%08lX config=%08lX matrix=%08lX pattern=%u\n",
        unsigned(avm),unsigned(mode),unsigned(aspect),unsigned(port),(unsigned long)old,(unsigned long)en,
        (unsigned long)dvo,(unsigned long)cfg,(unsigned long)matrix,patternPage);
    fprintf(f,"CHROMA_GAP_PREFLIGHT raw=%08lX requested=%u\n",(unsigned long)rd(DCP_TRIAL_GAP),unsigned(gap));
    if(gap && rd(DCP_TRIAL_GAP)!=DCP_GAP_STOCK){
        fprintf(f,"CHROMA_GAP_REFUSED unexpected stock word\n");journal(f);return false;
    }
    fprintf(f,"RGB10_LUT_PREFLIGHT raw=%08lX requested=%u\n",(unsigned long)rd(TV_TRIAL_LUT),unsigned(lut));
    const uint32_t selStock=rd(TV_TRIAL_LUT_SEL);
    fprintf(f,"RGB10_BYPASS_PREFLIGHT raw=%08lX requested=%u\n",(unsigned long)selStock,unsigned(bypass));
    if(bypass && !lutSelStockValid(selStock)){fprintf(f,"RGB10_BYPASS_REFUSED unexpected stock word\n");journal(f);return false;}
    if(digital && rd(TV_TRIAL_LUT)!=TV_LUT8){fprintf(f,"RGB10_LUT_REFUSED unexpected stock LUT\n");journal(f);return false;}
    if(!journal(f) || !avm || mode!=AVM_TV_RESOLUTION_720P || aspect!=AVM_TV_ASPECT_RATIO_16_9 ||
       port!=TVE_PORT_HDMI || old!=0 || en!=0 || dvo!=1 || cfg!=0xDu || matrix!=0 ||
       (patternPage!=1 && patternPage!=3 && patternPage!=4 && patternPage!=5 && patternPage!=6 && patternPage!=7 && patternPage!=8 && patternPage!=9) || (identity && !trialMatrixMatches(false)) ||
       (digital && (rd(TV_TRIAL_GRPH)!=TV_GRPH_STOCK || rd(0xFC206100u)!=1u))) {
        fprintf(f,"CHROMA_TRIAL_REFUSED stock 720p RGB and chroma/impulse pattern required\n");journal(f);return false;
    }
    if(fprintf(f,"CHROMA_TRIAL_BEGIN TV_GRAPHICS baseline=0 candidate=%u rgb10=%u packing=%u format3=%u lut10=%u bypass=%u alternate_map=%u timeout_ms=10000\n",unsigned(candidate),unsigned(digital),rgb10Packing,unsigned(format3),unsigned(lut),unsigned(bypass),unsigned(alternateMap))<0 || !journal(f))return false;
    if(patternPage==4){
        for(unsigned row=0;row<4;row++)for(unsigned col=0;col<3;col++){
            constexpr unsigned w=1280,hh=720-72;
            const unsigned x0=(col*w+2)/3,x1=((col+1)*w+2)/3;
            const unsigned y0=72+(row*hh+3)/4,y1=72+((row+1)*hh+3)/4;
            const bool horizontal=row>=2;
            const unsigned base=horizontal?y0:x0,extent=horizontal?(y1-y0):(x1-x0);
            const unsigned even=(base+extent/4)&~1u,odd=((base+3*extent/4)&~1u)|1u;
            fprintf(f,"PHASE_TV %s %s width=%u even=%u odd=%u\n",horizontal?"H":"V",(row&1u)?"GREEN":"MAGENTA",1u<<col,even,odd);
        }
        if(!journal(f))return false;
    }
    if(patternPage==5){
        for(unsigned col=0;col<8;col++){
            const unsigned x0=col*160,cw=160;
            fprintf(f,"PACK_TV col=%u RGBA_FF=%08lX RGBA_00=%08lX impulses_even=%u,%u,%u impulses_odd=%u,%u,%u\n",
                col,(unsigned long)packingRGB[col],(unsigned long)(packingRGB[col]&0xFFFFFF00u),
                x0+cw/4,x0+cw/2,x0+cw*3/4,x0+cw/4+1,x0+cw/2+1,x0+cw*3/4+1);
        }
        if(!journal(f))return false;
    }
    if(patternPage==6){
        fprintf(f,"PAIR_TV source_words=640 expected_pixels=1280 rows=RGB565,SWAP16HALVES,SWAP_BYTES,BGR565,YUYV,UYVY\n");
        for(unsigned row=0;row<6;row++){
            const unsigned y=72+row*108+20;
            for(unsigned col=0;col<8;col++)
                fprintf(f,"PAIR_TV row=%u col=%u word=%08lX\n",row,col,(unsigned long)pairedProbeWord(col*80+20,y,1280,720));
        }
        if(!journal(f))return false;
    }
    if(patternPage==7){
        fprintf(f,"RGB10_LAYOUT_TV rows=ARGB,ARGB_BSWAP,ABGR,ABGR_BSWAP,RGBA,RGBA_BSWAP,BGRA,BGRA_BSWAP then same eight inverted\n");
        for(unsigned layout=1;layout<=16;layout++)
            for(unsigned col=0;col<10;col++)
                fprintf(f,"RGB10_LAYOUT row=%u col=%u word=%08lX\n",layout,col,(unsigned long)packRGB10(col<8?packingRGB[col]:chartGrey(col==8?73:29),layout));
        if(!journal(f))return false;
    }
    if(patternPage==8){
        fprintf(f,"CODE_CAL_TV rows=8_full,4_full,8_high8,8_low8,8_reverse10,8_rotate_left2,8_rotate_right2,4_high8,4_low8,4_reverse10,raw_RGBA,raw_swap\n");
        static constexpr unsigned greys[]={0,16,32,64,128,192,235,255};
        static constexpr uint32_t mids[]={0x804020FFu,0x208040FFu,0x402080FFu,0x80C040FFu};
        for(unsigned row=0;row<12;row++)for(unsigned col=0;col<12;col++){
            const uint32_t rgba=col<8?chartGrey(greys[col]):mids[col-8];
            fprintf(f,"CODE_CAL row=%u col=%u rgba=%08lX word=%08lX\n",row+1,col+1,(unsigned long)rgba,(unsigned long)packCalibration(rgba,row));
        }
        if(!journal(f))return false;
    }
    if(!snapshotChromaTrial(f,"BEFORE"))return false;
    uint32_t pos=0;
    if(!waitTvFrameBoundary(pos)){
        fprintf(f,"CHROMA_TRIAL_REFUSED frame counter did not reach boundary pos=%08lX\n",(unsigned long)pos);journal(f);return false;
    }
    // No draw or storage operation between the boundary observation and write.
    if(rd(TV_CHROMA)!=0u || (band && rd(TV_TRIAL_BAND)!=0u) || (identity && !trialMatrixMatches(false)) ||
       (digital && (rd(TV_TRIAL_GRPH)!=TV_GRPH_STOCK || rd(0xFC206100u)!=1u)) ||
       (gap && rd(DCP_TRIAL_GAP)!=DCP_GAP_STOCK) || (digital && rd(TV_TRIAL_LUT)!=TV_LUT8) || (bypass && rd(TV_TRIAL_LUT_SEL)!=selStock) || (alternateMap && (rd(TV_TRIAL_DVO_MAP)!=TV_DVO_MAP_STOCK || rd(0xFC207080u)!=1u)))return false;
    chromaTrialOwnedMode=candidate;
    chromaTrialMatrixOwned=identity;
    chromaTrialDigitalOwned=digital;
    chromaTrialOwnedGraphics=digital?targetGraphics:TV_GRPH_STOCK;
    chromaTrialGapOwned=gap;
    chromaTrialLutOwned=lut;
    chromaTrialLutSelStock=selStock;
    chromaTrialBypassOwned=bypass;
    chromaTrialDvoMapOwned=alternateMap;
    chromaTrialBandOwned=band;
    chromaTrialActive=true;
    chromaTrialDeadline=OSGetTime()+OSMillisecondsToTicks(10000);
    if(identity){writeTrialMatrix(1,0x10000u);writeTrialMatrix(6,0x10000u);writeTrialMatrix(11,0x10000u);writeTrialMatrix(0,1u);}
    if(gap){
        writeTrialGap(DCP_GAP_DIGITAL);
        if(rd(DCP_TRIAL_GAP)!=DCP_GAP_DIGITAL){stopChromaTrial(f,"gap_write_failed",true);return false;}
    }
    if(digital)writeTrialGraphics(targetGraphics);
    if(lut)writeTrialLut(TV_LUT10);
    if(bypass)writeTrialLutSel(selStock|LUT_SEL_BYPASS);
    if(candidate)writeTvChromaTrial(candidate);
    if(alternateMap)writeTrialDvoMap(TV_DVO_MAP_ALT);
    if(band)writeTrialBand(TV_BAND_BYPASS);
    if(haloTraceRunning){
        haloWriteTime=OSGetTime();
        if(!captureHaloRegisters(f,"IMMEDIATE")){stopChromaTrial(f,"halo_log_failed",true);return false;}
    }
    const uint32_t observed=rd(TV_CHROMA);
    fprintf(f,"CHROMA_TRIAL_READBACK %08lX boundary_pos=%08lX\n",(unsigned long)observed,(unsigned long)pos);
    const bool identityOK=!identity || trialMatrixMatches(true);
    fprintf(f,"CHROMA_MATRIX_READBACK enabled=%u verified=%u\n",unsigned(identity),unsigned(identityOK));
    const bool graphicsOK=!digital || rd(TV_TRIAL_GRPH)==targetGraphics;
    fprintf(f,"CHROMA_GRAPHICS_READBACK rgb10=%u raw=%08lX verified=%u\n",unsigned(digital),(unsigned long)rd(TV_TRIAL_GRPH),unsigned(graphicsOK));
    const bool gapOK=!gap || rd(DCP_TRIAL_GAP)==DCP_GAP_DIGITAL;
    fprintf(f,"CHROMA_GAP_READBACK requested=%u raw=%08lX verified=%u\n",unsigned(gap),(unsigned long)rd(DCP_TRIAL_GAP),unsigned(gapOK));
    const bool lutOK=!digital || rd(TV_TRIAL_LUT)==(lut?TV_LUT10:TV_LUT8);
    fprintf(f,"RGB10_LUT_READBACK requested=%u raw=%08lX verified=%u\n",unsigned(lut),(unsigned long)rd(TV_TRIAL_LUT),unsigned(lutOK));
    const bool bypassOK=!bypass || rd(TV_TRIAL_LUT_SEL)==(selStock|LUT_SEL_BYPASS);
    fprintf(f,"RGB10_BYPASS_READBACK requested=%u raw=%08lX verified=%u\n",unsigned(bypass),(unsigned long)rd(TV_TRIAL_LUT_SEL),unsigned(bypassOK));
    const bool bandOK=!band || rd(TV_TRIAL_BAND)==TV_BAND_BYPASS;
    fprintf(f,"BAND_READBACK requested=%u raw=%08lX verified=%u\n",unsigned(band),(unsigned long)rd(TV_TRIAL_BAND),unsigned(bandOK));
    const bool mapOK=!alternateMap || rd(TV_TRIAL_DVO_MAP)==TV_DVO_MAP_ALT;
    fprintf(f,"RGB10_DVO_MAP_READBACK requested=%u raw=%08lX verified=%u\n",unsigned(alternateMap),(unsigned long)rd(TV_TRIAL_DVO_MAP),unsigned(mapOK));
    if(!journal(f) || observed!=candidate || !identityOK || !graphicsOK || !gapOK || !lutOK || !bypassOK || !mapOK || !bandOK){stopChromaTrial(f,"write_or_log_failed");return false;}
    OSSleepTicks(OSMillisecondsToTicks(50));
    if(haloTraceRunning && !captureHaloRegisters(f,"AFTER_50MS_WAIT")){stopChromaTrial(f,"halo_log_failed",true);return false;}
    if(!snapshotChromaTrial(f,"ACTIVE_STATIC") || (band && rd(TV_TRIAL_BAND)!=TV_BAND_BYPASS) || rd(TV_CHROMA)!=candidate || (identity && !trialMatrixMatches(true)) ||
       (digital && rd(TV_TRIAL_GRPH)!=targetGraphics) || (gap && rd(DCP_TRIAL_GAP)!=DCP_GAP_DIGITAL) || (digital && rd(TV_TRIAL_LUT)!=(lut?TV_LUT10:TV_LUT8)) || (bypass && rd(TV_TRIAL_LUT_SEL)!=(selStock|LUT_SEL_BYPASS)) || (alternateMap && rd(TV_TRIAL_DVO_MAP)!=TV_DVO_MAP_ALT)){
        stopChromaTrial(f,"active_readback_failed",true);return false;
    }
    return true;
}
// M56 DCP CRC: source 0 DCP->LB, 1/2 graphics input halves.
// Related controller diagnostic; guard idle ownership and restore original mask.
static constexpr uintptr_t PAIR_CRC_CONTROL=0xFC206C80u,PAIR_CRC_MASK=0xFC206C84u,PAIR_CRC_LAST=0xFC206C90u;
static void pairCrcWrite(uintptr_t addr,uint32_t value){
    *reinterpret_cast<volatile uint32_t*>(addr)=value;
    asm volatile("eieio; sync" ::: "memory");
}
// Related Xenos/AVIVO register table: SCL CRC words 0x19BA, 0x19BC-0x19BF.
// Latte compatibility and selector semantics are experimental. Only selectors
// zero and one are probed; output timing, memory geometry and scaler enable stay unchanged.
static constexpr uintptr_t SCL_CRC_EN=0xFC2066E8u,SCL_CRC_SEL=0xFC2066F0u,SCL_CRC_MASK=0xFC2066F4u,SCL_CRC_LAST=0xFC2066FCu;
static bool captureDownstreamCrc(FILE* f,unsigned mode,unsigned sample){
    const uint32_t en=rd(SCL_CRC_EN),sel=rd(SCL_CRC_SEL),mask=rd(SCL_CRC_MASK);
    fprintf(f,"SCL_CRC_PREFLIGHT mode=%u sample=%u en=%08lX sel=%08lX mask=%08lX\n",mode,sample,(unsigned long)en,(unsigned long)sel,(unsigned long)mask);
    if(!journal(f))return false;
    if(en!=0u || sel>1u){fprintf(f,"SCL_CRC_SKIPPED unknown or occupied state\n");return journal(f);}
    bool restored=true;
    for(unsigned src=0;src<2;src++){
        if(rd(SCL_CRC_EN)!=0u || rd(SCL_CRC_SEL)!=sel || rd(SCL_CRC_MASK)!=mask){restored=false;break;}
        fprintf(f,"SCL_CRC_BEGIN mode=%u sample=%u source=%u\n",mode,sample,src);
        if(!journal(f))return false;
        pairCrcWrite(SCL_CRC_SEL,src);
        pairCrcWrite(SCL_CRC_MASK,0xFFFFFFFFu);
        const bool prepared=rd(SCL_CRC_SEL)==src && rd(SCL_CRC_MASK)==0xFFFFFFFFu;
        bool enabled=false;
        if(prepared){
            pairCrcWrite(SCL_CRC_EN,1u);
            enabled=rd(SCL_CRC_EN)==1u;
        }
        uint32_t a=0,b=0,d=0;
        if(enabled){
            OSSleepTicks(OSMillisecondsToTicks(100));a=rd(SCL_CRC_LAST);
            OSSleepTicks(OSMillisecondsToTicks(34));b=rd(SCL_CRC_LAST);
            OSSleepTicks(OSMillisecondsToTicks(34));d=rd(SCL_CRC_LAST);
        }
        if(rd(SCL_CRC_EN)==1u)pairCrcWrite(SCL_CRC_EN,0u);
        if(rd(SCL_CRC_EN)==0u && rd(SCL_CRC_SEL)==src)pairCrcWrite(SCL_CRC_SEL,sel);
        if(rd(SCL_CRC_EN)==0u && rd(SCL_CRC_MASK)==0xFFFFFFFFu)pairCrcWrite(SCL_CRC_MASK,mask);
        restored=rd(SCL_CRC_EN)==0u && rd(SCL_CRC_SEL)==sel && rd(SCL_CRC_MASK)==mask;
        fprintf(f,"SCL_CRC_RESULT mode=%u sample=%u source=%u accepted=%u a=%08lX b=%08lX c=%08lX stable=%u restored=%u\n",mode,sample,src,unsigned(enabled),(unsigned long)a,(unsigned long)b,(unsigned long)d,unsigned(enabled && a==b && b==d),unsigned(restored));
        if(!journal(f))return false;
        if(!restored)break;
    }
    if(!restored)chromaTrialFault=true;
    return restored;
}
static bool capturePairCrc(FILE* f,unsigned mode,unsigned sample){
    if(rd(PAIR_CRC_CONTROL)!=0u){fprintf(f,"PAIR_CRC_REFUSED busy control=%08lX\n",(unsigned long)rd(PAIR_CRC_CONTROL));journal(f);return false;}
    const uint32_t saved=rd(PAIR_CRC_MASK);
    bool ok=true;
    for(unsigned src=0;src<3 && ok;src++){
        if(rd(PAIR_CRC_CONTROL)!=0u){ok=false;break;}
        const uint32_t ctrl=1u|(src<<2);
        if(fprintf(f,"PAIR_CRC_BEGIN mode=%u sample=%u source=%u mask_stock=%08lX\n",mode,sample,src,(unsigned long)saved)<0 || !journal(f)){ok=false;break;}
        pairCrcWrite(PAIR_CRC_MASK,0xFFFFFFFFu);
        if(rd(PAIR_CRC_MASK)!=0xFFFFFFFFu){ok=false;break;}
        pairCrcWrite(PAIR_CRC_CONTROL,ctrl);
        if(rd(PAIR_CRC_CONTROL)!=ctrl){ok=false;break;}
        OSSleepTicks(OSMillisecondsToTicks(100));
        const uint32_t a=rd(PAIR_CRC_LAST);
        OSSleepTicks(OSMillisecondsToTicks(35));
        const uint32_t b=rd(PAIR_CRC_LAST);
        const bool owned=rd(PAIR_CRC_CONTROL)==ctrl;
        if(owned)pairCrcWrite(PAIR_CRC_CONTROL,0u);
        ok=owned && rd(PAIR_CRC_CONTROL)==0u;
        fprintf(f,"PAIR_CRC_RESULT mode=%u sample=%u source=%u a=%08lX b=%08lX stable=%u restored=%u\n",mode,sample,src,(unsigned long)a,(unsigned long)b,unsigned(a==b),unsigned(ok));
        ok=journal(f) && ok;
    }
    if(rd(PAIR_CRC_CONTROL)==0u && rd(PAIR_CRC_MASK)==0xFFFFFFFFu)pairCrcWrite(PAIR_CRC_MASK,saved);
    const bool restored=rd(PAIR_CRC_CONTROL)==0u && rd(PAIR_CRC_MASK)==saved;
    fprintf(f,"PAIR_CRC_RESTORE ok=%u\n",unsigned(restored));journal(f);
    if(!restored)chromaTrialFault=true;
    return ok && restored;
}
int main() {
    ProcUIInitEx(save_callback,nullptr);
    OSScreenInit();
    void* tv=memalign(0x100,OSScreenGetBufferSizeEx(SCREEN_TV));
    void* drc=memalign(0x100,OSScreenGetBufferSizeEx(SCREEN_DRC));
    if (!tv || !drc) { free(tv); free(drc); OSScreenShutdown(); ProcUIShutdown(); return 1; }
    OSScreenSetBufferEx(SCREEN_TV,tv);
    OSScreenSetBufferEx(SCREEN_DRC,drc);
    OSScreenEnableEx(SCREEN_TV,TRUE);
    OSScreenEnableEx(SCREEN_DRC,TRUE);
    bool mounted=WHBMountSdCard();
    FILE* f=nullptr;
    if (mounted && WHBGetSdCardMountPath()) {
        char path[512];
        int n=snprintf(path,sizeof(path),"%s/scaler-probe.txt",WHBGetSdCardMountPath());
        if(n>0 && n<(int)sizeof(path)) f=fopen(path,"a");
    }
    bool ready=f && fprintf(f,"\nScalerProbe v0.9.94 BAND FILTER A/B\n")>0 && journal(f);
    bool running=true,foreground=false,prePacked=false;
    unsigned captures=0;
    unsigned crcStep=0;bool crcRun=false;
    unsigned haloStep=0;
    while(running) {
      switch(ProcUIProcessMessages(TRUE)){
      case PROCUI_STATUS_IN_FOREGROUND:{
        VPADStatus pad{}; VPADReadError err;
        bool input=VPADRead(VPAD_CHAN_0,&pad,1,&err)>0 && err==VPAD_READ_SUCCESS;
        if(haloTraceRunning){
          if(input && (pad.trigger&VPAD_BUTTON_B)){
            haloTraceRunning=false;haloStep=0;stopChromaTrial(f,"HALO_cancel",true);draw("Halo trace cancelled");break;
          }
          patternPage=4;tvGridShift=0;rgb10Raw8=false;haloWriteTime=0;
          haloStage=haloStep==0?"STOCK":haloStep==1?"R_MODE2":haloStep==2?"ZL_MODE0":haloStep==3?"ZR_ALT_MODE0":"RESTORED_STOCK";
          rgb10Packing=(haloStep>=1u && haloStep<=3u)?4u:0u;
          draw("Automatic halo diagnosis - B cancel");
          OSSleepTicks(OSMillisecondsToTicks(34));
          bool ok=captureHaloRegisters(f,"BEFORE") && journal(f);
          if(ok && (haloStep==0u || haloStep==4u))ok=captureNativeHdmi(f);
          if(ok && haloStep>=1u && haloStep<=3u){
            ok=startChromaTrial(f,haloStep==1u?2u:0u,true,false,false,false,true,haloStep==3u);
            if(ok){
              OSSleepTicks(OSMillisecondsToTicks(500));
              ok=captureHaloRegisters(f,"SETTLED") && journal(f);
            }
          }
          const bool restored=stopChromaTrial(f,"HALO_step",true);
          if(ok && restored)ok=captureHaloRegisters(f,"AFTER_RESTORE") && journal(f);
          rgb10Packing=0;
          if(!ok || !restored || ++haloStep>=5u){
            haloTraceRunning=false;haloStep=0;haloWriteTime=0;
            fprintf(f,"HALO_TRACE_END ok=%u\n",unsigned(ok&&restored));journal(f);
            draw(ok&&restored?"Halo trace saved - send scaler-probe.txt":"Halo trace stopped - send log");
          }
          break;
        }
        if(crcRun){
          if(input && (pad.trigger&VPAD_BUTTON_B)){crcRun=false;crcStep=0;stopChromaTrial(f,"CRC_cancel",true);patternPage=4;draw("Pair CRC cancelled");break;}
          const unsigned mode=crcStep<4u?0u:2u,sample=crcStep%4u;
          patternPage=9;crcPairPattern=sample;tvGridShift=0;rgb10Packing=4;rgb10Raw8=false;
          draw("Automatic pair fingerprint - B cancel");
          bool ok=startChromaTrial(f,mode,true,false,false,false,true,false);
          if(ok)ok=capturePairCrc(f,mode,sample);
          if(ok)ok=captureDownstreamCrc(f,mode,sample);
          const bool crcFault=chromaTrialFault;
          const bool restored=stopChromaTrial(f,"CRC_step",true);
          if(crcFault)chromaTrialFault=true;
          rgb10Packing=0;
          if(!ok || !restored || ++crcStep>=8u){
            crcRun=false;crcStep=0;patternPage=4;
            fprintf(f,"PAIR_CRC_END ok=%u\n",unsigned(ok&&restored));journal(f);
            draw(ok&&restored?"Pair CRC saved - send scaler-probe.txt":"Pair CRC stopped - send log");
          }
          break;
        }
        if(foreground && !chromaTrialActive && !prePacked && input && (pad.trigger&VPAD_BUTTON_Y)){
          if(ready && !chromaTrialFault){
            if(pad.hold&VPAD_BUTTON_X){crcRun=true;crcStep=0;fprintf(f,"PAIR_CRC_START samples=base,even_RB,odd_RB,base_repeat modes=0,2 checkpoints=DCP,SCL\n");}
            else {haloTraceRunning=true;haloStep=0;fprintf(f,"HALO_TRACE_BEGIN stock,R,ZL,ZR,restored; passive register snapshots\n");}
            journal(f);
          }
          else draw("Diagnostic refused - see log");
          break;
        }
        if(prePacked && !chromaTrialActive){
          if(input && (pad.trigger&VPAD_BUTTON_B)){
              prePacked=false;rgb10Packing=0;rgb10Raw8=false;
              draw("Stock frame restored");
              break;
          }
          // Do not redraw or change the source frame before R's write.
          if(!(input && (pad.trigger&VPAD_BUTTON_R)))break;
        }
        if(foreground && !chromaTrialActive && !prePacked && input && (pad.trigger&VPAD_BUTTON_A)){
          if(ready && rd(TV_TRIAL_GRPH)==TV_GRPH_STOCK && rd(TV_TRIAL_LUT)==TV_LUT8 && rd(TV_CHROMA)==0u){
              rgb10Packing=4;rgb10Raw8=false;patternPage=4;
              draw("A: pre-switch frame held / R apply / B restore");
              prePacked=true;
              snapshotChromaTrial(f,"PREPACKED_STOCK_HELD");
          } else draw("Pre-switch hold refused");
          break;
        }
        if(foreground && !chromaTrialActive && !prePacked && input && (pad.trigger&VPAD_BUTTON_MINUS)){
          patternPage=(patternPage+1)%9;
          draw("Pattern changed - A/X to capture");
        }
        if(foreground && !chromaTrialActive && !prePacked && input && (pad.trigger&(VPAD_BUTTON_LEFT|VPAD_BUTTON_RIGHT))){
          draw("R reference / ZR R+band bypass / ZL mode0");
        }
        if(chromaTrialActive){
          const bool cancel=input && (pad.trigger&VPAD_BUTTON_B);
          if(cancel || OSGetTime()>=chromaTrialDeadline){
            const bool ok=stopChromaTrial(f,cancel?"B":"timeout",true);
            draw(ok?"Chroma stock restored":"Restore failed - exit and reboot");
          }
          break;
        }
        if(foreground && input && (pad.trigger&(VPAD_BUTTON_Y|VPAD_BUTTON_ZL|VPAD_BUTTON_ZR|VPAD_BUTTON_L|VPAD_BUTTON_R))){
          const bool bypass=(pad.trigger&(VPAD_BUTTON_R|VPAD_BUTTON_ZR|VPAD_BUTTON_ZL|VPAD_BUTTON_Y))!=0;
          const bool digital=true;
          const bool alternateMap=false;
          const bool band=(pad.trigger&VPAD_BUTTON_ZR)!=0;
          const bool zeroPhase=!band && (pad.trigger&VPAD_BUTTON_ZL)!=0;
          tvGridShift=0;
          const bool gap=false;
          const bool lut=false;
          const bool format3=false;
          rgb10Raw8=false;
          rgb10Packing=4u;
          patternPage=4;
          const unsigned candidate=bypass && !zeroPhase?2u:0u;
          // Keep both scanout buffers static throughout the trial.
          char trialMsg[80];
          snprintf(trialMsg,sizeof(trialMsg),"RGB10 %s / chroma %u / band bypass %s",bypass?"BYPASS":"stock LUT",candidate,band?"ON":"OFF");
          if(f){fprintf(f,"BAND_AB phase=%u band=%u bypass=%u source_dx=0 source_dy=0\n",candidate,unsigned(band),unsigned(bypass));journal(f);}
          const bool unchangedFrame=prePacked && bypass && !band;
          prePacked=false;
          if(unchangedFrame){fprintf(f,"PREPACKED_APPLY_WITHOUT_DRAW\n");journal(f);}
          else draw(trialMsg);
          if(!(ready && startChromaTrial(f,candidate,digital,gap,lut,format3,bypass,alternateMap,band))){rgb10Packing=0;rgb10Raw8=false;tvGridShift=0;draw("Chroma trial refused - see log");}
          break;
        }
        const bool extended=foreground && input && (pad.trigger&VPAD_BUTTON_X);
        if(!foreground || extended || (input && (pad.trigger&VPAD_BUTTON_A))){
          const char* stage=!foreground?(captures?"HOME_RETURN":"STARTUP"):extended?"EXTENDED":"MANUAL";
          foreground=true;
          if(ready) fprintf(f,"PATTERN page=%u TV source=1280x720 DRC source=854x480\n",patternPage);
          bool ok=ready&&dualCapture(f,stage,extended,captures+1);
          ++captures;
          char msg[100];snprintf(msg,sizeof(msg),"TV EN %08lX DRC EN %08lX | %s",(unsigned long)rd(EN),(unsigned long)rd(D2+0x10),ok?(extended?"X saved":"Saved"):"Log failed");
          draw(msg);
        }
        break;
      }
      case PROCUI_STATUS_IN_BACKGROUND: stopChromaTrial(f,"background");haloTraceRunning=false;haloStep=0;crcRun=false;crcStep=0;prePacked=false;rgb10Packing=0;foreground=false;break;
      case PROCUI_STATUS_RELEASE_FOREGROUND: stopChromaTrial(f,"release");haloTraceRunning=false;haloStep=0;crcRun=false;crcStep=0;prePacked=false;rgb10Packing=0;foreground=false;ProcUIDrawDoneRelease();break;
      case PROCUI_STATUS_EXITING: stopChromaTrial(f,"exit");running=false;break;
      }
    }
    stopChromaTrial(f,"teardown");
    if(f) { fprintf(f,"EXIT\n"); journal(f); fclose(f); }
    if(mounted) WHBUnmountSdCard();
    ProcUIShutdown();
    // Preserve the CPU-only baseline: no screen shutdown/free during title teardown.
    return 0;
}
