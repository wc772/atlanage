#include "atl_lib.h"
#include "runtime.h"
#include "common.h"

#ifndef WINAPI
#define WINAPI __stdcall
#endif
typedef void*     UI_HWND;
typedef void*     UI_HMENU;
typedef void*     UI_HINSTANCE;
typedef void*     UI_HBRUSH;
typedef void*     UI_HDC;
typedef void*     UI_HBITMAP;
typedef void*     UI_HGDIOBJ;
typedef uint64_t  UI_WPARAM;
typedef int64_t   UI_LPARAM;
typedef int64_t   UI_LRESULT;
typedef uint32_t  UI_UINT;
typedef int32_t   UI_BOOL;
typedef uint32_t  UI_DWORD;

typedef UI_LRESULT (WINAPI *UI_WNDPROC)(UI_HWND, UI_UINT, UI_WPARAM, UI_LPARAM);

typedef struct {
    UI_UINT    cbSize;
    UI_UINT    style;
    UI_WNDPROC lpfnWndProc;
    int32_t    cbClsExtra;
    int32_t    cbWndExtra;
    UI_HINSTANCE hInstance;
    void*      hIcon;
    void*      hCursor;
    UI_HBRUSH  hbrBackground;
    const char* lpszMenuName;
    const char* lpszClassName;
    void*      hIconSm;
} UI_WNDCLASSEXA;

typedef struct {
    UI_HWND hwnd;
    UI_UINT message;
    UI_WPARAM wParam;
    UI_LPARAM lParam;
    uint32_t time;
    int32_t pt_x;
    int32_t pt_y;
} UI_MSG;

typedef struct {
    uint32_t biSize;
    int32_t  biWidth;
    int32_t  biHeight;
    uint16_t biPlanes;
    uint16_t biBitCount;
    uint32_t biCompression;
    uint32_t biSizeImage;
    int32_t  biXPelsPerMeter;
    int32_t  biYPelsPerMeter;
    uint32_t biClrUsed;
    uint32_t biClrImportant;
} UI_BITMAPINFOHEADER;

typedef struct {
    UI_BITMAPINFOHEADER bmiHeader;
    uint32_t            bmiColors[3];
} UI_BITMAPINFO;

typedef struct {
    void*  hdc;
    int    fErase;
    struct { int l, t, r, b; } rcPaint;
    int    fRestore;
    int    fIncUpdate;
    unsigned char rgbReserved[32];
} UI_PAINTSTRUCT;

#define UI_WS_OVERLAPPEDWINDOW 0x00CF0000
#define UI_WS_VISIBLE          0x10000000

#define UI_WM_DESTROY          0x0002
#define UI_WM_PAINT            0x000F
#define UI_WM_KEYDOWN          0x0100
#define UI_WM_KEYUP            0x0101
#define UI_WM_CHAR             0x0102
#define UI_WM_MOUSEMOVE        0x0200
#define UI_WM_LBUTTONDOWN      0x0201
#define UI_WM_LBUTTONUP        0x0202
#define UI_WM_RBUTTONDOWN      0x0203
#define UI_WM_RBUTTONUP        0x0204
#define UI_WM_MOUSEWHEEL       0x020A
#define UI_WM_SIZE             0x0005
#define UI_WM_CLOSE            0x0010
#define UI_WM_QUIT             0x0012

#define UI_SW_SHOW             5
#define UI_SRCCOPY             0x00CC0020
#define UI_DIB_RGB_COLORS      0
#define UI_BI_BITFIELDS        3

__declspec(dllimport) uint16_t  WINAPI RegisterClassExA(const UI_WNDCLASSEXA*);
__declspec(dllimport) UI_HWND   WINAPI CreateWindowExA(uint32_t, const char*, const char*, uint32_t, int, int, int, int, UI_HWND, UI_HMENU, UI_HINSTANCE, void*);
__declspec(dllimport) UI_LRESULT WINAPI DefWindowProcA(UI_HWND, UI_UINT, UI_WPARAM, UI_LPARAM);
__declspec(dllimport) int       WINAPI GetMessageA(UI_MSG*, UI_HWND, UI_UINT, UI_UINT);
__declspec(dllimport) int       WINAPI PeekMessageA(UI_MSG*, UI_HWND, UI_UINT, UI_UINT, uint32_t);
__declspec(dllimport) int       WINAPI TranslateMessage(const UI_MSG*);
__declspec(dllimport) UI_LRESULT WINAPI DispatchMessageA(const UI_MSG*);
__declspec(dllimport) UI_BOOL   WINAPI ShowWindow(UI_HWND, int);
__declspec(dllimport) UI_BOOL   WINAPI UpdateWindow(UI_HWND);
__declspec(dllimport) UI_BOOL   WINAPI DestroyWindow(UI_HWND);
__declspec(dllimport) void      WINAPI PostQuitMessage(int);
__declspec(dllimport) UI_BOOL   WINAPI GetClientRect(UI_HWND, void* rect);
__declspec(dllimport) int       WINAPI GetWindowTextW(UI_HWND, unsigned short*, int);
__declspec(dllimport) UI_BOOL   WINAPI InvalidateRect(UI_HWND, const void* rect, UI_BOOL erase);
__declspec(dllimport) UI_HDC    WINAPI BeginPaint(UI_HWND, void* lpPaint);
__declspec(dllimport) UI_BOOL   WINAPI EndPaint(UI_HWND, const void* lpPaint);

__declspec(dllimport) UI_HBITMAP WINAPI CreateDIBSection(UI_HDC, const UI_BITMAPINFO*, uint32_t usage, void** bits, void* hSection, uint32_t offset);
__declspec(dllimport) UI_HGDIOBJ WINAPI SelectObject(UI_HDC, UI_HGDIOBJ);
__declspec(dllimport) UI_BOOL   WINAPI BitBlt(UI_HDC, int, int, int, int, UI_HDC, int, int, uint32_t);
__declspec(dllimport) UI_BOOL   WINAPI DeleteObject(UI_HGDIOBJ);
__declspec(dllimport) UI_HDC    WINAPI CreateCompatibleDC(UI_HDC);
__declspec(dllimport) UI_BOOL   WINAPI DeleteDC(UI_HDC);

static long long ui_to_int(AtlObj* v) {
    if (!v) return 0;
    switch (v->tag) {
        case ATL_INT:   return v->as.i;
        case ATL_FLOAT: return (long long)v->as.f;
        case ATL_BOOL:  return v->as.i ? 1 : 0;
        default:        return 0;
    }
}

static unsigned short* utf8_to_wstr(const char* s);

__declspec(dllimport) UI_HWND WINAPI CreateWindowExW(uint32_t, const unsigned short*, const unsigned short*, uint32_t, int, int, int, int, UI_HWND, UI_HMENU, UI_HINSTANCE, void*);

typedef struct {
    uint32_t type;

    uint32_t key_code;
    uint32_t mouse_x;
    uint32_t mouse_y;
    int32_t  wheel_delta;
    uint32_t char_code;
    uint32_t new_w;
    uint32_t new_h;
} AUIEvent;

#define AUI_MAX_WINDOWS 8
typedef struct {
    UI_HWND hwnd;
    UI_HDC  mem_dc;
    UI_HBITMAP dib;
    uint32_t* pixels;
    int fb_w, fb_h;
    int win_w, win_h;
    int closed;
    int vsync;
    int fps_target;
    long long last_frame_ms;
    AUIEvent queue[256];
    int q_head, q_tail;
} AUIWindow;

static AUIWindow g_wins[AUI_MAX_WINDOWS];
static int g_ui_class_registered = 0;
static int g_current_window = -1;

static int get_target_idx(AtlObj* id_obj);

static int win_idx(UI_HWND hwnd) {
    for (int i = 0; i < AUI_MAX_WINDOWS; i++) {
        if (g_wins[i].hwnd == hwnd) return i;
    }
    return -1;
}

