#include "atl_lib.h"
#include "runtime.h"
#include "common.h"

#ifndef WINAPI
#define WINAPI __stdcall
#endif
typedef void*     VK_HWND;
typedef void*     VK_HINSTANCE;
typedef void*     VK_HMODULE;
typedef uint64_t  VK_WPARAM;
typedef int64_t   VK_LPARAM;
typedef int64_t   VK_LRESULT;
typedef uint32_t  VK_UINT;
typedef int32_t   VK_BOOL;
typedef uint32_t  VK_DWORD;

typedef VK_LRESULT (WINAPI *VK_WNDPROC)(VK_HWND, VK_UINT, VK_WPARAM, VK_LPARAM);

typedef struct {
    VK_UINT    cbSize;
    VK_UINT    style;
    VK_WNDPROC lpfnWndProc;
    int32_t    cbClsExtra;
    int32_t    cbWndExtra;
    VK_HINSTANCE hInstance;
    void*      hIcon;
    void*      hCursor;
    void*      hbrBackground;
    const char* lpszMenuName;
    const char* lpszClassName;
    void*      hIconSm;
} VK_WNDCLASSEXA;

typedef struct {
    VK_HWND   hwnd;
    VK_UINT   message;
    VK_WPARAM wParam;
    VK_LPARAM lParam;
    uint32_t  time;
    int32_t   pt_x, pt_y;
} VK_MSG;

#define VK_WS_OVERLAPPEDWINDOW 0x00CF0000
#define VK_WM_DESTROY          0x0002
#define VK_WM_CLOSE            0x0010
#define VK_WM_KEYDOWN          0x0100
#define VK_WM_KEYUP            0x0101
#define VK_WM_MOUSEMOVE        0x0200
#define VK_WM_LBUTTONDOWN      0x0201
#define VK_WM_LBUTTONUP        0x0202
#define VK_WM_RBUTTONDOWN      0x0203
#define VK_WM_RBUTTONUP        0x0204
#define VK_WM_MOUSEWHEEL       0x020A
#define VK_PM_REMOVE           0x0001
#define VK_SW_SHOW             5
#define VK_SW_HIDE             0

__declspec(dllimport) VK_HMODULE WINAPI LoadLibraryA(const char*);
__declspec(dllimport) void*     WINAPI GetProcAddress(VK_HMODULE, const char*);
__declspec(dllimport) VK_HMODULE WINAPI GetModuleHandleA(const char*);
__declspec(dllimport) uint16_t  WINAPI RegisterClassExA(const VK_WNDCLASSEXA*);
__declspec(dllimport) VK_HWND   WINAPI CreateWindowExA(uint32_t, const char*, const char*, uint32_t, int, int, int, int, VK_HWND, void*, VK_HINSTANCE, void*);
__declspec(dllimport) VK_LRESULT WINAPI DefWindowProcA(VK_HWND, VK_UINT, VK_WPARAM, VK_LPARAM);
__declspec(dllimport) VK_BOOL   WINAPI DestroyWindow(VK_HWND);
__declspec(dllimport) VK_BOOL   WINAPI ShowWindow(VK_HWND, int);
__declspec(dllimport) VK_BOOL   WINAPI PeekMessageA(VK_MSG*, VK_HWND, VK_UINT, VK_UINT, VK_UINT);
__declspec(dllimport) VK_BOOL   WINAPI TranslateMessage(const VK_MSG*);
__declspec(dllimport) VK_LRESULT WINAPI DispatchMessageA(const VK_MSG*);
__declspec(dllimport) void*     WINAPI LoadCursorA(VK_HINSTANCE, const char*);

typedef void* (WINAPI *PFN_vkGetInstanceProcAddr)(uint64_t, const char*);
typedef int32_t (WINAPI *PFN_vkEnumerateInstanceVersion)(uint32_t*);

static VK_HMODULE g_vk_dll = NULL;
static PFN_vkGetInstanceProcAddr p_vkGIPA = NULL;
static int g_vk_loaded = 0;

#define VK_MAKE_VERSION(major, minor, patch) (((major) << 22) | ((minor) << 12) | (patch))

typedef struct {
    uint32_t type;
    uint32_t key_code;
    uint32_t mouse_x;
    uint32_t mouse_y;
    int32_t  wheel_delta;
    uint32_t char_code;
    uint32_t new_w;
    uint32_t new_h;
} VKEvent;

