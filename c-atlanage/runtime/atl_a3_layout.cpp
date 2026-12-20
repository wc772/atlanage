// DirectWrite 排版 + Direct2D 灰阶覆盖率。缓存与颜色无关，可供不同主题共享。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d2d1.h>
#include <dwrite_2.h>
#include <wincodec.h>
#include <stdlib.h>
#include <string.h>
#include "atl_a3_layout.h"

namespace {
template<class T> struct Local {
    T* p = nullptr;
    ~Local() { if (p) p->Release(); }
    T* operator->() { return p; }
};
struct Apartment {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~Apartment() { if (SUCCEEDED(hr)) CoUninitialize(); }
};
struct Entry {
    wchar_t *text, family[96];
    int length, size, weight, width, height, flags;
    IDWriteTextLayout* layout;
    int mw, mh;
    unsigned char* mask;
    unsigned long long stamp;
};
static Entry cache[96];
static unsigned long long clock_id;
static size_t used;
static SRWLOCK lock = SRWLOCK_INIT;
struct Guard {
    Guard() { AcquireSRWLockExclusive(&lock); }
    ~Guard() { ReleaseSRWLockExclusive(&lock); }
};
static void clear(Entry& e) {
    if (e.layout) e.layout->Release();
    if (e.mask) used -= (size_t)e.mw * e.mh;
    free(e.mask);
    free(e.text);
    e = {};
}
static Entry* oldest(Entry *except = nullptr) {
    Entry* best = nullptr;
    for (auto& e : cache)
        if (&e != except && (!best || e.stamp < best->stamp)) best = &e;
    return best;
}
static int round_up(float n) { int i = (int)n; return i + (n > i); }
static int64_t pair32(int x, int y) { return ((int64_t)(uint32_t)x << 32) | (uint32_t)y; }

static bool prepare(Entry& e, const A3LayoutQuery& q, const wchar_t* family, wchar_t* s, int n) {
    Local<IDWriteFactory> factory;
    Local<IDWriteTextFormat> format;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            (IUnknown**)&factory.p))) return false;
    if (FAILED(factory->CreateTextFormat(family, nullptr, (DWRITE_FONT_WEIGHT)q.weight,
            (q.flags & 16) ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, (float)q.size, L"zh-CN", &format.p))) return false;
    bool vertical = (q.flags & 128) != 0;
    bool rtl = !vertical && (q.flags & 8) != 0;
    if (vertical) {
        if (FAILED(format->SetReadingDirection(DWRITE_READING_DIRECTION_TOP_TO_BOTTOM)) ||
            FAILED(format->SetFlowDirection((q.flags & 256) ? DWRITE_FLOW_DIRECTION_LEFT_TO_RIGHT :
                                                             DWRITE_FLOW_DIRECTION_RIGHT_TO_LEFT))) return false;
    } else if (rtl) format->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
    format->SetWordWrapping((q.flags & 4) ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    int align = q.flags & 3;
    format->SetTextAlignment(align == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER :
        ((align == 2) != rtl ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING));
    if (q.flags & 32) format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (q.flags & 64) {
        DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        Local<IDWriteInlineObject> sign;
        if (SUCCEEDED(factory->CreateEllipsisTrimmingSign(format.p, &sign.p)))
            format->SetTrimming(&trimming, sign.p);
    }
    Local<IDWriteTextLayout> layout;
    if (FAILED(factory->CreateTextLayout(s, n, format.p, (float)q.width, (float)q.height, &layout.p))) return false;
    if (vertical) {
        Local<IDWriteTextLayout2> v;
        if (FAILED(layout->QueryInterface(IID_PPV_ARGS(&v.p))) ||
            FAILED(v->SetVerticalGlyphOrientation((q.flags & 512) ?
                DWRITE_VERTICAL_GLYPH_ORIENTATION_STACKED : DWRITE_VERTICAL_GLYPH_ORIENTATION_DEFAULT))) return false;
    }
    e.layout = layout.p; layout.p = nullptr;
    e.text = s;
    wcscpy(e.family, family);
    e.length = n; e.width = q.width; e.height = q.height;
    e.size = q.size; e.weight = q.weight; e.flags = q.flags;
    return true;
}

