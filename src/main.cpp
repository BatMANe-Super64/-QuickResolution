#include <avm/config.h>
#include <avm/tv.h>
#include <wups.h>
#include <wups/storage.h>
#include <wups/button_combo/api.h>
#include <notifications/notifications.h>
#include <vpad/input.h>
#include <cstdio>
#include <cstring>
#include <wups/config/WUPSConfigCategory.h>
#include <wups/config/WUPSConfigItemBoolean.h>
#include <wups/config/WUPSConfigItemMultipleValues.h>
#include <wups/config/WUPSConfigItemStub.h>
#include <wups/config_api.h>
#include <sysapp/launch.h>
#include <coreinit/title.h>
#include <coreinit/cache.h>
#include <coreinit/dynload.h>
#include <coreinit/memorymap.h>
#include <coreinit/memory.h>
#include <proc_ui/procui.h>

#include <cmath>
#include <mutex>
#include <coreinit/time.h>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

WUPS_PLUGIN_NAME("Quick Resolution");
WUPS_PLUGIN_DESCRIPTION("Quickly change Wii U display resolution");
WUPS_PLUGIN_VERSION("v2.2-rc4");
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
static bool applyScalerBaseline(unsigned filter) {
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
 static constexpr unsigned kCinematicMatrix=37, kCinematicTone=38, kCinematicTonalDepth=39, kCinematicHighlightDepth=40, kCinematicShadowDepth=41, kCinematicCombinedDepth=42, kCinematicFinalDepth=43, kCinematicFinalDeep=44, kCinematicFinalDeepII=45, kCinematicFinalDeepColour=46, kCinematicFinalDeepNeutral=47, kCinematicFinalDeepGentle=48, kCinematicFinalDeepRich=49, kCinematicFinalDeepHighlight=50;
 static bool validColour(unsigned p) {return p<=34 || (p>=kCinematicDetail && p<=kCinematicFinalDeepHighlight);}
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
 static bool neutralFinalMatrix(unsigned p){return p==kCinematicFinalDeepNeutral||p==kCinematicFinalDeepGentle||p==kCinematicFinalDeepRich;}
 static bool applyMatrix(unsigned p){
   if(rd(lut(0x1850))!=0||rd(lut(0x1A50))!=1||!matrixMatch(matrixStock)||!matrixMatch(matrixStock)){
     colourStatus="Matrix: stock guard refused";return false;
   }
   for(unsigned b=0;b<2;b++) for(unsigned i=0;i<13;i++) matrixCurrent[b][i]=matrixMono[b][i];
   // Experimental signed fixed-point hypothesis: sign flag plus complemented fraction.
   if((p>=18 && p<=20)||p==16||p==17||p==22||p==23||p==kCinematicDetail||p==kCinematicMatrix||neutralFinalMatrix(p)){
     const double sat=p==kCinematicFinalDeepGentle?1.05:p==kCinematicFinalDeepRich?1.15:(p==kCinematicDetail||p==kCinematicMatrix||p==kCinematicFinalDeepNeutral)?1.10:p==18?0.65:p==19?1.15:p==20?1.30:0.18;
     static constexpr double rec709Luma[3]={0.2126,0.7152,0.0722};
     // Preserve original GamePad luminance for saturation profiles.
     for(unsigned i=5;i<=7;i++) matrixCurrent[1][i]=matrixStock[1][i];
     for(unsigned row=0;row<3;row++) for(unsigned c=0;c<3;c++) {
       unsigned i=1+4*row+c;
       // Rec.709 luma-preserving saturation in the RGB-coded TV path;
       // keep all legacy matrix profiles on their original coefficients.
       // Neutral comparison: exactly symmetric RGB colour-difference gain.
       // Equal channel weights, no preferential red/green/blue coefficient.
       const double luma=neutralFinalMatrix(p)?1.0/3.0:(p==kCinematicDetail||p==kCinematicMatrix)?rec709Luma[c]:double(matrixMono[0][1+c])/65536.0;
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
   const bool ownedMatrix=matrixActive, ownedLut=lutActive;
   bool matrixNeedsRestore=false, lutNeedsRestore=false;
   if(ownedMatrix) for(unsigned b=0;b<2;b++){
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
   if(ownedLut) for(unsigned b=0;b<2;b++){
     if(!colourTransfer(b,check,false)) return false;
     bool stock=true, owned=true;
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
   if(ownedMatrix && !matrixMatch(matrixStock)){colourFault=true;return false;}
   if(ownedLut) for(unsigned b=0;b<2;b++){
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
 // Full-range-oriented, neutral RGB grade: gentle shadow lift, stronger
 // upper-mid separation and a continuous highlight shoulder. Identical
 // channel curves preserve neutral greys; the existing stock matrix stays.
 static double cinematicTonalDepthCurve(double x){
   return x+x*(1.0-x)*(0.08+x*(-0.60+x*(1.70-0.90*x)));
 }
 // Lower bright midtones and lower highlights without clipping the endpoints.
 // Keep stock matrix and neutral RGB channel curves, just as Tonal Depth.
 static double cinematicHighlightDepthCurve(double x){
   return x+x*(1.0-x)*(0.10+x*(-0.32+x*(-1.00+1.15*x)));
 }
 // Lower-mid contrast grade, concentrated around 25% input; fades
 // smoothly into the highlights and preserves black/white endpoints.
 static double cinematicShadowDepthCurve(double x){
   const double t=1.0-x;
   return x-2.20*x*x*t*t*t*t*t;
 }
 // Keep the Highlight Depth grade exactly from 60% input upward.
 // Smoothly add the lower-mid Shadow Depth correction below that point.
 static double cinematicCombinedDepthCurve(double x){
   double weight=1.0;
   if(x>=0.60) weight=0.0;
   else if(x>0.35){
     const double t=(x-0.35)/0.25;
     weight=1.0-t*t*(3.0-2.0*t);
   }
   return cinematicHighlightDepthCurve(x)+weight*(cinematicShadowDepthCurve(x)-x);
 }
 // BOTW final grade: exact Combined Depth in the shadows/lower mids,
 // exact Shadow Depth in the highlights; smoothstep across the midtones.
 static double cinematicFinalDepthCurve(double x){
   if(x<=0.35) return cinematicCombinedDepthCurve(x);
   if(x>=0.65) return cinematicShadowDepthCurve(x);
   const double t=(x-0.35)/0.30;
   const double weight=t*t*(3.0-2.0*t);
   return (1.0-weight)*cinematicCombinedDepthCurve(x)+weight*cinematicShadowDepthCurve(x);
 }
 // Final Depth with a localized lower-mid reduction (3.5% peak at 30%).
 // Zero value and slope at both ends preserve deep blacks and every tone
 // at or above 52% input exactly, including the existing highlight grade.
 static double cinematicFinalDeepCurve(double x){
   const double base=cinematicFinalDepthCurve(x);
   if(x<=0.08 || x>=0.52) return base;
   const double t=(x-0.08)/0.44;
   const double bump=4.0*t*(1.0-t);
   return base-0.035*bump*bump;
 }
 // Version II: stronger lower-mid separation with the exact same highlight
 // and black endpoint behaviour. No matrix or output-path changes.
 static double cinematicFinalDeepIICurve(double x){
   const double base=cinematicFinalDepthCurve(x);
   if(x<=0.08 || x>=0.52) return base;
   const double t=(x-0.08)/0.44;
   const double bump=4.0*t*(1.0-t);
   return base-0.055*bump*bump;
 }
 // Preserve the Final Deep II grade below 58%. A smooth lower-highlight
 // dip peaks at 72%, then returns to exact white with zero added slope.
 // This expands upper-highlight tonal separation, not spatial sharpening.
 static double cinematicFinalDeepHighlightCurve(double x){
   const double base=cinematicFinalDeepIICurve(x);
   if(x<=0.58 || x>=1.0) return base;
   const double t=x<=0.72?(x-0.58)/0.14:(1.0-x)/0.28;
   return base-0.035*t*t*(3.0-2.0*t);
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
      if(p==kCinematicTonalDepth) y=cinematicTonalDepthCurve(x);
      if(p==kCinematicHighlightDepth) y=cinematicHighlightDepthCurve(x);
      if(p==kCinematicShadowDepth) y=cinematicShadowDepthCurve(x);
      if(p==kCinematicCombinedDepth) y=cinematicCombinedDepthCurve(x);
      if(p==kCinematicFinalDepth) y=cinematicFinalDepthCurve(x);
      if(p==kCinematicFinalDeep) y=cinematicFinalDeepCurve(x);
      if(p==kCinematicFinalDeepII||p==kCinematicFinalDeepColour||neutralFinalMatrix(p)) y=cinematicFinalDeepIICurve(x);
      if(p==kCinematicFinalDeepHighlight) y=cinematicFinalDeepHighlightCurve(x);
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
   if((p==kCinematicDetail||p==kCinematicFinalDeepColour)&&!applyMatrix(kCinematicDetail)) return false;
   if(neutralFinalMatrix(p)&&!applyMatrix(p)) return false;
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
 constexpr WUPSConfigItemMultipleValues::ValuePair colourOptions[]={{0,"Stock"},{1,"Shadow Detail"},{2,"Deep Tone"},{3,"Balanced Contrast"},{4,"HDR (SDR)"},{5,"HDR Ultra (SDR)"},{6,"High Contrast"},{7,"Invert All Colours"},{8,"Golden Hour"},{9,"Arctic"},{10,"Velvet"},{11,"Cinema 35"},{12,"Channel 0 Suppression"},{13,"Channel 1 Suppression"},{14,"Channel 2 Suppression"},{15,"Silver Screen (Monochrome)"},{16,"Sepia Gold"},{17,"Classic Photographic"},{18,"Muted Colour"},{19,"Vivid Natural"},{20,"Technicolor"},{21,"OLED Cinema"},{22,"1920s Cinema"},{23,"Old West"},{24,"Flavour Country"},{25,"Acid Trip"},{26,"Technicolor Noir"},{27,"Bleach Bypass"},{28,"Kodachrome"},{29,"Pastel Cinema"},{30,"Midnight Blue"},{31,"Emerald Cinema"},{32,"Silver Gelatin"},{33,"Cinematic Teal & Orange"},{34,"Velvia"},{kCinematicDetail,"Cinematic Detail"},{kCinematicMatrix,"Cinematic Matrix"},{kCinematicTone,"Cinematic Tone"},{kCinematicTonalDepth,"Cinematic Tonal Depth"},{kCinematicHighlightDepth,"Cinematic Highlight Depth"},{kCinematicShadowDepth,"Cinematic Shadow Depth"},{kCinematicCombinedDepth,"Cinematic Combined Depth"},{kCinematicFinalDepth,"Cinematic Final Depth"},{kCinematicFinalDeep,"Cinematic Final Deep"},{kCinematicFinalDeepII,"Cinematic Final Deep II"},{kCinematicFinalDeepColour,"Cinematic Final Deep II Colour"},{kCinematicFinalDeepNeutral,"Cinematic Final Deep II Neutral"},{kCinematicFinalDeepGentle,"Cinematic Final Deep II Gentle"},{kCinematicFinalDeepRich,"Cinematic Final Deep II Rich"},{kCinematicFinalDeepHighlight,"Cinematic Final Deep II Highlights"}};
 void OnColourChanged(ConfigItemMultipleValues*,uint32_t value) { std::lock_guard<std::mutex> lock(colourLifecycleMutex); if(validColour(value)){pendingColour=value;desiredColour=value;colourPending=true;} }

// Native HDMI HD range experiment. Based on the TVE format/AVI locations
// documented by Masana1/full-rgb-tv-wiiu (GPL-3.0), commit 0bf1471864c49fca1e0faaf3d1c154a8524fb2e0.
// No display-controller, DMCU, or vWii-specific register writes.
// Requested is the menu choice; saved is the committed persistent preference.
static uint32_t rgbRequested=0, rgbSaved=0;
static bool rgbInspectNext=false;
static bool rgbArmed=false, rgbOwned=false;
static bool rgbApplyPending=false,rgbApplyAfterLaunch=false;
static uint32_t rgbOwnedFormat=0, rgbOwnedAVI=0, rgbStatePtr=0;
static bool rgbActivationAttempted=false;
static char rgbOutputStatus[128]{};
static const char* rgbStatus="HDMI range: Stock";
static constexpr WUPSConfigItemMultipleValues::ValuePair rgbOptions[]={
    {0,"Stock"},{1,"Inspect TVE (read-only)"},{2,"Full RGB 0-255 (HD)"}
};
static bool nativeHD(uint32_t res){
    return res==AVM_TV_RESOLUTION_720P || res==AVM_TV_RESOLUTION_1080P || res==AVM_TV_RESOLUTION_1080I;
}
static void OnRGBChanged(ConfigItemMultipleValues*,uint32_t value){
    std::lock_guard<std::mutex> lock(colourLifecycleMutex);
    if(value<=2) rgbRequested=value;
}
// RAM-only checkpoints in this probe. Do not rewrite Aroma config for tracing.
static char rgbTraceBuffer[8192]{};
static bool rgbTrace(const char* stage,uint32_t a=0,uint32_t b=0,bool reset=false){
    if(reset) rgbTraceBuffer[0]='\0';
    const size_t used=std::strlen(rgbTraceBuffer);
    if(used>=sizeof(rgbTraceBuffer)-1) return false;
    const int n=std::snprintf(rgbTraceBuffer+used,sizeof(rgbTraceBuffer)-used,
        "%s  a=%08lX b=%08lX\n",stage,static_cast<unsigned long>(a),static_cast<unsigned long>(b));
    return n>=0 && static_cast<size_t>(n)<sizeof(rgbTraceBuffer)-used;
}
static bool rgbReadTrace(uint32_t address,uint32_t& value){
    if(!rgbTrace("address validation begin",address)) return false;
    const bool valid=address && OSIsAddressValid(address) && !(address&3u);
    if(!rgbTrace("address validation result",address,valid) || !valid) return false;
    if(!rgbTrace("word read begin",address)) return false;
    value=*reinterpret_cast<volatile const uint32_t*>(address);
    return rgbTrace("word read result",address,value);
}
static uint32_t rgbImpl(OSDynLoad_Module module,const char* name){
    void* p=nullptr;
    if(!rgbTrace(name)) return 0;
    const int32_t rc=OSDynLoad_FindExport(module,OS_DYNLOAD_EXPORT_FUNC,name,&p);
    uint32_t a=reinterpret_cast<uint32_t>(p);
    if(!rgbTrace("export result",static_cast<uint32_t>(rc),a) || rc!=0 || !a) return 0;
    uint32_t op=0;
    if(!rgbReadTrace(a,op)) return 0;
    if((op&0xFC000002u)==0x48000000u){
        a+=static_cast<int32_t>((op&0x03FFFFFCu)<<6)>>6;
        if(!rgbTrace("relative branch target",a)) return 0;
    }
    if(!rgbTrace("impl validation begin",a)) return 0;
    const bool valid=OSIsAddressValid(a);
    if(!rgbTrace("impl validation result",a,valid)) return 0;
    return valid?a:0;
}
// Kernel copy and cache maintenance sequence from Masana1/full-rgb-tv-wiiu
// (GPL-3.0, commit 0bf1471864c49fca1e0faaf3d1c154a8524fb2e0).
extern "C" void QRKernelCopy(uint32_t dst,uint32_t src,uint32_t size);
asm(".globl QRKernelCopy\nQRKernelCopy:\nli 0, 0x2500\nsc\nblr\n");
static bool rgbWriteTrace(uint32_t address,uint32_t expected,uint32_t value,bool rollback=false){
    uint32_t observed=0;
    if(!address || !OSIsAddressValid(address) || (address&3u)) return false;
    observed=*reinterpret_cast<volatile const uint32_t*>(address);
    if(observed==value) return true;
    if(observed!=expected) return false;
    if(!rgbTrace("PATCH effective address and expected word",address,expected) && !rollback) return false;
    if(!rgbTrace("PATCH OSEffectiveToPhysical destination BEGIN",address) && !rollback) return false;
    const uint32_t dst=OSEffectiveToPhysical(address);
    if(!rgbTrace("PATCH OSEffectiveToPhysical destination END",dst) && !rollback) return false;
    if(!dst) return false;
    alignas(32) uint32_t srcBuf[8]={value};
    if(!rgbTrace("PATCH source DCFlushRange BEGIN",reinterpret_cast<uint32_t>(srcBuf),value) && !rollback) return false;
    DCFlushRange(srcBuf,sizeof(srcBuf));
    if(!rgbTrace("PATCH source DCFlushRange END") && !rollback) return false;
    const uint32_t src=OSEffectiveToPhysical(reinterpret_cast<uint32_t>(srcBuf));
    if(!src) return false;
    if(!rgbTrace("PATCH KernelCopyData BEGIN",dst,src) && !rollback) return false;
    QRKernelCopy(dst,src,sizeof(uint32_t));
    rgbTrace("PATCH KernelCopyData END",address,value);
    void* aligned=reinterpret_cast<void*>(address&~31u);
    rgbTrace("PATCH destination DCFlushRange BEGIN",reinterpret_cast<uint32_t>(aligned));
    DCFlushRange(aligned,32);
    asm volatile("sync; isync" ::: "memory");
    rgbTrace("PATCH ICInvalidateRange BEGIN",reinterpret_cast<uint32_t>(aligned));
    ICInvalidateRange(aligned,32);
    asm volatile("sync; isync" ::: "memory");
    rgbTrace("PATCH instruction readback BEGIN",address);
    observed=*reinterpret_cast<volatile const uint32_t*>(address);
    rgbTrace("PATCH instruction readback END",address,observed);
    return observed==value;
}
static bool restoreNativeRGB(){
    if(!rgbOwned) return true;
    rgbTrace("PATCH rollback BEGIN");
    const bool avi=rgbWriteTrace(rgbOwnedAVI,0x39000018u,0x39000010u,true);
    const bool format=rgbWriteTrace(rgbOwnedFormat,0x39800005u,0x39800004u,true);
    rgbTrace("PATCH rollback END",format,avi);
    if(avi && format){rgbOwned=false;rgbOwnedAVI=rgbOwnedFormat=rgbStatePtr=0;rgbActivationAttempted=false;return true;}
    rgbStatus="HDMI range: rollback failed - power off";return false;
}
static bool inspectNativeRGB(bool apply){
    OSDynLoad_Module module{};
    if(!rgbTrace("OSDynLoad_Acquire tve.rpl BEGIN")){
        rgbStatus="TVE probe: Aroma trace storage unavailable";return false;
    }
    const int32_t rc=OSDynLoad_Acquire("tve.rpl",&module);
    if(!rgbTrace("OSDynLoad_Acquire tve.rpl END",static_cast<uint32_t>(rc),reinterpret_cast<uint32_t>(module)) || rc!=0 || !module){
        rgbStatus="TVE probe: module or trace unavailable";
        if(rc==0 && module) OSDynLoad_Release(module);
        return false;
    }
    const uint32_t impl=rgbImpl(module,"TVESetForceRGBMode");
    uint32_t first=0,second=0;
    bool ok=false;
    if(!impl || !rgbReadTrace(impl,first) || !rgbReadTrace(impl+4,second)){
        rgbStatus="TVE probe: export unavailable";
    }else if((first&0xFFFF0000u)!=0x3D800000u ||
       ((second&0xFFFF0000u)!=0x906C0000u && (second&0xFFFF0000u)!=0x918C0000u)){
        rgbStatus="TVE probe: unexpected export signature";
    }else{
        const uint32_t delta=impl-0x020165FCu;
        const uint32_t format=delta+0x020166B4u, avi=delta+0x02016944u;
        uint32_t f=0,av=0;
        bool stockHD=false, fullHD=false, nativeMode=false;
        rgbTrace("native HD format and AVI instructions",format,avi);
        if(!rgbReadTrace(format,f)||!rgbReadTrace(avi,av)){
            rgbStatus="TVE probe: instruction addresses unavailable";
        }else{
            rgbTrace("native HD observed words",f,av);
            if(f==0x39800004u && av==0x39000010u){
                rgbStatus="TVE probe: both stock instructions verified";ok=true;
            }else if(f==0x39800005u && av==0x39000018u){
                rgbStatus="TVE probe: both full instructions already present";ok=true;
            }else rgbStatus="TVE probe: unexpected or mixed instruction words";
        }
        // Known instruction signature only; never scan or blindly dereference RAM.
        uint32_t hi=0,lo=0;
        if(rgbReadTrace(delta+0x02000F58u,hi) && rgbReadTrace(delta+0x02000F60u,lo) &&
           (hi&0xFFFF0000u)==0x3C800000u && (lo&0xFFFF0000u)==0x80840000u){
            const uint32_t ptr=((hi&0xFFFFu)<<16)+static_cast<int16_t>(lo&0xFFFFu);
            uint32_t state=0;
            if(rgbReadTrace(ptr,state) && state && state<=0xFFFFFF00u){
                rgbStatePtr=ptr;
                rgbTrace("TVE state base",state);
                uint32_t status=0,inFmt=0,outFmt=0,aviWord=0;
                if(rgbReadTrace(state,status) && status==6u){
                    if(rgbReadTrace(state+0x78,inFmt) && rgbReadTrace(state+0x7C,outFmt)){
                        stockHD=inFmt==5u && outFmt==4u;
                        rgbTrace("HDMI input/output formats",inFmt,outFmt);
                    }
                    if(rgbReadTrace(state+0xA4,aviWord)){
                        rgbTrace("HDMI AVI PB1/PB2/PB3 packed",aviWord);
                        fullHD=inFmt==5u && outFmt==5u && (aviWord&0x00000C00u)==0x00000800u;
                    }
                }
            }
        }else rgbTrace("TVE state pointer signature refused");
        const uint32_t setAll=rgbImpl(module,"TVESetAll");
        uint32_t modeHi=0,modeLo=0;
        if(setAll && rgbReadTrace(setAll+0x28,modeHi) && rgbReadTrace(setAll+0x2C,modeLo) &&
           (modeHi&0xFFFF0000u)==0x3F600000u && (modeLo&0xFFFF0000u)==0x841B0000u){
            const uint32_t mode=((modeHi&0xFFFFu)<<16)+static_cast<int16_t>(modeLo&0xFFFFu)+8;
            uint32_t value=0;
            if(rgbReadTrace(mode,value)){
                nativeMode=value==2u;
                rgbTrace("TVE cached colour mode",mode,value);
            }
        }else rgbTrace("TVE colour mode signature refused");
        if(apply){
            ok=false;
            if((stockHD || fullHD) && nativeMode && f==0x39800004u && av==0x39000010u && rgbTrace("PATCH preflight PASS",format,avi)){
                rgbOwned=true;rgbOwnedFormat=format;rgbOwnedAVI=avi;
                if(rgbWriteTrace(format,0x39800004u,0x39800005u) &&
                   rgbWriteTrace(avi,0x39000010u,0x39000018u)){
                    ok=true;rgbActivationAttempted=false;rgbStatus="HDMI range: both instruction patches verified";
                }else if(restoreNativeRGB()) rgbStatus="HDMI range: patch failed - stock restored";
            }else rgbStatus="HDMI range: patch preflight refused";
        }
    }
    void* query=nullptr;
    if(rgbTrace("TVEIsForceRGBEnable lookup begin")){
        const int32_t q=OSDynLoad_FindExport(module,OS_DYNLOAD_EXPORT_FUNC,"TVEIsForceRGBEnable",&query);
        rgbTrace("TVEIsForceRGBEnable lookup result",static_cast<uint32_t>(q),reinterpret_cast<uint32_t>(query));
    }
    rgbTrace("OSDynLoad_Release BEGIN");
    OSDynLoad_Release(module);
    rgbTrace("OSDynLoad_Release END");
    rgbTrace("PROBE COMPLETE",ok);
    return ok;
}

// Avoid unnecessary HDMI reconfiguration if the next title already has full output.
static bool rgbLiveFull(){
    if(!rgbStatePtr || !OSIsAddressValid(rgbStatePtr)) return false;
    const uint32_t state=*reinterpret_cast<volatile const uint32_t*>(rgbStatePtr);
    if(!state || state>0xFFFFFF00u || !OSIsAddressValid(state) ||
       !OSIsAddressValid(state+0x78) || !OSIsAddressValid(state+0x7C) || !OSIsAddressValid(state+0xA6))return false;
    return *reinterpret_cast<volatile const uint32_t*>(state)==6u &&
           *reinterpret_cast<volatile const uint32_t*>(state+0x78)==5u &&
           *reinterpret_cast<volatile const uint32_t*>(state+0x7C)==5u &&
           (*reinterpret_cast<volatile const uint8_t*>(state+0xA6)&0x0Cu)==0x08u;
}

// Inspect the already-resolved live TVE state only when the menu is reopened.
static void updateRGBOutputStatus(){
    if(!rgbOwned || !rgbActivationAttempted || !rgbStatePtr || !OSIsAddressValid(rgbStatePtr)) return;
    uint32_t state=*reinterpret_cast<volatile const uint32_t*>(rgbStatePtr);
    if(!state || state>0xFFFFFF00u || !OSIsAddressValid(state) ||
       !OSIsAddressValid(state+0x78) || !OSIsAddressValid(state+0x7C) || !OSIsAddressValid(state+0xA6)){
        rgbStatus="HDMI range: live state unavailable";return;
    }
    const uint32_t status=*reinterpret_cast<volatile const uint32_t*>(state);
    const uint32_t in=*reinterpret_cast<volatile const uint32_t*>(state+0x78);
    const uint32_t out=*reinterpret_cast<volatile const uint32_t*>(state+0x7C);
    const uint8_t avi=*reinterpret_cast<volatile const uint8_t*>(state+0xA6);
    const bool full=status==6u && in==5u && out==5u && (avi&0x0Cu)==0x08u;
    std::snprintf(rgbOutputStatus,sizeof(rgbOutputStatus),"HDMI range: %s (in=%lu out=%lu AVI=%02X)",
        full?"FULL VERIFIED":"not full yet",static_cast<unsigned long>(in),static_cast<unsigned long>(out),static_cast<unsigned>(avi));
    rgbStatus=rgbOutputStatus;
}

// Native RGB scanout research. AMD RV630 D1COLOR_SPACE_CONVERT[1:0]:
// 0=no subsampling, 1=two-tap average, 2=even-pixel tap, 3=odd-pixel tap.
// Only select mode 0. This does not prove upstream pixel preservation.
static constexpr uintptr_t chromaReg=0xFC20613Cu,chromaBandReg=0xFC2065C0u;
static constexpr uint32_t chromaBandBit=0x01000000u,chromaNoSubsampling=0u;
static unsigned chromaRequested=0,chromaOwned=0;
static bool chromaFault=false,chromaPending=false;
static bool chromaResumePending=false;
static bool chromaNonHDMI=false;
static void refreshChromaPort(){
 TVEPort port{};
 chromaNonHDMI=AVMGetCurrentPort(&port) && port!=TVE_PORT_HDMI;
}
static OSTime chromaResumeDeadline=0;
// Only fields actually modified by this plugin require recovery.
static bool chromaModeDirty=false,chromaBandDirty=false;
static uint32_t chromaSavedMode=0,chromaSavedBand=0,chromaTargetBand=0,chromaOwnedEN=0,chromaOwnedViewport=0,chromaOwnedH=0,chromaOwnedTap=0,chromaOwnedLayout=0;
static const char* chromaStatus="Chroma: Stock";
static constexpr WUPSConfigItemMultipleValues::ValuePair chromaOptions[]={
 {0,"Stock"},{1,"Chroma Precision (Chroma 4:4:4)"},{2,"Chroma Precision + Band Bypass"}
};
static bool chromaFrameBoundary(){
 const auto until=OSGetTime()+OSMillisecondsToTicks(50);
 bool sawActive=false;
 do{
  const uint32_t line=rd(0xFC2060A0u)&0x1FFFu;
  if(line>3u && line<8191u)sawActive=true;
  else if(sawActive && line<=3u)return true;
 }while(OSGetTime()<until);
 return false;
}
static bool chromaPipeline(){
 const uint32_t layout=rd(0xFC206104u);
 // Both digital layouts observed on hardware; retain all other path checks.
 return rd(0xFC206100u)==1u && (layout==0x00100002u || layout==0x00400002u) &&
        rd(0xFC207080u)==1u && rd(0xFC207098u)==0xDu;
}
static bool chromaGeometry(AVMTvResolution res){
 if(!chromaPipeline())return false;
 const uint32_t en=rd(EN),viewport=rd(0xFC206584u),band=rd(chromaBandReg);
 if(res==AVM_TV_RESOLUTION_720P)
  return en==0u && viewport==0x050002D0u && (band & ~chromaBandBit)==0u;
 if(res!=AVM_TV_RESOLUTION_1080P)return false;
 // Native 1080p, no scaling; allow the existing band-bypass bit.
 if(en==0u && viewport==0x07800438u)
  return (band & ~chromaBandBit)==0u;
 // Known 720p->1080p scaler layout. Preserve nearest and custom filters.
 if(en!=1u || viewport!=0x050002D0u ||
    rd(0xFC2065B4u)!=0x00AAAAA0u || rd(0xFC2065C4u)!=0x00AAAAA0u ||
    rd(0xFC2065A4u)!=0u)return false;
 // Validate the actual register layout independent of cached scaler UI state.
 if(rd(H)==1u && band==0x01000001u && rd(TAP)==0x303u)return true;
 if(!geometryOK())return false;
 if(rd(TAP)==0x705u)
  return rd(HP0)==0x4D400u && rd(HP1)==0x4D400u && rd(VP0)==0x3D400u;
 return rd(TAP)==0x303u && rd(HP0)==0x2D400u && rd(HP1)==0x2D400u && rd(VP0)==0x2D400u;
}
static bool chromaOwnedGeometry(){
 return chromaPipeline() && rd(0xFC206104u)==chromaOwnedLayout && rd(EN)==chromaOwnedEN && rd(0xFC206584u)==chromaOwnedViewport &&
        rd(H)==chromaOwnedH && rd(TAP)==chromaOwnedTap;
}
static bool restoreNativeChroma(){
 if(!chromaOwned)return !chromaFault;
 auto release=[&](){
  chromaOwned=0;chromaModeDirty=false;chromaBandDirty=false;
  chromaFault=false;chromaStatus="Chroma: Stock";return true;
 };
 // An already-correct preset has no hardware ownership to hand back.
 if(!chromaModeDirty && !chromaBandDirty)return release();
 auto restored=[&](){return (!chromaModeDirty || rd(chromaReg)==chromaSavedMode) &&
                             (!chromaBandDirty || rd(chromaBandReg)==chromaSavedBand);};
 auto known=[&](){return (!chromaModeDirty || rd(chromaReg)==chromaNoSubsampling || rd(chromaReg)==chromaSavedMode) &&
                          (!chromaBandDirty || rd(chromaBandReg)==chromaSavedBand || rd(chromaBandReg)==chromaTargetBand);};
 if(restored())return release();
 if(!chromaOwnedGeometry() || !known()){
  chromaFault=true;chromaStatus="Chroma: restore refused - reboot";return false;
 }
 // Never write on a failed synchronization attempt.
 if(!chromaFrameBoundary()){
  chromaFault=true;chromaStatus="Chroma: restore sync timeout - reboot";return false;
 }
 if(restored())return release();
 if(!chromaOwnedGeometry() || !known()){
  chromaFault=true;chromaStatus="Chroma: changed - reboot";return false;
 }
 if(chromaBandDirty && rd(chromaBandReg)==chromaTargetBand)
  wr(chromaBandReg,chromaSavedBand);
 if(chromaModeDirty && rd(chromaReg)==chromaNoSubsampling)
  wr(chromaReg,chromaSavedMode);
 if(restored())return release();
 chromaFault=true;chromaStatus="Chroma: restore failed - reboot";
 return false;
}
static bool applyNativeChroma(unsigned mode){
 if(!restoreNativeChroma())return false;
 if(mode==0u){chromaStatus="Chroma: Stock";return true;}
 // The title's reported scan mode need not describe the live scaler raster.
 // Use the same exact MMIO-layout validation in both menu entry points.
 if(mode>2u || !foregroundOwned || exitRequested){chromaStatus="Chroma: foreground unavailable";return false;}
 if(recoveryFailed){chromaStatus="Chroma: scaler recovery locked";return false;}
 // Do not perform AVM IPC in the game's controller-input callback.
 if(chromaNonHDMI){chromaStatus="Chroma: HDMI required";return false;}
 if(!chromaPipeline()){
  // Show the actual four register values without changing any of them.
  static char pathStatus[64]{};
  std::snprintf(pathStatus,sizeof(pathStatus),"Path %08X/%08X/%08X/%08X",
   static_cast<unsigned>(rd(0xFC206100u)),static_cast<unsigned>(rd(0xFC206104u)),
   static_cast<unsigned>(rd(0xFC207080u)),static_cast<unsigned>(rd(0xFC207098u)));
  chromaStatus=pathStatus;return false;
 }
 AVMTvResolution res{};
 if(chromaGeometry(AVM_TV_RESOLUTION_1080P))res=AVM_TV_RESOLUTION_1080P;
 else if(chromaGeometry(AVM_TV_RESOLUTION_720P))res=AVM_TV_RESOLUTION_720P;
 else{chromaStatus="Chroma: live raster mismatch";return false;}
 if(rd(chromaReg)>3u){chromaStatus="Chroma: unknown register mode";return false;}
 const uint32_t savedBand=rd(chromaBandReg),savedMode=rd(chromaReg),savedLayout=rd(0xFC206104u);
 const uint32_t targetBand=mode==2u?savedBand|chromaBandBit:savedBand;
 const bool needsWrite=savedMode!=chromaNoSubsampling || targetBand!=savedBand;
 // This register is shared with the vertical scaler. Do not force its
 // bypass bit on a native raster with the scaler disabled.
 if(rd(EN)==0u && targetBand!=savedBand){
  chromaStatus="Chroma: band bypass unavailable on native raster";return false;
 }
 if(savedMode>3u || (needsWrite && !chromaFrameBoundary()) || !chromaGeometry(res) || rd(0xFC206104u)!=savedLayout || rd(chromaReg)!=savedMode || rd(chromaBandReg)!=savedBand){
  chromaStatus="Chroma: frame/stock guard refused";return false;
 }
 chromaOwnedEN=rd(EN);chromaOwnedViewport=rd(0xFC206584u);chromaOwnedH=rd(H);chromaOwnedTap=rd(TAP);
 chromaSavedMode=savedMode;chromaSavedBand=savedBand;chromaOwnedLayout=savedLayout;
 chromaTargetBand=targetBand;
 chromaOwned=mode;
 chromaModeDirty=savedMode!=chromaNoSubsampling;
 chromaBandDirty=targetBand!=savedBand;
 if(chromaModeDirty)wr(chromaReg,chromaNoSubsampling);
 if(chromaBandDirty)wr(chromaBandReg,chromaTargetBand);
 if(rd(chromaReg)!=chromaNoSubsampling || rd(chromaBandReg)!=chromaTargetBand){
  if(restoreNativeChroma())chromaStatus="Chroma: rejected - stock restored";
  return false;
 }
 chromaStatus=mode==2u?"Chroma: subsampling off / band bypass verified": "Chroma: subsampling off (register verified)";
 return true;
}
// Both menu entry points use the same guarded, one-shot application.
static void applyPendingChroma(){
 if(!chromaPending)return;
 chromaPending=false;chromaResumePending=false;
 if(!foregroundOwned || exitRequested){chromaStatus="Chroma: select during gameplay";return;}
 applyNativeChroma(chromaRequested);
}
static void OnChromaChanged(ConfigItemMultipleValues*,uint32_t value){
 std::lock_guard<std::mutex> lock(colourLifecycleMutex);
 if(value<=2u){chromaRequested=value;chromaPending=true;}
}
// Coordinate shared hardware ownership outside the quick-menu implementation.
// The release scaler engine and its selection contract are unchanged.
static bool applyScaler(unsigned filter){
    const unsigned oldChroma=chromaOwned;
    if(chromaFault || (oldChroma && !restoreNativeChroma())){
        filterStatus="Chroma restore refused - reboot";return false;
    }
    const bool ok=applyScalerBaseline(filter);
    if(oldChroma && !chromaPending && !recoveryFailed && !auxDirty){
        applyNativeChroma(oldChroma); // Never discard the user's saved selection on refusal.
    }
    return ok;
}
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
    // Leaving SD in widescreen does not need another aspect-ratio command.
    // Retain the original ordering for 4:3 and all other transitions.
    const bool liveApplied=(oldRes==AVM_TV_RESOLUTION_480P &&
                            nativeHD(resolution) && oldAspect==aspect)
        ? AVMSetTVScanResolution(resolution)==0
        : setLive(resolution, aspect);
    if (!liveApplied) {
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
    // Stage only while Aroma is open. Restore and validate once on close,
    // when foreground ownership can be checked against the actual title.

}


// Save the preference only; never persist patch addresses or hardware state.
static bool stageRGBPreference(){
    if(rgbRequested==1u){
        rgbInspectNext=true;rgbArmed=true;rgbApplyPending=false;
        rgbStatus="HDMI range: inspection staged for next title";
        return true;
    }
    const uint32_t next=rgbRequested;
    const bool changed=next!=rgbSaved;
    if(changed){
        if(WUPSStorageAPI_StoreU32(nullptr,"hdmiRange",next)!=WUPS_STORAGE_ERROR_SUCCESS ||
           WUPSStorageAPI_SaveStorage(false)!=WUPS_STORAGE_ERROR_SUCCESS){
            rgbStatus="HDMI range: preference save failed";
            return false;
        }
        rgbSaved=next;
    }
    rgbInspectNext=false;
    if(next==2u){
        rgbArmed=true;rgbApplyPending=true;
        rgbStatus=(rgbOwned && rgbActivationAttempted && rgbLiveFull())?
            "HDMI range: FULL VERIFIED / saved":"HDMI range: Full RGB saved - next title";
    }else if(changed || rgbOwned){
        rgbArmed=true;rgbApplyPending=true;
        rgbStatus="HDMI range: Stock saved - next title";
    }else{
        rgbArmed=false;rgbApplyPending=false;
        rgbStatus="HDMI range: Stock";
    }
    return true;
}

// Persist selections only, never hardware snapshots.
static uint32_t savedProfiles=0xffffffffu, savedChroma=0xffffffffu;
static void loadProfiles(){
    uint32_t chroma=0;
    if(WUPSStorageAPI_GetU32(nullptr,"chromaPrecision",&chroma)==WUPS_STORAGE_ERROR_SUCCESS && chroma<=2u){
        chromaRequested=chroma;savedChroma=chroma;chromaPending=chroma!=0;
    }
    uint32_t range=0;
    if(WUPSStorageAPI_GetU32(nullptr,"hdmiRange",&range)==WUPS_STORAGE_ERROR_SUCCESS && range==2u){
        rgbSaved=rgbRequested=2u;rgbStatus="HDMI range: Full RGB saved - awaiting title";
    }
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
    const uint32_t chroma=chromaRequested;
    const bool profileChanged=value!=savedProfiles, chromaChanged=chroma!=savedChroma;
    if(!profileChanged && !chromaChanged) return;
    const bool profileOK=!profileChanged || WUPSStorageAPI_StoreU32(nullptr,"displayProfiles",value)==WUPS_STORAGE_ERROR_SUCCESS;
    const bool chromaOK=!chromaChanged || WUPSStorageAPI_StoreU32(nullptr,"chromaPrecision",chroma)==WUPS_STORAGE_ERROR_SUCCESS;
    if((profileChanged && profileOK) || (chromaChanged && chromaOK)){
        if(WUPSStorageAPI_SaveStorage(false)==WUPS_STORAGE_ERROR_SUCCESS){
            if(profileOK)savedProfiles=value;
            if(chromaOK)savedChroma=chroma;
        }
    }
}
static bool overlayReady=false, overlayOpen=false;
static unsigned overlayRow=0;
static uint32_t overlayHeld=0;
static constexpr unsigned overlayRows=3;
static NotificationModuleHandle overlayHandles[overlayRows]{};
static int overlayRequest=0;
static bool overlayChordHeld=false;
static bool compactOverlay(){
    const auto id=OSGetTitleID();
    return id==0x0005000010110100ULL || id==0x0005000010110600ULL || id==0x0005000010136400ULL;
}
static void overlayText(unsigned row,char* out,size_t n){
    if(row==2u){
        const char* name=chromaRequested==2u?"Precision + Band Bypass":chromaRequested==1u?"Precision (Chroma 4:4:4)":"Stock";
        if(chromaFault || (chromaRequested!=chromaOwned && std::strcmp(chromaStatus,"Chroma: Stock")!=0))
            std::snprintf(out,n,"%c Chroma: %s (%.64s)",overlayRow==row?'>':' ',name,chromaStatus);
        else std::snprintf(out,n,"%c Chroma: %s",overlayRow==row?'>':' ',name);
        return;
    }
    static const char* const cn[]={"Stock","Shadow Detail","Deep Tone","Balanced Contrast","HDR (SDR)","HDR Ultra (SDR)","High Contrast","Invert All Colours","Golden Hour","Arctic","Velvet","Cinema 35","Channel 0 Suppression","Channel 1 Suppression","Channel 2 Suppression","Silver Screen (Monochrome)","Sepia Gold","Classic Photographic","Muted Colour","Vivid Natural","Technicolor","OLED Cinema","1920s Cinema","Old West","Flavour Country","Acid Trip","Technicolor Noir","Bleach Bypass","Kodachrome","Pastel Cinema","Midnight Blue","Emerald Cinema","Silver Gelatin","Cinematic Teal & Orange","Velvia","Cinematic Detail","Cinematic Matrix","Cinematic Tone","Cinematic Tonal Depth","Cinematic Highlight Depth","Cinematic Shadow Depth","Cinematic Combined Depth","Cinematic Final Depth","Cinematic Final Deep","Cinematic Final Deep II","Cinematic Final Deep II Colour","Cinematic Final Deep II Neutral","Cinematic Final Deep II Gentle","Cinematic Final Deep II Rich","Cinematic Final Deep II Highlights"};
    static const char* const fn[]={"Stock","High Detail Lanczos","Balanced Mitchell","Crisp Catmull-Rom","Reduced-ringing Lanczos","Soft B-spline","V Precision + Y","V Ultra + Y","X Catmull-Rom","Y Smoothstep","Nearest","Smoothstep Clean","Smoothstep Detail","Smoothstep Boost","Spatial Microcontrast 12%","Spatial Microcontrast 6%","Spatial Microcontrast 18%","Spatial Microcontrast 24%","Spatial Fine 24%","Spatial Wide 24%","Spatial Multi-scale 24%","Spatial Multi-scale 30%","Spatial Multi-scale 36%","Spatial Refined 30%","Spatial Refined 36%"};
    const char* name=row==0?cn[desiredColour>=kCinematicDetail?desiredColour-1:desiredColour]:fn[desiredFilter];
    if(row==1u && (recoveryFailed || (desiredFilter!=appliedFilter && std::strcmp(filterStatus,"Stock / not applied")!=0)))
        std::snprintf(out,n,"%c Sharpness: %.42s (%.56s)",overlayRow==row?'>':' ',name,filterStatus);
    else std::snprintf(out,n,"%c %s: %.60s",overlayRow==row?'>':' ',row==0?"Colour":"Sharpness",name);
}
static void closeOverlay(){
    overlayOpen=false; overlayRequest=0;
    float delay=0;
    for(int i=int(overlayRows)-1;i>=0;--i) if(overlayHandles[i]){
        NotificationModule_FinishDynamicNotification(overlayHandles[i],delay);
        overlayHandles[i]=0; delay+=0.04f;
    }
}
static void refreshOverlay(){
    char line[128]{};
    if(compactOverlay()){
        overlayText(overlayRow,line,sizeof(line));
        if(overlayHandles[0]) NotificationModule_UpdateDynamicNotificationText(overlayHandles[0],line);
    }else for(unsigned i=0;i<overlayRows;i++){
        overlayText(i,line,sizeof(line));
        if(overlayHandles[i]) NotificationModule_UpdateDynamicNotificationText(overlayHandles[i],line);
    }
}
static void toggleOverlay(){
    if(!overlayReady||colourMenuOpen||exitRequested||gApplyOnMenuClose) return;
    if(overlayOpen){closeOverlay();return;}
    overlayRow=0;overlayHeld=0;
    char line[128]{};
    for(int i=compactOverlay()?0:int(overlayRows)-1;i>=0;--i){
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
    refreshChromaPort();
    WUPSConfigCategory root(rootHandle);
    try
    {
        root.add(WUPSConfigItemStub::Create("WARNING: Save game first"));
        root.add(WUPSConfigItemStub::Create(filterStatus));
        updateRGBOutputStatus();
        // Successful hardware verification is silent. Keep one useful line
        // only when a preference is pending or an operation needs attention.
        const bool colourOK=!colourFault &&
            ((colourActive && (std::strcmp(colourStatus,"Colour: both LUTs verified")==0 ||
                               std::strcmp(colourStatus,"Colour: both matrices verified")==0)) ||
             (!colourActive && (std::strcmp(colourStatus,"Colour: stock")==0 ||
                                std::strcmp(colourStatus,"Colour: both matrices stock verified")==0 ||
                                std::strcmp(colourStatus,"Colour: both stock verified")==0 ||
                                std::strcmp(colourStatus,"Colour: stock reset verified")==0)));
        const bool rgbOK=std::strcmp(rgbStatus,"HDMI range: Stock")==0 ||
                         std::strncmp(rgbStatus,"HDMI range: FULL VERIFIED",25)==0;
        const char* rgbNotice=std::strcmp(rgbStatus,"HDMI range: both instruction patches verified")==0
                           ?"HDMI range: awaiting activation":rgbStatus;
        if(!colourOK || !rgbOK){
            std::string status;
            if(!colourOK)status=colourStatus;
            if(!rgbOK){if(!status.empty())status+=" | ";status+=rgbNotice;}
            root.add(WUPSConfigItemStub::Create(status.c_str()));
        }
        root.add(WUPSConfigItemMultipleValues::CreateFromValue(std::optional<const std::string>("native_chroma"),"TV Chroma",0,chromaRequested,std::span<const WUPSConfigItemMultipleValues::ValuePair>(chromaOptions),OnChromaChanged));
        root.add(WUPSConfigItemMultipleValues::CreateFromValue(std::optional<const std::string>("native_rgb"),"HDMI Range (Apply, then launch title)",0,static_cast<uint32_t>(rgbRequested),std::span<const WUPSConfigItemMultipleValues::ValuePair>(rgbOptions),OnRGBChanged));
        root.add(WUPSConfigItemMultipleValues::CreateFromValue(std::optional<const std::string>("colour"),"V Ultra Colour (TV + GamePad)",0,pendingColour,std::span<const WUPSConfigItemMultipleValues::ValuePair>(colourOptions),OnColourChanged));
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
            "Apply (restart only if resolution changes)",
            false,
            false,
            OnApplyAndRelaunchToggled));
    }
    catch (...)
    {
        colourMenuOpen=false;
        return WUPSCONFIG_API_CALLBACK_RESULT_ERROR;
    }
    return WUPSCONFIG_API_CALLBACK_RESULT_SUCCESS;
}

void ConfigMenuClosedCallback()
{
    std::lock_guard<std::mutex> lock(colourLifecycleMutex);
    colourMenuOpen=false;
    if(!incomingDisplayPending) colourChecks=0;
    if(gApplyOnMenuClose && ProcUIIsRunning() && ProcUIInForeground() && !ProcUIInShutdown()){
        foregroundOwned=true;exitRequested=false;
    }
    // Same resolution: save/arm HDMI preference without forcing a relaunch.
    // Keep the ordinary live colour/sharpness/chroma close path unchanged.
    if(gApplyOnMenuClose && gPendingResolution==gCurrentResolution){
        gApplyOnMenuClose=false;gRelaunchTitleId=0;
        stageRGBPreference();
    }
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
        applyPendingChroma();
        saveProfiles();
        return;
    }
    colourQueued=false; colourPending=false;
    chromaPending=chromaRequested!=0;chromaResumePending=false;
    if(filterPending) desiredFilter=pendingFilter;
    filterPending=false;
    // Validate ownership by engine, not by a combined stale status flag.
    // A previous title may already have restored stock colour hardware.
    const char* resolutionBlock=nullptr;
    if(exitRequested) resolutionBlock="Resolution blocked: title exiting";
    else if(chromaOwned && (!foregroundOwned || !restoreNativeChroma()))
        resolutionBlock="Resolution blocked: Chroma restore";
    else if(chromaFault && (chromaModeDirty || chromaBandDirty))
        resolutionBlock="Resolution blocked: Chroma ownership";
    else if(colourFault || colourActive){
        if(!foregroundOwned && !(ProcUIIsRunning() && ProcUIInForeground()))
            resolutionBlock="Resolution blocked: Colour foreground";
        else if((colourFault || !restoreColour()) && !recoverColourAtForeground()){
            // A different SD colour layout may not match our HD snapshot.
            // Never write an unrecognized snapshot. Let the normal AVM HD
            // mode change and relaunch reinitialize the display, then retry
            // verified recovery on foreground acquisition.
            if(!nativeHD(gCurrentResolution) && nativeHD(gPendingResolution)){
                colourFault=true;
                colourStatus="Colour: recovery deferred until HD";
            }else resolutionBlock="Resolution blocked: Colour recovery";
        }
    }
    if(!resolutionBlock){
        if(recoveryFailed) resolutionBlock="Resolution blocked: scaler recovery";
        else if((scalerActive || auxDirty || nearestActive) &&
                (!foregroundOwned || !restoreScaler() || auxDirty || scalerActive || nearestActive))
            resolutionBlock="Resolution blocked: scaler restore";
    }
    if(resolutionBlock){
        gApplyOnMenuClose=false;
        gRelaunchTitleId=0;
        filterStatus=resolutionBlock;
        return;
    }
    pendingFilter=desiredFilter;

    // One-shot: never repeat the launch on a subsequent menu close.
    exitRequested=true;
    gApplyOnMenuClose = false;
    const uint64_t titleId = gRelaunchTitleId;
    gRelaunchTitleId = 0;

    // Actual resolution change retains the existing AVM + relaunch path.
    // The saved RGB preference survives the outgoing title's rollback.
    // Roll back the owned HD instructions before switching to SD, without
    // discarding the user's saved Full RGB preference for the next HD title.
    if(!nativeHD(gPendingResolution) && rgbOwned){
        if(!restoreNativeRGB()){
            exitRequested=false;
            return;
        }
        rgbStatus="HDMI range: restored for SD";
    }
    if(!SetResolution(static_cast<uint32_t>(gPendingResolution))){
        exitRequested=false;
        filterStatus="Resolution apply failed (AVM)";
        return;
    }
    if(!stageRGBPreference()){
        // Resolution has already changed: allow its normal relaunch so the
        // title uses the new raster. Do not discard the last saved preference.
        rgbRequested=rgbSaved;
    }
    saveProfiles();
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

    WUPSConfigAPIOptionsV1 configOptions = {.name = "Quick Resolution v2.2 RC4"};
    (void)WUPSConfigAPI_Init(configOptions, ConfigMenuOpenedCallback, ConfigMenuClosedCallback);
}

// Match ScalerProbe: restore before surrendering foreground ownership.
// Never access display registers from late application teardown.
ON_APPLICATION_START()
{
    std::lock_guard<std::mutex> lock(colourLifecycleMutex);
    closeOverlay();
    colourMenuOpen=false;colourChecks=0;
    incomingDisplayPending=true;
    chromaPending=chromaRequested!=0;chromaResumePending=false;
    if(chromaOwned && !chromaModeDirty && !chromaBandDirty){chromaOwned=0;chromaFault=false;chromaStatus="Chroma: Stock";}
    if(chromaOwned){chromaFault=true;chromaStatus="Chroma: previous ownership unresolved";}
    else if(!chromaFault)chromaStatus="Chroma: Stock";
    // Every ordinary title launch, as well as an explicit resolution
    // relaunch, consumes the saved RGB preference. Patch only at title start.
    const bool armed=rgbArmed;
    const bool inspect=rgbInspectNext;
    const bool applyStock=armed && rgbApplyPending && rgbSaved==0u;
    rgbArmed=false;rgbInspectNext=false;rgbApplyPending=false;
    rgbApplyAfterLaunch=false;
    rgbRequested=rgbSaved;
    if(rgbOwned){
        rgbStatus="HDMI range: previous patch unresolved - power off";
    }else if(inspect){
        rgbTrace("APPLICATION START - inspection requested",0,0,true);
        inspectNativeRGB(false);
    }else if(rgbSaved==2u && nativeHD(gCurrentResolution)){
        rgbTrace("APPLICATION START - saved full range",gCurrentResolution,2u,true);
        if(inspectNativeRGB(true))rgbApplyAfterLaunch=true;
        // Keep saved preference if a particular title refuses the guard.
    }else if(applyStock && nativeHD(gCurrentResolution)){
        rgbApplyAfterLaunch=true;rgbStatus="HDMI range: Stock staged";
    }else if(rgbSaved==2u){
        rgbStatus="HDMI range: Full RGB saved - HD required";
    }else rgbStatus="HDMI range: Stock";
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
    refreshChromaPort();
    // One-shot HDMI reconfiguration after the new title owns foreground.
    // Never retry, toggle intermediate modes, or call TVE from the Aroma menu.
    if(rgbApplyAfterLaunch){
        rgbApplyAfterLaunch=false;
        if(nativeHD(gCurrentResolution) && (rgbSaved==0u || (rgbSaved==2u && rgbOwned))){
            const bool alreadyFull=rgbOwned && rgbLiveFull();
            const bool ok=alreadyFull || AVMSetTVScanResolution(static_cast<AVMTvResolution>(gCurrentResolution))==0;
            rgbActivationAttempted=ok && rgbOwned;
            rgbStatus=ok?(rgbOwned?"HDMI range: reapplied - reopen for verification":"HDMI range: Stock reapplied"):"HDMI range: reapply failed";
            if(rgbActivationAttempted)updateRGBOutputStatus();
        }else rgbStatus="HDMI range: reapply refused";
    }
    if(colourFault || colourActive) recoverColourAtForeground();
    if(colourQueued && !gApplyOnMenuClose && !exitRequested && !colourFault) {
        colourQueued=false; applyColour(pendingColour);
    }
    if(!gApplyOnMenuClose && !exitRequested && !chromaOwned && !recoveryFailed && !scalerActive && desiredFilter) applyScaler(desiredFilter);
    if(!gApplyOnMenuClose && !exitRequested && chromaPending){
        // Wait for the incoming game's actual raster before applying once.
        chromaResumePending=true;
        chromaResumeDeadline=OSGetTime()+OSMillisecondsToTicks(1000);
    }
}
ON_APPLICATION_REQUESTS_EXIT()
{
    std::unique_lock<std::mutex> lock(colourLifecycleMutex);
    closeOverlay();
    incomingDisplayPending=false;
    colourChecks=0;
    colourQueued=desiredColour!=0; colourPending=false; pendingColour=desiredColour;
    if(colourActive && (foregroundOwned || (ProcUIIsRunning() && ProcUIInForeground()))) restoreColour();
    exitRequested=true;
    filterPending=false;
    if(chromaOwned && foregroundOwned)restoreNativeChroma();
    chromaPending=chromaRequested!=0;chromaResumePending=false;
    if(foregroundOwned && scalerActive && (chromaFault || chromaOwned || !restoreScaler())) recoveryFailed=true;
    if(rgbOwned){
        if(restoreNativeRGB())rgbStatus=rgbSaved==2u?"HDMI range: Full RGB saved - next title":"HDMI range: Stock";
    }
    lock.unlock();
    saveProfiles();
}
ON_RELEASE_FOREGROUND()
{
    std::lock_guard<std::mutex> lock(colourLifecycleMutex);
    closeOverlay();
    colourChecks=0;
    if(!colourPending) {pendingColour=desiredColour;colourQueued=desiredColour!=0;}
    if(colourActive && (foregroundOwned || (ProcUIIsRunning() && ProcUIInForeground()))) restoreColour();
    filterPending=false;
    if(chromaOwned && foregroundOwned)restoreNativeChroma();
    chromaPending=chromaRequested!=0;chromaResumePending=false;
    if(foregroundOwned && scalerActive && (chromaFault || chromaOwned || !restoreScaler())) recoveryFailed=true;
    foregroundOwned=false;
    pendingFilter=desiredFilter;
}
ON_APPLICATION_ENDS()
{
    std::lock_guard<std::mutex> lock(colourLifecycleMutex);
    closeOverlay();
    incomingDisplayPending=false;
    colourChecks=0;
    if(colourActive) colourFault=true;
    pendingColour=desiredColour; colourPending=false; colourQueued=desiredColour!=0;
    colourStatus="Colour: awaiting foreground verification";
    foregroundOwned=false; exitRequested=true;
    if(scalerActive) recoveryFailed=true;
    if(chromaOwned && !chromaModeDirty && !chromaBandDirty){chromaOwned=0;chromaFault=false;chromaStatus="Chroma: Stock";}
    if(chromaOwned){chromaFault=true;chromaStatus="Chroma: previous ownership unresolved";}
    chromaPending=chromaRequested!=0;chromaResumePending=false;
    appliedFilter=0; pendingFilter=desiredFilter; filterPending=false;
}
DEINITIALIZE_PLUGIN()
{
    saveProfiles();
    closeOverlay();
    if(overlayReady) NotificationModule_DeInitLibrary();
    // No MMIO during loader teardown.
}

 // Bounded post-initialization checks on the game's normal frame path.
 DECL_FUNCTION(void, GX2SwapScanBuffers) {
   real_GX2SwapScanBuffers();
   std::unique_lock<std::mutex> lock(colourLifecycleMutex,std::try_to_lock);
   if(lock.owns_lock() && overlayRequest && overlayRow!=2u){
     int direction=overlayRequest;overlayRequest=0;
     if(overlayOpen && !exitRequested && !colourMenuOpen && !gApplyOnMenuClose && ProcUIIsRunning() && ProcUIInForeground() && !ProcUIInShutdown()){
       foregroundOwned=true;
       colourChecks=0;
       if(overlayRow==0){
         const unsigned index=desiredColour>=kCinematicDetail?desiredColour-1:desiredColour;
         constexpr unsigned count=sizeof(colourOptions)/sizeof(colourOptions[0]);
         const unsigned nextIndex=(index+count+direction)%count;
         const unsigned next=nextIndex>=35?nextIndex+1:nextIndex;
         if(applyColour(next)){desiredColour=pendingColour=next;colourQueued=false;}
       }else if(overlayRow==1u){
         const unsigned next=stepFilter(desiredFilter,direction);
         // Match Aroma: selection is independent of hardware acceptance.
         desiredFilter=pendingFilter=next;
         filterPending=false;
         applyScaler(next);
       }
       refreshOverlay();
     }
   }
   if(lock.owns_lock() && incomingDisplayPending && !colourMenuOpen && !exitRequested &&
      !gApplyOnMenuClose && ProcUIIsRunning() && ProcUIInForeground() && !ProcUIInShutdown()){
     incomingDisplayPending=false;
     foregroundOwned=true;
     armColourChecks();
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

DECL_FUNCTION(int32_t, VPADRead, VPADChan chan, VPADStatus* buffers, uint32_t count, VPADReadError* error){
    const int32_t result=real_VPADRead(chan,buffers,count,error);
    std::unique_lock<std::mutex> lock(colourLifecycleMutex,std::try_to_lock);
    if(!lock.owns_lock()||colourMenuOpen||result<=0||!buffers)return result;
    // Run automatic Chroma restore in the same context as live menu selection,
    // once the game has established its display. No repeated hardware writes.
    if(chromaResumePending && chromaPending && !incomingDisplayPending &&
       !exitRequested && !gApplyOnMenuClose && foregroundOwned &&
       ProcUIIsRunning() && ProcUIInForeground() && !ProcUIInShutdown() &&
       (chromaGeometry(AVM_TV_RESOLUTION_1080P) || chromaGeometry(AVM_TV_RESOLUTION_720P) ||
        OSGetTime()>=chromaResumeDeadline)){
        applyPendingChroma();
        if(overlayOpen)refreshOverlay();
    }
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
                else if(pressed&(VPAD_BUTTON_UP|VPAD_BUTTON_DOWN)){overlayRow=(overlayRow+overlayRows+((pressed&VPAD_BUTTON_UP)?-1:1))%overlayRows;overlayRequest=0;refreshOverlay();}
                else if(pressed&VPAD_BUTTON_LEFT)overlayRequest=-1;
                else if(pressed&VPAD_BUTTON_RIGHT)overlayRequest=1;
            }
            v.hold&=~mask;v.trigger&=~mask;v.release&=~mask;
        }
    }
    // Chroma is applied outside GX2's swap callback, using the very same
    // guarded routine as the Aroma configuration close callback.
    if(overlayOpen && overlayRow==2u && overlayRequest){
        const int direction=overlayRequest;overlayRequest=0;
        if(!exitRequested && !gApplyOnMenuClose && ProcUIIsRunning() && ProcUIInForeground() && !ProcUIInShutdown()){
            foregroundOwned=true;
            chromaRequested=(chromaRequested+3u+direction)%3u;
            chromaPending=true;
            applyPendingChroma();
        }else chromaStatus="Chroma: foreground unavailable";
        refreshOverlay();
    }
    return result;
}
WUPS_MUST_REPLACE(VPADRead,WUPS_LOADER_LIBRARY_VPAD,VPADRead);