#define VK_MAX_WINDOWS 8
typedef struct {
    VK_HWND  hwnd;
    int      closed;
    VKEvent  queue[256];
    int      q_head, q_tail;
} VKWindow;

static VKWindow g_vk_wins[VK_MAX_WINDOWS];
static int g_vk_class_registered = 0;

static long long vk_to_i64(AtlObj* v) {
    if (!v) return 0;
    switch (v->tag) {
        case ATL_INT:   return v->as.i;
        case ATL_FLOAT: return (long long)v->as.f;
        case ATL_BOOL:  return v->as.i ? 1 : 0;
        case ATL_STRING:return (long long)(intptr_t)v->as.s;
        case ATL_RAW:   return (long long)(intptr_t)v->as.raw->ptr;
        default:        return 0;
    }
}
static double vk_to_f64(AtlObj* v) {
    if (!v) return 0;
    switch (v->tag) {
        case ATL_INT:   return (double)v->as.i;
        case ATL_FLOAT: return v->as.f;
        case ATL_BOOL:  return v->as.i ? 1.0 : 0.0;
        default:        return 0;
    }
}

static long long vk_bridge12(const long long* blk) {
    long long ret;
    __asm__ __volatile__(
        "push %%rbx\n"
        "push %%rbp\n"
        "mov %%rcx, %%rbx\n"
        "mov %%rsp, %%rbp\n"
        "sub $96, %%rsp\n"
        "and $-16, %%rsp\n"
        "mov 200(%%rbx), %%rax\n mov %%rax, 32(%%rsp)\n"
        "mov 208(%%rbx), %%rax\n mov %%rax, 40(%%rsp)\n"
        "mov 216(%%rbx), %%rax\n mov %%rax, 48(%%rsp)\n"
        "mov 224(%%rbx), %%rax\n mov %%rax, 56(%%rsp)\n"
        "mov 232(%%rbx), %%rax\n mov %%rax, 64(%%rsp)\n"
        "mov 240(%%rbx), %%rax\n mov %%rax, 72(%%rsp)\n"
        "mov 248(%%rbx), %%rax\n mov %%rax, 80(%%rsp)\n"
        "mov 256(%%rbx), %%rax\n mov %%rax, 88(%%rsp)\n"
        "mov 8(%%rbx), %%rax\n"
        "mov 16(%%rbx), %%rdx\n"
        "mov 24(%%rbx), %%r8\n"
        "mov 32(%%rbx), %%r9\n"
        "movq 104(%%rbx), %%xmm0\n"
        "movq 112(%%rbx), %%xmm1\n"
        "movq 120(%%rbx), %%xmm2\n"
        "movq 128(%%rbx), %%xmm3\n"
        "mov %%rax, %%rcx\n"
        "call *0(%%rbx)\n"
        "mov %%rbp, %%rsp\n"
        "pop %%rbp\n"
        "pop %%rbx\n"
        : "=a"(ret)
        : "c"(blk)
        : "rdx", "r8", "r9", "r10", "r11", "rbp", "xmm0", "xmm1", "xmm2", "xmm3", "memory"
    );
    return ret;
}

typedef struct { const char* name; const char* sig; } VKSig;
static const VKSig g_vk_sigs[] = {
    {"vkCmdSetDepthBias", "fff"},
    {"vkCmdSetBlendConstants", "ffff"},
    {"vkCmdSetLineWidth", "f"},
    {"vkCmdSetDepthBounds", "ff"},
    {NULL, NULL}
};
static const char* vk_sig_lookup(const char* name) {
    for (int i = 0; g_vk_sigs[i].name; i++)
        if (atl_strcmp(g_vk_sigs[i].name, name) == 0) return g_vk_sigs[i].sig;
    return NULL;
}

AtlObj* atl_vk_load(AtlObj* d) { (void)d;
    if (g_vk_loaded) return atl_int(1);
    g_vk_dll = LoadLibraryA("vulkan-1.dll");
    if (!g_vk_dll) return atl_int(0);
    p_vkGIPA = (PFN_vkGetInstanceProcAddr)GetProcAddress(g_vk_dll, "vkGetInstanceProcAddr");
    if (!p_vkGIPA) return atl_int(0);
    g_vk_loaded = 1;
    return atl_int(1);
}

