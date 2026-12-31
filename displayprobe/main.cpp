// Super64 native chroma/range chart. No register patches, shaders, scaling,
// file writes or dependency on QuickResolution. Pixel-exact RGBA8 source data.
#include <whb/proc.h>
#include <whb/gfx.h>
#include <gx2/surface.h>
#include <gx2/mem.h>
#include <vpad/input.h>
#include <malloc.h>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>

static constexpr uint32_t rgb(unsigned r,unsigned g,unsigned b){return (r<<24)|(g<<16)|(b<<8)|255u;}
static constexpr uint32_t grey(unsigned v){return rgb(v,v,v);}
static constexpr uint32_t magenta=rgb(255,0,255),green=rgb(0,102,0),mid=grey(73);
struct Chart{
    GX2Surface surf{};
    unsigned w=0,h=0;
    bool init(GX2ColorBuffer* target){
        if(!target)return false;
        w=target->surface.width;h=target->surface.height;
        surf.dim=GX2_SURFACE_DIM_TEXTURE_2D;surf.width=w;surf.height=h;surf.depth=1;
        surf.mipLevels=1;surf.format=GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
        surf.aa=GX2_AA_MODE1X;surf.use=GX2_SURFACE_USE_TEXTURE;
        surf.tileMode=GX2_TILE_MODE_LINEAR_ALIGNED;
        GX2CalcSurfaceSizeAndAlignment(&surf);
        if(!surf.imageSize||surf.pitch<w||!surf.alignment)return false;
        if(static_cast<uint64_t>(surf.pitch)*h*4>surf.imageSize)return false;
        surf.image=memalign(surf.alignment,surf.imageSize);
        return surf.image!=nullptr;
    }
    void release(){free(surf.image);surf.image=nullptr;}
    void rect(int x,int y,int width,int height,uint32_t c){
        const int x0=std::max(0,x),x1=std::min(static_cast<int>(w),x+width);
        const int y0=std::max(0,y),y1=std::min(static_cast<int>(h),y+height);
        if(x0>=x1||y0>=y1)return;
        auto* image=static_cast<uint32_t*>(surf.image);
        for(int j=y0;j<y1;j++)std::fill(image+static_cast<size_t>(j)*surf.pitch+x0,image+static_cast<size_t>(j)*surf.pitch+x1,c);
    }
    // 5x7 bitmap labels are drawn outside measurement areas.
    static const uint8_t* glyph(char ch){
        static const char alphabet[]="0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ:-+ /";
        static const uint8_t g[][7]={
          {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},{30,1,1,14,1,1,30},{2,6,10,18,31,2,2},
          {31,16,16,30,1,1,30},{14,16,16,30,17,17,14},{31,1,2,4,8,8,8},{14,17,17,14,17,17,14},{14,17,17,15,1,1,14},
          {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},{30,17,17,17,17,17,30},
          {31,16,16,30,16,16,31},{31,16,16,30,16,16,16},{14,17,16,23,17,17,15},{17,17,17,31,17,17,17},
          {14,4,4,4,4,4,14},{7,2,2,2,18,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
          {17,27,21,21,17,17,17},{17,25,21,19,17,17,17},{14,17,17,17,17,17,14},{30,17,17,30,16,16,16},
          {14,17,17,17,21,18,13},{30,17,17,30,20,18,17},{15,16,16,14,1,1,30},{31,4,4,4,4,4,4},
          {17,17,17,17,17,17,14},{17,17,17,17,17,10,4},{17,17,17,21,21,21,10},{17,17,10,4,10,17,17},
          {17,17,10,4,4,4,4},{31,1,2,4,8,16,31},{0,4,4,0,4,4,0},{0,0,0,31,0,0,0},
          {0,4,4,31,4,4,0},{0,0,0,0,0,0,0},{1,2,2,4,8,8,16}};
        const char* p=std::strchr(alphabet,ch);return g[p?static_cast<size_t>(p-alphabet):39];
    }
    void text(int x,int y,const char* t,int scale=2,uint32_t c=0xFFFFFFFF){
        for(;*t;t++,x+=6*scale){
            const auto* rows=glyph(*t);
            for(int j=0;j<7;j++)for(int i=0;i<5;i++)if(rows[j]&(1<<(4-i)))rect(x+i*scale,y+j*scale,scale,scale,c);
        }
    }
    void pattern(int x,int y,int width,int height,int step,int type,uint32_t a,uint32_t b){
        if(width<=0||height<=0)return;
        auto* image=static_cast<uint32_t*>(surf.image);
        for(int j=0;j<height;j++)for(int i=0;i<width;i++){
            const int bit=type==0?(i/step)&1:type==1?(j/step)&1:((i/step)+(j/step))&1;
            image[static_cast<size_t>(y+j)*surf.pitch+x+i]=bit?b:a;
        }
    }
    void draw(unsigned page,const char* screen){
        std::memset(surf.image,0,surf.imageSize);
        rect(0,0,w,h,grey(29));
        const int s=w>=1200?3:2;
        const int margin=12*s, header=15*s, foot=12*s;
        char title[64];
        std::snprintf(title,sizeof(title),"%s %uX%u  %s",screen,w,h,page==0?"CHROMA":page==1?"RGB RANGE":"EDGE IMPULSES");
        text(margin,3*s,title,s);
        text(margin,static_cast<int>(h)-8*s,"A NEXT PAGE   B EXIT",s);
        const int W=static_cast<int>(w)-2*margin,H=static_cast<int>(h)-header-foot;
        if(page==0){
            const int gap=3*s,cw=(W-2*gap)/3,rh=(H-2*gap)/3;
            const int widths[]={1,2,4};
            const char* names[]={"VERT","HORZ","CHECK"};
            for(int r=0;r<3;r++)for(int col=0;col<3;col++){
                int x=margin+col*(cw+gap),y=header+r*(rh+gap);
                char label[20];std::snprintf(label,sizeof(label),"%s %d PX",names[r],widths[col]);
                text(x,y,label,s);
                const int ph=rh-10*s,mainH=ph*3/4;
                pattern(x,y+9*s,cw,mainH,widths[col],r,magenta,green);
                pattern(x,y+9*s+mainH,cw,ph-mainH,widths[col],r,grey(0),grey(255));
            }
        }else if(page==1){
            const unsigned levels[2][16]={{0,1,2,3,4,6,8,10,12,15,16,17,18,20,24,32},{223,231,235,236,237,239,241,243,245,247,249,250,251,253,254,255}};
            const int rowH=H/3;
            for(int r=0;r<2;r++){
                int y=header+r*rowH;
                text(margin,y,r==0?"NEAR BLACK":"NEAR WHITE",s);
                for(int i=0;i<16;i++){
                    const int x=margin+i*W/16,ww=(i+1)*W/16-i*W/16;
                    rect(x,y+10*s,ww,rowH-20*s,grey(levels[r][i]));
                    char val[8];std::snprintf(val,sizeof(val),"%u",levels[r][i]);text(x,y+rowH-9*s,val,s);
                }
            }
            int y=header+2*rowH;
            text(margin,y,"GRAYSCALE RAMP 0-255",s);
            for(int x=0;x<W;x++)rect(margin+x,y+10*s,1,rowH-13*s,grey(static_cast<unsigned>(x)*255u/(W-1)));
        }else{
            const int cw=W/2, rh=H/2;
            for(int r=0;r<2;r++)for(int col=0;col<2;col++){
                const int x=margin+col*cw,y=header+r*rh,pw=cw-3*s,ph=rh-12*s;
                const uint32_t accent=col==0?magenta:green;
                text(x,y,r==0?(col==0?"MAGENTA VERT":"GREEN VERT"):(col==0?"MAGENTA HORZ":"GREEN HORZ"),s);
                rect(x,y+10*s,pw,ph,mid);
                const int widths[]={1,2,4};
                for(int i=0;i<3;i++){
                    if(r==0)rect(x+(i+1)*pw/4,y+10*s,widths[i],ph,accent);
                    else rect(x,y+10*s+(i+1)*ph/4,pw,widths[i],accent);
                }
            }
        }
        GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE,surf.image,surf.imageSize);
    }
    void copy(GX2ColorBuffer* target){
        if(target&&target->surface.image)GX2CopySurface(&surf,0,0,&target->surface,0,0);
    }
};

