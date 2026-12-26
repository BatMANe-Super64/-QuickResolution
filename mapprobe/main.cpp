// Super64 MapProbe v0.0.49. GX2 and candidate map metadata, optional candidate snapshot.
#include <coreinit/memorymap.h>
#include <coreinit/cache.h>
#include <coreinit/dynload.h>
#include <malloc.h>
#include <coreinit/time.h>
#include <gx2/surface.h>
#include <gx2/mem.h>
#include <gx2/event.h>
#include <gx2/texture.h>
#include <gx2/draw.h>
#include <gx2/displaylist.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cerrno>
#include <cstring>
#include <initializer_list>
#include <unistd.h>
namespace probe {
enum State : unsigned { idle, sampling, sampleDone, summary, armed, tracing, ready, saving, timing, timed, viewing };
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
static const char* labels[]={"Normal","Pro","Rotate","Walk","FullMap","Zoom","Closed","OffTV","Other"};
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
static void setupImage(){
    if(OSDynLoad_Acquire("gx2",&gx)!=0 || OSDynLoad_Acquire("coreinit",&core)!=0)return;
    if(OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2DrawDone",reinterpret_cast<void**>(&pGX2DrawDone))!=0 || !pGX2DrawDone)return;
    if(OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2CopySurface",reinterpret_cast<void**>(&pGX2CopySurface))!=0 || !pGX2CopySurface)return;
    if(OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2CalcSurfaceSizeAndAlignment",reinterpret_cast<void**>(&pGX2CalcSurfaceSizeAndAlignment))!=0 || !pGX2CalcSurfaceSizeAndAlignment)return;
    if(OSDynLoad_FindExport(core,OS_DYNLOAD_EXPORT_FUNC,"DCInvalidateRange",reinterpret_cast<void**>(&pDCInvalidateRange))!=0 || !pDCInvalidateRange)return;
    if(OSDynLoad_FindExport(core,OS_DYNLOAD_EXPORT_FUNC,"DCFlushRange",reinterpret_cast<void**>(&pDCFlushRange))!=0 || !pDCFlushRange)return;
    image=static_cast<unsigned char*>(memalign(4096,imageBytes));
}
static decltype(&GX2GetDisplayListWriteStatus) writingList;
static std::atomic<unsigned> mask{0};
// Passive motion diagnostic: one small readback in flight. No waits or DRC writes.
static decltype(&GX2GetRetiredTimeStamp) retiredStamp;
static decltype(&GX2GetLastSubmittedTimeStamp) submittedStamp;
static unsigned char* staging=nullptr;
static GX2Surface motionSource{},motionDest{};
static bool boundMotion=false,flight=false,motionDisabled=false;
static OSTime fenceBase=0,fence=0;
struct Motion {
    OSTime start=0,last=0,next=0,peak=0,basePeak=0;
    unsigned baseline=0,active=0,queued=0,reads=0,updates=0,invalid=0,lastHash=0;
};
static Motion motion;
// GPU-only backup and restoration in scan command order. CPU writes only
// an inactive linear surface after its last GPU reader has retired.
// Collect CPU call durations only. Convert ticks and write files on the worker.
static std::atomic<unsigned> phase{0},lastSwapTicks{0};
struct Costs {
    unsigned gap=0,swap=0,poll=0,tile=0,sample=0,backup=0,upload=0,uploadCache=0;
    unsigned submit=0,restore=0,restoreCache=0,sends=0;
};
struct Profile {
    Costs current{},first{},worst{};
    OSTime drainStart=0,drainEnd=0;
    unsigned frames=0;
};
static Profile profile;
static void closeInterval(OSTime gap){
    auto& c=profile.current;
    c.gap=unsigned(gap);c.swap=lastSwapTicks.exchange(0);
    if(c.sends){
        if(!profile.frames++)profile.first=c;
        if(c.gap>=profile.worst.gap)profile.worst=c;
    }
    c={};
}
static unsigned us(unsigned ticks){
    return unsigned((static_cast<unsigned long long>(ticks)*1000)/OSMillisecondsToTicks(1));
}
static bool logCosts(FILE* f,const char* tag,const Costs& r){
    return fprintf(f,"CPU_US %s gap=%u prevSwap=%u poll=%u tile=%u sample=%u backup=%u upload=%u uploadCache=%u submit=%u restore=%u restoreCache=%u sends=%u\n",
        tag,us(r.gap),us(r.swap),us(r.poll),us(r.tile),us(r.sample),us(r.backup),us(r.upload),
        us(r.uploadCache),us(r.submit),us(r.restore),us(r.restoreCache),r.sends)>0;
}
struct Trial {
    unsigned sent=0,updates=0,hash=0,sentHash=0,lastSwapSent=0;
    int front=-1,waiting=-1;
    OSTime base=0,stamp=0,first=0,last=0;
    bool draining=false,blocked=false;
    const char* why="sampling";
};
static Trial trial;
static GX2Surface canvas[2]{},savedPad{};
static std::atomic<bool> trialCancel{false};
static bool setupTrial();
static void endTrial(const char* why){
    if(trial.draining)return;
    profile.drainStart=OSGetTime();
    trial.why=why;trial.draining=true;
    trial.base=submittedStamp();trial.stamp=0;
}
static bool retiredTrial(){
    if(!trial.stamp){
        OSTime t=submittedStamp();
        if(t<=trial.base)return false;
        trial.stamp=t;
    }
    return retiredStamp()>=trial.stamp;
}
static void finishTrial(bool timeout);
// Discover the 192x192 scatter offsets on this console. One private
// linear upload per title; subsequent map updates never detile a full frame.
static unsigned* offsets=nullptr;
static GX2Surface ramp{};
static bool mappedTile=false,calPending=false;
static unsigned mapCount=0,calTicks=0,copyTicks=0;
static OSTime calStart=0;
struct TileReport {
    unsigned visible=0,duplicate=0,swapped=0,copyDiff=0,mapDiff=0,padDiff=0;
    unsigned firstA=0,firstB=0;
};
static TileReport tiles;
static bool copyingTiles=false;
static bool indexTiles(const unsigned* a,const unsigned* b,unsigned count){
    // The terrain sampler has not started. Reuse its scratch space as a bitset.
    constexpr unsigned pixels=854*480;
    memset(staging,0,(pixels+7)/8);
    tiles={};mapCount=0;
    tiles.firstA=a[0];tiles.firstB=b[0];
    for(unsigned i=0;i<count;i++){
        unsigned marker=a[i],id=marker-0x42600000u;
        if(id>=pixels){
            tiles.swapped+=__builtin_bswap32(marker)-0x42600000u<pixels;
            tiles.padDiff+=marker!=b[i];continue;
        }
        unsigned bit=1u<<(id%8);
        if(staging[id/8]&bit){++tiles.duplicate;continue;}
        staging[id/8]|=bit;
        ++tiles.visible;
        tiles.copyDiff+=marker!=b[i];
        unsigned x=id%854,y=id/854;
        if(x>=328&&x<520&&y>=144&&y<336){
            offsets[(y-144)*192+x-328]=i;
            tiles.mapDiff+=marker!=b[i];++mapCount;
        }
    }
    return tiles.visible==pixels&&!tiles.duplicate&&!tiles.copyDiff&&mapCount==192*192;
}
static void clearCanvas(GX2Surface& d){
    auto* pixels=static_cast<unsigned*>(d.image);
    // Wii U CPU is big-endian; RGB10A2 alpha occupies the final byte.
    for(unsigned i=0;i<d.imageSize/4;i++)pixels[i]=0xc0u;
    pDCFlushRange(d.image,d.imageSize);
}
static bool calibrateTile(OSTime now){
    if(!calPending){
        if(writingList())return false;
        calStart=now;
        OSTime t=OSGetTime();
        pGX2CopySurface(&ramp,0,0,&canvas[0],0,0);
        calTicks=unsigned(OSGetTime()-t);copyTicks=0;copyingTiles=false;
        trial.base=submittedStamp();trial.stamp=0;calPending=true;
        return false;
    }
    if(!retiredTrial()){
        if(now-calStart>OSMillisecondsToTicks(2000)){trial.why="tile-timeout";finishTrial(true);}
        return false;
    }
    if(!copyingTiles){
        if(writingList())return false;
        OSTime t=OSGetTime();
        pGX2CopySurface(&canvas[0],0,0,&canvas[1],0,0);
        copyTicks=unsigned(OSGetTime()-t);
        copyingTiles=true;trial.base=submittedStamp();trial.stamp=0;
        return false;
    }
    calPending=false;
    for(auto& d:canvas)pDCInvalidateRange(d.image,d.imageSize);
    mappedTile=indexTiles(static_cast<unsigned*>(canvas[0].image),static_cast<unsigned*>(canvas[1].image),canvas[0].imageSize/4);
    if(!mappedTile||copyTicks>OSMillisecondsToTicks(35)){
        trial.why=mappedTile?"tiled-copy-slow":tiles.duplicate?"duplicate-marker":
            tiles.visible!=854*480?(tiles.swapped>200000?"marker-endian":"linear-upload"):
            tiles.mapDiff?"map-copy-diff":"visible-copy-diff";
        mappedTile=false;finishTrial(false);return false;
    }
    for(auto& d:canvas)clearCanvas(d);
    clearCanvas(savedPad);
    return true;
}
static void prepareTile(){
    if(trial.waiting>=0){
        if(!retiredTrial())return;
        trial.waiting=-1;
    }
    if(!motion.reads||(trial.front>=0&&trial.hash==motion.lastHash))return;
    int next=trial.front==0?1:0;
    auto& d=canvas[next];
    auto* data=static_cast<unsigned*>(d.image);
    for(unsigned i=0;i<192*192;i++)memcpy(data+offsets[i],image+4*i,4);
    pDCFlushRange(d.image,d.imageSize);
    if(trial.front>=0){
        trial.waiting=trial.front;
        trial.base=submittedStamp();trial.stamp=0;
    }
    trial.front=next;trial.hash=motion.lastHash;
}
static void finishTrial(bool timeout){
    profile.drainEnd=OSGetTime();
    trial.blocked=timeout;
    motionDisabled=timeout;
    state=sampleDone;
}

static bool setupMotion(){
    if(motionDisabled||flight||!image)return false;
    if(staging)return true;
    if(
        OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2GetRetiredTimeStamp",reinterpret_cast<void**>(&retiredStamp))!=0||
        OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2GetLastSubmittedTimeStamp",reinterpret_cast<void**>(&submittedStamp))!=0||
        !retiredStamp||!submittedStamp)return false;
    staging=static_cast<unsigned char*>(memalign(4096,imageBytes));
    return staging!=nullptr;
}
static void motionBind(const GX2Surface& t){
    if(t.width!=192||t.height!=192||t.pitch!=192||unsigned(t.format)!=0x19||
       t.depth!=1||t.dim!=GX2_SURFACE_DIM_TEXTURE_2D||unsigned(t.aa)||!t.image||
       t.imageSize<imageBytes||t.imageSize>1024*1024||unsigned(t.tileMode)!=4)return;
    if(lock.test_and_set())return;
    if(state==sampling){motionSource=t;boundMotion=true;}
    lock.clear();
}
static void pollMotion(){
    if(!flight)return;
    if(!fence){
        OSTime t=submittedStamp();
        if(t<=fenceBase)return;
        fence=t;
    }
    if(retiredStamp()<fence)return;
    flight=false;
    pDCInvalidateRange(staging,imageBytes);
    unsigned hash=2166136261u;
    bool varied=false;
    for(unsigned i=0;i<imageBytes;i+=4){
        for(unsigned k=0;k<4;k++){
            unsigned m=k==3?63u:255u;
            unsigned v=staging[i+k]&m;
            varied|=v!=(staging[k]&m);
            hash=(hash^v)*16777619u;
        }
    }
    if(!varied){++motion.invalid;return;}
    if(motion.reads&&hash!=motion.lastHash)++motion.updates;
    if(!motion.reads||motion.lastHash!=hash)memcpy(image,staging,imageBytes);
    motion.lastHash=hash;++motion.reads;
}
// Private source-layout calibration. Never read or modify the game's allocation.
static GX2Surface sourceRamp{},sourceTiled{};
static bool sourceCalPending=false;
static unsigned sourceMapped=0,sourceDuplicates=0;
static unsigned sourceOffsets[192*192];
static bool sourceCalibration(const GX2Surface& layout){
    if(!sourceCalPending){
        if(sourceRamp.image||sourceTiled.image)return false;
        sourceRamp=layout;sourceRamp.image=nullptr;sourceRamp.mipmaps=nullptr;
        sourceRamp.tileMode=GX2_TILE_MODE_LINEAR_SPECIAL;sourceRamp.swizzle=0;
        pGX2CalcSurfaceSizeAndAlignment(&sourceRamp);
        sourceTiled=layout;sourceTiled.image=nullptr;sourceTiled.mipmaps=nullptr;
        if(sourceRamp.pitch!=192||sourceRamp.imageSize!=imageBytes||
           !sourceRamp.alignment||!sourceTiled.alignment||
           sourceTiled.imageSize<imageBytes||sourceTiled.imageSize>1024*1024)return false;
        sourceRamp.image=memalign(sourceRamp.alignment,sourceRamp.imageSize);
        sourceTiled.image=memalign(sourceTiled.alignment,sourceTiled.imageSize);
        if(!sourceRamp.image||!sourceTiled.image)return false;
        auto* p=static_cast<unsigned*>(sourceRamp.image);
        for(unsigned i=0;i<192*192;i++)p[i]=0x42600000u+i;
        memset(sourceTiled.image,0,sourceTiled.imageSize);
        pDCFlushRange(sourceRamp.image,sourceRamp.imageSize);
        pDCFlushRange(sourceTiled.image,sourceTiled.imageSize);
        pGX2CopySurface(&sourceRamp,0,0,&sourceTiled,0,0);
        fenceBase=submittedStamp();fence=0;sourceCalPending=true;
        return true;
    }
    return true;
}
static bool pollSourceCalibration(){
    if(!sourceCalPending)return false;
    if(!fence){auto stamp=submittedStamp();if(stamp<=fenceBase)return false;fence=stamp;}
    if(retiredStamp()<fence)return false;
    pDCInvalidateRange(sourceTiled.image,sourceTiled.imageSize);
    memset(sourceOffsets,0xff,sizeof sourceOffsets);
    auto* p=static_cast<unsigned*>(sourceTiled.image);
    sourceMapped=sourceDuplicates=0;
    for(unsigned i=0;i<sourceTiled.imageSize/4;i++){
        unsigned id=p[i]-0x42600000u;
        if(id>=192*192)continue;
        if(sourceOffsets[id]!=0xffffffffu){++sourceDuplicates;continue;}
        sourceOffsets[id]=i;++sourceMapped;
    }
    sourceCalPending=false;
    free(sourceRamp.image);free(sourceTiled.image);
    sourceRamp={};sourceTiled={};
    return true;
}
static void motionSwap(){
    if(lock.test_and_set())return;
    if(state!=sampling){lock.clear();return;}
    auto& m=motion;
    OSTime now=OSGetTime();
    // Extraction-only trial: no framebuffer calibration or presentation.
    if(!m.start){m.start=m.last=now;m.next=now+OSMillisecondsToTicks(1000);}
    OSTime elapsed=now-m.start,gap=now-m.last;m.last=now;
    if(elapsed<OSMillisecondsToTicks(1000)){++m.baseline;if(gap>m.basePeak)m.basePeak=gap;}
    else{++m.active;if(gap>m.peak)m.peak=gap;}
    bool have=boundMotion;boundMotion=false;
    closeInterval(gap);
    if(sourceCalPending){
        if(pollSourceCalibration()){trial.why=sourceMapped==192*192&&!sourceDuplicates?"source-cal-pass":"source-cal-fail";finishTrial(false);}
        else if(elapsed>=OSMillisecondsToTicks(5000)){trial.why="source-cal-timeout";finishTrial(true);}
        lock.clear();return;
    }
    if(have&&!writingList()){
        if(!sourceCalibration(motionSource)){trial.why="source-cal-setup-fail";finishTrial(true);}
        lock.clear();return;
    }
    OSTime mark=OSGetTime();
    pollMotion();
    profile.current.poll=unsigned(OSGetTime()-mark);
    if(trial.sent&&trial.lastSwapSent==trial.sent)endTrial("missed-DRC");
    trial.lastSwapSent=trial.sent;
    if(trialCancel)endTrial("cancel-or-busy");
    if(trial.sent&&gap>OSMillisecondsToTicks(120))endTrial("slow-swap");
    if(elapsed>=OSMillisecondsToTicks(5000))endTrial("limit");
    if(trial.draining){
        if(!flight&&(!trial.sent||retiredTrial()))finishTrial(false);
        else if(elapsed>=OSMillisecondsToTicks(6200))finishTrial(true);
        lock.clear();return;
    }
    mark=OSGetTime();
    // No presentation canvas preparation in extraction-only mode.
    profile.current.tile=unsigned(OSGetTime()-mark);
    mark=OSGetTime();
    if(have&&!flight&&now>=m.next&&!writingList()){
        m.next=now+OSMillisecondsToTicks(200);
        auto& t=motionSource;
        uintptr_t p=reinterpret_cast<uintptr_t>(t.image);
        bool valid=p+t.imageSize>p&&OSIsAddressValid(p+t.imageSize-1);
        for(unsigned i=0;valid&&i<t.imageSize;i+=4096)valid=OSIsAddressValid(p+i);
        if(valid){
            motionDest={};motionDest.width=motionDest.height=192;motionDest.depth=motionDest.mipLevels=1;
            motionDest.dim=GX2_SURFACE_DIM_TEXTURE_2D;motionDest.format=t.format;
            motionDest.use=GX2_SURFACE_USE_TEXTURE;motionDest.tileMode=GX2_TILE_MODE_LINEAR_SPECIAL;
            pGX2CalcSurfaceSizeAndAlignment(&motionDest);
            valid=motionDest.pitch==192&&motionDest.imageSize==imageBytes&&motionDest.alignment&&
                !(reinterpret_cast<uintptr_t>(staging)%motionDest.alignment);
        }
        if(valid){
            motionDest.image=staging;
            pDCFlushRange(staging,imageBytes);
            fence=0;flight=true;++m.queued;
            pGX2CopySurface(&t,0,0,&motionDest,0,0);
            // Require a newer submission than any batch already queued by the copy.
            fenceBase=submittedStamp();
        }else ++m.invalid;
    }
    profile.current.sample=unsigned(OSGetTime()-mark);
    lock.clear();
}
static bool saveMotion(){
    phase=1;
    const char* path="fs:/vol/external01/map-probe.txt";
    FILE* f=fopen(path,"a");
    if(!f){path="sd:/map-probe.txt";f=fopen(path,"a");}
    phase=2;
    if(!f)return false;
    auto& m=motion;
    bool ok=fprintf(f,"MOTION v0.0.49 baselineSwaps=%u sampleSwaps=%u spanMs=%u baselineMaxMs=%u sampleMaxMs=%u queued=%u reads=%u changed=%u invalid=%u pending=%u\n",
        m.baseline,m.active,unsigned((m.last-m.start)/OSMillisecondsToTicks(1)),
        unsigned(m.basePeak/OSMillisecondsToTicks(1)),unsigned(m.peak/OSMillisecondsToTicks(1)),
        m.queued,m.reads,m.updates,m.invalid,unsigned(flight))>0;
    if(ok)ok=fprintf(f,"SOURCE_CAL mapped=%u/36864 duplicates=%u\n",sourceMapped,sourceDuplicates)>0;
    if(ok)ok=fprintf(f,"TRIAL reason=%s sent=%u rgbUpdates=%u spanMs=%u restoreQueued=%u blocked=%u\n",
        trial.why,trial.sent,trial.updates,unsigned((trial.last-trial.first)/OSMillisecondsToTicks(1)),trial.sent,unsigned(trial.blocked))>0;
    if(ok)ok=fprintf(f,"TILED mapped=%u positions=%u setupLinearUs=%u testCopyUs=%u pitch=%u swizzle=%X\n",
        unsigned(mappedTile),mapCount,us(calTicks),us(copyTicks),unsigned(canvas[0].pitch),unsigned(canvas[0].swizzle))>0;
    if(ok)ok=fprintf(f,"CAL visible=%u/409920 duplicates=%u swapped=%u copyDiff=%u mapDiff=%u paddingDiff=%u firstA=%08X firstB=%08X\n",
        tiles.visible,tiles.duplicate,tiles.swapped,tiles.copyDiff,tiles.mapDiff,tiles.padDiff,tiles.firstA,tiles.firstB)>0;
    if(ok&&profile.frames)ok=logCosts(f,"first",profile.first)&&logCosts(f,"worst",profile.worst);
    if(ok)ok=fprintf(f,"DRAIN intervals=%u observedUs=%u timeout=%u\n",profile.frames,
        profile.drainStart?us(unsigned(profile.drainEnd-profile.drainStart)):0u,unsigned(trial.blocked))>0;
    char tail[80],back[80]={};
    int n=snprintf(tail,sizeof tail,"COMMIT 0.0.49 tick=%llu\n",(unsigned long long)OSGetTime());
    ok=ok&&fwrite(tail,1,n,f)==size_t(n)&&fflush(f)==0&&!ferror(f);
    phase=3;
    if(fclose(f)!=0||!ok)return false;
    phase=4;
    f=fopen(path,"rb");
    if(!f)return false;
    bool verified=fseek(f,-long(n),SEEK_END)==0&&fread(back,1,n,f)==size_t(n)&&!memcmp(back,tail,n);
    return fclose(f)==0&&verified;
}
static unsigned keyBit(const void* key){
    uintptr_t a=reinterpret_cast<uintptr_t>(key);
    return 1u<<(((a>>6)^(a>>12)^(a>>18))&31);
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
    if(state!=timing||!(mask.load()&keyBit(k)))return;
    if(lock.test_and_set()){++lost;return;}
    if(state==timing)if(auto* p=lookup(k)){
        if(end&&bytes){p->bytes=bytes;++closed;}
        else p->key=nullptr;
    }
    lock.clear();
}
struct Tick {unsigned binds,outer,after,drc,tv,invalid,recording,eligible,drop;};
static Tick timeline[150];
static bool pendingMap;
static void outerBind(){
    auto& row=timeline[epoch];
    ++row.outer;
    if(row.drc)++row.after;
    pendingMap=true;
}

static void submitted(const void* key,unsigned bytes,unsigned kind){
    if(state!=timing||!(mask.load()&keyBit(key)))return;
    if(kind==0)++called;else if(kind==1)++direct;else ++embedded;
    if(lock.test_and_set()){++lost;return;}
    auto* p=lookup(key);
    if(p && state==timing){
        if(bytes && bytes==p->bytes && epoch-p->epoch<=1){
            GX2Surface t=p->tex;p->key=nullptr;++matched;
            if(writingList()){if(tag(t))++nested;}
            else outerBind();
        }else ++bad;
    }
    lock.clear();
}
static bool prepare(){return gx &&
       OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2GetDisplayListWriteStatus",reinterpret_cast<void**>(&writingList))==0&&
       OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2GetCurrentDisplayList",reinterpret_cast<void**>(&currentList))==0&&
        currentList && writingList;}
static bool validPad(const GX2ColorBuffer& b){
    auto& d=b.surface;
    return d.image&&d.width==854&&d.height==480&&d.depth==1&&d.pitch==864&&
      unsigned(d.tileMode)==4&&unsigned(d.format)==0x19&&!unsigned(d.aa)&&
      d.swizzle==0xd0000&&d.imageSize==1658880&&d.alignment==2048&&
      unsigned(d.use)==2&&unsigned(d.dim)==1&&d.mipLevels==1&&
      b.viewNumSlices==1&&!b.viewMip&&!b.viewFirstSlice;
}
static void inspectBind(const GX2Surface& t){
    if(t.width!=192||t.height!=192||unsigned(t.format)!=0x19||t.pitch!=192||
       t.depth!=1||unsigned(t.aa)||!t.image||unsigned(t.tileMode)!=4||
       t.imageSize<147456||t.dim!=GX2_SURFACE_DIM_TEXTURE_2D)return;
    if(lock.test_and_set()){++lost;return;}
    if(state==timing){
        ++timeline[epoch].binds;
        if(writingList())tag(t);else outerBind();
    }
    lock.clear();
}
static void inspectScan(const GX2ColorBuffer* b,GX2ScanTarget dst){
    if(lock.test_and_set()){++lost;return;}
    if(state==timing){
        auto& row=timeline[epoch];
        if(dst==GX2_SCAN_TARGET_DRC){
            ++row.drc;
            bool valid=b&&validPad(*b),rec=writingList();
            row.invalid+=!valid;row.recording+=rec;
            row.eligible+=pendingMap&&valid&&!rec;
            pendingMap=false;
        }else ++row.tv;
    }
    lock.clear();
}
static void tick(){
    if(lock.test_and_set()){++lost;return;}
    if(state==timing){
        timeline[epoch].drop=lost.exchange(0);
        if(++epoch==150)state=timed;
    }
    lock.clear();
}
static bool saveTiming(){
    const char* path="fs:/vol/external01/map-timing.txt";
    FILE* f=fopen(path,"a");
    if(!f){path="sd:/map-timing.txt";f=fopen(path,"a");}
    if(!f)return false;
    fprintf(f,"TIMING v0.0.49 swaps=%u tagged=%u ended=%u matches=%u nested=%u rejected=%u unknown=%u\n",epoch,tagged.load(),closed.load(),matched.load(),nested.load(),bad.load(),unknown.load());
    fprintf(f,"swap binds outer afterDRC drc tv invalid recording freshEligible lockDrops\n");
    for(unsigned i=0;i<epoch;i++){
        auto& r=timeline[i];
        fprintf(f,"%u %u %u %u %u %u %u %u %u %u\n",i,r.binds,r.outer,r.after,r.drc,r.tv,r.invalid,r.recording,r.eligible,r.drop);
    }
    char end[64],buf[64]={};
    int n=snprintf(end,sizeof end,"END timing %llu\n",(unsigned long long)OSGetTime());
    bool ok=fwrite(end,1,n,f)==size_t(n)&&!ferror(f);
    if(fclose(f)!=0||!ok)return false;
    f=fopen(path,"rb");
    if(!f)return false;
    ok=fseek(f,-long(n),SEEK_END)==0&&fread(buf,1,n,f)==size_t(n)&&!memcmp(end,buf,n);
    return fclose(f)==0&&ok;
}
static bool visual=false,holdMode=false;
static unsigned priorSwap=0,heldSwaps=0,outsidePeak=0,changedFrames=0;
static const unsigned maxHoldFrames=120;
static GX2Surface full{},check{},backup{};
static unsigned preDiff,backups,attempts,restored,restoreRetries;
static bool nativeBlocked=false;
static GX2ColorBuffer composed{};
static decltype(&GX2InitColorBufferRegs) initRegs;
static decltype(&GX2Invalidate) invalidateGPU;
static unsigned regMask,postDiff,sourceW,sourceH;
static bool postChecked=false;
static void* tiled=nullptr;
static unsigned char *background=nullptr,*readback=nullptr;
static unsigned frameDiff=0;
enum StopCode : unsigned { runningView, downStop, bStop, homeStop, scanBusy, missedPad };
static std::atomic<unsigned> abortView{runningView},swapEpoch{0},scanDrops{0},swapOverlaps{0};
static std::atomic<bool> inScan{false};
static void stopView(StopCode why){
    unsigned expected=runningView;
    abortView.compare_exchange_strong(expected,unsigned(why));
}
static const char* stopReason(){
    switch(abortView.load()){
        case downStop:return "cancel-down";
        case bStop:return "cancel-B";
        case homeStop:return "cancel-HOME";
        case scanBusy:return "DRC-lock-busy";
        case missedPad:return "missed-DRC";
        default:return "none";
    }
}
static unsigned shown=0,different=0;
static bool recorded=false,haveBackground=false;
static unsigned backgroundDiff=0;
static unsigned pixelDiff(const void* a,const void* b){
    unsigned n=0;
    for(unsigned i=0;i<imageBytes;i+=4)
        n+=memcmp(static_cast<const unsigned char*>(a)+i,static_cast<const unsigned char*>(b)+i,4)!=0;
    return n;
}
static OSTime until,armAfter,firstSent,lastSent;
static unsigned spanMs(){return unsigned((lastSent-firstSent)/OSMillisecondsToTicks(1));}
static const char* reason="off";
// Bind hooks only publish descriptors. Copy on the DRC thread after the
// next swap, never from a display-list recording callback.
static std::atomic<bool> liveMode{false};
static std::atomic_flag bindGuard=ATOMIC_FLAG_INIT;
struct MapBind { GX2Surface surface; unsigned epoch,session; };
static MapBind binds[2]{};
static std::atomic<unsigned> liveSession{0},bindDrops{0};
static unsigned char* freshMap=nullptr;
static unsigned liveReads,liveUpdates,liveRejected,liveReused,livePeak,liveLast;
static bool queuedLive,changedLive;
static void liveBind(const GX2Surface& t){
    if(t.width!=192||t.height!=192||t.pitch!=192||unsigned(t.format)!=0x19||
       !t.image||t.depth!=1||t.dim!=GX2_SURFACE_DIM_TEXTURE_2D||unsigned(t.aa))return;
    unsigned session=liveSession.load(),e=swapEpoch.load();
    if(bindGuard.test_and_set()){++bindDrops;return;}
    if(state==viewing&&liveMode&&session==liveSession.load())binds[e%2]={t,e,session};
    bindGuard.clear();
}
static bool queueLive(){
    unsigned e=priorSwap-1;
    if(bindGuard.test_and_set()){++bindDrops;return false;}
    MapBind m=binds[e%2];
    if(m.session==liveSession.load()&&m.epoch==e)binds[e%2].session=0;
    bindGuard.clear();
    if(m.session!=liveSession.load()||m.epoch!=e)return false;
    auto& t=m.surface;
    uintptr_t p=reinterpret_cast<uintptr_t>(t.image);
    if(t.imageSize!=src.imageSize||t.tileMode!=src.tileMode||t.swizzle!=src.swizzle||
       t.mipLevels!=src.mipLevels||t.alignment!=src.alignment||p+t.imageSize<=p||
       !OSIsAddressValid(p+t.imageSize-1)){++liveRejected;return false;}
    for(unsigned i=0;i<t.imageSize;i+=4096)if(!OSIsAddressValid(p+i)){++liveRejected;return false;}
    GX2Surface dest=linear;dest.image=freshMap;
    memset(freshMap,0x55,imageBytes);
    pDCFlushRange(freshMap,imageBytes);
    pGX2CopySurface(&t,0,0,&dest,0,0);
    return true;
}
static void applyLive(){
    pDCInvalidateRange(freshMap,imageBytes);
    ++liveReads;
    unsigned changed=0,varied=0;
    for(unsigned i=0;i<imageBytes;i+=4){
        const auto* p=freshMap+i;
        const auto* q=readback+i;
        changed+=memcmp(p,q,3)!=0||((p[3]^q[3])&63)!=0;
        varied+=memcmp(p,freshMap,3)!=0||((p[3]^freshMap[3])&63)!=0;
    }
    if(!varied){++liveRejected;return;}
    if(!changed)return;
    auto* data=static_cast<unsigned char*>(full.image);
    for(unsigned y=0;y<192;y++)memcpy(data+4*((144+y)*full.pitch+328),freshMap+768*y,768);
    pDCFlushRange(data+4*144*full.pitch,4*192*full.pitch);
    changedLive=true;liveLast=changed;
}
static void releaseView(){
    free(freshMap);freshMap=nullptr;
    free(tiled);tiled=nullptr;composed={};
    free(background);background=nullptr;
    free(readback);readback=nullptr;
    free(backup.image);backup={};
    free(full.image);full={};free(check.image);check={};
}
static bool initView(){
    if(tiled)return true;
    full=linear;full.image=nullptr;full.width=854;full.height=480;
    pGX2CalcSurfaceSizeAndAlignment(&full);
    unsigned a=full.alignment,n=full.imageSize;
    if(!a||(a&(a-1))||a>65536||full.pitch<854||full.pitch>1024||
       n<full.pitch*480*4||n>2097152)return false;
    check=full;backup=full;
    backup.image=memalign(a<64?64:a,n);
    full.image=memalign(a<64?64:a,n);
    check.image=memalign(a<64?64:a,n);
    background=static_cast<unsigned char*>(memalign(64,imageBytes));
    readback=static_cast<unsigned char*>(memalign(64,imageBytes));
    // Matches the exact native tiled layout guarded by validPad().
    tiled=memalign(2048,1658880);
    if(!backup.image||!full.image||!check.image||!background||!readback||!tiled){releaseView();return false;}
    return true;
}
static void startView(){
    if(nativeBlocked){reason="native-disabled";return;}
    if(abortView){reason=stopReason();return;}
    reason="no-source";
    if(!done||resultText[0]!='c'||writingList())return;
    reason="flat-source";
    unsigned changed=0;
    for(unsigned i=4;i<imageBytes;i+=4)changed+=memcmp(image,image+i,3)!=0;
    if(!changed)return;
    reason="presentation-exports";
    if(OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2InitColorBufferRegs",reinterpret_cast<void**>(&initRegs))!=0||!initRegs||
       OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2Invalidate",reinterpret_cast<void**>(&invalidateGPU))!=0||!invalidateGPU)return;
    reason="setup-failed";
    if(!initView())return;
    if(liveMode){
        if(!freshMap)freshMap=static_cast<unsigned char*>(memalign(4096,imageBytes));
        if(!freshMap||reinterpret_cast<uintptr_t>(freshMap)%linear.alignment){reason="live-allocation";return;}
    }
    until=OSGetTime()+OSMillisecondsToTicks(2000);
    reason="timeout";state=viewing;
}
// Verify the frozen composition privately before touching a native surface.
static bool compose(const GX2ColorBuffer& b){
    composed=b;
    composed.surface.image=tiled;
    composed.surface.mipmaps=nullptr;
    composed.aaBuffer=nullptr;composed.aaSize=0;
    memset(composed.regs,0,sizeof composed.regs);
    initRegs(&composed);
    for(unsigned i=0;i<5;i++)if(b.regs[i]!=composed.regs[i])regMask|=1u<<i;
    memset(full.image,0xBB,full.imageSize);
    pDCFlushRange(full.image,full.imageSize);
    pGX2CopySurface(&b.surface,0,0,&full,0,0);
    reason="source-sync";
    if(!pGX2DrawDone())return false;
    pDCInvalidateRange(full.image,full.imageSize);
    auto* data=static_cast<unsigned char*>(full.image);
    for(unsigned y=0;y<192;y++){
        auto* row=data+4*((144+y)*full.pitch+328);
        memcpy(background+y*768,row,768);
        memcpy(row,image+y*768,768);
    }
    haveBackground=true;
    backgroundDiff=pixelDiff(background,image);
    reason="source-untouched";
    bool changed=false;
    for(unsigned i=0;i<imageBytes;i++)if(background[i]!=0xBB){changed=true;break;}
    if(!changed)return false;
    memset(check.image,0x55,check.imageSize);
    pDCFlushRange(check.image,check.imageSize);
    pDCFlushRange(full.image,full.imageSize);
    pDCFlushRange(tiled,composed.surface.imageSize);
    pGX2CopySurface(&full,0,0,&composed.surface,0,0);
    reason="upload-sync";
    if(!pGX2DrawDone())return false;
    pGX2CopySurface(&composed.surface,0,0,&check,0,0);
    reason="verify-sync";
    if(!pGX2DrawDone())return false;
    pDCInvalidateRange(check.image,check.imageSize);
    auto* out=static_cast<unsigned char*>(check.image);
    for(unsigned y=0;y<480;y++){
        unsigned off=4*y*full.pitch;
        if(memcmp(data+off,out+off,854*4))
            for(unsigned x=0;x<854;x++)frameDiff+=memcmp(data+off+4*x,out+off+4*x,4)!=0;
        if(y>=144&&y<336)memcpy(readback+(y-144)*768,out+off+328*4,768);
    }
    different=pixelDiff(readback,image);
    recorded=true;
    reason=frameDiff?"frame-mismatch":"verified";
    return !frameDiff&&!different;
}
// Read two independently seeded copies of this submission's original pixels.
// The TV and pad can share storage, so never reuse a previous frame's backup.
static void queueRead(const GX2Surface& srcSurface,GX2Surface& dst,unsigned char seed){
    memset(dst.image,seed,dst.imageSize);
    pDCFlushRange(dst.image,dst.imageSize);
    pGX2CopySurface(&srcSurface,0,0,&dst,0,0);
}
static unsigned differences(const GX2Surface& expected){
    auto* a=static_cast<const unsigned char*>(expected.image);
    auto* c=static_cast<const unsigned char*>(check.image);
    unsigned count=0;
    for(unsigned y=0;y<480;y++){
        unsigned off=4*y*full.pitch;
        if(memcmp(a+off,c+off,854*4))
            for(unsigned x=0;x<854;x++)count+=memcmp(a+off+4*x,c+off+4*x,4)!=0;
    }
    return count;
}
// Two bits per visible pixel, independent of the tiled pitch.
static unsigned char changes[854*480/4];
struct Delta {
    unsigned inside=0,outside=0,alphaIn=0,alphaOut=0,original=0;
    unsigned left=854,top=480,right=0,bottom=0;
};
static Delta delta;
static bool inMap(unsigned x,unsigned y){return x>=328&&x<520&&y>=144&&y<336;}
static void measurePost(){
    delta={};
    memset(changes,0,sizeof changes);
    auto* expected=static_cast<const unsigned char*>(full.image);
    auto* actual=static_cast<const unsigned char*>(check.image);
    auto* prior=static_cast<const unsigned char*>(backup.image);
    for(unsigned y=0;y<480;y++){
        unsigned offset=y*full.pitch*4;
        if(!memcmp(expected+offset,actual+offset,854*4))continue;
        for(unsigned x=0;x<854;x++){
            unsigned i=offset+x*4;
            const auto* p=expected+i;
            const auto* q=actual+i;
            if(!memcmp(p,q,4))continue;
            bool inside=inMap(x,y);
            bool alpha=!memcmp(p,q,3)&&!((p[3]^q[3])&63);
            if(inside){
                ++delta.inside;delta.alphaIn+=alpha;
                delta.original+=memcmp(prior+i,q,4)==0;
            }else{++delta.outside;delta.alphaOut+=alpha;}
            if(x<delta.left)delta.left=x;
            if(x>delta.right)delta.right=x;
            if(y<delta.top)delta.top=y;
            if(y>delta.bottom)delta.bottom=y;
            unsigned n=y*854+x;
            changes[n/4]|=(alpha?2u:1u)<<(2*(n%4));
        }
    }
    postDiff=delta.inside+delta.outside;
    postChecked=true;
}
static bool exportDelta(FILE* log){
    char stem[96],path[144];
    snprintf(stem,sizeof stem,"map-diff-%u-%llu.bmp",serial,(unsigned long long)OSGetTime());
    snprintf(path,sizeof path,"fs:/vol/external01/%s",stem);
    FILE* out=fopen(path,"wb");
    if(!out){snprintf(path,sizeof path,"sd:/%s",stem);out=fopen(path,"wb");}
    constexpr unsigned stride=(854*3+3)&~3u;
    unsigned char header[54]={'B','M'};
    auto le=[&](unsigned i,unsigned v){for(unsigned j=0;j<4;j++)header[i+j]=v>>(8*j);};
    le(2,54+stride*480);le(10,54);le(14,40);le(18,854);le(22,480);le(26,1|(24u<<16));le(34,stride*480);
    bool ok=out&&fwrite(header,1,54,out)==54;
    unsigned char row[stride]={};
    for(int y=479;ok&&y>=0;--y){
        for(unsigned x=0;x<854;x++){
            unsigned n=y*854+x;
            unsigned code=(changes[n/4]>>(2*(n%4)))&3;
            unsigned rgb=code==2?0xFFD441:code==1?(inMap(x,y)?0xFF4060:0x29D9FF):
                         inMap(x,y)?0x293544:0x090E16;
            for(unsigned j=0;j<3;j++)row[x*3+j]=rgb>>(8*j);
        }
        ok=fwrite(row,1,stride,out)==stride;
    }
    if(out&&fclose(out))ok=false;
    fprintf(log,"DIFF file=%s saved=%u red=mapRGB cyan=outsideRGB yellow=alphaOnly\n",stem,unsigned(ok));
    return ok;
}
static bool preserve(const GX2Surface& native){
    changedLive=false;
    queuedLive=liveMode&&shown&&queueLive();
    queueRead(native,backup,0x47);
    queueRead(native,check,0xAC);
    if(!pGX2DrawDone())return false;
    pDCInvalidateRange(backup.image,backup.imageSize);
    pDCInvalidateRange(check.image,check.imageSize);
    if(differences(backup))return false;
    if(queuedLive)applyLive();
    ++backups;
    return true;
}
static void writeNative(const GX2Surface& from,GX2Surface& dest){
    pGX2CopySurface(&from,0,0,&dest,0,0);
    invalidateGPU(static_cast<GX2InvalidateMode>(GX2_INVALIDATE_MODE_COLOR_BUFFER|GX2_INVALIDATE_MODE_TEXTURE),
                  dest.image,dest.imageSize);
}
static void freeTrial(){
    free(offsets);offsets=nullptr;
    if(calPending||trial.blocked||(trial.sent&&state==sampling))return;
    for(auto* d:{&canvas[0],&canvas[1],&savedPad}){free(d->image);*d={};}
}
static bool setupTrial(){
    if(trial.blocked)return false;
    trial={};profile={};lastSwapTicks=0;trialCancel=false;
    if(OSDynLoad_FindExport(gx,OS_DYNLOAD_EXPORT_FUNC,"GX2Invalidate",reinterpret_cast<void**>(&invalidateGPU))!=0||!invalidateGPU)return false;
    if(!savedPad.image){
        GX2Surface d{};
        d.width=854;d.height=480;d.dim=GX2_SURFACE_DIM_TEXTURE_2D;
        d.depth=d.mipLevels=1;d.use=GX2_SURFACE_USE_TEXTURE;
        d.format=static_cast<GX2SurfaceFormat>(0x19);d.tileMode=GX2_TILE_MODE_LINEAR_SPECIAL;
        pGX2CalcSurfaceSizeAndAlignment(&d);
        if(!d.alignment||d.alignment>2048||(2048%d.alignment)||d.pitch<854||
           d.imageSize<d.pitch*480*4||d.imageSize>1658880)return false;
        ramp=d;
        d={};d.width=854;d.height=480;d.dim=GX2_SURFACE_DIM_TEXTURE_2D;
        d.depth=d.mipLevels=1;d.use=GX2_SURFACE_USE_COLOR_BUFFER;
        d.format=static_cast<GX2SurfaceFormat>(0x19);d.tileMode=static_cast<GX2TileMode>(4);
        pGX2CalcSurfaceSizeAndAlignment(&d);
        if(d.pitch!=864||d.imageSize!=1658880||d.alignment!=2048||unsigned(d.tileMode)!=4)return false;
        d.swizzle=0xd0000;
        offsets=static_cast<unsigned*>(malloc(imageBytes));
        if(!offsets)return false;
        for(auto* p:{&canvas[0],&canvas[1],&savedPad}){
            *p=d;p->image=memalign(2048,d.imageSize);
            if(!p->image){freeTrial();return false;}
        }
    }
    if(!mappedTile){
        for(auto& d:canvas)clearCanvas(d);
        // Scratch aliases only the private backup until calibration retires.
        ramp.image=savedPad.image;
        auto* ptr=static_cast<unsigned*>(ramp.image);
        memset(ptr,0,savedPad.imageSize);
        tiles={};mapCount=0;
        for(unsigned y=0;y<480;y++)for(unsigned x=0;x<854;x++)
            ptr[y*ramp.pitch+x]=0x42600000u+854*y+x;
        pDCFlushRange(ptr,savedPad.imageSize);
    }
    return true;
}
template<typename F> static void presentTrial(const GX2ColorBuffer* b,F submit){
    if(lock.test_and_set()){trialCancel=true;submit();return;}
    if(state!=sampling||trial.draining||trial.front<0){lock.clear();submit();return;}
    OSTime now=OSGetTime();
    if(trialCancel||!b||!validPad(*b)||writingList()||
       (trial.last&&now-trial.last>OSMillisecondsToTicks(120))||
       now-motion.start>=OSMillisecondsToTicks(5000)){
        endTrial(trialCancel?"cancel-or-busy":!b||!validPad(*b)?"layout":
            writingList()?"list":now-motion.start>=OSMillisecondsToTicks(5000)?"limit":"slow-DRC");
        lock.clear();submit();return;
    }
    GX2Surface native=b->surface;
    auto& c=profile.current;
    OSTime t=OSGetTime();
    auto lap=[&](unsigned& dst){OSTime at=OSGetTime();dst+=unsigned(at-t);t=at;};
    auto write=[&](const GX2Surface& from,unsigned& copy,unsigned& cache){
        pGX2CopySurface(&from,0,0,&native,0,0);
        lap(copy);
        invalidateGPU(static_cast<GX2InvalidateMode>(GX2_INVALIDATE_MODE_COLOR_BUFFER|GX2_INVALIDATE_MODE_TEXTURE),
                      native.image,native.imageSize);
        lap(cache);
    };
    pGX2CopySurface(&native,0,0,&savedPad,0,0);
    lap(c.backup);
    write(canvas[trial.front],c.upload,c.uploadCache);
    submit();
    lap(c.submit);
    write(savedPad,c.restore,c.restoreCache);
    ++c.sends;
    if(!trial.sent)trial.first=now;
    else if(trial.sentHash!=trial.hash)++trial.updates;
    trial.sentHash=trial.hash;trial.last=now;++trial.sent;
    lock.clear();
}
static bool restore(GX2Surface& dest){
    writeNative(backup,dest);
    queueRead(dest,check,0x96);
    if(!pGX2DrawDone())return false;
    pDCInvalidateRange(check.image,check.imageSize);
    return differences(backup)==0;
}
template<typename F> static void show(const GX2ColorBuffer* b,F submit){
    if(lock.test_and_set()){++scanDrops;stopView(scanBusy);submit(b);return;}
    if(state!=viewing){lock.clear();submit(b);return;}
    const unsigned epochNow=swapEpoch.load();
    if(holdMode&&shown){
        unsigned gap=epochNow-priorSwap;
        heldSwaps+=gap;
        if(gap>1)stopView(missedPad);
    }
    priorSwap=epochNow;
    if(b){sourceW=b->surface.width;sourceH=b->surface.height;}
    if(abortView||OSGetTime()>=until||!b||!validPad(*b)||writingList()){
        if(abortView)reason=stopReason();
        else if(holdMode&&shown&&OSGetTime()>=until)reason="hold-limit";
        else if(OSGetTime()<until)reason=!b?"null-source":!validPad(*b)?"unsupported-layout":"display-list";
        state=visual?summary:ready;lock.clear();submit(b);return;
    }
    if(!shown&&(!compose(*b)||abortView||OSGetTime()>=until)){
        if(abortView)reason=stopReason();
        state=visual?summary:ready;lock.clear();submit(b);return;
    }
    GX2Surface native=b->surface;
    if(!preserve(native)||abortView||OSGetTime()>=until){
        reason=abortView?stopReason():OSGetTime()>=until?"hold-limit":"backup-failed";state=visual?summary:ready;lock.clear();submit(b);return;
    }
    ++attempts;
    // After this point every path restores the current native frame.
    writeNative(full,native);
    queueRead(native,check,0x66);
    bool synced=pGX2DrawDone();
    if(synced){
        pDCInvalidateRange(check.image,check.imageSize);
        preDiff=differences(full);
    }
    bool sent=synced&&!preDiff&&!abortView;
    if(sent){
        lastSent=OSGetTime();
        if(!shown){
            firstSent=lastSent;
            if(holdMode)until=firstSent+OSMillisecondsToTicks(liveMode?5000:2000);
        }
        if(liveMode&&shown){
            if(changedLive){
                auto* verified=static_cast<unsigned char*>(check.image);
                for(unsigned y=0;y<192;y++)memcpy(readback+y*768,verified+4*((144+y)*full.pitch+328),768);
                ++liveUpdates;
                if(liveLast>livePeak)livePeak=liveLast;
            }else ++liveReused;
        }
        submit(b);++shown;
        // Ordered after the native scan copy and before restoration.
        queueRead(native,check,0x77);
        synced=pGX2DrawDone();
        if(synced){
            pDCInvalidateRange(check.image,check.imageSize);
            measurePost();
            if(postDiff)++changedFrames;
            if(delta.outside>outsidePeak)outsidePeak=delta.outside;
        }
    }
    bool clean=restore(native);
    if(!clean){++restoreRetries;clean=restore(native);}
    if(clean)++restored;
    if(!sent)submit(b);
    // Outside changes are logged, but do not invalidate an intact map.
    bool mismatch=holdMode?delta.inside!=0:postDiff!=0;
    if(!clean||!synced||!sent||mismatch||restoreRetries){
        reason=!clean?"restore-failed":!synced?"native-sync":restoreRetries?"restore-retried":
            !sent?(abortView?stopReason():"native-precheck"):"native-post-mismatch";
        if(!clean||!synced||restoreRetries)nativeBlocked=true;
        state=visual?summary:ready;
    }else if(!holdMode){reason="native-verified";state=summary;}
    else if(abortView||shown>=(liveMode?300u:maxHoldFrames)||OSGetTime()>=until){
        reason=abortView?stopReason():"hold-limit";state=summary;
    }else reason="holding";
    lock.clear();
}
// Swap can run during the DRC transaction. Count it without competing
// for the GPU lock. Check for a missing submission at the next DRC entry.
static void holdBoundary(){
    if(inScan.load())++swapOverlaps;
    ++swapEpoch;
}
static void releaseImage(){
    freeTrial();
    releaseView();
    // Do not return a still-pending GPU destination to the allocator.
    if(!flight)free(staging);
    staging=nullptr;motionDest={};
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
    if(!writingList||writingList()){resultText="list-active";return;}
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
static bool exportImage(FILE* log,unsigned stage=0){
    auto* image=stage==1?background:stage==2?readback:probe::image;
    const char* tag=stage==1?"before":stage==2?"fullcrop":labels[label];
    fprintf(log,"STAGE %s\n",tag);
    if(!pixels)return true;
    fprintf(log,"PIXEL capture=%u status=%s frame=%u tile=%u pitch=%u format=019\n",
        serial,resultText,sourceFrame,unsigned(src.tileMode),src.pitch);
    if(!done||resultText[0]!='c')return false;
    unsigned hash=2166136261u,changed=0;
    for(unsigned i=0;i<imageBytes;i+=4){
        for(unsigned j=0;j<4;j++)hash=(hash^image[i+j])*16777619u;
        changed+=memcmp(image,image+i,3)!=0||((image[i+3]^image[3])&63)!=0;
    }
    fprintf(log,"PIXELS fnv=%08X rgbDifferentFromFirst=%u/36864 swizzle=%X\n",hash,changed,src.swizzle);
    char stem[112],path[144];
    snprintf(stem,sizeof stem,"map-%s-%u-%llu",tag,serial,(unsigned long long)OSGetTime());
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
static bool begin(unsigned mode,bool want,bool showMap=false,bool hold=false,bool live=false){
    if(mode>=9 || lock.test_and_set())return false;
    bool ok=state.load()==idle;
    if(ok){
        for(unsigned j=0;j<size;j++) table[used[j]].count=0;
        delta={};
        firstSent=lastSent=0;
        armAfter=hold?OSGetTime()+OSMillisecondsToTicks(2500):0;
        abortView=runningView;swapEpoch=0;scanDrops=0;swapOverlaps=0;
        liveMode=live;++liveSession;bindDrops=0;
        liveReads=liveUpdates=liveRejected=liveReused=liveLast=livePeak=0;
        holdMode=hold;priorSwap=heldSwaps=outsidePeak=changedFrames=0;
        preDiff=backups=attempts=restored=restoreRetries=0;
        regMask=postDiff=sourceW=sourceH=0;postChecked=false;
        visual=showMap;haveBackground=false;frameDiff=backgroundDiff=0;recorded=false;shown=different=0;reason="not-started";
        pixels=want;found=done=false;src={};sourceFrame=0;resultText="no-match";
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
    if(state==armed){if(OSGetTime()>=armAfter){sample(0);state=tracing;}}
    else if(state==tracing){snapshot();sample(++frame);if(frame>=4){if(visual)startView();if(state!=viewing)state=visual?summary:ready;}}
    lock.clear();
}
static void observe(Key k,const GX2ColorBuffer* display=nullptr){
    if(state.load(std::memory_order_relaxed)!=tracing)return;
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
    fprintf(f,"BEGIN MapProbe 0.0.49 title=%08X capture=%u label=%s frames=%u events=%u unique=%u dropped=%u\n",
        title,serial,labels[label],frame,events,size,miss+busyDrops.load());
    for(unsigned i=0;i<=frame;++i){
        const auto &s=samples[i];
        fprintf(f,"MAP boundary=%u event=%u signature=%X status=%s candidateMode=%u mapPtr=%08X towerWord=%08X\n",
                i,s.event,s.signature,s.status,s.mode,s.map,s.bits);
    }
    if(drc.w)fprintf(f,"DRC_LAYOUT %ux%u pitch=%u fmt=%X tile=%u use=%X align=%u bytes=%u swizzle=%X aa=%u dim=%u depth=%u levels=%u mip=%u first=%u slices=%u\n",
        drc.w,drc.h,drc.pitch,drc.fmt,drc.tile,drc.use,drc.align,drc.bytes,drc.swizzle,drc.aa,drc.dim,drc.depth,drc.levels,drc.mip,drc.first,drc.slices);
    else fprintf(f,"DRC_LAYOUT missing\n");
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
WUPS_PLUGIN_VERSION("v0.0.49");
WUPS_PLUGIN_AUTHOR("Super64");
WUPS_PLUGIN_LICENSE("GPL-3.0");
WUPS_USE_WUT_DEVOPTAB();

namespace probe {
static std::atomic<bool> enabled{false},stop{false};
static std::atomic<unsigned> message{0};
static unsigned choice,titleID,consumed;
static OSTime started;
static bool warned;

static bool workerRunning,notifyReady;
alignas(64) static OSThread thread;
alignas(64) static unsigned char stack[32768];

static char lastNotice[240]="Slate 49: no command yet";
static const char* lastKey="";
static void displayNote(const char* text,float duration){
    if(!notifyReady)return;
    NotificationModuleHandle handle{};
    if(NotificationModule_AddDynamicNotification(text,&handle)==NOTIFICATION_MODULE_RESULT_SUCCESS)
        NotificationModule_FinishDynamicNotification(handle,duration);
}
static void note(const char* text,float duration=10.0f){
    snprintf(lastNotice,sizeof lastNotice,"%s%s",lastKey,text);
    displayNote(lastNotice,duration);
}
static std::atomic<int> sdError{0};
static bool pendingExport=false;
static int writer(int,const char**){
    do {
        unsigned sampleReady=sampleDone;
        if(state.compare_exchange_strong(sampleReady,saving)){message=saveMotion()?20u:21u;state=idle;continue;}
        unsigned timingReady=timed; if(state.compare_exchange_strong(timingReady,saving)){message=saveTiming()?5u:2u;state=idle;continue;}
        unsigned expected=ready;
        if(state.compare_exchange_strong(expected,saving)){
            phase=1;
            const char* path="fs:/vol/external01/map-probe.txt";
            FILE *f=fopen(path,"a");
            if(!f){path="sd:/map-probe.txt";f=fopen(path,"a");}
            if(!f){sdError=errno;message=10;state=idle;continue;}
            phase=2;
            bool ok=true;
            if(ok&&visual){
                fprintf(f,"VIEW reason=%s submissions=%u recorded=%u differentPixels=%u/36864\n",reason,shown,unsigned(recorded),different);
                fprintf(f,"FULL pitch=%u frameDiff=%u/409920 backgroundDiff=%u/36864\n",unsigned(full.pitch),frameDiff,backgroundDiff);
                fprintf(f,"PRESENT source=%ux%u regDiffMask=%X postSourceChecked=%u postSourceDiff=%u/409920\n",
                    sourceW,sourceH,regMask,unsigned(postChecked),postDiff);
                fprintf(f,"NATIVE preDiff=%u backups=%u writes=%u submissions=%u restored=%u retries=%u blocked=%u\n",
                    preDiff,backups,attempts,shown,restored,restoreRetries,unsigned(nativeBlocked));
                fprintf(f,"INPUT mode=%s\n",liveMode?"Down-live":holdMode?"Down-hold":"B-single");
                fprintf(f,"STOP cause=%s scanLockDrops=%u swapDuringScan=%u swapsObserved=%u\n",
                    stopReason(),scanDrops.load(),swapOverlaps.load(),swapEpoch.load());
                if(liveMode)fprintf(f,"LIVE reads=%u changedSubmissions=%u retained=%u rejected=%u bindDrops=%u peakRGBChanges=%u normal=initial fullcrop=lastSubmitted\n",
                    liveReads,liveUpdates,liveReused,liveRejected,bindDrops.load(),livePeak);
                if(holdMode)fprintf(f,"HOLD spanMs=%u swaps=%u submissions=%u changedFrames=%u peakOutside=%u deltaFrame=%u\n",
                    spanMs(),heldSwaps,shown,changedFrames,outsidePeak,shown);
                if(postChecked){
                    fprintf(f,"DELTA inside=%u outside=%u alphaOnlyInside=%u alphaOnlyOutside=%u insideBackToOriginal=%u",
                        delta.inside,delta.outside,delta.alphaIn,delta.alphaOut,delta.original);
                    if(postDiff)fprintf(f," boundsInclusive=%u,%u,%u,%u",delta.left,delta.top,delta.right,delta.bottom);
                    fprintf(f,"\n");
                }
                ok=fflush(f)==0&&!ferror(f);
            }
            if(ok)ok=report(f,titleID);
            bool saved=ok&&(!visual||!postChecked||exportDelta(f));
            if(ok)saved=exportImage(f)&&saved;
            if(ok&&visual){
                if(haveBackground)saved=exportImage(f,1)&&saved;
                if(recorded)saved=exportImage(f,2)&&saved;
            }
            phase=3;
            char tail[96],back[96]={};
            int n=snprintf(tail,sizeof tail,"COMMIT 0.0.49 capture=%u tick=%llu\n",serial,(unsigned long long)OSGetTime());
            if(ok)ok=fwrite(tail,1,n,f)==size_t(n)&&fflush(f)==0;
            if(ferror(f))ok=false;
            if(!ok)sdError=errno;
            if(fclose(f)!=0){ok=false;sdError=errno;}
            if(!ok){message=14;state=idle;continue;}
            f=fopen(path,"rb");
            if(!f){sdError=errno;message=13;state=idle;continue;}
            bool verified=fseek(f,-long(n),SEEK_END)==0&&fread(back,1,n,f)==size_t(n)&&!memcmp(back,tail,n);
            if(!verified)sdError=errno;
            if(fclose(f)!=0){sdError=errno;verified=false;}
            message=!verified?12u:visual&&nativeBlocked?9u:!pixels?1u:!saved?(resultText[0]=='c'?6u:4u):
                    visual&&!shown?8u:3u;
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
    canvas[0]={};canvas[1]={};savedPad={};trial={};
    ramp={};mappedTile=calPending=false;mapCount=calTicks=copyTicks=0;
    setupImage();flight=false;motionDisabled=false;boundMotion=false;
    if(!prepare()){note("Slate: GX2 setup failed");finish();return;}
    lastKey="";snprintf(lastNotice,sizeof lastNotice,"Slate 49: no command yet");
    pendingExport=false;nativeBlocked=false;
    titleID=unsigned(id);choice=0;consumed=0;serial=0;message=0;state=idle;stop=false;
    workerRunning=OSCreateThread(&thread,writer,0,nullptr,stack+sizeof stack,sizeof stack,20,OS_THREAD_ATTRIB_AFFINITY_ANY);
    if(workerRunning){OSResumeThread(&thread);enabled=true;}else {note("Slate: writer unavailable");finish();}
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
    real_GX2SetColorBuffer(b,slot);
}
DECL_FUNCTION(void,GX2SetPixelTexture,const GX2Texture* t,uint32_t unit){
    if(probe::state.load(std::memory_order_relaxed)==probe::tracing && probe::enabled && t)
        {probe::surface(probe::texture,unit,t->surface);if(unit==0)probe::candidate(t->surface);}
    if(probe::enabled && probe::state==probe::timing && t && !unit)probe::inspectBind(t->surface);
    if(!unit&&t&&probe::state==probe::viewing&&probe::liveMode&&probe::enabled)probe::liveBind(t->surface);
    if(!unit&&t&&probe::state==probe::sampling&&probe::enabled)probe::motionBind(t->surface);
    real_GX2SetPixelTexture(t,unit);
}
DECL_FUNCTION(void,GX2SetScissor,uint32_t x,uint32_t y,uint32_t w,uint32_t h){
    if(probe::state.load(std::memory_order_relaxed)==probe::tracing && probe::enabled)
        probe::observe({probe::clip,0,w,h,0,0,x,y,0});
    real_GX2SetScissor(x,y,w,h);
}
DECL_FUNCTION(void,GX2CopyColorBufferToScanBuffer,const GX2ColorBuffer* b,GX2ScanTarget dst){
    if(probe::state.load(std::memory_order_relaxed)==probe::tracing && probe::enabled && b)
    {
        const auto& d=b->surface;
        probe::observe({probe::scan,unsigned(dst),d.width,d.height,unsigned(d.format),d.pitch,0,0,reinterpret_cast<uintptr_t>(d.image)},dst==GX2_SCAN_TARGET_DRC?b:nullptr);
    }
    if(probe::enabled && probe::state==probe::timing)probe::inspectScan(b,dst);
    if(probe::enabled&&dst==GX2_SCAN_TARGET_DRC&&probe::state==probe::sampling){
        probe::presentTrial(b,[&]{real_GX2CopyColorBufferToScanBuffer(b,dst);});
    }else if(probe::enabled&&dst==GX2_SCAN_TARGET_DRC&&probe::state==probe::viewing){
        probe::inScan=true;
        probe::show(b,[&](const GX2ColorBuffer* src){real_GX2CopyColorBufferToScanBuffer(src,dst);});
        probe::inScan=false;
    }else real_GX2CopyColorBufferToScanBuffer(b,dst);
}
DECL_FUNCTION(void,GX2SwapScanBuffers){
    if(probe::enabled && (probe::state==probe::armed||probe::state==probe::tracing))probe::boundary();
    if(probe::enabled && probe::state==probe::timing)probe::tick();
    if(probe::enabled&&probe::state==probe::viewing)probe::holdBoundary();
    if(probe::enabled&&probe::state==probe::sampling){
        probe::motionSwap();
        OSTime t=OSGetTime();
        real_GX2SwapScanBuffers();
        probe::lastSwapTicks=unsigned(OSGetTime()-t);
    }else real_GX2SwapScanBuffers();
}
DECL_FUNCTION(int32_t,VPADRead,VPADChan chan,VPADStatus* buffers,uint32_t count,VPADReadError* error){
    int32_t result=real_VPADRead(chan,buffers,count,error);
    using namespace probe;
    if(!enabled||chan!=VPAD_CHAN_0||result<=0||!buffers||(error&&*error!=VPAD_READ_SUCCESS))return result;
    const auto pad=buffers[0];
    constexpr unsigned capture=VPAD_BUTTON_ZR|VPAD_BUTTON_X;
    const unsigned controls=(pendingExport&&state==idle?unsigned(VPAD_BUTTON_A):0u)|VPAD_BUTTON_UP|VPAD_BUTTON_R|VPAD_BUTTON_Y|VPAD_BUTTON_DOWN|VPAD_BUTTON_B|capture;
    unsigned pressed=0;
    // Inspect every returned sample, newest first. Accept held capture and preview buttons even if
    // another reader consumed the trigger edge. Latch until release.
    for(uint32_t i=0;i<count && i<uint32_t(result);++i){
        const auto &p=buffers[i];
        if((p.hold|p.trigger)&VPAD_BUTTON_TV)
            pressed|=((p.trigger&controls)|(p.hold&(capture|VPAD_BUTTON_UP|VPAD_BUTTON_Y|VPAD_BUTTON_DOWN|VPAD_BUTTON_B)))&~consumed;
    }
    consumed|=pressed;
    if(consumed){
        for(uint32_t i=0;i<count && i<uint32_t(result);i++){
            buffers[i].hold&=~consumed;buffers[i].trigger&=~consumed;buffers[i].release&=~consumed;
        }
        consumed&=pad.hold;
    }
    // Older samples and held repeats can arm a capture, but only a new
    // trigger in the newest sample is allowed to cancel it.
    unsigned fresh=pressed&pad.trigger;
    StopCode cancelKey=(pad.trigger&VPAD_BUTTON_HOME)?homeStop:
        (fresh&VPAD_BUTTON_DOWN)?downStop:(fresh&VPAD_BUTTON_B)?bStop:runningView;
    if((state==armed||state==tracing)&&holdMode&&cancelKey!=runningView){
        stopView(cancelKey);
        if(!lock.test_and_set()){
            if(state==armed||state==tracing){reason=stopReason();if(state==armed)samples[0]={0,0,0,0,0,"cancelled"};state=summary;}
            lock.clear();
        }
        return result;
    }
    if(pressed&VPAD_BUTTON_UP){displayNote(lastNotice,15.0f);return result;}
    if(state==viewing){
        if(cancelKey!=runningView)stopView(cancelKey);
        if((abortView||OSGetTime()-started>OSMillisecondsToTicks(liveMode?11500:holdMode?8500:4500))&&!lock.test_and_set()){
            if(state==viewing&&(abortView||OSGetTime()>=until)){
                if(abortView)reason=stopReason();else if(holdMode&&shown)reason="hold-limit";
                state=visual?summary:ready;
            }
            lock.clear();
        }
        return result;
    }
    if(state==summary){
        if(lock.test_and_set())return result;
        if(state!=summary){lock.clear();return result;}
        char info[180];
        if(liveMode&&attempts){
            snprintf(info,sizeof info,"Slate 49: %s | sent %u | RGB updates %u | restored %u/%u",
                     reason,shown,liveUpdates,restored,attempts);
        }else if(holdMode&&attempts){
            snprintf(info,sizeof info,"Slate 49 hold: %s | sent %u | map diff %u | restored %u/%u%s",
                     reason,shown,delta.inside,restored,attempts,nativeBlocked?" BLOCKED":"");
        }else if(postChecked){
            snprintf(info,sizeof info,"Slate 49 single: map %u | outside %u | restored %u/%u%s",delta.inside,delta.outside,restored,attempts,nativeBlocked?" | BLOCKED":"");
        }else if(!attempts){
            snprintf(info,sizeof info,"Slate 49: %s | %s | %ux%u",reason,resultText,sourceW,sourceH);
        }else{
            snprintf(info,sizeof info,"Slate 49: %s | sent %u | restored %u/%u | pre %u post %s%u | regs %X",
                     reason,shown,restored,attempts,preDiff,postChecked?"":"unchecked ",postDiff,regMask);
        }
        pendingExport=true;
        started=OSGetTime();warned=false;phase=0;
        state=ready;
        lock.clear();
        note(info,6.0f);
        return result;
    }
    unsigned msg=message.exchange(0);
    if(msg==20||msg==21){
        char info[150];
        if(!mappedTile)snprintf(info,sizeof info,"Slate 49: %s | markers %u | diff %u | %s",trial.why,tiles.visible,tiles.copyDiff,msg==20?"log verified":"save unverified");
        else snprintf(info,sizeof info,"Slate 49: %s | sent %u | updates %u | max gap %u ms | %s",
            trial.why,trial.sent,trial.updates,unsigned(motion.peak/OSMillisecondsToTicks(1)),msg==20?"log verified":"save unverified");
        note(info,15.0f);
    }else if(msg>=10&&msg<=14){
        const char* why[]={"open","write","readback","reopen","final log"};
        char info[84];
        snprintf(info,sizeof info,"MapProbe SD %s failed (errno %d)",why[msg-10],sdError.load());
        note(info);
    }else if(msg==3&&visual){
        char info[180];
        if(liveMode)snprintf(info,sizeof info,"map-probe.txt verified | %s | sent %u | updates %u | %u ms",reason,shown,liveUpdates,spanMs());
        else snprintf(info,sizeof info,"map-probe.txt verified | %s | sent %u | %u ms | map diff %u | restored %u/%u",
                 reason,shown,spanMs(),delta.inside,restored,attempts);
        note(info,15.0f);
    }else if(msg==6)note("MapProbe: log saved, image write failed");

    else if(msg==9)note("Slate: native test disabled, check log");
    else if(msg==8)note("Slate: map-probe.txt verified, preview skipped");
    else if(msg==5)note("Slate 49: map-timing.txt verified",15.0f);
    else if(msg==2)note("Slate 49: timing save unverified",15.0f);
    else if(msg)note(msg==1?"MapProbe: saved":msg==3?"MapProbe: BMP + RAW saved":msg==4?"MapProbe: no image, see log":"MapProbe: SD write failed");
    if(state==sampling){
        if((pressed&(VPAD_BUTTON_DOWN|VPAD_BUTTON_B))||(pad.trigger&VPAD_BUTTON_HOME))trialCancel=true;
        if(OSGetTime()-started>OSMillisecondsToTicks(8000)&&!lock.test_and_set()){
            if(state==sampling){trial.why="watchdog";finishTrial(true);}
            lock.clear();
        }
        return result;
    }
    if(state==timing){
        if(pressed&(VPAD_BUTTON_DOWN|VPAD_BUTTON_B))note("Slate 49: timing busy - release buttons");
        if(OSGetTime()-started>OSMillisecondsToTicks(12000)&&!lock.test_and_set()){
            if(state==timing)state=timed;
            lock.clear();
        }
        return result;
    }

    if(state==armed||state==tracing){
        if(OSGetTime()-started>OSMillisecondsToTicks(holdMode?6000:3000) && !lock.test_and_set()){
            bool waiting=state==armed;
            bool cancel=waiting||state==tracing;
            if(cancel){reason=waiting?"no-swap":"short-trace";if(waiting)samples[0]={0,0,0,0,0,"no-swap"};state=visual?summary:ready;}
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
            note(stage==ready||stage==sampleDone||!p?"MapProbe: waiting for worker":p==1?"MapProbe: opening SD file":p==2?"MapProbe: writing log":p==3?"MapProbe: closing file":"MapProbe: verifying log");
        }
        return result;
    }
    // Repeat the export without running the renderer again.
    if(pendingExport&&(pressed&VPAD_BUTTON_A)){
        lastKey="A export | ";
        started=OSGetTime();warned=false;phase=0;
        pendingExport=false;state=ready;note("Slate 49: exporting to SD");
        return result;
    }
    if(pressed&(capture|VPAD_BUTTON_B|VPAD_BUTTON_Y|VPAD_BUTTON_DOWN))pendingExport=false;
    if(pressed&VPAD_BUTTON_DOWN){
        lastKey="Down | ";
        if(lock.test_and_set()){note("Slate 49: busy");return result;}
        if(state==idle){
            if(!setupMotion()){
                lock.clear();
                note(motionDisabled?"Slate 49: GPU sample pending":!image?"Slate 49: no capture buffer":
                     !retiredStamp||!submittedStamp?"Slate 49: timestamps unavailable":"Slate 49: allocation failed");
                return result;
            }
            trial={};profile={};trialCancel=false;
            motion={};boundMotion=false;started=OSGetTime();warned=false;phase=0;state=sampling;
        }
        lock.clear();
        return result;
    }
    if(pressed&VPAD_BUTTON_B){
        note("Slate 49: use TV + Down");
        return result;
    }
    if(pressed&VPAD_BUTTON_Y){
        lastKey="Y timing | ";
        if(lock.test_and_set()){note("Slate 49: timing busy");return result;}
        if(state==idle){
            started=OSGetTime();warned=false;phase=0;
            resetLists();pendingMap=false;memset(timeline,0,sizeof timeline);state=timing;
        }
        lock.clear();
        if(state==timing)note("Slate 49: recording",4.0f);
        return result;
    }
    if((pressed&VPAD_BUTTON_X)&&!image){note("MapProbe: image unavailable, use ZR");return result;}
    if(pressed&capture){
        lastKey="capture | ";
        started=OSGetTime();warned=false;phase=0;
        if(begin(choice,!(pressed&VPAD_BUTTON_ZR)))note(pressed&VPAD_BUTTON_ZR?"MapProbe: ZR armed":"MapProbe: image armed");
        else note("MapProbe: busy, retry");
    } else if(pressed&VPAD_BUTTON_R){choice=(choice+1)%9;displayNote(labels[choice],2.0f);}
    return result;
}

// No .wups.load replacements. Handles belong to one BOTW session.
namespace probe {
static PatchedFunctionHandle handles[11]{};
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
        REPLACE_FUNCTION_FOR_PROCESS(GX2CallDisplayList,LIBRARY_GX2,GX2CallDisplayList,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2DirectCallDisplayList,LIBRARY_GX2,GX2DirectCallDisplayList,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2CopyDisplayList,LIBRARY_GX2,GX2CopyDisplayList,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2BeginDisplayListEx,LIBRARY_GX2,GX2BeginDisplayListEx,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2EndDisplayList,LIBRARY_GX2,GX2EndDisplayList,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(VPADRead,LIBRARY_VPAD,VPADRead,FP_TARGET_PROCESS_GAME)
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
