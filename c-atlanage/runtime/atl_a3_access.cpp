// UI Automation 服务端：每个 HWND 一个树快照，稳定元素编号跨布局/换页保持。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <ole2.h>
#include <uiautomationcore.h>
#include <uiautomationcoreapi.h>
#include <new>
#include "atl_a3_access.h"

namespace {
using Host = HRESULT (WINAPI*)(HWND, IRawElementProviderSimple**);
using Respond = LRESULT (WINAPI*)(HWND, WPARAM, LPARAM, IRawElementProviderSimple*);
static Host host;
static Respond respond;
static SRWLOCK guard = SRWLOCK_INIT;
struct Lock {
    Lock() { AcquireSRWLockExclusive(&guard); }
    ~Lock() { ReleaseSRWLockExclusive(&guard); }
};
struct View {
    HWND hwnd;
    unsigned serial;
    int count, first, pending;
    A3UiaElem nodes[64];
    A3UiaAction queue[16];
    View *next;
};
static View* views;
static unsigned serial;
static View* find(HWND h) {
    for (View* v=views; v; v=v->next) if (v->hwnd == h) return v;
    return nullptr;
}
static int indexOf(View* v, int id) {
    for (int i=0; i<v->count; ++i) if (v->nodes[i].id == id) return i;
    return -1;
}
static BSTR bstr(const char* s) {
    int n = MultiByteToWideChar(CP_UTF8,0,s,-1,nullptr,0);
    BSTR b = SysAllocStringLen(nullptr, n>0 ? n-1 : 0);
    if (b && n>0) MultiByteToWideChar(CP_UTF8,0,s,-1,b,n);
    return b;
}

struct Provider final : IRawElementProviderSimple, IRawElementProviderFragment,
        IRawElementProviderFragmentRoot, IInvokeProvider, IToggleProvider, IRangeValueProvider, IValueProvider,
        IScrollProvider {
    HWND hwnd;
    unsigned serial;
    int id;
    LONG refs = 1;
    Provider(HWND h, unsigned gen, int key) : hwnd(h), serial(gen), id(key) {}
    // COM 可能在代理线程上访问；只在锁内查快照，系统调用和字符串分配均在锁外。
    View* view() {
        View* v = find(hwnd);
        return v && v->serial == serial ? v : nullptr;
    }
    bool snapshot(A3UiaElem& e) {
        Lock lock;
        View* v = view();
        if (!v) return false;
        if (!id) { e = {}; e.enabled = 1; e.type = 50032; return true; }
        int i = indexOf(v,id);
        if (i < 0) return false;
        e = v->nodes[i]; return true;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple))
            *out = static_cast<IRawElementProviderSimple*>(this);
        else if (riid == __uuidof(IRawElementProviderFragment)) *out = static_cast<IRawElementProviderFragment*>(this);
        else if (!id && riid == __uuidof(IRawElementProviderFragmentRoot)) *out = static_cast<IRawElementProviderFragmentRoot*>(this);
        else {
            A3UiaElem e;
            if (!snapshot(e)) return UIA_E_ELEMENTNOTAVAILABLE;
            if (riid == __uuidof(IInvokeProvider) && (e.flags & 4)) *out = static_cast<IInvokeProvider*>(this);
            if (riid == __uuidof(IToggleProvider) && (e.flags & 8)) *out = static_cast<IToggleProvider*>(this);
            if (riid == __uuidof(IRangeValueProvider) && (e.flags & 16)) *out = static_cast<IRangeValueProvider*>(this);
            if (riid == __uuidof(IValueProvider) && (e.flags & 32)) *out = static_cast<IValueProvider*>(this);
            if (riid == __uuidof(IScrollProvider) && (e.flags & 128)) *out = static_cast<IScrollProvider*>(this);
        }
        if (!*out) return E_NOINTERFACE;
        AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG n = InterlockedDecrement(&refs);
        if (!n) { this->~Provider(); free(this); }
        return n;
    }
    Provider* make(int key) {
        void* p = malloc(sizeof(Provider));
        return p ? new (p) Provider(hwnd,serial,key) : nullptr;
    }
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* p) override {
        *p = ProviderOptions_ServerSideProvider; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID pattern,IUnknown** out) override {
        *out = nullptr;
        HRESULT hr = E_NOINTERFACE;
        if (pattern == 10000) hr = QueryInterface(__uuidof(IInvokeProvider),(void**)out);
        if (pattern == 10015) hr = QueryInterface(__uuidof(IToggleProvider),(void**)out);
        if (pattern == 10003) hr = QueryInterface(__uuidof(IRangeValueProvider),(void**)out);
        if (pattern == 10002) hr = QueryInterface(__uuidof(IValueProvider),(void**)out);
        if (pattern == 10004) hr = QueryInterface(__uuidof(IScrollProvider),(void**)out);
        return hr == E_NOINTERFACE ? S_OK : hr;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID prop, VARIANT* p) override {
        VariantInit(p);
        A3UiaElem e;
        if (!snapshot(e)) return UIA_E_ELEMENTNOTAVAILABLE;
        if (prop == 30024) { p->vt = VT_BSTR; p->bstrVal = SysAllocString(L"Atlanage.AUI3"); }
        else if (!id) return S_OK; // 窗口名、句柄等由宿主 HWND 提供
        else if (prop == 30003) { p->vt = VT_I4; p->lVal = e.type; }
        else if (prop == 30005 || prop == 30011 || prop == 30013) {
            p->vt = VT_BSTR;
            p->bstrVal = bstr(prop == 30005 ? e.name : (prop == 30011 ? e.aid : e.help));
        } else if (prop == 30008 || prop == 30009 || prop == 30010 || prop == 30016 ||
                   prop == 30017 || prop == 30019 || prop == 30022) {
            p->vt = VT_BOOL;
            bool value = prop == 30008 ? (e.flags&1) : prop == 30009 ? (e.flags&2) :
                         prop == 30010 ? e.enabled : prop == 30019 ? (e.flags&64) :
                         prop == 30022 ? false : true;
            p->boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** p) override {
        *p = nullptr; return !id && host ? host(hwnd,p) : S_OK;
    }
    HRESULT fragment(int key, IRawElementProviderFragment** p) {
        *p = nullptr;
        if (key < 0) return S_OK;
        if (key == id) { AddRef(); *p = this; } else *p = make(key);
        return *p ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection dir, IRawElementProviderFragment** p) override {
        *p = nullptr;
        Lock lock;
        View* v = view();
        if (!v) return UIA_E_ELEMENTNOTAVAILABLE;
        int i = indexOf(v,id);
        if (id && i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        int depth = i < 0 ? -1 : v->nodes[i].depth;
        int key = -1;
        if (dir == NavigateDirection_Parent && id) {
            key = 0;
            for (int j=i-1; j>=0; --j) if (v->nodes[j].depth < depth) { key = v->nodes[j].id; break; }
        } else if (dir == NavigateDirection_FirstChild || dir == NavigateDirection_LastChild) {
            for (int j=i+1; j<v->count && v->nodes[j].depth > depth; ++j) {
                if (v->nodes[j].depth != depth+1) continue;
                key = v->nodes[j].id;
                if (dir == NavigateDirection_FirstChild) break;
            }
        } else if (id && (dir == NavigateDirection_PreviousSibling || dir == NavigateDirection_NextSibling)) {
            int step = dir == NavigateDirection_PreviousSibling ? -1 : 1;
            for (int j=i+step; j>=0 && j<v->count && v->nodes[j].depth >= depth; j+=step)
                if (v->nodes[j].depth == depth) { key = v->nodes[j].id; break; }
        }
        return fragment(key,p);
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** p) override {
        *p = nullptr;
        if (!id) return S_OK;
        *p = SafeArrayCreateVector(VT_I4,0,2);
        if (!*p) return E_OUTOFMEMORY;
        LONG k=0, prefix=UiaAppendRuntimeId;
        SafeArrayPutElement(*p,&k,&prefix); ++k;
        return SafeArrayPutElement(*p,&k,&id);
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* p) override {
        A3UiaElem e;
        if (!snapshot(e)) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!id) {
            RECT r;
            if (!GetWindowRect(hwnd,&r)) return UIA_E_ELEMENTNOTAVAILABLE;
            e.x=r.left; e.y=r.top; e.w=r.right-r.left; e.h=r.bottom-r.top;
        }
        *p = {(double)e.x,(double)e.y,(double)e.w,(double)e.h}; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** p) override { *p=nullptr; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** p) override {
        if (!id) { AddRef(); *p=this; } else *p=make(0);
        return *p ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x,double y,IRawElementProviderFragment** p) override {
        Lock lock;
        View* v = view();
        if (!v) return UIA_E_ELEMENTNOTAVAILABLE;
        for (int i=v->count-1; i>=0; --i) {
            auto& e=v->nodes[i];
            if (e.x<=x && x<e.x+e.w && e.y<=y && y<e.y+e.h) return fragment(e.id,p);
        }
        return fragment(0,p);
    }
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** p) override {
        Lock lock;
        View* v = view();
        if (!v) return UIA_E_ELEMENTNOTAVAILABLE;
        for (int i=0; i<v->count; ++i) if (v->nodes[i].flags&1) return fragment(v->nodes[i].id,p);
        return fragment(-1,p);
    }
    HRESULT action(int kind,int value=0,const wchar_t* text=nullptr) {
        Lock lock;
        View* v=view();
        int i=v ? indexOf(v,id) : -1;
        if (i<0) return UIA_E_ELEMENTNOTAVAILABLE;
        const auto& e = v->nodes[i];
        if (!e.enabled) return UIA_E_ELEMENTNOTENABLED;
        if (!(e.flags & (1<<kind)) || (kind==5 && (e.flags & 64))) return UIA_E_INVALIDOPERATION;
        if (v->pending == 16) return UIA_E_TIMEOUT;
        auto& a=v->queue[(v->first+v->pending)%16];
        a.id=id; a.kind=kind; a.value=value; a.text[0]=0;
        if (text && !WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text,-1,a.text,sizeof(a.text),nullptr,nullptr))
            return E_INVALIDARG;
        ++v->pending; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override { return action(1); }
    HRESULT STDMETHODCALLTYPE Invoke() override { return action(2); }
    HRESULT STDMETHODCALLTYPE Toggle() override { return action(3); }
    HRESULT STDMETHODCALLTYPE get_ToggleState(ToggleState* p) override {
        A3UiaElem e;
        if (!snapshot(e)) return UIA_E_ELEMENTNOTAVAILABLE;
        *p=e.value ? ToggleState_On : ToggleState_Off; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetValue(double n) override {
        A3UiaElem e;
        if (!snapshot(e)) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!(n>=e.min && n<=e.max)) return E_INVALIDARG;
        return action(4,(int)n);
    }
    HRESULT number(double* p,int field) {
        A3UiaElem e;
        if (!snapshot(e)) return UIA_E_ELEMENTNOTAVAILABLE;
        *p=field==0 ? e.value : field==1 ? e.min : field==2 ? e.max :
           field==3 ? e.step : e.step*10.0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_Value(double* p) override { return number(p,0); }
    HRESULT STDMETHODCALLTYPE get_Minimum(double* p) override { return number(p,1); }
    HRESULT STDMETHODCALLTYPE get_Maximum(double* p) override { return number(p,2); }
    HRESULT STDMETHODCALLTYPE get_SmallChange(double* p) override { return number(p,3); }
    HRESULT STDMETHODCALLTYPE get_LargeChange(double* p) override { return number(p,4); }
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* p) override { *p=FALSE; return S_OK; }
    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR s) override { return s ? action(5,0,s) : E_INVALIDARG; }
    HRESULT STDMETHODCALLTYPE get_Value(BSTR* p) override {
        A3UiaElem e;
        if (!snapshot(e)) return UIA_E_ELEMENTNOTAVAILABLE;
        if ((e.flags&64) || !(e.flags&32)) return E_ACCESSDENIED;
        *p=bstr(e.text); return *p ? S_OK : E_OUTOFMEMORY;
    }
    // 虚拟列表：value 是首行号，max 是末页首行号，step 是一页的完整行数。
    HRESULT STDMETHODCALLTYPE Scroll(ScrollAmount horizontal, ScrollAmount vertical) override {
        A3UiaElem e;
        if (!snapshot(e)) return UIA_E_ELEMENTNOTAVAILABLE;
        if (horizontal!=ScrollAmount_NoAmount) return UIA_E_INVALIDOPERATION;
        if (vertical==ScrollAmount_NoAmount) return S_OK;
        if (!e.max) return UIA_E_INVALIDOPERATION;
        switch (vertical) {
        case ScrollAmount_LargeDecrement: return action(8,-e.step);
        case ScrollAmount_SmallDecrement: return action(8,-1);
        case ScrollAmount_LargeIncrement: return action(8,e.step);
        case ScrollAmount_SmallIncrement: return action(8,1);
        default: return E_INVALIDARG;
        }
    }
    HRESULT STDMETHODCALLTYPE SetScrollPercent(double horizontal,double vertical) override {
        A3UiaElem e;
        if (!snapshot(e)) return UIA_E_ELEMENTNOTAVAILABLE;
        if (horizontal!=-1) return UIA_E_INVALIDOPERATION;
        if (vertical==-1) return S_OK;
        if (!(vertical>=0 && vertical<=100)) return E_INVALIDARG;
        if (!e.max) return UIA_E_INVALIDOPERATION;
        return action(7,(int)(vertical*e.max/100+.5));
    }
    HRESULT STDMETHODCALLTYPE get_HorizontalScrollPercent(double* p) override { *p=-1; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_HorizontalViewSize(double* p) override { *p=100; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_HorizontallyScrollable(BOOL* p) override { *p=FALSE; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_VerticalScrollPercent(double* p) override {
        A3UiaElem e;
        if (!snapshot(e)) return UIA_E_ELEMENTNOTAVAILABLE;
        *p=e.max ? 100.*e.value/e.max : -1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_VerticalViewSize(double* p) override {
        A3UiaElem e;
        if (!snapshot(e)) return UIA_E_ELEMENTNOTAVAILABLE;
        *p=e.max ? 100.*e.step/(e.max+e.step) : 100;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_VerticallyScrollable(BOOL* p) override {
        A3UiaElem e;
        if (!snapshot(e)) return UIA_E_ELEMENTNOTAVAILABLE;
        *p=e.max>0;
        return S_OK;
    }
};
}

extern "C" __declspec(dllexport) intptr_t a3b_access(void* handle,int op,intptr_t a,intptr_t b,void* data) {
    HWND hwnd=(HWND)handle;
    if (!hwnd) return 0;
    if (op == 1) {
        Lock lock;
        View* v=find(hwnd);
        if (!v) {
            if (!respond) {
                HMODULE dll=LoadLibraryW(L"uiautomationcore.dll");
                if (!dll) return 0;
                host=(Host)GetProcAddress(dll,"UiaHostProviderFromHwnd");
                respond=(Respond)GetProcAddress(dll,"UiaReturnRawElementProvider");
                if (!respond) return 0;
            }
            v=(View*)calloc(1,sizeof(View));
            if (!v) return 0;
            v->serial=++serial; v->hwnd=hwnd; v->next=views; views=v;
        }
        if (a<0 || a>64) return 0;
        v->count=(int)a;
        if (a) memcpy(v->nodes,data,a*sizeof(A3UiaElem));
        return 1;
    }
    if (op == 2) {
        Lock lock;
        View* v=find(hwnd);
        if (!v || !v->pending) return 0;
        *(A3UiaAction*)data=v->queue[v->first];
        --v->pending; v->first=(v->first+1)%16;
        return 1;
    }
    if (op == 3 && (LONG)b == UiaRootObjectId) {
        unsigned generation;
        {
            Lock lock;
            View* v=find(hwnd);
            if (!v) return 0;
            generation=v->serial;
        }
        void* buf=malloc(sizeof(Provider));
        if (!buf) return 0;
        auto* root=new (buf) Provider(hwnd,generation,0);
        auto result=respond(hwnd,a,b,root);
        root->Release();
        return result;
    }
    if (op == 4) {
        Lock lock;
        View** slot=&views;
        while (*slot && (*slot)->hwnd != hwnd) slot=&(*slot)->next;
        if (*slot) { auto old=*slot; *slot=old->next; free(old); }
    }
    return 0;
}