static int win_idx_by_title(const char* title) {
    if (!title) return -1;
    unsigned short* wt = utf8_to_wstr(title);
    int found = -1;
    if (wt) {
        for (int i = 0; i < AUI_MAX_WINDOWS; i++) {
            if (!g_wins[i].hwnd) continue;
            unsigned short buf[512];
            if (GetWindowTextW(g_wins[i].hwnd, buf, 511) > 0) {

                int eq = 1;
                for (int k = 0; ; k++) {
                    if (buf[k] != wt[k]) { eq = 0; break; }
                    if (buf[k] == 0) break;
                }
                if (eq) { found = i; break; }
            }
        }
        atl_free(wt);
    }
    return found;
}

static void enqueue_event(int idx, const AUIEvent* ev) {
    AUIWindow* w = &g_wins[idx];
    int next = (w->q_tail + 1) % 256;
    if (next == w->q_head) return;
    w->queue[w->q_tail] = *ev;
    w->q_tail = next;
}

static int dequeue_event(int idx, AUIEvent* out) {
    AUIWindow* w = &g_wins[idx];
    if (w->q_head == w->q_tail) return 0;
    *out = w->queue[w->q_head];
    w->q_head = (w->q_head + 1) % 256;
    return 1;
}

static void mouse_to_fb(int idx, UI_LPARAM lp, uint32_t* x, uint32_t* y) {
    int16_t mx = (int16_t)((uint32_t)lp & 0xFFFF);
    int16_t my = (int16_t)(((uint32_t)lp >> 16) & 0xFFFF);
    AUIWindow* w = &g_wins[idx];

    *x = (uint32_t)(mx - w->win_w / 2);
    *y = (uint32_t)(w->win_h / 2 - my);
}

static UI_LRESULT WINAPI atl_gfx_wndproc(UI_HWND hwnd, UI_UINT msg, UI_WPARAM wp, UI_LPARAM lp) {
    int idx = win_idx(hwnd);
    if (idx < 0) return DefWindowProcA(hwnd, msg, wp, lp);

    AUIEvent ev;
    atl_memset(&ev, 0, sizeof(ev));

    switch (msg) {
        case UI_WM_KEYDOWN:
            ev.type = 1;
            ev.key_code = (uint32_t)wp;
            enqueue_event(idx, &ev);
            return 0;
        case UI_WM_CHAR:
            ev.type = 8;
            ev.char_code = (uint32_t)wp;
            enqueue_event(idx, &ev);
            return 0;
        case UI_WM_MOUSEMOVE:
            ev.type = 2;
            mouse_to_fb(idx, lp, &ev.mouse_x, &ev.mouse_y);
            enqueue_event(idx, &ev);
            return 0;
        case UI_WM_LBUTTONDOWN:
            ev.type = 3;
            ev.key_code = 1;
            mouse_to_fb(idx, lp, &ev.mouse_x, &ev.mouse_y);
            enqueue_event(idx, &ev);
            return 0;
        case UI_WM_LBUTTONUP:
            ev.type = 4;
            ev.key_code = 1;
            mouse_to_fb(idx, lp, &ev.mouse_x, &ev.mouse_y);
            enqueue_event(idx, &ev);
            return 0;
        case UI_WM_RBUTTONDOWN:
            ev.type = 3;
            ev.key_code = 2;
            mouse_to_fb(idx, lp, &ev.mouse_x, &ev.mouse_y);
            enqueue_event(idx, &ev);
            return 0;
        case UI_WM_RBUTTONUP:
            ev.type = 4;
            ev.key_code = 2;
            mouse_to_fb(idx, lp, &ev.mouse_x, &ev.mouse_y);
            enqueue_event(idx, &ev);
            return 0;
        case UI_WM_MOUSEWHEEL:
            ev.type = 5;
            ev.wheel_delta = (int32_t)((int16_t)((uint32_t)wp >> 16));
            enqueue_event(idx, &ev);
            return 0;
        case UI_WM_SIZE: {
            ev.type = 7;
            ev.new_w = (uint32_t)((uint16_t)((uint32_t)lp & 0xFFFF));
            ev.new_h = (uint32_t)((uint16_t)(((uint32_t)lp >> 16) & 0xFFFF));
            g_wins[idx].win_w = (int)ev.new_w;
            g_wins[idx].win_h = (int)ev.new_h;
            enqueue_event(idx, &ev);
            return 0;
        }
        case UI_WM_CLOSE:
            ev.type = 6;
            enqueue_event(idx, &ev);
            g_wins[idx].closed = 1;
            DestroyWindow(hwnd);
            return 0;
        case UI_WM_DESTROY:
            return 0;
        case UI_WM_PAINT: {
            AUIWindow* w = &g_wins[idx];
            UI_PAINTSTRUCT ps;
            atl_memset(&ps, 0, sizeof(ps));
            UI_HDC dc = BeginPaint(hwnd, &ps);
            if (dc) {
                struct { int l, t, r, b; } rect = {0, 0, 0, 0};
                GetClientRect(hwnd, &rect);
                if (w->mem_dc) {
                    BitBlt(dc, 0, 0, rect.r - rect.l, rect.b - rect.t, w->mem_dc, 0, 0, UI_SRCCOPY);
                }
                EndPaint(hwnd, &ps);
            }
            return 0;
        }
        default:
            return DefWindowProcA(hwnd, msg, wp, lp);
    }
}

