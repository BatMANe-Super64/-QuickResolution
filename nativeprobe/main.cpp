// Super64 Native Map Probe v0.0.72. One-shot native DRC control geometry capture.
// Wii U v208 address references:
// Cemu graphic packs / BreathOfTheWild / Graphics / patch_GUIAspectRatio.asm
// WiiXLaunch BOTW / gui/map_layer.hpp and game/map.hpp.
// Guarded opt-in replay in the game's own GamePad UI draw context. No manual GPU state or pane writes.
#include <wups.h>
#undef DECL_FUNCTION
#include <function_patcher/function_patching.h>
#include <coreinit/memorymap.h>
#include <coreinit/cache.h>
#include <gx2/mem.h>
#include <malloc.h>
#include <coreinit/dynload.h>
#include <coreinit/title.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <gx2/surface.h>
#include <gx2/texture.h>
#include <gx2/swap.h>
#include <gx2/draw.h>
#include <gx2/displaylist.h>
#include <gx2/registers.h>
#include <gx2/shaders.h>
#include <gx2/context.h>
#include <vpad/input.h>
#include <notifications/notifications.h>
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <new>
#include <cmath>

WUPS_PLUGIN_NAME("Sheikah Slate U - Native Map Probe");
WUPS_PLUGIN_DESCRIPTION("BOTW v208 live GamePad map, markers and touch zoom");
WUPS_PLUGIN_VERSION("v0.0.72");
WUPS_PLUGIN_AUTHOR("Super64");
WUPS_PLUGIN_LICENSE("GPL-3.0");
WUPS_USE_WUT_DEVOPTAB();