int main(int,char**){
    WHBProcInit();
    if(!WHBGfxInit()){WHBProcShutdown();return 1;}
    Chart tv,drc;
    auto* tvTarget=WHBGfxGetTVColourBuffer();auto* drcTarget=WHBGfxGetDRCColourBuffer();
    if(!tv.init(tvTarget)||!drc.init(drcTarget)){tv.release();drc.release();WHBGfxShutdown();WHBProcShutdown();return 1;}
    unsigned page=0;tv.draw(page,"TV");drc.draw(page,"DRC");
    while(WHBProcIsRunning()){
        VPADStatus input{};VPADReadError error{};
        if(VPADRead(VPAD_CHAN_0,&input,1,&error)>0){
            if(input.trigger&VPAD_BUTTON_B)break;
            if(input.trigger&VPAD_BUTTON_A){page=(page+1)%3;tv.draw(page,"TV");drc.draw(page,"DRC");}
        }
        WHBGfxBeginRender();
        WHBGfxBeginRenderTV();tv.copy(tvTarget);WHBGfxFinishRenderTV();
        WHBGfxBeginRenderDRC();drc.copy(drcTarget);WHBGfxFinishRenderDRC();
        WHBGfxFinishRender();
    }
    tv.release();drc.release();WHBGfxShutdown();WHBProcShutdown();return 0;
}