AtlObj* atl_gfx_win_create(AtlObj* fb_w, AtlObj* fb_h, AtlObj* title) {
    const char* t = title ? atl_to_cstr(title) : "AUI";
    int FW = fb_w ? (int)ui_to_int(fb_w) : 800;
    int FH = fb_h ? (int)ui_to_int(fb_h) : 600;
    int WW = FW;
    int WH = FH;
    if (FW <= 0 || FH <= 0) return atl_int(0);

    if (!g_ui_class_registered) {
        UI_WNDCLASSEXA wc;
        atl_memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = atl_gfx_wndproc;
        wc.hbrBackground = (UI_HBRUSH)(5 + 1);
        wc.lpszClassName = "AtlanageAUI";
        RegisterClassExA(&wc);
        g_ui_class_registered = 1;
    }

    int idx = -1;
    for (int i = 0; i < AUI_MAX_WINDOWS; i++) {
        if (g_wins[i].hwnd == NULL) { idx = i; break; }
    }
    if (idx < 0) return atl_int(0);

    AUIWindow* w = &g_wins[idx];
    atl_memset(w, 0, sizeof(*w));
    w->fb_w = FW;
    w->fb_h = FH;
    w->win_w = WW;
    w->win_h = WH;

    UI_HWND hwnd;
    if (t) {
        unsigned short* wt = utf8_to_wstr(t);

        unsigned short cls_wide[] = {'A','t','l','a','n','a','g','e','A','U','I',0};
        hwnd = CreateWindowExW(0, cls_wide, wt,
            UI_WS_OVERLAPPEDWINDOW | UI_WS_VISIBLE,
            0x80000000  , 0x80000000, WW + 16, WH + 39,
            NULL, NULL, NULL, NULL);
        if (wt) atl_free(wt);
    } else {
        hwnd = CreateWindowExA(0, "AtlanageAUI", t,
            UI_WS_OVERLAPPEDWINDOW | UI_WS_VISIBLE,
            0x80000000  , 0x80000000, WW + 16, WH + 39,
            NULL, NULL, NULL, NULL);
    }
    if (!hwnd) return atl_int(0);
    w->hwnd = hwnd;

    struct { int l, t, r, b; } rect = {0, 0, 0, 0};
    GetClientRect(hwnd, &rect);
    w->win_w = rect.r - rect.l;
    w->win_h = rect.b - rect.t;

    w->mem_dc = CreateCompatibleDC(NULL);
    if (!w->mem_dc) { DestroyWindow(hwnd); w->hwnd = NULL; return atl_int(0); }

    UI_BITMAPINFO bi;
    atl_memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(UI_BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = FW;
    bi.bmiHeader.biHeight = -FH;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = UI_BI_BITFIELDS;
    bi.bmiColors[0] = 0x00FF0000;
    bi.bmiColors[1] = 0x0000FF00;
    bi.bmiColors[2] = 0x000000FF;

    void* bits = NULL;
    w->dib = CreateDIBSection(w->mem_dc, &bi, UI_DIB_RGB_COLORS, &bits, NULL, 0);
    if (!w->dib || !bits) {
        DeleteDC(w->mem_dc); w->mem_dc = NULL;
        DestroyWindow(hwnd); w->hwnd = NULL;
        return atl_int(0);
    }
    w->pixels = (uint32_t*)bits;
    atl_memset(w->pixels, 0, FW * FH * 4);
    SelectObject(w->mem_dc, w->dib);

    return atl_int(1000 + idx);
}

AtlObj* atl_gfx_win_close(AtlObj* id_obj) {
    if (!id_obj) return atl_null();

    if (id_obj->tag == ATL_STRING) {
        int idx = win_idx_by_title(id_obj->as.s);
        if (idx < 0) return atl_null();
        AUIWindow* w = &g_wins[idx];
        if (w->dib) { DeleteObject(w->dib); w->dib = NULL; }
        if (w->mem_dc) { DeleteDC(w->mem_dc); w->mem_dc = NULL; }
        if (!w->closed) DestroyWindow(w->hwnd);
        w->hwnd = NULL;
        w->pixels = NULL;
        return atl_null();
    }
    long long id = ui_to_int(id_obj);
    if (id == 0) {
        for (int i = 0; i < AUI_MAX_WINDOWS; i++) {
            if (g_wins[i].hwnd) {
                if (g_wins[i].dib) { DeleteObject(g_wins[i].dib); g_wins[i].dib = NULL; }
                if (g_wins[i].mem_dc) { DeleteDC(g_wins[i].mem_dc); g_wins[i].mem_dc = NULL; }
                if (!g_wins[i].closed) DestroyWindow(g_wins[i].hwnd);
                g_wins[i].hwnd = NULL;
                g_wins[i].pixels = NULL;
            }
        }
        return atl_null();
    }
    int idx = (int)(id - 1000);
    if (idx < 0 || idx >= AUI_MAX_WINDOWS || !g_wins[idx].hwnd) return atl_null();
    if (g_wins[idx].dib) { DeleteObject(g_wins[idx].dib); g_wins[idx].dib = NULL; }
    if (g_wins[idx].mem_dc) { DeleteDC(g_wins[idx].mem_dc); g_wins[idx].mem_dc = NULL; }
    if (!g_wins[idx].closed) DestroyWindow(g_wins[idx].hwnd);
    g_wins[idx].hwnd = NULL;
    g_wins[idx].pixels = NULL;
    return atl_null();
}

AtlObj* atl_gfx_present(AtlObj* id_obj) {
    int idx = get_target_idx(id_obj);
    if (idx < 0 || !g_wins[idx].hwnd) return atl_null();

    atl_gfx_button_render(atl_int(idx + 1000));
    InvalidateRect(g_wins[idx].hwnd, NULL, 0);
    UpdateWindow(g_wins[idx].hwnd);
    return atl_null();
}

AtlObj* atl_gfx_poll(AtlObj* id_obj, AtlObj* buf_obj, AtlObj* block_obj) {
    if (!id_obj || !buf_obj) return atl_int(0);
    long long id = ui_to_int(id_obj);
    int idx = (int)(id - 1000);
    if (idx < 0 || idx >= AUI_MAX_WINDOWS || !g_wins[idx].hwnd) return atl_int(-1);
    AUIWindow* w = &g_wins[idx];
    if (w->closed) return atl_int(-1);
    int block = block_obj ? (int)ui_to_int(block_obj) : 0;
    long long buf_addr = ui_to_int(buf_obj);
    if (buf_addr == 0) return atl_int(0);
    UI_MSG msg;
    if (block) {
        int r = GetMessageA(&msg, NULL, 0, 0);
        if (r <= 0) return atl_int(-1);
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    } else {
        while (PeekMessageA(&msg, NULL, 0, 0, 1  )) {
            if (msg.message == UI_WM_QUIT) return atl_int(-1);
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
            if (w->closed) return atl_int(-1);
        }
    }

    AUIEvent ev;
    if (dequeue_event(idx, &ev)) {
        unsigned char* buf = (unsigned char*)(intptr_t)buf_addr;
        for (size_t i = 0; i < sizeof(AUIEvent) && i < 32; i++) {
            buf[i] = ((unsigned char*)&ev)[i];
        }
        return atl_int(1);
    }
    return atl_int(0);
}

AtlObj* atl_gfx_fb_pixels(AtlObj* id_obj) {
    if (!id_obj) return atl_int(0);
    long long id = ui_to_int(id_obj);
    int idx = (int)(id - 1000);
    if (idx < 0 || idx >= AUI_MAX_WINDOWS || !g_wins[idx].hwnd) return atl_int(0);
    return atl_int((long long)(intptr_t)g_wins[idx].pixels);
}

AtlObj* atl_gfx_fb_size(AtlObj* id_obj) {
    if (!id_obj) return atl_int(0);
    long long id = ui_to_int(id_obj);
    int idx = (int)(id - 1000);
    if (idx < 0 || idx >= AUI_MAX_WINDOWS || !g_wins[idx].hwnd) return atl_int(0);
    return atl_int(((long long)g_wins[idx].fb_w << 16) | (g_wins[idx].fb_h & 0xFFFF));
}

AtlObj* atl_gfx_clear(AtlObj* id_obj, AtlObj* color_obj) {
    if (!color_obj) return atl_null();
    int idx = get_target_idx(id_obj);
    if (idx < 0 || !g_wins[idx].hwnd) return atl_null();
    AUIWindow* w = &g_wins[idx];
    if (!w->pixels) return atl_null();
    uint32_t c = (uint32_t)ui_to_int(color_obj);
    uint32_t bgr = c & 0x00FFFFFF;
    for (int i = 0; i < w->fb_w * w->fb_h; i++) w->pixels[i] = bgr;
    return atl_null();
}

AtlObj* atl_gfx_draw_rect(AtlObj* id_obj, AtlObj* cx_o, AtlObj* cy_o, AtlObj* rw_o, AtlObj* rh_o, AtlObj* color_obj, AtlObj* filled_o) {
    int filled = filled_o ? (int)ui_to_int(filled_o) : 1;
    if (!filled) {

        long long cx = ui_to_int(cx_o), cy = ui_to_int(cy_o);
        long long rw = ui_to_int(rw_o), rh = ui_to_int(rh_o);

        atl_gfx_draw_line(id_obj, cx_o, atl_int(cy + rh), atl_int(cx + rw), atl_int(cy + rh), color_obj, atl_int(0));

        atl_gfx_draw_line(id_obj, cx_o, atl_int(cy - rh), atl_int(cx + rw), atl_int(cy - rh), color_obj, atl_int(0));

        atl_gfx_draw_line(id_obj, atl_int(cx - rw), cy_o, atl_int(cx - rw), atl_int(cy + rh), color_obj, atl_int(0));

        atl_gfx_draw_line(id_obj, atl_int(cx + rw), cy_o, atl_int(cx + rw), atl_int(cy + rh), color_obj, atl_int(0));
        return atl_null();
    }

    if (!id_obj || !color_obj) return atl_null();
    long long id = ui_to_int(id_obj);
    int idx = (int)(id - 1000);
    if (idx < 0 || idx >= AUI_MAX_WINDOWS || !g_wins[idx].hwnd) return atl_null();
    AUIWindow* w = &g_wins[idx];
    if (!w->pixels) return atl_null();

    int cx = (int)ui_to_int(cx_o);
    int cy = (int)ui_to_int(cy_o);
    int rw = (int)ui_to_int(rw_o);
    int rh = (int)ui_to_int(rh_o);
    uint32_t bgr = (uint32_t)ui_to_int(color_obj) & 0x00FFFFFF;

    int sx = cx + w->fb_w / 2 - rw;
    int sy = w->fb_h / 2 - cy - rh;
    int ex = cx + w->fb_w / 2 + rw;
    int ey = w->fb_h / 2 - cy + rh;

    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    if (ex > w->fb_w) ex = w->fb_w;
    if (ey > w->fb_h) ey = w->fb_h;
    if (sx >= ex || sy >= ey) return atl_null();

    for (int y = sy; y < ey; y++) {
        uint32_t* row = w->pixels + y * w->fb_w + sx;
        for (int x = sx; x < ex; x++) *row++ = bgr;
    }
    return atl_null();
}

AtlObj* atl_gfx_draw_pixel(AtlObj* id_obj, AtlObj* x_o, AtlObj* y_o, AtlObj* size_o, AtlObj* color_obj, AtlObj* filled_o) {
    int idx = get_target_idx(id_obj);
    if (idx < 0) return atl_null();
    AUIWindow* w = &g_wins[idx];
    if (!w->pixels) return atl_null();

    int x = (int)ui_to_int(x_o) + w->fb_w / 2;
    int y = w->fb_h / 2 - (int)ui_to_int(y_o);
    int size = size_o ? (int)ui_to_int(size_o) : 1;
    uint32_t bgr = (uint32_t)ui_to_int(color_obj) & 0x00FFFFFF;
    int filled = filled_o ? (int)ui_to_int(filled_o) : 1;

    if (size <= 1) {
        if (x < 0 || x >= w->fb_w || y < 0 || y >= w->fb_h) return atl_null();
        w->pixels[y * w->fb_w + x] = bgr;
        return atl_null();
    }

    int half = size / 2;
    int sx = x - half, ex = x + half, sy = y - half, ey = y + half;
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    if (ex > w->fb_w) ex = w->fb_w;
    if (ey > w->fb_h) ey = w->fb_h;
    if (filled) {
        for (int py = sy; py < ey; py++)
            for (int px = sx; px < ex; px++)
                w->pixels[py * w->fb_w + px] = bgr;
    } else {

        for (int px = sx; px < ex; px++) {
            if (sy >= 0 && sy < w->fb_h) w->pixels[sy * w->fb_w + px] = bgr;
            if (ey - 1 >= 0 && ey - 1 < w->fb_h) w->pixels[(ey - 1) * w->fb_w + px] = bgr;
        }
        for (int py = sy; py < ey; py++) {
            if (sx >= 0 && sx < w->fb_w) w->pixels[py * w->fb_w + sx] = bgr;
            if (ex - 1 >= 0 && ex - 1 < w->fb_w) w->pixels[py * w->fb_w + ex - 1] = bgr;
        }
    }
    return atl_null();
}

AtlObj* atl_gfx_draw_line(AtlObj* id_obj, AtlObj* x1_o, AtlObj* y1_o, AtlObj* x2_o, AtlObj* y2_o, AtlObj* color_obj, AtlObj* filled_o) {
    (void)filled_o;
    int idx = get_target_idx(id_obj);
    if (idx < 0) return atl_null();
    AUIWindow* w = &g_wins[idx];
    if (!w->pixels) return atl_null();

    int x1 = (int)ui_to_int(x1_o) + w->fb_w / 2;
    int y1 = w->fb_h / 2 - (int)ui_to_int(y1_o);
    int x2 = (int)ui_to_int(x2_o) + w->fb_w / 2;
    int y2 = w->fb_h / 2 - (int)ui_to_int(y2_o);
    uint32_t bgr = (uint32_t)ui_to_int(color_obj) & 0x00FFFFFF;

    int dx = x2 - x1; if (dx < 0) dx = -dx;
    int dy = y2 - y1; if (dy < 0) dy = -dy;
    int sx = (x2 >= x1) ? 1 : -1;
    int sy = (y2 >= y1) ? 1 : -1;
    int err = dx - dy;

    while (1) {
        if (x1 >= 0 && x1 < w->fb_w && y1 >= 0 && y1 < w->fb_h) {
            w->pixels[y1 * w->fb_w + x1] = bgr;
        }
        if (x1 == x2 && y1 == y2) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x1 += sx; }
        if (e2 < dx)  { err += dx; y1 += sy; }
    }
    return atl_null();
}