AtlObj* atl_vk_version(AtlObj* d) { (void)d;
    if (!atl_vk_load(NULL) && !g_vk_loaded) return atl_int(0);
    PFN_vkEnumerateInstanceVersion p = (PFN_vkEnumerateInstanceVersion)
        p_vkGIPA(0, "vkEnumerateInstanceVersion");
    if (!p) return atl_int(0);
    uint32_t ver = 0;
    if (p(&ver) != 0) return atl_int(0);
    return atl_int(ver);
}

AtlObj* atl_vk_getproc(AtlObj* name_o) {
    if (!name_o || !g_vk_loaded) return atl_int(0);
    void* p = (void*)(intptr_t)p_vkGIPA(0, atl_to_cstr(name_o));
    return atl_int((long long)(intptr_t)p);
}

AtlObj* atl_vk_getproc_ldr(AtlObj* ldr_o, AtlObj* name_o) {
    if (!name_o || !g_vk_loaded) return atl_int(0);
    void* p = (void*)(intptr_t)p_vkGIPA((uint64_t)vk_to_i64(ldr_o), atl_to_cstr(name_o));
    return atl_int((long long)(intptr_t)p);
}

AtlObj* atl_vk_module_handle(AtlObj* d) { (void)d;
    return atl_int((long long)(intptr_t)GetModuleHandleA(NULL));
}

static long long vk_call_impl(const char* name, AtlObj** args, int n) {
    if (!name || !g_vk_loaded) return 0;
    void* p = (void*)(intptr_t)p_vkGIPA(0, name);
    if (!p) return 0;
    const char* sig = vk_sig_lookup(name);
    long long vals[12]; double dvals[12];
    for (int i = 0; i < 12; i++) {
        AtlObj* a = i < n ? args[i] : NULL;
        vals[i] = vk_to_i64(a);
        dvals[i] = vk_to_f64(a);
    }
    long long blk[37];
    blk[0] = (long long)(intptr_t)p;
    for (int i = 0; i < 12; i++) {
        char c = sig && sig[i] ? sig[i] : 'i';
        if (c == 'f') {
            float t = (float)dvals[i];
            uint32_t b32; atl_memcpy(&b32, &t, 4);
            blk[1 + i] = (long long)b32;
            blk[13 + i] = (long long)b32;
            if (i >= 4) blk[25 + (i - 4)] = (long long)b32;
        } else if (c == 'd') {
            uint64_t b64; atl_memcpy(&b64, &dvals[i], 8);
            blk[1 + i] = vals[i];
            blk[13 + i] = (long long)b64;
            if (i >= 4) blk[25 + (i - 4)] = (long long)b64;
        } else {
            blk[1 + i] = vals[i];
            blk[13 + i] = 0;
            if (i >= 4) blk[25 + (i - 4)] = vals[i];
        }
    }
    return vk_bridge12(blk);
}

AtlObj* atl_vk_call(AtlObj* name_o, AtlObj* a1, AtlObj* a2, AtlObj* a3, AtlObj* a4,
                    AtlObj* a5, AtlObj* a6, AtlObj* a7, AtlObj* a8, AtlObj* a9,
                    AtlObj* a10, AtlObj* a11, AtlObj* a12) {
    AtlObj* args[12] = { a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12 };
    return atl_int(vk_call_impl(name_o ? atl_to_cstr(name_o) : NULL, args, 12));
}

AtlObj* atl_vk_call_raw(AtlObj* name_o, AtlObj* ret_o, AtlObj* a1, AtlObj* a2,
                        AtlObj* a3, AtlObj* a4, AtlObj* a5, AtlObj* a6, AtlObj* a7,
                        AtlObj* a8, AtlObj* a9, AtlObj* a10, AtlObj* a11, AtlObj* a12) {
    AtlObj* args[12] = { a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12 };
    long long r = vk_call_impl(name_o ? atl_to_cstr(name_o) : NULL, args, 12);
    long long* out = (long long*)(intptr_t)vk_to_i64(ret_o);
    if (out) *out = r;
    return atl_int(r);
}

