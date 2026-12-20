// 整张有向无环图在同一 D2D 设备上求值。只有输入和最终输出跨越 GPU 边界。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <string.h>
#include "atl_a3_effects.h"

namespace {
template<typename T> struct Ptr {
    T* p = nullptr;
    Ptr() = default;
    Ptr(const Ptr&) = delete;
    Ptr& operator=(const Ptr&) = delete;
    ~Ptr() { reset(); }
    void reset() { if (p) { p->Release(); p=nullptr; } }
    T* operator->() const { return p; }
};
static SRWLOCK gate = SRWLOCK_INIT;
struct Guard {
    Guard(){ AcquireSRWLockExclusive(&gate); }
    ~Guard(){ ReleaseSRWLockExclusive(&gate); }
};
struct Engine {
    ID2D1DeviceContext* dc;
    ID2D1Bitmap1 *source, *target, *readable;
    int w,h;
    void clear() {
        if (dc) dc->SetTarget(nullptr);
        if (source) source->Release();
        if (target) target->Release();
        if (readable) readable->Release();
        source=target=readable=nullptr; w=h=0;
    }
    void close() {
        clear();
        if (dc) dc->Release();
        dc=nullptr;
    }
    bool init(bool software) {
        if (dc) return true;
        Ptr<ID3D11Device> d;
        Ptr<IDXGIDevice> dx;
        Ptr<ID2D1Factory1> factory;
        Ptr<ID2D1Device> device;
        HRESULT hr = D3D11CreateDevice(nullptr,software ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE,
            nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&d.p,nullptr,nullptr);
        if (FAILED(hr) || FAILED(d->QueryInterface(IID_PPV_ARGS(&dx.p))) ||
            FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED,&factory.p)) ||
            FAILED(factory->CreateDevice(dx.p,&device.p)) ||
            FAILED(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&dc))) return false;
        dc->SetDpi(96,96);
        return true;
    }
    bool resize(int width,int height) {
        if (w==width && h==height) return true;
        clear();
        D2D1_SIZE_U size={(UINT32)width,(UINT32)height};
        D2D1_BITMAP_PROPERTIES1 props={};
        props.pixelFormat={DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED};
        props.dpiX=props.dpiY=96;
        if (FAILED(dc->CreateBitmap(size,nullptr,0,props,&source))) return false;
        props.bitmapOptions=D2D1_BITMAP_OPTIONS_TARGET;
        if (FAILED(dc->CreateBitmap(size,nullptr,0,props,&target))) return false;
        props.bitmapOptions=D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
        if (FAILED(dc->CreateBitmap(size,nullptr,0,props,&readable))) return false;
        w=width; h=height;
        return true;
    }
};
static Engine devices[2];
static bool between(int n, int lo, int hi) { return n>=lo && n<=hi; }
static bool valid(const A3FxNode& n, int i) {
    if (!between(n.src,0,i) || !between(n.aux,0,i)) return false;
    switch (n.op) {
    case 1: return between(n.p,0,100);
    case 2: return between(n.p,0,100) && between(n.q,-360,360);
    case 3: return between(n.p,0,200);
    case 4: return between(n.p,-360,360);
    case 5: case 6: return between(n.p,-100,100);
    case 7: case 8: case 9: return between(n.p,0,100);
    case 10: return between(n.p,0,0xffffff) && between(n.q,0,100);
    case 11: case 12: case 13: return between(n.p,0,400);
    case 14: case 15: return between(n.p,1,100) && between(n.q,1,100);
    case 16: return between(n.p,0,100) && between(n.q,0,0xffffff) && between(n.r,0,100);
    case 17: return between(n.p,-16384,16384) && between(n.q,-16384,16384);
    case 18: return between(n.p,0,25);
    case 19: return between(n.p,0,12);
    case 20: return between(n.p,0,100);
    default: return false;
    }
}
static D2D1_VECTOR_4F rgba(int color,int alpha) {
    return {((color>>16)&255)/255.f,((color>>8)&255)/255.f,(color&255)/255.f,alpha/100.f};
}
static bool matrix(ID2D1Effect* effect,const A3FxNode& n) {
    D2D1_MATRIX_5X4_F m = {};
    m._11=m._22=m._33=m._44=1;
    float amount=n.p/100.f;
    switch(n.op) {
    case 5: m._51=m._52=m._53=amount; break;
    case 6: m._11=m._22=m._33=1+amount; m._51=m._52=m._53=-amount*.5f; break;
    case 7: m._11=m._22=m._33=1-2*amount; m._51=m._52=m._53=amount; break;
    case 8: m._44=amount; break;
    case 9:
        m._11=1-.607f*amount; m._12=.349f*amount; m._13=.272f*amount;
        m._21=.769f*amount; m._22=1-.314f*amount; m._23=.534f*amount;
        m._31=.189f*amount; m._32=.168f*amount; m._33=1-.869f*amount;
        break;
    case 10: {
        auto c=rgba(n.p,n.q);
        m._11=m._22=m._33=1-c.w;
        m._51=c.x*c.w; m._52=c.y*c.w; m._53=c.z*c.w;
        break;
    }
    }
    return SUCCEEDED(effect->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX,m)) &&
           SUCCEEDED(effect->SetValue(D2D1_COLORMATRIX_PROP_CLAMP_OUTPUT,(BOOL)TRUE));
}
static bool convolution(ID2D1Effect* effect, const A3FxNode& n) {
    float a=n.p/100.f;
    float k[9]={0,-a,0,-a,1+4*a,-a,0,-a,0};
    if (n.op==12) k[4]=4*a;
    if (n.op==13) {
        float emboss[9]={-2*a,-a,0,-a,0,a,0,a,2*a};
        memcpy(k,emboss,sizeof(k));
    }
    return SUCCEEDED(effect->SetValue(D2D1_CONVOLVEMATRIX_PROP_KERNEL_SIZE_X,3u)) &&
           SUCCEEDED(effect->SetValue(D2D1_CONVOLVEMATRIX_PROP_KERNEL_SIZE_Y,3u)) &&
           SUCCEEDED(effect->SetValue(D2D1_CONVOLVEMATRIX_PROP_KERNEL_MATRIX,(const BYTE*)k,sizeof(k))) &&
           SUCCEEDED(effect->SetValue(D2D1_CONVOLVEMATRIX_PROP_DIVISOR,1.f)) &&
           SUCCEEDED(effect->SetValue(D2D1_CONVOLVEMATRIX_PROP_BIAS,n.op==13?.5f:0.f)) &&
           SUCCEEDED(effect->SetValue(D2D1_CONVOLVEMATRIX_PROP_PRESERVE_ALPHA,(BOOL)TRUE)) &&
           SUCCEEDED(effect->SetValue(D2D1_CONVOLVEMATRIX_PROP_BORDER_MODE,D2D1_BORDER_MODE_HARD)) &&
           SUCCEEDED(effect->SetValue(D2D1_CONVOLVEMATRIX_PROP_CLAMP_OUTPUT,(BOOL)TRUE));
}
static const CLSID& kind(int op) {
    switch (op) {
    case 1: return CLSID_D2D1GaussianBlur;
    case 2: return CLSID_D2D1DirectionalBlur;
    case 3: return CLSID_D2D1Saturation;
    case 4: return CLSID_D2D1HueRotation;
    case 11: case 12: case 13: return CLSID_D2D1ConvolveMatrix;
    case 14: case 15: return CLSID_D2D1Morphology;
    case 16: return CLSID_D2D1Shadow;
    case 17: return CLSID_D2D12DAffineTransform;
    case 18: return CLSID_D2D1Blend;
    case 19: return CLSID_D2D1Composite;
    case 20: return CLSID_D2D1ArithmeticComposite;
    default: return CLSID_D2D1ColorMatrix;
    }
}
static bool setup(ID2D1Effect* fx,const A3FxNode& n) {
    switch (n.op) {
    case 1: return SUCCEEDED(fx->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION,(float)n.p)) &&
                   SUCCEEDED(fx->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE,D2D1_BORDER_MODE_HARD));
    case 2: return SUCCEEDED(fx->SetValue(D2D1_DIRECTIONALBLUR_PROP_STANDARD_DEVIATION,(float)n.p)) &&
                   SUCCEEDED(fx->SetValue(D2D1_DIRECTIONALBLUR_PROP_ANGLE,(float)((360-n.q)%360))) &&
                   SUCCEEDED(fx->SetValue(D2D1_DIRECTIONALBLUR_PROP_BORDER_MODE,D2D1_BORDER_MODE_HARD));
    case 3: return SUCCEEDED(fx->SetValue(0u,n.p/100.f));
    case 4: return SUCCEEDED(fx->SetValue(0u,(float)((360+n.p)%360)));
    case 11: case 12: case 13: return convolution(fx,n);
    case 14: case 15:
        return SUCCEEDED(fx->SetValue(D2D1_MORPHOLOGY_PROP_WIDTH,(UINT32)n.p)) &&
               SUCCEEDED(fx->SetValue(D2D1_MORPHOLOGY_PROP_HEIGHT,(UINT32)n.q)) &&
               SUCCEEDED(fx->SetValue(D2D1_MORPHOLOGY_PROP_MODE,n.op==14?D2D1_MORPHOLOGY_MODE_DILATE:D2D1_MORPHOLOGY_MODE_ERODE));
    case 16: return SUCCEEDED(fx->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION,(float)n.p)) &&
                    SUCCEEDED(fx->SetValue(D2D1_SHADOW_PROP_COLOR,rgba(n.q,n.r)));
    case 17: return SUCCEEDED(fx->SetValue(D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX,
                                          D2D1::Matrix3x2F::Translation((float)n.p,(float)-n.q)));
    case 18: return SUCCEEDED(fx->SetValue(D2D1_BLEND_PROP_MODE,(UINT32)n.p));
    case 19: return SUCCEEDED(fx->SetValue(D2D1_COMPOSITE_PROP_MODE,(UINT32)n.p));
    case 20: {
        float a=n.p/100.f;
        D2D1_VECTOR_4F k={0,1-a,a,0};
        return SUCCEEDED(fx->SetValue(D2D1_ARITHMETICCOMPOSITE_PROP_COEFFICIENTS,k));
    }
    default: return matrix(fx,n);
    }
}
static bool render(Engine& e, int w, int h, uint32_t* data, const A3FxNode* nodes,int count) {
    if (!e.resize(w,h) || FAILED(e.source->CopyFromMemory(nullptr,data,w*4))) return false;
    Ptr<ID2D1Image> outputs[A3_FX_MAX+1];
    Ptr<ID2D1Effect> effects[A3_FX_MAX];
    for (int i=0;i<count;i++) {
        const auto& n=nodes[i];
        if (FAILED(e.dc->CreateEffect(kind(n.op),&effects[i].p))) return false;
        auto* fx=effects[i].p;
        fx->SetInput(0,n.src ? outputs[n.src].p : e.source);
        if (n.op>=18) fx->SetInput(1,n.aux ? outputs[n.aux].p : e.source);
        if (!setup(fx,n)) return false;
        fx->GetOutput(&outputs[i+1].p);
        if (!outputs[i+1].p) return false;
    }
    e.dc->SetTarget(e.target);
    e.dc->BeginDraw();
    e.dc->Clear(D2D1::ColorF(0,0,0,0));
    D2D1_RECT_F rect={0,0,(float)w,(float)h};
    D2D1_POINT_2F origin={0,0};
    e.dc->DrawImage(outputs[count].p,&origin,&rect,D2D1_INTERPOLATION_MODE_LINEAR,D2D1_COMPOSITE_MODE_SOURCE_COPY);
    HRESULT hr=e.dc->EndDraw();
    e.dc->SetTarget(nullptr);
    if (FAILED(hr) || FAILED(e.readable->CopyFromBitmap(nullptr,e.target,nullptr))) return false;
    D2D1_MAPPED_RECT view={};
    if (FAILED(e.readable->Map(D2D1_MAP_OPTIONS_READ,&view))) return false;
    for (int y=0;y<h;++y) memcpy(data+y*w,view.bits+(size_t)y*view.pitch,w*4);
    e.readable->Unmap();
    return true;
}
}
extern "C" __declspec(dllexport) int a3b_effects(int mode,int w,int h,uint32_t* data,const A3FxNode* nodes,int count) {
    Guard guard;
    if (mode==-1) { for(auto& e:devices)e.close(); return 0; }
    if (!between(mode,0,2) || !between(count,0,A3_FX_MAX)) return -1;
    if (count && (!nodes || !data || !between(w,1,16384) || !between(h,1,16384) ||
                  (uint64_t)w*h>16777216)) return -1;
    for (int i=0;i<count;i++) if (!valid(nodes[i],i)) return -1;
    int result=0;
    for (int i=0;i<2;i++) {
        if (mode && mode!=i+1) continue;
        auto& e=devices[i];
        if (!e.init(i!=0)) continue;
        if (!count || render(e,w,h,data,nodes,count)) return i+1;
        e.close(); // 下一次命令可重新创建设备；失败时原始缓冲仍然完整。
        result=-2;
    }
    return result;
}