static bool raster(Entry& e) {
    Apartment com;
    if (FAILED(com.hr) && com.hr != RPC_E_CHANGED_MODE) return false;
    Local<IWICImagingFactory> wic;
    Local<IWICBitmap> bitmap;
    Local<ID2D1Factory> d2d;
    Local<ID2D1RenderTarget> rt;
    Local<ID2D1SolidColorBrush> white;
    int w = e.width, h = e.height;
    size_t bytes = (size_t)w * h;
    if (bytes > 8 * 1024 * 1024) return false;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_IWICImagingFactory, (void**)&wic.p)) ||
        FAILED(wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap.p)) ||
        FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d.p))) return false;
    auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (FAILED(d2d->CreateWicBitmapRenderTarget(bitmap.p, props, &rt.p)) ||
        FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(1,1,1,1), &white.p))) return false;
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0,0,0,0));
    rt->DrawTextLayout(D2D1::Point2F(), e.layout, white.p, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    if (FAILED(rt->EndDraw())) return false;
    Local<IWICBitmapLock> read;
    WICRect rect = {0,0,w,h};
    BYTE* pixels = nullptr;
    UINT size = 0, stride = 0;
    if (FAILED(bitmap->Lock(&rect, WICBitmapLockRead, &read.p)) ||
        FAILED(read->GetStride(&stride)) || FAILED(read->GetDataPointer(&size,&pixels)) ||
        !pixels || stride < (UINT)w*4 || size < (size_t)(h-1)*stride + w*4) return false;
    while (used + bytes > 12*1024*1024) {
        Entry* victim = nullptr;
        for (auto& old : cache) if (old.mask && (!victim || old.stamp < victim->stamp)) victim = &old;
        if (!victim) return false;
        clear(*victim);
    }
    e.mask = (unsigned char*)malloc(bytes);
    if (!e.mask) return false;
    e.mw = w; e.mh = h;
    used += bytes;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) e.mask[y*w+x] = pixels[y*stride+x*4+3];
    return true;
}

// 不向 AT 暴露 UTF-16 的半个代理对。命中尾半个字簇时移动到整个簇之后。
static int units(const wchar_t* s, int n, int cp) {
    int pos = 0;
    while (pos < n && cp-- > 0) {
        if (IS_HIGH_SURROGATE(s[pos]) && pos+1 < n && IS_LOW_SURROGATE(s[pos+1])) ++pos;
        ++pos;
    }
    return pos;
}
static int points(const wchar_t* s, int end) {
    int count = 0;
    for (int i = 0; i < end; ++i) if (!IS_LOW_SURROGATE(s[i])) ++count;
    return count;
}

// 逻辑上连续的选区，在双向行或折行后可以覆盖多块不相邻的区域。
static int highlight(const Entry& e, const A3LayoutQuery& q) {
    auto* target = static_cast<A3RangeTarget*>(q.context);
    if (!target || !target->rect || q.u < 0 || q.v < 0) return -1;
    int a = units(e.text, e.length, q.u), b = units(e.text, e.length, q.v);
    if (a == b) return 0;
    if (a > b) { int tmp = a; a = b; b = tmp; }
    DWRITE_HIT_TEST_METRICS local[8], *runs = local;
    UINT32 count = 0;
    HRESULT hr = e.layout->HitTestTextRange(a,b-a,0,0,runs,8,&count);
    if (hr == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) && count > 8) {
        UINT32 cap = count;
        runs = (DWRITE_HIT_TEST_METRICS*)calloc(cap, sizeof(*runs));
        if (!runs) return -1;
        hr = e.layout->HitTestTextRange(a,b-a,0,0,runs,cap,&count);
    }
    int drawn = 0;
    if (SUCCEEDED(hr)) {
        for (UINT32 i = 0; i < count; ++i) {
            const auto& r = runs[i];
            int x = (int)(r.left+.5f), y = (int)(r.top+.5f);
            int x2 = (int)(r.left+r.width+.5f), y2 = (int)(r.top+r.height+.5f);
            if (x < 0) x = 0;
            if (y < 0) y = 0;
            if (x2 > e.width) x2 = e.width;
            if (y2 > e.height) y2 = e.height;
            if (x2 <= x || y2 <= y) continue;
            target->rect(target->user, x, y, x2-x, y2-y);
            ++drawn;
        }
    }
    if (runs != local) free(runs);
    return FAILED(hr) ? -1 : drawn;
}
}

