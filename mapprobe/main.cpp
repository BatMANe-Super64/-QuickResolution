// Super64 MapProbe v0.0.19. GX2 and candidate map metadata, optional candidate snapshot.
#include <coreinit/memorymap.h>
#include <coreinit/cache.h>
#include <coreinit/dynload.h>
#include <malloc.h>
#include <coreinit/time.h>
#include <gx2/surface.h>
#include <gx2/event.h>
#include <gx2/clear.h>
#include <gx2/display.h>
#include <gx2/context.h>
#include <gx2/mem.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
namespace probe {
enum State : unsigned { idle, armed, tracing, ready, saving };
enum Kind : unsigned { target, texture, clip, scan };
struct Key {
    unsigned type,slot,w,h,format,pitch,x,y;
    uintptr_t id;
    bool same(const Key &o) const {
        return type==o.type && slot==o.slot && w==o.w && h==o.h && format==o.format &&
               pitch==o.pitch && x==o.x && y==o.y && id==o.id;
    }
};
struct Item { Key key; unsigned first,last,count,frames; };
static constexpr unsigned capacity=2048;
static Item table[capacity];
static unsigned used[capacity],size,events,miss,frame,serial,label;
static const char* labels[]={"Normal","Pro","Rotate","Walk","FullMap","Zoom","Closed","OffTV","Other","Live 0.0.19: TV + X"};
static std::atomic<unsigned> state{idle},busyDrops{0};
static std::atomic_flag lock=ATOMIC_FLAG_INIT;
static bool pixels=false,found=false,done=false;
static GX2Surface src{},linear{};
static unsigned sourceFrame=0;
static const char* resultText="off";
static constexpr unsigned imageBytes=192*192*4;
static unsigned char* image=nullptr;
static OSDynLoad_Module gx{},core{};
static decltype(&GX2DrawDone) pGX2DrawDone;
static decltype(&GX2CopySurface) pGX2CopySurface;
static decltype(&GX2CalcSurfaceSizeAndAlignment) pGX2CalcSurfaceSizeAndAlignment;
static decltype(&DCInvalidateRange) pDCInvalidateRange;
static decltype(&DCFlushRange) pDCFlushRange;
static std::atomic<bool> live{false},visible{false};
static GX2ColorBuffer preview{},original{};
static GX2Surface staging{};
static std::atomic<unsigned> layoutState{0},copies{0},readHash{0},failed{0};
static decltype(&GX2Invalidate) invalidateGX;
static void observeLayout(const GX2ColorBuffer& b){
    unsigned zero=0;
    if(b.surface.width!=854||b.surface.height!=480||!layoutState.compare_exchange_strong(zero,1))return;
    original=b;
    original.surface.image=nullptr;original.surface.mipmaps=nullptr;original.aaBuffer=nullptr;
    layoutState=2;
}
static std::atomic<unsigned> seenLive{0},builtLive{0},sentLive{0};
// Record addresses only until the swap. Never dereference or log them.
static std::atomic<uintptr_t> tvBase{0},padBase{0};
static std::atomic<unsigned> drcCalls{0},tvCalls{0},paired{0},shared{0},skips{0},swaps{0},regDiff{0};
static std::atomic<bool> padOK{false};
static void resetStats(){
    drcCalls=0;tvCalls=0;paired=0;shared=0;skips=0;swaps=0;regDiff=0;
    tvBase=0;padBase=0;padOK=false;
}
static std::atomic<unsigned> testMode{0},outputHash{0},sourceHash{0};
static const char* tests[]={"Chart","RGB10 clears","RGBA8 clears","BOTW DRC copy","Frozen terrain","Live terrain"};
static decltype(&GX2ClearColor) clearColour;
static GX2ColorBuffer rgba{};
static std::atomic<unsigned> stepIndex{0},solidPixels[6]{},differences[6]{},mirrorReady{0};
static void restartTest(){
    stepIndex=0;mirrorReady=0;
    for(unsigned i=0;i<6;i++){solidPixels[i]=0;differences[i]=0;}
}
static OSTime feedbackAt,deadline;
static std::atomic<unsigned> checkState{0}; // 1 pending, 2 verified offscreen, 3 approved, 4 failed
static bool attempted=false;
static std::atomic<unsigned> diag{0};
static bool announce=false;
static OSTime nextUpdate,lastGood;
static decltype(&GX2InitColorBufferRegs) initRegs;
static std::atomic<unsigned> requestPreview{0};
static const char* reason="Slate: image setup failed";
static void setupImage(){
    invalidateGX=nullptr;
    requestPreview=0;reason="Slate: image setup failed";initRegs=nullptr;
    if(OSDynLoad_Acquire("gx2",&gx)!=0 || OSDynLoad_Acquire("coreinit",&core)!=0)return;
    if(OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2DrawDone",reinterpret_cast<void**>(&pGX2DrawDone))!=0 || !pGX2DrawDone)return;
    if(OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2CopySurface",reinterpret_cast<void**>(&pGX2CopySurface))!=0 || !pGX2CopySurface)return;
    if(OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2CalcSurfaceSizeAndAlignment",reinterpret_cast<void**>(&pGX2CalcSurfaceSizeAndAlignment))!=0 || !pGX2CalcSurfaceSizeAndAlignment)return;
    if(OSDynLoad_FindExport(core,OS_DYNLOAD_EXPORT_FUNC,"DCInvalidateRange",reinterpret_cast<void**>(&pDCInvalidateRange))!=0 || !pDCInvalidateRange)return;
    if(OSDynLoad_FindExport(core,OS_DYNLOAD_EXPORT_FUNC,"DCFlushRange",reinterpret_cast<void**>(&pDCFlushRange))!=0 || !pDCFlushRange)return;
    image=static_cast<unsigned char*>(memalign(4096,imageBytes));
    if(!image)return;
    reason="Slate: GX2 invalidate missing";
    if(OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2Invalidate",reinterpret_cast<void**>(&invalidateGX))!=0)return;
    clearColour=nullptr;
    if(OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2ClearColor",reinterpret_cast<void**>(&clearColour))!=0)clearColour=nullptr;
    reason="Slate: GX2 init export missing";
    if(OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2InitColorBufferRegs",reinterpret_cast<void**>(&initRegs))!=0)initRegs=nullptr;
}
static bool nativeDRC(const GX2ColorBuffer& b){
    const auto& n=b.surface;
    return n.width==854 && n.height==480 && n.pitch==864 && unsigned(n.format)==0x19 &&
           unsigned(n.tileMode)==4 && unsigned(n.use)==2 && n.alignment==2048 &&
           n.imageSize==1658880 && n.swizzle==0xD0000 && !unsigned(n.aa) && unsigned(n.dim)==1 &&
           n.depth==1 && n.mipLevels==1 && !b.viewMip && !b.viewFirstSlice && b.viewNumSlices==1;
}
static void setupPreview(){
    if(!image||!initRegs||!invalidateGX||preview.surface.image)return;
    reason="Slate: waiting for DRC layout";
    if(layoutState!=2)return;
    reason="Slate: DRC layout mismatch";
    if(!nativeDRC(original))return;
    // Already sanitized in observeLayout. Clone native metadata only, no game pointers.
    preview={};preview.surface=original.surface;
    auto& d=preview.surface;
    staging={};staging.width=854;staging.height=480;staging.depth=staging.mipLevels=1;
    staging.dim=d.dim;staging.format=d.format;staging.use=GX2_SURFACE_USE_TEXTURE;
    staging.tileMode=GX2_TILE_MODE_LINEAR_SPECIAL;
    pGX2CalcSurfaceSizeAndAlignment(&staging);
    auto allocate=[](GX2Surface& a){
        if(!a.alignment||a.alignment>65536||(a.alignment&(a.alignment-1))||a.pitch<854||a.pitch>2048||
           a.imageSize<a.pitch*480*4||a.imageSize>4194304)return false;
        a.image=memalign(a.alignment<64?64:a.alignment,a.imageSize);
        if(!a.image)return false;
        auto dst=static_cast<unsigned char*>(a.image);
        for(unsigned i=0;i<a.imageSize;i++)dst[i]=(i%4==3)?192:0;
        pDCFlushRange(dst,a.imageSize);return true;
    };
    reason="Slate: staging allocation failed";
    if(staging.tileMode!=GX2_TILE_MODE_LINEAR_SPECIAL||!allocate(staging))return;
    reason="Slate: DRC allocation failed";
    if(!allocate(d)){free(staging.image);staging={};return;}
    preview.viewNumSlices=1;initRegs(&preview);reason="Slate: ready";
    rgba={};
    auto& a=rgba.surface;
    a.dim=d.dim;a.width=d.width;a.height=d.height;a.depth=a.mipLevels=1;
    a.format=GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;a.use=d.use;a.tileMode=d.tileMode;a.swizzle=d.swizzle;
    pGX2CalcSurfaceSizeAndAlignment(&a);
    if(allocate(a)){rgba.viewNumSlices=1;initRegs(&rgba);}
}
static void releaseImage(){
    live=false;visible=false;
    free(staging.image);staging={};
    free(rgba.surface.image);rgba={};
    free(preview.surface.image);preview={};
    free(image);image=nullptr;
    if(core){OSDynLoad_Release(core);core={};}
    if(gx){OSDynLoad_Release(gx);gx={};}
}
static void candidate(const GX2Surface& s){
    if(s.width!=192||s.height!=192||unsigned(s.format)!=0x19||s.pitch!=192||!s.image)return;
    if(lock.test_and_set())return;
    if(((state==tracing && pixels && !done) || (live && state==idle)) && !found){
        if(s.depth==1 && s.dim==GX2_SURFACE_DIM_TEXTURE_2D && !unsigned(s.aa) &&
           s.imageSize>=imageBytes && s.imageSize<=1024*1024){
            if(live)++seenLive;
            src=s;found=true;sourceFrame=frame;
        }else resultText="unsupported-layout";
    }
    lock.clear();
}
// Called only at swap, with capture lock held. Never enqueue into a game display list.
static void snapshot(){
    if(!found||done||!pixels)return;
    found=false;done=true;
    uintptr_t p=reinterpret_cast<uintptr_t>(src.image);
    resultText="unmapped";
    if(p+src.imageSize<p)return;
    for(unsigned i=0;i<src.imageSize;i+=4096)if(!OSIsAddressValid(p+i))return;
    if(!OSIsAddressValid(p+src.imageSize-1))return;
    linear={};linear.dim=GX2_SURFACE_DIM_TEXTURE_2D;
    linear.width=linear.height=192;linear.depth=linear.mipLevels=1;
    linear.format=src.format;linear.use=GX2_SURFACE_USE_TEXTURE;
    linear.tileMode=GX2_TILE_MODE_LINEAR_SPECIAL;
    pGX2CalcSurfaceSizeAndAlignment(&linear);
    resultText="linear-layout";
    if(linear.pitch!=192||linear.imageSize!=imageBytes||!linear.alignment||
       reinterpret_cast<uintptr_t>(image)%linear.alignment)return;
    linear.image=image;
    pDCFlushRange(image,imageBytes);
    pGX2CopySurface(&src,0,0,&linear,0,0);
    resultText="sync-failed";
    if(!pGX2DrawDone())return;
    pDCInvalidateRange(image,imageBytes);
    resultText="copied";
}
// One synchronous readback at most every 200ms. Only reuse a source seen this frame.
static unsigned fingerprint(const unsigned char* data,unsigned bytes){
    unsigned h=2166136261u;
    const unsigned step=testMode.load()?31u:1u;
    for(unsigned i=0;i<bytes;i+=step)h=(h^data[i])*16777619u;
    return h;
}
static void paint(unsigned char* out,unsigned pitch,bool bars){
    constexpr unsigned colors[]={0xffffff,0xffff00,0x00ffff,0x00ff00,0xff00ff,0xff0000,0x0000ff,0};
    for(unsigned y=0;y<480;y++)for(unsigned x=0;x<854;x++){
        unsigned rgb=0xc0000000u;
        if(bars){
            if(y<240){
                unsigned c=colors[x*8/854];
                rgb|=((c&0xff)?0x3ff00000u:0)|((c&0xff00)?0xffc00u:0)|((c&0xff0000)?1023u:0);
            }else if(y<384){
                if(((x/24)^(y/24))&1)rgb=0xffffffffu;
            }else rgb|=(x*1023/853)*0x100401u;
        }
        for(unsigned k=0;k<4;k++)out[4*(y*pitch+x)+k]=rgb>>(8*k);
    }
}
static bool transfer(bool verify){
    auto& d=preview.surface;
    invalidateGX(GX2_INVALIDATE_MODE_CPU_TEXTURE,staging.image,staging.imageSize);
    pGX2CopySurface(&staging,0,0,&d,0,0);
    invalidateGX(GX2_INVALIDATE_MODE_COLOR_BUFFER,d.image,d.imageSize);
    if(!pGX2DrawDone()){++failed;return false;}
    ++copies;
    if(verify){
        auto bytes=static_cast<unsigned char*>(staging.image);
        for(unsigned i=0;i<staging.imageSize;i++)bytes[i]=0;
        pDCFlushRange(bytes,staging.imageSize);
        invalidateGX(GX2_INVALIDATE_MODE_TEXTURE,d.image,d.imageSize);
        pGX2CopySurface(&d,0,0,&staging,0,0);
        if(!pGX2DrawDone()){++failed;return false;}
        pDCInvalidateRange(staging.image,staging.imageSize);
        readHash=fingerprint(static_cast<unsigned char*>(staging.image),staging.imageSize);
    }
    return true;
}
// Read the private target back once per step. Record raw packed pixels, not addresses.
static bool sampleOutput(GX2Surface& d,unsigned index){
    GX2Surface linearOut=staging;
    linearOut.format=d.format;
    invalidateGX(GX2_INVALIDATE_MODE_TEXTURE,d.image,d.imageSize);
    pGX2CopySurface(&d,0,0,&linearOut,0,0);
    if(!pGX2DrawDone())return false;
    pDCInvalidateRange(linearOut.image,linearOut.imageSize);
    auto p=static_cast<unsigned char*>(linearOut.image);
    auto get=[&](unsigned x,unsigned y){
        auto q=p+4*(y*linearOut.pitch+x);
        return unsigned(q[0])|(unsigned(q[1])<<8)|(unsigned(q[2])<<16)|(unsigned(q[3])<<24);
    };
    unsigned center=get(427,240),diff=0;
    for(unsigned y=8;y<480;y+=16)for(unsigned x=8;x<854;x+=16)diff+=get(x,y)!=center;
    solidPixels[index]=center;differences[index]=diff;
    readHash=fingerprint(p,linearOut.imageSize);++copies;return true;
}
static void refresh(){
    if(lock.test_and_set())return;
    if(live && state==idle){
        const auto now=OSGetTime();
        if(OSGetTime()>=deadline || checkState==4 || checkState==2){visible=false;found=false;lock.clear();return;}
        const unsigned mode=testMode;
        if(!mode){
            if(!visible && now>=nextUpdate){
                nextUpdate=now+OSMillisecondsToTicks(500);
                auto& d=staging;
                if(pGX2DrawDone()){
                    auto out=static_cast<unsigned char*>(d.image);
                    paint(out,d.pitch,true);
                    outputHash=fingerprint(out,d.imageSize);
                    pDCFlushRange(out,d.imageSize);
                    bool ok=transfer(true)&&readHash.load()==outputHash.load();
                    if(ok)++builtLive;
                    visible=ok && checkState==3;
                    if(!ok)checkState=4;
                    else if(checkState==1)checkState=2;
                }else {++failed;checkState=4;}
            }
            found=false;lock.clear();return;
        }
        if(mode>=1 && mode<=3){
            unsigned i=stepIndex.load();
            if(mode==3){
                if(!visible && mirrorReady.exchange(0)){
                    if(sampleOutput(preview.surface,0)){visible=true;++builtLive;stepIndex=1;}
                    else {++failed;checkState=4;}
                }
            }else if(i<6 && now>=nextUpdate){
                static const float colours[6][3]={{0,0,0},{1,0,0},{0,1,0},{0,0,1},{1,1,1},{0.5f,0.5f,0.5f}};
                auto& dst=mode==2?rgba:preview;
                bool ok=clearColour && dst.surface.image && pGX2DrawDone();
                if(ok){
                    clearColour(&dst,colours[i][0],colours[i][1],colours[i][2],1.0f);
                    invalidateGX(GX2_INVALIDATE_MODE_COLOR_BUFFER,dst.surface.image,dst.surface.imageSize);
                    ok=sampleOutput(dst.surface,i);
                }
                if(ok){visible=true;++builtLive;stepIndex=i+1;nextUpdate=now+OSMillisecondsToTicks(2000);diag=9;}
                else {visible=false;++failed;checkState=4;diag=9;}
            }
            found=false;lock.clear();return;
        }
        if(mode==4 && visible){found=false;lock.clear();return;}
        if(visible && now-lastGood>OSMillisecondsToTicks(650))visible=false;
        if(found && now>=nextUpdate){
            nextUpdate=now+OSMillisecondsToTicks(200);
            pixels=true;done=false;snapshot();pixels=false;
            if(resultText[0]=='c'){
                auto& d=staging;
                auto out=static_cast<unsigned char*>(d.image);
                if(!builtLive)paint(out,d.pitch,false);
                sourceHash=fingerprint(image,imageBytes);
                for(unsigned y=0;y<480;y++){
                    auto row=out+4*(y*d.pitch+187);
                    for(unsigned x=0;x<480;x++){
                        auto q=image+4*((y*2/5)*192+x*2/5);
                        unsigned v=q[0]|(unsigned(q[1])<<8)|(unsigned(q[2])<<16)|(unsigned(q[3])<<24);
                        unsigned rgb=0xc0000000u;
                        for(unsigned shift=0;shift<30;shift+=10){
                            unsigned c=(v>>shift)&1023;
                            rgb|=(c>255?1023:c*4)<<shift;
                        }
                        for(unsigned k=0;k<4;k++)row[x*4+k]=rgb>>(8*k);
                    }
                }
                pDCFlushRange(out,d.imageSize);
                outputHash=fingerprint(out,d.imageSize);
                visible=transfer(false);if(!visible)checkState=4;if(visible){lastGood=now;++builtLive;}
            }else visible=false;
        }
        found=false;
    }
    lock.clear();
}
static bool exportImage(FILE* log){
    if(!pixels)return true;
    fprintf(log,"PIXEL capture=%u status=%s frame=%u tile=%u pitch=%u format=019\n",
        serial,resultText,sourceFrame,unsigned(src.tileMode),src.pitch);
    if(!done||resultText[0]!='c')return false;
    char stem[112],path[144];
    snprintf(stem,sizeof stem,"map-%s-%u-%llu",labels[label],serial,(unsigned long long)OSGetTime());
    auto openFile=[&](const char* ext){
        snprintf(path,sizeof path,"fs:/vol/external01/%s.%s",stem,ext);
        FILE* out=fopen(path,"wb");
        if(!out){snprintf(path,sizeof path,"sd:/%s.%s",stem,ext);out=fopen(path,"wb");}
        return out;
    };
    FILE* raw=openFile("raw");
    bool rawOK=false;
    if(raw){rawOK=fwrite(image,1,imageBytes,raw)==imageBytes;rawOK=fclose(raw)==0&&rawOK;}
    unsigned char header[54]={'B','M'};
    auto le=[&](unsigned i,unsigned v){for(unsigned j=0;j<4;j++)header[i+j]=v>>(8*j);};
    le(2,54+192*192*3);le(10,54);le(14,40);le(18,192);le(22,192);le(26,1|(24u<<16));le(34,192*192*3);
    FILE* bmp=openFile("bmp");
    bool ok=bmp&&fwrite(header,1,54,bmp)==54;
    for(int y=191;ok&&y>=0;--y){
        unsigned char row[576];
        for(unsigned x=0;x<192;x++){
            auto q=image+4*(y*192+x);
            unsigned v=q[0]|(unsigned(q[1])<<8)|(unsigned(q[2])<<16)|(unsigned(q[3])<<24);
            for(unsigned k=0;k<3;k++)row[x*3+2-k]=(v>>(10*k+2))&255;
        }
        ok=fwrite(row,1,sizeof row,bmp)==sizeof row;
    }
    if(bmp)ok=fclose(bmp)==0&&ok;
    fprintf(log,"IMAGE stem=%s bmp=%u raw=%u\n",stem,unsigned(ok),unsigned(rawOK));
    return ok&&rawOK;
}
static bool begin(unsigned mode,bool want){
    if(mode>=9 || lock.test_and_set())return false;
    bool ok=state.load()==idle;
    if(ok){
        for(unsigned j=0;j<size;j++) table[used[j]].count=0;
        pixels=want;found=done=false;src={};sourceFrame=0;resultText="no-match";
        size=events=miss=frame=0;busyDrops=0;label=mode;++serial;state=armed;
    }
    lock.clear();return ok;
}
// Candidate v208 layout inferred from Sithishade's Collector's Map.
// Check vanilla branch words before inspecting globals. Never write game data.
struct Sample { unsigned event,signature,mode,map,bits; const char *status; };
static Sample samples[5];
static bool mapped(unsigned a){
    return OSIsAddressValid(a) && OSEffectiveToPhysical(a)!=0;
}
static unsigned word(unsigned a){
    return *reinterpret_cast<volatile const uint32_t*>(a);
}
static void sample(unsigned i){
    auto &s=samples[i];
    s={events,0,0,0,0,"layout-mismatch"};
    constexpr unsigned sites[]={0x02E976FC,0x02E97728,0x02E97790,0x02E977BC};
    for(unsigned j=0;j<4;++j)
        if(mapped(sites[j]) && word(sites[j])==((j&1)?0x41820024u:0x40820050u))
            s.signature|=1u<<j;
    if(s.signature!=15)return;
    constexpr unsigned root=0x104698F8, flag=0x1046991C;
    s.status="globals-unmapped";
    if(!mapped(root)||!mapped(flag))return;
    s.mode=*reinterpret_cast<volatile const uint8_t*>(flag);
    unsigned p=s.map=word(root);
    s.status=p?"invalid-pointer":"null";
    if(p<0x10000000u || p>0x4FFFFF30u || (p&3) || !mapped(p) || !mapped(p+0xCC))return;
    if(word(root)!=p){s.status="changed";return;}
    unsigned bits=word(p+0xCC);
    if(word(root)!=p){s.status="changed";return;}
    s.bits=bits;s.status="sampled";
}
static void boundary(){
    if(lock.test_and_set())return;
    if(state==armed){sample(0);state=tracing;}
    else if(state==tracing){snapshot();sample(++frame);if(frame>=4)state=ready;}
    lock.clear();
}
static void observe(Key k){
    if(state.load(std::memory_order_relaxed)!=tracing)return;
    if(lock.test_and_set()){++busyDrops;return;}
    if(state==tracing){
        unsigned hash=unsigned(k.id>>6)^unsigned(k.id>>15)^k.w*17u^k.h*131u^k.x*7u^k.y*23u^k.slot*91u^k.type;
        hash=(hash*2654435761u)>>21;
        ++events;
        bool stored=false;
        for(unsigned i=0;i<32;i++){
            unsigned index=(hash+i)%capacity;
            auto &item=table[index];
            if(!item.count){used[size++]=index; item={k,events,events,0,0};}
            if(item.key.same(k)){
                ++item.count; item.last=events; item.frames|=1u<<frame;
                stored=true;break;
            }
        }
        if(!stored)++miss;
    }
    lock.clear();
}
static bool report(FILE* f,unsigned title){
    if(!f)return false;
    const char* types[]={"TARGET","TEXTURE","SCISSOR","SCAN"};
    fprintf(f,"BEGIN MapProbe 0.0.19 title=%08X capture=%u label=%s frames=%u events=%u unique=%u dropped=%u\n",
        title,serial,labels[label],frame,events,size,miss+busyDrops.load());
    for(unsigned i=0;i<=frame;++i){
        const auto &s=samples[i];
        fprintf(f,"MAP boundary=%u event=%u signature=%X status=%s candidateMode=%u mapPtr=%08X towerWord=%08X\n",
                i,s.event,s.signature,s.status,s.mode,s.map,s.bits);
    }
    if(layoutState==2){
        const auto& d=original.surface;
        fprintf(f,"DRC_LAYOUT %ux%u pitch=%u fmt=%X tile=%u use=%X align=%u bytes=%u swizzle=%X aa=%u dim=%u depth=%u levels=%u mip=%u first=%u slices=%u\n",d.width,d.height,d.pitch,unsigned(d.format),unsigned(d.tileMode),unsigned(d.use),d.alignment,d.imageSize,d.swizzle,unsigned(d.aa),unsigned(d.dim),d.depth,d.mipLevels,original.viewMip,original.viewFirstSlice,original.viewNumSlices);
    }
    fprintf(f,"kind slot width height format pitch x y surface first last calls frameMask\n");
    // Assign capture-local IDs to correlate render targets and textures without logging addresses.
    static uintptr_t ids[capacity];unsigned n=0;
    for(unsigned i=0;i<size;i++){
        auto &item=table[used[i]];auto &k=item.key;
        unsigned id=0;
        if(k.id){
            unsigned j=0;while(j<n && ids[j]!=k.id)++j;
            if(j==n)ids[n++]=k.id;
            id=j+1;
        }
        fprintf(f,"%s %u %u %u %X %u %u %u %u %u %u %u %X\n",types[k.type],k.slot,k.w,k.h,k.format,
            k.pitch,k.x,k.y,id,item.first,item.last,item.count,item.frames);
    }
    return fprintf(f,"END %u\n",serial)>0 && fflush(f)==0 && !ferror(f);
}
}
#include <wups.h>
#undef DECL_FUNCTION
#include <function_patcher/function_patching.h>
#include <coreinit/title.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <gx2/texture.h>
#include <gx2/surface.h>
#include <gx2/swap.h>
#include <gx2/registers.h>
#include <vpad/input.h>
#include <notifications/notifications.h>

WUPS_PLUGIN_NAME("Sheikah Slate U - MapProbe");
WUPS_PLUGIN_DESCRIPTION("BOTW GX2 and map state diagnostics");
WUPS_PLUGIN_VERSION("v0.0.19");
WUPS_PLUGIN_AUTHOR("Super64");
WUPS_PLUGIN_LICENSE("GPL-3.0");
WUPS_USE_WUT_DEVOPTAB();

namespace probe {
static std::atomic<bool> enabled{false},stop{false};
static std::atomic<unsigned> message{0};
static unsigned choice,titleID,consumed;
static OSTime started;
static bool warned;
static std::atomic<unsigned> phase{0};
static bool workerRunning,notifyReady,session;
alignas(64) static OSThread thread;
alignas(64) static unsigned char stack[32768];

static void note(const char* text){
    if(!notifyReady)return;
    NotificationModuleHandle handle{};
    if(NotificationModule_AddDynamicNotification(text,&handle)==NOTIFICATION_MODULE_RESULT_SUCCESS)
        NotificationModule_FinishDynamicNotification(handle,1.8f);
}
// Last observed setter values; zero calls means unknown, not a default.
struct OutputTrace {
    std::atomic<unsigned> db{0},tb{0},ds{0},ts{0},dx{0},dy{0},tx{0},ty{0};
    std::atomic<unsigned> bytes{0},fmt{0},mode{0},buffers{0},tvBytes{0},tvMode{0},tvFmt{0},tvBuffers{0};
    std::atomic<unsigned> ctx{0},changes{0},frames{0},order{0},drops{0},last{0},dctx{0},tctx{0},pctx{0};
    std::atomic<uintptr_t> previous{0};
    std::atomic<bool> dirty{false};
    void reset(){
        db=0;tb=0;ds=0;ts=0;dx=0;dy=0;tx=0;ty=0;bytes=0;fmt=0;mode=0;buffers=0;
        tvBytes=0;tvMode=0;tvFmt=0;tvBuffers=0;ctx=0;changes=0;frames=0;order=0;drops=0;last=0;
        dctx=0;tctx=0;pctx=0;previous=0;dirty=false;
    }
    void mark(unsigned n){
        unsigned old=order.load();
        if(!order.compare_exchange_strong(old,(old<<4)|n))++drops;
    }
    void log(FILE* f){
        fprintf(f,"OUTPUT frame=%u DRCbufCalls=%u bytes=%u mode=%u fmt=%X buffering=%u scaleCalls=%u x=%u y=%u\n",
          frames.load(),db.load(),bytes.load(),mode.load(),fmt.load(),buffers.load(),ds.load(),dx.load(),dy.load());
        fprintf(f,"TVOUT bufCalls=%u bytes=%u mode=%u fmt=%X buffering=%u scaleCalls=%u x=%u y=%u\n",
          tb.load(),tvBytes.load(),tvMode.load(),tvFmt.load(),tvBuffers.load(),ts.load(),tx.load(),ty.load());
        fprintf(f,"ORDER last=%X (1=DRC 2=TV 3=preview) contextCalls=%u switches=%u drcCtx=%u tvCtx=%u previewCtx=%u orderDrops=%u\n",
          last.load(),ctx.load(),changes.load(),dctx.load(),tctx.load(),pctx.load(),drops.load());
    }
};
static OutputTrace trace;
static int writer(int,const char**){
    do {
        static unsigned after=0;
        unsigned event=diag.exchange(0);
        if(event==1)after=0;
        if(event==3)after=40;
        static unsigned throttle=0;
        if(throttle)--throttle;
        bool changed=!throttle && trace.dirty.exchange(false);
        if(changed)throttle=40;
        if(!event && after && !--after)event=8;
        if(!event && changed)event=7;
        if(event){
            FILE* log=fopen("fs:/vol/external01/map-probe.txt","a");
            if(!log)log=fopen("sd:/map-probe.txt","a");
            if(log){
                static const char* names[]={"none","boot","on","off","check","unavailable","busy","setter","after","solid"};
                fprintf(log,"SLATE v0.0.19 event=%s buffer=%u pitch=%u tile=%u bytes=%u seen=%u built=%u submitted=%u\n",
                    names[event],unsigned(preview.surface.image!=nullptr),preview.surface.pitch,
                    unsigned(preview.surface.tileMode),preview.surface.imageSize,seenLive.load(),builtLive.load(),sentLive.load());
                fprintf(log,"PREVIEW mode=%u sourceHash=%08X outputHash=%08X\n",testMode.load()+1,sourceHash.load(),outputHash.load());
                if(layoutState==2){
                    auto layout=[&](const char* name,const GX2Surface& a){
                        fprintf(log,"LAYOUT %s %ux%u pitch=%u fmt=%X tile=%u use=%X align=%u bytes=%u swizzle=%X aa=%u dim=%u depth=%u levels=%u\n",name,a.width,a.height,a.pitch,unsigned(a.format),unsigned(a.tileMode),unsigned(a.use),a.alignment,a.imageSize,a.swizzle,unsigned(a.aa),unsigned(a.dim),a.depth,a.mipLevels);
                    };
                    layout("BOTW",original.surface);
                    fprintf(log,"VIEW mip=%u first=%u slices=%u\n",original.viewMip,original.viewFirstSlice,original.viewNumSlices);
                    if(event!=1){layout("DRC",preview.surface);layout("CPU",staging);}
                }
                fprintf(log,"TRANSFER copies=%u failures=%u chartReadback=%08X\n",copies.load(),failed.load(),readHash.load());
                fprintf(log,"GATE phase=%u\n",checkState.load());
                fprintf(log,"PRESENT late=1 swaps=%u drc=%u tv=%u paired=%u sharedBase=%u skipped=%u regDiffMask=%X\n",
                    swaps.load(),drcCalls.load(),tvCalls.load(),paired.load(),shared.load(),skips.load(),regDiff.load());
                if(event==5)fprintf(log,"SETUP reason=%s alignment=%u\n",reason,preview.surface.alignment);
                fprintf(log,"SOLID mode=%u count=%u clear=%u rgba=%u packed=",testMode.load()+1,stepIndex.load(),unsigned(clearColour!=nullptr),unsigned(rgba.surface.image!=nullptr));
                for(unsigned i=0;i<6;i++)fprintf(log," %08X/%u",solidPixels[i].load(),differences[i].load());
                fprintf(log,"\n");
                trace.log(log);
                fclose(log);
            }
        }
        unsigned expected=ready;
        if(state.compare_exchange_strong(expected,saving)){
            phase=1;
            FILE *f=fopen("fs:/vol/external01/map-probe.txt","a");
            if(!f)f=fopen("sd:/map-probe.txt","a");
            phase=2;
            bool ok=report(f,titleID);
            bool saved=ok&&exportImage(f);
            phase=3;
            if(f && fclose(f)!=0)ok=false;
            message=!ok?2u:!pixels?1u:saved?3u:resultText[0]=='c'?2u:4u;
            state=idle;
        }
        if(stop)break;
        OSSleepTicks(OSMillisecondsToTicks(25));
    } while(true);
    return 0;
}
static bool installHooks();
static void removeHooks();
static void finish(){
    enabled=false;removeHooks();
    if(!session)return;
    session=false;enabled=false;live=false;visible=false;requestPreview=0;
    if(workerRunning){stop=true;OSJoinThread(&thread,nullptr);workerRunning=false;}
    if(attempted)releaseImage();
    if(notifyReady)NotificationModule_DeInitLibrary();
    notifyReady=false;
}
static void surface(Kind type,unsigned slot,const GX2Surface& s){
    observe({type,slot,s.width,s.height,unsigned(s.format),s.pitch,0,0,reinterpret_cast<uintptr_t>(s.image)});
}
}
ON_APPLICATION_START(){
    using namespace probe;
    const uint64_t id=OSGetTitleID();
    if(id!=0x00050000101C9300ULL && id!=0x00050000101C9400ULL && id!=0x00050000101C9500ULL)return;
    if(session)return;
    session=true;attempted=false;layoutState=0;checkState=0;requestPreview=0;
    live=false;visible=false;found=false;testMode=0;lock.clear();
    notifyReady=NotificationModule_InitLibrary()==NOTIFICATION_MODULE_RESULT_SUCCESS;
    if(!installHooks()){note("MapProbe: hook setup failed");finish();return;}
    restartTest();trace.reset();resetStats();announce=true;diag=1;feedbackAt=0;
    titleID=unsigned(id);choice=0;consumed=0;serial=0;message=0;state=idle;stop=false;
    workerRunning=OSCreateThread(&thread,writer,0,nullptr,stack+sizeof stack,sizeof stack,20,OS_THREAD_ATTRIB_AFFINITY_ANY);
    if(workerRunning){OSResumeThread(&thread);enabled=true;}else finish();
}
ON_APPLICATION_REQUESTS_EXIT(){probe::enabled=false;}
ON_APPLICATION_ENDS(){probe::finish();}
DEINITIALIZE_PLUGIN(){probe::finish();}

DECL_FUNCTION(void,GX2SetColorBuffer,const GX2ColorBuffer* b,GX2RenderTarget slot){
    if(probe::state.load(std::memory_order_relaxed)==probe::tracing && probe::enabled && b)
        probe::surface(probe::target,unsigned(slot),b->surface);
    real_GX2SetColorBuffer(b,slot);
}
DECL_FUNCTION(void,GX2SetPixelTexture,const GX2Texture* t,uint32_t unit){
    if(probe::state.load(std::memory_order_relaxed)==probe::tracing && probe::enabled && t)
        {probe::surface(probe::texture,unit,t->surface);if(unit==0)probe::candidate(t->surface);}
    if(probe::enabled && probe::live && t && unit==0)probe::candidate(t->surface);
    real_GX2SetPixelTexture(t,unit);
}
DECL_FUNCTION(void,GX2SetScissor,uint32_t x,uint32_t y,uint32_t w,uint32_t h){
    if(probe::state.load(std::memory_order_relaxed)==probe::tracing && probe::enabled)
        probe::observe({probe::clip,0,w,h,0,0,x,y,0});
    real_GX2SetScissor(x,y,w,h);
}
DECL_FUNCTION(void,GX2SetDRCScale,uint32_t x,uint32_t y){
    real_GX2SetDRCScale(x,y);
    if(probe::enabled){auto& t=probe::trace;t.dx=x;t.dy=y;++t.ds;t.dirty=true;}
}
DECL_FUNCTION(void,GX2SetDRCBuffer,void* addr,uint32_t size,GX2DrcRenderMode mode,GX2SurfaceFormat fmt,GX2BufferingMode buffers){
    real_GX2SetDRCBuffer(addr,size,mode,fmt,buffers);
    if(probe::enabled){auto& t=probe::trace;t.bytes=size;t.mode=unsigned(mode);t.fmt=unsigned(fmt);t.buffers=unsigned(buffers);++t.db;t.dirty=true;}
}
DECL_FUNCTION(void,GX2SetTVScale,uint32_t x,uint32_t y){
    real_GX2SetTVScale(x,y);
    if(probe::enabled){auto& t=probe::trace;t.tx=x;t.ty=y;++t.ts;t.dirty=true;}
}
DECL_FUNCTION(void,GX2SetTVBuffer,void* addr,uint32_t size,GX2TVRenderMode mode,GX2SurfaceFormat fmt,GX2BufferingMode buffers){
    real_GX2SetTVBuffer(addr,size,mode,fmt,buffers);
    if(probe::enabled){auto& t=probe::trace;t.tvBytes=size;t.tvMode=unsigned(mode);t.tvFmt=unsigned(fmt);t.tvBuffers=unsigned(buffers);++t.tb;t.dirty=true;}
}
DECL_FUNCTION(void,GX2SetContextState,GX2ContextState* c){
    real_GX2SetContextState(c);
    if(probe::enabled){auto& t=probe::trace;++t.ctx;
        uintptr_t id=reinterpret_cast<uintptr_t>(c);
        if(t.previous.exchange(id)!=id)++t.changes;
    }
}
DECL_FUNCTION(void,GX2CopyColorBufferToScanBuffer,const GX2ColorBuffer* b,GX2ScanTarget dst){
    if(probe::state.load(std::memory_order_relaxed)==probe::tracing && probe::enabled && b)
        probe::surface(probe::scan,unsigned(dst),b->surface);
    if(dst==GX2_SCAN_TARGET_DRC && probe::enabled && b && !probe::layoutState)probe::observeLayout(*b);
    // Never substitute a game-owned descriptor or write its image.
    real_GX2CopyColorBufferToScanBuffer(b,dst);
    if(probe::enabled){
        auto& t=probe::trace;
        if(dst==GX2_SCAN_TARGET_DRC){t.mark(1);t.dctx=t.changes.load();}
        if(dst==GX2_SCAN_TARGET_TV){t.mark(2);t.tctx=t.changes.load();}
    }
    if(!probe::enabled||!probe::live)return;
    if(dst==GX2_SCAN_TARGET_DRC){
        ++probe::drcCalls;
        bool valid=b && b->surface.image && probe::nativeDRC(*b);
        probe::padBase=valid?reinterpret_cast<uintptr_t>(b->surface.image):0;
        probe::padOK=valid;
        if(valid && probe::testMode==3 && probe::checkState==3 && !probe::visible && !probe::lock.test_and_set()){
            using namespace probe;
            if(live && testMode==3 && !mirrorReady && preview.surface.image && preview.surface.image!=b->surface.image){
                pGX2CopySurface(&b->surface,0,0,&preview.surface,0,0);
                mirrorReady=1;
            }
            probe::lock.clear();
        }
    }else if(dst==GX2_SCAN_TARGET_TV && b){
        ++probe::tvCalls;
        probe::tvBase=reinterpret_cast<uintptr_t>(b->surface.image);
    }
}
DECL_FUNCTION(void,GX2SwapScanBuffers){
    if(probe::enabled && (probe::state==probe::armed||probe::state==probe::tracing))probe::boundary();
    if(probe::enabled && probe::requestPreview.load()==1){
        unsigned expected=1;
        if(probe::requestPreview.compare_exchange_strong(expected,2)){
            probe::setupPreview();
            probe::requestPreview=3;
        }
    }
    if(probe::enabled && probe::live){
        using namespace probe;
        ++swaps;
        const auto pad=padBase.exchange(0),tv=tvBase.exchange(0);
        const bool match=padOK.exchange(false);
        if(pad && tv){++paired;if(pad==tv)++shared;}
        refresh();
        if(live && visible && checkState==3 && enabled){
            auto& output=testMode==2?rgba:preview;
            const auto own=reinterpret_cast<uintptr_t>(output.surface.image);
            if(match && pad && own && own!=pad && own!=tv && (&output==&rgba || nativeDRC(output))){
                unsigned diff=0;
                for(unsigned i=0;i<5;i++)if(original.regs[i]!=output.regs[i])diff|=1u<<i;
                regDiff=diff;
                real_GX2CopyColorBufferToScanBuffer(&output,GX2_SCAN_TARGET_DRC);
                trace.mark(3);trace.pctx=trace.changes.load();++sentLive;
            }else ++skips;
        }
    }
    if(probe::enabled){auto& t=probe::trace;t.last=t.order.exchange(0);++t.frames;}
    real_GX2SwapScanBuffers();
}
DECL_FUNCTION(int32_t,VPADRead,VPADChan chan,VPADStatus* buffers,uint32_t count,VPADReadError* error){
    int32_t result=real_VPADRead(chan,buffers,count,error);
    using namespace probe;
    if(!enabled||chan!=VPAD_CHAN_0||result<=0||!buffers||(error&&*error!=VPAD_READ_SUCCESS))return result;
    if(announce){announce=false;note("MapProbe 0.0.19 | TV + Y: tests");}
    const auto pad=buffers[0];
    constexpr unsigned capture=VPAD_BUTTON_ZR|VPAD_BUTTON_X;
    constexpr unsigned controls=VPAD_BUTTON_R|VPAD_BUTTON_Y|capture;
    unsigned pressed=0;
    // Inspect every returned sample, newest first. Accept held ZR even if
    // another reader consumed the trigger edge. Latch until release.
    for(uint32_t i=0;i<count && i<uint32_t(result);++i){
        const auto &p=buffers[i];
        if((p.hold|p.trigger)&VPAD_BUTTON_TV)
            pressed|=((p.trigger&controls)|(p.hold&(capture|VPAD_BUTTON_Y)))&~consumed;
    }
    consumed|=pressed;
    if(consumed){
        for(uint32_t i=0;i<count && i<uint32_t(result);i++){
            buffers[i].hold&=~consumed;buffers[i].trigger&=~consumed;buffers[i].release&=~consumed;
        }
        consumed&=pad.hold;
    }
    if((pressed&VPAD_BUTTON_Y)&&state!=idle){diag=6;note("Slate: capture busy, retry TV + Y");}
    unsigned msg=message.exchange(0);
    if(msg)note(msg==1?"MapProbe: saved":msg==3?"MapProbe: BMP + RAW saved":msg==4?"MapProbe: no image, see log":"MapProbe: SD write failed");
    if(state==armed||state==tracing){
        if(OSGetTime()-started>OSMillisecondsToTicks(3000) && !lock.test_and_set()){
            bool waiting=state==armed;
            bool cancel=waiting||state==tracing;
            if(cancel)state=idle;
            lock.clear();
            if(cancel)note(waiting?"MapProbe: no GX2 swap":"MapProbe: fewer than 4 frames");
        }
        return result;
    }
    unsigned stage=state.load();
    if(stage!=idle){
        if(!warned && OSGetTime()-started>OSMillisecondsToTicks(3000)){
            warned=true;
            unsigned p=phase.load();
            note(stage==ready?"MapProbe: waiting for worker":p==1?"MapProbe: opening SD file":p==2?"MapProbe: writing log":"MapProbe: closing file");
        }
        return result;
    }
    if(!attempted && (pressed&(VPAD_BUTTON_X|VPAD_BUTTON_Y))){
        attempted=true;setupImage();
    }
    if(live && (OSGetTime()>=deadline || (pad.trigger&VPAD_BUTTON_HOME)) && !lock.test_and_set()){
        live=false;visible=false;checkState=0;feedbackAt=0;diag=3;
        lock.clear();note("Slate: preview ended");return result;
    }
    unsigned req=requestPreview.load();
    if(req==1||req==2)return result;
    if(req==3){
        requestPreview=0;
        if(!preview.surface.image){diag=5;note(reason);return result;}
        pressed=VPAD_BUTTON_Y;
    }
    if(live && feedbackAt && OSGetTime()>=feedbackAt){
        feedbackAt=0;diag=4;
        if(checkState==2){note("Slate: verified. TV + R for chart");return result;}
        if(checkState==4){note("Slate: GPU test failed. TV + Y exits");return result;}
        note(failed?"Slate: GPU sync failed":!testMode&&copies&&readHash.load()!=outputHash.load()?"Slate: chart mismatch":sentLive?"Slate: late DRC submitted":builtLive?"Slate: no matching DRC copy":seenLive?"Slate: readback failed":"Slate: no terrain texture");
    }
    bool cycle=live && (pressed&VPAD_BUTTON_R) && !(pressed&VPAD_BUTTON_Y);
    if(cycle && checkState==4 && testMode!=0)checkState=3;
    if(cycle && checkState!=3){
        if(checkState!=2){note(checkState==4?"Slate: failed. TV + Y exits":"Slate: checking");return result;}
        if(lock.test_and_set()){note("Slate: retry R");return result;}
        checkState=3;visible=true;deadline=OSGetTime()+OSMillisecondsToTicks(20000);
        feedbackAt=OSGetTime()+OSMillisecondsToTicks(2500);
        lock.clear();note("Chart | TV + R: RGB10");return result;
    }
    if(cycle||(pressed&VPAD_BUTTON_Y)||((pressed&VPAD_BUTTON_X)&&(choice==9||live))){
        if(!preview.surface.image){requestPreview=1;note("Slate: preparing GamePad");return result;}
        if(lock.test_and_set()){diag=6;note("Slate: busy, retry");return result;}
        visible=false;found=false;nextUpdate=0;
        restartTest();resetStats();seenLive=0;builtLive=0;sentLive=0;
        if(cycle)testMode=(testMode.load()+1)%6;
        else {if(!live)testMode=0;live=!live.load();}
        sourceHash=0;outputHash=0;copies=0;readHash=0;failed=0;
        if(!cycle)checkState=live?1u:0u;
        deadline=OSGetTime()+OSMillisecondsToTicks(20000);
        feedbackAt=live?OSGetTime()+OSMillisecondsToTicks(2500):0;
        lock.clear();
        diag=live?2u:3u;
        note(live?(cycle?tests[testMode.load()]:"Slate: offscreen test"):"Slate: GamePad restored");
        return result;
    }
    if(choice==9 && (pressed&VPAD_BUTTON_ZR)){note("Tests: TV + X");return result;}
    if(live && (pressed&capture)){note("TV + Y first to stop preview");return result;}
    if((pressed&VPAD_BUTTON_X)&&!image){note("MapProbe: image unavailable, use ZR");return result;}
    if(pressed&capture){
        started=OSGetTime();warned=false;phase=0;
        if(begin(choice,!(pressed&VPAD_BUTTON_ZR)))note(pressed&VPAD_BUTTON_ZR?"MapProbe: ZR armed":"MapProbe: image armed");
        else note("MapProbe: busy, retry");
    } else if(pressed&VPAD_BUTTON_R){choice=choice==0?9:choice==9?1:(choice+1)%9;note(labels[choice]);}
    return result;
}
namespace probe {
static PatchedFunctionHandle handles[11]{};
static unsigned countHooks=0;
static bool patcherReady=false;
static void removeHooks(){
    if(!patcherReady)return;
    unsigned left=0;
    PatchedFunctionHandle retry[11]{};
    while(countHooks){
        auto h=handles[--countHooks];
        if(FunctionPatcher_RemoveFunctionPatch(h)!=FUNCTION_PATCHER_RESULT_SUCCESS)retry[left++]=h;
    }
    while(left)handles[countHooks++]=retry[--left];
    if(!countHooks){FunctionPatcher_DeInitLibrary();patcherReady=false;}
}
static bool installHooks(){
    if(patcherReady)removeHooks();
    if(patcherReady||FunctionPatcher_InitLibrary()!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
    patcherReady=true;
    function_replacement_data_t hooks[]={
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetColorBuffer,LIBRARY_GX2,GX2SetColorBuffer,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetPixelTexture,LIBRARY_GX2,GX2SetPixelTexture,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetScissor,LIBRARY_GX2,GX2SetScissor,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2CopyColorBufferToScanBuffer,LIBRARY_GX2,GX2CopyColorBufferToScanBuffer,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SwapScanBuffers,LIBRARY_GX2,GX2SwapScanBuffers,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(VPADRead,LIBRARY_VPAD,VPADRead,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetDRCScale,LIBRARY_GX2,GX2SetDRCScale,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetDRCBuffer,LIBRARY_GX2,GX2SetDRCBuffer,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetTVScale,LIBRARY_GX2,GX2SetTVScale,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetTVBuffer,LIBRARY_GX2,GX2SetTVBuffer,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetContextState,LIBRARY_GX2,GX2SetContextState,FP_TARGET_PROCESS_GAME)
    };
    static_assert(sizeof hooks/sizeof hooks[0]==11);
    for(auto& hook:hooks){
        bool active=false;
        if(FunctionPatcher_AddFunctionPatch(&hook,&handles[countHooks],&active)!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
        ++countHooks;
        if(!active)return false;
    }
    return true;
}
}