#define CP_UTF8 65001
__declspec(dllimport) int WINAPI MultiByteToWideChar(uint32_t, uint32_t, const char*, int, unsigned short*, int);

static unsigned short* utf8_to_wstr(const char* s) {
    if (!s) return NULL;
    int slen = 0; while (s[slen]) slen++;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, s, slen, NULL, 0);
    if (wlen <= 0) return NULL;
    unsigned short* wbuf = (unsigned short*)atl_alloc((wlen + 1) * 2);
    if (!wbuf) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, slen, wbuf, wlen);
    wbuf[wlen] = 0;
    return wbuf;
}

__declspec(dllimport) int       WINAPI SetBkMode(UI_HDC, int);
__declspec(dllimport) UI_UINT   WINAPI SetTextColor(UI_HDC, UI_UINT);
__declspec(dllimport) void*      WINAPI CreateFontW(int, int, int, int, int, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, const unsigned short*);
__declspec(dllimport) UI_BOOL   WINAPI DeleteObject(UI_HGDIOBJ);
__declspec(dllimport) int       WINAPI GetTextExtentPoint32W(UI_HDC, const unsigned short*, int, void*);
__declspec(dllimport) int       WINAPI TextOutW(UI_HDC, int, int, const unsigned short*, int);
__declspec(dllimport) UI_BOOL   WINAPI SetWindowTextW(UI_HWND, const unsigned short*);
__declspec(dllimport) UI_HWND   WINAPI CreateWindowExW(uint32_t, const unsigned short*, const unsigned short*, uint32_t, int, int, int, int, UI_HWND, UI_HMENU, UI_HINSTANCE, void*);

__declspec(dllimport) void*      WINAPI CreateFileA(const char*, uint32_t, uint32_t, void*, uint32_t, uint32_t, void*);
__declspec(dllimport) UI_BOOL   WINAPI ReadFile(void*, void*, uint32_t, uint32_t*, void*);
__declspec(dllimport) UI_BOOL   WINAPI CloseHandle(void*);

#define UI_TRANSPARENT 1
#define UI_FW_NORMAL   400
#define UI_DEFAULT_CHARSET 1
#define UI_OUT_DEFAULT_PRECIS 0
#define UI_CLIP_DEFAULT_PRECIS 0
#define UI_DEFAULT_QUALITY 0
#define UI_FF_DONTCARE 0
#define UI_GENERIC_READ 0x80000000
#define UI_OPEN_EXISTING 3
#define UI_FILE_ATTRIBUTE_NORMAL 0x80
#define UI_INVALID_HANDLE_VALUE (void*)(intptr_t)-1

AtlObj* atl_gfx_draw_text(AtlObj* id_obj, AtlObj* x_o, AtlObj* y_o, AtlObj* text, AtlObj* size_o, AtlObj* color_obj) {
    if (!id_obj || !text) return atl_null();
    int idx = get_target_idx(id_obj);
    if (idx < 0 || idx >= AUI_MAX_WINDOWS || !g_wins[idx].hwnd) return atl_null();
    AUIWindow* w = &g_wins[idx];
    if (!w->pixels || !w->mem_dc) return atl_null();

    int x = (int)ui_to_int(x_o) + w->fb_w / 2;
    int y = w->fb_h / 2 - (int)ui_to_int(y_o) - (int)ui_to_int(size_o);
    int fs = size_o ? (int)ui_to_int(size_o) : 16;
    uint32_t rgb = color_obj ? (uint32_t)ui_to_int(color_obj) : 0xFFFFFF;

    const char* s = atl_to_cstr(text);

    unsigned short face_wide[] = {0x5FAE, 0x8F6F, 0x96C5, 0x9ED1, 0};
    void* hfont = CreateFontW(
        fs > 0 ? -fs : -16,
        0, 0, 0, UI_FW_NORMAL, 0, 0, 0,
        UI_DEFAULT_CHARSET, UI_OUT_DEFAULT_PRECIS, UI_CLIP_DEFAULT_PRECIS,
        UI_DEFAULT_QUALITY, UI_FF_DONTCARE,
        face_wide);
    void* oldFont = NULL;
    if (hfont) oldFont = SelectObject(w->mem_dc, hfont);
    SetBkMode(w->mem_dc, UI_TRANSPARENT);
    SetTextColor(w->mem_dc, rgb & 0xFFFFFF);
    unsigned short* ws = utf8_to_wstr(s);
    if (ws) {
        int wlen = 0; while (ws[wlen]) wlen++;
        TextOutW(w->mem_dc, x, y, ws, wlen);
        atl_free(ws);
    }
    if (hfont) { SelectObject(w->mem_dc, oldFont); DeleteObject(hfont); }
    return atl_null();
}