namespace native {
enum State : unsigned { idle, recording, ready, saving, stopping };
static std::atomic<unsigned> state{idle}, message{0}, drops{0};
static std::atomic<bool> enabled{false}, stop{false}, liveRoute{false};
static bool diagTried=false,diagReady=false,targetTried=false,targetReady=false,geoHooksTried=false;
static unsigned geoHooksMask=0;
static std::atomic_flag lock=ATOMIC_FLAG_INIT;
static bool session=false, workerRunning=false, notifyReady=false;
static std::atomic<uint32_t> latched{0};
// Zoom is entirely event-driven. No polling, draw hook, or new startup allocation.
static std::atomic_flag zoomGate=ATOMIC_FLAG_INIT;
static std::atomic<uintptr_t> zoomManager{0};
static std::atomic<int> zoomExpected{-1};
static constexpr uintptr_t zoomActionSite=0x02136C20u,zoomSetterSite=0x02E17504u;
static constexpr uintptr_t zoomGetterSite=0x0320FADCu,gdtManagerGlobal=0x1046D5B0u,safeStringVtable=0x10263910u;
static constexpr char zoomFlagName[]="App_Map_ForceSetScaleLevelWhenMiniMap";
// While Slate is active, the plugin owns all touchscreen contacts. This
// prevents the stock tap-to-play transition but still permits Slate actions.
static std::atomic_flag touchGate=ATOMIC_FLAG_INIT;
static bool touchDown=false;
static std::atomic<bool> touchDrain{false};
static std::atomic<bool> touchZoomEnabled{false};
static std::atomic<uint32_t> touchMapTick{0};
static constexpr unsigned buttonLeft=14,buttonRight=92;
static constexpr unsigned upperTop=156,upperBottom=228,lowerTop=242,lowerBottom=314;
// Hardware v0.0.69: level 0 is widest, level 3 closest.
static constexpr int zoomInDirection=1,zoomOutDirection=-1;
static bool patcherReady=false;
static PatchedFunctionHandle handles[24]{};
static unsigned hookCount=0, titleID=0;
alignas(64) static OSThread worker;
alignas(64) static unsigned char stack[32768];

static constexpr uintptr_t switchSite=0x02F60204, creationSite=0x03A3EDC4;
static constexpr uintptr_t layoutSite=0x0304A898, paneDrawSite=0x03C4AB08;
static constexpr uintptr_t screenMgrGlobal=0x1047E650, mapMgrGlobal=0x104698F8;
static constexpr uint32_t switchExpected=0x2C030000, creationExpected=0x817E000C;
static constexpr unsigned screenIndex=42, maxRows=24;
struct Surface { unsigned w,h; uintptr_t image; };
struct Pane { uintptr_t ptr; unsigned nameOK,attrs,xBits,scaleBits; };
struct UI {
    uintptr_t manager, screen, mapManager, rootEA, mapRootEA;
    unsigned count, mapMode, modeOK;
    Pane icon, map;
};
struct Row {
    unsigned ms, tv, drc, candidates, padTargets, tvTargets, otherTargets;
    unsigned layoutCalls,layoutHUD,layoutPad,layoutWide,layoutUnknown;
    unsigned scopedCandidates,hudCandidates,padCandidates,wideCandidates;
    unsigned mapDraws,iconDraws,drcPaneSamples;
    Surface target, candidate, tvSurface, drcSurface;
    UI ui;
};
static Row rows[maxRows]{}, current{};
static Surface lastTarget{};
// Persistent move, not duplicate: the TV thread owns this state for one native pass.
struct MarkerCache {uintptr_t map,placeholder,cut,root,child,info;};
struct MarkerGpuState {float viewport[6];uint32_t scissor[4];unsigned vpSeen,scSeen,contextChanges;uintptr_t context;};
struct MarkerFrame {
    uintptr_t current,map,placeholder,cut0,cut1,rootSeen,childSeen,info,sourceImage,movedRoot;
    Surface target;
    MarkerGpuState gpu;
    unsigned sequence;uintptr_t geoFocus;bool terrainBG,terrainTile;
    float rebase[3];unsigned corrected,alreadyLocal,rejected;
    bool eligible,sawPlaceholder,relocating,moved,suppressed,targetChanged;
};
static MarkerCache markerCache{};
static MarkerFrame markerFrame{};
static std::atomic<uintptr_t> markerOwner{0};
static std::atomic<bool> markerTrial{false},markerDone{false};
static std::atomic<unsigned> markerMoved{0},markerSkipped{0},markerGuard{0},markerTargetMiss{0},markerBinds{0},markerFaults{0};
static std::atomic<unsigned> markerCorrected{0},markerLocal{0},markerReject{0};
static uintptr_t markerCutCaller=0;
static unsigned markerFrameIndex=0;
// Sample only the first three TV passes; allocate on explicit marker trial, never at boot.
struct GeoPane {unsigned frame,moved;uintptr_t pane,info;char name[32];Surface target;MarkerGpuState gpu;uint32_t paneWords[40],infoWords[48];unsigned paneRead,infoRead;};
struct GeoUniform {unsigned frame,moved,block,offset,requested,copied;uintptr_t pane;uint32_t words[48];};
struct GeoTrace {unsigned paneCount,uniformCount,paneOverflow,uniformOverflow;GeoPane panes[72];GeoUniform uniforms[96];};
static GeoTrace* geoTrace=nullptr;
static std::atomic<unsigned> geoState{0},geoMessage{0}; // idle, collecting, ready, writing
static bool ensureGeoTrace() {
    if(geoState.load()!=0)return false;
    geoTrace=new(std::nothrow) GeoTrace{};
    if(!geoTrace)return false;
    geoState=1;return true;
}
static void publishGeoTrace() {unsigned expected=1;geoState.compare_exchange_strong(expected,2);}
static void releaseGeoTrace() {delete geoTrace;geoTrace=nullptr;geoState=0;}
// Only populated during a passive, explicitly requested feature capture. No GPU commands added.
static constexpr unsigned featurePaneMax=1536,featureBindMax=3072,featureNone=0xFFFFFFFFu;
struct FeaturePane {
    uintptr_t pane,info,caller;
    unsigned parent,attrs,x,y,sx,sy;
    char name[25];
};
struct FeatureBind {
    unsigned pane,unit,format,tile,pitch;
    uintptr_t caller;
    Surface src,dst;
};
struct FeatureCapture {
    unsigned paneCount,bindCount,paneOverflow,bindOverflow,seen,pass;
    uintptr_t map,icon;
    Surface target;
    FeaturePane panes[featurePaneMax];
    FeatureBind binds[featureBindMax];
};
// Large feature tables are allocated only for an explicit probe, never at Aroma startup.
static FeatureCapture* features=nullptr;
static bool ensureFeatureBuffer() {
    if(!features)features=new(std::nothrow) FeatureCapture[2]{};
    return features!=nullptr;
}
static void releaseFeatureBuffer() {
    delete[] features;features=nullptr;
}
static std::atomic<bool> featureDone[2]{};
static std::atomic<uintptr_t> featureOwner{0};
static unsigned featureMode=0,featureCurrent=featureNone,featureLastMode=featureNone,featureStable=0;
static Surface featureTarget{};
static unsigned used=0, switchWord=0, creationWord=0;
static bool verified=false;
struct AddressCheck { uintptr_t address; unsigned validStart,validEnd,physical,word,read; };
static AddressCheck checkSwitch{},checkCreation{},checkMapUpdate{},checkLayout{},checkGlobal{},checkControl{};
struct Caller { unsigned kind; uintptr_t lr; unsigned count; Surface last; };
static Caller callers[24]{};
static unsigned callerUsed=0, callerOverflow=0;
// Scope rows are keyed by draw step, pass and target dimensions, not a last-GX2-bind heuristic.
// Per-thread scope is valid only during the original callback. No lock is held across the original.
static constexpr unsigned maxLayouts=48, noLayout=0xFFFFFFFFu;
struct LayoutRecord {
    unsigned step,pass,count,candidates;
    uintptr_t rb,color;
    Surface target,lastBind;
    unsigned drcSamples;
};
static LayoutRecord layouts[maxLayouts]{};
static unsigned layoutUsed=0,layoutOverflow=0,layoutReadFailures=0,scopeMisses=0,generation=0;
struct LayoutScope {
    std::atomic<uintptr_t> owner{0};
    unsigned index=noLayout,epoch=0;
};
static LayoutScope scopes[8]{};
struct LayoutToken { LayoutScope* scope; unsigned previous,epoch; bool root; bool probeDrc; bool previewTV; bool traceTV; bool routeDrc; bool featureTV; bool markerTV; };
static bool layoutRegistered=false,layoutActive=false;
static int layoutPatchResult=0;
static uint32_t layoutOriginalWord=0;
static const char* layoutReason="not-attempted";
static bool installLayout();
// One extra observational hook; expensive name/vtable inspection is bounded.
static std::atomic<uintptr_t> watchedMap{0},watchedIcon{0};
static std::atomic<unsigned> drcInterest{0};
static bool paneRegistered=false,paneActive=false;
static int panePatchResult=0;
static const char* paneReason="not-attempted";
static uint32_t paneOriginalWord=0;
static AddressCheck paneEntry{};
struct DrawSlots { unsigned valid,vt,delta,draw,selfDelta,drawSelf; };
static DrawSlots mapSlots{},iconSlots{};
struct PaneDrawRecord {
    unsigned kind,step,pass,w,h,count,infoValid,attrs;
    uintptr_t pane,info,caller;
    char name[25];
    DrawSlots slots;
};
static constexpr unsigned maxPaneRows=128,maxDrcSamplesPerPass=32;
static PaneDrawRecord paneRows[maxPaneRows]{};
static unsigned paneUsed=0,paneOverflow=0;
static bool installPane();
// Preview is explicitly armed for one capture. The source pane tickets are produced by the
// current TV layout, consumed by the following native DRC root, and never retained across frames.
static std::atomic<unsigned> previewMode{0};
static std::atomic<uintptr_t> previewRootCaller{0},previewTextCaller{0};
static uintptr_t previewTextSelf=0;
static unsigned previewRequest=0,previewArmed=0,previewCancelled=0;
static unsigned previewTVFrames=0,previewPairs=0,previewRoots=0,previewBackgrounds=0;
static unsigned previewSkipMode=0,previewSkipGuard=0;
static std::atomic<unsigned> previewAttempts{0},previewMapReturned{0},previewIconReturned{0};
struct PreviewFrame {
    uintptr_t owner,map,icon,mapInfo,iconInfo,root,rootInfo;
    unsigned epoch;
    OSTime finished;
    bool complete,normal,bg,captured,swapped;
};
static PreviewFrame preview{};
// Pure descriptor substitution into the existing native picture draw. No surface allocation,
// pixel access, GPU copies or extra draws. The live source is refreshed in TV pass 8 every frame.
static constexpr unsigned textureRouteMode=4;
static std::atomic<uintptr_t> capturePane{0},captureOwner{0},swapOwner{0};
static uintptr_t captureTextureCaller=0,backgroundSelf=0;
alignas(64) static GX2Texture sourceDesc{},swapDesc{};
static unsigned sourceUpdates=0;
static std::atomic<unsigned> swapPrepared{0},swapGuard{0},textSuppressed{0};
// TV publishes a completed texture descriptor independently of the DRC pass's CPU thread.
// Only the short descriptor copy uses this lock; no GPU waits and no lock across a native call.
struct PublishedSource {
    GX2Texture desc;
    uintptr_t pane,map,icon;
    OSTime tick;
    unsigned epoch,serial;
};
static PublishedSource published{};
static std::atomic_flag routeSourceLock=ATOMIC_FLAG_INIT;
static unsigned publishSerial=0;
static std::atomic<unsigned> publishedCount{0},publishBusy{0},routePasses{0},routeBgCalls{0},
    routeNoSource{0},routeExpired{0},routeBusy{0},routeModeSkip{0},routeIdentitySkip{0},routeReuse{0};
static std::atomic<uintptr_t> routeDrcOwner{0},routeTvOwner{0},routeBgPane{0},routeTextPane{0};
static unsigned sourceMisses=0,bgMisses=0;
// PadFrame is owned exclusively by the thread that owns routeDrcOwner, within its native DRC pass.
struct PadFrame { uintptr_t info; unsigned epoch; bool used,swapped,seenBg,touchMapReady; };
static PadFrame pad{};
static unsigned lastUsedSerial=0;
static std::atomic<unsigned> bgBinds{0},bgUnit0{0},swapBinds{0},swapReturned{0};
static std::atomic<unsigned> originalW{0},originalH{0};
static std::atomic<uintptr_t> originalImage{0},originalCaller{0};
static std::atomic<bool> didBind{false};
// One-shot, opt-in sample of the existing DRC picture. No new draw or texture mutation.
enum DrcProbeStage : unsigned { drcIdle,drcArmed,drcCollect,drcReady,drcWriting };
static std::atomic<unsigned> drcProbeState{drcIdle},drcProbeMessage{0};
static std::atomic<uint32_t> drcProbeArmedTick{0};
static std::atomic<uintptr_t> drcProbeOwner{0};
static bool drcProbeHooksTried=false;
static unsigned drcProbeHooksMask=0;
struct DrcUniform { unsigned offset,count,copied; uint32_t words[32]; };
struct DrcBind { unsigned unit; uintptr_t caller; GX2Texture desc; };
struct DrcDraw { unsigned kind,mode,count,offset,instances;uintptr_t data;MarkerGpuState gpu; };
struct DrcProbe {
    uintptr_t pane,info,caller;
    Surface target;
    MarkerGpuState gpu,before;
    unsigned paneRead,infoRead;
    uint32_t paneWords[64],infoWords[64];
    GX2Texture source;
    unsigned bindCount,uniformCount,drawCount,bindOverflow,uniformOverflow,drawOverflow;
    bool picture,bound,textHidden;
    DrcBind binds[12];
    DrcUniform uniforms[24];
    DrcDraw draws[24];
};
static DrcProbe drcSample{};
static bool drcCollecting() {
    return drcProbeState.load(std::memory_order_relaxed)==drcCollect&&
        drcProbeOwner.load(std::memory_order_relaxed)==reinterpret_cast<uintptr_t>(OSGetCurrentThread());
}
static bool drcPictureActive() {
    return drcCollecting()&&drcSample.picture&&swapOwner.load(std::memory_order_relaxed)==drcProbeOwner.load(std::memory_order_relaxed);
}
static void beginDrcProbe(uintptr_t owner,Surface target) {
    unsigned expected=drcArmed;
    if(!liveRoute||!drcProbeState.compare_exchange_strong(expected,drcCollect))return;
    memset(&drcSample,0,sizeof drcSample);drcSample.target=target;drcProbeOwner=owner;
}
static void finishDrcProbe() {
    if(!drcCollecting())return;
    drcProbeOwner=0;
    drcProbeState=drcSample.bound&&drcSample.textHidden?drcReady:drcArmed;
}
static void drcViewport(float x,float y,float w,float h,float n,float z) {
    if(!drcCollecting())return;
    auto& g=drcSample.gpu;
    g.viewport[0]=x;g.viewport[1]=y;g.viewport[2]=w;g.viewport[3]=h;g.viewport[4]=n;g.viewport[5]=z;++g.vpSeen;
}
static void drcScissor(uint32_t x,uint32_t y,uint32_t w,uint32_t h) {
    if(!drcCollecting())return;
    auto& g=drcSample.gpu;g.scissor[0]=x;g.scissor[1]=y;g.scissor[2]=w;g.scissor[3]=h;++g.scSeen;
}
static void drcContext(const void* p) {
    if(!drcCollecting())return;
    auto& g=drcSample.gpu;++g.contextChanges;g.context=reinterpret_cast<uintptr_t>(p);
    // A new context may replace the hardware viewport/scissor. Do not attribute previous state to it.
    g.vpSeen=0;g.scSeen=0;
}
static void drcDraw(unsigned kind,unsigned mode,unsigned count,unsigned offset,unsigned instances,const void* data) {
    if(!drcPictureActive())return;
    auto& p=drcSample;
    if(p.drawCount>=sizeof p.draws/sizeof p.draws[0]){++p.drawOverflow;return;}
    p.draws[p.drawCount++]={kind,mode,count,offset,instances,reinterpret_cast<uintptr_t>(data),p.gpu};
}
struct PreviewArgs { uintptr_t map,icon,info; unsigned mode; };
static std::atomic<uintptr_t> replayOwner{0},traceOwner{0},tracePane{0};
static std::atomic<unsigned> replayBinds{0},replayUnit0{0},replayCandidates{0},replayTargets{0},
                             replayDraws{0},replayIndexed{0},replayImmediate{0},replayLists{0},replayDirectLists{0};
static unsigned metricsMask=0;
static bool metricsTried=false;
static void installMetrics();
static unsigned traceFrames=0,traceUsed=0,traceOverflow=0;
struct BindPane {uintptr_t pane,caller; Surface source; unsigned count; char name[25];};
static BindPane bindPanes[24]{};
static bool insideReplay() {
    const auto tid=replayOwner.load(std::memory_order_relaxed);
    return tid&&tid==reinterpret_cast<uintptr_t>(OSGetCurrentThread());
}
static bool traceEnter(uintptr_t pane,uintptr_t& previous) {
    const auto tid=traceOwner.load(std::memory_order_relaxed);
    if(!tid||tid!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return false;
    previous=tracePane.exchange(pane,std::memory_order_relaxed);return true;
}
static void traceLeave(bool entered,uintptr_t previous) {
    if(entered)tracePane.store(previous,std::memory_order_relaxed);
}
static volatile uint32_t controlWord=0x4D415031u;
static constexpr unsigned maxModules=128;
struct ModuleRecord { char name[96]; uint32_t text,textSize,textOffset,data,dataSize,dataOffset,read,readSize,readOffset; };
static OSDynLoad_NotifyData loaderInfos[maxModules]{};
static ModuleRecord modules[maxModules]{};
static int loaderCount=0, mainModule=-1;
static unsigned moduleCount=0, loaderOK=0;
static uintptr_t uiRootEA=0, mapRootEA=0, altUiRootEA=0, altMapRootEA=0;
static OSTime start=0, next=0;

static void note(const char* text, float duration=8.0f) {
    if(!notifyReady)return;
    NotificationModuleHandle handle{};
    if(NotificationModule_AddDynamicNotification(text,&handle)==NOTIFICATION_MODULE_RESULT_SUCCESS)
        NotificationModule_FinishDynamicNotification(handle,duration);
}
static bool mapped(uintptr_t addr) {
    // OSIsAddressValid is the effective-address readability check.
    // The translated physical address is diagnostic, not a prerequisite for a CPU load.
    // Align byte addresses to their containing word; an aligned 32-bit word cannot span a page.
    return addr && OSIsAddressValid(unsigned(addr & ~uintptr_t(3)));
}
static bool readWord(uintptr_t addr,uint32_t& out) {
    if((addr&3u)||!mapped(addr))return false;
    out=*reinterpret_cast<const volatile uint32_t*>(addr);
    return true;
}
static AddressCheck checkAddress(uintptr_t addr,bool wantWord) {
    AddressCheck a{}; a.address=addr;
    if(!addr)return a;
    a.validStart=unsigned(OSIsAddressValid(unsigned(addr))!=0);
    a.validEnd=unsigned(OSIsAddressValid(unsigned(addr+3))!=0);
    a.physical=OSEffectiveToPhysical(unsigned(addr));
    if(wantWord&&a.validStart&&!(addr&3u))a.read=unsigned(readWord(addr,a.word));
    return a;
}
static bool inside(uintptr_t base,uint32_t size,uintptr_t addr,unsigned bytes=1) {
    return base&&size>=bytes&&addr>=base&&addr-base<=size-bytes;
}
static void copyModuleName(char (&out)[96],const char* p) {
    out[0]=0;
    uintptr_t a=reinterpret_cast<uintptr_t>(p);
    if(!a)return;
    for(unsigned i=0;i<sizeof out-1;++i){
        if((i==0||((a+i)&3u)==0)&&!mapped(a+i))break;
        char c=*reinterpret_cast<const volatile char*>(a+i);
        out[i]=c;out[i+1]=0;
        if(!c)break;
    }
}
static bool isMainName(const char* s) {
    const char* base=s;
    for(const char* p=s;*p;++p)if(*p=='/'||*p=='\\')base=p+1;
    return !std::strcmp(base,"U-King.rpx")||!std::strcmp(base,"U-King")||
           !std::strcmp(base,"U-King.RPX")||!std::strcmp(base,"u-king.rpx");
}
static void collectModules() {
    loaderCount=OSDynLoad_GetNumberOfRPLs();mainModule=-1;
    moduleCount=loaderOK=0;
    uiRootEA=mapRootEA=altUiRootEA=altMapRootEA=0;
    if(loaderCount<=0||unsigned(loaderCount)>maxModules)return;
    loaderOK=unsigned(OSDynLoad_GetRPLInfo(0,unsigned(loaderCount),loaderInfos)!=0);
    if(!loaderOK)return;
    moduleCount=unsigned(loaderCount);
    for(unsigned i=0;i<moduleCount;++i) {
        const auto& r=loaderInfos[i];auto& m=modules[i];m={};
        copyModuleName(m.name,r.name);
        m.text=r.textAddr;m.textSize=r.textSize;m.textOffset=r.textOffset;
        m.data=r.dataAddr;m.dataSize=r.dataSize;m.dataOffset=r.dataOffset;
        m.read=r.readAddr;m.readSize=r.readSize;m.readOffset=r.readOffset;
        if(isMainName(m.name)) {
            // Ambiguous names are not accepted.
            if(mainModule==-1)mainModule=int(i);
            else mainModule=-2;
        }
    }
}
static uintptr_t translateText(uintptr_t link) {
    if(mainModule<0||link<0x02000000u)return 0;
    const auto& m=modules[mainModule];const uintptr_t off=link-0x02000000u;
    if(!m.text||off>0xFFFFFFFFu-m.text)return 0;
    uintptr_t ea=m.text+off;
    return inside(m.text,m.textSize,ea,4)?ea:0;
}
static uintptr_t translateData(uintptr_t link) {
    if(mainModule<0||link<0x10000000u)return 0;
    const auto& m=modules[mainModule];const uintptr_t off=link-0x10000000u;
    if(!m.data||off>0xFFFFFFFFu-m.data)return 0;
    uintptr_t ea=m.data+off;
    return inside(m.data,m.dataSize,ea,4)?ea:0;
}
static void selectDataRoots() {
    if(!verified||mainModule<0)return;
    const auto& m=modules[mainModule];
    uiRootEA=translateData(screenMgrGlobal);mapRootEA=translateData(mapMgrGlobal);
    if(inside(m.data,m.dataSize,screenMgrGlobal,4)&&inside(m.data,m.dataSize,mapMgrGlobal,4)) {
        if(!uiRootEA||!mapRootEA) {uiRootEA=screenMgrGlobal;mapRootEA=mapMgrGlobal;}
        else if(uiRootEA!=screenMgrGlobal) {altUiRootEA=screenMgrGlobal;altMapRootEA=mapMgrGlobal;}
    }
}
static int callerModule(uintptr_t address) {
    for(unsigned i=0;i<moduleCount;++i)if(inside(modules[i].text,modules[i].textSize,address))return int(i);
    return -1;
}
static void observeCaller(unsigned kind,uintptr_t lr,const Surface& last) {
    if(!lr)return;
    for(unsigned i=0;i<callerUsed;++i)if(callers[i].kind==kind&&callers[i].lr==lr){++callers[i].count;callers[i].last=last;return;}
    if(callerUsed<sizeof callers/sizeof callers[0])callers[callerUsed++]={kind,lr,1,last};
    else ++callerOverflow;
}
static bool dataPtr(uintptr_t p) { return p>=0x10000000u && p<0xF0000000u && !(p&3u); }
static uintptr_t readPtr(uintptr_t a) {
    uint32_t p=0;
    return readWord(a,p)&&dataPtr(p)?p:0;
}
static bool named(uintptr_t pane,const char* expected) {
    if(!dataPtr(pane))return false;
    uint32_t vtable=0;
    if(!readWord(pane+8,vtable)||!dataPtr(vtable))return false;
    for(unsigned i=0;i<24;++i) {
        uintptr_t a=pane+0x80+i;
        if((i==0||(a&3u)==0)&&!mapped(a))return false;
        unsigned ch=*reinterpret_cast<const volatile unsigned char*>(a);
        if(ch!=static_cast<unsigned char>(expected[i]))return false;
        if(!ch)return true;
    }
    return false;
}
static DrawSlots drawSlots(uintptr_t pane) {
    DrawSlots v{};
    if(!dataPtr(pane)||!readWord(pane+8,v.vt)||!dataPtr(v.vt))return v;
    if(readWord(v.vt+0x88,v.delta)&&readWord(v.vt+0x8C,v.draw)&&
       readWord(v.vt+0x90,v.selfDelta)&&readWord(v.vt+0x94,v.drawSelf))v.valid=1;
    return v;
}
static bool safePrologue(uint32_t word) {
    return word==0x7C0802A6u||((word&0xFFFF8000u)==0x94218000u&&!(word&3u));
}
static Pane inspectPane(uintptr_t ptr,const char* name) {
    Pane p{}; p.ptr=ptr;
    if(!ptr||!named(ptr,name))return p;
    p.nameOK=1;
    readWord(ptr+0x44,p.attrs);  // first byte: visibility flags, third byte: effective alpha
    readWord(ptr+0x1C,p.xBits);
    readWord(ptr+0x34,p.scaleBits);
    return p;
}
static UI inspectUIFrom(uintptr_t uiEA,uintptr_t mapEA) {
    UI ui{};ui.rootEA=uiEA;ui.mapRootEA=mapEA;
    if(!verified||!uiEA||!mapEA)return ui;
    ui.manager=readPtr(uiEA);
    if(ui.manager && readWord(ui.manager+0x14,ui.count) &&
       ui.count>screenIndex && ui.count<=256) {
        uintptr_t array=readPtr(ui.manager+0x18);
        if(array)ui.screen=readPtr(array+screenIndex*4);
        if(ui.screen) {
            ui.icon=inspectPane(readPtr(ui.screen+0x216C),"N_IconArea_00");
            // Only trust the adjacent map pane after the independent icon name matches.
            if(ui.icon.nameOK)
                ui.map=inspectPane(readPtr(ui.screen+0x2170),"Pa_Map_00");
        }
    }
    ui.mapManager=readPtr(mapEA);
    if(ui.mapManager && ui.icon.nameOK)
        ui.modeOK=readWord(ui.mapManager+0x640,ui.mapMode);
    return ui;
}
static UI inspectUI() {
    UI ui=inspectUIFrom(uiRootEA,mapRootEA);
    if(!ui.icon.nameOK&&altUiRootEA) {
        auto alt=inspectUIFrom(altUiRootEA,altMapRootEA);
        if(alt.icon.nameOK||(!ui.manager&&alt.manager))return alt;
    }
    return ui;
}
// Wii U v208 ChangeMiniMapScale::oneShot_ calls the dedicated native setter
// with (ScaleLevel, 0). Confirm that exact relative BL and the zero argument
// in the title's actual code before calling it, not merely an assumed address.
static uintptr_t verifyZoomSetter() {
    if(!verified||mainModule<0)return 0;
    const uintptr_t action=translateText(zoomActionSite),setter=translateText(zoomSetterSite);
    uint32_t entry=0;
    if(!action||!setter||!readWord(setter,entry)||!entry||entry==0xFFFFFFFFu)return 0;
    bool zeroArg=false;
    for(unsigned i=0;i<16;++i) {
        const uintptr_t pc=action+i*4;
        uint32_t w=0;
        if(!readWord(pc,w))return 0;
        if(w==0x38800000u)zeroArg=true; // li r4, 0
        if((w&0xFC000003u)==0x48000001u) {
            const uint32_t bits=w&0x03FFFFFCu;
            const int32_t disp=int32_t((bits&0x02000000u)?(bits|0xFC000000u):bits);
            if(uintptr_t(int64_t(pc)+disp)==setter)return zeroArg?setter:0;
        }
    }
    return 0;
}
struct NativeFlagKey { const char* text; const void* vtable; };
static bool readZoomLevel(const UI& ui,uintptr_t& manager,int& level) {
    if(!verified||mainModule<0||!ui.modeOK||!ui.map.nameOK||!ui.icon.nameOK)return false;
    const auto& mod=modules[mainModule];
    const uintptr_t managerEA=ui.rootEA==screenMgrGlobal?gdtManagerGlobal:translateData(gdtManagerGlobal);
    const uintptr_t vt=ui.rootEA==screenMgrGlobal?safeStringVtable:translateData(safeStringVtable);
    const uintptr_t getter=translateText(zoomGetterSite);
    if(!managerEA||!vt||!getter||!mapped(vt)||!mapped(vt+4)||
       !(inside(mod.data,mod.dataSize,vt,8)||inside(mod.read,mod.readSize,vt,8)))return false;
    manager=readPtr(managerEA);
    if(!manager)return false;
    const uintptr_t slot=readPtr(manager+0x700),core=slot?readPtr(slot):0;
    uint32_t count=0,flagsWord=0,entry=0;
    if(!core||!readWord(core+0x10,count)||!count||count>100000||
       !readPtr(core+0x18)||!readWord(manager+0x704,flagsWord)||
       !readWord(getter,entry)||!entry||entry==0xFFFFFFFFu)return false;
    // WiiXLaunch v208 s32 getter: (core, out, SafeString*, flags, 1).
    // SafeString on this ABI is {char pointer, vtable pointer}; flags byte is
    // the most significant byte of the big-endian word at manager+0x704.
    const NativeFlagKey key{zoomFlagName,reinterpret_cast<const void*>(vt)};
    using GetS32=int(*)(void*,int*,const NativeFlagKey*,uint8_t,int);
    int value=-99;
    if(!reinterpret_cast<GetS32>(getter)(reinterpret_cast<void*>(core),&value,&key,uint8_t(flagsWord>>24),1)||
       value < -1||value > 3)return false;
    level=value;return true;
}
static bool freshZoomMap(const UI& ui) {
    if(!liveRoute||state!=recording||previewMode.load()!=textureRouteMode||!ui.modeOK||ui.mapMode!=0)return false;
    if(routeSourceLock.test_and_set())return false;
    const auto now=OSGetTime();
    const bool fresh=published.serial&&published.epoch==generation&&published.desc.surface.image&&
        published.map==ui.map.ptr&&published.icon==ui.icon.ptr&&now>=published.tick&&
        now-published.tick<=OSMillisecondsToTicks(120);
    routeSourceLock.clear();
    return fresh;
}
static bool nativeZoomCommand(int direction,bool quiet=false,bool touchStep=false) {
    // direction +1/-1 steps the game's documented level values; 0 restores
    // automatic scale only if this plugin owns the current non-default value.
    if(zoomGate.test_and_set())return false;
    struct Unlock { ~Unlock(){zoomGate.clear();} } unlock;
    const auto ui=inspectUI();
    if(direction&&!freshZoomMap(ui)) {
        if(!quiet)note("Native zoom: return to live gameplay first",2.0f);
        return false;
    }
    if(!direction&&!zoomManager) {
        if(!quiet)note("Native zoom: no plugin override owned",2.0f);
        return true;
    }
    const uintptr_t setter=verifyZoomSetter();
    uintptr_t manager=0;int current=-99;
    if(!setter||!readZoomLevel(ui,manager,current)) {
        if(!quiet)note("Native zoom: signature or flag guard failed",3.0f);
        return false;
    }
    // Never replace a game-driven forced level (e.g. a mission) that we did not own.
    if(zoomManager!=manager||current!=zoomExpected) {
        zoomManager=0;zoomExpected=-1;
    }
    if(current!=-1&&!zoomManager) {
        if(!quiet)note("Native zoom: game owns this scale; left unchanged",3.0f);
        return false;
    }
    int wanted=-1;
    if(touchStep&&direction) {
        // Magnifiers clamp at the manual ends. The first touch from AUTO
        // chooses the requested end; TV+A explicitly restores AUTO.
        wanted=current==-1?(direction<0?0:3):current+direction;
        if(wanted<0)wanted=0;if(wanted>3)wanted=3;
    } else if(direction>0)wanted=current<3?current+1:3;
    else if(direction<0)wanted=current==-1?3:current-1;
    if(wanted==current) {
        if(!quiet) {
            char msg[64];
            if(wanted==-1)snprintf(msg,sizeof msg,"Native zoom: automatic");
            else snprintf(msg,sizeof msg,"Native zoom: level %d (limit)",wanted);
            note(msg,2.0f);
        }
        return true;
    }
    // The original action passes precisely (s32 level, false). The flag's
    // game-data declaration allows -1..3, is non-save and defaults to -1.
    using SetScale=void(*)(int,uint32_t);
    reinterpret_cast<SetScale>(setter)(wanted,0);
    zoomManager=wanted==-1?0:manager;zoomExpected=wanted;
    if(!quiet) {
        int observed=-99;uintptr_t observedMgr=0;
        const bool confirmed=readZoomLevel(ui,observedMgr,observed)&&observedMgr==manager&&observed==wanted;
        char msg[112];
        if(wanted==-1)snprintf(msg,sizeof msg,"Native zoom: auto (-1)%s",confirmed?" confirmed":" requested");
        else snprintf(msg,sizeof msg,"Native zoom: level %d%s",wanted,confirmed?" confirmed":" requested");
        note(msg,2.0f);
    }
    return true;
}
static void clearTouchSamples(VPADStatus* data,uint32_t count) {
    for(uint32_t i=0;i<count;++i) {
        data[i].tpNormal={};data[i].tpFiltered1={};data[i].tpFiltered2={};
    }
}
static void routeSlateTouch(VPADStatus* data,uint32_t count,bool wasSlate) {
    if(!data||!count)return;
    const bool slate=liveRoute&&state==recording;
    if(touchGate.test_and_set()) {
        if(slate||wasSlate||touchDrain)clearTouchSamples(data,count);
        return;
    }
    const auto raw=data[0].tpNormal;
    const bool down=raw.touched||data[0].tpFiltered1.touched||data[0].tpFiltered2.touched;
    const bool consume=slate||wasSlate||touchDrain;
    // Only a fresh contact on a recently drawn live map can dispatch zoom.
    // A drag or long press cannot issue repeated commands or switch screens.
    if(slate&&!touchDown&&raw.touched&&raw.validity==VPAD_VALID&&touchZoomEnabled) {
        const uint32_t last=touchMapTick.load();
        if(last&&uint32_t(OSGetTime())-last<uint32_t(OSMillisecondsToTicks(150))) {
            VPADTouchData position{};
            VPADGetTPCalibratedPointEx(VPAD_CHAN_0,VPAD_TP_854X480,&position,&raw);
            if(position.touched&&position.validity==VPAD_VALID&&position.x>=buttonLeft&&position.x<=buttonRight) {
                if(position.y>=upperTop&&position.y<=upperBottom)nativeZoomCommand(zoomInDirection,false,true);
                else if(position.y>=lowerTop&&position.y<=lowerBottom)nativeZoomCommand(zoomOutDirection,false,true);
            }
        }
    }
    touchDown=down;touchDrain=consume&&down;
    if(consume)clearTouchSamples(data,count);
    touchGate.clear();
}
static Surface metadata(const GX2Surface& s) {
    return {s.width,s.height,reinterpret_cast<uintptr_t>(s.image)};
}
// Source: WiiXLaunch BOTW v208 GameScene_Layout draw callback and agl render-buffer layout.
// Descriptor reads are guarded; the image address is metadata only and is never dereferenced.
static Surface layoutTarget(uintptr_t step,uint32_t drawStep,uintptr_t& rb,uintptr_t& color) {
    Surface result{};
    if(drawStep!=1)return result;
    rb=readPtr(step+12);
    if(!rb)return result;
    uintptr_t target=readPtr(rb+0x1C);
    if(!target||!dataPtr(target+0xBC))return result;
    color=target+0xBC;
    const uintptr_t p=color+offsetof(GX2ColorBuffer,surface);
    uint32_t w=0,h=0,image=0;
    if(!readWord(p+offsetof(GX2Surface,width),w)||
       !readWord(p+offsetof(GX2Surface,height),h)||
       !readWord(p+offsetof(GX2Surface,image),image))return result;
    if(!w||!h||w>8192||h>8192||!image)return result;
    return {w,h,image};
}
static bool isPadSize(const Surface& s){return s.h==480&&(s.w==854||s.w==864);}
static bool startMarkerFrame(uintptr_t tid,const Surface& target) {
    if(!tid||!markerTrial.load()||markerOwner.load())return false;
    markerFrame={};markerFrame.target=target;markerFrame.sequence=++markerFrameIndex;
    const auto ui=inspectUI();
    markerFrame.eligible=ui.modeOK&&ui.mapMode==0&&ui.map.nameOK&&ui.icon.nameOK;
    if(markerFrame.eligible) {
        markerFrame.map=ui.map.ptr;markerFrame.placeholder=ui.icon.ptr;
        if(markerCache.map!=ui.map.ptr||markerCache.placeholder!=ui.icon.ptr)markerCache={};
        const auto& src=sourceDesc.surface; // caller holds capture lock; descriptor is from completed prior TV drawing
        if(src.width==192&&src.height==192&&unsigned(src.format)==0x19)
            markerFrame.sourceImage=reinterpret_cast<uintptr_t>(src.image);
    } else markerCache={};
    markerOwner.store(tid);
    return true;
}
static void finishMarkerFrame() {
    auto& f=markerFrame;
    if(f.corrected)markerCorrected.fetch_add(f.corrected,std::memory_order_relaxed);
    if(f.alreadyLocal)markerLocal.fetch_add(f.alreadyLocal,std::memory_order_relaxed);
    if(f.rejected)markerReject.fetch_add(f.rejected,std::memory_order_relaxed);
    if(f.eligible&&f.rootSeen&&f.childSeen&&f.cut1&&f.sawPlaceholder&&!f.moved)
        markerCache={f.map,f.placeholder,f.cut1,f.rootSeen,f.childSeen,f.info};
    if(f.moved&&(!f.suppressed||f.targetChanged)) {
        ++markerFaults;markerTrial=false;markerDone=true; // preserve stock markers after a fault
    }
    if(f.eligible&&!f.rootSeen)markerCache={};
    markerOwner.store(0);
}
static bool startFeature(uintptr_t tid,unsigned pass,const Surface& target) {
    if(!tid||liveRoute||!features||featureOwner.load()||(featureDone[0]&&featureDone[1]))return false;
    const UI ui=inspectUI();
    if(!ui.modeOK||ui.mapMode>1){featureLastMode=featureNone;featureStable=0;return false;}
    const unsigned mode=ui.mapMode;
    if(featureLastMode!=mode){featureLastMode=mode;featureStable=0;}
    if(featureDone[mode])return false;
    ++features[mode].seen;
    // Wait for several native callbacks so the UI can settle after opening/closing the map.
    if(++featureStable<8)return false;
    auto& f=features[mode];
    f.map=ui.map.ptr;f.icon=ui.icon.ptr;f.target=target;f.pass=pass;
    featureMode=mode;featureTarget=target;featureCurrent=featureNone;
    featureOwner.store(tid);
    return true;
}
static void finishFeature() {
    featureDone[featureMode].store(true);
    featureCurrent=featureNone;featureOwner.store(0);
}
static LayoutToken enterLayout(const int* step) {
    LayoutToken token{};
    if(state!=recording)return token;
    const uintptr_t tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
    if(tid) {
        for(auto& slot:scopes) {
            if(slot.owner.load()==tid) {
                token={&slot,slot.index,slot.epoch,false};
                break;
            }
        }
        if(!token.scope)for(auto& slot:scopes) {
            uintptr_t free=0;
            if(slot.owner.compare_exchange_strong(free,tid)) {
                token={&slot,noLayout,0,true};
                break;
            }
        }
    }
    // Suppress an outer association even when a nested entry loses the sampling lock.
    if(token.scope){token.scope->index=noLayout;token.scope->epoch=0;}
    if(liveRoute) {
        const auto ptr=reinterpret_cast<uintptr_t>(step);
        uint32_t drawStep=0,pass=0;
        if(!dataPtr(ptr)||!readWord(ptr,drawStep)||drawStep!=1||!readWord(ptr+20,pass)||(pass!=8&&pass!=9))return token;
    }
    if(lock.test_and_set()){++drops;return token;}
    if(state!=recording){lock.clear();return token;}
    if(!token.scope){++scopeMisses;lock.clear();return token;}
    auto& slot=*token.scope;
    slot.epoch=generation;
    ++current.layoutCalls;
    const uintptr_t ptr=reinterpret_cast<uintptr_t>(step);
    uint32_t drawStep=0,pass=0;
    if(!dataPtr(ptr)||!readWord(ptr,drawStep)||!readWord(ptr+20,pass)) {
        ++layoutReadFailures;lock.clear();return token;
    }
    uintptr_t rb=0,color=0;
    Surface target=layoutTarget(ptr,drawStep,rb,color);
    if(drawStep==1) {
        if(!target.image)++layoutReadFailures;
        if(pass==8)++current.layoutHUD;
        if(isPadSize(target))++current.layoutPad;
        else if(target.w>=1000)++current.layoutWide;
        else ++current.layoutUnknown;
    }
    unsigned index=0;
    for(;index<layoutUsed;++index) {
        const auto& r=layouts[index];
        if(r.step==drawStep&&r.pass==pass&&r.target.w==target.w&&r.target.h==target.h)break;
    }
    if(index==layoutUsed) {
        if(layoutUsed>=maxLayouts){++layoutOverflow;lock.clear();return token;}
        layouts[layoutUsed++]={drawStep,pass,0,0,rb,color,target,{}};
    }
    auto& row=layouts[index];
    ++row.count;row.rb=rb;row.color=color;row.target=target;
    slot.index=index;
    const bool trial=previewMode.load()!=0;
    const bool tvDraw=drawStep==1&&pass==8&&target.w==1280&&target.h==720;
    token.previewTV=trial&&tvDraw;
    const bool live=liveRoute.load();
    if(!live&&previewRequest==0&&paneActive&&tvDraw)token.featureTV=startFeature(tid,pass,target);
    if(live&&token.previewTV) {
        uintptr_t free=0;
        token.previewTV=routeTvOwner.compare_exchange_strong(free,tid);
    }
    if(paneActive&&tvDraw&&traceFrames<8&&(!live||(token.previewTV&&!capturePane.load()))) {
        uintptr_t free=0;
        if(traceOwner.compare_exchange_strong(free,tid)) {
            tracePane=0;token.traceTV=true;++traceFrames;
        }
    }
    if(token.previewTV) {
        preview={};preview.owner=tid;preview.epoch=generation;
        ++previewTVFrames;
        if(live&&markerTrial.load())token.markerTV=startMarkerFrame(tid,target);
    }
    token.probeDrc=!live&&paneActive&&drawStep==1&&isPadSize(target)&&
        (row.drcSamples<maxDrcSamplesPerPass||(trial&&previewMode.load()!=textureRouteMode&&pass==9));
    if(trial&&previewMode.load()==textureRouteMode&&drawStep==1&&pass==9&&isPadSize(target)) {
        uintptr_t free=0;
        if(routeDrcOwner.compare_exchange_strong(free,tid)) {
            pad={0,generation,false,false,false,false};
            token.routeDrc=true;++routePasses;
            beginDrcProbe(tid,target);
        }
    }
    lock.clear();
    return token;
}
static void leaveLayout(const LayoutToken& t) {
    if(!t.scope)return;
    t.scope->index=t.previous;t.scope->epoch=t.epoch;
    if(t.root)t.scope->owner.store(0);
}
static void associateLayout(const Surface& bindTarget) {
    // Only candidate binds call this, under the same capture lock as layout row creation.
    const uintptr_t tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
    if(!tid)return;
    for(auto& slot:scopes) {
        if(slot.owner.load()!=tid||slot.epoch!=generation||slot.index>=layoutUsed)continue;
        auto& row=layouts[slot.index];
        ++row.candidates;row.lastBind=bindTarget;
        ++current.scopedCandidates;
        if(row.step==1&&row.pass==8)++current.hudCandidates;
        if(isPadSize(row.target))++current.padCandidates;
        else if(row.target.w>=1000)++current.wideCandidates;
        return;
    }
}
static void previewFinishTV(const LayoutToken& token) {
    if(!token.previewTV||state!=recording||!previewMode.load()||lock.test_and_set())return;
    const auto tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
    const bool sourceReady=previewMode.load()==textureRouteMode?preview.captured:
                           preview.map&&preview.icon&&preview.mapInfo&&preview.mapInfo==preview.iconInfo;
    if(liveRoute&&preview.owner==tid&&preview.epoch==generation) {
        if(sourceReady)sourceMisses=0;
        else if(++sourceMisses>=4){capturePane=0;traceFrames=0;sourceMisses=0;}
    }
    if(state==recording&&preview.owner==tid&&preview.epoch==generation&&sourceReady) {
        preview.finished=OSGetTime();preview.complete=true;++previewPairs;
        if(previewMode.load()==textureRouteMode) {
            const uintptr_t map=watchedMap.load(),icon=watchedIcon.load(),picture=capturePane.load();
            if(map&&icon&&picture&&sourceDesc.surface.image) {
                if(routeSourceLock.test_and_set())++publishBusy;
                else {
                    published.desc=sourceDesc;published.pane=picture;published.map=map;published.icon=icon;
                    published.tick=preview.finished;published.epoch=generation;published.serial=++publishSerial;
                    ++publishedCount;routeSourceLock.clear();
                }
            }
        }
    }
    lock.clear();
}
static LayoutRecord* currentLayout(uintptr_t tid) {
    for(auto& slot:scopes) {
        if(tid&&slot.owner.load()==tid&&slot.epoch==generation&&slot.index<layoutUsed)
            return &layouts[slot.index];
    }
    return nullptr;
}
static bool visiblePane(uintptr_t pane) {
    uint32_t attrs=0;
    return readWord(pane+0x44,attrs)&&(attrs&0x01000000u)&&(attrs&0x0000FF00u);
}
// v0.0.63 observed N_Cut_00 / N_Cut_01 sharing translation/scale, and Pa_Map_00 /
// Pa_MapIcon_00 sharing local transforms. Compare the entire known transform region before moving.
static bool equalTransform(uintptr_t a,uintptr_t b) {
    if(!a||!b)return false;
    for(unsigned off=0x1C;off<=0x38;off+=4) {
        uint32_t x=0,y=0;if(!readWord(a+off,x)||!readWord(b+off,y)||x!=y)return false;
    }
    return true;
}
static bool geoActive() {
    if(geoState.load(std::memory_order_relaxed)!=1||!geoTrace)return false;
    const auto owner=markerOwner.load(std::memory_order_relaxed);
    return owner&&owner==reinterpret_cast<uintptr_t>(OSGetCurrentThread())&&markerFrame.sequence<=3;
}
static unsigned readGeoWords(uintptr_t p,uint32_t* out,unsigned cap) {
    if(!dataPtr(p))return 0;
    unsigned i=0;for(;i<cap;++i)if(!readWord(p+i*4,out[i]))break;
    return i;
}
static void drcUniform(uint32_t offset,uint32_t count,const void* data) {
    if(!drcPictureActive()||!data)return;
    auto& p=drcSample;
    if(p.uniformCount>=sizeof p.uniforms/sizeof p.uniforms[0]){++p.uniformOverflow;return;}
    auto& r=p.uniforms[p.uniformCount++];r.offset=offset;r.count=count;
    r.copied=readGeoWords(reinterpret_cast<uintptr_t>(data),r.words,count<32?count:32);
}
static void geoSnapshot(const char* name,uintptr_t pane,uintptr_t info) {
    if(!geoActive())return;
    if(geoTrace->paneCount>=sizeof geoTrace->panes/sizeof geoTrace->panes[0]){++geoTrace->paneOverflow;return;}
    auto& r=geoTrace->panes[geoTrace->paneCount++];r={};
    r.frame=markerFrame.sequence;r.moved=markerFrame.relocating;r.pane=pane;r.info=info;
    strncpy(r.name,name,sizeof r.name-1);r.target=markerFrame.target;r.gpu=markerFrame.gpu;
    r.paneRead=readGeoWords(pane,r.paneWords,sizeof r.paneWords/sizeof r.paneWords[0]);
    r.infoRead=readGeoWords(info,r.infoWords,sizeof r.infoWords/sizeof r.infoWords[0]);
}
static void geoViewport(float x,float y,float w,float h,float n,float z) {
    if(!geoActive())return;
    auto& g=markerFrame.gpu;g.viewport[0]=x;g.viewport[1]=y;g.viewport[2]=w;g.viewport[3]=h;g.viewport[4]=n;g.viewport[5]=z;++g.vpSeen;
}
static void geoScissor(uint32_t x,uint32_t y,uint32_t w,uint32_t h) {
    if(!geoActive())return;
    auto& g=markerFrame.gpu;g.scissor[0]=x;g.scissor[1]=y;g.scissor[2]=w;g.scissor[3]=h;++g.scSeen;
}
static void geoContext(const void* p) {
    if(geoActive()){++markerFrame.gpu.contextChanges;markerFrame.gpu.context=reinterpret_cast<uintptr_t>(p);}
}
static void geoUniform(bool block,unsigned offset,unsigned count,const void* data) {
    // Keep only the observed model/projection register uploads, not unrelated uniforms.
    if(block||!((count==12&&(offset==12||offset==16))||(count==16&&(offset==28||offset==32))))return;
    if(!geoActive()||!markerFrame.geoFocus||markerFrame.geoFocus!=markerFrame.current||!data)return;
    if(geoTrace->uniformCount>=sizeof geoTrace->uniforms/sizeof geoTrace->uniforms[0]){++geoTrace->uniformOverflow;return;}
    auto& r=geoTrace->uniforms[geoTrace->uniformCount++];r={};
    r.frame=markerFrame.sequence;r.moved=markerFrame.relocating;r.pane=markerFrame.current;r.block=block;r.offset=offset;r.requested=count;
    unsigned words=block?count/4:count;if(words>48)words=48;
    for(;r.copied<words;++r.copied)if(!readWord(reinterpret_cast<uintptr_t>(data)+r.copied*4,r.words[r.copied]))break;
}
static void copyPaneName(char (&out)[25],uintptr_t pane);
struct MarkerVisit {
    uintptr_t previous=0,pane=0,info=0,previousFocus=0;
    bool active=false,mapPoint=false,suppress=false;
    MarkerVisit(void* p,void* i,uintptr_t caller) {
        const auto owner=markerOwner.load(std::memory_order_relaxed);
        if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||!markerFrame.eligible)return;
        auto& f=markerFrame;
        previous=f.current;pane=reinterpret_cast<uintptr_t>(p);info=reinterpret_cast<uintptr_t>(i);
        f.current=pane;active=true;previousFocus=f.geoFocus;f.geoFocus=0;
        if(f.relocating)return;
        if(caller==markerCutCaller) {
            if(named(pane,"N_Cut_00"))f.cut0=pane;
            else if(named(pane,"N_Cut_01"))f.cut1=pane;
        }
        if(caller!=previewTextCaller.load())return;
        // Move earlier than v64: when the real terrain subtree returns, still inside Pa_Map_00.
        if(previous==f.map&&f.cut0&&named(pane,"N_Field_00")&&named(previous,"Pa_Map_00"))
            mapPoint=true;
        if(f.cut1&&previous==f.cut1) {
            if(pane==f.placeholder&&named(pane,"N_IconArea_00"))f.sawPlaceholder=true;
            if(named(pane,"N_MapIcon_00")&&f.sawPlaceholder) {
                f.rootSeen=pane;f.info=info;
                if(f.moved&&!f.suppressed&&pane==f.movedRoot&&info==markerCache.info) {
                    f.suppressed=true;suppress=true;++markerSkipped;
                }
            }
        }
        if(f.rootSeen&&previous==f.rootSeen&&named(pane,"Pa_MapIcon_00"))f.childSeen=pane;
    }
    ~MarkerVisit(){if(active){markerFrame.current=previous;markerFrame.geoFocus=previousFocus;}}
};
// 0.0.65 confirmed the pane's 3x4 world matrix at +0x48 and native model
// register uploads (offset 12 or 16, 12 words). Do not change pane memory or projection.
// Rebase only the forwarded existing native model upload to the live capture origin.
static bool readAffine(uintptr_t at,float (&m)[12]) {
    if(!at||(at&3u)||!mapped(at)||!mapped(at+44))return false;
    memcpy(m,reinterpret_cast<const void*>(at),sizeof m);
    for(float x:m)if(!std::isfinite(x))return false;
    return true;
}
static bool nearModel(float a,float b) {
    return std::isfinite(a)&&std::isfinite(b)&&std::fabs(a-b)<=0.004f+0.00002f*std::fabs(b);
}
static bool deriveMarkerRebase(uintptr_t terrain,uintptr_t icon) {
    float a[12]{},b[12]{};
    if(!dataPtr(terrain)||!dataPtr(icon)||!readAffine(terrain+0x48,a)||!readAffine(icon+0x48,b))return false;
    // These two verified panes share local transform and world linear basis. Only origin differs.
    for(unsigned i=0;i<12;++i)if(i%4!=3&&!nearModel(a[i],b[i]))return false;
    for(unsigned row=0;row<3;++row) {
        const unsigned i=row*4+3;
        const float delta=a[i]-b[i];
        if(!std::isfinite(delta)||std::fabs(delta)>4096.0f)return false;
        markerFrame.rebase[row]=delta;
    }
    return true;
}
static const void* correctedMarkerUpload(uint32_t offset,uint32_t count,const void* data,float (&out)[12]) {
    if(count!=12||(offset!=12&&offset!=16)||!data)return data;
    const auto owner=markerOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||!markerFrame.relocating)return data;
    auto& f=markerFrame;float world[12]{};
    if(!dataPtr(f.current)||!readAffine(f.current+0x48,world)||
       !readAffine(reinterpret_cast<uintptr_t>(data),out)) {
        ++f.rejected;return data;
    }
    bool native=true,local=true;
    for(unsigned i=0;i<12;++i) {
        native=native&&nearModel(out[i],world[i]);
        const float expect=world[i]+(i%4==3?f.rebase[i/4]:0.0f);
        local=local&&nearModel(out[i],expect);
    }
    if(local){++f.alreadyLocal;return data;}
    if(!native){++f.rejected;return data;}
    out[3]+=f.rebase[0];out[7]+=f.rebase[1];out[11]+=f.rebase[2];
    ++f.corrected;
    return out;
}
static void* takeMarkerMove(const MarkerVisit& v) {
    if(!v.mapPoint||!markerTrial.load()||state!=recording||previewMode.load()!=textureRouteMode)return nullptr;
    auto& f=markerFrame;
    const auto& c=markerCache;
    if(f.moved||f.relocating)return nullptr;
    // Existing target only. Never set a color buffer, clear a target, or change viewport/projection.
    if(!f.sourceImage||f.target.w!=192||f.target.h!=192||f.target.image!=f.sourceImage) {
        ++markerTargetMiss;return nullptr;
    }
    const auto ui=inspectUI();
    if(!ui.modeOK||ui.mapMode!=0||ui.map.ptr!=f.map||ui.icon.ptr!=f.placeholder||
       c.map!=f.map||c.placeholder!=f.placeholder||!c.root||!c.child||!c.cut||
       c.info!=v.info||!dataPtr(v.info)||!mapped(v.info)||
       !named(f.cut0,"N_Cut_00")||!named(c.cut,"N_Cut_01")||
       !named(c.root,"N_MapIcon_00")||!named(c.child,"Pa_MapIcon_00")||
       !visiblePane(c.root)||!visiblePane(c.child)||
       !equalTransform(f.cut0,c.cut)||!equalTransform(f.map,c.child)) {
        ++markerGuard;return nullptr;
    }
    const auto slots=drawSlots(c.root);
    if(!slots.valid||slots.delta||slots.selfDelta||slots.draw!=paneEntry.address||
       slots.drawSelf!=translateText(0x03C4ABDCu)) {++markerGuard;return nullptr;}
    if(!(geoHooksMask&(1u<<5))||!deriveMarkerRebase(f.map,c.child)){++markerGuard;return nullptr;}
    f.movedRoot=c.root;f.relocating=true;
    return reinterpret_cast<void*>(c.root);
}
static void completeMarkerMove() {
    auto& f=markerFrame;f.relocating=false;++markerMoved;
    if(f.targetChanged||f.rejected||(!f.corrected&&!f.alreadyLocal)) {
        // One guarded attempt may have run. Preserve the original TV icons and stop if it was not validated.
        f.moved=false;++markerFaults;markerTrial=false;markerDone=true;return;
    }
    f.moved=true;
}
static void markerColor(const GX2ColorBuffer* b) {
    const auto owner=markerOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||!b)return;
    auto& f=markerFrame;
    const auto t=metadata(b->surface);
    if(f.relocating&&(t.w!=f.target.w||t.h!=f.target.h||t.image!=f.target.image))f.targetChanged=true;
    f.target=t;
}
static void markerTexture() {
    const auto owner=markerOwner.load(std::memory_order_relaxed);
    if(owner&&owner==reinterpret_cast<uintptr_t>(OSGetCurrentThread())&&markerFrame.relocating)++markerBinds;
}
static void previewObserve(unsigned kind,uintptr_t pane,uintptr_t info,uintptr_t caller,
                           uintptr_t tid,const LayoutRecord& row) {
    // Caller already holds capture lock. Compare only live callback arguments.
    if(!previewMode.load()||preview.epoch!=generation||preview.owner!=tid||row.step!=1)return;
    if(row.pass==8&&row.target.w==1280&&row.target.h==720&&kind&&
       dataPtr(info)&&mapped(info)&&visiblePane(pane)) {
        if(kind==1){preview.map=pane;preview.mapInfo=info;}
        else {preview.icon=pane;preview.iconInfo=info;}
        return;
    }
    if(previewMode.load()==textureRouteMode||row.pass!=9||!isPadSize(row.target)||!preview.complete)return;
    if(!preview.root&&caller==previewRootCaller.load()&&named(pane,"RootPane")&&dataPtr(info)&&mapped(info)) {
        preview.root=pane;preview.rootInfo=info;preview.normal=preview.bg=false;
        ++previewRoots;
        return;
    }
    if(preview.root&&info==preview.rootInfo&&visiblePane(pane)) {
        if(!preview.normal&&named(pane,"N_NormalMode_00"))preview.normal=true;
        if(!preview.bg&&named(pane,"Nt_GamePadBG_00"))preview.bg=true;
    }
}
static PreviewArgs takePreview(void* p,void* drawInfo,uintptr_t caller) {
    PreviewArgs args{};
    if(!previewMode.load()||previewMode.load()==textureRouteMode||state!=recording||!drcInterest.load()||replayOwner.load()||
       caller!=previewTextCaller.load()||lock.test_and_set())return args;
    const uintptr_t pane=reinterpret_cast<uintptr_t>(p),info=reinterpret_cast<uintptr_t>(drawInfo);
    const auto tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
    if(state!=recording||!preview.complete||!preview.root||preview.rootInfo!=info||
       tid!=preview.owner||preview.epoch!=generation||!preview.normal||!preview.bg||
       !named(pane,"T_Text_00")||!visiblePane(pane)) {lock.clear();return args;}
    const auto textSlots=drawSlots(pane);
    if(!textSlots.valid||textSlots.delta||textSlots.selfDelta||textSlots.draw!=paneEntry.address||
       textSlots.drawSelf!=previewTextSelf) {++previewSkipGuard;lock.clear();return args;}
    preview.complete=false;preview.root=0; // replace at most one text draw per fresh TV/DRC pair
    const auto mode=previewMode.load();
    auto* layout=currentLayout(tid);
    if(!preview.normal||!preview.bg||!layout||layout->pass!=9||layout->step!=1||
       !isPadSize(layout->target)||OSGetTime()-preview.finished>OSMillisecondsToTicks(100)||
       !mode||!dataPtr(info)||!mapped(info)) {
        ++previewSkipGuard;lock.clear();return args;
    }
    ++previewBackgrounds;
    // Validate the live U-King screen, name, visibility, version and same-frame source pointers.
    const auto ui=inspectUI();
    if(!ui.modeOK||ui.mapMode!=0){++previewSkipMode;lock.clear();return args;}
    const auto ms=drawSlots(ui.map.ptr),is=drawSlots(ui.icon.ptr);
    if(!ui.map.nameOK||!ui.icon.nameOK||ui.map.ptr!=preview.map||ui.icon.ptr!=preview.icon||
       !visiblePane(ui.map.ptr)||!visiblePane(ui.icon.ptr)||!ms.valid||!is.valid||
       ms.delta||is.delta||ms.draw!=paneEntry.address||is.draw!=paneEntry.address) {
        ++previewSkipGuard;lock.clear();return args;
    }
    // Optional third trial: compare the just-used AppMap DrawInfo, from the same frame and thread.
    const uintptr_t replayInfo=mode==3?preview.mapInfo:info;
    if(!dataPtr(replayInfo)||!mapped(replayInfo)){++previewSkipGuard;lock.clear();return args;}
    args={preview.map,preview.icon,replayInfo,mode};
    lock.clear();
    return args;
}
static bool beginCapturePane(void* pane) {
    const auto p=reinterpret_cast<uintptr_t>(pane);
    if(previewMode.load()!=textureRouteMode||state!=recording||!p||p!=capturePane.load())return false;
    const auto tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
    uintptr_t free=0;
    return tid&&captureOwner.compare_exchange_strong(free,tid);
}
static void captureSource(const GX2Texture* tex,uintptr_t caller) {
    // Called under capture lock, after exact 192x192 candidate filter and while native texture is live.
    if(previewMode.load()!=textureRouteMode||caller!=captureTextureCaller||!tex)return;
    const auto tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
    auto* row=currentLayout(tid);
    if(!row||row->step!=1||row->pass!=8||preview.owner!=tid||preview.epoch!=generation)return;
    uintptr_t pane=0;
    if(traceOwner.load()==tid)pane=tracePane.load();
    else if(captureOwner.load()==tid)pane=capturePane.load();
    if(!pane||!named(pane,"P_MapCapture_00")||!visiblePane(pane))return;
    const auto slots=drawSlots(pane);
    if(!slots.valid||slots.delta||slots.draw!=paneEntry.address)return;
    capturePane=pane;
    sourceDesc=*tex; // copy the small CPU descriptor only; texture image remains owned by the game
    preview.captured=true;++sourceUpdates;
}
static bool prepareSwap(void* p,void* drawInfo,uintptr_t caller) {
    if(previewMode.load()!=textureRouteMode||state!=recording||swapOwner.load()||
       caller!=previewTextCaller.load())return false;
    const auto owner=routeDrcOwner.load(std::memory_order_relaxed);
    if(!owner)return false;
    const auto pane=reinterpret_cast<uintptr_t>(p),info=reinterpret_cast<uintptr_t>(drawInfo);
    const auto known=routeBgPane.load(std::memory_order_relaxed);
    if(known&&known!=pane)return false;
    if(owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||pad.used||
       !dataPtr(info)||!mapped(info)||!named(pane,"Nt_GamePadBG_00")||!visiblePane(pane))return false;
    const auto v=drawSlots(pane);
    if(!v.valid||v.delta||v.selfDelta||v.draw!=paneEntry.address||v.drawSelf!=backgroundSelf) {
        ++swapGuard;return false;
    }
    routeBgPane=pane;pad.seenBg=true;++routeBgCalls;
    const auto ui=inspectUI();
    if(!ui.modeOK||ui.mapMode!=0){++routeModeSkip;return false;}
    if(!ui.map.nameOK||!ui.icon.nameOK){++routeIdentitySkip;return false;}
    if(liveRoute&&(watchedMap.load()!=ui.map.ptr||watchedIcon.load()!=ui.icon.ptr)) {
        watchedMap=ui.map.ptr;watchedIcon=ui.icon.ptr;
        ++routeIdentitySkip;return false; // next TV publication carries the refreshed UI identity
    }
    if(routeSourceLock.test_and_set()){++routeBusy;return false;}
    // Reuse the latest completed TV source across DRC callbacks, never across a capture/session.
    const auto now=OSGetTime();
    if(!published.serial||published.epoch!=pad.epoch||!published.desc.surface.image) {
        ++routeNoSource;routeSourceLock.clear();return false;
    }
    if(now<published.tick||now-published.tick>OSMillisecondsToTicks(120)){
        ++routeExpired;routeSourceLock.clear();return false;
    }
    if(published.map!=ui.map.ptr||published.icon!=ui.icon.ptr) {
        ++routeIdentitySkip;routeSourceLock.clear();return false;
    }
    const uintptr_t sourcePane=published.pane;
    const unsigned serial=published.serial;
    swapDesc=published.desc;
    routeSourceLock.clear();
    // Fresh source identity and exact native picture; do not retain stale pointers on title/UI transitions.
    if(!named(sourcePane,"P_MapCapture_00")||!visiblePane(sourcePane)||
       previewMode.load()!=textureRouteMode||state!=recording) {
        ++routeIdentitySkip;return false;
    }
    if(serial==lastUsedSerial)++routeReuse;
    lastUsedSerial=serial;
    pad.info=info;pad.used=true;pad.swapped=false;
    didBind=false;++swapPrepared;swapOwner=owner;replayOwner=owner;
    if(drcCollecting()) {
        auto& r=drcSample;r.picture=true;r.pane=pane;r.info=info;r.caller=caller;r.before=r.gpu;
        r.paneRead=readGeoWords(pane,r.paneWords,sizeof r.paneWords/sizeof r.paneWords[0]);
        r.infoRead=readGeoWords(info,r.infoWords,sizeof r.infoWords/sizeof r.infoWords[0]);
        r.source=swapDesc;
    }
    return true;
}
static const GX2Texture* chooseBackgroundTexture(const GX2Texture* tex,uint32_t unit,uintptr_t caller) {
    const auto owner=swapOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||!tex||
       state!=recording||previewMode.load()!=textureRouteMode)return tex;
    ++bgBinds;
    if(drcPictureActive()) {
        auto& r=drcSample;
        if(r.bindCount<sizeof r.binds/sizeof r.binds[0])r.binds[r.bindCount++]={unit,caller,*tex};
        else ++r.bindOverflow;
    }
    if(unit)return tex;
    ++bgUnit0;
    if(didBind.load()||!tex->surface.image||!tex->surface.width||!tex->surface.height||
       tex->surface.width>8192||tex->surface.height>8192)return tex;
    originalW=tex->surface.width;originalH=tex->surface.height;
    originalImage=reinterpret_cast<uintptr_t>(tex->surface.image);originalCaller=caller;
    didBind=true;++swapBinds;
    return &swapDesc;
}
static void finishSwap(void* drawInfo) {
    const auto owner=routeDrcOwner.load(std::memory_order_relaxed);
    const bool bound=didBind.load();
    if(drcPictureActive())drcSample.bound=bound;
    replayOwner=0;swapOwner=0;
    if(bound) {
        ++swapReturned;
        if(owner&&owner==reinterpret_cast<uintptr_t>(OSGetCurrentThread())&&
           pad.info==reinterpret_cast<uintptr_t>(drawInfo)&&state==recording)
            pad.swapped=true;
    }
}
static bool suppressText(void* p,void* drawInfo,uintptr_t caller) {
    if(previewMode.load()!=textureRouteMode||state!=recording||caller!=previewTextCaller.load())return false;
    const auto owner=routeDrcOwner.load(std::memory_order_relaxed);
    if(!owner)return false;
    const auto pane=reinterpret_cast<uintptr_t>(p),info=reinterpret_cast<uintptr_t>(drawInfo);
    const auto known=routeTextPane.load(std::memory_order_relaxed);
    if(known&&known!=pane)return false;
    if(owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||!pad.swapped||pad.info!=info||
       !named(pane,"T_Text_00")||!visiblePane(pane))return false;
    const auto v=drawSlots(pane);
    const bool hide=v.valid&&!v.delta&&!v.selfDelta&&v.draw==paneEntry.address&&v.drawSelf==previewTextSelf;
    if(hide){
        routeTextPane=pane;pad.swapped=false;++textSuppressed;
        if(drcCollecting())drcSample.textHidden=true;
        // This frame already sampled the live map and suppressed stock text.
        // Touch permission follows the proven draw; there is no additional UI draw.
        if(liveRoute&&touchZoomEnabled) {pad.touchMapReady=true;touchMapTick=uint32_t(OSGetTime());}
    }
    return hide;
}
static void copyPaneName(char (&out)[25],uintptr_t pane) {
    out[0]=0;
    if(!dataPtr(pane))return;
    for(unsigned i=0;i<24;++i) {
        auto a=pane+0x80+i;
        if((i==0||(a&3u)==0)&&!mapped(a))break;
        unsigned c=*reinterpret_cast<const volatile unsigned char*>(a);
        if(!c)break;
        out[i]=c>=32&&c<127?char(c):'?';out[i+1]=0;
    }
}
// One native callback tree per map mode. Parent IDs are the live call ancestry, not guessed offsets.
struct FeatureVisit {
    bool active=false;
    unsigned previous=featureNone;
    FeatureVisit(void* p,void* info,uintptr_t caller) {
        const auto owner=featureOwner.load(std::memory_order_relaxed);
        if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return;
        auto& f=features[featureMode];
        previous=featureCurrent;active=true;
        if(f.paneCount>=featurePaneMax){++f.paneOverflow;featureCurrent=featureNone;return;}
        featureCurrent=f.paneCount++;
        auto& row=f.panes[featureCurrent];row={};
        row.pane=reinterpret_cast<uintptr_t>(p);row.info=reinterpret_cast<uintptr_t>(info);
        row.caller=caller;row.parent=previous;
        copyPaneName(row.name,row.pane);
        if(dataPtr(row.pane)) {
            readWord(row.pane+0x44,row.attrs);
            readWord(row.pane+0x1C,row.x);readWord(row.pane+0x20,row.y);
            readWord(row.pane+0x34,row.sx);readWord(row.pane+0x38,row.sy);
        }
    }
    ~FeatureVisit(){if(active)featureCurrent=previous;}
};
static void featureTexture(const GX2Texture* t,uint32_t unit,uintptr_t caller) {
    const auto owner=featureOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||
       featureCurrent==featureNone||!t)return;
    auto& f=features[featureMode];
    if(f.bindCount>=featureBindMax){++f.bindOverflow;return;}
    const auto& x=t->surface;
    f.binds[f.bindCount++]={featureCurrent,unit,unsigned(x.format),unsigned(x.tileMode),x.pitch,
                           caller,metadata(x),featureTarget};
}
static void featureColor(const GX2ColorBuffer* b) {
    const auto owner=featureOwner.load(std::memory_order_relaxed);
    if(owner&&owner==reinterpret_cast<uintptr_t>(OSGetCurrentThread())&&b)featureTarget=metadata(b->surface);
}
static void traceCandidate(const GX2Surface& surf,uintptr_t caller) {
    const auto tid=traceOwner.load(std::memory_order_relaxed);
    if(!tid||tid!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return;
    const auto pane=tracePane.load(std::memory_order_relaxed);
    for(unsigned i=0;i<traceUsed;++i)if(bindPanes[i].pane==pane&&bindPanes[i].caller==caller){
        ++bindPanes[i].count;bindPanes[i].source=metadata(surf);return;
    }
    if(traceUsed>=sizeof bindPanes/sizeof bindPanes[0]){++traceOverflow;return;}
    auto& r=bindPanes[traceUsed++];r={};r.pane=pane;r.caller=caller;r.source=metadata(surf);r.count=1;
    copyPaneName(r.name,pane);
}
static void observePane(void* p,void* drawInfo,uintptr_t caller) {
    const auto pane=reinterpret_cast<uintptr_t>(p);
    const unsigned kind=(pane==watchedMap.load()&&pane)?1:(pane==watchedIcon.load()&&pane)?2:0;
    if(!kind&&!drcInterest.load())return;
    if(lock.test_and_set()){++drops;return;}
    if(state!=recording){lock.clear();return;}
    const auto tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
    LayoutRecord* layout=currentLayout(tid);
    if(!layout){lock.clear();return;}
    previewObserve(kind,pane,reinterpret_cast<uintptr_t>(drawInfo),caller,tid,*layout);
    if(!kind) {
        if(layout->step!=1||!isPadSize(layout->target)||layout->drcSamples>=maxDrcSamplesPerPass) {
            lock.clear();return;
        }
        ++layout->drcSamples;++current.drcPaneSamples;
    } else if(kind==1)++current.mapDraws;
    else ++current.iconDraws;
    unsigned i=0;
    for(;i<paneUsed;++i) {
        const auto& r=paneRows[i];
        if(r.kind==kind&&r.step==layout->step&&r.pass==layout->pass&&r.pane==pane&&r.caller==caller)break;
    }
    if(i==paneUsed) {
        if(paneUsed==maxPaneRows){++paneOverflow;lock.clear();return;}
        auto& r=paneRows[paneUsed++];r={};
        r.kind=kind;r.step=layout->step;r.pass=layout->pass;r.w=layout->target.w;r.h=layout->target.h;
        r.pane=pane;r.caller=caller;
        copyPaneName(r.name,pane);r.slots=drawSlots(pane);
    }
    auto& r=paneRows[i];++r.count;
    r.info=reinterpret_cast<uintptr_t>(drawInfo);
    r.infoValid=dataPtr(r.info)&&mapped(r.info);
    readWord(pane+0x44,r.attrs);
    lock.clear();
}
static void begin(unsigned requested=0) {
    if(lock.test_and_set())return;
    if(state==idle) {
        if(requested==0&&!ensureFeatureBuffer()){lock.clear();return;}
        used=0; drops=0; current={}; lastTarget={}; callerUsed=callerOverflow=0;
        layoutUsed=layoutOverflow=layoutReadFailures=scopeMisses=0;
        paneUsed=paneOverflow=0;
        previewMode=0;preview={};previewRequest=requested;previewArmed=previewCancelled=0;
        previewTVFrames=previewPairs=previewRoots=previewBackgrounds=previewSkipMode=previewSkipGuard=0;
        previewAttempts=previewMapReturned=previewIconReturned=0;
        replayBinds=replayUnit0=replayCandidates=replayTargets=replayDraws=replayIndexed=replayImmediate=replayLists=replayDirectLists=0;
        traceFrames=traceUsed=traceOverflow=0;
        featureLastMode=featureNone;featureStable=0;featureCurrent=featureNone;
        for(unsigned i=0;i<2;++i){
            featureDone[i]=false;
            if(features) {
                features[i].paneCount=features[i].bindCount=features[i].paneOverflow=features[i].bindOverflow=features[i].seen=0;
                features[i].map=features[i].icon=0;features[i].target={};features[i].pass=0;
            }
        }
        capturePane=0;sourceDesc={};sourceUpdates=0;swapPrepared=swapGuard=textSuppressed=0;
        publishedCount=publishBusy=routePasses=routeBgCalls=routeNoSource=routeExpired=routeBusy=routeModeSkip=routeIdentitySkip=routeReuse=0;
        routeBgPane=routeTextPane=0;lastUsedSerial=0;sourceMisses=bgMisses=0;
        liveRoute=false;
        if(!routeSourceLock.test_and_set()){published={};routeSourceLock.clear();}
        bgBinds=bgUnit0=swapBinds=swapReturned=0;originalW=originalH=0;originalImage=originalCaller=0;
        ++generation;
        collectModules();
        checkSwitch=checkAddress(translateText(switchSite),true);
        checkCreation=checkAddress(translateText(creationSite),true);
        checkMapUpdate=checkAddress(translateText(0x02F5F8A4),false);
        checkLayout=checkAddress(translateText(layoutSite),true);
        checkGlobal=checkAddress(translateData(screenMgrGlobal),false);
        checkControl=checkAddress(reinterpret_cast<uintptr_t>(&controlWord),true);
        switchWord=checkSwitch.word;creationWord=checkCreation.word;
        verified=checkSwitch.read&&checkCreation.read&&switchWord==switchExpected&&creationWord==creationExpected;
        selectDataRoots();
        if(!layoutRegistered) {
            auto ui=inspectUI();
            if(!verified)layoutReason="signature-mismatch";
            else if(!ui.icon.nameOK||!ui.map.nameOK||!ui.modeOK||ui.mapMode>1)layoutReason="UI-not-ready";
            else if(!checkLayout.read||!checkLayout.physical)layoutReason="entry-unreadable";
            // Patcher relocates one instruction. Only a known-safe standard PPC prologue is allowed.
            else if(!safePrologue(checkLayout.word))layoutReason="unsupported-entry-word";
            else {
                layoutOriginalWord=checkLayout.word;
                installLayout();
            }
        }
        const auto ui=inspectUI();
        watchedMap=ui.map.nameOK?ui.map.ptr:0;
        watchedIcon=ui.icon.nameOK?ui.icon.ptr:0;
        mapSlots=ui.map.nameOK?drawSlots(ui.map.ptr):DrawSlots{};
        iconSlots=ui.icon.nameOK?drawSlots(ui.icon.ptr):DrawSlots{};
        paneEntry=checkAddress(translateText(paneDrawSite),true);
        if(!paneRegistered) {
            if(!layoutActive) paneReason="layout-inactive";
            else if(!ui.icon.nameOK||!ui.map.nameOK) paneReason="pane-names-unverified";
            else if(!paneEntry.read||!paneEntry.physical) paneReason="entry-unreadable";
            else if((!mapSlots.valid||mapSlots.draw!=paneEntry.address)&&
                    (!iconSlots.valid||iconSlots.draw!=paneEntry.address)) paneReason="no-matching-vtable-slot";
            else if(!safePrologue(paneEntry.word)) paneReason="unsupported-entry-word";
            else {
                paneOriginalWord=paneEntry.word;
                installPane();
            }
        }
        previewRootCaller=translateText(0x03C54500u)+4; // verified DRC RootPane caller, 0.0.54
        previewTextCaller=translateText(0x03C4ABA0u)+4; // verified Pane::Draw child caller, 0.0.54
        markerCutCaller=translateText(0x03A34D78u)+4; // verified actual native cut-pane caller in 0.0.63
        previewTextSelf=translateText(0x03C4CB34u); // verified DRC text virtual DrawSelf, 0.0.54
        backgroundSelf=translateText(0x03C486A0u); // verified native picture DrawSelf, 0.0.54
        captureTextureCaller=translateText(0x03C5815Cu)+4; // verified P_MapCapture_00 bind, 0.0.57
        if(requested&&layoutActive&&paneActive&&verified&&ui.map.nameOK&&ui.icon.nameOK&&ui.modeOK&&
           mapSlots.valid&&iconSlots.valid&&mapSlots.delta==0&&iconSlots.delta==0&&
           mapSlots.draw==paneEntry.address&&iconSlots.draw==paneEntry.address&&
           previewRootCaller.load()>4&&previewTextCaller.load()>4&&previewTextSelf) {
            if(requested!=textureRouteMode)installMetrics();
            previewArmed=requested;previewMode=requested;
        }
        if(requested==textureRouteMode&&!previewArmed){lock.clear();return;}
        liveRoute=requested==textureRouteMode;
        start=OSGetTime(); next=start+OSMillisecondsToTicks(500);
        state=recording;
    }
    lock.clear();
}
static void target(const GX2ColorBuffer* b,GX2RenderTarget slot) {
    if(state!=recording || !b || unsigned(slot)!=0)return;
    if(!liveRoute)featureColor(b);
    else if(markerOwner.load(std::memory_order_relaxed))markerColor(b);
    // Mode 4 uses the actual layout pass target; the expensive global last-bind heuristic is unnecessary.
    if(previewMode.load()==textureRouteMode)return;
    if(insideReplay())++replayTargets;
    if(lock.test_and_set()){++drops;return;}
    if(state==recording)lastTarget=metadata(b->surface);
    lock.clear();
}
static void texture(const GX2Texture* t,uint32_t unit,uintptr_t caller) {
    if(state!=recording||!t)return;
    const bool live=liveRoute.load();
    if(!live)featureTexture(t,unit,caller);
    // Normal live route has no per-texture marker instrumentation.
    if(live&&(unit||caller!=captureTextureCaller||(!captureOwner.load()&&!traceOwner.load())))return;
    const bool replay=!live&&insideReplay();
    if(replay){++replayBinds;if(!unit)++replayUnit0;}
    if(unit)return;
    auto& s=t->surface;
    if(s.width!=192||s.height!=192||unsigned(s.format)!=0x19||
       s.pitch!=192||s.depth!=1||unsigned(s.aa)||!s.image||
       unsigned(s.tileMode)!=4||s.imageSize<147456)return;
    if(live) {
        if(lock.test_and_set())return;
        if(state==recording)captureSource(t,caller);
        lock.clear();return;
    }
    if(replay)++replayCandidates;
    if(lock.test_and_set()){++drops;return;}
    if(state==recording) {
        ++current.candidates;
        current.candidate=metadata(s);
        current.target=lastTarget;
        observeCaller(0,caller,lastTarget);
        associateLayout(lastTarget);
        traceCandidate(s,caller);
        captureSource(t,caller);
        if(lastTarget.h==480&&(lastTarget.w==854||lastTarget.w==864))++current.padTargets;
        else if(lastTarget.w>=1000)++current.tvTargets;
        else ++current.otherTargets;
    }
    lock.clear();
}
static void sample(OSTime now) {
    if(used>=maxRows){state=ready;return;}
    current.ms=unsigned(OSTicksToMilliseconds(now-start));
    current.ui=inspectUI();
    watchedMap=current.ui.map.nameOK?current.ui.map.ptr:0;
    watchedIcon=current.ui.icon.nameOK?current.ui.icon.ptr:0;
    rows[used++]=current;
    current={}; next=now+OSMillisecondsToTicks(500);
    if(used>=maxRows||now-start>=OSMillisecondsToTicks(10000))state=ready;
}
static void scan(const GX2ColorBuffer* b,GX2ScanTarget dst,uintptr_t caller) {
    if(state!=recording||!b||liveRoute)return;
    if(lock.test_and_set()){++drops;return;}
    if(state==recording) {
        if(dst==GX2_SCAN_TARGET_DRC){++current.drc;current.drcSurface=metadata(b->surface);observeCaller(2,caller,current.drcSurface);}
        else if(dst==GX2_SCAN_TARGET_TV){++current.tv;current.tvSurface=metadata(b->surface);observeCaller(1,caller,current.tvSurface);}
        auto now=OSGetTime();
        if(now>=next)sample(now);
    }
    lock.clear();
}
static void timeout() {
    if(state!=recording||liveRoute||lock.test_and_set())return;
    if(state==recording&&OSGetTime()-start>=OSMillisecondsToTicks(12000))sample(OSGetTime());
    lock.clear();
}
static void printSurface(FILE* f,const char* key,const Surface& s) {
    fprintf(f," %s=%ux%u@%08X",key,s.w,s.h,unsigned(s.image));
}
static void printPane(FILE* f,const char* key,const Pane& p) {
    fprintf(f," %s=%08X named=%u flags=%02X alpha=%02X x=%08X scaleX=%08X",
            key,unsigned(p.ptr),p.nameOK,(p.attrs>>24)&255,(p.attrs>>8)&255,p.xBits,p.scaleBits);
}
static void printCheck(FILE* f,const char* name,const AddressCheck& a) {
    fprintf(f,"ADDR %s ea=%08X valid=%u endValid=%u physical=%08X read=%u word=%08X\n",name,unsigned(a.address),a.validStart,a.validEnd,a.physical,a.read,a.word);
}
static void printSlots(FILE* f,const char* name,const DrawSlots& v) {
    fprintf(f," %s valid=%u vt=%08X delta=%08X draw=%08X selfDelta=%08X drawSelf=%08X",
            name,v.valid,v.vt,v.delta,v.draw,v.selfDelta,v.drawSelf);
}
static void printFeatures(FILE* out) {
    if(!features)return;
    for(unsigned mode=0;mode<2;++mode) {
        const auto& f=features[mode];
        fprintf(out,"FEATURE mode=%u captured=%u stablePasses=%u pass=%u panes=%u binds=%u paneOverflow=%u bindOverflow=%u map=%08X icon=%08X",
                mode,unsigned(featureDone[mode].load()),f.seen,f.pass,f.paneCount,f.bindCount,f.paneOverflow,f.bindOverflow,unsigned(f.map),unsigned(f.icon));
        printSurface(out,"layoutTarget",f.target);fputc('\n',out);
        if(!featureDone[mode])continue;
        // Keep the full nearby layout branch plus the ancestors of map-related panes.
        // This includes sibling markers/cursor/labels when they are children of that branch.
        bool roots[featurePaneMax]{},tree[featurePaneMax]{},keep[featurePaneMax]{};
        unsigned seeds=0;
        for(unsigned i=0;i<f.paneCount;++i) {
            const auto& p=f.panes[i];
            const bool match=(p.pane&&(p.pane==f.map||p.pane==f.icon))||
                strstr(p.name,"MapCapture")||strstr(p.name,"IconArea")||strstr(p.name,"Pa_Map");
            if(!match)continue;
            ++seeds;
            unsigned root=p.parent<i?p.parent:i;
            roots[root]=true;
            for(unsigned n=i;n<f.paneCount;) {
                keep[n]=true;unsigned parent=f.panes[n].parent;
                if(parent>=n)break;n=parent;
            }
        }
        // If no expected pane was observed, report all names to locate the correct pass.
        fprintf(out,"FEATURE_SELECTION mode=%u seeds=%u fallbackAll=%u\n",mode,seeds,unsigned(!seeds));
        for(unsigned i=0;i<f.paneCount;++i) {
            const auto& p=f.panes[i];
            tree[i]=roots[i]||(p.parent<i&&tree[p.parent]);
            keep[i]=keep[i]||tree[i]||!seeds;
        }
        unsigned printed=0,printedBinds=0;
        for(unsigned i=0;i<f.paneCount;++i) {
            if(!keep[i])continue;
            const auto& p=f.panes[i];
            const int owner=p.caller>=4?callerModule(p.caller-4):-1;
            const unsigned pc=owner>=0&&owner==mainModule?unsigned(0x02000000u+p.caller-4-modules[owner].text):0;
            fprintf(out,"FPANE mode=%u id=%u parent=%u name=%s ptr=%08X info=%08X linkPC=%08X attrs=%08X rawXY=%08X,%08X rawScale=%08X,%08X\n",
                mode,i,p.parent,p.name,unsigned(p.pane),unsigned(p.info),pc,p.attrs,p.x,p.y,p.sx,p.sy);
            ++printed;
        }
        for(unsigned i=0;i<f.bindCount;++i) {
            const auto& b=f.binds[i];if(b.pane>=f.paneCount||!keep[b.pane])continue;
            const int owner=b.caller>=4?callerModule(b.caller-4):-1;
            const unsigned pc=owner>=0&&owner==mainModule?unsigned(0x02000000u+b.caller-4-modules[owner].text):0;
            fprintf(out,"FTEX mode=%u pane=%u unit=%u fmt=%02X tile=%u pitch=%u linkPC=%08X",
                    mode,b.pane,b.unit,b.format,b.tile,b.pitch,pc);
            printSurface(out,"src",b.src);printSurface(out,"dst",b.dst);fputc('\n',out);
            ++printedBinds;
        }
        fprintf(out,"FEATURE_END mode=%u selectedPanes=%u selectedBinds=%u\n",mode,printed,printedBinds);
    }
}
static bool writeReport() {
    FILE* f=fopen("fs:/vol/external01/native-map-probe.txt","a");
    if(!f)f=fopen("sd:/native-map-probe.txt","a");
    if(!f)return false;
    fprintf(f,"\nBEGIN NativeMapProbe v0.0.66 title=%08X rows=%u dropped=%u\n",titleID,used,drops.load());
    fprintf(f,"SIGNATURE switch=%08X expected=%08X create=%08X expected=%08X verified=%u\n",
            switchWord,switchExpected,creationWord,creationExpected,unsigned(verified));
    fprintf(f,"LOADER count=%d listed=%u success=%u main=%d\n",loaderCount,moduleCount,loaderOK,mainModule);
    for(unsigned i=0;i<moduleCount;++i) {
        const auto& m=modules[i];
        fprintf(f,"MODULE %u name=%s text=%08X size=%08X offset=%08X data=%08X size=%08X offset=%08X read=%08X size=%08X offset=%08X\n",i,m.name,m.text,m.textSize,m.textOffset,m.data,m.dataSize,m.dataOffset,m.read,m.readSize,m.readOffset);
    }
    fprintf(f,"DATA primaryUI=%08X primaryMap=%08X altUI=%08X altMap=%08X\n",unsigned(uiRootEA),unsigned(mapRootEA),unsigned(altUiRootEA),unsigned(altMapRootEA));
    printCheck(f,"switch",checkSwitch);printCheck(f,"creation",checkCreation);
    printCheck(f,"mapUpdate",checkMapUpdate);printCheck(f,"layout",checkLayout);
    printCheck(f,"screenManager",checkGlobal);printCheck(f,"control",checkControl);
    fprintf(f,"CALLERS count=%u overflow=%u (LR is observed return address; may be wrapper/trampoline)\n",callerUsed,callerOverflow);
    for(unsigned i=0;i<callerUsed;++i) {
        const auto& c=callers[i];
        const char* kind=c.kind==0?"texture":c.kind==1?"TV":"DRC";
        fprintf(f,"CALL kind=%s lr=%08X count=%u last=%ux%u@%08X\n",kind,unsigned(c.lr),c.count,c.last.w,c.last.h,unsigned(c.last.image));
        if(c.lr>=4) {
            uintptr_t pc=c.lr-4;int mod=callerModule(pc);
            if(mod>=0)fprintf(f,"OWNER module=%s index=%d textOffset=%08X linkPC=%08X\n",modules[mod].name,mod,unsigned(pc-modules[mod].text),mod==mainModule?unsigned(0x02000000u+pc-modules[mod].text):0u);
            else fprintf(f,"OWNER unknown\n");
            printCheck(f,"caller-4",checkAddress(pc,false));
        }
    }
    fprintf(f,"LAYOUT status=%s active=%u result=%d originalWord=%08X rows=%u overflow=%u readFailures=%u scopeMisses=%u\n",
            layoutReason,unsigned(layoutActive),layoutPatchResult,layoutOriginalWord,layoutUsed,layoutOverflow,layoutReadFailures,scopeMisses);
    for(unsigned i=0;i<layoutUsed;++i) {
        const auto& p=layouts[i];
        fprintf(f,"PASS step=%u pass=%u calls=%u candidates=%u rb=%08X color=%08X",
                p.step,p.pass,p.count,p.candidates,unsigned(p.rb),unsigned(p.color));
        printSurface(f,"passTarget",p.target);printSurface(f,"lastBind",p.lastBind);
        fputc('\n',f);
    }
    printCheck(f,"paneDraw",paneEntry);
    fprintf(f,"PANEHOOK status=%s active=%u result=%d originalWord=%08X rows=%u overflow=%u",
            paneReason,unsigned(paneActive),panePatchResult,paneOriginalWord,paneUsed,paneOverflow);
    printSlots(f,"mapSlots",mapSlots);printSlots(f,"iconSlots",iconSlots);fputc('\n',f);
    for(unsigned i=0;i<paneUsed;++i) {
        const auto& p=paneRows[i];
        const char* kind=p.kind==1?"map":p.kind==2?"icon":"DRC";
        const int owner=p.caller>=4?callerModule(p.caller-4):-1;
        const unsigned linkPC=owner>=0&&owner==mainModule?unsigned(0x02000000u+p.caller-4-modules[owner].text):0;
        fprintf(f,"PANE kind=%s step=%u pass=%u target=%ux%u name=%s pane=%08X info=%08X infoValid=%u caller=%08X linkPC=%08X count=%u flags=%02X alpha=%02X",
                kind,p.step,p.pass,p.w,p.h,p.name,unsigned(p.pane),unsigned(p.info),p.infoValid,unsigned(p.caller),linkPC,p.count,(p.attrs>>24)&255,(p.attrs>>8)&255);
        printSlots(f,"slots",p.slots);fputc('\n',f);
    }
    fprintf(f,"PREVIEW requested=%u armed=%u cancelled=%u TVframes=%u sourcePairs=%u DRCroots=%u backgroundMatches=%u attempts=%u mapReturned=%u iconReturned=%u skipMode=%u skipGuard=%u\n",
            previewRequest,previewArmed,previewCancelled,previewTVFrames,previewPairs,previewRoots,previewBackgrounds,
            previewAttempts.load(),previewMapReturned.load(),previewIconReturned.load(),previewSkipMode,previewSkipGuard);
    fprintf(f,"TEXTURE_ROUTE sourcePane=%08X sourceUpdates=%u prepared=%u bgBinds=%u bgUnit0=%u bound=%u returned=%u textHidden=%u guard=%u original=%ux%u@%08X caller=%08X",
            unsigned(capturePane.load()),sourceUpdates,swapPrepared.load(),bgBinds.load(),bgUnit0.load(),swapBinds.load(),
            swapReturned.load(),textSuppressed.load(),swapGuard.load(),originalW.load(),originalH.load(),unsigned(originalImage.load()),unsigned(originalCaller.load()));
    printSurface(f,"source",metadata(sourceDesc.surface));fputc('\n',f);
    fprintf(f,"STABILITY published=%u publishBusy=%u drcPasses=%u backgroundCalls=%u reused=%u noSource=%u expired=%u sourceBusy=%u modeSkip=%u identitySkip=%u\n",
            publishedCount.load(),publishBusy.load(),routePasses.load(),routeBgCalls.load(),routeReuse.load(),
            routeNoSource.load(),routeExpired.load(),routeBusy.load(),routeModeSkip.load(),routeIdentitySkip.load());
    fprintf(f,"REPLAY metricsMask=%02X binds=%u unit0=%u candidates=%u targetChanges=%u draws=%u indexed=%u immediate=%u lists=%u directLists=%u\n",
            metricsMask,replayBinds.load(),replayUnit0.load(),replayCandidates.load(),replayTargets.load(),
            replayDraws.load(),replayIndexed.load(),replayImmediate.load(),replayLists.load(),replayDirectLists.load());
    fprintf(f,"BINDPANE frames=%u rows=%u overflow=%u (first 8 TV layout passes)\n",traceFrames,traceUsed,traceOverflow);
    for(unsigned i=0;i<traceUsed;++i) {
        const auto& r=bindPanes[i];
        fprintf(f,"BIND pane=%08X name=%s caller=%08X count=%u",unsigned(r.pane),r.name,unsigned(r.caller),r.count);
        printSurface(f,"source",r.source);fputc('\n',f);
    }
    printFeatures(f);
    fprintf(f,"NOTE mode 4 uses freshest completed source (120ms max, same UI identity/capture) in native GamePad background; no last-bind heuristic or GPU draw diagnostics\n");
    fprintf(f,"NOTE DRC pane sampling is bounded to the first 32 calls per layout pass/target; not a count of all DRC draws\n");
    fprintf(f,"NOTE layout association is same-thread callback scope, not GPU execution proof\n");
    fprintf(f,"NOTE bind target is last observed slot-0 binding, not proof of actual execution target (display lists may defer draws)\n");
    for(unsigned i=0;i<used;++i) {
        const auto& r=rows[i];const auto& u=r.ui;
        fprintf(f,"ROW ms=%u TV=%u DRC=%u candidates=%u targetPad=%u targetWide=%u targetOther=%u",
                r.ms,r.tv,r.drc,r.candidates,r.padTargets,r.tvTargets,r.otherTargets);
        printSurface(f,"lastBindTarget",r.target); printSurface(f,"source",r.candidate);
        printSurface(f,"TV",r.tvSurface);printSurface(f,"DRC",r.drcSurface);
        fprintf(f," layoutCalls=%u HUD=%u layoutPad=%u layoutWide=%u layoutUnknown=%u scoped=%u hudCandidates=%u padCandidates=%u wideCandidates=%u",
                r.layoutCalls,r.layoutHUD,r.layoutPad,r.layoutWide,r.layoutUnknown,r.scopedCandidates,r.hudCandidates,r.padCandidates,r.wideCandidates);
        fprintf(f," mapDraws=%u iconDraws=%u drcPaneSamples=%u",r.mapDraws,r.iconDraws,r.drcPaneSamples);
        fprintf(f,"\n UI rootEA=%08X mapRootEA=%08X manager=%08X count=%u screen42=%08X mapMgr=%08X mode640=%u modeRead=%u",
                unsigned(u.rootEA),unsigned(u.mapRootEA),unsigned(u.manager),u.count,unsigned(u.screen),unsigned(u.mapManager),u.mapMode,u.modeOK);
        printPane(f,"icon",u.icon);printPane(f,"map",u.map);
        fputc('\n',f);
    }
    fprintf(f,"END NativeMapProbe v0.0.66\n");
    bool ok=fflush(f)==0&&!ferror(f);
    return fclose(f)==0&&ok;
}
static bool writeGeoReport() {
    if(!geoTrace)return false;
    FILE* out=fopen("fs:/vol/external01/native-map-geometry.txt","a");
    if(!out)out=fopen("sd:/native-map-geometry.txt","a");
    if(!out)return false;
    fprintf(out,"\nBEGIN NativeMapGeometry v0.0.66 title=%08X hooks=%02X moved=%u skipped=%u binds=%u targetMiss=%u guard=%u fault=%u panes=%u uniform=%u paneOverflow=%u uniformOverflow=%u\n",
            titleID,geoHooksMask,markerMoved.load(),markerSkipped.load(),markerBinds.load(),markerTargetMiss.load(),markerGuard.load(),markerFaults.load(),geoTrace->paneCount,geoTrace->uniformCount,geoTrace->paneOverflow,geoTrace->uniformOverflow);
    fprintf(out,"REBASE corrected=%u alreadyLocal=%u reject=%u\n",markerCorrected.load(),markerLocal.load(),markerReject.load());
    for(unsigned i=0;i<geoTrace->paneCount;++i) {
        const auto& r=geoTrace->panes[i];const auto& g=r.gpu;
        fprintf(out,"GEO frame=%u moved=%u name=%s pane=%08X info=%08X",r.frame,r.moved,r.name,unsigned(r.pane),unsigned(r.info));printSurface(out,"target",r.target);
        fprintf(out," vpSeen=%u viewport=%.3f,%.3f,%.3f,%.3f,%.3f,%.3f scSeen=%u scissor=%u,%u,%u,%u contextChanges=%u context=%08X\n",
            g.vpSeen,double(g.viewport[0]),double(g.viewport[1]),double(g.viewport[2]),double(g.viewport[3]),double(g.viewport[4]),double(g.viewport[5]),g.scSeen,g.scissor[0],g.scissor[1],g.scissor[2],g.scissor[3],g.contextChanges,unsigned(g.context));
        fprintf(out," PANEWORDS");for(unsigned w=0;w<r.paneRead;++w)fprintf(out," %02X:%08X",w*4,r.paneWords[w]);fputc('\n',out);
        fprintf(out," INFOWORDS");for(unsigned w=0;w<r.infoRead;++w)fprintf(out," %02X:%08X",w*4,r.infoWords[w]);fputc('\n',out);
    }
    for(unsigned i=0;i<geoTrace->uniformCount;++i) {
        const auto& r=geoTrace->uniforms[i];
        fprintf(out,"UNIFORM frame=%u moved=%u pane=%08X block=%u offset=%u requested=%u words=%u",r.frame,r.moved,unsigned(r.pane),r.block,r.offset,r.requested,r.copied);
        for(unsigned w=0;w<r.copied;++w)fprintf(out," %08X",r.words[w]);fputc('\n',out);
    }
    fprintf(out,"END NativeMapGeometry v0.0.66\n");bool ok=fflush(out)==0&&!ferror(out);return fclose(out)==0&&ok;
}
static void printDrcGpu(FILE* f,const MarkerGpuState& g) {
    fprintf(f," vpSeen=%u viewport=%.3f,%.3f,%.3f,%.3f,%.3f,%.3f scSeen=%u scissor=%u,%u,%u,%u contextChanges=%u context=%08X",
            g.vpSeen,double(g.viewport[0]),double(g.viewport[1]),double(g.viewport[2]),double(g.viewport[3]),double(g.viewport[4]),double(g.viewport[5]),
            g.scSeen,g.scissor[0],g.scissor[1],g.scissor[2],g.scissor[3],g.contextChanges,unsigned(g.context));
}
static void printDrcTexture(FILE* f,const GX2Texture& t) {
    const auto& s=t.surface;
    fprintf(f," size=%ux%u image=%08X pitch=%u format=%u tile=%u alignment=%u swizzle=%08X bytes=%u compMap=%08X",
            s.width,s.height,unsigned(reinterpret_cast<uintptr_t>(s.image)),s.pitch,unsigned(s.format),unsigned(s.tileMode),s.alignment,s.swizzle,s.imageSize,t.compMap);
    fprintf(f," desc");
    for(unsigned i=0;i<sizeof t/4;++i){uint32_t w=0;memcpy(&w,reinterpret_cast<const uint8_t*>(&t)+i*4,4);fprintf(f," %08X",w);}
    fputc('\n',f);
}
static bool writeDrcReport() {
    FILE* f=fopen("fs:/vol/external01/native-drc-controls.txt","a");
    if(!f)f=fopen("sd:/native-drc-controls.txt","a");
    if(!f)return false;
    const auto& r=drcSample;
    fprintf(f,"\nBEGIN DrcControls v0.0.72 title=%08X hooks=%02X metrics=%02X pane=%08X info=%08X caller=%08X bound=%u hidden=%u",
            titleID,drcProbeHooksMask,metricsMask,unsigned(r.pane),unsigned(r.info),unsigned(r.caller),unsigned(r.bound),unsigned(r.textHidden));
    printSurface(f,"target",r.target);fputc('\n',f);
    fprintf(f,"BEFORE");printDrcGpu(f,r.before);fputc('\n',f);
    fprintf(f,"ENDSTATE");printDrcGpu(f,r.gpu);fputc('\n',f);
    fprintf(f,"PANEWORDS");for(unsigned i=0;i<r.paneRead;++i)fprintf(f," %02X:%08X",i*4,r.paneWords[i]);fputc('\n',f);
    fprintf(f,"INFOWORDS");for(unsigned i=0;i<r.infoRead;++i)fprintf(f," %02X:%08X",i*4,r.infoWords[i]);fputc('\n',f);
    fprintf(f,"SOURCE");printDrcTexture(f,r.source);
    for(unsigned i=0;i<r.bindCount;++i){const auto& b=r.binds[i];fprintf(f,"BIND unit=%u caller=%08X",b.unit,unsigned(b.caller));printDrcTexture(f,b.desc);}
    for(unsigned i=0;i<r.uniformCount;++i){
        const auto& u=r.uniforms[i];fprintf(f,"UNIFORM offset=%u count=%u copied=%u",u.offset,u.count,u.copied);
        for(unsigned j=0;j<u.copied;++j)fprintf(f," %08X",u.words[j]);fputc('\n',f);
    }
    for(unsigned i=0;i<r.drawCount;++i){
        const auto& d=r.draws[i];fprintf(f,"DRAW kind=%u mode=%u count=%u offset=%u instances=%u data=%08X",d.kind,d.mode,d.count,d.offset,d.instances,unsigned(d.data));
        printDrcGpu(f,d.gpu);fputc('\n',f);
    }
    fprintf(f,"END DrcControls bindOverflow=%u uniformOverflow=%u drawOverflow=%u\n",r.bindOverflow,r.uniformOverflow,r.drawOverflow);
    bool ok=fflush(f)==0&&!ferror(f);return fclose(f)==0&&ok;
}
static int writer(int,const char**) {
    while(!stop) {
        unsigned drcExpected=drcReady;
        if(drcProbeState.compare_exchange_strong(drcExpected,drcWriting)) {
            const unsigned result=writeDrcReport()?1u:2u;
            drcProbeMessage=result;drcProbeState=drcIdle;
        }
        unsigned geoExpected=2;
        if(geoState.compare_exchange_strong(geoExpected,3)) {
            const unsigned result=writeGeoReport()?1u:2u;
            releaseGeoTrace();geoMessage=result;
        }
        unsigned expected=ready;
        if(!featureOwner.load()&&state.compare_exchange_strong(expected,saving)) {
            const unsigned result=writeReport()?1u:2u;
            releaseFeatureBuffer();
            message=result;state=idle;
        }
        OSSleepTicks(OSMillisecondsToTicks(25));
    }
    return 0;
}
static bool install();
static bool installDiagnostics();
static bool installTargetHook();
static bool installMarkerModelHook();
static bool installDrcProbeHooks();
static bool ensureWorker() {
    if(workerRunning)return true;
    stop=false;
    workerRunning=OSCreateThread(&worker,writer,0,nullptr,stack+sizeof stack,sizeof stack,20,OS_THREAD_ATTRIB_AFFINITY_ANY);
    if(workerRunning)OSResumeThread(&worker);
    return workerRunning;
}
static void settleLiveStop() {
    if(state!=stopping||lock.test_and_set())return;
    bool busy=routeTvOwner.load()||routeDrcOwner.load()||traceOwner.load()||captureOwner.load()||swapOwner.load()||replayOwner.load();
    for(auto& slot:scopes)if(slot.owner.load())busy=true;
    if(!busy){liveRoute=false;state=idle;}
    lock.clear();
}
static void remove() {
    if(!patcherReady)return;
    unsigned n=0;
    PatchedFunctionHandle retry[24]{};
    while(hookCount) {
        auto h=handles[--hookCount];
        if(FunctionPatcher_RemoveFunctionPatch(h)!=FUNCTION_PATCHER_RESULT_SUCCESS)retry[n++]=h;
    }
    while(n)handles[hookCount++]=retry[--n];
    if(!hookCount){FunctionPatcher_DeInitLibrary();patcherReady=false;layoutRegistered=false;layoutActive=false;paneRegistered=false;paneActive=false;metricsTried=false;metricsMask=0;diagTried=diagReady=targetTried=targetReady=geoHooksTried=false;geoHooksMask=0;drcProbeHooksTried=false;drcProbeHooksMask=0;}
}
static void finish() {
    enabled=false;previewMode=0;markerTrial=false;touchZoomEnabled=false;touchMapTick=0;
    remove();
    if(!session)return;
    session=false;
    if(workerRunning){stop=true;OSJoinThread(&worker,nullptr);workerRunning=false;}
    // Do not reclaim a table still owned by a native callback during title teardown.
    if(!featureOwner.load())releaseFeatureBuffer();
    if(!markerOwner.load())releaseGeoTrace();
    if(notifyReady)NotificationModule_DeInitLibrary();
    notifyReady=false;
}
}

