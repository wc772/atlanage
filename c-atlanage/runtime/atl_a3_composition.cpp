// 每个 HWND 有独立的合成目标。保留原预乘帧接口
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <stdlib.h>
#include <string.h>
#include "atl_a3_composition.h"

namespace {
struct Target {
    ID3D11Device* device;
    ID3D11DeviceContext* context;
    IDCompositionDevice* composition;
    IDCompositionTarget* target;
    IDCompositionVisual* visual;
    IDXGISwapChain1* chain;
    int width, height;
    int driver;
    ID3D11VertexShader* vertex;
    ID3D11PixelShader* pixel;
    ID3D11Buffer* params;
    ID3D11Texture2D *source, *frame;
    ID3D11ShaderResourceView* input;
    ID3D11RenderTargetView* output;
    A3CanvasView previous;
    uint32_t* shadow;
    bool unsupported;
};
template<class T> static void release(T*& p) {
    if (p) { p->Release(); p = nullptr; }
}
static void clearCanvas(Target* t) {
    release(t->input); release(t->output); release(t->source); release(t->frame);
    free(t->shadow); t->shadow=nullptr; t->previous={};
}
static void destroy(Target* t) {
    if (!t) return;
    if (t->target) t->target->SetRoot(nullptr);
    if (t->composition) t->composition->Commit();
    clearCanvas(t);
    release(t->vertex); release(t->pixel); release(t->params);
    release(t->visual); release(t->target); release(t->composition);
    release(t->chain); release(t->context); release(t->device);
    free(t);
}
static bool create(Target* t, HWND hwnd, int w, int h) {
    IDXGIDevice* dxgi = nullptr;
    IDXGIFactory2* factory = nullptr;
    IDXGIAdapter* adapter = nullptr;
    DXGI_SWAP_CHAIN_DESC1 d = {};
    d.Width = w; d.Height = h;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 2;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    d.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
        &t->device, nullptr, &t->context);
    t->driver=1;
    if (FAILED(hr)) {
        t->driver=2;
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
            &t->device, nullptr, &t->context);
    }
    if (SUCCEEDED(hr)) hr = t->device->QueryInterface(IID_PPV_ARGS(&dxgi));
    if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) hr = factory->CreateSwapChainForComposition(t->device, &d, nullptr, &t->chain);
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice(dxgi, IID_PPV_ARGS(&t->composition));
    release(factory); release(adapter); release(dxgi);
    if (SUCCEEDED(hr)) hr = t->composition->CreateTargetForHwnd(hwnd, TRUE, &t->target);
    if (SUCCEEDED(hr)) hr = t->composition->CreateVisual(&t->visual);
    if (SUCCEEDED(hr)) hr = t->visual->SetContent(t->chain);
    if (SUCCEEDED(hr)) hr = t->target->SetRoot(t->visual);
    if (SUCCEEDED(hr)) hr = t->composition->Commit();
    t->width = w; t->height = h;
    return SUCCEEDED(hr);
}
static Target* ensure(void** slot, HWND hwnd, int w, int h) {
    Target* t = static_cast<Target*>(*slot);
    if (!t) {
        t = static_cast<Target*>(calloc(1,sizeof(Target)));
        if (!t || !create(t,hwnd,w,h)) { destroy(t); return nullptr; }
        *slot = t;
    }
    if (t->width != w || t->height != h) {
        if (FAILED(t->chain->ResizeBuffers(0,w,h,DXGI_FORMAT_UNKNOWN,0))) {
            destroy(t); *slot=nullptr; return nullptr;
        }
        t->width = w; t->height = h;
    }
    return t;
}
#include "atl_a3_canvas.inc"
}

extern "C" __declspec(dllexport) int a3b_compose(void** slot, HWND hwnd, int w, int h, const void* pixels) {
    if (!slot) return 0;
    if (!hwnd) { destroy(static_cast<Target*>(*slot)); *slot = nullptr; return 1; }
    if (w <= 0 || h <= 0 || !pixels) return 0;
    Target* t=ensure(slot,hwnd,w,h);
    if (!t) return 0;
    if (t->source) clearCanvas(t);
    ID3D11Texture2D* back = nullptr;
    HRESULT hr = t->chain->GetBuffer(0,IID_PPV_ARGS(&back));
    if (SUCCEEDED(hr)) {
        t->context->UpdateSubresource(back,0,nullptr,pixels,w*4,0);
        release(back);
        hr = t->chain->Present(0,0);
    }
    if (FAILED(hr)) { destroy(t); *slot = nullptr; return 0; }
    return 1;
}

extern "C" __declspec(dllexport) int a3b_compose_canvas(void** slot, void* hwnd,
        const A3CanvasView* p, const uint32_t* data, uint32_t* uploaded) {
    if (!slot || !hwnd || !p || !data || !uploaded || p->cw<1 || p->ch<1 ||
        p->cw>16384 || p->ch>16384 || (uint64_t)p->cw*p->ch>16777216 ||
        p->pw<1 || p->ph<1 || p->pw>16384 || p->ph>16384 || (uint64_t)p->pw*p->ph>33554432 ||
        p->dw<1 || p->dh<1 || p->dw>131071 || p->dh>131071 || p->alpha<0 || p->alpha>255)
        return 0;
    *uploaded=0;
    Target* t=ensure(slot,(HWND)hwnd,p->pw,p->ph);
    if (!t || t->unsupported) return 0;
    if (!t->params && !setupCanvas(t)) { t->unsupported=true; return 0; }
    if (!renderCanvas(t,*p,data,uploaded)) { destroy(t); *slot=nullptr; return 0; }
    return t->driver;
}

// 仅供呈现像素诊断。正常路径不创建 staging 资源，也不等待 GPU 读回。
extern "C" __declspec(dllexport) int64_t a3b_compose_pixel(void* slot, int x, int y) {
    auto* t=static_cast<Target*>(slot);
    if (!t || !t->frame || x<0 || y<0 || x>=t->width || y>=t->height) return -1;
    D3D11_TEXTURE2D_DESC d={};
    t->frame->GetDesc(&d);
    d.Width=d.Height=1; d.Usage=D3D11_USAGE_STAGING; d.BindFlags=0; d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* probe=nullptr;
    if (FAILED(t->device->CreateTexture2D(&d,nullptr,&probe))) return -1;
    D3D11_BOX box={(UINT)x,(UINT)y,0,(UINT)x+1,(UINT)y+1,1};
    t->context->CopySubresourceRegion(probe,0,0,0,0,t->frame,0,&box);
    D3D11_MAPPED_SUBRESOURCE map={};
    int64_t value=-1;
    if (SUCCEEDED(t->context->Map(probe,0,D3D11_MAP_READ,0,&map))) {
        value=*(const uint32_t*)map.pData;
        t->context->Unmap(probe,0);
    }
    release(probe);
    return value;
}