extern "C" __declspec(dllexport) int64_t a3b_layout(const A3LayoutQuery* query) {
    Guard guard;
    if (!query) { for (auto& e : cache) clear(e); return 0; }
    const auto& q = *query;
    if (!q.text || q.size <= 0 || q.size > 1024 || q.width <= 0 || q.height <= 0 ||
        q.width > 65536 || q.height > 65536 || q.weight < 1 || q.weight > 999) return -1;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, q.text, -1, nullptr, 0);
    if (n <= 0 || n > 65536) return -1;
    wchar_t family[96] = L"Segoe UI";
    if (q.family && *q.family && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            q.family, -1, family, 96)) return -1;
    wchar_t* text = (wchar_t*)malloc(n*sizeof(wchar_t));
    if (!text) return -1;
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, q.text, -1, text, n);
    --n;
    Entry* entry = nullptr;
    for (auto& e : cache) {
        if (e.layout && e.length == n && e.size == q.size && e.weight == q.weight &&
            e.width == q.width && e.height == q.height && e.flags == q.flags &&
            !wcscmp(e.text, text) && !wcscmp(e.family, family)) { entry = &e; break; }
    }
    if (entry) free(text);
    else {
        entry = oldest();
        clear(*entry);
        if (!prepare(*entry,q,family,text,n)) { free(text); return -1; }
    }
    entry->stamp = ++clock_id;
    if (q.mode == 0 || q.mode == 2) {
        if (!entry->mask && !raster(*entry)) return -1;
        if (q.mode == 0) return 1;
        if (!q.sink) return -1;
        q.sink(q.context, entry->mask, entry->mw, entry->mh);
    }
    if (q.mode == 1 || q.mode == 2) {
        DWRITE_TEXT_METRICS m;
        if (FAILED(entry->layout->GetMetrics(&m))) return -1;
        if (q.flags & 128) {
            Local<IDWriteTextLayout2> v;
            DWRITE_TEXT_METRICS1 metrics;
            if (FAILED(entry->layout->QueryInterface(IID_PPV_ARGS(&v.p))) ||
                FAILED(v->GetMetrics(&metrics))) return -1;
            return pair32(round_up(metrics.width),round_up(metrics.heightIncludingTrailingWhitespace));
        }
        return pair32(round_up(m.widthIncludingTrailingWhitespace), round_up(m.height));
    }
    DWRITE_HIT_TEST_METRICS hit;
    if (q.mode == 3) {
        BOOL trailing, inside;
        if (FAILED(entry->layout->HitTestPoint((float)q.u,(float)q.v,&trailing,&inside,&hit))) return -1;
        UINT32 end = hit.textPosition + (trailing ? hit.length : 0);
        return points(entry->text, end > (UINT32)n ? n : (int)end);
    }
    if (q.mode == 4) {
        float x,y;
        int pos = units(entry->text,n,q.u);
        BOOL trailing = pos && pos == n && entry->text[n-1] != L'\n' && entry->text[n-1] != L'\r';
        if (trailing) {
            --pos;
            if (pos && IS_LOW_SURROGATE(entry->text[pos])) --pos;
        }
        if (FAILED(entry->layout->HitTestTextPosition(pos,trailing,&x,&y,&hit))) return -1;
        // 纵排的插入线沿水平方向延伸，返回列中点，避免列边界命中相邻列。
        if ((q.flags & 128) && hit.width > 0) x = hit.left + hit.width * .5f;
        return pair32((int)(x+.5f),(int)(y+.5f));
    }
    if (q.mode == 5) return highlight(*entry,q);
    return -1;
}