AtlObj* atl_gfx_text_size(AtlObj* id_obj, AtlObj* text, AtlObj* size_o, AtlObj* w_addr, AtlObj* h_addr) {
    if (!id_obj || !text || !w_addr || !h_addr) return atl_null();
    int idx = get_target_idx(id_obj);
    if (idx < 0 || idx >= AUI_MAX_WINDOWS || !g_wins[idx].hwnd) return atl_null();
    AUIWindow* w = &g_wins[idx];
    if (!w->mem_dc) return atl_null();

    int fs = size_o ? (int)ui_to_int(size_o) : 16;
    unsigned short face_wide[] = {0x5FAE, 0x8F6F, 0x96C5, 0x9ED1, 0};
    void* hfont = CreateFontW(fs, 0, 0, 0, UI_FW_NORMAL, 0, 0, 0,
        UI_DEFAULT_CHARSET, UI_OUT_DEFAULT_PRECIS, UI_CLIP_DEFAULT_PRECIS,
        UI_DEFAULT_QUALITY, UI_FF_DONTCARE, face_wide);
    void* oldFont = NULL;
    if (hfont) oldFont = SelectObject(w->mem_dc, hfont);

    struct { int cx; int cy; } sz = {0, 0};
    const char* s = atl_to_cstr(text);
    unsigned short* ws = utf8_to_wstr(s);
    if (ws) {
        int wlen = 0; while (ws[wlen]) wlen++;
        GetTextExtentPoint32W(w->mem_dc, ws, wlen, &sz);
        atl_free(ws);
    }
    if (hfont) { SelectObject(w->mem_dc, oldFont); DeleteObject(hfont); }

    long long* pw = (long long*)(intptr_t)ui_to_int(w_addr);
    long long* ph = (long long*)(intptr_t)ui_to_int(h_addr);
    if (pw) *pw = sz.cx;
    if (ph) *ph = sz.cy;
    return atl_null();
}

AtlObj* atl_gfx_load_bmp(AtlObj* path_obj, AtlObj* out_w_addr, AtlObj* out_h_addr) {
    if (!path_obj || !out_w_addr || !out_h_addr) return atl_int(0);
    const char* path = atl_to_cstr(path_obj);

    void* hfile = CreateFileA(path, UI_GENERIC_READ, 1, NULL, UI_OPEN_EXISTING, UI_FILE_ATTRIBUTE_NORMAL, NULL);
    if (hfile == UI_INVALID_HANDLE_VALUE) return atl_int(0);

    unsigned char hdr[54];
    uint32_t got = 0;
    if (!ReadFile(hfile, hdr, 54, &got, NULL) || got != 54) {
        CloseHandle(hfile); return atl_int(0);
    }

    if (hdr[0] != 'B' || hdr[1] != 'M') { CloseHandle(hfile); return atl_int(0); }
    uint32_t biSize = *(uint32_t*)(hdr + 14);
    int32_t  biWidth = *(int32_t*)(hdr + 18);
    int32_t  biHeight = *(int32_t*)(hdr + 22);
    uint16_t biBitCount = *(uint16_t*)(hdr + 28);
    uint32_t biCompression = *(uint32_t*)(hdr + 30);
    uint32_t biSizeImage = *(uint32_t*)(hdr + 34);

    if (biWidth <= 0 || biHeight == 0 || biCompression != 0) {
        CloseHandle(hfile); return atl_int(0);
    }
    if (biBitCount != 24 && biBitCount != 32) {
        CloseHandle(hfile); return atl_int(0);
    }

    int fw = biWidth;
    int fh = biHeight > 0 ? biHeight : -biHeight;
    int top_down = (biHeight < 0);

    uint32_t data_offset = *(uint32_t*)(hdr + 10);
    if (data_offset > 54) {

        unsigned char skip[1024];
        uint32_t to_skip = data_offset - 54;
        while (to_skip > 0) {
            uint32_t this_skip = to_skip > 1024 ? 1024 : to_skip;
            if (!ReadFile(hfile, skip, this_skip, &got, NULL)) { CloseHandle(hfile); return atl_int(0); }
            to_skip -= this_skip;
        }
    }

    int row_bytes_src = ((biBitCount * fw + 31) / 32) * 4;
    int pixel_count = fw * fh;

    uint32_t* out = (uint32_t*)atl_alloc(pixel_count * 4);
    if (!out) { CloseHandle(hfile); return atl_int(0); }

    unsigned char* row_buf = (unsigned char*)atl_alloc(row_bytes_src);
    if (!row_buf) { atl_free(out); CloseHandle(hfile); return atl_int(0); }

    for (int y = 0; y < fh; y++) {
        if (!ReadFile(hfile, row_buf, row_bytes_src, &got, NULL) || got != (uint32_t)row_bytes_src) {
            atl_free(row_buf); atl_free(out); CloseHandle(hfile); return atl_int(0);
        }

        int dst_y = top_down ? y : (fh - 1 - y);
        uint32_t* dst = out + dst_y * fw;
        for (int x = 0; x < fw; x++) {
            if (biBitCount == 24) {
                unsigned char b = row_buf[x * 3 + 0];
                unsigned char g = row_buf[x * 3 + 1];
                unsigned char r = row_buf[x * 3 + 2];
                dst[x] = (0u << 24) | (r << 16) | (g << 8) | b;
            } else {
                unsigned char b = row_buf[x * 4 + 0];
                unsigned char g = row_buf[x * 4 + 1];
                unsigned char r = row_buf[x * 4 + 2];
                dst[x] = (0u << 24) | (r << 16) | (g << 8) | b;
            }
        }
    }
    atl_free(row_buf);
    CloseHandle(hfile);

    long long* pw = (long long*)(intptr_t)ui_to_int(out_w_addr);
    long long* ph = (long long*)(intptr_t)ui_to_int(out_h_addr);
    if (pw) *pw = fw;
    if (ph) *ph = fh;
    return atl_int((long long)(intptr_t)out);
}

AtlObj* atl_gfx_draw_bmp(AtlObj* id_obj, AtlObj* dx_o, AtlObj* dy_o, AtlObj* pix_o, AtlObj* w_o, AtlObj* h_o) {
    if (!id_obj || !pix_o) return atl_null();
    long long id = ui_to_int(id_obj);
    int idx = (int)(id - 1000);
    if (idx < 0 || idx >= AUI_MAX_WINDOWS || !g_wins[idx].hwnd) return atl_null();
    AUIWindow* w = &g_wins[idx];
    if (!w->pixels) return atl_null();

    int dst_x = (int)ui_to_int(dx_o) + w->fb_w / 2;
    int dst_y = w->fb_h / 2 - (int)ui_to_int(dy_o) - (int)ui_to_int(h_o);
    int src_w = (int)ui_to_int(w_o);
    int src_h = (int)ui_to_int(h_o);
    uint32_t* src = (uint32_t*)(intptr_t)ui_to_int(pix_o);
    if (!src || src_w <= 0 || src_h <= 0) return atl_null();

    for (int y = 0; y < src_h; y++) {
        int dy = dst_y + y;
        if (dy < 0 || dy >= w->fb_h) continue;
        for (int x = 0; x < src_w; x++) {
            int dx = dst_x + x;
            if (dx < 0 || dx >= w->fb_w) continue;
            w->pixels[dy * w->fb_w + dx] = src[y * src_w + x] & 0x00FFFFFF;
        }
    }
    return atl_null();
}