ON_APPLICATION_START() {
    using namespace native;
    auto id=OSGetTitleID();
    if(id!=0x00050000101C9300ULL&&id!=0x00050000101C9400ULL&&id!=0x00050000101C9500ULL)return;
    if(session)return;
    session=true;
    titleID=unsigned(id);
    notifyReady=NotificationModule_InitLibrary()==NOTIFICATION_MODULE_RESULT_SUCCESS;
    if(!install()){note("Native Map: hook setup failed");finish();return;}
    state=idle;message=0;latched=0;stop=false;liveRoute=false;
    markerTrial=false;markerDone=false;markerCache={};geoMessage=0;zoomManager=0;zoomExpected=-1;zoomGate.clear();
    touchGate.clear();touchDown=false;touchDrain=false;touchZoomEnabled=false;touchMapTick=0;
    drcProbeState=drcIdle;drcProbeMessage=0;drcProbeArmedTick=0;drcProbeOwner=0;
    layoutReason="not-attempted";layoutOriginalWord=0;layoutPatchResult=0;
    paneReason="not-attempted";paneOriginalWord=0;panePatchResult=0;
    enabled=true;
    note("Native Map 72: TV+Y Slate, TV+ZR controls probe",3.0f);
}
ON_APPLICATION_REQUESTS_EXIT(){native::enabled=false;}
ON_APPLICATION_ENDS(){native::finish();}
DEINITIALIZE_PLUGIN(){native::finish();}