AtlObj* atl_vk_call_addr(AtlObj* fn_o, AtlObj* a1, AtlObj* a2, AtlObj* a3, AtlObj* a4,
                         AtlObj* a5, AtlObj* a6, AtlObj* a7, AtlObj* a8, AtlObj* a9,
                         AtlObj* a10, AtlObj* a11, AtlObj* a12) {
    void* p = (void*)(intptr_t)vk_to_i64(fn_o);
    if (!p) return atl_int(0);
    AtlObj* args[12] = { a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12 };
    long long vals[12]; double dvals[12];
    for (int i = 0; i < 12; i++) {
        vals[i] = vk_to_i64(args[i]);
        dvals[i] = vk_to_f64(args[i]);
    }
    long long blk[37];
    blk[0] = (long long)(intptr_t)p;
    for (int i = 0; i < 12; i++) {
        blk[1 + i] = vals[i];
        blk[13 + i] = 0;
        if (i >= 4) blk[25 + (i - 4)] = vals[i];
    }
    return atl_int(vk_bridge12(blk));
}

static int vk_win_idx(VK_HWND hwnd) {
    for (int i = 0; i < VK_MAX_WINDOWS; i++)
        if (g_vk_wins[i].hwnd == hwnd) return i;
    return -1;
}
static int vk_win_alloc(void) {
    for (int i = 0; i < VK_MAX_WINDOWS; i++)
        if (!g_vk_wins[i].hwnd) return i;
    return -1;
}
static void vk_enqueue(int idx, const VKEvent* ev) {
    VKWindow* w = &g_vk_wins[idx];
    int next = (w->q_tail + 1) % 256;
    if (next == w->q_head) return;
    w->queue[w->q_tail] = *ev;
    w->q_tail = next;
}
static int vk_dequeue(int idx, VKEvent* out) {
    VKWindow* w = &g_vk_wins[idx];
    if (w->q_head == w->q_tail) return 0;
    *out = w->queue[w->q_head];
    w->q_head = (w->q_head + 1) % 256;
    return 1;
}

