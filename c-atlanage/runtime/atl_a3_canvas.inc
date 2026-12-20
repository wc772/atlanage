// 包含于 atl_a3_composition.cpp。顶点着色器生成全屏三角形，像素着色器使用与
// a3_scale_rect 相同的整数逆映射。输入保留直通道直至应用整窗透明度。
static_assert(sizeof(A3CanvasView)==48,"canvas constant layout");
static const char canvasShader[]=R"HLSL(
cbuffer View : register(b0) {
    int2 canvas, screen;
    int2 origin, extent;
    uint opacity; uint3 reserved;
};
Texture2D<uint> image : register(t0);
float4 fullscreen(uint id : SV_VertexID) : SV_Position {
    return float4(id==1 ? 3 : -1, id==2 ? -3 : 1, 0, 1);
}
float4 compose(float4 pos : SV_Position) : SV_Target {
    int2 p = int2((int)pos.x,screen.y-1-(int)pos.y)-origin;
    if (any(p<0) || any(p>=extent)) return 0;
    int2 q = p*canvas/extent;
    uint c = image.Load(int3(q.x,canvas.y-1-q.y,0));
    uint a = (c>>24)*opacity/255u;
    uint3 rgb = ((c>>uint3(16,8,0))&255u)*a/255u;
    return float4(rgb,a)/255.0;
}
)HLSL";

static bool setupCanvas(Target* t) {
    HMODULE lib=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) return false;
    auto compile=reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(lib,"D3DCompile"));
    HRESULT hr=E_FAIL;
    if (compile) {
        for (int i=0;i<2;i++) {
            ID3DBlob *code=nullptr, *err=nullptr;
            hr=compile(canvasShader,sizeof(canvasShader)-1,"AUI.canvas",nullptr,nullptr,
                       i ? "compose" : "fullscreen",i ? "ps_4_0" : "vs_4_0",
                       D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&err);
            if (FAILED(hr) && err) OutputDebugStringA((char*)err->GetBufferPointer());
            release(err);
            if (SUCCEEDED(hr)) {
                if (i==0) hr=t->device->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&t->vertex);
                else hr=t->device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&t->pixel);
            }
            release(code);
            if (FAILED(hr)) break;
        }
    }
    FreeLibrary(lib);
    if (FAILED(hr)) return false;
    D3D11_BUFFER_DESC d={};
    d.ByteWidth=sizeof(A3CanvasView); d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    return SUCCEEDED(t->device->CreateBuffer(&d,nullptr,&t->params));
}

static bool allocateCanvas(Target* t, const A3CanvasView& p) {
    D3D11_TEXTURE2D_DESC d={};
    d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
    if (t->previous.cw!=p.cw || t->previous.ch!=p.ch) {
        release(t->input); release(t->source);
        free(t->shadow); t->shadow=(uint32_t*)malloc((size_t)p.cw*p.ch*4);
        d.Width=p.cw; d.Height=p.ch; d.Format=DXGI_FORMAT_R32_UINT;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if (!t->shadow || FAILED(t->device->CreateTexture2D(&d,nullptr,&t->source)) ||
            FAILED(t->device->CreateShaderResourceView(t->source,nullptr,&t->input))) return false;
    }
    if (t->previous.pw!=p.pw || t->previous.ph!=p.ph) {
        release(t->output); release(t->frame);
        d.Width=p.pw; d.Height=p.ph; d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        d.BindFlags=D3D11_BIND_RENDER_TARGET;
        if (FAILED(t->device->CreateTexture2D(&d,nullptr,&t->frame)) ||
            FAILED(t->device->CreateRenderTargetView(t->frame,nullptr,&t->output))) return false;
    }
    return true;
}

// 相同帧不再传输；改变窗口尺寸、透明度或视口时也可以复用未变的源纹理。
static bool renderCanvas(Target* t, const A3CanvasView& p,const uint32_t* data,uint32_t* uploaded) {
    if (!allocateCanvas(t,p)) return false;
    int left=0,top=0,right=p.cw,bottom=p.ch;
    if (p.cw==t->previous.cw && p.ch==t->previous.ch) {
        left=p.cw; top=p.ch; right=bottom=0;
        for (int row=0;row<p.ch;row++) {
            const uint32_t* a=data+row*p.cw;
            const uint32_t* b=t->shadow+row*p.cw;
            if (memcmp(a,b,(size_t)p.cw*4)==0) continue;
            if (row<top) top=row;
            bottom=row+1;
            int x=0;
            while (x<left && a[x]==b[x]) ++x;
            left=x;
            x=p.cw;
            while (x>right && a[x-1]==b[x-1]) --x;
            right=x;
        }
    }
    auto* dc=t->context;
    if (right>left && bottom>top) {
        D3D11_BOX box={(UINT)left,(UINT)top,0,(UINT)right,(UINT)bottom,1};
        dc->UpdateSubresource(t->source,0,&box,data+top*p.cw+left,p.cw*4,0);
        for (int row=top;row<bottom;row++)
            memcpy(t->shadow+row*p.cw+left,data+row*p.cw+left,(size_t)(right-left)*4);
        *uploaded=(uint32_t)((right-left)*(bottom-top));
    } else if (memcmp(&t->previous,&p,sizeof(p))==0) {
        return SUCCEEDED(t->device->GetDeviceRemovedReason());
    }
    D3D11_VIEWPORT view={0,0,(float)p.pw,(float)p.ph,0,1};
    dc->RSSetViewports(1,&view);
    dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    dc->VSSetShader(t->vertex,nullptr,0);
    dc->PSSetShader(t->pixel,nullptr,0);
    dc->UpdateSubresource(t->params,0,nullptr,&p,0,0);
    dc->PSSetConstantBuffers(0,1,&t->params);
    dc->PSSetShaderResources(0,1,&t->input);
    dc->OMSetRenderTargets(1,&t->output,nullptr);
    dc->Draw(3,0);
    dc->OMSetRenderTargets(0,nullptr,nullptr);
    ID3D11ShaderResourceView* empty=nullptr;
    dc->PSSetShaderResources(0,1,&empty);
    ID3D11Texture2D* back=nullptr;
    if (FAILED(t->chain->GetBuffer(0,IID_PPV_ARGS(&back)))) return false;
    dc->CopyResource(back,t->frame);
    release(back);
    if (FAILED(t->chain->Present(0,0))) return false;
    t->previous=p;
    return true;
}