AtlObj* atl_gfx_begin_frame(AtlObj* id_obj) {

    return atl_null();
}

__declspec(dllimport) long long WINAPI GetTickCount64(void);
AtlObj* atl_gfx_end_frame(AtlObj* id_obj) {
    int idx = get_target_idx(id_obj);
    if (idx < 0 || !g_wins[idx].hwnd) return atl_null();
    AUIWindow* w = &g_wins[idx];

    InvalidateRect(w->hwnd, NULL, 0);
    UpdateWindow(w->hwnd);

    if (w->fps_target > 0) {
        long long now = (long long)GetTickCount64();
        long long frame_ms = 1000 / w->fps_target;
        long long elapsed = now - w->last_frame_ms;
        if (elapsed < frame_ms) {

            unsigned int wait = (unsigned int)(frame_ms - elapsed);
            atl_sleep_ms(wait);
        }
        w->last_frame_ms = now;
    } else {
        w->last_frame_ms = (long long)GetTickCount64();
    }
    return atl_null();
}

AtlObj* atl_gfx_win_vsync(AtlObj* id_obj, AtlObj* flag_o) {
    if (!id_obj) return atl_null();
    int idx = -1;
    if (id_obj->tag == ATL_STRING) {
        idx = win_idx_by_title(id_obj->as.s);
        if (idx < 0) return atl_null();
    } else {
        long long id = ui_to_int(id_obj);
        idx = (int)(id - 1000);
    }
    if (idx < 0 || idx >= AUI_MAX_WINDOWS || !g_wins[idx].hwnd) return atl_null();
    g_wins[idx].vsync = flag_o ? (int)ui_to_int(flag_o) : 0;
    return atl_int(g_wins[idx].vsync);
}

AtlObj* atl_gfx_win_fps(AtlObj* id_obj, AtlObj* fps_o) {
    if (!id_obj) return atl_null();
    int idx = -1;
    if (id_obj->tag == ATL_STRING) {
        idx = win_idx_by_title(id_obj->as.s);
        if (idx < 0) return atl_null();
    } else {
        long long id = ui_to_int(id_obj);
        idx = (int)(id - 1000);
    }
    if (idx < 0 || idx >= AUI_MAX_WINDOWS || !g_wins[idx].hwnd) return atl_null();
    int f = fps_o ? (int)ui_to_int(fps_o) : 60;
    if (f < 0) f = 0;
    g_wins[idx].fps_target = f;
    return atl_int(f);
}

#define UI_PM_REMOVE 1
#define UI_WM_QUIT 0x0012
void atl_gfx_pump(void) {
    void* msg_buf[6] = {0};
    while (PeekMessageA((UI_MSG*)msg_buf, NULL, 0, 0, UI_PM_REMOVE)) {
        TranslateMessage((const UI_MSG*)msg_buf);
        DispatchMessageA((const UI_MSG*)msg_buf);
    }

    for (int i = 0; i < AUI_MAX_WINDOWS; i++) {
        if (!g_wins[i].hwnd) continue;
        atl_gfx_button_handle(atl_int(i + 1000));
    }
}

__declspec(dllimport) short WINAPI GetAsyncKeyState(int vKey);
int atl_gfx_key_pressed(int vk) {
    short st = GetAsyncKeyState(vk);

    return (st & 0x8000) ? 1 : 0;
}

AtlObj* atl_gfx_draw_polygon(AtlObj* id_obj, AtlObj* coords_o, AtlObj* color_obj, AtlObj* filled_o) {
    int idx = get_target_idx(id_obj);
    if (idx < 0) return atl_null();
    AUIWindow* w = &g_wins[idx];
    if (!w->pixels || !coords_o || coords_o->tag != ATL_LIST) return atl_null();
    AtlListData* L = coords_o->as.list;
    int n = (int)L->len;
    if (n < 6) return atl_null();
    uint32_t bgr = (uint32_t)ui_to_int(color_obj) & 0x00FFFFFF;
    int filled = filled_o ? (int)ui_to_int(filled_o) : 0;
    int fw = w->fb_w, fh = w->fb_h;
    int max_pts = n / 2;
    if (max_pts > 32) max_pts = 32;
    int xs[32], ys[32];
    for (int i = 0; i < max_pts; i++) {
        xs[i] = (int)ui_to_int(L->items[i * 2]) + fw / 2;
        ys[i] = fh / 2 - (int)ui_to_int(L->items[i * 2 + 1]);
    }
    if (!filled) {

        for (int i = 0; i < max_pts; i++) {
            int j = (i + 1) % max_pts;
            atl_gfx_draw_line(id_obj,
                atl_int((long long)(xs[i] - fw / 2)), atl_int((long long)(fh / 2 - ys[i])),
                atl_int((long long)(xs[j] - fw / 2)), atl_int((long long)(fh / 2 - ys[j])),
                color_obj, atl_int(0));
        }
        return atl_null();
    }

    for (int i = 1; i < max_pts - 1; i++) {
        atl_gfx_draw_triangle(id_obj,
            atl_int((long long)(xs[0] - fw / 2)), atl_int((long long)(fh / 2 - ys[0])),
            atl_int((long long)(xs[i] - fw / 2)), atl_int((long long)(fh / 2 - ys[i])),
            atl_int((long long)(xs[i + 1] - fw / 2)), atl_int((long long)(fh / 2 - ys[i + 1])),
            color_obj, atl_int(1));
    }
    return atl_null();
}

__declspec(dllimport) UI_BOOL   WINAPI MoveWindow(UI_HWND, int, int, int, int, UI_BOOL);
__declspec(dllimport) int       WINAPI GetSystemMetrics(int);
#define UI_SM_CXSCREEN 0
#define UI_SM_CYSCREEN 1
#define UI_SWP_NOZORDER 0x0004

static struct { int valid; int x, y, w, h; long long style; } g_fs_save[AUI_MAX_WINDOWS];

AtlObj* atl_gfx_win_title(AtlObj* id_obj, AtlObj* title) {
    if (!id_obj || !title) return atl_null();
    int idx = -1;
    if (id_obj->tag == ATL_STRING) {
        idx = win_idx_by_title(id_obj->as.s);
        if (idx < 0) return atl_null();
    } else {
        long long id = ui_to_int(id_obj);
        idx = (int)(id - 1000);
    }
    if (idx < 0 || idx >= AUI_MAX_WINDOWS || !g_wins[idx].hwnd) return atl_null();
    unsigned short* wt = utf8_to_wstr(atl_to_cstr(title));
    if (wt) {
        SetWindowTextW(g_wins[idx].hwnd, wt);
        atl_free(wt);
    }
    return atl_null();
}

AtlObj* atl_gfx_win_size(AtlObj* id_obj, AtlObj* w_o, AtlObj* h_o) {
    if (!id_obj) return atl_int(0);
    long long id = ui_to_int(id_obj);
    int idx = (int)(id - 1000);
    if (idx < 0 || idx >= AUI_MAX_WINDOWS || !g_wins[idx].hwnd) return atl_int(0);
    AUIWindow* w = &g_wins[idx];
    if (w_o && h_o) {

        int nw = (int)ui_to_int(w_o);
        int nh = (int)ui_to_int(h_o);
        if (nw > 0 && nh > 0) {
            MoveWindow(w->hwnd, 0, 0, nw + 16, nh + 39, 1);
            w->win_w = nw;
            w->win_h = nh;
            return atl_null();
        }
    }

    return atl_int(((long long)w->win_w << 16) | (w->win_h & 0xFFFF));
}

