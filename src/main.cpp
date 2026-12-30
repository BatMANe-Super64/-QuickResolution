#include <avm/config.h>
#include <avm/tv.h>
#include <wups.h>
#include <wups/storage.h>
#include <wups/button_combo/api.h>
#include <notifications/notifications.h>
#include <vpad/input.h>
#include <cstdio>
#include <wups/config/WUPSConfigCategory.h>
#include <wups/config/WUPSConfigItemBoolean.h>
#include <wups/config/WUPSConfigItemMultipleValues.h>
#include <wups/config/WUPSConfigItemStub.h>
#include <wups/config_api.h>
#include <sysapp/launch.h>
#include <coreinit/title.h>
#include <proc_ui/procui.h>

#include <cmath>
#include <atomic>
#include <bit>
#include <coreinit/cache.h>
#include <coreinit/mcp.h>
#include <coreinit/memorymap.h>
#include <gx2/sampler.h>
#include <gx2/texture.h>
#include <gx2/shaders.h>
#include <gx2/displaylist.h>
#include <mutex>
#include <coreinit/time.h>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

WUPS_PLUGIN_NAME("Quick Resolution");
WUPS_PLUGIN_DESCRIPTION("Quickly change Wii U display resolution");
WUPS_PLUGIN_VERSION("v2.1.18-exp");
WUPS_USE_STORAGE("super64_quickresolution");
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
    const char* names[]={"High Detail Lanczos","Balanced Mitchell","Crisp Catmull-Rom","Reduced-ringing Lanczos","Soft B-spline","V Precision + Y","V Ultra + Y","X Catmull-Rom","Y Smoothstep","Nearest","Smoothstep Clean","Smoothstep Detail","Smoothstep Boost","Spatial Microcontrast 12%","Spatial Microcontrast 6%","Spatial Microcontrast 18%","Spatial Microcontrast 24%","Spatial Fine 24%","Spatial Wide 24%","Spatial Multi-scale 24%","Spatial Multi-scale 30%","Spatial Multi-scale 36%","Spatial Refined 30%","Spatial Refined 36%"};
    return names[profile];
}
static double cubicWeight(double x,double B,double C) {
    x=std::abs(x);
    if(x<1) return ((12-9*B-6*C)*x*x*x+(-18+12*B+6*C)*x*x+6-2*B)/6;
    if(x<2) return ((-B-6*C)*x*x*x+(6*B+30*C)*x*x+(-12*B-48*C)*x+8*B+24*C)/6;
    return 0;
}
// Combine kernels before quantization. All three profiles use the same
// auxiliary Smoothstep table as Y Smoothstep. No extra pass or MMIO path.
static void combinedWeights(unsigned taps,unsigned p,unsigned profile,double (&w)[8]) {
    const double t=double(p)/16.0, smooth=t*t*(3-2*t);
    const double pi=3.14159265358979323846, a=double(taps)/2;
    double sum=0;
    for(unsigned j=0;j<taps;j++) {
        double x=double(j)-double(taps/2-1)-t;
        w[j]=std::abs(x)<1e-10?1:std::abs(x)>=a?0:std::sin(pi*x)*std::sin(pi*x/a)/(pi*pi*x*x/a);
        sum+=w[j];
    }
    for(unsigned j=0;j<taps;j++) {
        double x=double(j)-double(taps/2-1)-t;
        double l=w[j]/sum, c=cubicWeight(x,0,0.5);
        double y=j==taps/2-1?1-smooth:j==taps/2?smooth:0;
        // The boost adds a zero-sum detail term to preserve flat fields.
        if(profile==5) w[j]=0.50*l+0.20*c+0.30*y;
        else if(profile==6) w[j]=0.75*l+0.15*c+0.10*y;
        else w[j]=l+0.10*(l-y);
    }
}
static bool profileTable(unsigned taps,unsigned profile,uint32_t (&out)[9][4]) {
    if(profile>18 || (taps!=6 && taps!=8)) return false;
    for(unsigned p=0;p<9;p++) {
        if(!profile) {
            for(unsigned k=0;k<taps/2;k++) out[p][k]=lanczosWord(taps,p,k);
        } else {
            double w[8]{},sum=0; int q[8]{},total=0;
            if(profile>=8) {
                 static constexpr double strengths[]={0.12,0.06,0.18,0.24};
                 const double strength=profile<=11?strengths[profile-8]:(profile==15||profile==17)?0.30:(profile==16||profile==18)?0.36:0.24;
                // Zero-sum high boost with the same first moment as linear interpolation.
                // Keep both central coefficients nonnegative for the hardware encoding.
                const double t=double(p)/16.0;
                const int center=int(taps/2)-1;
                for(unsigned j=0;j<taps;j++){
                    const int k=int(j);
                    auto linear=[&](int n){return n==center?1-t:n==center+1?t:0.0;};
                    const double l=linear(k);
                    const double medium=0.5*(linear(k-2)+linear(k+2));
                    double outer=medium;
                    if(profile>=12){
                        // Central taps cannot be negative. Blend the nearest
                        // representable outer pair in at fractional phases,
                        // keeping integer-phase symmetry and first moment.
                        const double phaseBlend=4*t*(1-t);
                        const double nearPair=k==center-1?(2-t)/3:k==center+2?(1+t)/3:0.0;
                        const double fine=medium+phaseBlend*(nearPair-medium);
                        // 8H has room for a symmetric radius-3 pair; 6V uses
                        // the outermost pair at fractional phases instead.
                        const double widePair=k==0?(double(taps-1-center)-t)/double(taps-1):
                            k==int(taps-1)?(double(center)+t)/double(taps-1):0.0;
                        const double wide=taps==8?0.5*(linear(k-3)+linear(k+3)):
                            medium+phaseBlend*(widePair-medium);
                        outer=profile==12?fine:profile==13?wide:profile==14?0.40*fine+0.35*medium+0.25*wide:profile<=16?0.55*fine+0.35*medium+0.10*wide:0.65*fine+0.30*medium+0.05*wide;
                    }
                    const double c=cubicWeight(double(k-center)-t,0,0.5);
                    w[j]=0.80*c+0.20*l+strength*(l-outer);
                    sum+=w[j];
                }
            } else if(profile>=5) {
                combinedWeights(taps,p,profile,w);
                for(unsigned j=0;j<taps;j++) sum+=w[j];
            } else for(unsigned j=0;j<taps;j++) {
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
            else if(profile>=8 && p==0) { if(residual%16) return false; q[taps/2-3]+=residual/2; q[taps/2+1]+=residual/2; }
            else if(profile>=17) {
                // Quantized DC and first-moment correction on the nearest
                // representable outer taps. Central quantization is unchanged.
                const int center=int(taps/2)-1;
                int moment=0;
                for(unsigned j=0;j<taps;j++) moment+=(int(j)-center)*q[j];
                const int right=int(std::round(double(int(p)*256-moment+residual)/24.0))*8;
                q[center-1]+=residual-right;
                q[center+2]+=right;
            }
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


static bool hybridTable(unsigned hybrid,uint32_t (&target)[3][9][4]) {
    if(hybrid) {
        const double mix[3][3]={{0.70,0.15,0.15},{0.50,0.20,0.30},{0.40,0.20,0.40}};
        const double* m=mix[hybrid-1];
        for(unsigned p=0;p<9;p++) {
            double t=double(p)/16, w[6]{}, l[6]{}, sum=0;
            const double pi=3.14159265358979323846;
            for(unsigned j=0;j<6;j++) {
                double x=double(j)-2-t;
                l[j]=std::abs(x)<1e-10?1:std::abs(x)>=3?0:std::sin(pi*x)*std::sin(pi*x/3)/(pi*pi*x*x/3);
                sum+=l[j];
            }
            int q[6]{}, total=0;
            double n=t*t*(3-2*t);
            for(unsigned j=0;j<6;j++) {
                w[j]=m[0]*l[j]/sum+m[1]*cubicWeight(double(j)-2-t,0,0.5)+m[2]*(j==2?1-n:j==3?n:0);
                int step=j==2||j==3?32:8;
                q[j]=int(std::round(w[j]*4096/step))*step;
                total+=q[j];
            }
            int residual=4096-total;
            if(p==8) { if(residual%16) return false; q[0]+=residual/2; q[5]+=residual/2; }
            else q[0]+=residual;
            total=0;
            for(unsigned j=0;j<6;j++) {
                bool center=j==2||j==3;
                if(center?(q[j]<0||q[j]>8160||q[j]%32):(q[j]<-2048||q[j]>2040||q[j]%8)) return false;
                if(p==8 && q[j]!=q[5-j]) return false;
                total+=q[j];
            }
            if(total!=4096) return false;
            for(unsigned b=0;b<2;b++) for(unsigned k=0;k<3;k++) target[b][p][k]=(uint32_t(q[2*k])&0x3fff)|((uint32_t(q[2*k+1])&0x3fff)<<16);
        }
    }
 return true;
}
static uint32_t wideAux[9][2]{};
static bool auxDirty=false, nearestActive=false;
static bool restoreAux() {
 if(!auxDirty) return true;
 if(rd(TAP)!=0x705 || rd(EN)!=0) return false;
 bool ok=true;
 for(unsigned p=0;p<9;p++) for(unsigned k=0;k<2;k++) ok=putField(0x30000u|(p<<8)|k,wideAux[p][k],0x80008000u)&&ok;
 for(unsigned p=0;p<9;p++) for(unsigned k=0;k<2;k++) { uint32_t v=0; ok=readWord(0x30000u|(p<<8)|k,v)&&v==wideAux[p][k]&&ok; }
 if(ok) auxDirty=false;
 return ok;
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
 if(nearestActive) {
 if(rd(H)!=1 || rd(V)!=0x01000001u || rd(TAP)!=0x303) { recoveryFailed=true; return false; }
 wr(H,0); wr(V,0x01000000u);
 if(rd(H)!=0 || rd(V)!=0x01000000u) { recoveryFailed=true; return false; }
 nearestActive=false; scalerActive=false; appliedFilter=0; filterStatus="Stock verified"; return true;
 }
 if(!scalerActive) return true;
 // Do not write a stale snapshot into a different display mode.
 if(!geometryOK() || rd(TAP)!=0x705 || rd(EN)!=1 || rd(HP0)!=0x4D400 || rd(HP1)!=0x4D400 || rd(VP0)!=0x3D400) {
  filterStatus="Display changed - reboot before further tests"; return false;
 }
 wr(EN,0); if(rd(EN)!=0) return false;
 if(!restoreAux()) { recoveryFailed=true; filterStatus="Aux restore failed - reboot"; return false; }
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
 if(auxDirty) { recoveryFailed=true; return false; }
 if(!filter) return true;
 if(filter>24 || !geometryOK() || rd(EN)!=1 || rd(TAP)!=0x303 || rd(HP0)!=0x2D400 || rd(HP1)!=0x2D400 || rd(VP0)!=0x2D400) { filterStatus="Refused: requires stock 720p to 1080p"; return false; }
 if(filter==10) {
 wr(H,1); wr(V,0x01000001u);
 if(rd(H)!=1 || rd(V)!=0x01000001u) { wr(H,0); wr(V,0x01000000u); recoveryFailed=rd(H)!=0||rd(V)!=0x01000000u; return false; }
 nearestActive=true; scalerActive=true; appliedFilter=filter; filterStatus="Nearest"; return true;
 }
 uint32_t target[3][9][4]{};
 for(unsigned b=0;b<3;b++) if(!profileTable(b<2?6:8,filter>=11?filter-6:filter>=6?0:filter-1,target[b])) return false;
 if((filter==6||filter==7) && !hybridTable(filter==6?2:3,target)) return false;
 savedIndex=rd(CI); bool ok=snapshot(stock,stockNext); wr(CI,savedIndex);
 if(!ok || rd(CI)!=savedIndex || stock[0][0][0]!=0x10000000u || stock[2][0][0]!=0x10000000u || stock[0][8][1]!=0x3f000900u || stock[2][8][1]!=0x3f000900u) { filterStatus="Stock capture refused"; return false; }
 wr(EN,0); if(rd(EN)!=0) { filterStatus="Disable failed - reboot"; return false; }
 wr(TAP,0x705); wr(HP0,0x4D400); wr(HP1,0x4D400); wr(VP0,0x3D400);
 ok=rd(TAP)==0x705&&rd(HP0)==0x4D400&&rd(HP1)==0x4D400&&rd(VP0)==0x3D400;
 for(unsigned b=0;b<3&&ok;b++) for(unsigned p=0;p<9&&ok;p++) for(unsigned k=0;k<(b<2?3u:4u)&&ok;k++) ok=putField((b<<16)|(p<<8)|k,target[b][p][k],0x80008000u);
 uint32_t now[4][9][4]{}, next[4][9][4]{};
 ok=snapshot(now,next)&&ok;
 for(unsigned b=0;b<3;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++) if(now[b][p][k]!=target[b][p][b<2&&k==3?2:k]) ok=false;
 if(filter>=6 && filter<=13 && ok) {
 unsigned bank3=filter==8?2:3;
    uint32_t aux[9][2]{};
    for(unsigned p=0;p<9;p++) {
        double t=double(p)/16.0;
        int a=0,d=0,c=int(p*256);
        if(bank3==2) {
            a=int(std::round(cubicWeight(1+t,0,0.5)*512))*8;
            d=int(std::round(cubicWeight(2-t,0,0.5)*512))*8;
            c=int(std::round(cubicWeight(1-t,0,0.5)*128))*32;
            // Ensure outer sum is divisible by central quantization.
            if(p==8) { a=-256; d=-256; c=2304; }
            else d-=((a+d)%32+32)%32;
        } else if(bank3==3) c=int(std::round(t*t*(3-2*t)*128))*32;
        int b=4096-a-c-d;
        if(a< -2048 || a>2040 || d< -2048 || d>2040 || b<0 || b>8160 || c<0 || c>8160 || b%32 || c%32) ok=false;
        aux[p][0]=(uint32_t(a)&0x3fff)|(uint32_t(b)<<16);
        aux[p][1]=uint32_t(c)|((uint32_t(d)&0x3fff)<<16);
    }

 if(ok) {
 for(unsigned p=0;p<9;p++) for(unsigned k=0;k<2;k++) wideAux[p][k]=now[3][p][k];
 auxDirty=true;
 for(unsigned p=0;p<9&&ok;p++) for(unsigned k=0;k<2&&ok;k++) ok=putField(0x30000u|(p<<8)|k,aux[p][k],0x80008000u);
 uint32_t check[4][9][4]{},cn[4][9][4]{};
 ok=snapshot(check,cn)&&ok;
 for(unsigned b=0;b<3;b++) for(unsigned p=0;p<9;p++) for(unsigned k=0;k<4;k++) if(check[b][p][k]!=now[b][p][k]) ok=false;
 for(unsigned p=0;p<9;p++) for(unsigned k=0;k<2;k++) if(check[3][p][k]!=aux[p][k]) ok=false;
 }
 }
 wr(CI,savedIndex); ok=ok&&rd(CI)==savedIndex;
 // On failure restore in stock mode before enabling scanout.
 if(!ok) {
  if(!restoreAux()) { recoveryFailed=true; filterStatus="Aux recovery failed - reboot"; return false; }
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
constexpr WUPSConfigItemMultipleValues::ValuePair filterOptions[]={{0,"Stock"},{1,"High Detail Lanczos"},{2,"Balanced Mitchell"},{3,"Crisp Catmull-Rom"},{4,"Reduced-ringing Lanczos"},{5,"Soft B-spline"},{6,"V Precision + Y"},{7,"V Ultra + Y"},{8,"X Catmull-Rom"},{9,"Y Smoothstep"},{10,"Nearest"},{11,"Smoothstep Clean"},{12,"Smoothstep Detail"},{13,"Smoothstep Boost"},{14,"Spatial Microcontrast 12%"},{17,"Spatial Microcontrast 24%"},{18,"Spatial Fine 24%"},{20,"Spatial Multi-scale 24%"},{22,"Spatial Multi-scale 36%"},{24,"Spatial Refined 36%"}};
// Preserve profile IDs and kernel math. Removed experimental strengths
// migrate to a retained choice rather than invalidating saved profiles.
static constexpr unsigned visibleFilterIds[]={0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,17,18,20,22,24};
static unsigned normalizeFilter(unsigned p){
    switch(p){
        case 15:return 14;
        case 16:case 19:return 17;
        case 21:return 22;
        case 23:return 24;
        default:return p<=24?p:0;
    }
}
static unsigned stepFilter(unsigned p,int direction){
    constexpr unsigned n=sizeof(visibleFilterIds)/sizeof(visibleFilterIds[0]);
    p=normalizeFilter(p);
    unsigned i=0;
    for(;i<n;++i) if(visibleFilterIds[i]==p) break;
    return visibleFilterIds[(i+n+direction)%n];
}
void OnFilterChanged(ConfigItemMultipleValues*,uint32_t value) { if(value<=24 && normalizeFilter(value)==value) { pendingFilter=value; filterPending=true; } }


 // Independent TV PWL experiment. No scaler register writes.
 static constexpr uintptr_t lut(unsigned r) { return 0xFC200000u+4*r; }
 static uint32_t colourStock[2][384]{}, colourCurrent[2][384]{};
 static bool colourActive=false, colourFault=false, colourPending=false;
 static bool colourQueued=false;
 // ID 35 is reserved for migration of the former OLED Cinema profile.
 static constexpr unsigned kCinematicDetail=36;
 static constexpr unsigned kCinematicMatrix=37, kCinematicTone=38;
 static bool validColour(unsigned p) {return p<=34 || (p>=kCinematicDetail && p<=kCinematicTone);}
 static unsigned pendingColour=0;
 static unsigned desiredColour=0;
 static std::mutex colourLifecycleMutex;
 static bool colourMenuOpen=false;
 static unsigned colourChecks=0;
 static bool incomingDisplayPending=false;
 static OSTime colourNextCheck=0;
 static void armColourChecks(){colourChecks=240;colourNextCheck=OSGetTime();}
 static const char* colourStatus="Colour: stock";
 static bool colourTransfer(unsigned bank,uint32_t* data,bool write) {
   const unsigned regs[]={0x1920,0x1921,0x1922,0x1926,0x1927};
   uint32_t saved[5]; for(unsigned i=0;i<5;i++) saved[i]=rd(lut(regs[i]));
   if(saved[0]>1||saved[1]>1||saved[2]>255||saved[3]>1||saved[4]>63) {colourStatus="Colour: selector snapshot refused";return false;}
   if(bank>1||rd(lut(0x1930+bank*0x200))!=0x10101u) {colourStatus="Colour: LUT control mismatch";return false;}
   auto set=[](unsigned r,uint32_t v){wr(lut(r),v);return rd(lut(r))==v;};
   bool ok=set(0x1920,bank)&&set(0x1926,bank)&&set(0x1921,1)&&set(0x1922,0);
   if(!ok) colourStatus="Colour: selector setup failed";
   if(write&&ok) ok=set(0x1927,63);
   if(ok) for(unsigned i=0;i<384;i++) {
     if(write) wr(lut(0x1924),data[i]); else data[i]=rd(lut(0x1924));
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
 static constexpr uint32_t matrixMono[2][13]={{1,0x5560,0x5540,0x5560,0x86000000,0x5560,0x5540,0x5560,0x86000000,0x5560,0x5540,0x5560,0x86000000},{1,0,0,0,0x02000000,0x4920,0x4900,0x4920,0x86898000,0,0,0,0x02000000}};
 static constexpr unsigned matrixChroma[]={1,2,3,9,10,11};
 static uintptr_t matrixAddr(unsigned b,unsigned i){return lut(0x18E0+b*0x200+i);}
 static bool matrixMatch(const uint32_t (&want)[2][13]){
   bool ok=true;
   for(unsigned b=0;b<2;b++) for(unsigned i=0;i<13;i++) ok=(rd(matrixAddr(b,i))==want[b][i])&&ok;
   return ok;
 }
 static bool restoreMatrix(){
   wr(matrixAddr(0,0),0);
   for(unsigned i=1;i<13;i++) wr(matrixAddr(0,i),0);
   for(unsigned i=1;i<13;i++) if(rd(matrixAddr(1,i))!=matrixStock[1][i]) wr(matrixAddr(1,i),matrixStock[1][i]);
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
   if((p>=18 && p<=20)||p==16||p==17||p==22||p==23||p==kCinematicDetail||p==kCinematicMatrix){
     const double sat=(p==kCinematicDetail||p==kCinematicMatrix)?1.10:p==18?0.65:p==19?1.15:p==20?1.30:0.18;
     static constexpr double rec709Luma[3]={0.2126,0.7152,0.0722};
     // Preserve original GamePad luminance for saturation profiles.
     for(unsigned i=5;i<=7;i++) matrixCurrent[1][i]=matrixStock[1][i];
     for(unsigned row=0;row<3;row++) for(unsigned c=0;c<3;c++) {
       unsigned i=1+4*row+c;
       // Rec.709 luma-preserving saturation in the RGB-coded TV path;
       // keep all legacy matrix profiles on their original coefficients.
       const double luma=(p==kCinematicDetail||p==kCinematicMatrix)?rec709Luma[c]:double(matrixMono[0][1+c])/65536.0;
       double v=sat*(row==c?1.0:0.0)+(1.0-sat)*luma;
       int q=int(std::round(v*2048.0))*32;
       matrixCurrent[0][i]=q<0?(0x80000000u|uint32_t(65536+q)):uint32_t(q);
     }
     // Quantize off-diagonal terms first, then enforce unity row sum.
     for(unsigned row=0;row<3;row++){
       int sum=0;
       for(unsigned c=0;c<3;c++) if(c!=row){
         uint32_t raw=matrixCurrent[0][1+4*row+c];
         sum+=int(raw&0xffffu)-(raw&0x80000000u?65536:0);
       }
       matrixCurrent[0][1+5*row]=uint32_t(65536-sum);
     }
     for(unsigned i:matrixChroma){uint32_t raw=matrixStock[1][i];int q=int(raw&0xffffu)-(raw&0x80000000u?65536:0);q=int(std::round(q*sat/32.0))*32;matrixCurrent[1][i]=q<0?(0x80000000u|uint32_t(65536+q)):uint32_t(q);}
   }
   // Restore original TV sepia row gains after the validated translation.
   // Leave DRC coefficients and all LUTs unchanged.
   if(p==16||p==22||p==23){
     const double tint[3][3]={{1.0,0.90,0.60},{1.0,0.86,0.68},{1.0,0.76,0.49}};
     const unsigned k=p==16?0:p-21;
     for(unsigned row=0;row<3;row++) for(unsigned c=0;c<3;c++){
       const unsigned i=1+4*row+c;
       matrixCurrent[0][i]=uint32_t(std::round(double(matrixCurrent[0][i])*tint[k][row]/32.0))*32u;
     }
   }
   matrixActive=true;colourActive=true;
   for(unsigned i=1;i<13;i++) wr(matrixAddr(0,i),matrixCurrent[0][i]);
   wr(matrixAddr(0,0),1);
   for(unsigned i=1;i<13;i++) if(matrixCurrent[1][i]!=matrixStock[1][i]) wr(matrixAddr(1,i),matrixCurrent[1][i]);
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
     if(lutActive) { uint32_t check[384]{}; for(unsigned b=0;b<2;b++) if(!colourTransfer(b,check,false)||!colourEqual(check,colourCurrent[b])){colourFault=true;colourStatus="LUT changed externally - reboot";return false;} }
     if(!restoreMatrix()) return false;
     if(!lutActive) return true;
   }
   uint32_t check[384]{};
   for(unsigned b=0;b<2;b++) {
     if(!colourTransfer(b,check,false)||!colourEqual(check,colourCurrent[b])) {
       colourFault=true; colourStatus="Colour changed externally - reboot"; return false;
     }
   }
   return rollbackColour();
 }
 // A title transition may reset hardware before our release callback.
 // Clear stale ownership only after positively identifying stock hardware.
 static bool recoverColourAtForeground(){
   if(!colourFault && !colourActive) return true;
   // Classify each output independently before any writes. Unknown states
   // remain locked out; only stock or our last verified target is accepted.
   bool matrixNeedsRestore=false, lutNeedsRestore=false;
   for(unsigned b=0;b<2;b++){
     // HOME may reset individual matrix registers before the rest of the bank.
     // Accept only stable values individually identified as stock or our target.
     uint32_t snapshot[13]{};
     for(unsigned i=0;i<13;i++){
       const uint32_t v=rd(matrixAddr(b,i));
       snapshot[i]=v;
       if(v!=matrixStock[b][i] && (!matrixActive || v!=matrixCurrent[b][i])) return false;
       matrixNeedsRestore |= v!=matrixStock[b][i];
     }
     for(unsigned i=0;i<13;i++) if(rd(matrixAddr(b,i))!=snapshot[i]) return false;
   }
   uint32_t check[384]{};
   for(unsigned b=0;b<2;b++){
     if(!colourTransfer(b,check,false)) return false;
     bool stock=true, owned=lutActive;
     for(unsigned i=0;i<384;i++){
       unsigned j=i/3;
       stock=stock && check[i]==(((j==127?448u:512u)<<16)|(j*512u));
       owned=owned && check[i]==colourCurrent[b][i];
     }
     if(!stock && !owned) return false;
     lutNeedsRestore |= !stock;
   }
   if(matrixNeedsRestore && !restoreMatrix()) {colourFault=true;return false;}
   if(lutNeedsRestore && !rollbackColour()) {colourFault=true;return false;}
   if(!matrixMatch(matrixStock)){colourFault=true;return false;}
   for(unsigned b=0;b<2;b++){
     if(!colourTransfer(b,check,false)){colourFault=true;return false;}
     for(unsigned i=0;i<384;i++){
       unsigned j=i/3;
       if(check[i]!=(((j==127?448u:512u)<<16)|(j*512u))){colourFault=true;return false;}
     }
   }
   matrixActive=false;lutActive=false;colourActive=false;colourFault=false;
   colourStatus="Colour: stock reset verified";
   return true;
 }
 // Near-identity, symmetric contrast swing. Preserve the original tonal
 // distribution rather than imposing separate compressed tonal zones.
 static double cinematicDetailCurve(double x){
   return x+0.12*x*(1.0-x)*(2.0*x-1.0);
 }
 static bool applyColour(unsigned p) {
   if(!validColour(p)) return false;
   if(colourFault || (colourActive && !restoreColour())) {
     if(!recoverColourAtForeground()){colourStatus="Colour: reset not stock - retry in foreground";return false;}
   }
   if(!p) return true;
   if(p==15 || (p>=18 && p<=20) || p==kCinematicMatrix) return applyMatrix(p);
   uint32_t check[384]{};
   // Serialized by colourLifecycleMutex; avoid enlarged LUT workspace on game render stacks.
   static uint32_t target[2][384]{};
   for(unsigned b=0;b<2;b++) {
     if(!colourTransfer(b,colourStock[b],false)||!colourTransfer(b,check,false)) return false;
     if(!colourEqual(check,colourStock[b])) {colourStatus="Colour: capture mismatch";return false;}
     for(unsigned i=0;i<384;i++) {
       unsigned j=i/3;
       uint32_t expected=((j==127?448u:512u)<<16)|(j*512u);
       if(colourStock[b][i]!=expected) {colourStatus="Colour: non-stock LUT refused";return false;}
     }
   }
   for(unsigned b=0;b<2;b++) {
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
     if(p==16 || p==17) { y=p==16?x:x*x*(3-2*x); }
     if(p==22) { y=0.025+0.975*(0.65*x+0.35*x*x*(3-2*x)); }
     if(p==23) { y=x+0.45*x*(1-x)*(2*x-1); }
     if(p==16||p==17||p==22||p==23){
       const double warmth[4][3]={{0.22,0.08,-0.18},{0.08,0.02,-0.06},{0.24,-0.02,-0.16},{0.35,-0.10,-0.22}};
       const double drcTint[3][3]={{0.55,0.12,-0.65},{0.55,-0.08,-0.58},{0.78,-0.24,-0.70}};
       const double w=(b==1&&(p==16||p==22||p==23))?drcTint[p==16?0:p-21][c]:warmth[p<=17?p-16:p-20][c];
       y+=y*(1-y)*w;
     }
     if(p==24) { const double heat[3]={0.95,0.35,-0.95}; y=x+x*(1-x)*heat[c]; }
     // Static psychedelic channel separation; no temporal modulation.
     if(p==25) { const double gamma[3]={1.85,0.65,2.45}; double t=std::pow(x,gamma[c]); y=t+0.65*t*(1-t)*(2*t-1); }
     if(p>=26 && p<=34) {
       static constexpr double grades[9][9]={{0,1,0.85,0.15,-0.12,-0.18,0.3,0.04,-0.1},{0,1,0.9,-0.12,-0.04,0.1,0.08,0.1,0.16},{0,1,0.42,0.2,-0.1,0.12,0.35,0.12,-0.2},{0.055,0.96,-0.55,0.1,0.02,0.12,0.12,0.06,0.1},{0,1,0.35,-0.35,-0.12,0.48,0,0,0},{0,1,0.35,-0.18,0.36,0.05,0.32,0.12,-0.2},{0,1,0.95,0,0,0,0,0,0},{0,1,0.4,-0.42,0.23,0.35,0.42,0.12,-0.32},{0,1,0.55,0.02,0.25,0.35,0.16,0.22,0.08}};
       const double* g=grades[p-26];
       const double t=x+g[2]*x*(1-x)*(2*x-1);
       y=g[0]+(g[1]-g[0])*(t+t*(1-t)*(g[3+c]*(1-t)+g[6+c]*t));
     }
     if(p==kCinematicDetail||p==kCinematicTone) y=cinematicDetailCurve(x);
     if(!(y>=0.0 && y<=1.0)) { colourStatus="Colour: curve range rejected"; return false; }
     q[c][i]=unsigned(std::round(y*1023.0))*64u;
     if(i&&(q[c][i]<q[c][i-1] || q[c][i]-q[c][i-1]>65535u)) { colourStatus="Colour: curve slope rejected"; return false; }
   }
   }
   for(unsigned i=0;i<128;i++) for(unsigned c=0;c<3;c++) target[b][3*i+c]=((q[c][i+1]-q[c][i])<<16)|q[c][i];
   // Descending staircase with zero delta avoids assuming signed slope support.
   if(p==7) for(unsigned i=0;i<128;i++) for(unsigned c=0;c<3;c++) target[b][3*i+c]=(1023u-(i*1023u+63u)/127u)*64u;
   }
   if((p==16||p==17||p==22||p==23)&&!applyMatrix(p)) return false;
   // OLED Cinema and Acid Trip keep their original matrix. Cinematic Detail
   // uses Rec.709 TV luma weights with a modest 1.10x chroma gain.
   if((p==21||p==25)&&!applyMatrix(19)) return false;
   if(p==kCinematicDetail&&!applyMatrix(kCinematicDetail)) return false;
   if(p>=26 && p<=34) {
     static constexpr unsigned matrixProfile[9]={18,18,19,18,0,19,15,19,20};
     const unsigned m=matrixProfile[p-26];
     if(m && !applyMatrix(m)) return false;
   }
   lutActive=true;
   bool ok=true;
   for(unsigned b=0;b<2&&ok;b++) ok=colourTransfer(b,target[b],true);
   for(unsigned b=0;b<2;b++) { bool verified=colourTransfer(b,check,false)&&colourEqual(check,target[b]); ok=verified&&ok; }
   if(!ok) {
     bool recovered=rollbackColour();
     if(matrixActive) {bool m=restoreMatrix(); recovered=m&&recovered; colourFault=!recovered;}
     colourStatus=recovered?"Colour rejected - both stock restored":"Colour recovery failed - reboot"; return false;
   }
   for(unsigned b=0;b<2;b++) for(unsigned i=0;i<384;i++) colourCurrent[b][i]=target[b][i];
   colourActive=true; colourStatus="Colour: both LUTs verified"; return true;
 }
 constexpr WUPSConfigItemMultipleValues::ValuePair colourOptions[]={{0,"Stock"},{1,"Shadow Detail"},{2,"Deep Tone"},{3,"Balanced Contrast"},{4,"HDR (SDR)"},{5,"HDR Ultra (SDR)"},{6,"High Contrast"},{7,"Invert All Colours"},{8,"Golden Hour"},{9,"Arctic"},{10,"Velvet"},{11,"Cinema 35"},{12,"Channel 0 Suppression"},{13,"Channel 1 Suppression"},{14,"Channel 2 Suppression"},{15,"Silver Screen (Monochrome)"},{16,"Sepia Gold"},{17,"Classic Photographic"},{18,"Muted Colour"},{19,"Vivid Natural"},{20,"Technicolor"},{21,"OLED Cinema"},{22,"1920s Cinema"},{23,"Old West"},{24,"Flavour Country"},{25,"Acid Trip"},{26,"Technicolor Noir"},{27,"Bleach Bypass"},{28,"Kodachrome"},{29,"Pastel Cinema"},{30,"Midnight Blue"},{31,"Emerald Cinema"},{32,"Silver Gelatin"},{33,"Cinematic Teal & Orange"},{34,"Velvia"},{kCinematicDetail,"Cinematic Detail"},{kCinematicMatrix,"Cinematic Matrix"},{kCinematicTone,"Cinematic Tone"}};
 void OnColourChanged(ConfigItemMultipleValues*,uint32_t value) { std::lock_guard<std::mutex> lock(colourLifecycleMutex); if(validColour(value)){pendingColour=value;desiredColour=value;colourPending=true;} }

constexpr AVMTvResolution kDefaultResolution = AVM_TV_RESOLUTION_720P;
constexpr uint32_t k480p43 = 0x100u; // Menu only, never passed to AVM.
uint32_t gCurrentResolution = kDefaultResolution;
uint32_t gPendingResolution = kDefaultResolution;
bool gApplyOnMenuClose = false;
uint64_t gRelaunchTitleId = 0;

constexpr WUPSConfigItemMultipleValues::ValuePair kResolutionOptions[] = {
    {AVM_TV_RESOLUTION_1080P, "1080p"},
    {AVM_TV_RESOLUTION_1080I, "1080i"},
    {AVM_TV_RESOLUTION_720P, "720p"},
    {AVM_TV_RESOLUTION_480P, "480p"},
    {k480p43, "480p 4:3"},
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

    AVMTvResolution oldRes{};
    AVMTvAspectRatio oldAspect{};
    if (AVMReadSystemVideoResConfig(&oldRes) != 0 ||
        AVMReadSystemAspectRatioConfig(&oldAspect) != 0) return false;
    const auto resolution = value == k480p43 ? AVM_TV_RESOLUTION_480P : static_cast<AVMTvResolution>(value);
    const auto aspect = value == k480p43 ? AVM_TV_ASPECT_RATIO_4_3 : AVM_TV_ASPECT_RATIO_16_9;
    // Return to wide before leaving SD. Enter SD before requesting 4:3.
    auto setLive = [](AVMTvResolution res, AVMTvAspectRatio ratio) {
        if (ratio == AVM_TV_ASPECT_RATIO_16_9 && !AVMSetTVAspectRatio(ratio)) return false;
        return AVMSetTVScanResolution(res) == 0 &&
               (ratio == AVM_TV_ASPECT_RATIO_16_9 || AVMSetTVAspectRatio(ratio));
    };
    AVMTvResolution savedRes{};
    AVMTvAspectRatio savedAspect{};
    if (!setLive(resolution, aspect)) {
        setLive(oldRes, oldAspect);
        return false;
    }
    if (AVMWriteSystemVideoResConfig(resolution) != 0 ||
        (oldAspect != aspect && AVMWriteSystemAspectRatioConfig(aspect) != 0) ||
        AVMReadSystemVideoResConfig(&savedRes) != 0 || savedRes != resolution ||
        AVMReadSystemAspectRatioConfig(&savedAspect) != 0 || savedAspect != aspect) {
        setLive(oldRes, oldAspect);
        AVMWriteSystemVideoResConfig(oldRes);
        AVMWriteSystemAspectRatioConfig(oldAspect);
        return false;
    }
    gCurrentResolution = value;
    return true;
}

// Selecting a resolution only stages it. It does not write the system setting.
void OnResolutionChanged(ConfigItemMultipleValues* item, uint32_t newValue)
{
    (void)item;
    if (IsSupportedResolution(newValue))
    {
        gPendingResolution = newValue;
    }
}

void OnApplyAndRelaunchToggled(ConfigItemBoolean* item, bool value)
{
    std::lock_guard<std::mutex> lock(colourLifecycleMutex);
    (void)item;
    if (!value)
    {
        return;
    }

    // Suppress outgoing reapplication before restoring any custom state.
    gRelaunchTitleId = OSGetTitleID();
    gApplyOnMenuClose = true;
    if(exitRequested || colourFault || (colourActive && (!(foregroundOwned || (ProcUIIsRunning() && ProcUIInForeground())) || !restoreColour())) || recoveryFailed || ((scalerActive || auxDirty || nearestActive) &&
       (!foregroundOwned || !restoreScaler() || auxDirty || scalerActive || nearestActive))) {
        gApplyOnMenuClose=false;
        gRelaunchTitleId=0;
        filterStatus="Resolution blocked: unsafe scaler state - reboot";
    }
}


// Persist selections only, never hardware snapshots.
static uint32_t savedProfiles=0xffffffffu;
static void loadProfiles(){
    uint32_t value=0;
    if(WUPSStorageAPI_GetU32(nullptr,"displayProfiles",&value)==WUPS_STORAGE_ERROR_SUCCESS &&
       (value>>8)<=24 && (validColour(value&255u) || (value&255u)==35u)){
        // Earlier cinematic builds stored OLED Cinema at 35, identical to profile 21.
        const unsigned savedColour=value&255u;
        desiredColour=pendingColour=(savedColour==35u ? 21u : savedColour);
        desiredFilter=pendingFilter=normalizeFilter(value>>8);
        savedProfiles=value;
    }
}
static void saveProfiles(){
    const uint32_t value=(desiredFilter<<8)|desiredColour;
    if(value==savedProfiles) return;
    if(WUPSStorageAPI_StoreU32(nullptr,"displayProfiles",value)==WUPS_STORAGE_ERROR_SUCCESS &&
       WUPSStorageAPI_SaveStorage(false)==WUPS_STORAGE_ERROR_SUCCESS) savedProfiles=value;
}
// Per-title opt-in sampler experiment. Never persist an experimental bias.
static bool textureSupported=false;
static unsigned textureMode=0;
// Negative LOD bias magnitudes in software sampler units (1/64 mip).
static constexpr uint32_t kForceMipZero=0xffffffffu;
static constexpr uint32_t textureSteps[]={0,32,64,96,192,320,kForceMipZero,0,0};
static std::atomic<uint32_t> textureBiasSteps{0};
static std::atomic<uint32_t> textureCalls{0}, textureApplied{0}, textureListSkipped{0};
static std::atomic<uint32_t> textureViews{0}, textureMultiMipViews{0}, textureShiftedViews{0};
static OSTime textureNextRefresh=0;
static void resetTextureCounters(){
    textureBiasSteps.store(0,std::memory_order_relaxed);
    textureCalls.store(0,std::memory_order_relaxed);
    textureApplied.store(0,std::memory_order_relaxed);
    textureListSkipped.store(0,std::memory_order_relaxed);
    textureViews.store(0,std::memory_order_relaxed);
    textureMultiMipViews.store(0,std::memory_order_relaxed);
    textureShiftedViews.store(0,std::memory_order_relaxed);
    textureNextRefresh=0;
}
static bool isBotwTitle(){
    const uint64_t id=OSGetTitleID();
    return id==0x00050000101C9300ULL || id==0x00050000101C9400ULL || id==0x00050000101C9500ULL;
}
// Engine grass distance/density candidate documented by Crementif's
// v208 Wii U Draw Distance graphics pack. Do not assume relocations or
// writable mappings on native hardware; only touch the exact stock word.
static constexpr uint32_t kGrassAddr=0x1030A774u;
static constexpr uint32_t kGrassStock=std::bit_cast<uint32_t>(1000.0f);
static uint32_t grassOwned=0;
static bool grassFault=false;
static int grassVersion=-1;
static const char* grassStatus="Not tested";
static char grassDiagnostic[96]{};
static bool grassAddressWritable(){
    if(!isBotwTitle() || !OSIsAddressValid(kGrassAddr) ||
        OSQueryVirtAddr(kGrassAddr)!=OS_MAP_MEMORY_READ_WRITE) return false;
    uint32_t base=0,size=0;
    OSGetDataPhysAddrRange(&base,&size);
    const uint32_t phys=OSEffectiveToPhysical(kGrassAddr);
    return phys!=0 && size>=4 && phys>=base && phys-base<=size-4;
}
// Diagnostic only. No access if the address is not validated/mapped.
static void reportGrassGuard(){
    const bool valid=OSIsAddressValid(kGrassAddr);
    const unsigned query=unsigned(OSQueryVirtAddr(kGrassAddr));
    uint32_t base=0,size=0;
    OSGetDataPhysAddrRange(&base,&size);
    const uint32_t phys=valid?OSEffectiveToPhysical(kGrassAddr):0;
    const bool data=phys!=0 && size>=4 && phys>=base && phys-base<=size-4;
    if(valid && phys!=0){
        const uint32_t word=rd(kGrassAddr);
        std::snprintf(grassDiagnostic,sizeof(grassDiagnostic),"Refused V%u Q%u P%u W%08X",unsigned(valid),query,unsigned(data),unsigned(word));
    }else std::snprintf(grassDiagnostic,sizeof(grassDiagnostic),"Refused V%u Q%u P%u W--------",unsigned(valid),query,unsigned(data));
    grassStatus=grassDiagnostic;
}
static bool verifyGrassVersion(){
    if(grassVersion>=0) return grassVersion==208;
    const int handle=MCP_Open();
    if(handle<0){grassVersion=0;return false;}
    alignas(64) MCPTitleListType info{};
    const uint64_t updateId=OSGetTitleID()|0x0000000e00000000ULL;
    const int result=MCP_GetTitleInfo(handle,updateId,&info);
    MCP_Close(handle);
    grassVersion=result==0?int(info.titleVersion):0;
    return grassVersion==208;
}
static bool restoreGrass(){
    if(!grassOwned) return !grassFault;
    if(!grassAddressWritable() || rd(kGrassAddr)!=grassOwned){
        grassFault=true;grassStatus="Restore refused - relaunch";return false;
    }
    wr(kGrassAddr,kGrassStock);
    DCFlushRange(reinterpret_cast<void*>(kGrassAddr),4);
    if(rd(kGrassAddr)!=kGrassStock){grassFault=true;grassStatus="Restore failed - relaunch";return false;}
    grassOwned=0;grassStatus="Stock restored";return true;
}
static void applyGrass(unsigned mode){
    if(grassFault) return;
    const uint32_t target=std::bit_cast<uint32_t>(mode==7?900.0f:700.0f);
    if(grassOwned==target && grassAddressWritable() && rd(kGrassAddr)==target) return;
    if(grassOwned && !restoreGrass()) return;
    if(!verifyGrassVersion()){grassStatus="Refused: v208 update not verified";return;}
    if(!grassAddressWritable()){reportGrassGuard();return;}
    if(rd(kGrassAddr)!=kGrassStock){grassStatus="Refused: stock value mismatch";return;}
    wr(kGrassAddr,target);
    DCFlushRange(reinterpret_cast<void*>(kGrassAddr),4);
    if(rd(kGrassAddr)!=target){grassFault=true;grassStatus="Write not verified - relaunch";return;}
    grassOwned=target;grassStatus="Applied";
}
static void updateTextureBias(){
    const bool allowed=textureSupported && foregroundOwned && !exitRequested &&
        !colourMenuOpen && !gApplyOnMenuClose;
    textureBiasSteps.store(allowed?textureSteps[textureMode]:0u,std::memory_order_relaxed);
    if(allowed && textureMode>=7) applyGrass(textureMode);
    else if(grassOwned && foregroundOwned) restoreGrass();
}
static constexpr WUPSConfigItemMultipleValues::ValuePair textureOptions[]={
    {0,"Stock"},{1,"HD Detail (-0.5)"},{2,"Ultra HD Detail (-1.0)"},{3,"Extreme Detail (-1.5)"},{4,"LOD Test (-3.0)"},{5,"LOD Test (-5.0)"},{6,"Force Mip 0 (test)"},{7,"Engine Grass 900"},{8,"Engine Grass 700"}};
static void OnTextureChanged(ConfigItemMultipleValues*,uint32_t value){
    std::lock_guard<std::mutex> lock(colourLifecycleMutex);
    if(textureSupported && value<=8 && textureMode!=value){resetTextureCounters();textureMode=value;}
}
static unsigned overlayRows(){return textureSupported?3u:2u;}
static bool overlayReady=false, overlayOpen=false;
static unsigned overlayRow=0;
static uint32_t overlayHeld=0;
static NotificationModuleHandle overlayHandles[3]{};
static int overlayRequest=0;
static bool overlayChordHeld=false;
static bool compactOverlay(){
    const auto id=OSGetTitleID();
    return id==0x0005000010110100ULL || id==0x0005000010110600ULL || id==0x0005000010136400ULL;
}
static void overlayText(unsigned row,char* out,size_t n){
    static const char* const cn[]={"Stock","Shadow Detail","Deep Tone","Balanced Contrast","HDR (SDR)","HDR Ultra (SDR)","High Contrast","Invert All Colours","Golden Hour","Arctic","Velvet","Cinema 35","Channel 0 Suppression","Channel 1 Suppression","Channel 2 Suppression","Silver Screen (Monochrome)","Sepia Gold","Classic Photographic","Muted Colour","Vivid Natural","Technicolor","OLED Cinema","1920s Cinema","Old West","Flavour Country","Acid Trip","Technicolor Noir","Bleach Bypass","Kodachrome","Pastel Cinema","Midnight Blue","Emerald Cinema","Silver Gelatin","Cinematic Teal & Orange","Velvia","Cinematic Detail","Cinematic Matrix","Cinematic Tone"};
    static const char* const fn[]={"Stock","High Detail Lanczos","Balanced Mitchell","Crisp Catmull-Rom","Reduced-ringing Lanczos","Soft B-spline","V Precision + Y","V Ultra + Y","X Catmull-Rom","Y Smoothstep","Nearest","Smoothstep Clean","Smoothstep Detail","Smoothstep Boost","Spatial Microcontrast 12%","Spatial Microcontrast 6%","Spatial Microcontrast 18%","Spatial Microcontrast 24%","Spatial Fine 24%","Spatial Wide 24%","Spatial Multi-scale 24%","Spatial Multi-scale 30%","Spatial Multi-scale 36%","Spatial Refined 30%","Spatial Refined 36%"};
    static const char* const tn[]={"Stock","HD Detail (-0.5)","Ultra HD Detail (-1.0)","Extreme Detail (-1.5)","LOD Test (-3.0)","LOD Test (-5.0)","Force Mip 0 (test)","Engine Grass 900","Engine Grass 700"};
    const char* name=row==0?cn[desiredColour>=kCinematicDetail?desiredColour-1:desiredColour]:row==1?fn[desiredFilter]:tn[textureMode];
    if(row==2 && textureMode>=7){
        std::snprintf(out,n,"%c %s | %s",overlayRow==row?'>':' ',name,grassStatus);
    }else if(row==2 && textureMode){
        const unsigned calls=textureCalls.load(std::memory_order_relaxed);
        const unsigned applied=textureApplied.load(std::memory_order_relaxed);
        const unsigned lists=textureListSkipped.load(std::memory_order_relaxed);
        if(textureMode==6){
            const unsigned views=textureViews.load(std::memory_order_relaxed);
            const unsigned multi=textureMultiMipViews.load(std::memory_order_relaxed);
            const unsigned shifted=textureShiftedViews.load(std::memory_order_relaxed);
            std::snprintf(out,n,"%c Mip0 A %u/%u DL %u | Multi %u/%u B %u",overlayRow==row?'>':' ',applied,calls,lists,multi,views,shifted);
        }else std::snprintf(out,n,"%c Texture: %s | Applied %u/%u | DL %u",overlayRow==row?'>':' ',name,applied,calls,lists);
    }else std::snprintf(out,n,"%c %s: %.60s",overlayRow==row?'>':' ',row==0?"Colour":row==1?"Sharpness":"Texture Detail",name);
}
static void closeOverlay(){
    overlayOpen=false; overlayRequest=0;
    float delay=0;
    for(int i=2;i>=0;--i) if(overlayHandles[i]){
        NotificationModule_FinishDynamicNotification(overlayHandles[i],delay);
        overlayHandles[i]=0; delay+=0.04f;
    }
}
static void refreshOverlay(){
    char line[128]{};
    if(compactOverlay()){
        overlayText(overlayRow,line,sizeof(line));
        if(overlayHandles[0]) NotificationModule_UpdateDynamicNotificationText(overlayHandles[0],line);
    }else for(unsigned i=0;i<overlayRows();i++){
        overlayText(i,line,sizeof(line));
        if(overlayHandles[i]) NotificationModule_UpdateDynamicNotificationText(overlayHandles[i],line);
    }
}
static void toggleOverlay(){
    if(!overlayReady||colourMenuOpen||exitRequested||gApplyOnMenuClose) return;
    if(overlayOpen){closeOverlay();return;}
    overlayRow=0;overlayHeld=0;
    char line[128]{};
    for(int i=compactOverlay()?0:int(overlayRows())-1;i>=0;--i){
        overlayText(i,line,sizeof(line));
        if(NotificationModule_AddDynamicNotification(line,&overlayHandles[i])!=NOTIFICATION_MODULE_RESULT_SUCCESS){closeOverlay();return;}
    }
    overlayOpen=true;
}

WUPSConfigAPICallbackStatus ConfigMenuOpenedCallback(WUPSConfigCategoryHandle rootHandle)
{
    std::lock_guard<std::mutex> lock(colourLifecycleMutex);
    closeOverlay();
    colourMenuOpen=true;
    updateTextureBias();
    WUPSConfigCategory root(rootHandle);
    try
    {
        root.add(WUPSConfigItemStub::Create("WARNING: Save game first"));
        root.add(WUPSConfigItemStub::Create(filterStatus));
        root.add(WUPSConfigItemStub::Create(colourStatus));
        root.add(WUPSConfigItemMultipleValues::CreateFromValue(std::optional<const std::string>("colour"),"V Ultra Colour (TV + GamePad)",0,pendingColour,std::span<const WUPSConfigItemMultipleValues::ValuePair>(colourOptions),OnColourChanged));
        root.add(WUPSConfigItemMultipleValues::CreateFromValue(std::optional<const std::string>("scaler"),"TV Hardware Filter (experimental)",0,pendingFilter,std::span<const WUPSConfigItemMultipleValues::ValuePair>(filterOptions),OnFilterChanged));
        if(textureSupported) root.add(WUPSConfigItemMultipleValues::CreateFromValue(std::optional<const std::string>("texture"),"Texture Detail (BOTW experimental)",0,textureMode,std::span<const WUPSConfigItemMultipleValues::ValuePair>(textureOptions),OnTextureChanged));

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
        colourMenuOpen=false;
        updateTextureBias();
        return WUPSCONFIG_API_CALLBACK_RESULT_ERROR;
    }
    return WUPSCONFIG_API_CALLBACK_RESULT_SUCCESS;
}

void ConfigMenuClosedCallback()
{
    std::lock_guard<std::mutex> lock(colourLifecycleMutex);
    colourMenuOpen=false;
    if(!incomingDisplayPending) colourChecks=0;
    if (!gApplyOnMenuClose)
    {
        // HOME may resume without a fresh application-start callback.
        if(ProcUIIsRunning() && ProcUIInForeground() && !ProcUIInShutdown()) {foregroundOwned=true;exitRequested=false;}
        if(colourPending) {
            colourPending=false;
            if(!exitRequested && (foregroundOwned || (ProcUIIsRunning() && ProcUIInForeground() && !ProcUIInShutdown()))) { if(colourFault) recoverColourAtForeground(); colourQueued=false; applyColour(pendingColour); }
            else if(!exitRequested) { colourQueued=true; colourStatus="Colour: queued for foreground"; }
            else { colourQueued=false; colourStatus="Colour: exit in progress"; }
        }
        if(filterPending) { filterPending=false; desiredFilter=pendingFilter; if(foregroundOwned && !exitRequested) applyScaler(desiredFilter); pendingFilter=desiredFilter; }
        updateTextureBias();
        return;
    }
    colourQueued=false; colourPending=false;
    if(filterPending) desiredFilter=pendingFilter;
    filterPending=false;
    // Resolution switching does not require scaler foreground ownership
    // when no custom hardware state needs restoration.
    if(exitRequested || colourFault || (colourActive && (!(foregroundOwned || (ProcUIIsRunning() && ProcUIInForeground())) || !restoreColour())) || recoveryFailed || ((scalerActive || auxDirty || nearestActive) &&
       (!foregroundOwned || !restoreScaler() || auxDirty || scalerActive || nearestActive))) {
        gApplyOnMenuClose=false;
        gRelaunchTitleId=0;
        filterStatus="Resolution blocked: unsafe scaler state - reboot";
        updateTextureBias();
        return;
    }
    pendingFilter=desiredFilter;

    // One-shot: never repeat the launch on a subsequent menu close.
    exitRequested=true;
    updateTextureBias();
    gApplyOnMenuClose = false;
    const uint64_t titleId = gRelaunchTitleId;
    gRelaunchTitleId = 0;

    if (!SetResolution(static_cast<uint32_t>(gPendingResolution)))
    {
        exitRequested=false;
        filterStatus="Resolution apply failed (AVM)";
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
    loadProfiles();
    overlayReady=NotificationModule_InitLibrary()==NOTIFICATION_MODULE_RESULT_SUCCESS;
    AVMTvResolution configuredResolution = kDefaultResolution;
    if (AVMReadSystemVideoResConfig(&configuredResolution) == 0 &&
        IsSupportedResolution(static_cast<uint32_t>(configuredResolution)))
    {
        AVMTvAspectRatio aspect{};
        gCurrentResolution = configuredResolution == AVM_TV_RESOLUTION_480P &&
            AVMReadSystemAspectRatioConfig(&aspect) == 0 && aspect == AVM_TV_ASPECT_RATIO_4_3
            ? k480p43 : static_cast<uint32_t>(configuredResolution);
    }
    gPendingResolution = gCurrentResolution;

    WUPSConfigAPIOptionsV1 configOptions = {.name = "Quick Resolution v2.1.18 Experimental"};
    (void)WUPSConfigAPI_Init(configOptions, ConfigMenuOpenedCallback, ConfigMenuClosedCallback);
}

// Match ScalerProbe: restore before surrendering foreground ownership.
// Never access display registers from late application teardown.
ON_APPLICATION_START()
{
    std::lock_guard<std::mutex> lock(colourLifecycleMutex);
    closeOverlay();
    textureBiasSteps.store(0,std::memory_order_relaxed);
    textureSupported=isBotwTitle();
    textureMode=0;
    grassOwned=0; grassFault=false; grassVersion=-1; grassStatus="Not tested";
    resetTextureCounters();
    colourMenuOpen=false;colourChecks=0;
    incomingDisplayPending=true;
    if(colourActive) colourFault=true;
    colourStatus="Colour: awaiting foreground verification";
    pendingColour=desiredColour; colourPending=false; colourQueued=desiredColour!=0;
    if(scalerActive) recoveryFailed=true;
    appliedFilter=0; pendingFilter=desiredFilter; filterPending=false;
    foregroundOwned=false; exitRequested=false;
    filterStatus="Stock / not applied";
}
ON_ACQUIRED_FOREGROUND()
{
    std::lock_guard<std::mutex> lock(colourLifecycleMutex);
    armColourChecks();
    foregroundOwned=true;
    exitRequested=false;
    textureSupported=isBotwTitle();
    updateTextureBias();
    if(colourFault || colourActive) recoverColourAtForeground();
    if(colourQueued && !gApplyOnMenuClose && !exitRequested && !colourFault) {
        colourQueued=false; applyColour(pendingColour);
    }
    if(!gApplyOnMenuClose && !exitRequested && !recoveryFailed && !scalerActive && desiredFilter) applyScaler(desiredFilter);
}
ON_APPLICATION_REQUESTS_EXIT()
{
    textureBiasSteps.store(0,std::memory_order_relaxed);
    std::unique_lock<std::mutex> lock(colourLifecycleMutex);
    textureBiasSteps.store(0,std::memory_order_relaxed);
    if(grassOwned && foregroundOwned) restoreGrass();
    closeOverlay();
    incomingDisplayPending=false;
    colourChecks=0;
    colourQueued=desiredColour!=0; colourPending=false; pendingColour=desiredColour;
    if(colourActive && (foregroundOwned || (ProcUIIsRunning() && ProcUIInForeground()))) restoreColour();
    exitRequested=true;
    filterPending=false;
    if(foregroundOwned && scalerActive && !restoreScaler()) recoveryFailed=true;
    lock.unlock();
    saveProfiles();
}
ON_RELEASE_FOREGROUND()
{
    textureBiasSteps.store(0,std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(colourLifecycleMutex);
    textureBiasSteps.store(0,std::memory_order_relaxed);
    if(grassOwned && foregroundOwned) restoreGrass();
    closeOverlay();
    colourChecks=0;
    if(!colourPending) {pendingColour=desiredColour;colourQueued=desiredColour!=0;}
    if(colourActive && (foregroundOwned || (ProcUIIsRunning() && ProcUIInForeground()))) restoreColour();
    filterPending=false;
    if(foregroundOwned && scalerActive && !restoreScaler()) recoveryFailed=true;
    foregroundOwned=false;
    pendingFilter=desiredFilter;
}
ON_APPLICATION_ENDS()
{
    textureBiasSteps.store(0,std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(colourLifecycleMutex);
    textureBiasSteps.store(0,std::memory_order_relaxed);
    closeOverlay();
    incomingDisplayPending=false;
    colourChecks=0;
    if(colourActive) colourFault=true;
    pendingColour=desiredColour; colourPending=false; colourQueued=desiredColour!=0;
    colourStatus="Colour: awaiting foreground verification";
    foregroundOwned=false; exitRequested=true;
    if(scalerActive) recoveryFailed=true;
    appliedFilter=0; pendingFilter=desiredFilter; filterPending=false;
}
DEINITIALIZE_PLUGIN()
{
    textureBiasSteps.store(0,std::memory_order_relaxed);
    saveProfiles();
    closeOverlay();
    if(overlayReady) NotificationModule_DeInitLibrary();
    // No MMIO during loader teardown.
}

 // Bounded post-initialization checks on the game's normal frame path.
 DECL_FUNCTION(void, GX2SwapScanBuffers) {
   real_GX2SwapScanBuffers();
   std::unique_lock<std::mutex> lock(colourLifecycleMutex,std::try_to_lock);
   if(lock.owns_lock() && overlayRequest){
     int direction=overlayRequest;overlayRequest=0;
     if(overlayOpen && !exitRequested && !colourMenuOpen && !gApplyOnMenuClose && ProcUIIsRunning() && ProcUIInForeground() && !ProcUIInShutdown()){
       foregroundOwned=true;
       colourChecks=0;
       if(overlayRow==0){
         const unsigned index=desiredColour>=kCinematicDetail?desiredColour-1:desiredColour;
         const unsigned nextIndex=(index+38+direction)%38;
         const unsigned next=nextIndex>=35?nextIndex+1:nextIndex;
         if(applyColour(next)){desiredColour=pendingColour=next;colourQueued=false;}
       }else if(overlayRow==1){
         unsigned next=stepFilter(desiredFilter,direction);
         if(applyScaler(next)) desiredFilter=pendingFilter=next;
       }else if(textureSupported){
         resetTextureCounters();
         textureMode=(textureMode+9+direction)%9;
         updateTextureBias();
       }
       refreshOverlay();
     }
   }
   if(lock.owns_lock() && incomingDisplayPending && !colourMenuOpen && !exitRequested &&
      !gApplyOnMenuClose && ProcUIIsRunning() && ProcUIInForeground() && !ProcUIInShutdown()){
     incomingDisplayPending=false;
     foregroundOwned=true;
     textureSupported=isBotwTitle();
     updateTextureBias();
     armColourChecks();
   }
   // Refresh the existing texture row at most once per second, only while
   // the quick menu is visible. No new notification or file logging.
   if(lock.owns_lock() && overlayOpen && textureSupported && textureMode && !colourMenuOpen &&
      !exitRequested && OSGetTime()>=textureNextRefresh){
     textureNextRefresh=OSGetTime()+OSMillisecondsToTicks(1000);
     const bool compact=compactOverlay();
     const unsigned handle=compact?0u:2u;
     if((!compact || overlayRow==2) && overlayHandles[handle]){
       char line[128]{};
       overlayText(2,line,sizeof(line));
       NotificationModule_UpdateDynamicNotificationText(overlayHandles[handle],line);
     }
   }
   if(!lock.owns_lock() || !colourChecks || colourMenuOpen || !desiredColour || exitRequested || gApplyOnMenuClose || !foregroundOwned) return;
   if(OSGetTime()<colourNextCheck || !ProcUIIsRunning() || !ProcUIInForeground() || ProcUIInShutdown()) return;
   --colourChecks;
   colourNextCheck=OSGetTime()+OSMillisecondsToTicks(50);
   bool current=colourActive&&!colourFault;
   if(current&&matrixActive) current=matrixMatch(matrixCurrent);
   if(current&&lutActive){
     uint32_t check[384]{};
     for(unsigned b=0;b<2;b++) if(!colourTransfer(b,check,false)||!colourEqual(check,colourCurrent[b])) current=false;
   }
   if(current) return;
   if(colourActive||colourFault){if(!recoverColourAtForeground()) return;}
   applyColour(desiredColour);
 }
 WUPS_MUST_REPLACE(GX2SwapScanBuffers,WUPS_LOADER_LIBRARY_GX2,GX2SwapScanBuffers);

// Latte sampler word 1: minLOD[9:0], maxLOD[19:10], signed fixed-point
// LOD bias[31:20] (1/64). Modify a local copy, never the game's sampler.
// Skip display-list recording to avoid baking bias into cached commands.
DECL_FUNCTION(void, GX2SetPixelSampler, const GX2Sampler* sampler, uint32_t id){
    const uint32_t steps=textureBiasSteps.load(std::memory_order_relaxed);
    if(steps) textureCalls.fetch_add(1,std::memory_order_relaxed);
    if(!steps || !sampler || id>=16){
        real_GX2SetPixelSampler(sampler,id);
        return;
    }
    const uint32_t w0=sampler->regs[0], w1=sampler->regs[1];
    const uint32_t mip=(w0>>17)&3u, minFilter=(w0>>12)&7u, depthCompare=(w0>>26)&7u;
    const uint32_t minLod=w1&1023u, maxLod=(w1>>10)&1023u;
    if((mip!=1u && mip!=2u) || (minFilter!=1u && minFilter!=5u) ||
        depthCompare!=0 || maxLod<=minLod || maxLod-minLod<64u){
        real_GX2SetPixelSampler(sampler,id);
        return;
    }
    if(GX2GetDisplayListWriteStatus()){
        textureListSkipped.fetch_add(1,std::memory_order_relaxed);
        real_GX2SetPixelSampler(sampler,id);
        return;
    }
    GX2Sampler adjusted=*sampler;
    if(steps==kForceMipZero){
        // Clamp both sampler LOD limits and bias to zero, relative to the
        // texture view. Original texture/sampler objects remain unchanged.
        adjusted.regs[1]=0u;
    }else{
        int bias=int((w1>>20)&4095u);
        if(bias&2048) bias-=4096;
        bias-=int(steps);
        if(bias< -2048) bias=-2048;
        adjusted.regs[1]=(w1&0x000fffffu)|((uint32_t(bias)&4095u)<<20);
    }
    if(adjusted.regs[1]!=w1) textureApplied.fetch_add(1,std::memory_order_relaxed);
    real_GX2SetPixelSampler(&adjusted,id);
}
WUPS_MUST_REPLACE(GX2SetPixelSampler,WUPS_LOADER_LIBRARY_GX2,GX2SetPixelSampler);

// Independent read-only view census during Force Mip 0. These calls are
// not paired with sampler calls and include texture binds during list recording.
DECL_FUNCTION(void, GX2SetPixelTexture, const GX2Texture* texture, uint32_t unit){
    if(textureBiasSteps.load(std::memory_order_relaxed)==kForceMipZero && texture){
        textureViews.fetch_add(1,std::memory_order_relaxed);
        const uint32_t first=texture->viewFirstMip;
        const uint32_t count=texture->viewNumMips;
        const uint32_t available=texture->surface.mipLevels;
        if(first>0) textureShiftedViews.fetch_add(1,std::memory_order_relaxed);
        if(count>1 && first<available && available-first>1)
            textureMultiMipViews.fetch_add(1,std::memory_order_relaxed);
    }
    real_GX2SetPixelTexture(texture,unit);
}
WUPS_MUST_REPLACE(GX2SetPixelTexture,WUPS_LOADER_LIBRARY_GX2,GX2SetPixelTexture);

DECL_FUNCTION(int32_t, VPADRead, VPADChan chan, VPADStatus* buffers, uint32_t count, VPADReadError* error){
    const int32_t result=real_VPADRead(chan,buffers,count,error);
    std::unique_lock<std::mutex> lock(colourLifecycleMutex,std::try_to_lock);
    if(!lock.owns_lock()||colourMenuOpen||result<=0||!buffers)return result;
    const bool wasOpen=overlayOpen;
    constexpr uint32_t mask=VPAD_BUTTON_UP|VPAD_BUTTON_DOWN|VPAD_BUTTON_LEFT|VPAD_BUTTON_RIGHT|VPAD_BUTTON_B;
    for(int32_t i=0;i<result;i++){
        auto& v=buffers[i];
        constexpr uint32_t chord=VPAD_BUTTON_TV|VPAD_BUTTON_ZL;
        const bool chordHeld=(v.hold&chord)==chord;
        if(chordHeld&&!overlayChordHeld) toggleOverlay();
        overlayChordHeld=chordHeld;
        if(v.hold&VPAD_BUTTON_TV){v.hold&=~VPAD_BUTTON_ZL;v.trigger&=~VPAD_BUTTON_ZL;v.release&=~VPAD_BUTTON_ZL;}
        const uint32_t held=v.hold&mask, pressed=held&~overlayHeld;
        overlayHeld=held;
        if(wasOpen||overlayOpen){
            if(overlayOpen){
                if(pressed&VPAD_BUTTON_B)closeOverlay();
                else if(pressed&(VPAD_BUTTON_UP|VPAD_BUTTON_DOWN)){overlayRow=(overlayRow+overlayRows()+((pressed&VPAD_BUTTON_UP)?-1:1))%overlayRows();overlayRequest=0;refreshOverlay();}
                else if(pressed&VPAD_BUTTON_LEFT)overlayRequest=-1;
                else if(pressed&VPAD_BUTTON_RIGHT)overlayRequest=1;
            }
            v.hold&=~mask;v.trigger&=~mask;v.release&=~mask;
        }
    }
    return result;
}
WUPS_MUST_REPLACE(VPADRead,WUPS_LOADER_LIBRARY_VPAD,VPADRead);
