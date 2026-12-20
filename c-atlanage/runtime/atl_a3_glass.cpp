// AUI 自有计算着色器。两张纹理交替读写，四向模糊和透镜仅上传、读回各一次。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include "atl_a3_glass.h"

namespace {
static_assert(sizeof(A3Glass)==64,"HLSL cbuffer layout");
static const char shader[] =
#include "atl_a3_glass_shader.inc"
;
template<class T> void drop(T*& p) { if (p) p->Release(); p=nullptr; }
static SRWLOCK gate = SRWLOCK_INIT;
struct Guard {
    Guard(){ AcquireSRWLockExclusive(&gate); }
    ~Guard(){ ReleaseSRWLockExclusive(&gate); }
};
struct GlassDevice {
    ID3D11Device* device;
    ID3D11DeviceContext* dc;
    ID3D11ComputeShader *soften, *lens;
    ID3D11Buffer* constants;
    ID3D11Texture2D *planes[2], *readback;
    ID3D11ShaderResourceView* inputs[2];
    ID3D11UnorderedAccessView* outputs[2];
    int width, height;
    bool unavailable;

    void freeImages() {
        for (int i=0; i<2; i++) { drop(inputs[i]); drop(outputs[i]); drop(planes[i]); }
        drop(readback); width=height=0;
    }
    void close() {
        if (dc) dc->ClearState();
        freeImages(); drop(constants); drop(lens); drop(soften); drop(dc); drop(device);
        unavailable=false;
    }
    bool createKernel(decltype(&D3DCompile) compile, const char* entry, ID3D11ComputeShader** out) {
        ID3DBlob *code=nullptr, *error=nullptr;
        HRESULT hr=compile(shader,sizeof(shader)-1,"AUI.glass",nullptr,nullptr,entry,"cs_5_0",
                           D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
        if (error) {
            if (FAILED(hr)) OutputDebugStringA((char*)error->GetBufferPointer());
            error->Release();
        }
        if (SUCCEEDED(hr)) hr=device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,out);
        drop(code);
        return SUCCEEDED(hr);
    }
    bool init(bool warp) {
        if (device) return true;
        if (unavailable) return false;
        D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
        if (FAILED(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,
            nullptr,0,&level,1,D3D11_SDK_VERSION,&device,nullptr,&dc))) return false;
        // 没有系统 HLSL 编译器时仍可使用 CPU 材质以及 DLL 内其他后端。
        HMODULE lib=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!lib) return false;
        auto compile=reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(lib,"D3DCompile"));
        bool ok=compile && createKernel(compile,"soften",&soften) && createKernel(compile,"lens",&lens);
        FreeLibrary(lib);
        if (!ok) return false;
        D3D11_BUFFER_DESC desc={};
        desc.ByteWidth=sizeof(A3Glass); desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        return SUCCEEDED(device->CreateBuffer(&desc,nullptr,&constants));
    }
    bool reserve(int w,int h) {
        if (width>=w && height>=h) return true;
        freeImages();
        D3D11_TEXTURE2D_DESC desc={};
        desc.Width=w; desc.Height=h; desc.MipLevels=1; desc.ArraySize=1;
        desc.Format=DXGI_FORMAT_R32_UINT; desc.SampleDesc.Count=1;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        for (int i=0;i<2;i++) {
            if (FAILED(device->CreateTexture2D(&desc,nullptr,&planes[i])) ||
                FAILED(device->CreateShaderResourceView(planes[i],nullptr,&inputs[i])) ||
                FAILED(device->CreateUnorderedAccessView(planes[i],nullptr,&outputs[i]))) return false;
        }
        desc.BindFlags=0; desc.Usage=D3D11_USAGE_STAGING; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&desc,nullptr,&readback))) return false;
        width=w; height=h;
        return true;
    }
    void dispatch(const A3Glass& p, int src, ID3D11ComputeShader* kernel) {
        dc->UpdateSubresource(constants,0,nullptr,&p,0,0);
        dc->CSSetConstantBuffers(0,1,&constants);
        dc->CSSetShader(kernel,nullptr,0);
        dc->CSSetShaderResources(0,1,&inputs[src]);
        dc->CSSetUnorderedAccessViews(0,1,&outputs[1-src],nullptr);
        dc->Dispatch((p.sw+15)/16,(p.sh+15)/16,1);
        ID3D11ShaderResourceView* noneSRV=nullptr;
        ID3D11UnorderedAccessView* noneUAV=nullptr;
        dc->CSSetShaderResources(0,1,&noneSRV);
        dc->CSSetUnorderedAccessViews(0,1,&noneUAV,nullptr);
    }
    bool render(A3Glass p, uint32_t* image) {
        if (!reserve(p.sw,p.sh)) return false;
        D3D11_BOX box={0,0,0,(UINT)p.sw,(UINT)p.sh,1};
        dc->UpdateSubresource(planes[0],0,&box,image,p.sw*4,0);
        for (int pass=0;pass<2;pass++) {
            p.radius=(p.blur+1-pass)/2;
            if (!p.radius) break;
            p.axis=0; dispatch(p,0,soften);
            p.axis=1; dispatch(p,1,soften);
        }
        dispatch(p,0,lens);
        dc->CopySubresourceRegion(readback,0,0,0,0,planes[1],0,&box);
        D3D11_MAPPED_SUBRESOURCE view={};
        if (FAILED(dc->Map(readback,0,D3D11_MAP_READ,0,&view))) return false;
        for (int j=0;j<p.sh;j++) memcpy(image+j*p.sw,(char*)view.pData+(size_t)j*view.RowPitch,p.sw*4);
        dc->Unmap(readback,0);
        return true;
    }
};
static GlassDevice devices[2];
}
extern "C" __declspec(dllexport) int a3b_glass(int mode,const A3Glass* p,uint32_t* data) {
    Guard guard;
    if (mode==-1) { for (auto& dev:devices) dev.close(); return 0; }
    if (mode<1 || mode>2 || !p || !data || p->sw<1 || p->sh<1 || p->sw>16384 || p->sh>16384 ||
        (uint64_t)p->sw*p->sh>16777216 || p->w<1 || p->h<1 || p->w>65536 || p->h>65536 ||
        p->corner<0 || p->corner>p->w/2 || p->corner>p->h/2 || p->blur<0 || p->blur>48 ||
        p->bend<0 || p->bend>96 || p->density<0 || p->density>100 || p->light<0 || p->light>100 ||
        p->x<=-p->w || p->y<=-p->h || p->x>=p->sw || p->y>=p->sh) return -1;
    auto& dev=devices[mode-1];
    if (dev.unavailable) return 0;
    if (!dev.init(mode==2)) { dev.close(); dev.unavailable=true; return 0; }
    if (!dev.render(*p,data)) { dev.close(); return -2; }
    return mode;
}