AtlObj* atl_gfx_win_fullscreen(AtlObj* id_obj, AtlObj* flag_o) {
    if (!id_obj) return atl_null();
    int idx = -1;
    if (id_obj->tag == ATL_STRING) {
        idx = win_idx_by_title(id_obj->as.s);
        if (idx < 0) return atl_null();
    } else {
        long long id = ui_to_int(id_obj);
        idx = (int)(id - 1000);
    }
    if (idx < 0 || idx >= AUI_MAX_WINDOWS || !g_wins[idx].hwnd) return atl_null();
    AUIWindow* w = &g_wins[idx];
    int flag = flag_o ? (int)ui_to_int(flag_o) : 1;
    if (flag) {
        if (g_fs_save[idx].valid) return atl_null();
        struct { int l, t, r, b; } rect = {0, 0, 0, 0};
        GetClientRect(w->hwnd, &rect);
        g_fs_save[idx].w = rect.r - rect.l;
        g_fs_save[idx].h = rect.b - rect.t;
        g_fs_save[idx].x = 0; g_fs_save[idx].y = 0;
        g_fs_save[idx].valid = 1;
        int sw = GetSystemMetrics(UI_SM_CXSCREEN);
        int sh = GetSystemMetrics(UI_SM_CYSCREEN);

        MoveWindow(w->hwnd, 0, 0, sw, sh, 1);
        w->win_w = sw;
        w->win_h = sh;
    } else {
        if (!g_fs_save[idx].valid) return atl_null();
        MoveWindow(w->hwnd, g_fs_save[idx].x, g_fs_save[idx].y,
                   g_fs_save[idx].w + 16, g_fs_save[idx].h + 39, 1);
        w->win_w = g_fs_save[idx].w;
        w->win_h = g_fs_save[idx].h;
        g_fs_save[idx].valid = 0;
    }
    return atl_null();
}

AtlObj* atl_gfx_win_query(AtlObj* id_obj) {
    if (!id_obj) return atl_int(0);
    if (id_obj->tag == ATL_STRING) {
        int count = 0;
        unsigned short* wt = utf8_to_wstr(id_obj->as.s);
        if (wt) {
            for (int i = 0; i < AUI_MAX_WINDOWS; i++) {
                if (!g_wins[i].hwnd || g_wins[i].closed) continue;
                unsigned short buf[512];
                if (GetWindowTextW(g_wins[i].hwnd, buf, 511) > 0) {
                    int eq = 1;
                    for (int k = 0; ; k++) {
                        if (buf[k] != wt[k]) { eq = 0; break; }
                        if (buf[k] == 0) break;
                    }
                    if (eq) count++;
                }
            }
            atl_free(wt);
        }
        return atl_int(count);
    }
    long long id = ui_to_int(id_obj);

    if (id > 10000) {
        int count = 0;
        for (int i = 0; i < AUI_MAX_WINDOWS; i++) {
            if (g_wins[i].hwnd && !g_wins[i].closed) count++;
        }
        return atl_int(count);
    }
    int idx = (int)(id - 1000);
    if (idx < 0 || idx >= AUI_MAX_WINDOWS) return atl_int(0);
    if (!g_wins[idx].hwnd) return atl_int(0);
    return atl_int(g_wins[idx].closed ? 0 : 1);
}

AtlObj* atl_gfx_set_current(AtlObj* id_obj) {
    long long old = (g_current_window >= 0) ? (1000 + g_current_window) : 0;
    if (!id_obj) {
        g_current_window = -1;
        return atl_int(old);
    }
    long long id = ui_to_int(id_obj);
    if (id == 0) {
        g_current_window = -1;
    } else {
        int idx = (int)(id - 1000);
        if (idx >= 0 && idx < AUI_MAX_WINDOWS && g_wins[idx].hwnd) {
            g_current_window = idx;
        }
    }
    return atl_int(old);
}

static int get_target_idx(AtlObj* id_obj) {
    if (id_obj) {
        long long id = ui_to_int(id_obj);
        if (id != 0) {
            int idx = (int)(id - 1000);
            if (idx >= 0 && idx < AUI_MAX_WINDOWS && g_wins[idx].hwnd) return idx;
        }
    }
    return g_current_window;
}

AtlObj* atl_gfx_draw_circle(AtlObj* id_obj, AtlObj* cx_o, AtlObj* cy_o, AtlObj* r_o, AtlObj* color_obj, AtlObj* filled_o) {
    int idx = get_target_idx(id_obj);
    if (idx < 0) return atl_null();
    AUIWindow* w = &g_wins[idx];
    if (!w->pixels) return atl_null();

    int cx = (int)ui_to_int(cx_o) + w->fb_w / 2;
    int cy = w->fb_h / 2 - (int)ui_to_int(cy_o);
    int r = (int)ui_to_int(r_o);
    uint32_t bgr = (uint32_t)ui_to_int(color_obj) & 0x00FFFFFF;
    int filled = filled_o ? (int)ui_to_int(filled_o) : 0;

    if (r < 0) r = -r;
    if (r == 0) return atl_null();

    int x = 0, y = r;
    int d = 1 - r;

    #define SET_PIX(px, py) do { \
        if ((px) >= 0 && (px) < w->fb_w && (py) >= 0 && (py) < w->fb_h) \
            w->pixels[(py) * w->fb_w + (px)] = bgr; \
    } while (0)

    #define DRAW_CIRC_POINTS(cx, cy, x, y) do { \
        SET_PIX((cx)+(x), (cy)+(y)); \
        SET_PIX((cx)-(x), (cy)+(y)); \
        SET_PIX((cx)+(x), (cy)-(y)); \
        SET_PIX((cx)-(x), (cy)-(y)); \
        SET_PIX((cx)+(y), (cy)+(x)); \
        SET_PIX((cx)-(y), (cy)+(x)); \
        SET_PIX((cx)+(y), (cy)-(x)); \
        SET_PIX((cx)-(y), (cy)-(x)); \
    } while (0)

    while (x <= y) {
        if (filled) {

            for (int i = -x; i <= x; i++) {
                SET_PIX(cx + i, cy + y);
                SET_PIX(cx + i, cy - y);
            }
            for (int i = -y; i <= y; i++) {
                SET_PIX(cx + i, cy + x);
                SET_PIX(cx + i, cy - x);
            }
        } else {
            DRAW_CIRC_POINTS(cx, cy, x, y);
        }
        if (d < 0) {
            d += 2 * x + 3;
        } else {
            d += 2 * (x - y) + 5;
            y--;
        }
        x++;
    }
    #undef SET_PIX
    #undef DRAW_CIRC_POINTS
    return atl_null();
}

AtlObj* atl_gfx_draw_triangle(AtlObj* id_obj, AtlObj* x1_o, AtlObj* y1_o, AtlObj* x2_o, AtlObj* y2_o,
                              AtlObj* x3_o, AtlObj* y3_o, AtlObj* color_obj, AtlObj* filled_o) {
    int idx = get_target_idx(id_obj);
    if (idx < 0) return atl_null();
    AUIWindow* w = &g_wins[idx];
    if (!w->pixels) return atl_null();

    int fw = w->fb_w, fh = w->fb_h;
    int x1 = (int)ui_to_int(x1_o) + fw / 2;  int y1 = fh / 2 - (int)ui_to_int(y1_o);
    int x2 = (int)ui_to_int(x2_o) + fw / 2;  int y2 = fh / 2 - (int)ui_to_int(y2_o);
    int x3 = (int)ui_to_int(x3_o) + fw / 2;  int y3 = fh / 2 - (int)ui_to_int(y3_o);
    uint32_t bgr = (uint32_t)ui_to_int(color_obj) & 0x00FFFFFF;
    int filled = filled_o ? (int)ui_to_int(filled_o) : 0;

    if (!filled) {

        atl_gfx_draw_line(id_obj, x1_o, y1_o, x2_o, y2_o, color_obj, atl_int(0));
        atl_gfx_draw_line(id_obj, x2_o, y2_o, x3_o, y3_o, color_obj, atl_int(0));
        atl_gfx_draw_line(id_obj, x3_o, y3_o, x1_o, y1_o, color_obj, atl_int(0));
        return atl_null();
    }

    if (y1 > y2) { int t = x1; x1 = x2; x2 = t; t = y1; y1 = y2; y2 = t; }
    if (y2 > y3) { int t = x2; x2 = x3; x3 = t; t = y2; y2 = y3; y3 = t; }
    if (y1 > y2) { int t = x1; x1 = x2; x2 = t; t = y1; y1 = y2; y2 = t; }

    if (y1 == y3) return atl_null();

    #define SET_PIX(px, py) do { \
        if ((px) >= 0 && (px) < fw && (py) >= 0 && (py) < fh) \
            w->pixels[(py) * fw + (px)] = bgr; \
    } while (0)

    for (int y = y1; y <= y3; y++) {
        if (y < 0 || y >= fh) continue;

        long long xa = (long long)x1 + (long long)(x3 - x1) * (y - y1) / (y3 - y1);
        long long xb;
        if (y < y2) {

            if (y2 == y1) xb = x2;
            else xb = (long long)x1 + (long long)(x2 - x1) * (y - y1) / (y2 - y1);
        } else {

            if (y3 == y2) xb = x3;
            else xb = (long long)x2 + (long long)(x3 - x2) * (y - y2) / (y3 - y2);
        }
        if (xa > xb) { long long t = xa; xa = xb; xb = t; }
        for (long long x = xa; x <= xb; x++) {
            SET_PIX((int)x, y);
        }
    }
    #undef SET_PIX
    return atl_null();
}