DECL_FUNCTION(void,GX2SetColorBuffer,const GX2ColorBuffer* b,GX2RenderTarget slot) {
    if(native::enabled)native::target(b,slot);
    real_GX2SetColorBuffer(b,slot);
}
DECL_FUNCTION(void,GX2SetPixelTexture,const GX2Texture* t,uint32_t unit) {
    const auto caller=reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    const GX2Texture* actual=t;
    if(native::enabled) {
        actual=native::chooseBackgroundTexture(t,unit,caller);
        native::texture(actual,unit,caller);
    }
    real_GX2SetPixelTexture(actual,unit);
}
DECL_FUNCTION(void,GX2CopyColorBufferToScanBuffer,const GX2ColorBuffer* b,GX2ScanTarget dst) {
    if(native::enabled)native::scan(b,dst,reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    real_GX2CopyColorBufferToScanBuffer(b,dst);
}
DECL_FUNCTION(int32_t,VPADRead,VPADChan chan,VPADStatus* buffers,uint32_t count,VPADReadError* error) {
    auto result=real_VPADRead(chan,buffers,count,error);
    using namespace native;
    if(!enabled||chan!=VPAD_CHAN_0||result<=0||!buffers||(error&&*error!=VPAD_READ_SUCCESS))return result;
    unsigned msg=message.exchange(0);
    if(msg)note(msg==1?"Native Map: native-map-probe.txt saved":"Native Map: SD write failed");
    timeout();settleLiveStop();
    const unsigned gm=geoMessage.exchange(0);if(gm)note(gm==1?"Native map geometry saved":"Native map geometry SD write failed",4.0f);
    const unsigned dm=drcProbeMessage.exchange(0);if(dm)note(dm==1?"native-drc-controls.txt saved":"DRC control probe SD write failed",4.0f);
    if(drcProbeState==drcArmed&&uint32_t(OSGetTime())-drcProbeArmedTick.load()>uint32_t(OSMillisecondsToTicks(5000))) {
        unsigned expected=drcArmed;
        if(drcProbeState.compare_exchange_strong(expected,drcIdle))note("DRC control probe timed out; retry in gameplay",3.0f);
    }
    if(markerDone.exchange(false)) {
        note("Native markers stopped by safety guard; live compass remains. TV+X to retry.",5.0f);
    }
    const bool wasSlate=liveRoute&&state==recording;
    const auto &p=buffers[0];
    const uint32_t held=p.hold|p.trigger;
    const bool tv=held&VPAD_BUTTON_TV;
    // Independent two-button chords avoid the TV+L shortcut used by other plugins.
    const uint32_t zoomButtons=state==recording&&liveRoute?
        (VPAD_BUTTON_UP|VPAD_BUTTON_DOWN|VPAD_BUTTON_A|VPAD_BUTTON_B|VPAD_BUTTON_ZR):0;
    const uint32_t action=tv?(held&(VPAD_BUTTON_Y|VPAD_BUTTON_X|zoomButtons)):0;
    const uint32_t pressed=action&~latched.exchange(action);
    if(pressed&VPAD_BUTTON_X) {
        if(state==idle) {
            if(installDiagnostics()&&ensureWorker()) {
                begin(0);
                if(state==recording)note("Native Map 72: feature probe 10s - open map",3.0f);
                else note("Native Map 72: probe unavailable - retry",3.0f);
            } else note("Native Map 72: diagnostic unavailable",3.0f);
        } else if(state==recording&&liveRoute) {
            if(markerTrial.exchange(false)) {
                note("Sheikah Slate U: markers OFF",2.0f);
            } else if(!markerOwner.load()&&installTargetHook()&&installMarkerModelHook()) {
                markerCache={};markerFrameIndex=0;markerDone=false;markerTrial=true;
                note("Sheikah Slate U: markers ON",2.0f);
            } else note("Sheikah Slate U: markers unavailable - retry",3.0f);
        }
    } else if((pressed&VPAD_BUTTON_Y)&&!(action&VPAD_BUTTON_X)) {
        if(state==idle) {
            // Install the two proven marker hooks only on demand, never during Aroma boot.
            const bool markers=installTargetHook()&&installMarkerModelHook();
            markerCache={};markerFrameIndex=0;markerMoved=markerSkipped=markerGuard=markerTargetMiss=markerBinds=markerFaults=0;
            markerCorrected=markerLocal=markerReject=0;markerDone=false;markerTrial=false;
            touchZoomEnabled=true;touchMapTick=0;
            begin(textureRouteMode);
            if(state==recording) {
                markerTrial=markers;
                note(markers?"Sheikah Slate U: map & markers ON":"Sheikah Slate U: compass ON (markers unavailable)",2.0f);
            } else note("Sheikah Slate U: not ready - retry in gameplay",3.0f);
        } else if(state==recording&&liveRoute) {
            // Restore auto only if we still own a native level, before
            // shutting off the live route. The flag itself is non-save.
            if(zoomManager&&!nativeZoomCommand(0,true))
                note("Native scale could not be restored; game owns it or flag unavailable",3.0f);
            touchZoomEnabled=false;touchMapTick=0;
            markerTrial=false;previewMode=0;state=stopping;
            note("Sheikah Slate U: OFF",2.0f);
        }
    } else if(state==recording&&liveRoute&&(pressed&zoomButtons)&&!(action&(VPAD_BUTTON_X|VPAD_BUTTON_Y))) {
        if(pressed&VPAD_BUTTON_ZR) {
            if(drcProbeState!=drcIdle)note("DRC control probe already running",2.0f);
            else if(installDrcProbeHooks()&&ensureWorker()) {
                drcProbeArmedTick=uint32_t(OSGetTime());drcProbeState=drcArmed;
                note("DRC control geometry: capturing one live map frame",2.0f);
            } else note("DRC control probe unavailable",3.0f);
        } else if(pressed&VPAD_BUTTON_B) {
            const bool enable=!touchZoomEnabled.load();
            touchZoomEnabled=enable;touchMapTick=0;
            note(touchZoomEnabled?"Slate touch zoom ON (test zones)":"Slate touch zoom OFF (touch capture remains ON)",2.0f);
        } else if(pressed&VPAD_BUTTON_A)nativeZoomCommand(0);
        else if((pressed&VPAD_BUTTON_UP)&&!(pressed&VPAD_BUTTON_DOWN))nativeZoomCommand(zoomInDirection,false,true);
        else if((pressed&VPAD_BUTTON_DOWN)&&!(pressed&VPAD_BUTTON_UP))nativeZoomCommand(zoomOutDirection,false,true);
    }
    routeSlateTouch(buffers,count<uint32_t(result)?count:uint32_t(result),wasSlate);
    if(action)for(uint32_t i=0;i<count&&i<uint32_t(result);++i) {
        buffers[i].hold&=~action;buffers[i].trigger&=~action;buffers[i].release&=~action;
    }
    return result;
}
DECL_FUNCTION(void,GameSceneLayout,void* userPtr,int* step) {
    native::LayoutToken token{};
    if(native::enabled&&native::state==native::recording)token=native::enterLayout(step);
    if(token.probeDrc)++native::drcInterest;
    real_GameSceneLayout(userPtr,step);
    native::previewFinishTV(token);
    if(token.markerTV)native::finishMarkerFrame();
    if(token.featureTV)native::finishFeature();
    if(token.routeDrc) {
        if(native::liveRoute) {
            if(native::pad.seenBg)native::bgMisses=0;
            else if(++native::bgMisses>=4){native::routeBgPane=0;native::routeTextPane=0;native::bgMisses=0;}
            if(native::pad.swapped)native::routeTextPane=0;
            if(!native::pad.touchMapReady)native::touchMapTick=0;
        }
        native::finishDrcProbe();
        native::routeDrcOwner=0;
    }
    if(token.previewTV&&native::liveRoute)native::routeTvOwner=0;
    if(token.traceTV){native::tracePane=0;native::traceOwner=0;}
    if(token.probeDrc)--native::drcInterest;
    native::leaveLayout(token);
}
DECL_FUNCTION(void,PaneDraw,void* pane,void* drawInfo) {
    const auto caller=reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    native::FeatureVisit featureVisit(pane,drawInfo,caller);
    native::MarkerVisit markerVisit(pane,drawInfo,caller);
    if(markerVisit.suppress)return; // the identical native branch already returned in the map capture this pass
    uintptr_t previous=0;
    const bool traced=native::traceEnter(reinterpret_cast<uintptr_t>(pane),previous);
    const bool sourceScope=native::beginCapturePane(pane);
    if(native::enabled&&native::state==native::recording&&!native::liveRoute)
        native::observePane(pane,drawInfo,caller);
    if(native::previewMode.load()==native::textureRouteMode&&native::enabled&&native::state==native::recording) {
        if(native::prepareSwap(pane,drawInfo,caller)) {
            real_PaneDraw(pane,drawInfo);
            native::finishSwap(drawInfo);
            if(sourceScope)native::captureOwner=0;
            native::traceLeave(traced,previous);
            return;
        }
        if(native::suppressText(pane,drawInfo,caller)) {
            if(sourceScope)native::captureOwner=0;
            native::traceLeave(traced,previous);
            return;
        }
    }
    // Instead of appending after the root, replace only its verified visible T_Text_00 call.
    // The rest of the GamePad native UI executes unmodified. No suppression unless all guards pass.
    if(native::previewMode.load()&&native::state==native::recording&&native::enabled) {
        const auto args=native::takePreview(pane,drawInfo,caller);
        if(args.map&&native::state==native::recording&&native::previewMode.load()) {
            ++native::previewAttempts;
            native::replayOwner=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
            auto* info=reinterpret_cast<void*>(args.info);
            real_PaneDraw(reinterpret_cast<void*>(args.map),info);
            ++native::previewMapReturned;
            if(args.mode==2&&native::previewMode.load()) {
                real_PaneDraw(reinterpret_cast<void*>(args.icon),info);
                ++native::previewIconReturned;
            }
            native::replayOwner=0;
            native::traceLeave(traced,previous);
            return;
        }
    }
    real_PaneDraw(pane,drawInfo);
    if(auto* marker=native::takeMarkerMove(markerVisit)) {
        real_PaneDraw(marker,drawInfo); // active TV capture DrawInfo, no new pass; later call is suppressed exactly once
        native::completeMarkerMove();
    }
    if(sourceScope)native::captureOwner=0;
    native::traceLeave(traced,previous);
}
DECL_FUNCTION(void,GX2SetViewport,float x,float y,float w,float h,float n,float z) {
    native::drcViewport(x,y,w,h,n,z);native::geoViewport(x,y,w,h,n,z);real_GX2SetViewport(x,y,w,h,n,z);
}
DECL_FUNCTION(void,GX2SetViewportReg,const GX2ViewportReg* reg) {
    if(reg&&(native::geoActive()||native::drcCollecting())) {
        GX2ViewportReg copy=*reg;float x=0,y=0,w=0,h=0,n=0,z=0;
        GX2GetViewportReg(&copy,&x,&y,&w,&h,&n,&z);native::drcViewport(x,y,w,h,n,z);native::geoViewport(x,y,w,h,n,z);
    }
    real_GX2SetViewportReg(reg);
}
DECL_FUNCTION(void,GX2SetScissor,uint32_t x,uint32_t y,uint32_t w,uint32_t h) {
    native::drcScissor(x,y,w,h);native::geoScissor(x,y,w,h);real_GX2SetScissor(x,y,w,h);
}
DECL_FUNCTION(void,GX2SetScissorReg,const GX2ScissorReg* reg) {
    if(reg&&(native::geoActive()||native::drcCollecting())) {
        GX2ScissorReg copy=*reg;uint32_t x=0,y=0,w=0,h=0;
        GX2GetScissorReg(&copy,&x,&y,&w,&h);native::drcScissor(x,y,w,h);native::geoScissor(x,y,w,h);
    }
    real_GX2SetScissorReg(reg);
}
DECL_FUNCTION(void,GX2SetContextState,GX2ContextState* context) {
    native::drcContext(context);native::geoContext(context);real_GX2SetContextState(context);
}
DECL_FUNCTION(void,GX2SetVertexUniformReg,uint32_t offset,uint32_t count,const void* data) {
    native::drcUniform(offset,count,data);
    alignas(16) float rebased[12];
    const void* actual=native::correctedMarkerUpload(offset,count,data,rebased);
    real_GX2SetVertexUniformReg(offset,count,actual);
}
DECL_FUNCTION(void,GX2SetVertexUniformBlock,uint32_t location,uint32_t size,const void* data) {
    native::geoUniform(true,location,size,data);real_GX2SetVertexUniformBlock(location,size,data);
}
DECL_FUNCTION(void,GX2DrawEx,GX2PrimitiveMode mode,uint32_t count,uint32_t offset,uint32_t instances) {
    native::drcDraw(0,unsigned(mode),count,offset,instances,nullptr);
    if(native::insideReplay())++native::replayDraws;
    real_GX2DrawEx(mode,count,offset,instances);
}
DECL_FUNCTION(void,GX2DrawIndexedEx,GX2PrimitiveMode mode,uint32_t count,GX2IndexType type,const void* indices,uint32_t offset,uint32_t instances) {
    native::drcDraw(1,unsigned(mode),count,offset,instances,indices);
    if(native::insideReplay())++native::replayIndexed;
    real_GX2DrawIndexedEx(mode,count,type,indices,offset,instances);
}
DECL_FUNCTION(void,GX2DrawIndexedImmediateEx,GX2PrimitiveMode mode,uint32_t count,GX2IndexType type,const void* indices,uint32_t offset,uint32_t instances) {
    native::drcDraw(2,unsigned(mode),count,offset,instances,indices);
    if(native::insideReplay())++native::replayImmediate;
    real_GX2DrawIndexedImmediateEx(mode,count,type,indices,offset,instances);
}
DECL_FUNCTION(void,GX2CallDisplayList,const void* list,uint32_t bytes) {
    native::drcDraw(3,0,bytes,0,0,list);
    if(native::insideReplay())++native::replayLists;
    real_GX2CallDisplayList(list,bytes);
}
DECL_FUNCTION(void,GX2DirectCallDisplayList,const void* list,uint32_t bytes) {
    native::drcDraw(4,0,bytes,0,0,list);
    if(native::insideReplay())++native::replayDirectLists;
    real_GX2DirectCallDisplayList(list,bytes);
}
namespace native {
static void installMetrics() {
    if(metricsTried||!patcherReady)return;
    metricsTried=true;
    function_replacement_data_t hooks[]={
        REPLACE_FUNCTION_FOR_PROCESS(GX2DrawEx,LIBRARY_GX2,GX2DrawEx,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2DrawIndexedEx,LIBRARY_GX2,GX2DrawIndexedEx,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2DrawIndexedImmediateEx,LIBRARY_GX2,GX2DrawIndexedImmediateEx,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2CallDisplayList,LIBRARY_GX2,GX2CallDisplayList,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2DirectCallDisplayList,LIBRARY_GX2,GX2DirectCallDisplayList,FP_TARGET_PROCESS_GAME)
    };
    for(unsigned i=0;i<sizeof hooks/sizeof hooks[0]&&hookCount<sizeof handles/sizeof handles[0];++i) {
        bool active=false;
        if(FunctionPatcher_AddFunctionPatch(&hooks[i],&handles[hookCount],&active)==FUNCTION_PATCHER_RESULT_SUCCESS) {
            ++hookCount;
            if(active)metricsMask|=1u<<i;
        }
    }
}
static bool installPane() {
    static constexpr uint64_t ids[]={0x00050000101C9300ULL,0x00050000101C9400ULL,0x00050000101C9500ULL};
    if(!patcherReady||hookCount>=sizeof handles/sizeof handles[0]) {
        paneReason="patcher-not-ready";return false;
    }
    function_replacement_data_t h=REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(
        PaneDraw,ids,3,"U-King.rpx",paneDrawSite-0x02000000u,208,208);
    bool active=false;
    auto result=FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active);
    panePatchResult=int(result);
    if(result!=FUNCTION_PATCHER_RESULT_SUCCESS){paneReason="patch-rejected";return false;}
    ++hookCount;paneRegistered=true;paneActive=active;
    paneReason=active?"active":"registered-inactive";
    return active;
}
static bool installLayout() {
    static constexpr uint64_t ids[]={0x00050000101C9300ULL,0x00050000101C9400ULL,0x00050000101C9500ULL};
    if(!patcherReady||hookCount>=sizeof handles/sizeof handles[0]) {
        layoutReason="patcher-not-ready";return false;
    }
    function_replacement_data_t h=REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(
        GameSceneLayout,ids,3,"U-King.rpx",layoutSite-0x02000000u,208,208);
    bool active=false;
    auto result=FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active);
    layoutPatchResult=int(result);
    if(result!=FUNCTION_PATCHER_RESULT_SUCCESS){layoutReason="patch-rejected";return false;}
    ++hookCount;layoutRegistered=true;layoutActive=active;
    layoutReason=active?"active":"registered-inactive";
    return active;
}
static bool install() {
    if(patcherReady)remove();
    if(patcherReady||FunctionPatcher_InitLibrary()!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
    patcherReady=true;
    function_replacement_data_t hooks[]={
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetPixelTexture,LIBRARY_GX2,GX2SetPixelTexture,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(VPADRead,LIBRARY_VPAD,VPADRead,FP_TARGET_PROCESS_GAME)
    };
    for(auto& h:hooks) {
        bool active=false;
        if(FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active)!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
        ++hookCount;
        if(!active)return false;
    }
    return true;
}
static bool installTargetHook() {
    if(targetTried)return targetReady;
    targetTried=true;
    if(hookCount>=sizeof handles/sizeof handles[0])return false;
    function_replacement_data_t h=REPLACE_FUNCTION_FOR_PROCESS(GX2SetColorBuffer,LIBRARY_GX2,GX2SetColorBuffer,FP_TARGET_PROCESS_GAME);
    bool active=false;
    if(FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active)!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
    ++hookCount;targetReady=active;return active;
}
static bool installDiagnostics() {
    if(diagTried)return diagReady;
    diagTried=true;
    if(!installTargetHook()||hookCount>=sizeof handles/sizeof handles[0])return false;
    function_replacement_data_t h=REPLACE_FUNCTION_FOR_PROCESS(GX2CopyColorBufferToScanBuffer,LIBRARY_GX2,GX2CopyColorBufferToScanBuffer,FP_TARGET_PROCESS_GAME);
    bool active=false;
    if(FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active)!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
    ++hookCount;diagReady=active;return active;
}
static bool installMarkerModelHook() {
    if(geoHooksTried)return (geoHooksMask&(1u<<5))!=0;
    geoHooksTried=true;
    if(hookCount>=sizeof handles/sizeof handles[0])return false;
    function_replacement_data_t h=REPLACE_FUNCTION_FOR_PROCESS(GX2SetVertexUniformReg,LIBRARY_GX2,GX2SetVertexUniformReg,FP_TARGET_PROCESS_GAME);
    bool active=false;
    if(FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active)!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
    ++hookCount;if(active)geoHooksMask|=1u<<5;
    return active;
}
static bool installDrcProbeHooks() {
    if(drcProbeHooksTried)return (geoHooksMask&(1u<<5))!=0;
    drcProbeHooksTried=true;
    if(!installMarkerModelHook())return false;
    installMetrics();
    function_replacement_data_t hooks[]={
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetViewport,LIBRARY_GX2,GX2SetViewport,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetViewportReg,LIBRARY_GX2,GX2SetViewportReg,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetScissor,LIBRARY_GX2,GX2SetScissor,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetScissorReg,LIBRARY_GX2,GX2SetScissorReg,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetContextState,LIBRARY_GX2,GX2SetContextState,FP_TARGET_PROCESS_GAME)
    };
    for(unsigned i=0;i<sizeof hooks/sizeof hooks[0]&&hookCount<sizeof handles/sizeof handles[0];++i) {
        bool active=false;
        if(FunctionPatcher_AddFunctionPatch(&hooks[i],&handles[hookCount],&active)==FUNCTION_PATCHER_RESULT_SUCCESS) {
            ++hookCount;
            if(active)drcProbeHooksMask|=1u<<i;
        }
    }
    return true;
}

}