static VK_LRESULT WINAPI vk_wndproc(VK_HWND hwnd, VK_UINT msg, VK_WPARAM wp, VK_LPARAM lp) {
    int idx = vk_win_idx(hwnd);
    if (idx < 0) return DefWindowProcA(hwnd, msg, wp, lp);
    VKEvent ev;
    atl_memset(&ev, 0, sizeof(ev));
    switch (msg) {
        case VK_WM_KEYDOWN:
            ev.type = 1; ev.key_code = (uint32_t)wp; vk_enqueue(idx, &ev); return 0;
        case VK_WM_KEYUP:
            ev.type = 2; ev.key_code = (uint32_t)wp; vk_enqueue(idx, &ev); return 0;
        case VK_WM_MOUSEMOVE:
            ev.type = 2;
            ev.mouse_x = (uint32_t)((int16_t)(lp & 0xFFFF));
            ev.mouse_y = (uint32_t)((int16_t)((lp >> 16) & 0xFFFF));
            vk_enqueue(idx, &ev); return 0;
        case VK_WM_LBUTTONDOWN:
        case VK_WM_RBUTTONDOWN:
            ev.type = 3;
            ev.key_code = (msg == VK_WM_LBUTTONDOWN) ? 1 : 2;
            ev.mouse_x = (uint32_t)((int16_t)(lp & 0xFFFF));
            ev.mouse_y = (uint32_t)((int16_t)((lp >> 16) & 0xFFFF));
            vk_enqueue(idx, &ev); return 0;
        case VK_WM_LBUTTONUP:
        case VK_WM_RBUTTONUP:
            ev.type = 4;
            ev.key_code = (msg == VK_WM_LBUTTONUP) ? 1 : 2;
            vk_enqueue(idx, &ev); return 0;
        case VK_WM_MOUSEWHEEL:
            ev.type = 5;
            ev.wheel_delta = (int32_t)((int16_t)((wp >> 16) & 0xFFFF));
            vk_enqueue(idx, &ev); return 0;
        case VK_WM_CLOSE:
            ev.type = 6; vk_enqueue(idx, &ev);
            return 0;
        case VK_WM_DESTROY:
            g_vk_wins[idx].closed = 1;
            g_vk_wins[idx].hwnd = NULL;
            return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void vk_register_class(void) {
    if (g_vk_class_registered) return;
    VK_WNDCLASSEXA wc;
    atl_memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = vk_wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "AtlanageVKWnd";
    wc.hCursor = LoadCursorA(NULL, (const char*)(intptr_t)32512);
    RegisterClassExA(&wc);
    g_vk_class_registered = 1;
}

AtlObj* atl_vk_window_create(AtlObj* w_o, AtlObj* h_o, AtlObj* title_o) {
    int w = (int)vk_to_i64(w_o), h = (int)vk_to_i64(h_o);
    if (w <= 0) w = 320; if (h <= 0) h = 240;
    int idx = vk_win_alloc();
    if (idx < 0) return atl_int(0);
    vk_register_class();
    const char* title = title_o ? atl_to_cstr(title_o) : "AtlanageVK";
    VK_HWND hwnd = CreateWindowExA(0, "AtlanageVKWnd", title,
                     VK_WS_OVERLAPPEDWINDOW, 64, 64, w, h, NULL, NULL,
                     GetModuleHandleA(NULL), NULL);
    if (!hwnd) return atl_int(0);
    VKWindow* win = &g_vk_wins[idx];
    atl_memset(win, 0, sizeof(*win));
    win->hwnd = hwnd;
    return atl_int((long long)(intptr_t)hwnd);
}

AtlObj* atl_vk_window_close(AtlObj* hwnd_o) {
    VK_HWND hwnd = (VK_HWND)(intptr_t)vk_to_i64(hwnd_o);
    if (!hwnd) return atl_int(0);
    DestroyWindow(hwnd);
    return atl_int(1);
}

AtlObj* atl_vk_window_show(AtlObj* hwnd_o, AtlObj* show_o) {
    VK_HWND hwnd = (VK_HWND)(intptr_t)vk_to_i64(hwnd_o);
    if (!hwnd) return atl_int(0);
    ShowWindow(hwnd, vk_to_i64(show_o) ? VK_SW_SHOW : VK_SW_HIDE);
    return atl_int(1);
}

AtlObj* atl_vk_poll(AtlObj* hwnd_o, AtlObj* buf_o, AtlObj* block_o) {
    VK_HWND hwnd = (VK_HWND)(intptr_t)vk_to_i64(hwnd_o);
    int idx = vk_win_idx(hwnd);
    if (idx < 0) return atl_int(-1);
    int block = (int)vk_to_i64(block_o);
    uint32_t* buf = buf_o ? (uint32_t*)(intptr_t)vk_to_i64(buf_o) : NULL;
    VK_MSG msg;
    for (;;) {
        if (PeekMessageA(&msg, NULL, 0, 0, VK_PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
            continue;
        }
        VKEvent ev;
        if (vk_dequeue(idx, &ev)) {
            if (buf) {
                buf[0] = ev.type;
                buf[1] = ev.key_code;
                buf[2] = ev.mouse_x;
                buf[3] = ev.mouse_y;
                buf[4] = (uint32_t)ev.wheel_delta;
                buf[5] = ev.char_code;
                buf[6] = ev.new_w;
                buf[7] = ev.new_h;
            }
            if (ev.type == 6) return atl_int(-1);
            return atl_int(1);
        }
        if (block) continue;
        return atl_int(0);
    }
}

extern AtlObj* atl_gpu_mem_write(AtlObj*, AtlObj*, AtlObj*, AtlObj*);
extern AtlObj* atl_gpu_mem_read(AtlObj*, AtlObj*, AtlObj*);
extern AtlObj* atl_gpu_mem_zero(AtlObj*, AtlObj*);
extern AtlObj* atl_gpu_mem_writef(AtlObj*, AtlObj*, AtlObj*);
extern AtlObj* atl_gpu_mem_puts(AtlObj*, AtlObj*, AtlObj*);

AtlObj* atl_vk_mem_write(AtlObj* p, AtlObj* o, AtlObj* v, AtlObj* s)  { return atl_gpu_mem_write(p, o, v, s); }
AtlObj* atl_vk_mem_read(AtlObj* p, AtlObj* o, AtlObj* s)             { return atl_gpu_mem_read(p, o, s); }
AtlObj* atl_vk_mem_zero(AtlObj* p, AtlObj* n)                        { return atl_gpu_mem_zero(p, n); }
AtlObj* atl_vk_mem_writef(AtlObj* p, AtlObj* o, AtlObj* v)           { return atl_gpu_mem_writef(p, o, v); }
AtlObj* atl_vk_mem_puts(AtlObj* p, AtlObj* o, AtlObj* s)             { return atl_gpu_mem_puts(p, o, s); }
