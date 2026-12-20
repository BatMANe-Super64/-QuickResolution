#include <avm/config.h>
#include <avm/tv.h>
#include <wups.h>
#include <wups/config/WUPSConfigCategory.h>
#include <wups/config/WUPSConfigItemBoolean.h>
#include <wups/config/WUPSConfigItemMultipleValues.h>
#include <wups/config/WUPSConfigItemStub.h>
#include <wups/config_api.h>
#include <sysapp/launch.h>
#include <coreinit/title.h>

#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

WUPS_PLUGIN_NAME("Quick Resolution");
WUPS_PLUGIN_DESCRIPTION("Quickly change Wii U display resolution");
WUPS_PLUGIN_VERSION("v1.3.3-experimental");
WUPS_PLUGIN_AUTHOR("Super64");
WUPS_PLUGIN_LICENSE("GPL-3.0");

namespace
{

constexpr uintptr_t CI=0xFC206578u,CD=0xFC20657Cu,EN=0xFC206590u,TAP=0xFC206594u,H=0xFC2065B0u,V=0xFC2065C0u,HP0=0xFC2065B8u,HP1=0xFC2065BCu,VP0=0xFC2065C8u;
static uint32_t rd(uintptr_t a) {
    asm volatile("sync" ::: "memory");
    uint32_t v=*reinterpret_cast<volatile const uint32_t*>(a);
    asm volatile("eieio" ::: "memory");
    return v;
}
static void wr(uintptr_t a,uint32_t v) {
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
    const char* names[]={"High Detail Lanczos","Balanced Mitchell","Crisp Catmull-Rom","Reduced-ringing Lanczos","Soft B-spline"};
    return names[profile];
}
static double cubicWeight(double x,double B,double C) {
    x=std::abs(x);
    if(x<1) return ((12-9*B-6*C)*x*x*x+(-18+12*B+6*C)*x*x+6-2*B)/6;
    if(x<2) return ((-B-6*C)*x*x*x+(6*B+30*C)*x*x+(-12*B-48*C)*x+8*B+24*C)/6;
    return 0;
}
static bool profileTable(unsigned taps,unsigned profile,uint32_t (&out)[9][4]) {
    if(profile>4 || (taps!=6 && taps!=8)) return false;
    for(unsigned p=0;p<9;p++) {
        if(!profile) {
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


static uint32_t stock[4][9][4]{}, stockNext[4][9][4]{}, savedIndex=0;
static bool scalerActive=false;
static bool recoveryFailed=false;
static unsigned desiredFilter=0;
static unsigned pendingFilter=0, appliedFilter=0;
static bool filterPending=false;
static bool foregroundOwned=false;
static bool exitRequested=false;
static const char* filterStatus="Stock / not applied";
static bool geometryOK() {
 return rd(0xFC206584u)==0x050002D0u && rd(0xFC2065B4u)==0x00AAAAA0u && rd(0xFC2065C4u)==0x00AAAAA0u && rd(H)==0 && rd(V)==0x01000000u && rd(0xFC2065A4u)==0;
}
static bool restoreScaler() {
 if(recoveryFailed) return false;
 if(!scalerActive) return true;
 // Do not write a stale snapshot into a different display mode.
 if(!geometryOK() || rd(TAP)!=0x705 || rd(EN)!=1 || rd(HP0)!=0x4D400 || rd(HP1)!=0x4D400 || rd(VP0)!=0x3D400) {
  filterStatus="Display changed - reboot before further tests"; return false;
 }
 wr(EN,0); if(rd(EN)!=0) return false;
 wr(TAP,0x303); wr(HP0,0x2D400); wr(HP1,0x2D400); wr(VP0,0x2D400);
 bool ok=rd(TAP)==0x303;
 for(unsigned b=0;b<3;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<(b==2?4u:3u);k++)
  ok=putField((b<<16)|(p<<8)|k,stock[b][p][k],0x80008000u)&&ok;
 uint32_t now[4][9][4]{}, next[4][9][4]{};
 ok=snapshot(now,next)&&ok;
 for(unsigned b=0;b<4;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++) if(now[b][p][k]!=stock[b][p][k] || next[b][p][k]!=stockNext[b][p][k]) ok=false;
 wr(CI,savedIndex); ok=ok&&rd(CI)==savedIndex&&rd(HP0)==0x2D400&&rd(HP1)==0x2D400&&rd(VP0)==0x2D400;
 if(ok) { wr(EN,1); ok=rd(EN)==1; }
 if(ok) { scalerActive=false; appliedFilter=0; }
 filterStatus=ok?"Stock verified":"Restore failed - reboot console";
 return ok;
}
static bool applyScaler(unsigned filter) {
 if(!restoreScaler()) return false;
 if(!filter) return true;
 if(filter>5 || !geometryOK() || rd(EN)!=1 || rd(TAP)!=0x303 || rd(HP0)!=0x2D400 || rd(HP1)!=0x2D400 || rd(VP0)!=0x2D400) { filterStatus="Refused: requires stock 720p to 1080p"; return false; }
 uint32_t target[3][9][4]{};
 for(unsigned b=0;b<3;b++) if(!profileTable(b<2?6:8,filter-1,target[b])) return false;
 savedIndex=rd(CI); bool ok=snapshot(stock,stockNext); wr(CI,savedIndex);
 if(!ok || rd(CI)!=savedIndex || stock[0][0][0]!=0x10000000u || stock[2][0][0]!=0x10000000u || stock[0][8][1]!=0x3f000900u || stock[2][8][1]!=0x3f000900u) { filterStatus="Stock capture refused"; return false; }
 wr(EN,0); if(rd(EN)!=0) { filterStatus="Disable failed - reboot"; return false; }
 wr(TAP,0x705); wr(HP0,0x4D400); wr(HP1,0x4D400); wr(VP0,0x3D400);
 ok=rd(TAP)==0x705&&rd(HP0)==0x4D400&&rd(HP1)==0x4D400&&rd(VP0)==0x3D400;
 for(unsigned b=0;b<3&&ok;b++) for(unsigned p=0;p<9&&ok;p++) for(unsigned k=0;k<(b<2?3u:4u)&&ok;k++) ok=putField((b<<16)|(p<<8)|k,target[b][p][k],0x80008000u);
 uint32_t now[4][9][4]{}, next[4][9][4]{};
 ok=snapshot(now,next)&&ok;
 for(unsigned b=0;b<3;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++) if(now[b][p][k]!=target[b][p][b<2&&k==3?2:k]) ok=false;
 wr(CI,savedIndex); ok=ok&&rd(CI)==savedIndex;
 // On failure restore in stock mode before enabling scanout.
 if(!ok) {
  wr(TAP,0x303); wr(HP0,0x2D400); wr(HP1,0x2D400); wr(VP0,0x2D400);
  bool recovered=rd(TAP)==0x303;
  for(unsigned b=0;b<3;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<(b==2?4u:3u);k++) recovered=putField((b<<16)|(p<<8)|k,stock[b][p][k],0x80008000u)&&recovered;
  recovered=snapshot(now,next)&&recovered;
  for(unsigned b=0;b<4;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++) if(now[b][p][k]!=stock[b][p][k]||next[b][p][k]!=stockNext[b][p][k]) recovered=false;
  wr(CI,savedIndex); recovered=recovered&&rd(CI)==savedIndex&&rd(HP0)==0x2D400&&rd(HP1)==0x2D400&&rd(VP0)==0x2D400;
  if(recovered) wr(EN,1);
  recoveryFailed=!recovered||rd(EN)!=1;
  filterStatus=recovered&&rd(EN)==1?"Candidate rejected - stock restored":"Recovery failed - reboot"; return false;
 }
 wr(EN,1); scalerActive=true; appliedFilter=filter;
 filterStatus=rd(EN)==1?profileName(filter-1):"Enable failed - reboot";
 return rd(EN)==1;
}
constexpr WUPSConfigItemMultipleValues::ValuePair filterOptions[]={{0,"Stock"},{1,"High Detail Lanczos"},{2,"Balanced Mitchell"},{3,"Crisp Catmull-Rom"},{4,"Reduced-ringing Lanczos"},{5,"Soft B-spline"}};
void OnFilterChanged(ConfigItemMultipleValues*,uint32_t value) { if(value<=5) { pendingFilter=value; filterPending=true; } }

constexpr AVMTvResolution kDefaultResolution = AVM_TV_RESOLUTION_720P;
AVMTvResolution gCurrentResolution = kDefaultResolution;
AVMTvResolution gPendingResolution = kDefaultResolution;
bool gApplyOnMenuClose = false;
uint64_t gRelaunchTitleId = 0;

constexpr WUPSConfigItemMultipleValues::ValuePair kResolutionOptions[] = {
    {AVM_TV_RESOLUTION_480P, "480p"},
    {AVM_TV_RESOLUTION_720P, "720p"},
    {AVM_TV_RESOLUTION_1080I, "1080i (Experimental)"},
    {AVM_TV_RESOLUTION_1080P, "1080p"},
};

bool IsSupportedResolution(uint32_t value)
{
    for (const auto& option : kResolutionOptions)
    {
        if (option.value == value)
        {
            return true;
        }
    }
    return false;
}

// Apply the live TV mode, then persist the setting and use the original relaunch.
bool SetResolution(uint32_t value)
{
    if (!IsSupportedResolution(value))
    {
        return false;
    }

    const auto resolution = static_cast<AVMTvResolution>(value);
    if (AVMSetTVScanResolution(resolution) != 0)
    {
        return false;
    }

    if (AVMWriteSystemVideoResConfig(resolution) != 0)
    {
        return false;
    }

    gCurrentResolution = resolution;
    return true;
}

// Selecting a resolution only stages it. It does not write the system setting.
void OnResolutionChanged(ConfigItemMultipleValues* item, uint32_t newValue)
{
    (void)item;
    if (IsSupportedResolution(newValue))
    {
        gPendingResolution = static_cast<AVMTvResolution>(newValue);
    }
}

void OnApplyAndRelaunchToggled(ConfigItemBoolean* item, bool value)
{
    (void)item;
    if (!value)
    {
        return;
    }

    // Stage the request only. Let Aroma close and save its configuration
    // before changing the live output or requesting a title relaunch.
    gRelaunchTitleId = OSGetTitleID();
    gApplyOnMenuClose = true;
}

WUPSConfigAPICallbackStatus ConfigMenuOpenedCallback(WUPSConfigCategoryHandle rootHandle)
{
    WUPSConfigCategory root(rootHandle);
    try
    {
        root.add(WUPSConfigItemStub::Create("WARNING: Save game first"));
        root.add(WUPSConfigItemStub::Create(filterStatus));
        root.add(WUPSConfigItemMultipleValues::CreateFromValue(std::optional<const std::string>("scaler"),"TV Hardware Filter (experimental)",0,pendingFilter,std::span<const WUPSConfigItemMultipleValues::ValuePair>(filterOptions),OnFilterChanged));

        root.add(WUPSConfigItemMultipleValues::CreateFromValue(
            std::optional<const std::string>("resolution"),
            "Display Resolution (staged until Apply)",
            static_cast<uint32_t>(kDefaultResolution),
            static_cast<uint32_t>(gPendingResolution),
            std::span<const WUPSConfigItemMultipleValues::ValuePair>(kResolutionOptions),
            OnResolutionChanged));

        root.add(WUPSConfigItemBoolean::Create(
            std::optional<const std::string>("apply_relaunch"),
            "Apply Resolution & Restart Game",
            false,
            false,
            OnApplyAndRelaunchToggled));
    }
    catch (...)
    {
        return WUPSCONFIG_API_CALLBACK_RESULT_ERROR;
    }
    return WUPSCONFIG_API_CALLBACK_RESULT_SUCCESS;
}

void ConfigMenuClosedCallback()
{
    if (!gApplyOnMenuClose)
    {
        if(filterPending) { filterPending=false; desiredFilter=pendingFilter; if(foregroundOwned && !exitRequested) applyScaler(desiredFilter); pendingFilter=desiredFilter; }
        return;
    }
    filterPending=false;
    if(!foregroundOwned || exitRequested || !restoreScaler()) { gApplyOnMenuClose=false; return; }
    pendingFilter=desiredFilter;

    // One-shot: never repeat the launch on a subsequent menu close.
    gApplyOnMenuClose = false;
    const uint64_t titleId = gRelaunchTitleId;
    gRelaunchTitleId = 0;

    if (!SetResolution(static_cast<uint32_t>(gPendingResolution)))
    {
        return;
    }

    if (titleId != 0)
    {
        SYSLaunchTitle(titleId);
    }
    else
    {
        SYSLaunchMenu();
    }
}
} // namespace

INITIALIZE_PLUGIN()
{
    AVMTvResolution configuredResolution = kDefaultResolution;
    if (AVMReadSystemVideoResConfig(&configuredResolution) == 0 &&
        IsSupportedResolution(static_cast<uint32_t>(configuredResolution)))
    {
        gCurrentResolution = configuredResolution;
    }
    gPendingResolution = gCurrentResolution;

    WUPSConfigAPIOptionsV1 configOptions = {.name = "QuickResolution"};
    (void)WUPSConfigAPI_Init(configOptions, ConfigMenuOpenedCallback, ConfigMenuClosedCallback);
}

// Match ScalerProbe: restore before surrendering foreground ownership.
// Never access display registers from late application teardown.
ON_APPLICATION_START()
{
    if(scalerActive) recoveryFailed=true;
    appliedFilter=0; pendingFilter=desiredFilter; filterPending=false;
    foregroundOwned=false; exitRequested=false;
    filterStatus="Stock / not applied";
}
ON_ACQUIRED_FOREGROUND()
{
    foregroundOwned=true;
    if(!exitRequested && !recoveryFailed && !scalerActive && desiredFilter) applyScaler(desiredFilter);
}
ON_APPLICATION_REQUESTS_EXIT()
{
    exitRequested=true;
    filterPending=false;
    if(foregroundOwned && scalerActive && !restoreScaler()) recoveryFailed=true;
}
ON_RELEASE_FOREGROUND()
{
    filterPending=false;
    if(foregroundOwned && scalerActive && !restoreScaler()) recoveryFailed=true;
    foregroundOwned=false;
    pendingFilter=desiredFilter;
}
ON_APPLICATION_ENDS()
{
    foregroundOwned=false; exitRequested=true;
    if(scalerActive) recoveryFailed=true;
    appliedFilter=0; pendingFilter=desiredFilter; filterPending=false;
}
DEINITIALIZE_PLUGIN()
{
    // No MMIO during loader teardown.
}