typedef struct {
    int active;
    int id;
    int x, y, w, h;
    uint32_t color;
    char text[64];
    int state;
    void* handler;
} atl_button_t;

static atl_button_t atl_buttons[1000];
static int atl_button_count;
int atl_last_btn_id = -1;
static int atl_prev_mouse_down;

AtlObj* atl_gfx_button_reg(AtlObj* id_o, AtlObj* x_o, AtlObj* y_o, AtlObj* w_o, AtlObj* h_o, AtlObj* color_o, AtlObj* text_o) {
    if (!id_o) return atl_int(0);
    int id = (int)ui_to_int(id_o);
    if (id < 0 || id >= 1000) return atl_int(0);
    atl_button_t* btn = &atl_buttons[id];
    btn->active = 1;
    btn->id = id;
    btn->x = x_o ? (int)ui_to_int(x_o) : 0;
    btn->y = y_o ? (int)ui_to_int(y_o) : 0;
    btn->w = w_o ? (int)ui_to_int(w_o) : 0;
    btn->h = h_o ? (int)ui_to_int(h_o) : 0;
    btn->color = color_o ? (uint32_t)ui_to_int(color_o) : 0x0000FF;
    btn->state = 0;
    const char* txt = text_o ? atl_to_cstr(text_o) : "";
    size_t tlen = atl_strlen(txt);
    if (tlen > 63) tlen = 63;
    atl_memcpy(btn->text, txt, tlen);
    btn->text[tlen] = '\0';
    btn->handler = NULL;
    if (id >= atl_button_count) atl_button_count = id + 1;
    return atl_int(1);
}

AtlObj* atl_gfx_button_set_text(AtlObj* id_o, AtlObj* text_o) {
    if (!id_o) return atl_null();
    int id = (int)ui_to_int(id_o);
    if (id < 0 || id >= 1000) return atl_null();
    if (!atl_buttons[id].active) return atl_null();
    const char* txt = text_o ? atl_to_cstr(text_o) : "";
    size_t tlen = atl_strlen(txt);
    if (tlen > 63) tlen = 63;
    atl_memcpy(atl_buttons[id].text, txt, tlen);
    atl_buttons[id].text[tlen] = '\0';
    return atl_null();
}

AtlObj* atl_gfx_button_set_handler(AtlObj* id_o, void* fn) {
    if (!id_o) return atl_null();
    int id = (int)ui_to_int(id_o);
    if (id < 0 || id >= 1000) return atl_null();
    if (!atl_buttons[id].active) return atl_null();
    atl_buttons[id].handler = fn;
    return atl_null();
}

AtlObj* atl_gfx_button_render(AtlObj* id_obj) {
    int idx = get_target_idx(id_obj);
    if (idx < 0) return atl_null();
    AUIWindow* w = &g_wins[idx];
    if (!w->pixels || !w->hwnd) return atl_null();
    for (int i = 0; i < atl_button_count; i++) {
        atl_button_t* btn = &atl_buttons[i];
        if (!btn->active) continue;

        int bx = btn->x + w->fb_w / 2 - btn->w;
        int by = w->fb_h / 2 - btn->y - btn->h;
        int bw = btn->w * 2, bh = btn->h * 2;
        uint32_t col = btn->color & 0x00FFFFFF;
        for (int yy = 0; yy < bh; yy++) {
            int py = by + yy;
            if (py < 0 || py >= w->fb_h) continue;
            for (int xx = 0; xx < bw; xx++) {
                int px = bx + xx;
                if (px < 0 || px >= w->fb_w) continue;

                uint32_t c = (xx == 0 || yy == 0 || xx == bw - 1 || yy == bh - 1) ? 0xFFFFFF : col;
                w->pixels[py * w->fb_w + px] = c;
            }
        }

        if (btn->text[0]) {
            AtlObj* wid = atl_int(idx + 1000);
            atl_gfx_draw_text(wid, atl_int(btn->x), atl_int(btn->y + btn->h / 2),
                              atl_str(btn->text), atl_int(12), atl_int(0xFFFFFF));
        }
    }
    return atl_null();
}

AtlObj* atl_gfx_button_handle(AtlObj* win_id_o) {

    atl_gfx_button_check(win_id_o);
    if (atl_last_btn_id >= 0) {
        atl_button_t* btn = &atl_buttons[atl_last_btn_id];
        if (btn->active && btn->handler) {

            typedef void (*BtnFn)(void);
            BtnFn fn = (BtnFn)btn->handler;
            fn();
            btn->state = 1;
            atl_last_btn_id = -1;
            return atl_int(1);
        }
        atl_last_btn_id = -1;
    }
    return atl_int(0);
}

AtlObj* atl_gfx_button_check(AtlObj* win_id_o) {
    int idx = get_target_idx(win_id_o);
    if (idx < 0) return atl_int(-1);
    AUIWindow* w = &g_wins[idx];
    if (!w->hwnd) return atl_int(-1);

    int mx = 0, my = 0;
    int mouse_down = 0;

    AUIEvent ev;
    int has_mouse = 0;
    int ev_count = (w->q_tail - w->q_head + 256) % 256;
    for (int j = 0; j < ev_count; j++) {
        int pos = (w->q_head + j) % 256;
        AUIEvent* e = &w->queue[pos];
        if (e->type == 2) {
            mx = (int)e->mouse_x;
            my = (int)e->mouse_y;
            has_mouse = 1;
        } else if (e->type == 3) {
            mx = (int)e->mouse_x;
            my = (int)e->mouse_y;
            mouse_down = 1;
            has_mouse = 1;
        } else if (e->type == 4) {
            mx = (int)e->mouse_x;
            my = (int)e->mouse_y;
            mouse_down = 0;
            has_mouse = 1;
        }
    }

    if (!has_mouse) {

        return atl_int(-1);
    }

    int fb_mx = mx + w->fb_w / 2;
    int fb_my = w->fb_h / 2 - my;

    atl_last_btn_id = -1;

    for (int i = 0; i < atl_button_count; i++) {
        atl_button_t* btn = &atl_buttons[i];
        if (!btn->active) continue;

        int bx = btn->x + w->fb_w / 2 - btn->w;
        int by = w->fb_h / 2 - btn->y - btn->h;
        int bex = bx + btn->w * 2;
        int bey = by + btn->h * 2;

        int inside = (fb_mx >= bx && fb_mx < bex && fb_my >= by && fb_my < bey);

        if (inside) {
            if (mouse_down && !atl_prev_mouse_down) {

                btn->state = 2;
                atl_last_btn_id = i;
                atl_prev_mouse_down = mouse_down;
                return atl_int(i);
            } else if (mouse_down) {
                btn->state = 2;
            } else {
                btn->state = 1;
            }
        } else {
            btn->state = 0;
        }
    }

    atl_prev_mouse_down = mouse_down;
    return atl_int(atl_last_btn_id);
}
