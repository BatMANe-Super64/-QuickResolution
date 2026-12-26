// Super64 Native Map Probe v0.0.52. Observational only.
// Wii U v208 address references:
// Cemu graphic packs / BreathOfTheWild / Graphics / patch_GUIAspectRatio.asm
// WiiXLaunch BOTW / gui/map_layer.hpp and game/map.hpp.
// No game code, pane, GPU buffer, or render state is modified.
#include <wups.h>
#undef DECL_FUNCTION
#include <function_patcher/function_patching.h>
#include <coreinit/memorymap.h>
#include <coreinit/dynload.h>
#include <coreinit/title.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <gx2/surface.h>
#include <gx2/texture.h>
#include <gx2/swap.h>
#include <gx2/registers.h>
#include <vpad/input.h>
#include <notifications/notifications.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

WUPS_PLUGIN_NAME("Sheikah Slate U - Native Map Probe");
WUPS_PLUGIN_DESCRIPTION("Read-only BOTW v208 UI and output routing diagnostic");
WUPS_PLUGIN_VERSION("v0.0.52");
WUPS_PLUGIN_AUTHOR("Super64");
WUPS_PLUGIN_LICENSE("GPL-3.0");
WUPS_USE_WUT_DEVOPTAB();

namespace native {
enum State : unsigned { idle, recording, ready, saving };
static std::atomic<unsigned> state{idle}, message{0}, drops{0};
static std::atomic<bool> enabled{false}, stop{false};
static std::atomic_flag lock=ATOMIC_FLAG_INIT;
static bool session=false, workerRunning=false, notifyReady=false;
static std::atomic<bool> latched{false};
static bool patcherReady=false;
static PatchedFunctionHandle handles[4]{};
static unsigned hookCount=0, titleID=0;
alignas(64) static OSThread worker;
alignas(64) static unsigned char stack[32768];

static constexpr uintptr_t switchSite=0x02F60204, creationSite=0x03A3EDC4;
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
    Surface target, candidate, tvSurface, drcSurface;
    UI ui;
};
static Row rows[maxRows]{}, current{};
static Surface lastTarget{};
static unsigned used=0, switchWord=0, creationWord=0;
static bool verified=false;
struct AddressCheck { uintptr_t address; unsigned validStart,validEnd,physical,word,read; };
static AddressCheck checkSwitch{},checkCreation{},checkMapUpdate{},checkLayout{},checkGlobal{},checkControl{};
struct Caller { unsigned kind; uintptr_t lr; unsigned count; Surface last; };
static Caller callers[24]{};
static unsigned callerUsed=0, callerOverflow=0;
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
        if(!mapped(a))return false;
        unsigned ch=*reinterpret_cast<const volatile unsigned char*>(a);
        if(ch!=static_cast<unsigned char>(expected[i]))return false;
        if(!ch)return true;
    }
    return false;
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
static Surface metadata(const GX2Surface& s) {
    return {s.width,s.height,reinterpret_cast<uintptr_t>(s.image)};
}
static void begin() {
    if(lock.test_and_set())return;
    if(state==idle) {
        used=0; drops=0; current={}; lastTarget={}; callerUsed=callerOverflow=0;
        collectModules();
        checkSwitch=checkAddress(translateText(switchSite),true);
        checkCreation=checkAddress(translateText(creationSite),true);
        checkMapUpdate=checkAddress(translateText(0x02F5F8A4),false);
        checkLayout=checkAddress(translateText(0x0304A898),false);
        checkGlobal=checkAddress(translateData(screenMgrGlobal),false);
        checkControl=checkAddress(reinterpret_cast<uintptr_t>(&controlWord),true);
        switchWord=checkSwitch.word;creationWord=checkCreation.word;
        verified=checkSwitch.read&&checkCreation.read&&switchWord==switchExpected&&creationWord==creationExpected;
        selectDataRoots();
        start=OSGetTime(); next=start+OSMillisecondsToTicks(500);
        state=recording;
    }
    lock.clear();
}
static void target(const GX2ColorBuffer* b,GX2RenderTarget slot) {
    if(state!=recording || !b || unsigned(slot)!=0)return;
    if(lock.test_and_set()){++drops;return;}
    if(state==recording)lastTarget=metadata(b->surface);
    lock.clear();
}
static void texture(const GX2Texture* t,uint32_t unit,uintptr_t caller) {
    if(state!=recording||!t||unit)return;
    auto& s=t->surface;
    if(s.width!=192||s.height!=192||unsigned(s.format)!=0x19||
       s.pitch!=192||s.depth!=1||unsigned(s.aa)||!s.image||
       unsigned(s.tileMode)!=4||s.imageSize<147456)return;
    if(lock.test_and_set()){++drops;return;}
    if(state==recording) {
        ++current.candidates;
        current.candidate=metadata(s);
        current.target=lastTarget;
        observeCaller(0,caller,lastTarget);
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
    rows[used++]=current;
    current={}; next=now+OSMillisecondsToTicks(500);
    if(used>=maxRows||now-start>=OSMillisecondsToTicks(10000))state=ready;
}
static void scan(const GX2ColorBuffer* b,GX2ScanTarget dst,uintptr_t caller) {
    if(state!=recording||!b)return;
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
    if(state!=recording||lock.test_and_set())return;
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
static bool writeReport() {
    FILE* f=fopen("fs:/vol/external01/native-map-probe.txt","a");
    if(!f)f=fopen("sd:/native-map-probe.txt","a");
    if(!f)return false;
    fprintf(f,"\nBEGIN NativeMapProbe v0.0.52 title=%08X rows=%u dropped=%u\n",titleID,used,drops.load());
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
    fprintf(f,"NOTE bind target is last observed slot-0 binding, not proof of actual execution target (display lists may defer draws)\n");
    for(unsigned i=0;i<used;++i) {
        const auto& r=rows[i];const auto& u=r.ui;
        fprintf(f,"ROW ms=%u TV=%u DRC=%u candidates=%u targetPad=%u targetWide=%u targetOther=%u",
                r.ms,r.tv,r.drc,r.candidates,r.padTargets,r.tvTargets,r.otherTargets);
        printSurface(f,"lastBindTarget",r.target); printSurface(f,"source",r.candidate);
        printSurface(f,"TV",r.tvSurface);printSurface(f,"DRC",r.drcSurface);
        fprintf(f,"\n UI rootEA=%08X mapRootEA=%08X manager=%08X count=%u screen42=%08X mapMgr=%08X mode640=%u modeRead=%u",
                unsigned(u.rootEA),unsigned(u.mapRootEA),unsigned(u.manager),u.count,unsigned(u.screen),unsigned(u.mapManager),u.mapMode,u.modeOK);
        printPane(f,"icon",u.icon);printPane(f,"map",u.map);
        fputc('\n',f);
    }
    fprintf(f,"END NativeMapProbe v0.0.52\n");
    bool ok=fflush(f)==0&&!ferror(f);
    return fclose(f)==0&&ok;
}
static int writer(int,const char**) {
    while(!stop) {
        unsigned expected=ready;
        if(state.compare_exchange_strong(expected,saving)) {
            message=writeReport()?1u:2u;
            state=idle;
        }
        OSSleepTicks(OSMillisecondsToTicks(25));
    }
    return 0;
}
static bool install();
static void remove() {
    if(!patcherReady)return;
    unsigned n=0;
    PatchedFunctionHandle retry[4]{};
    while(hookCount) {
        auto h=handles[--hookCount];
        if(FunctionPatcher_RemoveFunctionPatch(h)!=FUNCTION_PATCHER_RESULT_SUCCESS)retry[n++]=h;
    }
    while(n)handles[hookCount++]=retry[--n];
    if(!hookCount){FunctionPatcher_DeInitLibrary();patcherReady=false;}
}
static void finish() {
    enabled=false;
    remove();
    if(!session)return;
    session=false;
    if(workerRunning){stop=true;OSJoinThread(&worker,nullptr);workerRunning=false;}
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
    state=idle;message=0;latched=false;stop=false;
    workerRunning=OSCreateThread(&worker,writer,0,nullptr,stack+sizeof stack,sizeof stack,20,OS_THREAD_ATTRIB_AFFINITY_ANY);
    if(!workerRunning){note("Native Map: worker unavailable");finish();return;}
    OSResumeThread(&worker);enabled=true;
}
ON_APPLICATION_REQUESTS_EXIT(){native::enabled=false;}
ON_APPLICATION_ENDS(){native::finish();}
DEINITIALIZE_PLUGIN(){native::finish();}

DECL_FUNCTION(void,GX2SetColorBuffer,const GX2ColorBuffer* b,GX2RenderTarget slot) {
    if(native::enabled)native::target(b,slot);
    real_GX2SetColorBuffer(b,slot);
}
DECL_FUNCTION(void,GX2SetPixelTexture,const GX2Texture* t,uint32_t unit) {
    if(native::enabled)native::texture(t,unit,reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    real_GX2SetPixelTexture(t,unit);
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
    timeout();
    const auto &p=buffers[0];
    const bool chord=((p.hold|p.trigger)&VPAD_BUTTON_TV)&&((p.hold|p.trigger)&VPAD_BUTTON_Y);
    const bool oldChord=latched.exchange(chord);
    if(chord&&!oldChord&&state==idle) {
        begin();
        if(state==recording)note("Native Map 52: recording 10s - open map, then close",3.0f);
    }
    if(chord)for(uint32_t i=0;i<count&&i<uint32_t(result);++i) {
        buffers[i].hold&=~VPAD_BUTTON_Y;buffers[i].trigger&=~VPAD_BUTTON_Y;buffers[i].release&=~VPAD_BUTTON_Y;
    }
    return result;
}
namespace native {
static bool install() {
    if(patcherReady)remove();
    if(patcherReady||FunctionPatcher_InitLibrary()!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
    patcherReady=true;
    function_replacement_data_t hooks[]={
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetColorBuffer,LIBRARY_GX2,GX2SetColorBuffer,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetPixelTexture,LIBRARY_GX2,GX2SetPixelTexture,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2CopyColorBufferToScanBuffer,LIBRARY_GX2,GX2CopyColorBufferToScanBuffer,FP_TARGET_PROCESS_GAME),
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
}
