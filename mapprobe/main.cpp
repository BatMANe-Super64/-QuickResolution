// Super64 MapProbe v0.0.24. GX2 and candidate map metadata, optional candidate snapshot.
#include <coreinit/memorymap.h>
#include <coreinit/cache.h>
#include <coreinit/dynload.h>
#include <malloc.h>
#include <coreinit/time.h>
#include <gx2/surface.h>
#include <gx2/event.h>
#include <gx2/texture.h>
#include <gx2/draw.h>
#include <gx2/displaylist.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <unistd.h>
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
static const char* labels[]={"Normal","Pro","Rotate","Walk","FullMap","Zoom","Closed","OffTV","Other","Draw trace"};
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
static bool announce=false;
struct Rec{unsigned f,seq,kind,unit,w,h,fmt,pitch,x,y,count;};
static Rec rows[512];
static unsigned nr,seq,overflow,swaps;
static bool test,pass,clipOK,bound,haveMap,usedMap;
static GX2Texture mapTex{},oldTex{};
static uintptr_t targetAddr;
static void clearPass(){pass=clipOK=bound=false;targetAddr=0;}
static void resetFrame(){clearPass();haveMap=usedMap=false;}
static void record(unsigned kind,unsigned unit,const GX2Surface* s,unsigned x=0,unsigned y=0,unsigned n=0){
    if(nr==512){++overflow;return;}
    rows[nr++]={frame,seq,kind,unit,s?s->width:0,s?s->height:0,s?unsigned(s->format):0,s?s->pitch:0,x,y,n};
}
template<typename F> static void watch(F fn){
    if(state!=tracing)return;
    if(lock.test_and_set()){++busyDrops;return;}
    if(state==tracing){++seq;fn();}
    lock.clear();
}
static void noteTarget(const GX2ColorBuffer* b,unsigned unit){
    if(unit!=0){if(pass)bound=false;return;}
    if(pass)record(5,0,nullptr);
    clearPass();
    if(!b)return;
    auto& d=b->surface;
    pass=d.width==854&&d.height==480&&d.pitch==864&&unsigned(d.format)==0x19&&d.image;
    if(pass){targetAddr=reinterpret_cast<uintptr_t>(d.image);record(1,unit,&d);}
}
static void noteTex(const GX2Texture* t,unsigned u){
    if(!t){bound=false;return;}
    auto& d=t->surface;
    if(!pass && !u && d.width==192&&d.height==192&&d.pitch==192&&unsigned(d.format)==0x19&&d.image&&d.depth==1&&!unsigned(d.aa)){
        mapTex=*t;haveMap=true;record(6,u,&d);
    }
    if(!pass)return;
    record(2,u,&d,t->compMap,unsigned(d.tileMode));
    bound=false;
    if(!u&&d.width==854&&d.height==480&&d.image&&d.depth==1&&!unsigned(d.aa)&&
       d.dim==GX2_SURFACE_DIM_TEXTURE_2D && reinterpret_cast<uintptr_t>(d.image)!=targetAddr &&
       (unsigned(d.format)==0x19||unsigned(d.format)==0x1a||unsigned(d.format)==0x41a)){
        oldTex=*t;bound=true;
    }
}
static void dumpDraws(FILE* f){
    fprintf(f,"BIND test=%u rows=%u overflow=%u swaps=%u\n",unsigned(test),nr,overflow,swaps);
    for(unsigned i=0;i<nr;i++){
        auto& r=rows[i];
        fprintf(f,"DRAW f=%u seq=%u kind=%u unit=%u size=%ux%u fmt=%X pitch=%u a=%X b=%X count=%u\n",
            r.f,r.seq,r.kind,r.unit,r.w,r.h,r.fmt,r.pitch,r.x,r.y,r.count);
    }
}
static void setupImage(){
    if(OSDynLoad_Acquire("gx2",&gx)!=0 || OSDynLoad_Acquire("coreinit",&core)!=0)return;
    if(OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2DrawDone",reinterpret_cast<void**>(&pGX2DrawDone))!=0 || !pGX2DrawDone)return;
    if(OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2CopySurface",reinterpret_cast<void**>(&pGX2CopySurface))!=0 || !pGX2CopySurface)return;
    if(OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2CalcSurfaceSizeAndAlignment",reinterpret_cast<void**>(&pGX2CalcSurfaceSizeAndAlignment))!=0 || !pGX2CalcSurfaceSizeAndAlignment)return;
    if(OSDynLoad_FindExport(core,OS_DYNLOAD_EXPORT_FUNC,"DCInvalidateRange",reinterpret_cast<void**>(&pDCInvalidateRange))!=0 || !pDCInvalidateRange)return;
    if(OSDynLoad_FindExport(core,OS_DYNLOAD_EXPORT_FUNC,"DCFlushRange",reinterpret_cast<void**>(&pDCFlushRange))!=0 || !pDCFlushRange)return;
    image=static_cast<unsigned char*>(memalign(4096,imageBytes));
}
// GPU command order: capture the terrain at bind time, then save, overlay,
// submit once through the native DRC copy and restore the covered rectangle.
static decltype(&GX2CopySurfaceEx) rectCopy;
static decltype(&GX2GetDisplayListWriteStatus) writingList;
static GX2Surface terrain{},under{};
static std::atomic<unsigned> run{0},statusLog{0},hits{0},pads{0},placed{0},lists{0},mismatch{0};
static std::atomic_flag gpuLock=ATOMIC_FLAG_INIT;
static OSTime expires;
static bool fresh=false,retained=false;
static std::atomic<unsigned> stageID{0},nextID{1},repeats{0},mask{0};
static unsigned beforeHash,afterHash,variation;
static void snapshot();
static void candidate(const GX2Surface&);
static unsigned keyBit(const void* key){
    uintptr_t a=reinterpret_cast<uintptr_t>(key);
    return 1u<<(((a>>6)^(a>>12)^(a>>18))&31);
}
static unsigned digest(){
    unsigned h=2166136261u;
    for(unsigned i=0;i<imageBytes;i++)h=(h^image[i])*16777619u;
    return h;
}
static bool uploadStill(bool chart){
    if(chart){
        linear={};linear.dim=GX2_SURFACE_DIM_TEXTURE_2D;
        linear.width=linear.height=192;linear.depth=linear.mipLevels=1;
        linear.format=terrain.format;linear.use=GX2_SURFACE_USE_TEXTURE;
        linear.tileMode=GX2_TILE_MODE_LINEAR_SPECIAL;
        pGX2CalcSurfaceSizeAndAlignment(&linear);
        if(linear.pitch!=192||linear.imageSize!=imageBytes||!linear.alignment||
           reinterpret_cast<uintptr_t>(image)%linear.alignment)return false;
        linear.image=image;
        for(unsigned y=0;y<192;y++)for(unsigned x=0;x<192;x++){
            unsigned v=(((x/24)^(y/24))&1)?0xffffffffu:0xc0000000u;
            for(unsigned k=0;k<4;k++)image[4*(y*192+x)+k]=v>>(8*k);
        }
    }
    beforeHash=digest();
    for(unsigned i=4;i<imageBytes;i+=4)variation+=memcmp(image,image+i,4)!=0;
    pDCFlushRange(image,imageBytes);
    pGX2CopySurface(&linear,0,0,&terrain,0,0);
    if(!pGX2DrawDone())return false;
    memset(image,0,imageBytes);pDCFlushRange(image,imageBytes);
    pGX2CopySurface(&terrain,0,0,&linear,0,0);
    if(!pGX2DrawDone())return false;
    pDCInvalidateRange(image,imageBytes);afterHash=digest();
    return beforeHash==afterHash && variation>0;
}
static decltype(&GX2GetCurrentDisplayList) currentList;
struct PendingList {const void* key; unsigned bytes; unsigned epoch; GX2Surface tex;};
static PendingList pending[12]{};
static unsigned epoch=0,roundRobin=0;
static std::atomic<unsigned> tagged{0},closed{0},called{0},direct{0},embedded{0},matched{0},nested{0},bad{0},drcRecording{0},lost{0},unknown{0};
static void resetLists(){
    for(auto& p:pending)p.key=nullptr;
    epoch=0;roundRobin=0;mask=0;tagged=0;closed=0;called=0;direct=0;embedded=0;matched=0;nested=0;bad=0;drcRecording=0;lost=0;unknown=0;
}
static PendingList* lookup(const void* key){
    if(key)for(auto& p:pending)if(p.key==key)return &p;
    return nullptr;
}
static bool tag(const GX2Surface& t){
    void* ptr=nullptr;uint32_t bytes=0;
    if(!currentList(&ptr,&bytes)||!ptr){++unknown;return false;}
    auto* p=lookup(ptr);
    if(!p)p=&pending[roundRobin++%12];
    *p={ptr,0,epoch,t};mask.fetch_or(keyBit(ptr));++tagged;return true;
}
static void listEdge(const void* k,unsigned bytes,bool end){
    if(run!=2||stageID!=3||!(mask.load()&keyBit(k)))return;
    if(gpuLock.test_and_set()){++lost;return;}
    if(auto* p=lookup(k)){
        if(end&&bytes){p->bytes=bytes;++closed;}
        else p->key=nullptr;
    }
    gpuLock.clear();
}
static bool mappedTexture(const GX2Surface& s){
    uintptr_t a=reinterpret_cast<uintptr_t>(s.image);
    if(!a||s.imageSize<147456||s.imageSize>524288||a+s.imageSize<=a)return false;
    for(unsigned i=0;i<s.imageSize;i+=4096)if(!OSIsAddressValid(a+i))return false;
    return OSIsAddressValid(a+s.imageSize-1);
}
// An exact completed list is consumed once. Append the copy only after
// the outermost submission; queue order provides the GPU dependency.
static void submitted(const void* key,unsigned bytes,unsigned kind){
    if(run!=2||stageID!=3||!(mask.load()&keyBit(key)))return;
    if(kind==0)++called;else if(kind==1)++direct;else ++embedded;
    if(gpuLock.test_and_set()){++lost;return;}
    auto* p=lookup(key);
    if(p && run==2 && !fresh && OSGetTime()<expires){
        if(bytes && bytes==p->bytes && epoch-p->epoch<=1){
            GX2Surface t=p->tex;p->key=nullptr;++matched;
            if(writingList()){if(tag(t))++nested;}
            else if(mappedTexture(t)){
                pGX2CopySurface(&t,0,0,&terrain,0,0);
                fresh=true;++hits;
            }else ++bad;
        }else ++bad;
    }
    gpuLock.clear();
}
static bool prepare(){
    if(under.image)return true;
    if(!image||!gx)return false;
    if(OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2CopySurfaceEx",reinterpret_cast<void**>(&rectCopy))!=0||
       OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2GetDisplayListWriteStatus",reinterpret_cast<void**>(&writingList))!=0||
       OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2GetCurrentDisplayList",reinterpret_cast<void**>(&currentList))!=0||
       !currentList||!rectCopy||!writingList)return false;
    terrain={};terrain.dim=GX2_SURFACE_DIM_TEXTURE_2D;
    terrain.width=terrain.height=192;terrain.depth=terrain.mipLevels=1;
    terrain.format=GX2_SURFACE_FORMAT_UNORM_R10_G10_B10_A2;
    terrain.use=GX2_SURFACE_USE_TEXTURE;terrain.tileMode=static_cast<GX2TileMode>(4);
    pGX2CalcSurfaceSizeAndAlignment(&terrain);
    auto a=terrain.alignment,n=terrain.imageSize;
    if(!a||a>65536||(a&(a-1))||n<192*192*4||n>524288)return false;
    under=terrain;
    terrain.image=memalign(a<64?64:a,n);under.image=memalign(a<64?64:a,n);
    if(!terrain.image||!under.image){
        free(terrain.image);free(under.image);terrain.image=under.image=nullptr;return false;
    }
    pDCFlushRange(terrain.image,n);pDCFlushRange(under.image,n);
    return true;
}
static bool validPad(const GX2ColorBuffer& b){
    auto& d=b.surface;
    return d.image&&d.width==854&&d.height==480&&d.depth==1&&d.pitch==864&&
      unsigned(d.tileMode)==4&&unsigned(d.format)==0x19&&!unsigned(d.aa)&&
      d.swizzle==0xd0000&&d.imageSize==1658880&&d.alignment==2048&&
      unsigned(d.use)==2&&unsigned(d.dim)==1&&d.mipLevels==1&&
      b.viewNumSlices==1&&!b.viewMip&&!b.viewFirstSlice;
}
static void terrainBind(const GX2Surface& s){
    if(run!=2||stageID==1||s.width!=192||s.height!=192||unsigned(s.format)!=0x19||
       s.pitch!=192||s.depth!=1||unsigned(s.aa)||!s.image||unsigned(s.tileMode)!=4||
       s.imageSize<147456||s.dim!=GX2_SURFACE_DIM_TEXTURE_2D)return;
    if(gpuLock.test_and_set())return;
    if(run==2&&!fresh&&OSGetTime()<expires){
        if(stageID==2){if(!retained&&!found){src=s;found=true;}}
        else if(writingList()){++lists;tag(s);}
        else {pGX2CopySurface(&s,0,0,&terrain,0,0);fresh=true;++hits;}
    }
    gpuLock.clear();
}
template<typename F> static void present(const GX2ColorBuffer& b,F submit){
    if(run!=2||gpuLock.test_and_set()){submit();return;}
    ++pads;
    bool recording=writingList();if(recording)++drcRecording;
    if(run!=2||(!fresh&&!retained)||OSGetTime()>=expires||!validPad(b)||recording){
        if(!validPad(b))++mismatch;
        fresh=false;gpuLock.clear();submit();return;
    }
    if(!fresh)++repeats;
    retained=true;fresh=false;
    GX2Surface dest=b.surface;
    GX2Rect area{328,144,520,336},square{0,0,192,192};
    GX2Point zero{0,0},pos{328,144};
    rectCopy(&dest,0,0,&under,0,0,1,&area,&zero);
    rectCopy(&terrain,0,0,&dest,0,0,1,&square,&pos);
    submit();
    rectCopy(&under,0,0,&dest,0,0,1,&square,&pos);
    ++placed;gpuLock.clear();
}
static void tickTest(){
    if(!run||gpuLock.test_and_set())return;
    ++epoch;
    if(run==1){
        resetLists();stageID=nextID.load();nextID=stageID%3+1;retained=false;repeats=0;
        beforeHash=afterHash=variation=0;found=done=pixels=false;
        fresh=false;hits=0;pads=0;placed=0;lists=0;mismatch=0;
        if(prepare()&&!writingList()){
            bool ok=stageID!=1||uploadStill(true);
            if(ok){if(stageID==1){fresh=true;++hits;}expires=OSGetTime()+OSMillisecondsToTicks(6000);run=2;}
            else {run=4;statusLog=3;}
        }else {run=4;statusLog=2;}
    }else if(run==4){gpuLock.clear();return;}
    else if(run==3||OSGetTime()>=expires){
        fresh=found=pixels=false;run=4;statusLog=1;
    }else if(stageID==2 && found && !retained && !fresh){
        if(writingList()){found=false;++lists;}
        else {
            pixels=true;done=false;snapshot();pixels=false;
            if(resultText[0]=='c' && uploadStill(false)){fresh=true;++hits;}
            else {run=4;statusLog=3;}
        }
    }
    gpuLock.clear();
}
static void releaseImage(){
    run=0;free(terrain.image);free(under.image);terrain={};under={};
    free(image);image=nullptr;
    if(core){OSDynLoad_Release(core);core={};}
    if(gx){OSDynLoad_Release(gx);gx={};}
}
static void candidate(const GX2Surface& s){
    if(s.width!=192||s.height!=192||unsigned(s.format)!=0x19||s.pitch!=192||!s.image)return;
    if(lock.test_and_set())return;
    if((state==tracing && pixels && !done) && !found){
        if(s.depth==1 && s.dim==GX2_SURFACE_DIM_TEXTURE_2D && !unsigned(s.aa) &&
           s.imageSize>=imageBytes && s.imageSize<=1024*1024){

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
struct Layout {unsigned w,h,pitch,fmt,tile,use,align,bytes,swizzle,aa,dim,depth,levels,mip,first,slices;};
static Layout drc{};
static bool dedicated=false;
static bool begin(unsigned mode,bool want,bool attempt=false,bool separate=false){
    if(mode>=9 || lock.test_and_set())return false;
    bool ok=state.load()==idle;
    if(ok){
        for(unsigned j=0;j<size;j++) table[used[j]].count=0;
        pixels=want;found=done=false;src={};sourceFrame=0;resultText="no-match";
        dedicated=separate;resetFrame();nr=seq=overflow=swaps=0;test=attempt;
        drc={};size=events=miss=frame=0;busyDrops=0;label=mode;++serial;state=armed;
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
    else if(state==tracing){resetFrame();snapshot();sample(++frame);if(frame>=4)state=ready;}
    lock.clear();
}
static void observe(Key k,const GX2ColorBuffer* display=nullptr){
    if(state.load(std::memory_order_relaxed)!=tracing || dedicated)return;
    if(lock.test_and_set()){++busyDrops;return;}
    if(state==tracing){
        if(display && !drc.w){
            const auto& d=display->surface;
            drc={d.width,d.height,d.pitch,unsigned(d.format),unsigned(d.tileMode),unsigned(d.use),
                 d.alignment,d.imageSize,d.swizzle,unsigned(d.aa),unsigned(d.dim),d.depth,d.mipLevels,
                 display->viewMip,display->viewFirstSlice,display->viewNumSlices};
        }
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
    fprintf(f,"BEGIN MapProbe 0.0.24 title=%08X capture=%u label=%s frames=%u events=%u unique=%u dropped=%u\n",
        title,serial,labels[label],frame,events,size,miss+busyDrops.load());
    for(unsigned i=0;i<=frame;++i){
        const auto &s=samples[i];
        fprintf(f,"MAP boundary=%u event=%u signature=%X status=%s candidateMode=%u mapPtr=%08X towerWord=%08X\n",
                i,s.event,s.signature,s.status,s.mode,s.map,s.bits);
    }
    if(drc.w)fprintf(f,"DRC_LAYOUT %ux%u pitch=%u fmt=%X tile=%u use=%X align=%u bytes=%u swizzle=%X aa=%u dim=%u depth=%u levels=%u mip=%u first=%u slices=%u\n",
        drc.w,drc.h,drc.pitch,drc.fmt,drc.tile,drc.use,drc.align,drc.bytes,drc.swizzle,drc.aa,drc.dim,drc.depth,drc.levels,drc.mip,drc.first,drc.slices);
    else fprintf(f,"DRC_LAYOUT missing\n");
    dumpDraws(f);
    if(dedicated)return fprintf(f,"END %u\n",serial)>0 && fflush(f)==0 && !ferror(f);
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
WUPS_PLUGIN_VERSION("v0.0.24");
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
static bool workerRunning,notifyReady;
alignas(64) static OSThread thread;
alignas(64) static unsigned char stack[32768];

static void note(const char* text){
    if(!notifyReady)return;
    NotificationModuleHandle handle{};
    if(NotificationModule_AddDynamicNotification(text,&handle)==NOTIFICATION_MODULE_RESULT_SUCCESS)
        NotificationModule_FinishDynamicNotification(handle,1.8f);
}
static unsigned saveDrawTrace(){
    char path[112],line[320],end[48];
    const auto stamp=(unsigned long long)OSGetTime();
    FILE* f=nullptr;
    for(const char* root:{"fs:/vol/external01/","sd:/"}){
        snprintf(path,sizeof path,"%smap-draw-%llu.txt",root,stamp);
        f=fopen(path,"wb");
        if(f)break;
    }
    if(!f)return 5;
    phase=2;
    bool ok=report(f,titleID);
    bool synced=ok && fflush(f)==0;
    phase=3;
    if(fclose(f)!=0||!ok)return 2;
    f=fopen(path,"rb");
    if(!f)return 6;
    snprintf(end,sizeof end,"END %u\n",serial);
    unsigned draws=0;
    bool header=false,bind=false,finished=false;
    while(fgets(line,sizeof line,f)){
        if(strstr(line,"BEGIN MapProbe 0.0.24 ")==line)header=true;
        if(strstr(line,"BIND ")==line)bind=true;
        if(strstr(line,"DRAW ")==line)++draws;
        finished=strcmp(line,end)==0;
    }
    ok=header && bind && finished && draws==nr && !ferror(f);
    if(fclose(f)!=0||!ok)return 6;
    if(!draws)return 7;
    return synced?8:9;
}
static int writer(int,const char**){
    do {
        unsigned event=statusLog.exchange(0);
        if(event){
            FILE* f=fopen("fs:/vol/external01/map-rect.txt","a");
            if(!f)f=fopen("sd:/map-rect.txt","a");
            bool ok=f && fprintf(f,"RECT v0.0.24 status=%u terrain=%u drc=%u placed=%u listSkip=%u mismatch=%u\n",event,hits.load(),pads.load(),placed.load(),lists.load(),mismatch.load())>0;
            if(ok)ok=fprintf(f,"LIST tagged=%u ended=%u calls=%u direct=%u copied=%u matched=%u nested=%u rejected=%u drcRecording=%u lockDrops=%u unknown=%u\n",tagged.load(),closed.load(),called.load(),direct.load(),embedded.load(),matched.load(),nested.load(),bad.load(),drcRecording.load(),lost.load(),unknown.load())>0;
            if(ok)ok=fprintf(f,"STAGE id=%u reused=%u before=%08X after=%08X varied=%u\n",stageID.load(),repeats.load(),beforeHash,afterHash,variation)>0;
            if(f && fclose(f))ok=false;
            message=!ok?13u:event==2?12u:event==3?14u:placed?10u:11u;
            run=0;
        }
        unsigned expected=ready;
        if(state.compare_exchange_strong(expected,saving)){
            phase=1;
            if(dedicated){message=saveDrawTrace();state=idle;continue;}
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
static bool session=false;
static void finish(){
    enabled=false;
    removeHooks();
    if(!session)return;
    session=false;
    enabled=false;
    if(workerRunning){stop=true;OSJoinThread(&thread,nullptr);workerRunning=false;}
    releaseImage();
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
    session=true;
    notifyReady=NotificationModule_InitLibrary()==NOTIFICATION_MODULE_RESULT_SUCCESS;
    if(!installHooks()){note("MapProbe: hook setup failed");finish();return;}
    setupImage();
    run=0;nextID=1;statusLog=0;gpuLock.clear();announce=true;
    titleID=unsigned(id);choice=0;consumed=0;serial=0;message=0;state=idle;stop=false;
    workerRunning=OSCreateThread(&thread,writer,0,nullptr,stack+sizeof stack,sizeof stack,20,OS_THREAD_ATTRIB_AFFINITY_ANY);
    if(workerRunning){OSResumeThread(&thread);enabled=true;}else finish();
}
ON_APPLICATION_REQUESTS_EXIT(){probe::enabled=false;}
ON_APPLICATION_ENDS(){probe::finish();}
DEINITIALIZE_PLUGIN(){probe::finish();}

DECL_FUNCTION(void,GX2BeginDisplayListEx,void* ptr,uint32_t bytes,BOOL flag){
    if(probe::enabled)probe::listEdge(ptr,0,false);
    real_GX2BeginDisplayListEx(ptr,bytes,flag);
}
DECL_FUNCTION(uint32_t,GX2EndDisplayList,void* ptr){
    auto bytes=real_GX2EndDisplayList(ptr);
    if(probe::enabled)probe::listEdge(ptr,bytes,true);
    return bytes;
}
DECL_FUNCTION(void,GX2CallDisplayList,const void* ptr,uint32_t bytes){
    real_GX2CallDisplayList(ptr,bytes);
    if(probe::enabled)probe::submitted(ptr,bytes,0);
}
DECL_FUNCTION(void,GX2DirectCallDisplayList,const void* ptr,uint32_t bytes){
    real_GX2DirectCallDisplayList(ptr,bytes);
    if(probe::enabled)probe::submitted(ptr,bytes,1);
}
DECL_FUNCTION(void,GX2CopyDisplayList,const void* ptr,uint32_t bytes){
    real_GX2CopyDisplayList(ptr,bytes);
    if(probe::enabled)probe::submitted(ptr,bytes,2);
}
DECL_FUNCTION(void,GX2SetColorBuffer,const GX2ColorBuffer* b,GX2RenderTarget slot){
    if(probe::state.load(std::memory_order_relaxed)==probe::tracing && probe::enabled && b)
        probe::surface(probe::target,unsigned(slot),b->surface);
    probe::watch([&]{probe::noteTarget(b,unsigned(slot));});
    real_GX2SetColorBuffer(b,slot);
}
DECL_FUNCTION(void,GX2SetPixelTexture,const GX2Texture* t,uint32_t unit){
    if(probe::state.load(std::memory_order_relaxed)==probe::tracing && probe::enabled && t)
        {probe::surface(probe::texture,unit,t->surface);if(unit==0)probe::candidate(t->surface);}
    probe::watch([&]{probe::noteTex(t,unit);});
    if(probe::enabled && probe::run==2 && t && unit==0)probe::terrainBind(t->surface);
    real_GX2SetPixelTexture(t,unit);
}
namespace probe {
template<typename F> static void drawProbe(unsigned kind,unsigned mode,unsigned n,unsigned instances,F draw){
    bool swap=false;
    GX2Texture backup{},replacement{};
    watch([&]{
        if(!pass)return;
        swap=test && bound && clipOK && haveMap && !usedMap && !busyDrops && !overflow &&
             instances==1 && (n==3||n==4||n==6) &&
             reinterpret_cast<uintptr_t>(mapTex.surface.image)!=targetAddr &&
             oldTex.surface.image!=mapTex.surface.image && oldTex.surface.dim==mapTex.surface.dim;
        record(kind,mode,bound?&oldTex.surface:nullptr,instances,unsigned(swap),n);
        if(swap){backup=oldTex;replacement=mapTex;usedMap=true;++swaps;}
        bound=false;
    });
    if(swap)real_GX2SetPixelTexture(&replacement,0);
    draw();
    if(swap)real_GX2SetPixelTexture(&backup,0);
}
}
DECL_FUNCTION(void,GX2DrawEx,GX2PrimitiveMode mode,uint32_t count,uint32_t offset,uint32_t instances){
    probe::drawProbe(7,unsigned(mode),count,instances,[&]{real_GX2DrawEx(mode,count,offset,instances);});
}
DECL_FUNCTION(void,GX2DrawIndexedEx,GX2PrimitiveMode mode,uint32_t count,GX2IndexType type,const void* indices,uint32_t offset,uint32_t instances){
    probe::drawProbe(8,unsigned(mode),count,instances,[&]{real_GX2DrawIndexedEx(mode,count,type,indices,offset,instances);});
}
DECL_FUNCTION(void,GX2SetScissor,uint32_t x,uint32_t y,uint32_t w,uint32_t h){
    if(probe::state.load(std::memory_order_relaxed)==probe::tracing && probe::enabled)
        probe::observe({probe::clip,0,w,h,0,0,x,y,0});
    probe::watch([&]{if(probe::pass){probe::clipOK=!x&&!y&&w==854&&h==480;probe::record(3,0,nullptr,w,h);}});
    real_GX2SetScissor(x,y,w,h);
}
DECL_FUNCTION(void,GX2CopyColorBufferToScanBuffer,const GX2ColorBuffer* b,GX2ScanTarget dst){
    if(probe::state.load(std::memory_order_relaxed)==probe::tracing && probe::enabled && b)
    {
        const auto& d=b->surface;
        probe::observe({probe::scan,unsigned(dst),d.width,d.height,unsigned(d.format),d.pitch,0,0,reinterpret_cast<uintptr_t>(d.image)},dst==GX2_SCAN_TARGET_DRC?b:nullptr);
    }
    probe::watch([&]{probe::record(4,unsigned(dst),b?&b->surface:nullptr);probe::clearPass();});
    if(probe::enabled && b && dst==GX2_SCAN_TARGET_DRC && probe::run==2)
        probe::present(*b,[&]{real_GX2CopyColorBufferToScanBuffer(b,dst);});
    else real_GX2CopyColorBufferToScanBuffer(b,dst);
}
DECL_FUNCTION(void,GX2SwapScanBuffers){
    if(probe::enabled && (probe::state==probe::armed||probe::state==probe::tracing))probe::boundary();
    if(probe::enabled && probe::run && probe::run!=4)probe::tickTest();
    real_GX2SwapScanBuffers();
}
DECL_FUNCTION(int32_t,VPADRead,VPADChan chan,VPADStatus* buffers,uint32_t count,VPADReadError* error){
    int32_t result=real_VPADRead(chan,buffers,count,error);
    using namespace probe;
    if(!enabled||chan!=VPAD_CHAN_0||result<=0||!buffers||(error&&*error!=VPAD_READ_SUCCESS))return result;
    if(announce){announce=false;note("MapProbe 0.0.24 | TV + Y: rectangle");}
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
    if((pressed&VPAD_BUTTON_Y)&&state!=idle){note("Slate: capture busy, retry TV + Y");}
    if(run==2 && (pad.trigger&VPAD_BUTTON_HOME))run=3;
    unsigned msg=message.exchange(0);
    if(msg>=10)note(msg==14?"Slate: pixel check failed":msg==10?"Slate: rectangle submitted":msg==11?"Slate: no matching pass":msg==12?"Slate: GPU setup failed":"Slate: log failed");
    else if(msg>=5)note(msg==5?"Trace: SD open failed":msg==6?"Trace: readback failed":msg==7?"Trace: zero rows":msg==8?"map-draw: read OK":"map-draw: read OK, sync failed");
    else if(msg)note(msg==1?"MapProbe: saved":msg==3?"MapProbe: BMP + RAW saved":msg==4?"MapProbe: no image, see log":"MapProbe: SD write failed");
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
    if(run){if(run==2&&(pressed&VPAD_BUTTON_Y))run=3;return result;}
    if((pressed&VPAD_BUTTON_Y)&&!(pad.hold&VPAD_BUTTON_R)){
        unsigned id=nextID.load();run=1;note(id==1?"1 Checker 6s":id==2?"2 Frozen terrain 6s":"3 Live terrain 6s");return result;
    }
    if((pressed&VPAD_BUTTON_Y)||(choice==9&&(pressed&capture))){
        bool attempt=false;
        started=OSGetTime();warned=false;phase=0;
        if(begin(choice==9?0:choice,false,attempt,true))note(attempt?"Slate: guarded bind":"Trace started - wait for verified");
        else note("MapProbe: retry");
        return result;
    }
    if((pressed&VPAD_BUTTON_X)&&!image){note("MapProbe: image unavailable, use ZR");return result;}
    if(pressed&capture){
        started=OSGetTime();warned=false;phase=0;
        if(begin(choice,!(pressed&VPAD_BUTTON_ZR)))note(pressed&VPAD_BUTTON_ZR?"MapProbe: ZR armed":"MapProbe: image armed");
        else note("MapProbe: busy, retry");
    } else if(pressed&VPAD_BUTTON_R){choice=choice==0?9:choice==9?1:(choice+1)%9;note(labels[choice]);}
    return result;
}

// No .wups.load replacements. Handles belong to one BOTW session.
namespace probe {
static PatchedFunctionHandle handles[13]{};
static unsigned countHooks=0;
static bool patcherReady=false;
static void removeHooks(){
    if(!patcherReady)return;
    unsigned left=0;
    PatchedFunctionHandle retry[13]{};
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
        REPLACE_FUNCTION_FOR_PROCESS(GX2DrawEx,LIBRARY_GX2,GX2DrawEx,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2DrawIndexedEx,LIBRARY_GX2,GX2DrawIndexedEx,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2CallDisplayList,LIBRARY_GX2,GX2CallDisplayList,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2DirectCallDisplayList,LIBRARY_GX2,GX2DirectCallDisplayList,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2CopyDisplayList,LIBRARY_GX2,GX2CopyDisplayList,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2BeginDisplayListEx,LIBRARY_GX2,GX2BeginDisplayListEx,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2EndDisplayList,LIBRARY_GX2,GX2EndDisplayList,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(VPADRead,LIBRARY_VPAD,VPADRead,FP_TARGET_PROCESS_GAME)
    };
    static_assert(sizeof hooks/sizeof hooks[0]==13);
    for(auto& hook:hooks){
        bool active=false;
        if(FunctionPatcher_AddFunctionPatch(&hook,&handles[countHooks],&active)!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
        ++countHooks;
        if(!active)return false;
    }
    return true;
}
}
