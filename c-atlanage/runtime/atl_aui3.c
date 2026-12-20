// AUI3 窗口、图层、软件画布和输入事件。
#define AUI3_BUILD 1

#include "atl_aui3.h"
#include "atl_a3_layout.h"
#include "atl_a3_composition.h"
#include "atl_a3_access.h"
#include "atl_a3_effects.h"

// 第三方图片解码（stb_image；固定版本见 third_party/NOTICE）
// 只保留 PNG/JPEG/GIF(首帧)/BMP；不手写格式解析。
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_ASSERT(x) ((void)0)
#define STBI_MALLOC(n) a3_alloc(n)
#define STBI_REALLOC(p, n) a3_realloc((p), (n))
#define STBI_FREE(p) a3_free(p)
#include "stb_image.h"

// 第三方 SVG 解析/光栅（nanosvg；不使用其文件 API）
// nanosvg 头文件自带上限实现；把 malloc/free/realloc 映射到 A3 堆，
// 并把 stdio 文件 API 变成空实现（产品只从内存解析，避免引入 CRT 文件符号）。
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define malloc(n) a3_alloc(n)
#define calloc(n, s) a3_alloc((size_t)(n) * (size_t)(s))
#define realloc(p, n) a3_realloc((p), (n))
#define free(p) a3_free(p)
#define fopen(p, m) ((void*)0)
#define fseek(f, o, w) (-1)
#define ftell(f) (-1L)
#define fread(p, s, n, f) ((size_t)0)
#define fclose(f) 0
#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvg.h"
#include "nanosvgrast.h"
#undef malloc
#undef calloc
#undef realloc
#undef free
#undef fopen
#undef fseek
#undef ftell
#undef fread
#undef fclose

#ifndef AUI3_SELFTEST
// ABI 层需要 AtlObj/atl_to_cstr/atl_str/atl_int；核心自测不引入。
#include "atl_lib.h"
#include "runtime.h"
#endif

#ifdef _WIN32
#define WINAPI __stdcall
typedef void* A3_HANDLE;
__declspec(dllimport) A3_HANDLE WINAPI GetProcessHeap(void);
__declspec(dllimport) void*    WINAPI HeapAlloc(A3_HANDLE, unsigned long, size_t);
__declspec(dllimport) void*    WINAPI HeapReAlloc(A3_HANDLE, unsigned long, void*, size_t);
__declspec(dllimport) int      WINAPI HeapFree(A3_HANDLE, unsigned long, void*);
__declspec(dllimport) void     WINAPI Sleep(unsigned long);
__declspec(dllimport) void     WINAPI ExitProcess(unsigned int);
__declspec(dllimport) void     WINAPI OutputDebugStringA(const char*);
__declspec(dllimport) int      WINAPI QueryPerformanceCounter(long long*);
__declspec(dllimport) int      WINAPI QueryPerformanceFrequency(long long*);
// GDI
typedef void* A3_HDC;
typedef void* A3_HGDIOBJ;
typedef struct { int32_t cx, cy; } A3_SIZE;
typedef struct {
    uint32_t biSize;
    int32_t  biWidth, biHeight;
    uint16_t biPlanes, biBitCount;
    uint32_t biCompression, biSizeImage;
    int32_t  biXPelsPerMeter, biYPelsPerMeter;
    uint32_t biClrUsed, biClrImportant;
} A3_BMIH;
typedef struct { A3_BMIH bmiHeader; uint32_t bmiColors[3]; } A3_BITMAPINFO;
typedef struct {
    int32_t tmHeight, tmAscent, tmDescent, tmInternalLeading, tmExternalLeading;
    int32_t tmAveCharWidth, tmMaxCharWidth, tmWeight, tmOverhang;
    int32_t tmDigitizedAspectX, tmDigitizedAspectY;
    uint16_t tmFirstChar, tmLastChar, tmDefaultChar, tmBreakChar;
    uint8_t tmItalic, tmUnderlined, tmStruckOut, tmPitchAndFamily, tmCharSet;
} A3_TEXTMETRICW;
__declspec(dllimport) A3_HDC WINAPI CreateCompatibleDC(A3_HDC);
__declspec(dllimport) A3_HGDIOBJ WINAPI CreateDIBSection(A3_HDC, const A3_BITMAPINFO*, uint32_t, void**, void*, uint32_t);
__declspec(dllimport) A3_HGDIOBJ WINAPI SelectObject(A3_HDC, A3_HGDIOBJ);
__declspec(dllimport) int WINAPI DeleteObject(A3_HGDIOBJ);
__declspec(dllimport) int WINAPI DeleteDC(A3_HDC);
__declspec(dllimport) A3_HGDIOBJ WINAPI CreateFontW(int, int, int, int, int, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, const uint16_t*);
__declspec(dllimport) int WINAPI SetBkMode(A3_HDC, int);
__declspec(dllimport) uint32_t WINAPI SetTextColor(A3_HDC, uint32_t);
__declspec(dllimport) int WINAPI TextOutW(A3_HDC, int, int, const uint16_t*, int);
__declspec(dllimport) int WINAPI GetTextExtentPoint32W(A3_HDC, const uint16_t*, int, A3_SIZE*);
__declspec(dllimport) int WINAPI GetTextMetricsW(A3_HDC, A3_TEXTMETRICW*);
__declspec(dllimport) int WINAPI MultiByteToWideChar(uint32_t, uint32_t, const char*, int, uint16_t*, int);
static int a3_utf8_to_w(const char* utf8, uint16_t* wbuf, int cap);
static int32_t a3_window_dpi(void* hwnd);
static void a3_ulw_release(A3Window* w);
static int a3_present_layered(A3Window* w);
static int a3_present_one(A3Window* w);
static int a3_gl_load(void);
static void a3_gl_release(A3Window* w);
static char* a3_read_file_bytes(const char* path, int64_t* out_len);
static int a3_exe_dir(char* out, int cap);
static int64_t a3_save_state(const char* path);
static void a3_load_state(const char* path);
static uint32_t WINAPI a3_render_proc(void* arg);
static void a3_pending_reset(void);
static void a3_update_child_regions(int64_t parent_id);
static void a3_scale_rect(A3Window* w, int* dx, int* dy, int* dw, int* dh);
static int a3_utf8_to_w(const char* utf8, uint16_t* wbuf, int cap);
static void a3_render_start(void);
static void a3_render_stop(void);
int64_t a3_frame_lock(void);
int64_t a3_frame_unlock(void);
// Win32 窗口（G3 最小真实窗口；只用链接器已映射的 A/W API）
typedef void* A3_HWND;
typedef struct { int32_t left, top, right, bottom; } A3_RECT;
typedef struct { int32_t x, y; } A3_POINT;
typedef struct { int32_t cx, cy; } A3_SIZE2;
typedef struct { uint8_t BlendOp, BlendFlags, SourceConstantAlpha, AlphaFormat; } A3_BLENDFUNCTION;
typedef struct {
    void* hwnd;
    uint32_t message;
    uintptr_t wParam;
    intptr_t lParam;
    uint32_t time;
    int32_t pt_x, pt_y;
    uint32_t lPrivate;
} A3_MSG;
typedef struct { void* hdc; int32_t fErase; A3_RECT rcPaint; int32_t fRestore; int32_t fIncUpdate; uint8_t rgbReserved[32]; } A3_PAINTSTRUCT;
typedef intptr_t (WINAPI *A3_WNDPROC)(void*, uint32_t, uintptr_t, intptr_t);
typedef struct {
    uint32_t cbSize;
    uint32_t style;
    A3_WNDPROC lpfnWndProc;
    int32_t cbClsExtra;
    int32_t cbWndExtra;
    void* hInstance;
    void* hIcon;
    void* hCursor;
    void* hbrBackground;
    const uint16_t* lpszMenuName;
    const uint16_t* lpszClassName;
    void* hIconSm;
} A3_WNDCLASSEXW;
static uint16_t (WINAPI *a3_register_w)(const A3_WNDCLASSEXW*);
static intptr_t (WINAPI *a3_default_w)(A3_HWND, uint32_t, uintptr_t, intptr_t);
static int (WINAPI *a3_peek_w)(A3_MSG*, A3_HWND, uint32_t, uint32_t, uint32_t);
static intptr_t (WINAPI *a3_dispatch_w)(const A3_MSG*);
__declspec(dllimport) A3_HWND WINAPI CreateWindowExA(uint32_t, const char*, const char*, uint32_t, int, int, int, int, A3_HWND, void*, void*, void*);
__declspec(dllimport) A3_HWND WINAPI CreateWindowExW(uint32_t, const uint16_t*, const uint16_t*, uint32_t, int, int, int, int, A3_HWND, void*, void*, void*);
__declspec(dllimport) int WINAPI AdjustWindowRect(A3_RECT*, uint32_t, int);
__declspec(dllimport) int WINAPI ShowWindow(A3_HWND, int);
__declspec(dllimport) int WINAPI UpdateWindow(A3_HWND);
__declspec(dllimport) int WINAPI DestroyWindow(A3_HWND);
__declspec(dllimport) int WINAPI SetWindowTextW(A3_HWND, const uint16_t*);
__declspec(dllimport) void* WINAPI GetModuleHandleA(const char*);
__declspec(dllimport) uint32_t WINAPI GetModuleFileNameA(void*, char*, uint32_t);
__declspec(dllimport) void* WINAPI GetProcAddress(void*, const char*);
__declspec(dllimport) int WINAPI MoveWindow(A3_HWND, int, int, int, int, int);
__declspec(dllimport) int WINAPI GetClientRect(A3_HWND, A3_RECT*);
__declspec(dllimport) void* WINAPI BeginPaint(A3_HWND, A3_PAINTSTRUCT*);
__declspec(dllimport) int WINAPI EndPaint(A3_HWND, const A3_PAINTSTRUCT*);
__declspec(dllimport) int WINAPI TranslateMessage(const A3_MSG*);
__declspec(dllimport) void* WINAPI GetDC(A3_HWND);
__declspec(dllimport) int WINAPI ReleaseDC(A3_HWND, void*);
__declspec(dllimport) void* WINAPI LoadCursorA(void*, const char*);
__declspec(dllimport) int WINAPI GetSystemMetrics(int);
typedef struct { uintptr_t data[8]; } A3_CS;
__declspec(dllimport) void WINAPI InitializeCriticalSection(A3_CS*);
__declspec(dllimport) void WINAPI EnterCriticalSection(A3_CS*);
__declspec(dllimport) void WINAPI LeaveCriticalSection(A3_CS*);
__declspec(dllimport) void WINAPI DeleteCriticalSection(A3_CS*);
__declspec(dllimport) void* WINAPI CreateThread(void*, size_t, uint32_t (WINAPI*)(void*), void*, uint32_t, uint32_t*);
__declspec(dllimport) uint32_t WINAPI WaitForSingleObject(void*, uint32_t);
__declspec(dllimport) int WINAPI CloseHandle(void*);
#define A3_INFINITE 0xFFFFFFFFu
#define A3_THREAD_PRIORITY_NORMAL 0x20u
__declspec(dllimport) int WINAPI ClientToScreen(A3_HWND, A3_POINT*);
__declspec(dllimport) int WINAPI ScreenToClient(A3_HWND, A3_POINT*);
__declspec(dllimport) A3_HWND WINAPI SetCapture(A3_HWND);
__declspec(dllimport) int WINAPI ReleaseCapture(void);
__declspec(dllimport) short WINAPI GetKeyState(int);
__declspec(dllimport) int WINAPI WideCharToMultiByte(uint32_t, uint32_t, const uint16_t*, int, char*, int, const char*, int*);
__declspec(dllimport) int WINAPI InvalidateRect(A3_HWND, const A3_RECT*, int);
#define A3_WS_EX_LAYERED       0x00080000u
#define A3_WM_NCHITTEST        0x0084u
#define A3_HTCLIENT            1
#define A3_HTTRANSPARENT       (-1)
#define A3_WM_DPICHANGED       0x02E0u
#define A3_WM_POINTERUPDATE    0x0245u
#define A3_WM_POINTERDOWN      0x0246u
#define A3_WM_POINTERUP        0x0247u
#define A3_ULW_ALPHA           0x00000002u
#define A3_AC_SRC_OVER         0x00
#define A3_AC_SRC_ALPHA        0x01
// OpenGL 呈现（软件光栅后的纹理上屏；opengl32 动态加载）
typedef struct {
    uint16_t nSize, nVersion;
    uint32_t dwFlags;
    uint8_t iPixelType, cColorBits, cRedBits, cRedShift, cGreenBits, cGreenShift;
    uint8_t cBlueBits, cBlueShift, cAlphaBits, cAlphaShift, cAccumBits;
    uint8_t cAccumRedBits, cAccumGreenBits, cAccumBlueBits, cAccumAlphaBits;
    uint8_t cDepthBits, cStencilBits, cAuxBuffers, iLayerType, bReserved;
    uint32_t dwLayerMask, dwVisibleMask, dwDamageMask;
} A3_PFD;
__declspec(dllimport) int WINAPI DescribePixelFormat(void*, int, uint32_t, A3_PFD*);
__declspec(dllimport) void* WINAPI LoadLibraryA(const char*);
#define A3_WS_OVERLAPPEDWINDOW 0x00CF0000u
#define A3_WS_VISIBLE          0x10000000u
#define A3_WS_EX_TOOLWINDOW    0x00000080u
#define A3_WS_EX_TOPMOST       0x00000008u
#define A3_SW_HIDE             0
#define A3_SW_SHOW             5
#define A3_SW_SHOWNOACTIVATE   4
#define A3_WM_DESTROY          0x0002u
#define A3_WM_PAINT            0x000Fu
#define A3_WM_ERASEBKGND       0x0014u
#define A3_WM_CLOSE            0x0010u
#define A3_WM_MOVE             0x0003u
#define A3_WM_SIZE             0x0005u
#define A3_WM_HOTKEY           0x0312u
#define A3_WM_MOUSEMOVE        0x0200u
#define A3_WM_LBUTTONDOWN      0x0201u
#define A3_WM_LBUTTONUP        0x0202u
#define A3_WM_RBUTTONDOWN      0x0204u
#define A3_WM_RBUTTONUP        0x0205u
#define A3_WM_CAPTURECHANGED   0x0215u
#define A3_WM_MOUSEWHEEL       0x020Au
#define A3_WM_CHAR             0x0102u
#define A3_WM_IME_CHAR         0x0286u
#define A3_WM_IME_STARTCOMPOSITION 0x010Du
#define A3_WM_IME_ENDCOMPOSITION   0x010Eu
#define A3_WM_IME_COMPOSITION      0x010Fu
#define A3_GCS_COMPSTR         0x0008u
#define A3_GCS_CURSORPOS       0x0080u
#define A3_GCS_RESULTSTR       0x0800u
#define A3_WM_KEYDOWN          0x0100u
#define A3_WM_KEYUP            0x0101u
// 文件 I/O（kernel32）
typedef void* A3_HFILE;
__declspec(dllimport) A3_HFILE WINAPI CreateFileA(const char*, uint32_t, uint32_t, void*, uint32_t, uint32_t, A3_HFILE);
__declspec(dllimport) uint32_t WINAPI GetEnvironmentVariableA(const char*, char*, uint32_t);
__declspec(dllimport) A3_HFILE WINAPI CreateFileW(const uint16_t*, uint32_t, uint32_t, void*, uint32_t, uint32_t, A3_HFILE);
__declspec(dllimport) int WINAPI CloseHandle(A3_HFILE);
__declspec(dllimport) uint32_t WINAPI GetFileSize(A3_HFILE, uint32_t*);
__declspec(dllimport) int WINAPI ReadFile(A3_HFILE, void*, uint32_t, uint32_t*, void*);
__declspec(dllimport) int WINAPI WriteFile(A3_HFILE, const void*, uint32_t, uint32_t*, void*);
static void a3_fonts_free(void);
static void a3_graphics_reset(void);
static A3LayoutProc g_layout_proc;
static A3FxProc g_fx_proc;
#include "atl_a3_glass.h"
static A3GlassProc g_glass_proc;
static int g_glass_mode;
typedef int (*A3Compose)(void**, void*, int, int, const void*);
static A3Compose g_compose;
static A3CanvasPresent g_canvas_present;
static A3CanvasPixel g_canvas_pixel;
static A3Access g_access;
static void a3_fonts_load_embedded(void);
#else
#include <stdlib.h>
#include <string.h>
#include <time.h>
#endif

// 基础内存 / 字符串（无 CRT）
void* a3_memcpy(void* d, const void* s, size_t n) {
    unsigned char* dp = (unsigned char*)d;
    const unsigned char* sp = (const unsigned char*)s;
    size_t i = 0;
    while (i < n) { dp[i] = sp[i]; i++; }
    return d;
}

void* a3_memset(void* d, int c, size_t n) {
    unsigned char* dp = (unsigned char*)d;
    size_t i = 0;
    while (i < n) { dp[i] = (unsigned char)c; i++; }
    return d;
}

int a3_strlen(const char* s) {
    int n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}

int a3_strcmp(const char* a, const char* b) {
    int i = 0;
    if (!a) a = "";
    if (!b) b = "";
    while (a[i] && b[i]) {
        if ((unsigned char)a[i] != (unsigned char)b[i]) return (unsigned char)a[i] - (unsigned char)b[i];
        i++;
    }
    return (unsigned char)a[i] - (unsigned char)b[i];
}

int a3_strncmp(const char* a, const char* b, int n) {
    int i = 0;
    if (!a) a = "";
    if (!b) b = "";
    while (i < n && a[i] && b[i]) {
        if ((unsigned char)a[i] != (unsigned char)b[i]) return (unsigned char)a[i] - (unsigned char)b[i];
        i++;
    }
    if (i >= n) return 0;
    return (unsigned char)a[i] - (unsigned char)b[i];
}

char* a3_strcpy(char* d, const char* s) {
    int i = 0;
    if (!d) return d;
    if (!s) s = "";
    while (s[i]) { d[i] = s[i]; i++; }
    d[i] = 0;
    return d;
}

char* a3_strncpy(char* d, const char* s, int n) {
    int i = 0;
    if (!d) return d;
    if (!s) s = "";
    while (i < n - 1 && s[i]) { d[i] = s[i]; i++; }
    if (n > 0) d[i] = 0;
    return d;
}

char* a3_strcat(char* d, const char* s) {
    int i = 0;
    if (!d) return d;
    if (!s) s = "";
    i = a3_strlen(d);
    a3_strcpy(d + i, s);
    return d;
}

void* a3_alloc(size_t n) {
#ifdef _WIN32
    return HeapAlloc(GetProcessHeap(), 8 /*HEAP_ZERO_MEMORY*/, n ? n : 1);
#else
    return calloc(1, n ? n : 1);
#endif
}

void* a3_realloc(void* p, size_t n) {
#ifdef _WIN32
    if (!p) return a3_alloc(n);
    return HeapReAlloc(GetProcessHeap(), 8, p, n ? n : 1);
#else
    return realloc(p, n ? n : 1);
#endif
}

void a3_free(void* p) {
    if (!p) return;
#ifdef _WIN32
    HeapFree(GetProcessHeap(), 0, p);
#else
    free(p);
#endif
}

#define A3_VISUAL_DEPTH 8
typedef struct A3Visual {
    uint32_t *surface, *below;
    A3Clip clips[A3_MAX_CLIP];
    unsigned char* masks[A3_MAX_PATHCLIP];
    int clip_n, mask_n, blend, x0, y0, x1, y1;
} A3Visual;

static void a3_mark_visual(A3Window* w, int x, int y) {
    A3Visual* v = &w->visuals[w->visual_n - 1];
    if (x < v->x0) v->x0 = x;
    if (y < v->y0) v->y0 = y;
    if (x >= v->x1) v->x1 = x + 1;
    if (y >= v->y1) v->y1 = y + 1;
}

static void a3_release_masks(A3Window* w) {
    int k;
    if (!w) return;
    for (k = 0; k < A3_MAX_PATHCLIP; k++) {
        if (w->pclip[k]) { a3_free(w->pclip[k]); w->pclip[k] = 0; }
    }
    w->pclip_n = 0;
}

static A3Visual* a3_restore_visual(A3Window* w) {
    A3Visual* v = &w->visuals[--w->visual_n];
    a3_release_masks(w);
    w->pixels = v->below;
    w->clip_n = v->clip_n; w->pclip_n = v->mask_n; w->blend_mode = v->blend;
    a3_memcpy(w->clips, v->clips, sizeof(v->clips));
    a3_memcpy(w->pclip, v->masks, sizeof(v->masks));
    return v;
}

static void a3_canvas_release_aux(A3Window* w) {
    while (w->visual_n) a3_restore_visual(w);
    if (w->visuals) {
        for (int i = 0; i < A3_VISUAL_DEPTH; i++) a3_free(w->visuals[i].surface);
        a3_free(w->visuals); w->visuals = 0;
    }
    a3_free(w->glass_scratch); w->glass_scratch = 0; w->glass_capacity = 0;
    a3_release_masks(w);
}

static void a3_ime_free(A3Window* w) {
    if (w->ime_queue) {
        for (int j=0; j<A3_EVENT_SLOTS; j++) a3_free(w->ime_queue[j]);
        a3_free(w->ime_queue); w->ime_queue=0;
    }
    a3_free(w->ime_polled); w->ime_polled=0;
}


// 组状态
static A3Group g;
static int64_t g_wait_last = 0;

static void a3_reset(A3Group* grp) {
    int i;
    a3_memset(grp, 0, sizeof(A3Group));
    grp->backend_default = A3_BACKEND_CPU;
    grp->fps = 60;
    grp->vsync = 1;
    grp->limits_layers = A3_MAX_LAYERS;
    grp->limits_windows = A3_MAX_WINDOWS;
    grp->limits_controls = A3_MAX_CONTROLS;
    grp->limits_texture = A3_MAX_TEXTURE;
    grp->limits_mem_mb = A3_DEFAULT_MEM_MB;
    grp->next_id = 1000;
    grp->focused_win = -1;
    for (i = 0; i < A3_MAX_WINDOWS; i++) {
        grp->wins[i].state = A3_ST_CLOSED;
        grp->wins[i].id = 0;
    }
}

// 格式化辅助
static char* a3_put_str(char* p, const char* s) {
    if (!s) return p;
    while (*s) { *p++ = *s++; }
    return p;
}

static char* a3_put_i64(char* p, long long v) {
    char tmp[24];
    int n = 0;
    unsigned long long u;
    if (v < 0) { *p++ = '-'; u = (unsigned long long)(-v); }
    else { u = (unsigned long long)v; }
    if (u == 0) { *p++ = '0'; return p; }
    while (u > 0 && n < 24) { tmp[n++] = (char)('0' + (u % 10)); u /= 10; }
    while (n > 0) { *p++ = tmp[--n]; }
    return p;
}

static char* a3_put_hex2(char* p, unsigned v) {
    const char* H = "0123456789ABCDEF";
    *p++ = H[(v >> 4) & 0xF];
    *p++ = H[v & 0xF];
    return p;
}

// 错误
const char* a3_err_text(int64_t code) {
    if (code == A3_E_LAYER_MISSING) return "未配置层就进行窗口操作";
    if (code == A3_E_LAYER_DUP) return "同一窗口重复配置层级";
    if (code == A3_E_LAYER_CREATE) return "未配置层/子层就创建窗口";
    if (code == A3_E_LAYER_IN_BLOCK) return "在 窗.启 块内配置层";
    if (code == A3_E_WIN_MISSING) return "窗口不存在或已关闭";
    if (code == A3_E_WIN_ID) return "窗口 ID 无效";
    if (code == A3_E_INTERNAL_TOP) return "内部图层不能设置独立窗口/置顶模式";
    if (code == A3_E_LIMIT) return "窗口/控件/纹理/内存超限";
    if (code == A3_E_BACKEND) return "指定后端不可用";
    if (code == A3_E_BACKEND_INIT) return "后端初始化失败/设备丢失";
    if (code == A3_E_CTRL_DUP) return "控件实例名重复";
    if (code == A3_E_TPL_MISSING) return "控件模板不存在";
    if (code == A3_E_CTRL_MEMBER) return "控件不存在该属性/方法";
    if (code == A3_E_LAYOUT) return "布局约束冲突";
    if (code == A3_E_ANIM_TARGETS) return "动画始/终目标集合不一致";
    if (code == A3_E_ANIM_TARGET) return "动画目标不存在";
    if (code == A3_E_RES_MISSING) return "图片/字体资源不存在";
    if (code == A3_E_RES_FORMAT) return "图片格式不支持";
    if (code == A3_E_MOD_CYCLE) return "模块循环导入";
    if (code == A3_E_MOD_PRIVATE) return "模块符号未导出";
    if (code == A3_E_INTERNAL) return "内部错误";
    return "未知错误";
}

int64_t a3_set_error(int64_t code, const char* msg) {
    char* p = g.last_error;
    int64_t c = code;
    p = a3_put_str(p, "[AUI3-");
    if (c < 1000) { *p++ = '0'; }
    if (c < 100) { *p++ = '0'; }
    if (c < 10) { *p++ = '0'; }
    p = a3_put_i64(p, c);
    p = a3_put_str(p, "] ");
    p = a3_put_str(p, a3_err_text(code));
    if (msg && msg[0]) { p = a3_put_str(p, " —— "); p = a3_put_str(p, msg); }
    *p = 0;
    return code;
}

const char* a3_last_error(void) { return g.last_error; }

int64_t a3_fatal(int64_t code, const char* msg) {
    a3_set_error(code, msg);
#ifdef _WIN32
    OutputDebugStringA(g.last_error);
    OutputDebugStringA("\n");
    ExitProcess(70);
#else
    (void)code;
#endif
    return (int64_t)code;
}

int64_t a3_warn(int64_t code, const char* msg) {
    a3_set_error(code, msg);
    return (int64_t)code;
}

int64_t a3_log(const char* msg) {
    if (!msg) return 0;
#ifdef _WIN32
    if (g.debug) {
        OutputDebugStringA(msg);
        OutputDebugStringA("\n");
    }
#endif
    return 0;
}

uint64_t a3_now_ms_raw(void) {
#ifdef _WIN32
    static long long freq = 0;
    static long long start = 0;
    long long now = 0;
    if (freq == 0) {
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&start);
    }
    QueryPerformanceCounter(&now);
    if (freq <= 0) return 0;
    return (uint64_t)(((now - start) * 1000) / freq);
#else
    return 0;
#endif
}

int64_t a3_now_ms(void) { return (int64_t)a3_now_ms_raw(); }

int64_t a3_sleep(int64_t ms) {
#ifdef _WIN32
    if (ms > 0) Sleep((unsigned long)ms);
#else
    (void)ms;
#endif
    return 0;
}

// 查找 / 组
int64_t a3_is_init(void) { return g.initialized ? 1 : 0; }

// 开发期状态快照（窗口级；dev runner 跨重启保留几何/四态）
typedef struct {
    int64_t id, parent_id;
    int32_t kind, layer_no, state, pos_x, pos_y, cw, ch, visible;
    char title[128];
} A3SavedWin;
static A3SavedWin g_saved[1024];
static int32_t g_saved_n = 0;

static const char* a3_skip_sep(const char* p) {
    while (*p == '|' || *p == '\t' || *p == ' ') p++;
    return p;
}

static int64_t a3_parse_i64(const char** pp) {
    const char* p = *pp;
    int neg = 0;
    int64_t v = 0;
    p = a3_skip_sep(p);
    if (*p == '-') { neg = 1; p++; }
    while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; }
    *pp = p;
    return neg ? -v : v;
}

static void a3_load_state(const char* path) {
    int64_t len = 0;
    char* data;
    const char* p;
    g_saved_n = 0;
    if (!path || !path[0]) return;
    data = a3_read_file_bytes(path, &len);
    if (!data || len <= 0) { if (data) a3_free(data); return; }
    p = data;
    while (*p && *p != '\n') p++;
    if (*p == '\n') p++;
    while (*p && g_saved_n < 1024) {
        const char* line = p;
        A3SavedWin* s = &g_saved[g_saved_n];
        char* dst;
        a3_memset(s, 0, sizeof(*s));
        s->id = a3_parse_i64(&p);
        s->parent_id = a3_parse_i64(&p);
        s->kind = (int32_t)a3_parse_i64(&p);
        s->layer_no = (int32_t)a3_parse_i64(&p);
        s->state = (int32_t)a3_parse_i64(&p);
        s->pos_x = (int32_t)a3_parse_i64(&p);
        s->pos_y = (int32_t)a3_parse_i64(&p);
        s->cw = (int32_t)a3_parse_i64(&p);
        s->ch = (int32_t)a3_parse_i64(&p);
        s->visible = (int32_t)a3_parse_i64(&p);
        p = a3_skip_sep(p);
        dst = s->title;
        while (*p && *p != '\n' && (size_t)(dst - s->title) < sizeof(s->title) - 1) *dst++ = *p++;
        *dst = 0;
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
        if (s->id > 0) g_saved_n++;
        (void)line;
    }
    a3_free(data);
}

static int a3_apply_state(A3Window* w) {
    int i;
    for (i = 0; i < g_saved_n; i++) {
        A3SavedWin* s = &g_saved[i];
        if (s->id != w->id) continue;
        w->pos_x = s->pos_x;
        w->pos_y = s->pos_y;
        w->state = s->state;
        w->visible = s->visible;
        if (s->title[0]) a3_strncpy(w->title, s->title, 128);
        return 1;
    }
    return 0;
}

static int64_t a3_save_state(const char* path) {
    int i;
    char buf[1024];
    char* p;
    A3_HFILE h;
    uint32_t wrote = 0;
    if (!path || !path[0]) return 0;
    h = CreateFileA(path, 0x40000000u /*GENERIC_WRITE*/, 0, 0, 2 /*CREATE_ALWAYS*/, 0x80, 0);
    if (h == (A3_HFILE)(intptr_t)-1 || h == 0) return 0;
    a3_strcpy(buf, "A3STATE1\n");
    WriteFile(h, buf, (uint32_t)a3_strlen(buf), &wrote, 0);
    for (i = 0; i < A3_MAX_WINDOWS; i++) {
        A3Window* w = &g.wins[i];
        if (w->state == A3_ST_CLOSED || w->id <= 0) continue;
        p = buf;
        p = a3_put_i64(p, w->id); *p++ = '|';
        p = a3_put_i64(p, w->parent_id); *p++ = '|';
        p = a3_put_i64(p, w->kind); *p++ = '|';
        p = a3_put_i64(p, w->layer_no); *p++ = '|';
        p = a3_put_i64(p, w->state); *p++ = '|';
        p = a3_put_i64(p, w->pos_x); *p++ = '|';
        p = a3_put_i64(p, w->pos_y); *p++ = '|';
        p = a3_put_i64(p, w->canvas_w); *p++ = '|';
        p = a3_put_i64(p, w->canvas_h); *p++ = '|';
        p = a3_put_i64(p, w->visible); *p++ = '|';
        p = a3_put_str(p, w->title); *p++ = '\n'; *p = 0;
        WriteFile(h, buf, (uint32_t)(p - buf), &wrote, 0);
    }
    CloseHandle(h);
    return 1;
}

static A3_HFILE g_ctl_file = 0;
static char* g_ctl_cache = 0;
#define A3_CTL_VALUE_BYTES 262144

const char* a3_state_path(void) {
    return g.state_path;
}

int64_t a3_ctl_state_begin(void) {
    char path[640];
    if (!g.state_path[0]) return 0;
    if (g_ctl_file) { CloseHandle(g_ctl_file); g_ctl_file = 0; }
    a3_strcpy(path, g.state_path);
    a3_strcat(path, ".ctl");
    g_ctl_file = CreateFileA(path, 0x40000000u, 0, 0, 2, 0x80, 0);
    if (g_ctl_file == (A3_HFILE)(intptr_t)-1 || !g_ctl_file) { g_ctl_file = 0; return 0; }
    if (g_ctl_cache) { a3_free(g_ctl_cache); g_ctl_cache = 0; }
    return 1;
}

int64_t a3_ctl_state_put(int64_t win, const char* type, const char* name, const char* field, const char* value) {
    char line[512];
    uint32_t wrote = 0;
    if (!g_ctl_file) return 0;
    size_t len=value ? (size_t)a3_strlen(value) : 0;
    if (len>A3_CTL_VALUE_BYTES) return 0;
    size_t bytes=32u+len+(type?a3_strlen(type):0)+(name?a3_strlen(name):0)+(field?a3_strlen(field):0);
    char* buf=bytes<=sizeof(line) ? line : (char*)a3_alloc(bytes);
    if (!buf) return 0;
    char* p=buf;
    p = a3_put_i64(p, win); *p++ = '|';
    p = a3_put_str(p, type ? type : ""); *p++ = '|';
    p = a3_put_str(p, name ? name : ""); *p++ = '|';
    p = a3_put_str(p, field ? field : ""); *p++ = '|';
    p = a3_put_str(p, value ? value : ""); *p++ = '\n'; *p = 0;
    uint32_t size=(uint32_t)(p-buf);
    int ok=WriteFile(g_ctl_file,buf,size,&wrote,0) && wrote==size;
    if (buf!=line) a3_free(buf);
    return ok;
}

int64_t a3_ctl_state_end(void) {
    if (g_ctl_file) { CloseHandle(g_ctl_file); g_ctl_file = 0; }
    return 1;
}

static int a3_ctl_match(const char* line, int64_t win, const char* type, const char* name, const char* field, const char** out) {
    const char* p = line;
    int64_t w = a3_parse_i64(&p);
    const char* q;
    if (w != win) return 0;
    p = a3_skip_sep(p); q = p;
    while (*p && *p != '|') p++;
    if ((size_t)(p - q) != a3_strlen(type) || a3_strncmp(q, type, (size_t)(p - q)) != 0) return 0;
    if (*p == '|') p++;
    p = a3_skip_sep(p); q = p;
    while (*p && *p != '|') p++;
    if ((size_t)(p - q) != a3_strlen(name) || a3_strncmp(q, name, (size_t)(p - q)) != 0) return 0;
    if (*p == '|') p++;
    p = a3_skip_sep(p); q = p;
    while (*p && *p != '|') p++;
    if ((size_t)(p - q) != a3_strlen(field) || a3_strncmp(q, field, (size_t)(p - q)) != 0) return 0;
    if (*p == '|') p++;
    *out = p;
    return 1;
}

const char* a3_ctl_state_get(int64_t win, const char* type, const char* name, const char* field) {
    static char out[A3_CTL_VALUE_BYTES+1];
    char path[640];
    int64_t len = 0;
    const char* p;
    out[0] = 0;
    if (!g.state_path[0]) return out;
    if (!g_ctl_cache) {
        a3_strcpy(path, g.state_path);
        a3_strcat(path, ".ctl");
        g_ctl_cache = a3_read_file_bytes(path, &len);
        if (!g_ctl_cache || len <= 0) { if (g_ctl_cache) a3_free(g_ctl_cache); g_ctl_cache = 0; return out; }
    }
    p = g_ctl_cache;
    while (*p) {
        const char* line = p;
        const char* val = 0;
        while (*p && *p != '\n') p++;
        if (a3_ctl_match(line, win, type, name, field, &val)) {
            size_t n = 0;
            while (*val && *val != '\n' && n < sizeof(out) - 1) out[n++] = *val++;
            out[n] = 0;
            return out;
        }
        if (*p == '\n') p++;
    }
    return out;
}

int64_t a3_init(int64_t headless) {
    a3_reset(&g);
    g.main_index = -1;
    g.initialized = 1;
    g.headless = headless ? 1 : 0;
    a3_pending_reset();   // 首个窗口使用默认边框。
    {
        uint32_t sn = GetEnvironmentVariableA("AUI3_STATE", g.state_path, 512);
        if (sn > 0 && sn < 512) a3_load_state(g.state_path);
    }
    // DPI 感知必须早于任何窗口/DCs；render 线程会先 GetDC，故先设 DPI。
    if (!g.headless) {
        void* u = GetModuleHandleA("user32.dll");
        if (u) {
            typedef int (WINAPI *A3_PFN_SETDPI)(void*);
            A3_PFN_SETDPI p = (A3_PFN_SETDPI)GetProcAddress(u, "SetProcessDpiAwarenessContext");
            if (p) p((void*)(intptr_t)-4);   // PER_MONITOR_AWARE_V2
        }
    }
    a3_render_start();
    g.start_ms = a3_now_ms();
    a3_fonts_load_embedded();
    return 1;
}

int64_t a3_should_quit(void) { return g.quit ? 1 : 0; }
int64_t a3_render_active(void) { return g.render_thread ? 1 : 0; }

int64_t a3_shutdown(void) {
    int i;
    a3_render_stop();
    a3_ctl_state_end();
    a3_free(g_ctl_cache); g_ctl_cache=0;
    if (g_layout_proc) g_layout_proc(0);
    if (g_fx_proc) g_fx_proc(-1,0,0,0,0,0);
    if (g_glass_proc) g_glass_proc(-1,0,0);
    g_glass_mode=0;
    a3_graphics_reset();
    for (i = 0; i < A3_MAX_WINDOWS; i++) {
        if (g.wins[i].state != A3_ST_CLOSED && g.wins[i].pixels) {
            if (g.wins[i].composition && g_compose) g_compose(&g.wins[i].composition,0,0,0,0);
            if (g_access && g.wins[i].hwnd) g_access(g.wins[i].hwnd,4,0,0,0);
            a3_ulw_release(&g.wins[i]);
            a3_canvas_release_aux(&g.wins[i]);
            a3_ime_free(&g.wins[i]);
            a3_free(g.wins[i].pixels);
            g.wins[i].pixels = 0;
        }
    }
#ifdef _WIN32
    a3_fonts_free();
#endif
    a3_reset(&g);
    g.initialized = 0;
    return 1;
}

int64_t a3_limits(int64_t layers, int64_t wins, int64_t controls, int64_t texture, int64_t mem_mb) {
    if (layers > 0) g.limits_layers = (int32_t)layers;
    if (wins > 0) g.limits_windows = (int32_t)wins;
    if (controls > 0) g.limits_controls = (int32_t)controls;
    if (texture > 0) g.limits_texture = (int32_t)texture;
    if (mem_mb > 0) g.limits_mem_mb = (int32_t)mem_mb;
    return 1;
}

int64_t a3_set_strict(int64_t on) { g.strict = on ? 1 : 0; return 1; }
int64_t a3_set_debug(int64_t on) { g.debug = on ? 1 : 0; return 1; }

// 后端（G3 前：CPU 可用，GDI/GL 声明能力）
static void* g_a3b_dll = 0;
static int g_a3b_tried = 0;

static int a3_backend_dll_load(void) {
    if (g_a3b_tried) return g_a3b_dll ? 1 : 0;
    g_a3b_tried = 1;
    g_a3b_dll = (void*)LoadLibraryA("atl_aui3_backends.dll");
    if (!g_a3b_dll) {
        char dir[1024];
        char full[2048];
        if (a3_exe_dir(dir, (int)sizeof(dir))) {
            a3_strcpy(full, dir);
            a3_strcat(full, "\\atl_aui3_backends.dll");
            g_a3b_dll = (void*)LoadLibraryA(full);
        }
    }
    return g_a3b_dll ? 1 : 0;
}

static int a3_backend_dll_available(int64_t backend) {
    typedef int (*A3B_AVAIL)(int);
    A3B_AVAIL fn;
    if (!a3_backend_dll_load()) return 0;
    fn = (A3B_AVAIL)GetProcAddress((void*)g_a3b_dll, "a3b_available");
    return fn ? fn((int)backend) : 0;
}

static int a3_backend_present_external(A3Window* w) {
    typedef int (*A3B_PRESENT)(int, void*, int, int, int, int, const uint32_t*);
    A3B_PRESENT fn;
    if (!w || !w->hwnd || !w->pixels) return 0;
    if (!a3_backend_dll_load()) return 0;
    fn = (A3B_PRESENT)GetProcAddress((void*)g_a3b_dll, "a3b_present");
    if (!fn) return 0;
    return fn((int)w->backend, w->hwnd, w->client_w > 0 ? w->client_w : w->canvas_w,
              w->client_h > 0 ? w->client_h : w->canvas_h,
              w->canvas_w, w->canvas_h, (const uint32_t*)w->pixels);
}

static int a3_backend_read_pixel_ex(A3Window* w, int x, int y) {
    typedef int (*A3B_READ)(int, void*, int, int);
    A3B_READ fn;
    if (!w || !w->hwnd) return -1;
    if (!a3_backend_dll_load()) return -1;
    fn = (A3B_READ)GetProcAddress((void*)g_a3b_dll, "a3b_read_pixel");
    if (!fn) return -1;
    return fn((int)w->backend, w->hwnd, x, y);
}

int64_t a3_set_backend(int64_t backend) {
    if (backend != A3_BACKEND_AUTO && backend != A3_BACKEND_CPU &&
        backend != A3_BACKEND_GDI && backend != A3_BACKEND_GL &&
        backend != A3_BACKEND_VK && backend != A3_BACKEND_D3D &&
        backend != A3_BACKEND_D2D) {
        return a3_set_error(A3_E_BACKEND, "未知后端描述符");
    }
    if (backend == A3_BACKEND_GL) {
        if (!a3_gl_load()) return a3_set_error(A3_E_BACKEND, "opengl32.dll 不可用或缺少必要导出");
        g.backend_default = A3_BACKEND_GL;
        return 1;
    }
    if (backend == A3_BACKEND_VK || backend == A3_BACKEND_D3D || backend == A3_BACKEND_D2D) {
        if (!a3_backend_dll_available(backend)) {
            return a3_set_error(A3_E_BACKEND, "后端 DLL/设备不可用");
        }
        g.backend_default = (int32_t)backend;
        return 1;
    }
    g.backend_default = (int32_t)backend;
    if (backend == A3_BACKEND_AUTO) g.backend_default = A3_BACKEND_CPU;
    return 1;
}

int64_t a3_backend_cap(int64_t backend) {
    if (backend == A3_BACKEND_CPU) return 1;
    if (backend == A3_BACKEND_GDI) return 1;
    if (backend == A3_BACKEND_GL) return a3_gl_load() ? 1 : 0;
    if (backend == A3_BACKEND_VK || backend == A3_BACKEND_D3D || backend == A3_BACKEND_D2D) {
        return a3_backend_dll_available(backend) ? 1 : 0;
    }
    return 0;
}

const char* a3_backend_info(void) {
    a3_strcpy(g.info_buf, "name=AUI3-CPU;version=0.1;vendor=atlanage;renderer=software-argb;fallback=1;gl=");
    a3_strcat(g.info_buf, a3_gl_load() ? "1" : "0");
    a3_strcat(g.info_buf, ";gdi=1;cpu=1;d3d=");
    a3_strcat(g.info_buf, a3_backend_dll_available(A3_BACKEND_D3D) ? "1" : "0");
    a3_strcat(g.info_buf, ";d2d=");
    a3_strcat(g.info_buf, a3_backend_dll_available(A3_BACKEND_D2D) ? "1" : "0");
    a3_strcat(g.info_buf, ";vk=");
    a3_strcat(g.info_buf, a3_backend_dll_available(A3_BACKEND_VK) ? "1" : "0");
    return g.info_buf;
}

// 层 / 窗口
static int a3_win_index(int64_t id) {
    int i;
    if (id <= 0) return -1;
    for (i = 0; i < A3_MAX_WINDOWS; i++) {
        if (g.wins[i].state != A3_ST_CLOSED && g.wins[i].id == id) return i;
    }
    return -1;
}

static int a3_win_free_slot(void) {
    int i;
    for (i = 0; i < A3_MAX_WINDOWS; i++) {
        if (g.wins[i].state == A3_ST_CLOSED && g.wins[i].id == 0) return i;
    }
    return -1;
}

int64_t a3_layer(int64_t n) {
    if (n < 0 || n > A3_MAX_LAYERS) return a3_set_error(A3_E_LAYER_MISSING, "层号必须 0..16");
    if (g.pending.has_layer) return a3_set_error(A3_E_LAYER_DUP, "一个窗口怎么会有两个层级呢！");
    g.pending.has_layer = 1;
    g.pending.layer_no = (int32_t)n;
    return 1;
}

int64_t a3_sublayer(int64_t n) {
    if (n < 0 || n > A3_MAX_LAYERS) return a3_set_error(A3_E_LAYER_MISSING, "子层号必须 0..16");
    g.pending.has_layer = 1;
    g.pending.sublayer_no = (int32_t)n;
    return 1;
}

int64_t a3_set_parent(int64_t parent) {
    g.pending.parent_id = parent;
    return 1;
}

int64_t a3_independent(int64_t on) {
    g.pending.independent = on ? 1 : 0;
    return 1;
}

static void a3_pending_reset(void) {
    a3_memset(&g.pending, 0, sizeof(A3LayerCfg));
    g.pending.backend = A3_BACKEND_AUTO;
    g.pending.scale_mode = A3_SCALE_FIT;
    g.pending.topmost = A3_TOP_TOPMOST;
    g.pending.border = 1;
    g.pending.drag = 0;
    g.pending.fps = 60;
    g.pending.vsync = 1;
}

// G3 最小 Win32 窗口
static void a3_push_event(A3Window* w, int type, int key, int x, int y, int ch) {
    int next;
    uint8_t* e;
    if (!w) return;
    next = (w->ev_tail + 1) % A3_EVENT_SLOTS;
    if (next == w->ev_head) return;   // 队列满：丢弃新事件
    e = w->ev + (size_t)w->ev_tail * 32u;
    a3_memset(e, 0, 32);
    e[0] = (uint8_t)type;
    {
        int32_t v = (int32_t)key;
        a3_memcpy(e + 4, &v, 4);   // 完整 32 位键值：Ctrl+A/C/V 是 0x1001/0x1003/0x1016
    }
    {
        int32_t v = (int32_t)x;
        a3_memcpy(e + 8, &v, 4);
        v = (int32_t)y;
        a3_memcpy(e + 12, &v, 4);
        v = (int32_t)ch;
        a3_memcpy(e + 20, &v, 4);
    }
    w->ev_tail = next;
}

static int a3_queue_commit(A3Window* w, const char* text) {
    int slot=w->ev_tail, n=a3_strlen(text);
    if (n<1 || n>3072 || (slot+1)%A3_EVENT_SLOTS==w->ev_head) return 0;
    if (!w->ime_queue) w->ime_queue=(char**)a3_alloc(A3_EVENT_SLOTS*sizeof(char*));
    if (!w->ime_queue) return 0;
    char* copy=(char*)a3_alloc((size_t)n+1);
    if (!copy) return 0;
    a3_memcpy(copy,text,n+1);
    w->ime_queue[slot]=copy;
    a3_push_event(w,12,0,0,0,0);
    return 1;
}

static void a3_consume_event(A3Window* w, int poll) {
    a3_free(w->ime_polled); w->ime_polled=0;
    if (w->ime_queue) {
        char* text=w->ime_queue[w->ev_head];
        w->ime_queue[w->ev_head]=0;
        if (poll) w->ime_polled=text; else a3_free(text);
    }
    w->ev_head=(w->ev_head+1)%A3_EVENT_SLOTS;
}

// IME：组合串/提交串
typedef void* (WINAPI* A3_PFN_IMMGETCTX)(void*);
typedef int (WINAPI* A3_PFN_IMMRELCTX)(void*, void*);
typedef int (WINAPI* A3_PFN_IMMGETSTR)(void*, uint32_t, void*, uint32_t);
static void* g_imm32 = 0;
static A3_PFN_IMMGETCTX g_imm_getctx = 0;
static A3_PFN_IMMRELCTX g_imm_relctx = 0;
static A3_PFN_IMMGETSTR g_imm_getstr = 0;

static int a3_imm_load(void) {
    static int tried = 0;
    if (tried) return g_imm32 != 0;
    tried = 1;
    g_imm32 = LoadLibraryA("imm32.dll");
    if (!g_imm32) return 0;
    g_imm_getctx = (A3_PFN_IMMGETCTX)GetProcAddress(g_imm32, "ImmGetContext");
    g_imm_relctx = (A3_PFN_IMMRELCTX)GetProcAddress(g_imm32, "ImmReleaseContext");
    g_imm_getstr = (A3_PFN_IMMGETSTR)GetProcAddress(g_imm32, "ImmGetCompositionStringW");
    return g_imm_getctx && g_imm_relctx && g_imm_getstr;
}

static int a3_w_to_utf8(const uint16_t* w, int n, char* out, int cap) {
    int r;
    if (!out || cap <= 0) return 0;
    out[0] = 0;
    if (!w || n <= 0) return 0;
    r = WideCharToMultiByte(65001, 0, w, n, out, cap - 1, 0, 0);
    if (r < 0) r = 0;
    out[r] = 0;
    return r;
}

static int a3_ime_process(A3Window* w, uint32_t msg, uintptr_t wp, intptr_t lp) {
    void* hwnd = w ? w->hwnd : 0;
    void* himc;
    uint16_t wbuf[1024];
    char utf8[3073];
    int bytes, wlen, cur;
    (void)wp;
    if (!w || !hwnd) return 0;
    if (msg == A3_WM_IME_STARTCOMPOSITION) {
        w->ime_active = 1;
        w->ime_text[0] = 0;
        w->ime_cursor = 0;
        a3_push_event(w, 10, 0, 0, 0, 0);
        return 1;
    }
    if (msg == A3_WM_IME_ENDCOMPOSITION) {
        w->ime_active = 0;
        w->ime_text[0] = 0;
        w->ime_cursor = 0;
        a3_push_event(w, 11, 0, 0, 0, 0);
        return 1;
    }
    if (msg != A3_WM_IME_COMPOSITION || !a3_imm_load()) return 0;
    himc = g_imm_getctx(hwnd);
    if (!himc) return 0;
    if ((lp & A3_GCS_RESULTSTR) != 0) {
        bytes = g_imm_getstr(himc, A3_GCS_RESULTSTR, 0, 0);
        if (bytes > 0 && bytes <= (int)sizeof(wbuf) &&
            g_imm_getstr(himc, A3_GCS_RESULTSTR, wbuf, (uint32_t)bytes) == bytes) {
            wlen = bytes / 2;
            a3_w_to_utf8(wbuf, wlen, utf8, (int)sizeof(utf8));
            a3_queue_commit(w,utf8);
            w->ime_text[0]=0; w->ime_cursor=0;
        }
    }
    if ((lp & A3_GCS_COMPSTR) != 0) {
        bytes = g_imm_getstr(himc, A3_GCS_COMPSTR, 0, 0);
        if (bytes > 0 && bytes <= (int)sizeof(wbuf) &&
            g_imm_getstr(himc, A3_GCS_COMPSTR, wbuf, (uint32_t)bytes) == bytes) {
            wlen = bytes / 2;
            a3_w_to_utf8(wbuf, wlen, w->ime_text, (int)sizeof(w->ime_text));
            cur = (int)g_imm_getstr(himc, A3_GCS_CURSORPOS, 0, 0);
            w->ime_cursor=0;
            for (int j=0; j<cur && j<wlen; j++)
                if (wbuf[j]<0xdc00 || wbuf[j]>0xdfff) w->ime_cursor++;
            w->ime_active = 1;
            a3_push_event(w, 10, 0, 0, 0, 0);
        } else if (bytes == 0) {
            w->ime_text[0] = 0;
            w->ime_active = 1;
            a3_push_event(w, 10, 0, 0, 0, 0);
        }
    }
    g_imm_relctx(hwnd, himc);
    return 1;
}

static int32_t g_cursor_kind = 0;   // 0=箭头 1=文本 I 形
static void* g_cursor_handles[2] = {0, 0};

static void* a3_cursor_handle(int kind) {
    int idx = kind ? 1 : 0;
    if (!g_cursor_handles[idx]) {
        g_cursor_handles[idx] = LoadCursorA(0, (const char*)(intptr_t)(idx ? 32513 : 32512));
    }
    return g_cursor_handles[idx];
}

static void a3_apply_cursor(void) {
    typedef void* (WINAPI* A3_PFN_SETCURSOR)(void*);
    void* u = GetModuleHandleA("user32.dll");
    A3_PFN_SETCURSOR sc = u ? (A3_PFN_SETCURSOR)GetProcAddress(u, "SetCursor") : 0;
    void* h = a3_cursor_handle(g_cursor_kind);
    if (h && sc) sc(h);
}

static void a3_activate_window(A3Window* w) {
    void* u;
    typedef int (WINAPI* A3_PFN_WIN)(void*);
    A3_PFN_WIN sf, sk;
    if (!w || !w->hwnd) return;
    u = GetModuleHandleA("user32.dll");
    if (!u) return;
    sf = (A3_PFN_WIN)GetProcAddress(u, "SetForegroundWindow");
    sk = (A3_PFN_WIN)GetProcAddress(u, "SetFocus");
    if (sf) sf(w->hwnd);
    if (sk) sk(w->hwnd);
    w->focused = 1;
    g.focused_win = (int32_t)w->id;
}

static void a3_client_to_canvas(A3Window* w, int mx, int my, int* ox, int* oy) {
    int dx, dy, dw, dh;
    int ch = w->client_h > 0 ? w->client_h : w->canvas_h;
    int by;
    a3_scale_rect(w, &dx, &dy, &dw, &dh);
    if (dw <= 0) dw = 1;
    if (dh <= 0) dh = 1;
    by = ch - 1 - my;   // client top-down -> bottom-up
    *ox = (mx - dx) * w->canvas_w / dw;
    *oy = (by - dy) * w->canvas_h / dh;
    if (*ox < 0) *ox = 0;
    if (*oy < 0) *oy = 0;
    if (*ox >= w->canvas_w) *ox = w->canvas_w - 1;
    if (*oy >= w->canvas_h) *oy = w->canvas_h - 1;
}

// 按下时 SetCapture，抬起时 ReleaseCapture。
static void a3_mouse_capture(A3_HWND hwnd, int on) {
    typedef A3_HWND (WINAPI* A3_PFN_SC)(A3_HWND);
    typedef int (WINAPI* A3_PFN_RC)(void);
    void* u = (void*)GetModuleHandleA("user32.dll");
    if (!u) return;
    if (on) {
        A3_PFN_SC sc = (A3_PFN_SC)GetProcAddress(u, "SetCapture");
        if (sc) sc(hwnd);
    } else {
        A3_PFN_RC rc = (A3_PFN_RC)GetProcAddress(u, "ReleaseCapture");
        if (rc) rc();
    }
}

// UIA（UI Automation）桥接
// 边界划分（很重要）：
// AT 提供角色、名称和状态，原生层负责 COM 接口。
// C 侧能实现 COM，但看不到 AT 的对象模型。
// 角色/名称/启用状态推进来，C 侧把它们通过 IRawElementProviderSimple 暴露给系统。
// 子树遍历（GetFirstChild/GetNextSibling）留给后续。
// 动态加载 uiautomationcore.dll / oleaut32.dll，不增加任何静态导入（gdi32 仍是 0）。
#define A3_WM_GETOBJECT        0x003D
#define A3_UIA_ROOT            1              // UiaRootObjectId
#define A3_UIA_NAME            30005
#define A3_UIA_CONTROLTYPE     30003
#define A3_UIA_ISENABLED       30010
#define A3_UIA_HELPTEXT        30013
#define A3_UIA_FRAMEWORKID     30024
#define A3_UIA_AUTOMATIONID    30011
#define A3_UIA_BUTTON          50000
#define A3_UIA_TEXT            50020
#define A3_UIA_EDIT            50004
#define A3_UIA_CHECKBOX        50002
#define A3_UIA_COMBOBOX        50003
#define A3_UIA_LIST            50008
#define A3_UIA_SLIDER          50015
#define A3_UIA_PROGRESSBAR     50016
#define A3_UIA_SWITCH          50007   // UIA_ButtonControlTypeId 之外的自定义不太合适，用 Button 默认处理
#define A3_UIA_GROUP           50026
#define A3_UIA_IMAGE           50006
#define A3_UIA_PANE            50033

typedef struct {
    const void* vtbl;
    int32_t refs;
} A3UiaObj;

// 推送进来的语义（AT 侧算好）
static struct {
    int published;
    int64_t win;
    uint32_t control_type;
    int32_t enabled;
    char name[256];
    char help[256];
    char aid[64];
    int invokes;          // UIA Invoke 被调用过几次，等 AT 取走
} g_uia;

typedef void* (WINAPI *A3_PFN_SYSALLOCSTRING)(const uint16_t*);
typedef int   (WINAPI *A3_PFN_SYSFREE)(void*);
typedef intptr_t (WINAPI *A3_PFN_UIARETURN)(A3_HWND, uint32_t, void*, void*);
typedef intptr_t (WINAPI *A3_PFN_UIAHOST)(A3_HWND);

static A3_PFN_SYSALLOCSTRING g_uia_sysalloc;
static A3_PFN_SYSFREE g_uia_sysfree;
static A3_PFN_UIARETURN g_uia_return;
static A3_PFN_UIAHOST g_uia_host;
static int g_uia_tried;

static void a3_uia_load(void) {
    void* u;
    void* o;
    if (g_uia_tried) return;
    g_uia_tried = 1;
    u = (void*)LoadLibraryA("uiautomationcore.dll");
    if (u) {
        g_uia_return = (A3_PFN_UIARETURN)GetProcAddress(u, "UiaReturnRawElementProvider");
        g_uia_host = (A3_PFN_UIAHOST)GetProcAddress(u, "UiaHostProviderFromHwnd");
    }
    o = (void*)LoadLibraryA("oleaut32.dll");
    if (o) {
        g_uia_sysalloc = (A3_PFN_SYSALLOCSTRING)GetProcAddress(o, "SysAllocString");
        g_uia_sysfree = (A3_PFN_SYSFREE)GetProcAddress(o, "SysFreeString");
    }
}

// 把 UTF-8 转成 BSTR（UIA 要求）
static void* a3_uia_bstr(const char* s) {
    uint16_t w[300];
    int n = 0;
    if (!g_uia_sysalloc || !s) return 0;
    while (s[0] && n < 299) {
        unsigned cp = (unsigned char)s[0];
        if (cp < 0x80) { w[n++] = (uint16_t)cp; s += 1; }
        else if ((cp >> 5) == 0x6 && s[1]) {
            w[n++] = (uint16_t)(((cp & 0x1F) << 6) | ((unsigned char)s[1] & 0x3F));
            s += 2;
        } else if ((cp >> 4) == 0xE && s[1] && s[2]) {
            w[n++] = (uint16_t)(((cp & 0x0F) << 12) | (((unsigned char)s[1] & 0x3F) << 6)
                                | ((unsigned char)s[2] & 0x3F));
            s += 3;
        } else { w[n++] = '?'; s += 1; }
    }
    w[n] = 0;
    return g_uia_sysalloc(w);
}

// IRawElementProviderSimple vtable
static long WINAPI a3_uia_qi(A3UiaObj* self, const void* iid, void** out) {
    (void)iid;
    if (out) *out = self;
    return 0;
}
static uint32_t WINAPI a3_uia_addref(A3UiaObj* self) { self->refs++; return (uint32_t)self->refs; }
static uint32_t WINAPI a3_uia_release(A3UiaObj* self) {
    self->refs--;
    return (uint32_t)(self->refs > 0 ? self->refs : 0);
}
static long WINAPI a3_uia_options(A3UiaObj* self, int* opts) {
    (void)self;
    if (opts) *opts = 1;                  // ProviderOptions_ServerSideProvider
    return 0;
}
static long WINAPI a3_uia_inv_qi(A3UiaObj* self, const void* iid, void** out) {
    (void)iid;
    if (out) *out = self;
    return 0;
}
static uint32_t WINAPI a3_uia_inv_addref(A3UiaObj* self) { self->refs++; return (uint32_t)self->refs; }
static uint32_t WINAPI a3_uia_inv_release(A3UiaObj* self) {
    self->refs--;
    return (uint32_t)(self->refs > 0 ? self->refs : 0);
}
static long WINAPI a3_uia_inv_invoke(A3UiaObj* self) {
    (void)self;
    g_uia.invokes++;
    return 0;
}
static const void* a3_uia_inv_vtbl[4] = {
    (const void*)a3_uia_inv_qi, (const void*)a3_uia_inv_addref,
    (const void*)a3_uia_inv_release, (const void*)a3_uia_inv_invoke
};
static A3UiaObj g_uia_inv_obj = { (const void*)a3_uia_inv_vtbl, 1 };

// UIA 子树（IRawElementProviderFragment）
// 按先序遍历构建无障碍元素树。
// 每个元素带一个 depth；C 侧用 depth 现算父子兄弟：
// parent(i)      = 最小的 j<i 且 depth[j] == depth[i]-1
// firstChild(i)  = i+1，且 depth[i+1] == depth[i]+1
// nextSibling(i) = 最小的 j>i 且 depth[j] == depth[i]
// 元素上限 64，扫描 O(n)，够用且没有额外数据结构。
#define A3_UIA_MAX_ELEMS 64

static A3UiaElem g_uia_elems[A3_UIA_MAX_ELEMS];
static A3UiaAction g_uia_action;
static int g_uia_nelem;
static int g_uia_building;

static void a3_uia_copy(char* dst, const char* src, int cap) {
    int i = 0;
    if (!dst || cap <= 0) return;
    if (src) { while (src[i] && i < cap - 1) { dst[i] = src[i]; i++; } }
    dst[i] = 0;
}

int64_t a3_uia_tree_begin(void) {
    g_uia_nelem = 0;
    g_uia_building = 1;
    return 1;
}

int64_t a3_uia_tree_add(int64_t depth, int64_t type, const char* name, int64_t enabled,
                        const char* help, const char* aid,
                        int64_t x, int64_t y, int64_t w, int64_t h) {
    A3UiaElem* e;
    if (g_uia_nelem >= A3_UIA_MAX_ELEMS) return -1;
    e = &g_uia_elems[g_uia_nelem];
    a3_memset(e,0,sizeof(*e));
    e->depth = (int32_t)depth;
    e->type = (int32_t)type;
    e->enabled = (int32_t)enabled;
    e->x = (int32_t)x; e->y = (int32_t)y; e->w = (int32_t)w; e->h = (int32_t)h;
    a3_uia_copy(e->name, name, 128);
    a3_uia_copy(e->help, help, 64);
    a3_uia_copy(e->aid, aid, 32);
    g_uia_nelem++;
    return g_uia_nelem - 1;
}

int64_t a3_uia_tree_commit(void) {
    g_uia_building = 0;
    return g_uia_nelem;
}

int64_t a3_uia_tree_count(void) { return g_uia_nelem; }

// 树导航（供 COM 与测试共用同一套算法）
static int a3_uia_parent_of(int i) {
    int d, j;
    if (i < 0 || i >= g_uia_nelem) return -1;
    d = g_uia_elems[i].depth;
    if (d <= 0) return -1;
    for (j = i - 1; j >= 0; j--) {
        if (g_uia_elems[j].depth == d - 1) return j;
    }
    return -1;
}

static int a3_uia_first_child_of(int i) {
    int d;
    if (i < 0) {                       // -1 = 根：第一个 depth==0 的元素
        if (g_uia_nelem > 0 && g_uia_elems[0].depth == 0) return 0;
        return -1;
    }
    if (i + 1 < g_uia_nelem && g_uia_elems[i + 1].depth == g_uia_elems[i].depth + 1) return i + 1;
    return -1;
}

static int a3_uia_next_sibling_of(int i) {
    int d, j;
    if (i < 0 || i >= g_uia_nelem) return -1;
    d = g_uia_elems[i].depth;
    for (j = i + 1; j < g_uia_nelem; j++) {
        if (g_uia_elems[j].depth < d) return -1;      // 出了父节点范围
        if (g_uia_elems[j].depth == d) return j;
    }
    return -1;
}

int64_t a3_uia_nav_first_child(int64_t idx) { return a3_uia_first_child_of((int)idx); }
int64_t a3_uia_nav_next_sibling(int64_t idx) { return a3_uia_next_sibling_of((int)idx); }
int64_t a3_uia_nav_parent(int64_t idx) { return a3_uia_parent_of((int)idx); }
const char* a3_uia_elem_name(int64_t idx) {
    if (idx < 0 || idx >= g_uia_nelem) return "";
    return g_uia_elems[idx].name;
}
int64_t a3_uia_elem_type(int64_t idx) {
    if (idx < 0 || idx >= g_uia_nelem) return -1;
    return g_uia_elems[idx].type;
}
int64_t a3_uia_elem_rect(int64_t idx) {
    if (idx < 0 || idx >= g_uia_nelem) return 0;
    return ((int64_t)g_uia_elems[idx].x << 48) | ((int64_t)(g_uia_elems[idx].y & 0xFFFF) << 32)
         | ((int64_t)(g_uia_elems[idx].w & 0xFFFF) << 16) | (int64_t)(g_uia_elems[idx].h & 0xFFFF);
}
// 树上的元素对象：带 index 的 provider（14 槽 vtable = Simple 7 + Fragment 7）
typedef struct {
    const void* vtbl;
    int32_t refs;
    int32_t index;            // -1 = 根（窗口本身）
} A3UiaElemObj;

static A3UiaElemObj g_uia_eobjs[A3_UIA_MAX_ELEMS];

static long WINAPI a3_uia_e_qi(A3UiaElemObj* s, const void* iid, void** out) {
    (void)iid;
    if (out) *out = s;
    return 0;
}
static uint32_t WINAPI a3_uia_e_addref(A3UiaElemObj* s) { s->refs++; return (uint32_t)s->refs; }
static uint32_t WINAPI a3_uia_e_release(A3UiaElemObj* s) {
    s->refs--;
    return (uint32_t)(s->refs > 0 ? s->refs : 0);
}
static long WINAPI a3_uia_e_options(A3UiaElemObj* s, int* o) {
    (void)s;
    if (o) *o = 1;
    return 0;
}
static long WINAPI a3_uia_e_pattern(A3UiaElemObj* s, int pid, void** out) {
    (void)s;
    if (!out) return -2147467261;
    if (pid == 10000) { *out = &g_uia_inv_obj; return 0; }   // 元素都允许 Invoke（简化）
    *out = 0;
    return 0;
}
static long WINAPI a3_uia_e_prop(A3UiaElemObj* s, int pid, void** out) {
    const A3UiaElem* e;
    if (!out) return -2147467261;
    *out = 0;
    if (s->index < 0 || s->index >= g_uia_nelem) {
        // 根：沿用 publish() 进来的窗口语义
        if (!g_uia.published) return 0;
        if (pid == A3_UIA_NAME) { *out = a3_uia_bstr(g_uia.name); return 0; }
        if (pid == A3_UIA_FRAMEWORKID) { *out = a3_uia_bstr("Atlanage.AUI3"); return 0; }
        return 0;
    }
    e = &g_uia_elems[s->index];
    if (pid == A3_UIA_NAME) { *out = a3_uia_bstr(e->name); return 0; }
    if (pid == A3_UIA_HELPTEXT) { *out = a3_uia_bstr(e->help); return 0; }
    if (pid == A3_UIA_AUTOMATIONID) { *out = a3_uia_bstr(e->aid); return 0; }
    if (pid == A3_UIA_FRAMEWORKID) { *out = a3_uia_bstr("Atlanage.AUI3"); return 0; }
    if (pid == A3_UIA_CONTROLTYPE || pid == A3_UIA_ISENABLED) {
        int* v = (int*)out;
        v[0] = 3;   // VT_I4
        v[1] = (pid == A3_UIA_CONTROLTYPE) ? (int)e->type : (e->enabled ? 1 : 0);
        return 0;
    }
    return 0;
}
static long WINAPI a3_uia_e_host(A3UiaElemObj* s, void** out) {
    (void)s;
    if (out) *out = 0;
    return 0;
}
// IRawElementProviderFragment
static long WINAPI a3_uia_e_navigate(A3UiaElemObj* s, int dir, void** out) {
    int t = -1;
    if (!out) return -2147467261;
    *out = 0;
    if (dir == 3) t = a3_uia_first_child_of(s->index);        // FirstChild
    else if (dir == 4) t = a3_uia_next_sibling_of(s->index);  // NextSibling
    else if (dir == 7) t = a3_uia_parent_of(s->index);        // Parent
    else if (dir == 6) t = -1;                                // Root：返回根对象
    if (dir == 6) { *out = &g_uia_eobjs[A3_UIA_MAX_ELEMS - 1]; return 0; }
    if (t < 0) return 0;
    *out = &g_uia_eobjs[t];
    return 0;
}
static long WINAPI a3_uia_e_runtimeid(A3UiaElemObj* s, void** out) {
    static int rid[2];
    rid[0] = 42;
    rid[1] = s->index;
    if (out) *out = rid;      // 简化：直接给一个安全数组
    return 0;
}
static long WINAPI a3_uia_e_rect(A3UiaElemObj* s, int* out) {
    if (!out) return -2147467261;
    if (s->index < 0 || s->index >= g_uia_nelem) { out[0]=out[1]=out[2]=out[3]=0; return 0; }
    out[0] = g_uia_elems[s->index].x;
    out[1] = g_uia_elems[s->index].y;
    out[2] = g_uia_elems[s->index].w;
    out[3] = g_uia_elems[s->index].h;
    return 0;
}
static long WINAPI a3_uia_e_fragroot(A3UiaElemObj* s, void** out) {
    (void)s;
    if (out) *out = &g_uia_eobjs[A3_UIA_MAX_ELEMS - 1];
    return 0;
}
static long WINAPI a3_uia_e_embedded(A3UiaElemObj* s, void** out) {
    (void)s;
    if (out) *out = 0;
    return 0;
}
static long WINAPI a3_uia_e_firstchild(A3UiaElemObj* s, void** out) {
    int t = a3_uia_first_child_of(s->index);
    if (out) *out = (t < 0) ? 0 : &g_uia_eobjs[t];
    return 0;
}
static long WINAPI a3_uia_e_nextsibling(A3UiaElemObj* s, void** out) {
    int t = a3_uia_next_sibling_of(s->index);
    if (out) *out = (t < 0) ? 0 : &g_uia_eobjs[t];
    return 0;
}

static const void* a3_uia_evtbl[14] = {
    (const void*)a3_uia_e_qi, (const void*)a3_uia_e_addref, (const void*)a3_uia_e_release,
    (const void*)a3_uia_e_options, (const void*)a3_uia_e_pattern, (const void*)a3_uia_e_prop,
    (const void*)a3_uia_e_host,
    (const void*)a3_uia_e_navigate, (const void*)a3_uia_e_runtimeid, (const void*)a3_uia_e_rect,
    (const void*)a3_uia_e_fragroot, (const void*)a3_uia_e_embedded,
    (const void*)a3_uia_e_firstchild, (const void*)a3_uia_e_nextsibling
};

static void a3_uia_eobjs_init(void) {
    int i;
    for (i = 0; i < A3_UIA_MAX_ELEMS; i++) {
        g_uia_eobjs[i].vtbl = (const void*)a3_uia_evtbl;
        g_uia_eobjs[i].refs = 1;
        g_uia_eobjs[i].index = (i == A3_UIA_MAX_ELEMS - 1) ? -1 : i;
    }
}

// 测试/诊断：通过 COM vtable 从根走一遍先序遍历，返回走到的元素数。
// 若结果等于 tree_count()，说明 GetFirstChild/GetNextSibling 真的能遍历。
int64_t a3_uia_com_walk_count(void) {
    A3UiaElemObj* cur;
    A3UiaElemObj* c;
    int count = 0;
    a3_uia_eobjs_init();
    c = 0;
    a3_uia_e_firstchild(&g_uia_eobjs[A3_UIA_MAX_ELEMS - 1], (void**)&c);
    while (c && count < A3_UIA_MAX_ELEMS) {
        count++;
        cur = c;
        // 有子就下去，否则找下一个兄弟
        {
            A3UiaElemObj* k = 0;
            a3_uia_e_firstchild(cur, (void**)&k);
            while (k) {
                count++;
                {
                    A3UiaElemObj* s2 = 0;
                    a3_uia_e_nextsibling(k, (void**)&s2);
                    k = s2;
                }
                if (count > A3_UIA_MAX_ELEMS) break;
            }
        }
        {
            A3UiaElemObj* nx = 0;
            a3_uia_e_nextsibling(cur, (void**)&nx);
            c = nx;
        }
    }
    return count;
}
// AT 侧取走待处理的 invoke（返回次数并清零）
int64_t a3_uia_take_invokes(void) {
    int n = g_uia.invokes;
    g_uia.invokes = 0;
    return (int64_t)n;
}


static long WINAPI a3_uia_pattern(A3UiaObj* self, int pattern_id, void** out) {
    (void)self;
    if (!out) return -2147467261;
    // 按钮类控件支持 Invoke（自动化可以"按"它）；其余模式 v1 不做
    if (pattern_id == 10000 && g_uia.published && g_uia.enabled) {   // UIA_InvokePatternId
        *out = &g_uia_inv_obj;
        return 0;
    }
    *out = 0;
    return 0;
}
static long WINAPI a3_uia_prop(A3UiaObj* self, int prop_id, void** out) {
    (void)self;
    if (!out) return -2147467261;         // E_POINTER
    *out = 0;
    if (!g_uia.published) return 0;
    if (prop_id == A3_UIA_NAME) { *out = a3_uia_bstr(g_uia.name); return 0; }
    if (prop_id == A3_UIA_HELPTEXT) { *out = a3_uia_bstr(g_uia.help); return 0; }
    if (prop_id == A3_UIA_FRAMEWORKID) { *out = a3_uia_bstr("Atlanage.AUI3"); return 0; }
    if (prop_id == A3_UIA_AUTOMATIONID) { *out = a3_uia_bstr(g_uia.aid); return 0; }
    // 数值型：用 VT_I4（放在 out 指向的内存里，前 8 字节是 VARIANT 的 vt）
    if (prop_id == A3_UIA_CONTROLTYPE || prop_id == A3_UIA_ISENABLED) {
        int* v = (int*)out;
        v[0] = 3;                          // VT_I4
        v[1] = (prop_id == A3_UIA_CONTROLTYPE) ? (int)g_uia.control_type
                                               : (g_uia.enabled ? 1 : 0);
        return 0;
    }
    return 0;
}
static long WINAPI a3_uia_hostprov(A3UiaObj* self, void** out) {
    (void)self;
    if (out) *out = 0;                     // 由 UIA 自己补宿主 provider
    return 0;
}

static const void* a3_uia_vtbl[7] = {    (const void*)a3_uia_qi, (const void*)a3_uia_addref, (const void*)a3_uia_release,
    (const void*)a3_uia_options, (const void*)a3_uia_pattern, (const void*)a3_uia_prop,
    (const void*)a3_uia_hostprov
};
static A3UiaObj g_uia_obj = { (const void*)a3_uia_vtbl, 1 };

int64_t a3_uia_probe_invoke(void) {
    void* p = 0;
    a3_uia_pattern(&g_uia_obj, 10000, &p);
    if (!p) return -1;
    return a3_uia_inv_invoke((A3UiaObj*)p);
}


// AT 侧把语义推进来。control_type 用 UIA 的 ControlTypeId；enabled 0/1。
int64_t a3_uia_publish(int64_t win, int64_t control_type, const char* name,
                       int64_t enabled, const char* help, const char* aid) {
    int i = 0;
    g_uia.win = win;
    g_uia.control_type = (uint32_t)control_type;
    g_uia.enabled = (int32_t)enabled;
    g_uia.name[0] = 0;
    g_uia.help[0] = 0;
    g_uia.aid[0] = 0;
    if (name) { while (name[i] && i < 255) { g_uia.name[i] = name[i]; i++; } g_uia.name[i] = 0; }
    i = 0;
    if (help) { while (help[i] && i < 255) { g_uia.help[i] = help[i]; i++; } g_uia.help[i] = 0; }
    i = 0;
    if (aid) { while (aid[i] && i < 63) { g_uia.aid[i] = aid[i]; i++; } g_uia.aid[i] = 0; }
    g_uia.published = 1;
    return 1;
}

// 测试用：直接调 GetPropertyValue，返回字符串型属性的 UTF-8（静态缓冲）
// 数值型属性走 a3_uia_probe_int。
static char g_uia_probe_buf[512];
const char* a3_uia_probe_str(int64_t prop_id) {
    void* v = 0;
    int n = 0;
    a3_uia_load();
    a3_uia_prop(&g_uia_obj, (int)prop_id, &v);
    if (!v) { g_uia_probe_buf[0] = 0; return g_uia_probe_buf; }
    if (prop_id != A3_UIA_CONTROLTYPE && prop_id != A3_UIA_ISENABLED) {
        // v 是 BSTR：按长度前缀读（SysAllocString 的 4 字节长度在指针前面）。
        // BSTR 按显式长度读取。
        const uint16_t* w = (const uint16_t*)v;
        int blen = *((const int*)v - 1);
        int i = 0;
        if (blen < 0) blen = 0;
        if (blen > 400) blen = 400;
        while (i < blen) {
            unsigned cp = w[i];
            i++;
            if (cp < 0x80) { g_uia_probe_buf[n] = (char)cp; n++; }
            else if (cp < 0x800) {
                g_uia_probe_buf[n] = (char)(0xC0 | (cp >> 6)); n++;
                g_uia_probe_buf[n] = (char)(0x80 | (cp & 0x3F)); n++;
            } else {
                g_uia_probe_buf[n] = (char)(0xE0 | (cp >> 12)); n++;
                g_uia_probe_buf[n] = (char)(0x80 | ((cp >> 6) & 0x3F)); n++;
                g_uia_probe_buf[n] = (char)(0x80 | (cp & 0x3F)); n++;
            }
            if (n > 495) break;
        }
        g_uia_probe_buf[n] = 0;
        if (g_uia_sysfree) g_uia_sysfree(v);
    } else {
        g_uia_probe_buf[0] = 0;
    }
    return g_uia_probe_buf;
}

const char* a3_uia_probe_raw(void) { return g_uia.name; }

// 测试用：数值型属性
int64_t a3_uia_probe_int(int64_t prop_id) {
    int v[4];
    v[0] = 0; v[1] = 0; v[2] = 0; v[3] = 0;
    a3_uia_prop(&g_uia_obj, (int)prop_id, (void**)v);
    return (int64_t)v[1];
}

static int a3_access_publish(int64_t win) {
    static A3UiaElem screen[A3_UIA_MAX_ELEMS];
    int i = a3_win_index(win), dx, dy, dw, dh;
    if (i < 0 || !g.wins[i].hwnd) return 0;
    if (!g_access && a3_backend_dll_load()) g_access = (A3Access)GetProcAddress(g_a3b_dll,"a3b_access");
    if (!g_access) return 0;
    A3Window* w = &g.wins[i];
    A3_POINT origin = {0,0};
    if (!ClientToScreen(w->hwnd,&origin)) return 0;
    a3_scale_rect(w,&dx,&dy,&dw,&dh);
    for (int k=0; k<g_uia_nelem; ++k) {
        A3UiaElem* e = &screen[k];
        a3_memcpy(e,&g_uia_elems[k],sizeof(*e));
        e->x = origin.x + dx + (int64_t)e->x * dw / w->canvas_w;
        e->y = origin.y + w->client_h - dy - ((int64_t)e->y + e->h)*dh/w->canvas_h;
        e->w = (int64_t)e->w*dw/w->canvas_w;
        e->h = (int64_t)e->h*dh/w->canvas_h;
    }
    return (int)g_access(w->hwnd,1,g_uia_nelem,0,screen);
}
static intptr_t WINAPI a3_wndproc(A3_HWND hwnd, uint32_t msg, uintptr_t wp, intptr_t lp) {
    int i;
    A3Window* w = 0;
    for (i = 0; i < A3_MAX_WINDOWS; i++) {
        if (g.wins[i].hwnd == hwnd) { w = &g.wins[i]; break; }
    }
    if (msg == A3_WM_GETOBJECT) {
        intptr_t r = g_access ? g_access(hwnd,3,wp,lp,0) : 0;
        if (r) return r;
        return a3_default_w(hwnd, (uint32_t)msg, wp, lp);
    }
    if (msg == A3_WM_NCHITTEST) {
        A3_POINT pt;
        int cx, cy;
        if (!w) return a3_default_w(hwnd, (uint32_t)msg, wp, lp);
        if (w->passthrough) return A3_HTTRANSPARENT;
        if (w->border) return a3_default_w(hwnd, (uint32_t)msg, wp, lp);
        pt.x = (int32_t)(int16_t)(lp & 0xFFFF);
        pt.y = (int32_t)(int16_t)((lp >> 16) & 0xFFFF);
        ScreenToClient(hwnd, &pt);
        a3_client_to_canvas(w, pt.x, pt.y, &cx, &cy);
        if (a3_read_pixel_a(w->id, cx, cy) <= 0) return A3_HTTRANSPARENT;
        return A3_HTCLIENT;
    }
    if (msg == A3_WM_DPICHANGED && w) {
        uint32_t d = (uint32_t)((wp >> 16) & 0xFFFF);
        if (d >= 72 && d <= 480) w->dpi = (int32_t)d;
        // 系统给出的是外框坐标。MoveWindow 产生 WM_SIZE，由原有映射更新客户区。
        if (lp && !w->fullscreen) {
            A3_RECT* suggested = (A3_RECT*)lp;
            MoveWindow(hwnd,suggested->left,suggested->top,suggested->right-suggested->left,
                       suggested->bottom-suggested->top,1);
        }
        return 0;
    }
    if (msg == A3_WM_ERASEBKGND) return 1;
    if (msg == A3_WM_PAINT) {
        A3_PAINTSTRUCT ps;
        void* dc;
        a3_memset(&ps, 0, sizeof(ps));
        dc = BeginPaint(hwnd, &ps);
        (void)dc;
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == A3_WM_CLOSE) { DestroyWindow(hwnd); return 0; }
    if (msg == A3_WM_DESTROY) {
        if (w) {
            if (g.render_lock) EnterCriticalSection((A3_CS*)g.render_lock);
            if (w->modal && w->owner_id > 0) {
                int oi = a3_win_index(w->owner_id);
                if (oi >= 0 && g.wins[oi].hwnd) {
                    void* u = GetModuleHandleA("user32.dll");
                    typedef int (WINAPI* A3_PFN_ENABLE2)(void*, int);
                    A3_PFN_ENABLE2 en = u ? (A3_PFN_ENABLE2)GetProcAddress(u, "EnableWindow") : 0;
                    if (en) en((void*)g.wins[oi].hwnd, 1);
                }
                w->modal = 0;
            }
            a3_gl_release(w);
            if (g_access) g_access(hwnd,4,0,0,0);
            w->hwnd = 0;
            if (w->composition && g_compose) g_compose(&w->composition,0,0,0,0);
            a3_ulw_release(w);
            a3_canvas_release_aux(w);
            a3_ime_free(w);
            if (w->pixels) { a3_free(w->pixels); w->pixels = 0; }
            if (g.win_count > 0) g.win_count--;
            w->state = A3_ST_CLOSED;
            w->id = 0;
            w->visible = 0;
            if (g.main_index == i) g.main_index = -1;
            if (g.render_lock) LeaveCriticalSection((A3_CS*)g.render_lock);
        }
        g.quit = 1;
        for (i = 0; i < A3_MAX_WINDOWS; i++) {
            if (g.wins[i].state != A3_ST_CLOSED && g.wins[i].visible) {
                g.quit = 0;
                break;
            }
        }
        if (g.state_path[0]) a3_save_state(g.state_path);
        return 0;
    }
    if (msg == 0x0021u) return 1;   // WM_MOUSEACTIVATE: MA_ACTIVATE
    if (msg == 0x0020u) {           // WM_SETCURSOR
        a3_apply_cursor();
        return 1;
    }
    if (msg == A3_WM_MOVE && w) {   // 拖动/系统移动后同步位置，否则 ULW 下一帧会把窗口拉回
        w->pos_x = (int32_t)(int16_t)(lp & 0xFFFF);
        w->pos_y = (int32_t)(int16_t)((lp >> 16) & 0xFFFF);
        a3_update_child_regions(w->id);
        return 0;
    }
    if (msg == A3_WM_HOTKEY && w) {
        a3_push_event(w, A3_EV_HOTKEY, (int)wp, 0, 0, 0);
        return 0;
    }
    if (msg == A3_WM_SIZE && w) {   // 最大化/缩放后按实际 client 重新映射/呈现
        // 不在消息栈上重入呈现；DIB/交换链的扩缩只由下一帧执行。
        if (wp == 1) return 0; // SIZE_MINIMIZED
        if (g.render_lock) EnterCriticalSection((A3_CS*)g.render_lock);
        w->client_w = (int32_t)(lp & 0xFFFF);
        w->client_h = (int32_t)((lp >> 16) & 0xFFFF);
        if (w->client_w <= 0) w->client_w = w->canvas_w;
        if (w->client_h <= 0) w->client_h = w->canvas_h;
        w->phys_w = w->client_w;
        w->phys_h = w->client_h;
        w->dirty = 1;
        if (g.render_lock) LeaveCriticalSection((A3_CS*)g.render_lock);
        a3_update_child_regions(w->id);
        return 0;
    }
    if (w) {
        int mx = (int)(int16_t)(lp & 0xFFFF);
        int my = (int)(int16_t)((lp >> 16) & 0xFFFF);
        // Windows 8+：主触点与笔共享既有命中/拖动/抬起状态机。处理后直接
        // 返回，避免 DefWindowProc 再提升成鼠标事件，导致一次触摸切换两次。
        if (msg >= A3_WM_POINTERUPDATE && msg <= A3_WM_POINTERUP) {
            typedef int (WINAPI* PointerType)(uint32_t,uint32_t*);
            static PointerType pointer_type;
            if (!pointer_type) pointer_type=(PointerType)GetProcAddress(GetModuleHandleA("user32.dll"),"GetPointerType");
            uint32_t kind=0, id=(uint32_t)(wp & 0xffff), flags=(uint32_t)(wp>>16);
            if (pointer_type && pointer_type(id,&kind) && (kind==2 || kind==3)) {
                if (!(flags & 0x2000u)) return 0;
                A3_POINT pt={mx,my};
                int px,py;
                if (!ScreenToClient(hwnd,&pt)) return 0;
                a3_client_to_canvas(w,pt.x,pt.y,&px,&py);
                int event = msg==A3_WM_POINTERDOWN ? 3 : (msg==A3_WM_POINTERUP ? 4 : 2);
                if (flags & 0x8000u) { event=4; px=-1; py=-1; }
                if (event==3) a3_activate_window(w);
                a3_push_event(w,event,event==2 ? 0 : 1,px,py,(int)((kind<<16)|id));
                return 0;
            }
        }
        if (msg == A3_WM_MOUSEWHEEL) {
            // 滚轮：wp 高字为带符号 delta（一格 120），lParam 是屏幕坐标，先换算到画布坐标。
            int delta = (int)(int16_t)((wp >> 16) & 0xFFFF);
            A3_POINT spt;
            int wcx, wcy;
            spt.x = (int)(int16_t)(lp & 0xFFFF);
            spt.y = (int)(int16_t)((lp >> 16) & 0xFFFF);
            ScreenToClient(hwnd, &spt);
            a3_client_to_canvas(w, spt.x, spt.y, &wcx, &wcy);
            a3_push_event(w, 5, 0, wcx, wcy, delta);
            return 0;
        }
        if (msg == A3_WM_IME_STARTCOMPOSITION || msg == A3_WM_IME_ENDCOMPOSITION ||
            msg == A3_WM_IME_COMPOSITION) {
            return a3_ime_process(w, msg, wp, lp);
        }
        if (msg == A3_WM_LBUTTONDOWN) a3_activate_window(w);
        int cx, cy;
        a3_client_to_canvas(w, mx, my, &cx, &cy);
        if (msg == A3_WM_MOUSEMOVE) a3_push_event(w, 2, 0, cx, cy, 0);
        else if (msg == A3_WM_LBUTTONDOWN || msg == A3_WM_RBUTTONDOWN) {
            a3_mouse_capture(hwnd, 1);
            w->captured_button = msg == A3_WM_LBUTTONDOWN ? 1 : 2;
            a3_push_event(w, 3, w->captured_button, cx, cy, 0);
        } else if (msg == A3_WM_LBUTTONUP || msg == A3_WM_RBUTTONUP) {
            w->captured_button = 0; // ReleaseCapture 也会同步发送 WM_CAPTURECHANGED。
            a3_mouse_capture(hwnd, 0);
            a3_push_event(w, 4, msg == A3_WM_LBUTTONUP ? 1 : 2, cx, cy, 0);
        } else if (msg == A3_WM_CAPTURECHANGED && w->captured_button) {
            a3_push_event(w, 4, w->captured_button, -1, -1, 0);
            w->captured_button = 0;
        }
        // 退格/回车/Tab/Esc 只走 KEYDOWN；否则 Windows 的 TranslateMessage 还会
        // 产生 WM_CHAR(8/13/9/27)，把它当字符插入就会出现“退格删了又插回控制符”。
        else if (msg == A3_WM_CHAR || msg == A3_WM_IME_CHAR) {
            unsigned cp = (unsigned)wp;
            if (cp >= 0xD800 && cp <= 0xDBFF) { w->pending_surrogate = (uint16_t)cp; return 0; }
            if (cp >= 0xDC00 && cp <= 0xDFFF) {
                if (!w->pending_surrogate) return 0;
                cp = 0x10000 + ((w->pending_surrogate - 0xD800) << 10) + cp - 0xDC00;
            }
            w->pending_surrogate = 0;
            if (cp >= 32 && cp <= 0x10FFFF) a3_push_event(w, 8, 0, 0, 0, (int)cp);
            return 0;
        }
        else if (msg == A3_WM_KEYDOWN) {
            int kk = (int)wp;
            if ((GetKeyState(0x11) & 0x8000) != 0) {
                if (kk == 0x41) kk = 0x1001;       // Ctrl+A
                else if (kk == 0x43) kk = 0x1003;  // Ctrl+C
                else if (kk == 0x56) kk = 0x1016;  // Ctrl+V
                else if (kk == 0x58) kk = 0x1018;  // Ctrl+X
                else if (kk == 0x59) kk = 0x1019;  // Ctrl+Y
                else if (kk == 0x5A) kk = (GetKeyState(0x10) & 0x8000) ? 0x1019 : 0x101A;
            }
            a3_push_event(w, 1, kk, 0, 0, 0);
        }
        else if (msg == A3_WM_KEYUP) a3_push_event(w, 9, (int)wp, 0, 0, 0);
    }
    return a3_default_w(hwnd, (uint32_t)msg, wp, lp);
}

static int a3_register_class(void) {
    A3_WNDCLASSEXW wc;
    static uint16_t classname[64];
    static int registered;
    if (g.class_registered) return 1;
    void* user = GetModuleHandleA("user32.dll");
    if (!user) return 0;
    a3_register_w = (void*)GetProcAddress(user,"RegisterClassExW");
    a3_default_w = (void*)GetProcAddress(user,"DefWindowProcW");
    a3_peek_w = (void*)GetProcAddress(user,"PeekMessageW");
    a3_dispatch_w = (void*)GetProcAddress(user,"DispatchMessageW");
    if (!a3_register_w || !a3_default_w || !a3_peek_w || !a3_dispatch_w) return 0;
    a3_memset(&wc, 0, sizeof(wc));
    wc.cbSize = (uint32_t)sizeof(wc);
    wc.style = 0x0002 | 0x0001;   // CS_HREDRAW | CS_VREDRAW
    wc.lpfnWndProc = a3_wndproc;
    wc.hInstance = GetModuleHandleA(0);
    wc.hCursor = LoadCursorA(0, (const char*)(intptr_t)32512); // IDC_ARROW
    a3_utf8_to_w("AtlanageAUI3",classname,64);
    wc.lpszClassName = classname;
    if (!registered && !a3_register_w(&wc)) return 0;
    registered = 1;
    g.class_registered = 1;
    g.hinstance = wc.hInstance;
    return 1;
}

static A3_HWND a3_create_hwnd(A3Window* win, int pw, int ph, const char* title) {
    uint32_t style;
    A3_HWND h;
    uint16_t wtitle[256];
    uint16_t wclass[64];
    int ow = pw;
    int oh = ph;
    A3_RECT cr;
    if (!a3_register_class()) return 0;
    style = win->border ? A3_WS_OVERLAPPEDWINDOW : 0x80000000u; // WS_POPUP
    if (win->border) {
        A3_RECT rc;
        rc.left = 0; rc.top = 0; rc.right = pw; rc.bottom = ph;
        if (AdjustWindowRect(&rc, style, 0)) {
            ow = rc.right - rc.left;
            oh = rc.bottom - rc.top;
        }
    }
    a3_utf8_to_w(title ? title : "", wtitle, 256);
    a3_utf8_to_w("AtlanageAUI3", wclass, 64);
    // 普通 HWND 可保留系统边框；无边框合成窗关闭重定向位图，保留逐像素透明。
    int software = win->backend == A3_BACKEND_AUTO || win->backend == A3_BACKEND_CPU || win->backend == A3_BACKEND_GDI;
    if (a3_backend_dll_load()) {
        g_compose = (A3Compose)GetProcAddress(g_a3b_dll,"a3b_compose");
        g_canvas_present = (A3CanvasPresent)GetProcAddress(g_a3b_dll,"a3b_compose_canvas");
        g_canvas_pixel = (A3CanvasPixel)GetProcAddress(g_a3b_dll,"a3b_compose_pixel");
        win->use_comp = g_compose != 0;
    }
    h = CreateWindowExW((win->border || !software) ? 0u :
                        (win->use_comp ? 0x00200000u : A3_WS_EX_LAYERED),
                        wclass, wtitle, style,
                        win->pos_x > 0 ? win->pos_x : 100,
                        win->pos_y > 0 ? win->pos_y : 100,
                        ow, oh, 0, 0, g.hinstance, 0);
    if (!h) return 0;
    win->hwnd = h;
    win->client_w = pw;
    win->client_h = ph;
    if (win->border && GetClientRect(h, &cr)) {
        win->client_w = cr.right - cr.left;
        win->client_h = cr.bottom - cr.top;
        win->phys_w = win->client_w;
        win->phys_h = win->client_h;
    }
    ShowWindow(h, A3_SW_SHOWNOACTIVATE);
    UpdateWindow(h);
    return h;
}

static void a3_apply_child_region(int slot) {
    A3Window* ch;
    A3Window* pa = 0;
    A3_RECT pr, cr;
    A3_POINT pt;
    void* u;
    void* gd;
    int i;
    typedef int (WINAPI* A3_PFN_SETRGN)(void*, void*, int);
    typedef void* (WINAPI* A3_PFN_CREATERGN)(int, int, int, int);
    typedef int (WINAPI* A3_PFN_GETRECT)(void*, A3_RECT*);
    A3_PFN_SETRGN setrgn;
    A3_PFN_CREATERGN mk;
    A3_PFN_GETRECT getrect;
    int l, t, r, b, il, it, ir, ib;
    void* rgn;
    if (slot < 0 || slot >= A3_MAX_WINDOWS) return;
    ch = &g.wins[slot];
    if (!ch->hwnd || !ch->child_clip) return;
    for (i = 0; i < A3_MAX_WINDOWS; i++) {
        if (g.wins[i].id == ch->parent_id && g.wins[i].state != A3_ST_CLOSED) { pa = &g.wins[i]; break; }
    }
    if (!pa || !pa->hwnd) return;
    u = GetModuleHandleA("user32.dll");
    gd = LoadLibraryA("gdi32.dll");
    if (!u || !gd) return;
    setrgn = (A3_PFN_SETRGN)GetProcAddress(u, "SetWindowRgn");
    mk = (A3_PFN_CREATERGN)GetProcAddress(gd, "CreateRectRgn");
    getrect = (A3_PFN_GETRECT)GetProcAddress(u, "GetWindowRect");
    if (!setrgn || !mk || !getrect) return;
    if (!GetClientRect((A3_HWND)pa->hwnd, &pr)) return;
    pt.x = 0; pt.y = 0;
    if (!ClientToScreen((A3_HWND)pa->hwnd, &pt)) return;
    if (!getrect((void*)ch->hwnd, &cr)) return;
    l = cr.left; t = cr.top; r = cr.right; b = cr.bottom;
    il = pt.x; it = pt.y; ir = pt.x + pr.right; ib = pt.y + pr.bottom;
    if (il < l) il = l;
    if (it < t) it = t;
    if (ir > r) ir = r;
    if (ib > b) ib = b;
    if (ir < il) ir = il;
    if (ib < it) ib = it;
    rgn = mk(il - l, it - t, ir - l, ib - t);
    if (rgn) setrgn((void*)ch->hwnd, rgn, 1);
}

static void a3_update_child_regions(int64_t parent_id) {
    int i;
    for (i = 0; i < A3_MAX_WINDOWS; i++) {
        if (g.wins[i].state != A3_ST_CLOSED && g.wins[i].child_clip &&
            g.wins[i].parent_id == parent_id) {
            a3_apply_child_region(i);
        }
    }
}

int64_t a3_clip_children(int64_t on) {
    g.child_clip = on ? 1 : 0;
    return 1;
}

int64_t a3_owner(int64_t win, int64_t owner) {
    int i = a3_win_index(win);
    int j;
    typedef intptr_t (WINAPI* A3_PFN_SETLONG_PTRT)(void*, int, intptr_t);
    A3_PFN_SETLONG_PTRT setp;
    void* u;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "归属");
    if (g.wins[i].kind != A3_KIND_INDEPENDENT) return a3_set_error(A3_E_WIN_MISSING, "只有独立窗口可设置 owner");
    if (owner <= 0) { g.wins[i].owner_id = 0; return 1; }
    j = a3_win_index(owner);
    if (j < 0 || !g.wins[j].hwnd) return a3_set_error(A3_E_WIN_MISSING, "owner 窗口不存在");
    u = GetModuleHandleA("user32.dll");
    if (!u) return 0;
    setp = (A3_PFN_SETLONG_PTRT)GetProcAddress(u, "SetWindowLongPtrA");
    if (!setp) return 0;
    setp((void*)g.wins[i].hwnd, -8 /*GWLP_HWNDPARENT*/, (intptr_t)g.wins[j].hwnd);
    g.wins[i].owner_id = (int32_t)owner;
    return 1;
}

int64_t a3_modal(int64_t win, int64_t on) {
    int i = a3_win_index(win);
    int j;
    void* u;
    typedef int (WINAPI* A3_PFN_ENABLE)(void*, int);
    A3_PFN_ENABLE en;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "模态");
    if (g.wins[i].owner_id <= 0) return a3_set_error(A3_E_WIN_MISSING, "模态窗口必须先设置 owner");
    j = a3_win_index(g.wins[i].owner_id);
    if (j < 0 || !g.wins[j].hwnd) return a3_set_error(A3_E_WIN_MISSING, "owner 窗口不存在");
    u = GetModuleHandleA("user32.dll");
    if (!u) return 0;
    en = (A3_PFN_ENABLE)GetProcAddress(u, "EnableWindow");
    if (!en) return 0;
    en((void*)g.wins[j].hwnd, on ? 0 : 1);
    g.wins[i].modal = on ? 1 : 0;
    return 1;
}

int64_t a3_window_enabled(int64_t win) {
    int i = a3_win_index(win);
    void* u;
    typedef int (WINAPI* A3_PFN_ISENABLED)(void*);
    A3_PFN_ISENABLED en;
    if (i < 0 || !g.wins[i].hwnd) return 0;
    u = GetModuleHandleA("user32.dll");
    if (!u) return 0;
    en = (A3_PFN_ISENABLED)GetProcAddress(u, "IsWindowEnabled");
    if (!en) return 0;
    return en((void*)g.wins[i].hwnd) ? 1 : 0;
}

int64_t a3_create_ex(int64_t w, int64_t h, const char* title, const char* path) {
    int slot;
    int64_t id;
    A3Window* win;
    size_t bytes;
    int32_t pw = (int32_t)w;
    int32_t ph = (int32_t)h;
    int32_t cw;
    int32_t ch;
    if (!g.initialized) return a3_set_error(A3_E_INTERNAL, "未初始化");
    g.quit = 0;
    if (!g.pending.has_layer) return a3_set_error(A3_E_LAYER_CREATE, "先 图形.层(n)");
    if (pw <= 0 || ph <= 0) return a3_set_error(A3_E_LAYER_CREATE, "窗口尺寸必须为正整数");
    if (pw > 16384 || ph > 16384) return a3_set_error(A3_E_LIMIT, "窗口尺寸超过上限");
    if (g.win_count >= g.limits_windows) return a3_set_error(A3_E_LIMIT, "窗口数量超过 图形.限制");
    slot = a3_win_free_slot();
    if (slot < 0) return a3_set_error(A3_E_LIMIT, "窗口槽耗尽");
    cw = g.pending.resolution_w > 0 ? g.pending.resolution_w : pw;
    ch = g.pending.resolution_h > 0 ? g.pending.resolution_h : ph;
    bytes = (size_t)cw * (size_t)ch * 4u;
    win = &g.wins[slot];
    a3_memset(win, 0, sizeof(A3Window));
    win->pixels = (uint32_t*)a3_alloc(bytes);
    if (!win->pixels) return a3_set_error(A3_E_LIMIT, "帧缓冲分配失败");
    a3_memset(win->pixels, 0, bytes);
    id = g.next_id++;
    win->id = id;
    win->parent_id = 0;
    win->seq = 0;
    win->kind = g.pending.independent ? A3_KIND_INDEPENDENT : A3_KIND_INTERNAL;
    if (g.pending.sublayer_no > 0) win->kind = A3_KIND_CHILD;
    win->parent_id = g.pending.parent_id;
    win->layer_no = g.pending.layer_no;
    // 所有初始字段、HWND 和首帧都就绪后再交给呈现线程。
    win->state = A3_ST_KEPT;
    win->visible = 1;
    win->canvas_w = cw;
    win->canvas_h = ch;
    win->phys_w = pw;
    win->phys_h = ph;
    win->scale_mode = g.pending.scale_mode;
    win->dpi = 96;
    win->backend = g.pending.backend == A3_BACKEND_AUTO ? g.backend_default : g.pending.backend;
    win->topmost = (win->kind == A3_KIND_INDEPENDENT) ? g.pending.topmost : A3_TOP_NORMAL;
    win->border = g.pending.border;
    win->drag = g.pending.drag;
    win->window_alpha = 255;
    win->clip_n = 1;
    win->clips[0].x = 0; win->clips[0].y = 0;
    win->clips[0].w = cw; win->clips[0].h = ch;
    if (title) a3_strncpy(win->title, title, 128);
    if (path) a3_strncpy(win->path, path, A3_MAX_PATH);
    a3_apply_state(win);
    if (!g.headless) {
        int need_hwnd = (win->kind != A3_KIND_INTERNAL) || (g.main_index < 0);
        if (need_hwnd) {
            if (!a3_create_hwnd(win, pw, ph, title ? title : "")) {
                a3_canvas_release_aux(win);
                a3_free(win->pixels);
                win->pixels = 0;
                win->state = A3_ST_CLOSED;
                win->id = 0;
                return a3_set_error(A3_E_LAYER_CREATE, "创建真实窗口失败");
            }
            if (win->kind == A3_KIND_INTERNAL) g.main_index = slot;
            win->dpi = a3_window_dpi(win->hwnd);
            if (g.render_lock) EnterCriticalSection((A3_CS*)g.render_lock);
            a3_present_one(win);
            if (g.render_lock) LeaveCriticalSection((A3_CS*)g.render_lock);
        }
    }
    win->state = A3_ST_VISIBLE;
    if (win->kind == A3_KIND_CHILD && g.child_clip) {
        win->child_clip = 1;
        a3_apply_child_region(slot);
    }
    g.win_count++;
    a3_pending_reset();
    return id;
}

int64_t a3_create(int64_t w, int64_t h, const char* title) {
    return a3_create_ex(w, h, title, "");
}

int64_t a3_title(int64_t win, const char* title) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "标题");
    if (title) {
        uint16_t wbuf[512];
        a3_strncpy(g.wins[i].title, title, 128);
        if (g.wins[i].hwnd) {
            a3_utf8_to_w(title, wbuf, 512);
            SetWindowTextW((A3_HWND)g.wins[i].hwnd, wbuf);
        }
    }
    return 1;
}

int64_t a3_pos(int64_t win, int64_t x, int64_t y) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "位置");
    g.wins[i].pos_x = (int32_t)x;
    g.wins[i].pos_y = (int32_t)y;
    if (g.wins[i].hwnd) {
        // 只移动，不改大小；用 canvas 去 MoveWindow 会把 AdjustWindowRect
        // 得到的非客户区又缩掉，导致 client < canvas、整屏模糊/布局异常。
        void* u = GetModuleHandleA("user32.dll");
        typedef int (WINAPI* A3_PFN_SETPOS)(void*, void*, int, int, int, int, uint32_t);
        A3_PFN_SETPOS sp = u ? (A3_PFN_SETPOS)GetProcAddress(u, "SetWindowPos") : 0;
        if (sp) sp(g.wins[i].hwnd, 0, (int)x, (int)y, 0, 0, 0x0001u | 0x0004u);
        else MoveWindow((A3_HWND)g.wins[i].hwnd, (int)x, (int)y,
                        g.wins[i].phys_w, g.wins[i].phys_h, 1);
    }
    return 1;
}

int64_t a3_size(int64_t win, int64_t w, int64_t h) {
    int i = a3_win_index(win);
    A3Window* p;
    uint32_t* np;
    size_t bytes;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "大小");
    if (w <= 0 || h <= 0) return a3_set_error(A3_E_LIMIT, "尺寸必须为正");
    p = &g.wins[i];
    bytes = (size_t)w * (size_t)h * 4u;
    np = (uint32_t*)a3_alloc(bytes);
    if (!np) return a3_set_error(A3_E_LIMIT, "帧缓冲分配失败");
    a3_memset(np, 0, bytes);
    if (g.render_lock) EnterCriticalSection((A3_CS*)g.render_lock);
    a3_ulw_release(p);
    a3_canvas_release_aux(p);
    a3_free(p->pixels);
    p->pixels = np;
    p->canvas_w = (int32_t)w;
    p->canvas_h = (int32_t)h;
    p->phys_w = (int32_t)w;
    p->phys_h = (int32_t)h;
    p->clip_n = 1;
    p->clips[0].x = 0; p->clips[0].y = 0;
    p->clips[0].w = (int32_t)w; p->clips[0].h = (int32_t)h;
    p->client_w = (int32_t)w;
    p->client_h = (int32_t)h;
    if (g.render_lock) LeaveCriticalSection((A3_CS*)g.render_lock);
    if (p->hwnd) {
        MoveWindow((A3_HWND)p->hwnd, p->pos_x, p->pos_y, (int)w, (int)h, 1);
    }
    return 1;
}

int64_t a3_border(int64_t win, int64_t on) {
    int i;
    if (win <= 0) {
        g.pending.border = on ? 1 : 0;
        return 1;
    }
    i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "边框");
    g.wins[i].border = on ? 1 : 0;
    return 1;
}

int64_t a3_drag(int64_t win, int64_t on) {
    if (win <= 0) {
        g.pending.drag = on ? 1 : 0;
        return 1;
    }
    {
        int i = a3_win_index(win);
        if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "拖动");
        g.wins[i].drag = on ? 1 : 0;
    }
    return 1;
}

// 背景左键按下时由 AT 事件层调用：交给 Windows 非客户区拖动循环。
int64_t a3_begin_drag(int64_t win) {
    int i = a3_win_index(win);
    void* u;
    typedef int (WINAPI* A3_PFN_RELEASECAPTURE)(void);
    typedef intptr_t (WINAPI* A3_PFN_SENDMSG)(void*, uint32_t, uintptr_t, intptr_t);
    A3_PFN_RELEASECAPTURE rc;
    A3_PFN_SENDMSG sm;
    if (i < 0) return 0;
    if (!g.wins[i].drag || !g.wins[i].hwnd) return 0;
    u = GetModuleHandleA("user32.dll");
    if (!u) return 0;
    rc = (A3_PFN_RELEASECAPTURE)GetProcAddress(u, "ReleaseCapture");
    sm = (A3_PFN_SENDMSG)GetProcAddress(u, "SendMessageA");
    if (rc) rc();
    if (sm) sm(g.wins[i].hwnd, 0x00A1u /*WM_NCLBUTTONDOWN*/, 2 /*HTCAPTION*/, 0);
    return 1;
}

int64_t a3_minimize(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "最小化");
    if (g.wins[i].hwnd) ShowWindow((A3_HWND)g.wins[i].hwnd, 6 /*SW_MINIMIZE*/);
    return 1;
}

int64_t a3_maximize(int64_t win, int64_t on) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "最大化");
    if (g.wins[i].hwnd) ShowWindow((A3_HWND)g.wins[i].hwnd, on ? 3 /*SW_MAXIMIZE*/ : 9 /*SW_RESTORE*/);
    return 1;
}

int64_t a3_topmost(int64_t win, int64_t mode) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "置顶");
    if (g.wins[i].kind == A3_KIND_INTERNAL && mode != A3_TOP_NORMAL) {
        return a3_set_error(A3_E_INTERNAL_TOP, "内部图层不能设置置顶模式");
    }
    g.wins[i].topmost = (int32_t)mode;
    if (g.wins[i].hwnd) {
        void* u = GetModuleHandleA("user32.dll");
        typedef int (WINAPI *A3_PFN_SETPOS)(void*, void*, int, int, int, int, uint32_t);
        A3_PFN_SETPOS sp = u ? (A3_PFN_SETPOS)GetProcAddress(u, "SetWindowPos") : 0;
        if (sp) {
            void* after = mode == A3_TOP_TOPMOST ? (void*)(intptr_t)-1 :
                          (mode == A3_TOP_NORMAL ? (void*)(intptr_t)-2 : 0);
            if (after) sp((void*)g.wins[i].hwnd, after, 0, 0, 0, 0, 0x0001u | 0x0002u | 0x0010u);
        }
    }
    return 1;
}

int64_t a3_visible(int64_t win, int64_t on) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "可见");
    g.wins[i].visible = on ? 1 : 0;
    if (g.wins[i].hwnd) ShowWindow((A3_HWND)g.wins[i].hwnd, on ? A3_SW_SHOWNOACTIVATE : A3_SW_HIDE);
    return 1;
}

int64_t a3_fullscreen(int64_t win, int64_t on) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "全屏");
    A3Window* w = &g.wins[i];
    if (!!on == w->fullscreen) return 1;
    if (on) w->saved_border = w->border;
    if (w->hwnd) {
        void* u = GetModuleHandleA("user32.dll");
        typedef int (WINAPI *A3_PFN_SETPOS)(void*, void*, int, int, int, int, uint32_t);
        typedef int (WINAPI *GetRect)(void*, A3_RECT*);
        typedef int32_t (WINAPI *GetStyle)(void*,int);
        typedef int32_t (WINAPI *SetStyle)(void*,int,int32_t);
        typedef void* (WINAPI *GetMonitor)(void*,uint32_t);
        typedef int (WINAPI *GetInfo)(void*,void*);
        A3_PFN_SETPOS sp = u ? (A3_PFN_SETPOS)GetProcAddress(u, "SetWindowPos") : 0;
        if (!sp) return 0;
        GetRect rect = (GetRect)GetProcAddress(u,"GetWindowRect");
        GetStyle get = (GetStyle)GetProcAddress(u,"GetWindowLongW");
        SetStyle set = (SetStyle)GetProcAddress(u,"SetWindowLongW");
        if (!rect || !get || !set) return 0;
        int32_t old = get(w->hwnd,-16);
        int ok;
        if (on) {
            A3_RECT r;
            struct { uint32_t size; A3_RECT screen, work; uint32_t flags; } info;
            GetMonitor monitor = (GetMonitor)GetProcAddress(u,"MonitorFromWindow");
            GetInfo query = (GetInfo)GetProcAddress(u,"GetMonitorInfoW");
            info.size = sizeof(info);
            if (!rect(w->hwnd,&r) || !monitor || !query || !query(monitor(w->hwnd,2),&info)) return 0;
            w->saved_x = r.left; w->saved_y = r.top;
            w->saved_w = r.right-r.left; w->saved_h = r.bottom-r.top;
            w->saved_style = old;
            r = info.screen;
            set(w->hwnd,-16,(old & ~A3_WS_OVERLAPPEDWINDOW) | 0x80000000u);
            ok = sp(w->hwnd,0,r.left,r.top,r.right-r.left,r.bottom-r.top,0x0064u);
        } else {
            set(w->hwnd,-16,w->saved_style);
            ok = sp(w->hwnd,0,w->saved_x,w->saved_y,w->saved_w,w->saved_h,0x0064u);
        }
        if (!ok) { set(w->hwnd,-16,old); return 0; }
    }
    w->border = on ? 0 : w->saved_border;
    w->fullscreen = !!on;
    return 1;
}

int64_t a3_window_alpha(int64_t win, int64_t a) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "整窗透明度");
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    g.wins[i].window_alpha = (int32_t)a;
    return 1;
}

int64_t a3_destroy(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return 0;   // 闭 幂等
    if (g.wins[i].hwnd) { DestroyWindow((A3_HWND)g.wins[i].hwnd); g.wins[i].hwnd = 0; }
    if (g.render_lock) EnterCriticalSection((A3_CS*)g.render_lock);
    int counted = g.wins[i].state != A3_ST_CLOSED;
    a3_gl_release(&g.wins[i]);
    a3_ulw_release(&g.wins[i]);
    a3_canvas_release_aux(&g.wins[i]);
    a3_ime_free(&g.wins[i]);
    if (g.wins[i].pixels) a3_free(g.wins[i].pixels);
    a3_memset(&g.wins[i], 0, sizeof(A3Window));
    g.wins[i].state = A3_ST_CLOSED;
    g.wins[i].id = 0;
    if (counted && g.win_count > 0) g.win_count--;
    if (g.focused_win == win) g.focused_win = -1;
    if (g.render_lock) LeaveCriticalSection((A3_CS*)g.render_lock);
    return 1;
}

int64_t a3_keep(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "关闭窗口(保留资源)");
    g.wins[i].state = A3_ST_KEPT;
    g.wins[i].visible = 0;
    g.wins[i].passthrough = 0;
    if (g.wins[i].hwnd) ShowWindow((A3_HWND)g.wins[i].hwnd, A3_SW_HIDE);
    return 1;
}

int64_t a3_hide(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "隐藏窗口");
    g.wins[i].state = A3_ST_HIDDEN;
    g.wins[i].visible = 0;
    g.wins[i].passthrough = 1;
    if (g.wins[i].hwnd) ShowWindow((A3_HWND)g.wins[i].hwnd, A3_SW_HIDE);
    return 1;
}

int64_t a3_show(int64_t win, int64_t activate) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "显示窗口");
    g.wins[i].state = A3_ST_VISIBLE;
    g.wins[i].visible = 1;
    g.wins[i].passthrough = 0;
    if (g.wins[i].hwnd) {
        void* u = GetModuleHandleA("user32.dll");
        typedef int (WINAPI *A3_PFN_WIN)(void*);
        A3_PFN_WIN sf = u ? (A3_PFN_WIN)GetProcAddress(u, "SetForegroundWindow") : 0;
        A3_PFN_WIN sk = u ? (A3_PFN_WIN)GetProcAddress(u, "SetFocus") : 0;
        ShowWindow((A3_HWND)g.wins[i].hwnd, activate ? A3_SW_SHOW : A3_SW_SHOWNOACTIVATE);
        if (activate) {
            // 窗.显(激活:真) 才抢焦点；默认 SHOWNOACTIVATE。
            if (sf) sf((void*)g.wins[i].hwnd);
            if (sk) sk((void*)g.wins[i].hwnd);
            g.focused_win = (int32_t)win;
            g.wins[i].focused = 1;
        }
        a3_present_one(&g.wins[i]);
        InvalidateRect((A3_HWND)g.wins[i].hwnd, 0, 0);
    }
    return 1;
}

int64_t a3_register_hotkey(int64_t win, int64_t id, int64_t mods, int64_t vk) {
    int i = a3_win_index(win);
    void* u;
    typedef int (WINAPI *A3_PFN_REGHOTKEY)(A3_HWND, int, uint32_t, uint32_t);
    A3_PFN_REGHOTKEY fn;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "快捷键");
    if (!g.wins[i].hwnd) return 0;
    if (id <= 0 || vk <= 0) return 0;
    u = GetModuleHandleA("user32.dll");
    if (!u) return 0;
    fn = (A3_PFN_REGHOTKEY)GetProcAddress(u, "RegisterHotKey");
    if (!fn) return 0;
    return fn((A3_HWND)g.wins[i].hwnd, (int)id, (uint32_t)mods, (uint32_t)vk) ? 1 : 0;
}

int64_t a3_unregister_hotkey(int64_t win, int64_t id) {
    int i = a3_win_index(win);
    void* u;
    typedef int (WINAPI *A3_PFN_UNREGHOTKEY)(A3_HWND, int);
    A3_PFN_UNREGHOTKEY fn;
    if (i < 0) return 0;
    if (!g.wins[i].hwnd) return 0;
    if (id <= 0) return 0;
    u = GetModuleHandleA("user32.dll");
    if (!u) return 0;
    fn = (A3_PFN_UNREGHOTKEY)GetProcAddress(u, "UnregisterHotKey");
    if (!fn) return 0;
    return fn((A3_HWND)g.wins[i].hwnd, (int)id) ? 1 : 0;
}

int64_t a3_find(const char* path) {
    int i;
    if (!path) return -1;
    for (i = 0; i < A3_MAX_WINDOWS; i++) {
        if (g.wins[i].state != A3_ST_CLOSED && g.wins[i].path[0] &&
            a3_strcmp(g.wins[i].path, path) == 0) return g.wins[i].id;
    }
    return -1;
}

int64_t a3_id(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return -1;
    return g.wins[i].id;
}

int64_t a3_parent_id(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return -1;
    return g.wins[i].parent_id;
}

static int32_t a3_window_dpi(void* hwnd) {
    void* u;
    if (!hwnd) return 96;
    u = GetModuleHandleA("user32.dll");
    if (u) {
        typedef uint32_t (WINAPI *A3_PFN_GETDPI)(void*);
        A3_PFN_GETDPI p = (A3_PFN_GETDPI)GetProcAddress(u, "GetDpiForWindow");
        if (p) {
            uint32_t d = p(hwnd);
            if (d >= 72 && d <= 480) return (int32_t)d;
        }
    }
    return 96;
}

int64_t a3_dpi(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return 96;
    g.wins[i].dpi = a3_window_dpi(g.wins[i].hwnd);
    return g.wins[i].dpi;
}

int64_t a3_window_handle(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return 0;
    return (int64_t)(uintptr_t)g.wins[i].hwnd;
}

const char* a3_info(int64_t win) {
    int i = a3_win_index(win);
    char* p = g.info_buf;
    if (i < 0) { a3_strcpy(g.info_buf, "(窗口不存在)"); return g.info_buf; }
    p = a3_put_str(p, "id=");
    p = a3_put_i64(p, g.wins[i].id);
    p = a3_put_str(p, ";parent=");
    p = a3_put_i64(p, g.wins[i].parent_id);
    p = a3_put_str(p, ";layer=");
    p = a3_put_i64(p, g.wins[i].layer_no);
    p = a3_put_str(p, ";kind=");
    p = a3_put_i64(p, g.wins[i].kind);
    p = a3_put_str(p, ";state=");
    p = a3_put_i64(p, g.wins[i].state);
    p = a3_put_str(p, ";canvas=");
    p = a3_put_i64(p, g.wins[i].canvas_w);
    p = a3_put_str(p, "x");
    p = a3_put_i64(p, g.wins[i].canvas_h);
    p = a3_put_str(p, ";phys=");
    p = a3_put_i64(p, g.wins[i].phys_w);
    p = a3_put_str(p, "x");
    p = a3_put_i64(p, g.wins[i].phys_h);
    p = a3_put_str(p, ";dpi=");
    p = a3_put_i64(p, g.wins[i].dpi);
    p = a3_put_str(p, ";backend=");
    p = a3_put_i64(p, g.wins[i].backend);
    p = a3_put_str(p, ";fallback=");
    p = a3_put_i64(p, g.wins[i].fallback_backend);
    p = a3_put_str(p, ";composition=");
    p = a3_put_i64(p, g.wins[i].composition != 0);
    p = a3_put_str(p, ";canvas_driver=");
    p = a3_put_i64(p, g.wins[i].canvas_driver);
    p = a3_put_str(p, ";upload_pixels=");
    p = a3_put_i64(p, g.wins[i].uploaded_pixels);
    p = a3_put_str(p, ";drag=");
    p = a3_put_i64(p, g.wins[i].drag);
    p = a3_put_str(p, ";border=");
    p = a3_put_i64(p, g.wins[i].border);
    p = a3_put_str(p, ";hwnd=");
    p = a3_put_i64(p, (int64_t)(uintptr_t)g.wins[i].hwnd);
    p = a3_put_str(p, ";pos=");
    p = a3_put_i64(p, g.wins[i].pos_x);
    p = a3_put_str(p, ",");
    p = a3_put_i64(p, g.wins[i].pos_y);
    p = a3_put_str(p, ";focused=");
    p = a3_put_i64(p, g.wins[i].focused ? 1 : 0);
    p = a3_put_str(p, ";owner=");
    p = a3_put_i64(p, g.wins[i].owner_id);
    p = a3_put_str(p, ";modal=");
    p = a3_put_i64(p, g.wins[i].modal ? 1 : 0);
    p = a3_put_str(p, ";child_clip=");
    p = a3_put_i64(p, g.wins[i].child_clip ? 1 : 0);
    p = a3_put_str(p, ";enabled=");
    p = a3_put_i64(p, a3_window_enabled(win) ? 1 : 0);
    p = a3_put_str(p, ";path=");
    p = a3_put_str(p, g.wins[i].path);
    *p = 0;
    return g.info_buf;
}

int64_t a3_resolution(int64_t win, int64_t w, int64_t h) {
    if (win <= 0) {
        g.pending.resolution_w = (int32_t)w;
        g.pending.resolution_h = (int32_t)h;
        return 1;
    }
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "分辨率");
    if (w <= 0 || h <= 0) return a3_set_error(A3_E_LIMIT, "分辨率必须为正");
    if (w > 16384 || h > 16384) return a3_set_error(A3_E_LIMIT, "分辨率超过上限");
    // 之后 clear/绘制会按新尺寸越界写旧缓冲。
    {
        size_t bytes = (size_t)w * (size_t)h * 4u;
        uint32_t* np = (uint32_t*)a3_alloc(bytes);
        if (!np) return a3_set_error(A3_E_LIMIT, "分辨率帧缓冲分配失败");
        a3_memset(np, 0, bytes);
        if (g.render_lock) EnterCriticalSection((A3_CS*)g.render_lock);
        a3_ulw_release(&g.wins[i]);
        a3_canvas_release_aux(&g.wins[i]);
        if (g.wins[i].pixels) a3_free(g.wins[i].pixels);
        g.wins[i].pixels = np;
    }
    g.wins[i].canvas_w = (int32_t)w;
    g.wins[i].canvas_h = (int32_t)h;
    g.wins[i].clip_n = 1;
    g.wins[i].clips[0].x = 0; g.wins[i].clips[0].y = 0;
    g.wins[i].clips[0].w = (int32_t)w; g.wins[i].clips[0].h = (int32_t)h;
    if (g.render_lock) LeaveCriticalSection((A3_CS*)g.render_lock);
    return 1;
}

int64_t a3_scale_mode(int64_t win, int64_t mode) {
    if (win <= 0) { g.pending.scale_mode = (int32_t)mode; return 1; }
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "缩放");
    g.wins[i].scale_mode = (int32_t)mode;
    return 1;
}

int64_t a3_canvas(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return 0;
    return ((int64_t)g.wins[i].canvas_w << 32) | (int64_t)(uint32_t)g.wins[i].canvas_h;
}

int64_t a3_physical(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return 0;
    return ((int64_t)g.wins[i].phys_w << 32) | (int64_t)(uint32_t)g.wins[i].phys_h;
}

// 光栅
static int a3_clip_ok(A3Window* w, int x, int y) {
    int k;
    for (k = 0; k < w->clip_n; k++) {
        A3Clip* c = &w->clips[k];
        if (x < c->x || y < c->y || x >= c->x + c->w || y >= c->y + c->h) return 0;
    }
    return 1;
}

static void a3_blend(uint32_t* p, uint32_t color, int a) {
    int sr, sg, sb, dr, dg, db, da, oa, orr, og, ob;
    uint32_t d;
    if (a <= 0) return;
    if (a > 255) a = 255;
    if (a == 255) {
        *p = 0xFF000000u | (color & 0x00FFFFFFu);
        return;
    }
    d = *p;
    da = (int)((d >> 24) & 0xFF);
    dr = (int)((d >> 16) & 0xFF);
    dg = (int)((d >> 8) & 0xFF);
    db = (int)(d & 0xFF);
    sr = (int)((color >> 16) & 0xFF);
    sg = (int)((color >> 8) & 0xFF);
    sb = (int)(color & 0xFF);
    oa = a + da * (255 - a) / 255;
    if (oa <= 0) { *p = 0; return; }
    orr = (sr * a * 255 + dr * da * (255 - a)) / (255 * oa);
    og = (sg * a * 255 + dg * da * (255 - a)) / (255 * oa);
    ob = (sb * a * 255 + db * da * (255 - a)) / (255 * oa);
    if (orr > 255) orr = 255;
    if (og > 255) og = 255;
    if (ob > 255) ob = 255;
    *p = ((uint32_t)oa << 24) | ((uint32_t)orr << 16) | ((uint32_t)og << 8) | (uint32_t)ob;
}

static void a3_blend_mode(uint32_t* p, uint32_t color, int a, int mode);

static void a3_put(A3Window* w, int lx, int ly, uint32_t color, int a) {
    int tx, ty;
    if (!w || !w->pixels) return;
    if (lx < 0 || ly < 0 || lx >= w->canvas_w || ly >= w->canvas_h) return;
    tx = lx;
    ty = w->canvas_h - 1 - ly;
    if (!a3_clip_ok(w, lx, ly)) return;
    // D4 路径裁剪：掩码行序与设备一致，直接按 (ty, tx) 取覆盖率。
    // 用"乘覆盖率"而不是"二值取舍"，所以裁剪边缘也是抗锯齿的。
    if (w->pclip_n > 0) {
        const unsigned char* m = w->pclip[w->pclip_n - 1];
        if (m) {
            int cov = (int)m[(size_t)ty * (size_t)w->canvas_w + (size_t)tx];
            if (cov <= 0) return;
            if (cov < 255) {
                a = a * cov / 255;
                if (a <= 0) return;
            }
        }
    }
    if (w->visual_n) a3_mark_visual(w, lx, ly);
    if (w->blend_mode != 0) {
        a3_blend_mode(&w->pixels[(size_t)ty * (size_t)w->canvas_w + (size_t)tx],
                      color, a, (int)w->blend_mode);
        return;
    }
    a3_blend(&w->pixels[(size_t)ty * (size_t)w->canvas_w + (size_t)tx], color, a);
}

// D5：合成模式
// 1 = 相加（plus / 滤色系的加色，常用于发光/高光）
// 2 = 相乘（压暗，做阴影/染色）
// 3 = 滤色（提亮，保留亮部）
// 4 = 差值（做反色/对比效果）
// 混合完再用覆盖率 a 与底色插值一次，所以抗锯齿边缘在非默认模式下也不会硬。
// 只影响 a3_put（绘制类操作）；a3_clear 恒为 src-over。
static void a3_blend_mode(uint32_t* p, uint32_t color, int a, int mode) {
    int sr, sg, sb, dr, dg, db, da, orr, og, ob, mr, mg, mb;
    uint32_t d;
    if (a <= 0) return;
    if (a > 255) a = 255;
    d = *p;
    da = (int)((d >> 24) & 0xFF);
    dr = (int)((d >> 16) & 0xFF);
    dg = (int)((d >> 8) & 0xFF);
    db = (int)(d & 0xFF);
    sr = (int)((color >> 16) & 0xFF);
    sg = (int)((color >> 8) & 0xFF);
    sb = (int)(color & 0xFF);

    if (mode == 1) {
        mr = dr + sr; mg = dg + sg; mb = db + sb;
    } else if (mode == 2) {
        mr = dr * sr / 255; mg = dg * sg / 255; mb = db * sb / 255;
    } else if (mode == 3) {
        mr = 255 - (255 - dr) * (255 - sr) / 255;
        mg = 255 - (255 - dg) * (255 - sg) / 255;
        mb = 255 - (255 - db) * (255 - sb) / 255;
    } else {
        mr = (dr > sr) ? (dr - sr) : (sr - dr);
        mg = (dg > sg) ? (dg - sg) : (sg - dg);
        mb = (db > sb) ? (db - sb) : (sb - db);
    }
    if (mr > 255) mr = 255;
    if (mg > 255) mg = 255;
    if (mb > 255) mb = 255;
    // 用覆盖率与底色插值，保住抗锯齿
    orr = dr + (mr - dr) * a / 255;
    og = dg + (mg - dg) * a / 255;
    ob = db + (mb - db) * a / 255;
    if (da <= 0) da = 255;
    *p = ((uint32_t)da << 24) | ((uint32_t)orr << 16) | ((uint32_t)og << 8) | (uint32_t)ob;
}

int64_t a3_set_blend(int64_t win, int64_t mode) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "合成模式");
    if (mode < 0) mode = 0;
    if (mode > 4) mode = 4;
    g.wins[i].blend_mode = (int32_t)mode;
    return 1;
}


int64_t a3_begin(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "begin");
    g.wins[i].dirty = 1;
    g.frame_no++;
    return 1;
}

typedef int (WINAPI *A3_PFN_ULW)(A3_HWND, void*, const A3_POINT*, const A3_SIZE2*, void*, const A3_POINT*, uint32_t, const A3_BLENDFUNCTION*, uint32_t);

static A3_PFN_ULW a3_get_ulw(void) {
    static A3_PFN_ULW p = 0;
    static int tried = 0;
    void* u;
    if (tried) return p;
    tried = 1;
    u = GetModuleHandleA("user32.dll");
    if (u) p = (A3_PFN_ULW)GetProcAddress(u, "UpdateLayeredWindow");
    return p;
}

// gdi32 动态加载
typedef struct {
    void* h;
    A3_HDC     (WINAPI* pCreateCompatibleDC)(A3_HDC);
    A3_HGDIOBJ (WINAPI* pCreateDIBSection)(A3_HDC, const A3_BITMAPINFO*, uint32_t, void**, void*, uint32_t);
    A3_HGDIOBJ (WINAPI* pSelectObject)(A3_HDC, A3_HGDIOBJ);
    int        (WINAPI* pDeleteObject)(A3_HGDIOBJ);
    int        (WINAPI* pDeleteDC)(A3_HDC);
    // GL 侧
    int        (WINAPI* pChoosePixelFormat)(void*, const A3_PFD*);
    int        (WINAPI* pSetPixelFormat)(void*, int, const A3_PFD*);
    int        (WINAPI* pSwapBuffers)(void*);
} A3GDIAPI;

static A3GDIAPI g_gdi;
static int g_gdi_tried = 0;

static int a3_gdi_load(void) {
    if (g_gdi_tried) return g_gdi.h ? 1 : 0;
    g_gdi_tried = 1;
    g_gdi.h = (void*)LoadLibraryA("gdi32.dll");
    if (!g_gdi.h) return 0;
    g_gdi.pCreateCompatibleDC = (A3_HDC (WINAPI*)(A3_HDC))
        GetProcAddress((void*)g_gdi.h, "CreateCompatibleDC");
    g_gdi.pCreateDIBSection = (A3_HGDIOBJ (WINAPI*)(A3_HDC, const A3_BITMAPINFO*, uint32_t, void**, void*, uint32_t))
        GetProcAddress((void*)g_gdi.h, "CreateDIBSection");
    g_gdi.pSelectObject = (A3_HGDIOBJ (WINAPI*)(A3_HDC, A3_HGDIOBJ))
        GetProcAddress((void*)g_gdi.h, "SelectObject");
    g_gdi.pDeleteObject = (int (WINAPI*)(A3_HGDIOBJ))
        GetProcAddress((void*)g_gdi.h, "DeleteObject");
    g_gdi.pDeleteDC = (int (WINAPI*)(A3_HDC))
        GetProcAddress((void*)g_gdi.h, "DeleteDC");
    g_gdi.pChoosePixelFormat = (int (WINAPI*)(void*, const A3_PFD*))
        GetProcAddress((void*)g_gdi.h, "ChoosePixelFormat");
    g_gdi.pSetPixelFormat = (int (WINAPI*)(void*, int, const A3_PFD*))
        GetProcAddress((void*)g_gdi.h, "SetPixelFormat");
    g_gdi.pSwapBuffers = (int (WINAPI*)(void*))
        GetProcAddress((void*)g_gdi.h, "SwapBuffers");
    if (!g_gdi.pCreateCompatibleDC || !g_gdi.pCreateDIBSection || !g_gdi.pSelectObject ||
        !g_gdi.pDeleteObject || !g_gdi.pDeleteDC) {
        return 0;
    }
    return 1;
}

static void a3_ulw_release(A3Window* w) {
    if (!w->ulw_dc && w->ulw_bits) a3_free(w->ulw_bits);
    if (w->ulw_dc && a3_gdi_load()) {
        if (w->ulw_old) g_gdi.pSelectObject((A3_HDC)w->ulw_dc, (A3_HGDIOBJ)w->ulw_old);
        if (w->ulw_bmp) g_gdi.pDeleteObject((A3_HGDIOBJ)w->ulw_bmp);
        g_gdi.pDeleteDC((A3_HDC)w->ulw_dc);
    }
    w->ulw_dc = 0; w->ulw_bmp = 0; w->ulw_old = 0; w->ulw_bits = 0;
    w->ulw_w = 0; w->ulw_h = 0;
}

// 计算画布在窗口物理尺寸中的目标矩形（左下原点，Y 向上）。
static void a3_scale_rect(A3Window* w, int* dx, int* dy, int* dw, int* dh) {
    int cw = w->canvas_w, ch = w->canvas_h;
    int pw = w->phys_w, ph = w->phys_h;
    double s, sx, sy;
    if (cw <= 0) cw = 1;
    if (ch <= 0) ch = 1;
    if (pw <= 0) pw = cw;
    if (ph <= 0) ph = ch;
    *dx = 0; *dy = 0; *dw = pw; *dh = ph;
    if (w->scale_mode == A3_SCALE_STRETCH) return;
    if (w->scale_mode == A3_SCALE_NATIVE) {
        *dw = cw; *dh = ch;
        *dx = (pw - cw) / 2; *dy = (ph - ch) / 2;
        return;
    }
    sx = (double)pw / (double)cw;
    sy = (double)ph / (double)ch;
    s = (w->scale_mode == A3_SCALE_CROP) ? (sx > sy ? sx : sy) : (sx < sy ? sx : sy);
    *dw = (int)((double)cw * s + 0.5);
    *dh = (int)((double)ch * s + 0.5);
    if (*dw < 1) *dw = 1;
    if (*dh < 1) *dh = 1;
    *dx = (pw - *dw) / 2;
    *dy = (ph - *dh) / 2;
}

static int a3_present_layered(A3Window* w) {
    A3_PFN_ULW ulw;
    A3_BITMAPINFO bmi;
    A3_POINT pt, src;
    A3_SIZE2 size;
    A3_BLENDFUNCTION blend;
    void* screen;
    int x, y, cw, ch, pw, ph, dx, dy, dw, dh;
    if (!w || !w->hwnd) return 0;
    ulw = w->use_comp ? 0 : a3_get_ulw();
    if (!ulw && !w->use_comp) return 0;
    cw = w->canvas_w; ch = w->canvas_h;
    if (cw <= 0 || ch <= 0 || !w->pixels) return 0;
    pw = w->phys_w > 0 ? w->phys_w : cw;
    ph = w->phys_h > 0 ? w->phys_h : ch;
    a3_scale_rect(w, &dx, &dy, &dw, &dh);
    w->canvas_driver=0; w->uploaded_pixels=0;
    if (w->use_comp && g_canvas_present && g_canvas_pixel) {
        A3CanvasView view={cw,ch,pw,ph,dx,dy,dw,dh,w->window_alpha,{0,0,0}};
        w->canvas_driver=g_canvas_present(&w->composition,w->hwnd,&view,w->pixels,&w->uploaded_pixels);
        if (w->canvas_driver>0) {
            if (w->ulw_bits) a3_ulw_release(w);
            return 1;
        }
    }
    if (w->use_comp) {
        if (!w->ulw_bits || w->ulw_w != pw || w->ulw_h != ph) {
            a3_ulw_release(w);
            w->ulw_bits = a3_alloc((size_t)pw * ph * 4u);
            if (!w->ulw_bits) return 0;
            w->ulw_w = pw; w->ulw_h = ph;
        }
    } else if (!w->ulw_dc || w->ulw_w != pw || w->ulw_h != ph) {
        A3_HDC memdc;
        void* bits = 0;
        a3_ulw_release(w);
        if (!a3_gdi_load()) return 0;
        memdc = g_gdi.pCreateCompatibleDC(0);
        if (!memdc) return 0;
        a3_memset(&bmi, 0, sizeof(bmi));
        bmi.bmiHeader.biSize = 40;
        bmi.bmiHeader.biWidth = pw;
        bmi.bmiHeader.biHeight = -ph;     // top-down DIB for UpdateLayeredWindow
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = 0;
        w->ulw_bmp = g_gdi.pCreateDIBSection(memdc, &bmi, 0, &bits, 0, 0);
        if (!w->ulw_bmp || !bits) { g_gdi.pDeleteDC(memdc); return 0; }
        w->ulw_old = g_gdi.pSelectObject(memdc, w->ulw_bmp);
        w->ulw_dc = memdc;
        w->ulw_bits = bits;
        w->ulw_w = pw; w->ulw_h = ph;
    }
    {
        uint32_t* dst = (uint32_t*)w->ulw_bits;
        int wa = w->window_alpha;
        if (wa < 0) wa = 0;
        if (wa > 255) wa = 255;
        for (y = 0; y < ph; y++) {
            int by = ph - 1 - y;
            uint32_t* drow = dst + (size_t)y * (size_t)pw;
            a3_memset(drow, 0, (size_t)pw * 4u);
            if (by < dy || by >= dy + dh) continue;
            {
                int sy = (by - dy) * ch / dh;
                const uint32_t* srow;
                if (sy < 0) sy = 0;
                if (sy >= ch) sy = ch - 1;
                // 画布是 top-down（read_pixel 做 H-1-y 映射），ULW 目标也是 top-down。
                sy = ch - 1 - sy;
                srow = w->pixels + (size_t)sy * (size_t)cw;
                for (x = 0; x < pw; x++) {
                    int sx;
                    uint32_t s;
                    int a, r, g, b;
                    if (x < dx || x >= dx + dw) continue;
                    sx = (x - dx) * cw / dw;
                    if (sx < 0) sx = 0;
                    if (sx >= cw) sx = cw - 1;
                    s = srow[sx];
                    a = (int)((s >> 24) & 0xFF);
                    a = a * wa / 255;
                    r = (int)((s >> 16) & 0xFF) * a / 255;
                    g = (int)((s >> 8) & 0xFF) * a / 255;
                    b = (int)(s & 0xFF) * a / 255;
                    drow[x] = ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
                }
            }
        }
    }
    if (w->use_comp) {
        // 设备丢失时后端会清除失效对象。允许一次重建，然后回退到普通呈现。
        if (g_compose(&w->composition,w->hwnd,pw,ph,w->ulw_bits) ||
            g_compose(&w->composition,w->hwnd,pw,ph,w->ulw_bits)) return 1;
        w->use_comp = 0;
        w->fallback_backend = 1;
        a3_ulw_release(w);
        return a3_present_layered(w);
    }
    pt.x = w->pos_x; pt.y = w->pos_y;
    size.cx = pw; size.cy = ph;
    src.x = 0; src.y = 0;
    blend.BlendOp = A3_AC_SRC_OVER;
    blend.BlendFlags = 0;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = A3_AC_SRC_ALPHA;
    screen = GetDC(0);
    if (!screen) return 0;
    int ok = ulw((A3_HWND)w->hwnd, screen, &pt, &size, (void*)w->ulw_dc, &src, 0, &blend, A3_ULW_ALPHA);
    ReleaseDC(0, screen);
    return ok;
}

typedef struct {
    void* hmod;
    void* (WINAPI* wglCreateContext)(void*);
    int (WINAPI* wglMakeCurrent)(void*, void*);
    int (WINAPI* wglDeleteContext)(void*);
    void (WINAPI* glGenTextures)(int, unsigned*);
    void (WINAPI* glBindTexture)(unsigned, unsigned);
    void (WINAPI* glTexParameteri)(unsigned, unsigned, int);
    void (WINAPI* glTexImage2D)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*);
    void (WINAPI* glEnable)(unsigned);
    void (WINAPI* glDisable)(unsigned);
    void (WINAPI* glBlendFunc)(unsigned, unsigned);
    void (WINAPI* glClearColor)(float, float, float, float);
    void (WINAPI* glClear)(unsigned);
    void (WINAPI* glViewport)(int, int, int, int);
    void (WINAPI* glMatrixMode)(unsigned);
    void (WINAPI* glLoadIdentity)(void);
    void (WINAPI* glOrtho)(double, double, double, double, double, double);
    void (WINAPI* glBegin)(unsigned);
    void (WINAPI* glEnd)(void);
    void (WINAPI* glTexCoord2f)(float, float);
    void (WINAPI* glVertex2f)(float, float);
    void (WINAPI* glFlush)(void);
    const unsigned char* (WINAPI* glGetString)(unsigned);
} A3_GLAPI;
static A3_GLAPI g_gl;
static int g_gl_loaded = 0;

static int a3_gl_load(void) {
    void* m;
    if (g_gl_loaded) return g_gl.hmod != 0;
    g_gl_loaded = 1;
    m = LoadLibraryA("opengl32.dll");
    if (!m) return 0;
    g_gl.hmod = m;
    g_gl.wglCreateContext = (void* (WINAPI*)(void*))GetProcAddress(m, "wglCreateContext");
    g_gl.wglMakeCurrent = (int (WINAPI*)(void*, void*))GetProcAddress(m, "wglMakeCurrent");
    g_gl.wglDeleteContext = (int (WINAPI*)(void*))GetProcAddress(m, "wglDeleteContext");
    g_gl.glGenTextures = (void (WINAPI*)(int, unsigned*))GetProcAddress(m, "glGenTextures");
    g_gl.glBindTexture = (void (WINAPI*)(unsigned, unsigned))GetProcAddress(m, "glBindTexture");
    g_gl.glTexParameteri = (void (WINAPI*)(unsigned, unsigned, int))GetProcAddress(m, "glTexParameteri");
    g_gl.glTexImage2D = (void (WINAPI*)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*))GetProcAddress(m, "glTexImage2D");
    g_gl.glEnable = (void (WINAPI*)(unsigned))GetProcAddress(m, "glEnable");
    g_gl.glDisable = (void (WINAPI*)(unsigned))GetProcAddress(m, "glDisable");
    g_gl.glBlendFunc = (void (WINAPI*)(unsigned, unsigned))GetProcAddress(m, "glBlendFunc");
    g_gl.glClearColor = (void (WINAPI*)(float, float, float, float))GetProcAddress(m, "glClearColor");
    g_gl.glClear = (void (WINAPI*)(unsigned))GetProcAddress(m, "glClear");
    g_gl.glViewport = (void (WINAPI*)(int, int, int, int))GetProcAddress(m, "glViewport");
    g_gl.glMatrixMode = (void (WINAPI*)(unsigned))GetProcAddress(m, "glMatrixMode");
    g_gl.glLoadIdentity = (void (WINAPI*)(void))GetProcAddress(m, "glLoadIdentity");
    g_gl.glOrtho = (void (WINAPI*)(double, double, double, double, double, double))GetProcAddress(m, "glOrtho");
    g_gl.glBegin = (void (WINAPI*)(unsigned))GetProcAddress(m, "glBegin");
    g_gl.glEnd = (void (WINAPI*)(void))GetProcAddress(m, "glEnd");
    g_gl.glTexCoord2f = (void (WINAPI*)(float, float))GetProcAddress(m, "glTexCoord2f");
    g_gl.glVertex2f = (void (WINAPI*)(float, float))GetProcAddress(m, "glVertex2f");
    g_gl.glFlush = (void (WINAPI*)(void))GetProcAddress(m, "glFlush");
    g_gl.glGetString = (const unsigned char* (WINAPI*)(unsigned))GetProcAddress(m, "glGetString");
    return g_gl.wglCreateContext && g_gl.wglMakeCurrent && g_gl.glGenTextures ? 1 : 0;
}

static void a3_gl_release(A3Window* w) {
    if (!w) return;
    if (w->glrc && a3_gl_load()) {
        g_gl.wglMakeCurrent(0, 0);
        g_gl.wglDeleteContext(w->glrc);
        if (w->hdc) ReleaseDC(w->hwnd, w->hdc);
    }
    w->glrc = 0;
    w->hdc = 0;
    w->gltex = 0;
    w->gl_ready = 0;
    w->gl_w = 0;
    w->gl_h = 0;
}

static int a3_contains(const char* hay, const char* needle) {
    int i, j;
    if (!hay || !needle || !needle[0]) return 0;
    for (i = 0; hay[i]; i++) {
        for (j = 0; needle[j] && hay[i + j] == needle[j]; j++) {}
        if (!needle[j]) return 1;
    }
    return 0;
}

// 已知软件/黑名单渲染器。
static int a3_gl_blacklisted(void) {
    static const char* bad[] = {
        "GDI Generic", "Microsoft Basic Render Driver", "llvmpipe"
    };
    char env[512];
    const char* vendor = 0;
    const char* renderer = 0;
    int i;
    if (g_gl.glGetString) {
        vendor = (const char*)g_gl.glGetString(0x1F00u);
        renderer = (const char*)g_gl.glGetString(0x1F01u);
    }
    for (i = 0; i < (int)(sizeof(bad) / sizeof(bad[0])); i++) {
        if (a3_contains(renderer, bad[i]) || a3_contains(vendor, bad[i])) return 1;
    }
    if (GetEnvironmentVariableA("AUI3_GL_BLACKLIST", env, (uint32_t)sizeof(env)) > 0) {
        if (a3_contains(renderer, env) || a3_contains(vendor, env)) return 1;
    }
    return 0;
}

static int a3_gl_ensure(A3Window* w) {    A3_PFD pfd;
    int pf;
    void* dc;
    unsigned tex = 0;
    if (!w || !w->hwnd) return 0;
    if (w->gl_ready) return 1;
    if (!a3_gl_load()) return 0;
    dc = GetDC((A3_HWND)w->hwnd);
    if (!dc) return 0;
    a3_memset(&pfd, 0, sizeof(pfd));
    pfd.nSize = (uint16_t)sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = 0x00000004u | 0x00000020u | 0x00000001u; // DRAW_TO_WINDOW|SUPPORT_OPENGL|DOUBLEBUFFER
    pfd.iPixelType = 0; // PFD_TYPE_RGBA
    pfd.cColorBits = 32;
    pfd.cAlphaBits = 8;
    if (!a3_gdi_load() || !g_gdi.pChoosePixelFormat || !g_gdi.pSetPixelFormat) {
        ReleaseDC((A3_HWND)w->hwnd, dc);
        return 0;   // 没有 ChoosePixelFormat 就别想建 GL 上下文
    }
    pf = g_gdi.pChoosePixelFormat(dc, &pfd);
    if (!pf || !g_gdi.pSetPixelFormat(dc, pf, &pfd)) { ReleaseDC((A3_HWND)w->hwnd, dc); return 0; }
    w->glrc = g_gl.wglCreateContext(dc);
    if (!w->glrc || !g_gl.wglMakeCurrent(dc, w->glrc)) { ReleaseDC((A3_HWND)w->hwnd, dc); return 0; }
    if (a3_gl_blacklisted()) {
        g_gl.wglMakeCurrent(0, 0);
        g_gl.wglDeleteContext(w->glrc);
        w->glrc = 0;
        w->hdc = 0;
        ReleaseDC((A3_HWND)w->hwnd, dc);
        return 0;
    }
    g_gl.glGenTextures(1, &tex);
    w->gltex = (void*)(uintptr_t)tex;
    w->hdc = dc;
    w->gl_ready = 1;
    w->gl_w = w->canvas_w;
    w->gl_h = w->canvas_h;
    return 1;
}

static int a3_present_gl(A3Window* w) {
    unsigned tex;
    int pw, ph, dx, dy, dw, dh;
    char force[8];
    if (GetEnvironmentVariableA("AUI3_FORCE_GL_FAIL", force, (uint32_t)sizeof(force)) > 0) {
        return 0;   // 自动化设备丢失/失败注入
    }
    if (!a3_gl_ensure(w)) return 0;
    pw = w->phys_w > 0 ? w->phys_w : w->canvas_w;
    ph = w->phys_h > 0 ? w->phys_h : w->canvas_h;
    a3_scale_rect(w, &dx, &dy, &dw, &dh);
    tex = (unsigned)(uintptr_t)w->gltex;
    g_gl.glViewport(0, 0, pw, ph);
    g_gl.glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    g_gl.glClear(0x00004000u); // GL_COLOR_BUFFER_BIT
    g_gl.glEnable(0x00000DE1u); // GL_TEXTURE_2D
    g_gl.glBindTexture(0x00000DE1u, tex);
    g_gl.glTexParameteri(0x00000DE1u, 0x00002801u, 0x00002601u); // MIN_FILTER LINEAR
    g_gl.glTexParameteri(0x00000DE1u, 0x00002802u, 0x00002601u); // MAG_FILTER LINEAR
    g_gl.glTexImage2D(0x00000DE1u, 0, 0x00001908u, w->canvas_w, w->canvas_h, 0,
                      0x000080E1u, 0x00001401u, w->pixels); // RGBA / BGRA / UNSIGNED_BYTE
    g_gl.glMatrixMode(0x00001701u); // PROJECTION
    g_gl.glLoadIdentity();
    g_gl.glOrtho(0.0, (double)pw, 0.0, (double)ph, -1.0, 1.0);
    g_gl.glMatrixMode(0x00001700u); // MODELVIEW
    g_gl.glLoadIdentity();
    g_gl.glEnable(0x00000BE2u); // BLEND
    g_gl.glBlendFunc(0x00000302u, 0x00000303u); // SRC_ALPHA, ONE_MINUS_SRC_ALPHA
    g_gl.glBegin(0x00000007u); // GL_QUADS
    g_gl.glTexCoord2f(0.0f, 1.0f); g_gl.glVertex2f((float)dx, (float)dy);
    g_gl.glTexCoord2f(1.0f, 1.0f); g_gl.glVertex2f((float)(dx + dw), (float)dy);
    g_gl.glTexCoord2f(1.0f, 0.0f); g_gl.glVertex2f((float)(dx + dw), (float)(dy + dh));
    g_gl.glTexCoord2f(0.0f, 0.0f); g_gl.glVertex2f((float)dx, (float)(dy + dh));
    g_gl.glEnd();
    g_gl.glFlush();
    if (!a3_gdi_load() || !g_gdi.pSwapBuffers) return 0;
    if (!g_gdi.pSwapBuffers((void*)w->hdc)) return 0;
    return 1;
}


static int a3_present_one(A3Window* w) {
    if (!w || !w->hwnd) return 0;
    if (w->backend == A3_BACKEND_GL) {
        if (a3_present_gl(w)) return 1;
        // 设备/上下文丢失：释放后重试一次；仍失败则本窗口回退分层窗。
        w->gl_fail = w->gl_fail + 1;
        a3_gl_release(w);
        if (a3_present_gl(w)) return 1;
        w->backend = A3_BACKEND_CPU;
        w->fallback_backend = 1;
    }
    if (w->backend == A3_BACKEND_VK || w->backend == A3_BACKEND_D3D ||
        w->backend == A3_BACKEND_D2D) {
        if (a3_backend_present_external(w)) return 1;
        w->backend = A3_BACKEND_CPU;
        w->fallback_backend = 1;
    }
    if (a3_present_layered(w)) return 1;
    // 普通 HWND 不接受 UpdateLayeredWindow。无合成 DLL 时使用 GL 显示画布。
    if (w->border && a3_present_gl(w)) { w->backend = A3_BACKEND_GL; return 1; }
    return 0;
}

int64_t a3_present_pixel(int64_t win, int64_t x, int64_t y) {
    int i = a3_win_index(win);
    if (i < 0) return -1;
    if (x<0 || y<0 || x>INT32_MAX || y>INT32_MAX) return -1;
    if (g.render_lock) EnterCriticalSection((A3_CS*)g.render_lock);
    A3Window* w=&g.wins[i];
    int64_t result=-1;
    if (w->canvas_driver>0 && g_canvas_pixel)
        result=g_canvas_pixel(w->composition,(int)x,(int)y);
    else if (w->ulw_bits && x<w->ulw_w && y<w->ulw_h)
        result=((uint32_t*)w->ulw_bits)[(size_t)y*w->ulw_w+(size_t)x];
    if (g.render_lock) LeaveCriticalSection((A3_CS*)g.render_lock);
    return result;
}

static int a3_any_gl(void) {
    int i;
    for (i = 0; i < A3_MAX_WINDOWS; i++) {
        if (g.wins[i].state != A3_ST_CLOSED && g.wins[i].backend == A3_BACKEND_GL) return 1;
    }
    return 0;
}

static uint32_t WINAPI a3_render_proc(void* arg) {
    (void)arg;
    while (!g.render_stop) {
        int wait = 16;
        if (!g.vsync && g.fps > 0) wait = 1000 / g.fps;
        Sleep((unsigned long)wait);
        if (!g.render_lock) continue;
        EnterCriticalSection((A3_CS*)g.render_lock);
        if (g.render_ready && !g.render_stop) {
            g.render_ready = 0;
            if (!a3_any_gl()) a3_present_all();
        }
        LeaveCriticalSection((A3_CS*)g.render_lock);
    }
    return 0;
}

static void a3_render_start(void) {
    if (g.headless) return;
    if (g.render_thread) return;
    g.render_lock = a3_alloc(sizeof(A3_CS));
    if (!g.render_lock) return;
    InitializeCriticalSection((A3_CS*)g.render_lock);
    g.render_stop = 0;
    g.render_ready = 0;
    g.render_thread = CreateThread(0, 0, a3_render_proc, 0, 0, 0);
    if (!g.render_thread) {
        g.render_ready = 0;
        DeleteCriticalSection((A3_CS*)g.render_lock);
        a3_free(g.render_lock);
        g.render_lock = 0;
    }
}

static void a3_render_stop(void) {
    g.render_stop = 1;
    g.render_ready = 0;
    if (g.render_thread) {
        WaitForSingleObject(g.render_thread, 1000);
        CloseHandle(g.render_thread);
        g.render_thread = 0;
    }
    if (g.render_lock) {
        DeleteCriticalSection((A3_CS*)g.render_lock);
        a3_free(g.render_lock);
        g.render_lock = 0;
    }
}

int64_t a3_frame_lock(void) {
    if (g.render_lock) EnterCriticalSection((A3_CS*)g.render_lock);
    return 1;
}

int64_t a3_frame_unlock(void) {
    // GL 上下文是主线程创建的；含 GL 窗口时本帧在主线程上屏。
    // 纯 CPU/GDI 的窗口交给渲染线程，主线程只解锁。
    if (a3_any_gl() || !g.render_thread) a3_present_all();
    else g.render_ready = 1;
    if (g.render_lock) LeaveCriticalSection((A3_CS*)g.render_lock);
    return 1;
}

int64_t a3_present(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "present");
    a3_present_one(&g.wins[i]);
    g.wins[i].dirty = 0;
    return 1;
}

static void a3_composite_layer(uint32_t* dst, int dw, int dh, const uint32_t* src, int sw, int sh) {
    int y, x;
    if (!dst || !src) return;
    for (y = 0; y < dh && y < sh; y++) {
        for (x = 0; x < dw && x < sw; x++) {
            uint32_t s = src[(size_t)y * (size_t)sw + (size_t)x];
            int a = (int)((s >> 24) & 0xFF);
            if (a <= 0) continue;
            a3_blend(&dst[(size_t)y * (size_t)dw + (size_t)x], s & 0x00FFFFFFu, a);
        }
    }
}

int64_t a3_present_all(void) {
    int i;
    int base = g.main_index;
    int layer;
    static int32_t dev_tick = 0;
    if (g.state_path[0]) {
        dev_tick++;
        if (dev_tick >= 30) { dev_tick = 0; a3_save_state(g.state_path); }
    }
    if (base >= 0) {
        if (g.wins[base].state == A3_ST_CLOSED) base = -1;
    }
    if (base < 0) {
        for (i = 0; i < A3_MAX_WINDOWS; i++) {
            if (g.wins[i].state == A3_ST_VISIBLE && g.wins[i].kind == A3_KIND_INTERNAL) { base = i; break; }
        }
    }
    // 内部层按层号升序合成；层 0 最后（置顶）。
    if (base >= 0) {
        for (layer = 1; layer <= A3_MAX_LAYERS; layer++) {
            for (i = 0; i < A3_MAX_WINDOWS; i++) {
                if (i == base) continue;
                if (g.wins[i].state != A3_ST_VISIBLE || g.wins[i].kind != A3_KIND_INTERNAL) continue;
                if (g.wins[i].layer_no != layer) continue;
                a3_composite_layer(g.wins[base].pixels, g.wins[base].canvas_w, g.wins[base].canvas_h,
                                   g.wins[i].pixels, g.wins[i].canvas_w, g.wins[i].canvas_h);
            }
        }
        for (i = 0; i < A3_MAX_WINDOWS; i++) {
            if (i == base) continue;
            if (g.wins[i].state != A3_ST_VISIBLE || g.wins[i].kind != A3_KIND_INTERNAL) continue;
            if (g.wins[i].layer_no != 0) continue;
            a3_composite_layer(g.wins[base].pixels, g.wins[base].canvas_w, g.wins[base].canvas_h,
                               g.wins[i].pixels, g.wins[i].canvas_w, g.wins[i].canvas_h);
        }
        if (g.wins[base].state == A3_ST_VISIBLE) {
            a3_present_one(&g.wins[base]);
        }
    }
    for (i = 0; i < A3_MAX_WINDOWS; i++) {
        if (g.wins[i].state == A3_ST_VISIBLE && g.wins[i].kind != A3_KIND_INTERNAL) {
            a3_present_one(&g.wins[i]);
        }
        g.wins[i].dirty = 0;
    }
    return 1;
}

int64_t a3_clear(int64_t win, int64_t color, int64_t alpha) {
    int i = a3_win_index(win);
    A3Window* w;
    size_t n, k;
    uint32_t c;
    int a;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "清屏");
    w = &g.wins[i];
    if (!w->pixels) return 0;
    if (alpha < 0) alpha = 0;
    if (alpha > 255) alpha = 255;
    a = (int)alpha;
    c = (uint32_t)(color & 0x00FFFFFF);
    n = (size_t)w->canvas_w * (size_t)w->canvas_h;
    if (w->visual_n) {
        a3_mark_visual(w, 0, 0);
        a3_mark_visual(w, w->canvas_w-1, w->canvas_h-1);
    }
    if (a == 0) {
        for (k = 0; k < n; k++) w->pixels[k] = 0;
    } else if (a == 255) {
        for (k = 0; k < n; k++) w->pixels[k] = 0xFF000000u | c;
    } else {
        for (k = 0; k < n; k++) a3_blend(&w->pixels[k], c, a);
    }
    return 1;
}

int64_t a3_clip_push(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h) {
    int i = a3_win_index(win);
    A3Window* p;
    A3Clip* c;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "裁剪");
    p = &g.wins[i];
    if (p->clip_n >= A3_MAX_CLIP) return a3_set_error(A3_E_LIMIT, "裁剪栈溢出");
    c = &p->clips[p->clip_n];
    c->x = (int32_t)x; c->y = (int32_t)y;
    c->w = (int32_t)w; c->h = (int32_t)h;
    p->clip_n++;
    return 1;
}

int64_t a3_clip_pop(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "裁剪");
    if (g.wins[i].clip_n > 1) g.wins[i].clip_n--;
    return 1;
}

int64_t a3_fill_rect(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h, int64_t color, int64_t alpha) {
    int i = a3_win_index(win);
    int xx, yy, ww, hh;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "填充矩形");
    xx = (int)x; yy = (int)y; ww = (int)w; hh = (int)h;
    if (ww <= 0 || hh <= 0) return 0;
    {
        int ax = xx < 0 ? 0 : xx;
        int ay = yy < 0 ? 0 : yy;
        int bx = xx + ww; if (bx > g.wins[i].canvas_w) bx = g.wins[i].canvas_w;
        int by = yy + hh; if (by > g.wins[i].canvas_h) by = g.wins[i].canvas_h;
        int py;
        if (bx <= ax || by <= ay) return 0;
        for (py = ay; py < by; py++) {
            int tx;
            for (tx = ax; tx < bx; tx++) a3_put(&g.wins[i], tx, py, (uint32_t)color, (int)alpha);
        }
    }
    return 1;
}

int64_t a3_fill_round(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h, int64_t r, int64_t color, int64_t alpha) {
    int i = a3_win_index(win);
    int xx, yy, ww, hh, rr;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "圆角矩形");
    xx = (int)x; yy = (int)y; ww = (int)w; hh = (int)h; rr = (int)r;
    if (ww <= 0 || hh <= 0) return 0;
    if (rr <= 0) return a3_fill_rect(win, x, y, w, h, color, alpha);
    {
        int py;
        int maxr = ww < hh ? ww / 2 : hh / 2;
        if (rr > maxr) rr = maxr;
        for (py = yy; py < yy + hh; py++) {
            int tx;
            for (tx = xx; tx < xx + ww; tx++) {
                int dx = 0, dy = 0;
                if (tx < xx + rr) dx = (xx + rr) - tx;
                else if (tx >= xx + ww - rr) dx = tx - (xx + ww - rr - 1);
                if (py < yy + rr) dy = (yy + rr) - py;
                else if (py >= yy + hh - rr) dy = py - (yy + hh - rr - 1);
                if (dx > 0 && dy > 0) {
                    if (dx * dx + dy * dy > rr * rr) continue;
                }
                a3_put(&g.wins[i], tx, py, (uint32_t)color, (int)alpha);
            }
        }
    }
    return 1;
}

int64_t a3_stroke_rect(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h, int64_t t, int64_t color, int64_t alpha) {
    int tt = (int)t;
    if (tt <= 0) tt = 1;
    a3_fill_rect(win, x, y, w, tt, color, alpha);
    a3_fill_rect(win, x, y + h - tt, w, tt, color, alpha);
    a3_fill_rect(win, x, y, tt, h, color, alpha);
    a3_fill_rect(win, x + w - tt, y, tt, h, color, alpha);
    return 1;
}

static int a3_abs(int v) { return v < 0 ? -v : v; }

int64_t a3_line(int64_t win, int64_t x0, int64_t y0, int64_t x1, int64_t y1, int64_t color, int64_t alpha) {
    int i = a3_win_index(win);
    int xa = (int)x0, ya = (int)y0, xb = (int)x1, yb = (int)y1;
    int dx, sx, dy, sy, err;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "线");
    dx = a3_abs(xb - xa); sx = xa < xb ? 1 : -1;
    dy = -a3_abs(yb - ya); sy = ya < yb ? 1 : -1;
    err = dx + dy;
    for (;;) {
        a3_put(&g.wins[i], xa, ya, (uint32_t)color, (int)alpha);
        if (xa == xb && ya == yb) break;
        {
            int e2 = 2 * err;
            if (e2 >= dy) { err += dy; xa += sx; }
            if (e2 <= dx) { err += dx; ya += sy; }
        }
    }
    return 1;
}

int64_t a3_circle(int64_t win, int64_t cx, int64_t cy, int64_t r, int64_t color, int64_t alpha) {
    int i = a3_win_index(win);
    int x = (int)r, y = 0, err = 1 - (int)r;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "圆");
    while (x >= y) {
        a3_put(&g.wins[i], (int)cx + x, (int)cy + y, (uint32_t)color, (int)alpha);
        a3_put(&g.wins[i], (int)cx + y, (int)cy + x, (uint32_t)color, (int)alpha);
        a3_put(&g.wins[i], (int)cx - y, (int)cy + x, (uint32_t)color, (int)alpha);
        a3_put(&g.wins[i], (int)cx - x, (int)cy + y, (uint32_t)color, (int)alpha);
        a3_put(&g.wins[i], (int)cx - x, (int)cy - y, (uint32_t)color, (int)alpha);
        a3_put(&g.wins[i], (int)cx - y, (int)cy - x, (uint32_t)color, (int)alpha);
        a3_put(&g.wins[i], (int)cx + y, (int)cy - x, (uint32_t)color, (int)alpha);
        a3_put(&g.wins[i], (int)cx + x, (int)cy - y, (uint32_t)color, (int)alpha);
        y++;
        if (err < 0) err += 2 * y + 1;
        else { x--; err += 2 * (y - x) + 1; }
    }
    return 1;
}

int64_t a3_fill_circle(int64_t win, int64_t cx, int64_t cy, int64_t r, int64_t color, int64_t alpha) {
    int i = a3_win_index(win);
    int yy, rr = (int)r;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "实心圆");
    for (yy = -rr; yy <= rr; yy++) {
        int span = 0;
        int d2 = rr * rr - yy * yy;
        int s = 0;
        while ((s + 1) * (s + 1) <= d2) s++;
        span = s;
        {
            int tx;
            for (tx = -span; tx <= span; tx++) {
                a3_put(&g.wins[i], (int)cx + tx, (int)cy + yy, (uint32_t)color, (int)alpha);
            }
        }
    }
    return 1;
}

int64_t a3_polygon(int64_t win, int64_t pts_addr, int64_t n, int64_t color, int64_t alpha, int64_t fill) {
    int i = a3_win_index(win);
    int32_t* pts = (int32_t*)(intptr_t)pts_addr;
    int nn = (int)n;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "多边形");
    if (!pts || nn < 3) return a3_set_error(A3_E_INTERNAL, "多边形至少 3 点");
    if (fill) {
        int miny = pts[1], maxy = pts[1], k;
        for (k = 1; k < nn; k++) {
            int py = pts[k * 2 + 1];
            if (py < miny) miny = py;
            if (py > maxy) maxy = py;
        }
        {
            int y;
            for (y = miny; y <= maxy; y++) {
                int xs[64];
                int xn = 0;
                int j;
                for (j = 0; j < nn; j++) {
                    int j2 = (j + 1) % nn;
                    int y1 = pts[j * 2 + 1], y2 = pts[j2 * 2 + 1];
                    if ((y1 <= y && y < y2) || (y2 <= y && y < y1)) {
                        int x1 = pts[j * 2], x2 = pts[j2 * 2];
                        int xi = x1 + (int)((long long)(y - y1) * (x2 - x1) / (y2 - y1));
                        if (xn < 64) xs[xn++] = xi;
                    }
                }
                {
                    int a, b;
                    for (a = 1; a < xn; a++) {
                        int v = xs[a], k2 = a - 1;
                        while (k2 >= 0 && xs[k2] > v) { xs[k2 + 1] = xs[k2]; k2--; }
                        xs[k2 + 1] = v;
                    }
                    for (b = 0; b + 1 < xn; b += 2) {
                        int tx;
                        for (tx = xs[b]; tx <= xs[b + 1]; tx++) {
                            a3_put(&g.wins[i], tx, y, (uint32_t)color, (int)alpha);
                        }
                    }
                }
            }
        }
    } else {
        int j;
        for (j = 0; j < nn; j++) {
            int j2 = (j + 1) % nn;
            a3_line(win, pts[j * 2], pts[j * 2 + 1], pts[j2 * 2], pts[j2 * 2 + 1], color, alpha);
        }
    }
    return 1;
}

// 读像素 / 截图（BMP）
int64_t a3_read_pixel(int64_t win, int64_t x, int64_t y) {
    int i = a3_win_index(win);
    A3Window* w;
    int tx, ty;
    uint32_t p;
    if (i < 0) return -1;
    w = &g.wins[i];
    if (x < 0 || y < 0 || x >= w->canvas_w || y >= w->canvas_h) return -1;
    tx = (int)x;
    ty = w->canvas_h - 1 - (int)y;
    p = w->pixels[(size_t)ty * (size_t)w->canvas_w + (size_t)tx];
    return (int64_t)(p & 0x00FFFFFFu);
}

int64_t a3_read_pixel_a(int64_t win, int64_t x, int64_t y) {
    int i = a3_win_index(win);
    A3Window* w;
    int tx, ty;
    uint32_t p;
    if (i < 0) return -1;
    w = &g.wins[i];
    if (x < 0 || y < 0 || x >= w->canvas_w || y >= w->canvas_h) return -1;
    tx = (int)x;
    ty = w->canvas_h - 1 - (int)y;
    p = w->pixels[(size_t)ty * (size_t)w->canvas_w + (size_t)tx];
    return (int64_t)((p >> 24) & 0xFF);
}

int64_t a3_pixels(int64_t win, int64_t addr, int64_t max) {
    int i = a3_win_index(win);
    size_t n;
    if (i < 0) return -1;
    n = (size_t)g.wins[i].canvas_w * (size_t)g.wins[i].canvas_h;
    if ((size_t)max < n * 4) return -1;
    a3_memcpy((void*)(intptr_t)addr, g.wins[i].pixels, n * 4);
    return (int64_t)n;
}

// BMP 写出（32bpp 顶向下；仅用于截图/证据，不做第三方编码依赖）
#ifndef _WIN32
#include <stdio.h>
#endif
int64_t a3_screenshot(int64_t win, const char* path) {
    int i = a3_win_index(win);
    A3Window* w;
    unsigned char* buf;
    size_t hdr = 54;
    size_t img;
    size_t k;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "截图");
    w = &g.wins[i];
    img = (size_t)w->canvas_w * (size_t)w->canvas_h * 4;
    buf = (unsigned char*)a3_alloc(hdr + img);
    if (!buf) return a3_set_error(A3_E_LIMIT, "截图缓冲分配失败");
    a3_memset(buf, 0, hdr);
    buf[0] = 'B'; buf[1] = 'M';
    {
        uint32_t total = (uint32_t)(hdr + img);
        a3_memcpy(buf + 2, &total, 4);
        {
            uint32_t off = 54;
            a3_memcpy(buf + 10, &off, 4);
            {
                uint32_t hs = 40;
                int32_t ww = w->canvas_w, hh = -w->canvas_h;  // 负高度 = 顶向下行序
                uint16_t planes = 1, bpp = 32;
                uint32_t comp = 0;
                a3_memcpy(buf + 14, &hs, 4);
                a3_memcpy(buf + 18, &ww, 4);
                a3_memcpy(buf + 22, &hh, 4);
                a3_memcpy(buf + 26, &planes, 2);
                a3_memcpy(buf + 28, &bpp, 2);
                a3_memcpy(buf + 30, &comp, 4);
            }
        }
    }
    for (k = 0; k < (size_t)w->canvas_w * (size_t)w->canvas_h; k++) {
        uint32_t p = w->pixels[k];
        unsigned char r = (unsigned char)((p >> 16) & 0xFF);
        unsigned char gg = (unsigned char)((p >> 8) & 0xFF);
        unsigned char b = (unsigned char)(p & 0xFF);
        unsigned char a = (unsigned char)((p >> 24) & 0xFF);
        buf[hdr + k * 4 + 0] = b;
        buf[hdr + k * 4 + 1] = gg;
        buf[hdr + k * 4 + 2] = r;
        buf[hdr + k * 4 + 3] = a;
    }
#ifdef _WIN32
    // kernel32 文件写出（避免 CRT stdio）；UTF-8 路径转 UTF-16
    {
        uint16_t wpath[1024];
        A3_HFILE h;
        if (a3_utf8_to_w(path, wpath, 1024) <= 0) {
            a3_free(buf);
            return a3_set_error(A3_E_RES_MISSING, "截图路径无效");
        }
        h = CreateFileW(wpath, 0x40000000u, 0, 0, 2, 0x80, 0);
        if (h == (A3_HFILE)(intptr_t)-1 || h == 0) {
            a3_free(buf);
            return a3_set_error(A3_E_RES_MISSING, "截图文件创建失败");
        }
        {
            uint32_t wrote = 0;
            WriteFile(h, buf, (uint32_t)(hdr + img), &wrote, 0);
            CloseHandle(h);
        }
    }
    a3_free(buf);
#else
    {
        FILE* f = fopen(path, "wb");
        if (!f) { a3_free(buf); return a3_set_error(A3_E_RES_MISSING, "截图文件创建失败"); }
        fwrite(buf, 1, hdr + img, f);
        fclose(f);
        a3_free(buf);
    }
#endif
    return 1;
}

// 事件（占位：G3 接入真实 HWND）
int64_t a3_pump(void) {
    int64_t n = 0;
    A3_MSG msg;
    if (g.headless || !a3_peek_w) return 0;
    while (a3_peek_w(&msg, 0, 0, 0, 1)) {
        TranslateMessage(&msg);
        a3_dispatch_w(&msg);
        n++;
    }
    return n;
}

int64_t a3_poll(int64_t win, int64_t addr) {
    int i = a3_win_index(win);
    if (i < 0) return -1;
    if (g.wins[i].ev_head == g.wins[i].ev_tail) return 0;
    a3_memcpy((void*)(intptr_t)addr, g.wins[i].ev + (size_t)g.wins[i].ev_head * 32u, 32);
    a3_consume_event(&g.wins[i],1);
    return 1;
}

// AUI3 typed event peek/pop
static uint8_t* a3_ev_head_ptr(int i) {
    return g.wins[i].ev + (size_t)g.wins[i].ev_head * 32u;
}

static int64_t a3_ev_i32(const uint8_t* p) {
    int32_t v = 0;
    a3_memcpy(&v, p, 4);
    return (int64_t)v;
}

int64_t a3_event_count(int64_t win) {
    int i = a3_win_index(win);
    int n;
    if (i < 0) return 0;
    n = g.wins[i].ev_tail - g.wins[i].ev_head;
    if (n < 0) n += A3_EVENT_SLOTS;
    return (int64_t)n;
}

int64_t a3_event_type(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0 || g.wins[i].ev_head == g.wins[i].ev_tail) return 0;
    return (int64_t)a3_ev_head_ptr(i)[0];
}

int64_t a3_event_key(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0 || g.wins[i].ev_head == g.wins[i].ev_tail) return 0;
    return a3_ev_i32(a3_ev_head_ptr(i) + 4);
}

int64_t a3_event_x(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0 || g.wins[i].ev_head == g.wins[i].ev_tail) return 0;
    return a3_ev_i32(a3_ev_head_ptr(i) + 8);
}

int64_t a3_event_y(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0 || g.wins[i].ev_head == g.wins[i].ev_tail) return 0;
    return a3_ev_i32(a3_ev_head_ptr(i) + 12);
}

int64_t a3_event_ch(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0 || g.wins[i].ev_head == g.wins[i].ev_tail) return 0;
    return a3_ev_i32(a3_ev_head_ptr(i) + 20);
}

int64_t a3_event_pop(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0 || g.wins[i].ev_head == g.wins[i].ev_tail) return 0;
    a3_consume_event(&g.wins[i],0);
    return 1;
}

int64_t a3_hit_test(int64_t win, int64_t x, int64_t y) {
    int i = a3_win_index(win);
    if (i < 0) return 0;
    if (x < 0 || y < 0 || x >= g.wins[i].canvas_w || y >= g.wins[i].canvas_h) return 0;
    return a3_read_pixel_a(win, x, y) > 0 ? 1 : 0;
}

int64_t a3_os_hit_test(int64_t win, int64_t x, int64_t y) {
    int i = a3_win_index(win);
    A3_POINT pt;
    void* u;
    typedef intptr_t (WINAPI *A3_PFN_SEND)(void*, uint32_t, uintptr_t, intptr_t);
    A3_PFN_SEND sm;
    intptr_t lp;
    if (i < 0 || !g.wins[i].hwnd) return 0;
    u = GetModuleHandleA("user32.dll");
    if (!u) return 0;
    sm = (A3_PFN_SEND)GetProcAddress(u, "SendMessageA");
    if (!sm) return 0;
    pt.x = (int32_t)x;
    pt.y = (int32_t)y;
    ClientToScreen((A3_HWND)g.wins[i].hwnd, &pt);
    lp = (intptr_t)((((uint32_t)pt.y & 0xFFFFu) << 16) | ((uint32_t)pt.x & 0xFFFFu));
    return sm((A3_HWND)g.wins[i].hwnd, A3_WM_NCHITTEST, 0, lp) == A3_HTCLIENT ? 1 : 0;
}

int64_t a3_inject_event(int64_t win, int64_t type, int64_t key, int64_t x, int64_t y, int64_t ch) {
    int i = a3_win_index(win);
    uint8_t* e;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "注入事件");
    {
        int next = (g.wins[i].ev_tail + 1) % A3_EVENT_SLOTS;
        if (next == g.wins[i].ev_head) return a3_set_error(A3_E_LIMIT, "事件队列满");
        e = g.wins[i].ev + (size_t)g.wins[i].ev_tail * 32u;
        a3_memset(e, 0, 32);
        e[0] = (uint8_t)type;
        {
            int32_t kk = (int32_t)key;
            a3_memcpy(e + 4, &kk, 4);
        }
        {
            int32_t xx = (int32_t)x, yy = (int32_t)y, cc = (int32_t)ch;
            a3_memcpy(e + 8, &xx, 4);
            a3_memcpy(e + 12, &yy, 4);
            a3_memcpy(e + 20, &cc, 4);
        }
        g.wins[i].ev_tail = next;
    }
    return 1;
}

int64_t a3_key_down(int64_t vk) { (void)vk; return 0; }
int64_t a3_mouse(void) { return 0; }
int64_t a3_cursor(int64_t vk) {
    g_cursor_kind = vk ? 1 : 0;
    a3_apply_cursor();
    return 1;
}
int64_t a3_focus(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "焦点");
    g.focused_win = (int32_t)win;
    g.wins[i].focused = 1;
    return 1;
}

// 后台语言级任务计数
#ifdef AUI3_SELFTEST
int64_t a3_task_live(void) { return 0; }
#else
extern void* rt_gc_task_head;
int64_t a3_task_live(void) {
    void* p = rt_gc_task_head;
    int64_t n = 0;
    int guard = 0;
    while (p && guard < 4096) {
        int64_t state = *(int64_t*)((char*)p + 32);
        if (state != 3) n++;   // 3 = DONE；其余 READY/RUNNING/BLOCK 都算存活
        p = *(void**)((char*)p + 552);
        guard++;
    }
    return n;
}
#endif

// IME 查询 / 测试注入
const char* a3_ime_text(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return "";
    return g.wins[i].ime_text;
}
int64_t a3_ime_active(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return 0;
    return g.wins[i].ime_active ? 1 : 0;
}
int64_t a3_ime_cursor(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return 0;
    return (int64_t)g.wins[i].ime_cursor;
}
const char* a3_ime_result(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return "";
    A3Window* w=&g.wins[i];
    if (w->ime_polled) return w->ime_polled;
    return w->ime_queue && w->ime_queue[w->ev_head] ? w->ime_queue[w->ev_head] : "";
}
int64_t a3_ime_clear_result(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return 0;
    A3Window* w=&g.wins[i];
    if (w->ime_polled) { a3_free(w->ime_polled); w->ime_polled=0; }
    else if (w->ime_queue) { a3_free(w->ime_queue[w->ev_head]); w->ime_queue[w->ev_head]=0; }
    return 1;
}
int64_t a3_inject_ime(int64_t win, const char* text, int64_t cursor, int64_t active, const char* commit) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "IME 注入");
    if ((text && a3_strlen(text)>3072) || (g.wins[i].ev_tail+1)%A3_EVENT_SLOTS==g.wins[i].ev_head) return 0;
    if (commit && commit[0] && !a3_queue_commit(&g.wins[i],commit)) return 0;
    a3_strncpy(g.wins[i].ime_text, text ? text : "", (int)sizeof(g.wins[i].ime_text));
    g.wins[i].ime_active = active ? 1 : 0;
    g.wins[i].ime_cursor = (int32_t)cursor;
    if (!commit || !commit[0]) {
        a3_push_event(&g.wins[i], active ? 10 : 11, 0, 0, 0, 0);
    }
    return 1;
}

// 帧率 / 循环
int64_t a3_fps(int64_t win, int64_t fps) {
    if (win > 0) {
        int i = a3_win_index(win);
        if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "帧率");
        g.pending.fps = (int32_t)fps;
    }
    if (fps > 0) g.fps = (int32_t)fps;
    g_wait_last = 0;
    return 1;
}

int64_t a3_vsync(int64_t win, int64_t on) {
    (void)win;
    g.vsync = on ? 1 : 0;
    return 1;
}

int64_t a3_wait_frame(int64_t win) {
    int64_t now, interval, target, nap;
    (void)win;
    if (g.fps <= 0) {
        g_wait_last = 0;
        return 1;
    }
    interval = 1000 / g.fps;
    if (interval < 1) interval = 1;
    now = a3_now_ms();
    if (g_wait_last == 0 || now - g_wait_last > interval * 4) g_wait_last = now;
    target = g_wait_last + interval;
    nap = target - now;
    if (nap > 0) a3_sleep(nap);
    g_wait_last = target > now ? target : now;
    return 1;
}

// 文本 / 图片 / ABI（后续 G2/G3 填充）
// 文本
#define A3F_USE_A3_HEAP
#include "atl_a3_font.c"

// 路径几何 + 矩阵变换 + 填充
// 坐标：与 AUI3 一致，左下原点、Y 向上；矩阵在"发点"时一次性作用，之后全是设备空间。
// 限制：v1 只做纯色填充；描边、渐变画笔、路径裁剪是 D2/D3 阶段。
// 三角函数走 ucrtbase
extern float sinf(float);
extern float cosf(float);

static EdgeList g_path;             // 路径边表（与字形共用同一套结构）
static unsigned char g_contour_start[A3F_MAX_EDGES+1];
static float    g_pen_x, g_pen_y;   // 当前点（设备空间）
static float    g_start_x, g_start_y;
static int      g_path_ok;          // 是否有活动路径
static int      g_path_win;         // 当前路径所属窗口
static float    g_mtx[6] = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};  // a b c d e f
static unsigned char* g_path_mask;  // 覆盖率临时缓冲
static int      g_path_mask_cap;
static float    g_mtx_saved[32][6];
static int      g_mtx_depth;

static void a3_graphics_reset(void) {
    g_mtx_depth = g_path_ok = 0;
    a3_gradient_stop(-1, 0);
    a3_transform_reset();
    if (g_path_mask) a3_free(g_path_mask);
    g_path_mask = 0;
    g_path_mask_cap = 0;
}

static void a3_mtx_apply(float x, float y, float* ox, float* oy) {
    *ox = g_mtx[0] * x + g_mtx[2] * y + g_mtx[4];
    *oy = g_mtx[1] * x + g_mtx[3] * y + g_mtx[5];
}

static void a3_mtx_mul(const float m[6]) {
    float r[6];
    r[0] = g_mtx[0] * m[0] + g_mtx[2] * m[1];
    r[1] = g_mtx[1] * m[0] + g_mtx[3] * m[1];
    r[2] = g_mtx[0] * m[2] + g_mtx[2] * m[3];
    r[3] = g_mtx[1] * m[2] + g_mtx[3] * m[3];
    r[4] = g_mtx[0] * m[4] + g_mtx[2] * m[5] + g_mtx[4];
    r[5] = g_mtx[1] * m[4] + g_mtx[3] * m[5] + g_mtx[5];
    g_mtx[0] = r[0]; g_mtx[1] = r[1]; g_mtx[2] = r[2];
    g_mtx[3] = r[3]; g_mtx[4] = r[4]; g_mtx[5] = r[5];
}

int64_t a3_transform_reset(void) {
    g_mtx[0] = 1.0f; g_mtx[1] = 0.0f; g_mtx[2] = 0.0f;
    g_mtx[3] = 1.0f; g_mtx[4] = 0.0f; g_mtx[5] = 0.0f;
    return 1;
}

int64_t a3_transform_push(void) {
    if (g_mtx_depth == 32) return 0;
    a3_memcpy(g_mtx_saved[g_mtx_depth++], g_mtx, sizeof(g_mtx));
    return 1;
}

int64_t a3_transform_pop(void) {
    if (!g_mtx_depth) return 0;
    a3_memcpy(g_mtx, g_mtx_saved[--g_mtx_depth], sizeof(g_mtx));
    return 1;
}

int64_t a3_transform_matrix(int64_t a, int64_t b, int64_t c, int64_t d, int64_t x, int64_t y) {
    float m[6] = {a / 1000.f, b / 1000.f, c / 1000.f, d / 1000.f, (float)x, (float)y};
    a3_mtx_mul(m);
    return 1;
}

int64_t a3_transform_translate(int64_t tx, int64_t ty) {
    float m[6] = {1.0f, 0.0f, 0.0f, 1.0f, (float)tx, (float)ty};
    a3_mtx_mul(m);
    return 1;
}

// 缩放：千分比（1000 = 1.0 倍），避免 FFI 传浮点
int64_t a3_transform_scale(int64_t permille) {
    float s = (float)permille / 1000.0f;
    float m[6] = {s, 0.0f, 0.0f, s, 0.0f, 0.0f};
    a3_mtx_mul(m);
    return 1;
}

// 旋转：角度 ×256（256 = 1 度），同理避免浮点
int64_t a3_transform_rotate(int64_t deg256) {
    float deg = (float)deg256 / 256.0f;
    float rad = deg * 3.14159265358979f / 180.0f;
    float c = cosf(rad), s = sinf(rad);
    float m[6];
    m[0] = c;  m[1] = s;
    m[2] = -s; m[3] = c;
    m[4] = 0.0f; m[5] = 0.0f;
    a3_mtx_mul(m);
    return 1;
}

int64_t a3_path_begin(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "路径");
    g_path.n = 0;
    g_path.overflow = 0;
    a3_memset(g_contour_start,0,sizeof(g_contour_start));
    g_pen_x = g_pen_y = 0.0f;
    g_start_x = g_start_y = 0.0f;
    g_path_ok = 1;
    g_path_win = i;
    return 1;
}

// 内部：把"用户坐标"过矩阵后连成一条边
static void a3_path_emit(float x, float y, int move) {
    float dx, dy;
    a3_mtx_apply(x, y, &dx, &dy);
    if (move) {
        g_contour_start[g_path.n] = 1;
        g_pen_x = dx; g_pen_y = dy;
        g_start_x = dx; g_start_y = dy;
        return;
    }
    edge_add(&g_path, g_pen_x, g_pen_y, dx, dy);
    g_pen_x = dx; g_pen_y = dy;
}

int64_t a3_path_move_to(int64_t win, int64_t x, int64_t y) {
    (void)win;
    if (!g_path_ok) return a3_set_error(A3_E_WIN_MISSING, "路径未开始");
    a3_path_emit((float)x, (float)y, 1);
    return 1;
}

int64_t a3_path_line_to(int64_t win, int64_t x, int64_t y) {
    (void)win;
    if (!g_path_ok) return a3_set_error(A3_E_WIN_MISSING, "路径未开始");
    a3_path_emit((float)x, (float)y, 0);
    return 1;
}

int64_t a3_path_quad_to(int64_t win, int64_t cx, int64_t cy, int64_t x, int64_t y) {
    float x0, y0, x1, y1, x2, y2;
    (void)win;
    if (!g_path_ok) return a3_set_error(A3_E_WIN_MISSING, "路径未开始");
    a3_mtx_apply((float)cx, (float)cy, &x1, &y1);
    a3_mtx_apply((float)x, (float)y, &x2, &y2);
    x0 = g_pen_x; y0 = g_pen_y;
    flatten_quad(&g_path, x0, y0, x1, y1, x2, y2);
    g_pen_x = x2; g_pen_y = y2;
    return 1;
}

int64_t a3_path_cubic_to(int64_t win, int64_t c1x, int64_t c1y, int64_t c2x, int64_t c2y,
                         int64_t x, int64_t y) {
    float ax, ay, bx, by, ex, ey;
    (void)win;
    if (!g_path_ok) return a3_set_error(A3_E_WIN_MISSING, "路径未开始");
    a3_mtx_apply((float)c1x, (float)c1y, &ax, &ay);
    a3_mtx_apply((float)c2x, (float)c2y, &bx, &by);
    a3_mtx_apply((float)x, (float)y, &ex, &ey);
    flatten_cubic_d(&g_path, g_pen_x, g_pen_y, ax, ay, bx, by, ex, ey, 0);
    g_pen_x = ex; g_pen_y = ey;
    return 1;
}

int64_t a3_path_close(int64_t win) {
    (void)win;
    if (!g_path_ok) return a3_set_error(A3_E_WIN_MISSING, "路径未开始");
    if (g_pen_x != g_start_x || g_pen_y != g_start_y)
        edge_add(&g_path, g_pen_x, g_pen_y, g_start_x, g_start_y);
    g_contour_start[g_path.n] = 1;
    g_pen_x = g_start_x; g_pen_y = g_start_y;
    return 1;
}

static uint32_t a3_lerp_color(uint32_t c0, uint32_t c1, float t) {
    int r0 = (int)((c0 >> 16) & 0xFF), g0 = (int)((c0 >> 8) & 0xFF), b0 = (int)(c0 & 0xFF);
    int r1 = (int)((c1 >> 16) & 0xFF), g1 = (int)((c1 >> 8) & 0xFF), b1 = (int)(c1 & 0xFF);
    int r = (int)((float)r0 + ((float)r1 - (float)r0) * t + 0.5f);
    int g = (int)((float)g0 + ((float)g1 - (float)g0) * t + 0.5f);
    int b = (int)((float)b0 + ((float)b1 - (float)b0) * t + 0.5f);
    if (r < 0) r = 0; if (r > 255) r = 255;
    if (g < 0) g = 0; if (g > 255) g = 255;
    if (b < 0) b = 0; if (b > 255) b = 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

#include "atl_a3_paint.inc"
#include "atl_a3_visual.inc"
#include "atl_a3_glass.inc"

// 填充的统一实现：
//   mode 0 = 纯色（用 c0）
//   mode 1 = 线性渐变：a → b 为渐变轴（设备空间）
//   mode 2 = 径向渐变：a 为圆心、b.x 为半径（设备空间）
static int a3_path_fill_brush(EdgeList* el, int64_t win, int mode, uint32_t c0, uint32_t c1,
                              float ax, float ay, float bx, float by, int alpha, int rule) {
    int i = a3_win_index(win);
    A3Window* w;
    int n, k;
    float minx, miny, maxx, maxy;
    int x0, y0, x1, y1, pw, ph, need, row, col;
    float dx, dy, dd, rr;

    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "路径填充");
    if (el->n == 0) return 0;
    if (el->overflow) return a3_set_error(A3_E_LIMIT, "路径边数过多");
    w = &g.wins[i];
    n = el->n;

    minx = el->e[0].x0; maxx = minx;
    miny = el->e[0].y0; maxy = miny;
    for (k = 0; k < n; k++) {
        if (el->e[k].x0 < minx) minx = el->e[k].x0;
        if (el->e[k].x0 > maxx) maxx = el->e[k].x0;
        if (el->e[k].x1 < minx) minx = el->e[k].x1;
        if (el->e[k].x1 > maxx) maxx = el->e[k].x1;
        if (el->e[k].y0 < miny) miny = el->e[k].y0;
        if (el->e[k].y0 > maxy) maxy = el->e[k].y0;
        if (el->e[k].y1 < miny) miny = el->e[k].y1;
        if (el->e[k].y1 > maxy) maxy = el->e[k].y1;
    }
    x0 = ifloor(minx);
    x1 = iceil(maxx);
    y0 = ifloor(miny);
    y1 = iceil(maxy);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w->canvas_w) x1 = w->canvas_w;
    if (y1 > w->canvas_h) y1 = w->canvas_h;
    pw = x1 - x0;
    ph = y1 - y0;
    if (pw <= 0 || ph <= 0) return 0;

    need = pw * ph;
    if (need > g_path_mask_cap) {
        if (g_path_mask) a3_free(g_path_mask);
        g_path_mask = (unsigned char*)a3_alloc((size_t)need);
        g_path_mask_cap = g_path_mask ? need : 0;
        if (!g_path_mask) return a3_set_error(A3_E_LIMIT, "路径覆盖缓冲分配失败");
    }
    if (!rasterize(el, pw, ph, (float)y1, x0, rule, g_path_mask)) return 0;

    dx = bx - ax;
    dy = by - ay;
    dd = dx * dx + dy * dy;
    rr = bx;
    if (rr <= 0.0f) rr = 1.0f;

    for (row = 0; row < ph; row++) {
        int ly = y1 - 1 - row;                     // 位图 row0 在顶部，画布 Y 向上
        const unsigned char* src = g_path_mask + (size_t)row * (size_t)pw;
        for (col = 0; col < pw; col++) {
            int cov = (int)src[col];
            int a;
            uint32_t col_c;
            if (cov <= 0) continue;
            a = cov * alpha / 255;
            if (a <= 0) continue;
            if (mode == 0) {
                col_c = c0;
            } else if (mode == 1 || mode == 3) {
                float t = 0.0f;
                if (dd > 0.0001f) {
                    t = (((float)(x0 + col) - ax) * dx + ((float)ly - ay) * dy) / dd;
                }
                if (t < 0.0f) t = 0.0f;
                if (t > 1.0f) t = 1.0f;
                col_c = mode == 3 ? a3_gradient_at(t) : a3_lerp_color(c0, c1, t);
            } else {
                float gx = (float)(x0 + col) - ax;
                float gy = (float)ly - ay;
                float t = (gx * gx + gy * gy) / (rr * rr);
                if (t < 0.0f) t = 0.0f;
                if (t > 1.0f) t = 1.0f;
                col_c = mode == 4 ? a3_gradient_at(sqrtf(t)) : a3_lerp_color(c0, c1, t);
            }
            a3_put(w, x0 + col, ly, col_c, a);
        }
    }
    return 1;
}

// 填充：rule 0 = nonzero，1 = even-odd；纯色 / 线性渐变 / 径向渐变都走同一个光栅
int64_t a3_path_fill_stops(int64_t win, int64_t x, int64_t y, int64_t x2, int64_t y2,
                           int64_t alpha, int64_t radial, int64_t rule) {
    float ax, ay, bx, by;
    if (g_stop_count < 2 || !g_path_ok || g_path_win != a3_win_index(win)) return 0;
    a3_mtx_apply((float)x, (float)y, &ax, &ay);
    a3_mtx_apply((float)x2, (float)y2, &bx, &by);
    if (ax == bx && ay == by) return 0;
    if (radial) bx = sqrtf((bx - ax) * (bx - ax) + (by - ay) * (by - ay));
    return a3_path_fill_brush(&g_path, win, radial ? 4 : 3, 0, 0, ax, ay, bx, by,
                              (int)alpha, rule == 1);
}

int64_t a3_path_fill(int64_t win, int64_t color, int64_t alpha, int64_t rule) {
    return a3_path_fill_brush(&g_path, win, 0, (uint32_t)color, 0u, 0.0f, 0.0f, 0.0f, 0.0f,
                               (int)alpha, (rule == 1) ? 1 : 0);
}

// 线性渐变填充：颜色沿 (x0,y0) → (x1,y1) 插值；坐标与路径同一空间（会被变换作用）
int64_t a3_path_fill_linear(int64_t win, int64_t c0, int64_t c1,
                            int64_t x0, int64_t y0, int64_t x1, int64_t y1, int64_t alpha) {
    float ax, ay, bx, by;
    a3_mtx_apply((float)x0, (float)y0, &ax, &ay);
    a3_mtx_apply((float)x1, (float)y1, &bx, &by);
    return a3_path_fill_brush(&g_path, win, 1, (uint32_t)c0, (uint32_t)c1, ax, ay, bx, by,
                               (int)alpha, 0);
}

// 径向渐变填充：圆心 (cx,cy)、半径 r；半径随变换的缩放一起变
int64_t a3_path_fill_radial(int64_t win, int64_t c0, int64_t c1,
                            int64_t cx, int64_t cy, int64_t r, int64_t alpha) {
    float ax, ay, ex, ey, len;
    a3_mtx_apply((float)cx, (float)cy, &ax, &ay);
    a3_mtx_apply((float)(cx + r), (float)cy, &ex, &ey);
    len = sqrtf((ex - ax) * (ex - ax) + (ey - ay) * (ey - ay));
    if (len <= 0.0f) len = 1.0f;
    return a3_path_fill_brush(&g_path, win, 2, (uint32_t)c0, (uint32_t)c1, ax, ay, len, 0.0f,
                               (int)alpha, 0);
}

// 描边（D3）：把折线变成"轮廓面"，再复用填充
static EdgeList g_stroke;           // 描边轮廓（独立于 g_path，避免覆盖原路径）

static void a3_emit_circle(EdgeList* el, float cx, float cy, float r) {
    int i;
    float px = 0.0f, py = 0.0f, fx = 0.0f, fy = 0.0f;
    for (i = 0; i < 16; i++) {
        float a = -(float)i * 6.2831853f / 16.0f;
        float x = cx + cosf(a) * r;
        float y = cy + sinf(a) * r;
        if (i == 0) { px = x; py = y; fx = x; fy = y; }
        else { edge_add(el, px, py, x, y); px = x; py = y; }
    }
    edge_add(el, px, py, fx, fy);
}

// 所有轮廓按顺时针输出，交叠部分在 nonzero 下只混合一次。
static void a3_stroke_join(Edge a, Edge b, float hw, int join, float limit) {
    float x=a.x1, y=a.y1;
    if (!join) { a3_emit_circle(&g_stroke,x,y,hw); return; }
    float ax=x-a.x0, ay=y-a.y0, bx=b.x1-x, by=b.y1-y;
    float la=sqrtf(ax*ax+ay*ay), lb=sqrtf(bx*bx+by*by);
    if (la < .0001f || lb < .0001f) return;
    ax/=la; ay/=la; bx/=lb; by/=lb;
    float turn=ax*by-ay*bx;
    if (turn > -.00001f && turn < .00001f) return;
    float side = turn > 0 ? -hw : hw;
    float ux=-ay*side, uy=ax*side, vx=-by*side, vy=bx*side;
    if (turn > 0) { float tmp=ux; ux=vx; vx=tmp; tmp=uy; uy=vy; vy=tmp; }
    float denom = 1.f+ax*bx+ay*by;
    edge_add(&g_stroke,x,y,x+ux,y+uy);
    if (join == 1 && denom > .00001f && 2.f <= limit*limit*denom) {
        float mx=x+(ux+vx)/denom, my=y+(uy+vy)/denom;
        edge_add(&g_stroke,x+ux,y+uy,mx,my);
        edge_add(&g_stroke,mx,my,x+vx,y+vy);
    } else edge_add(&g_stroke,x+ux,y+uy,x+vx,y+vy);
    edge_add(&g_stroke,x+vx,y+vy,x,y);
}

// 端点 0/1/2 = 平/圆/方，连接 0/1/2 = 圆/斜接/斜角。
int64_t a3_stroke_style(int64_t win, int64_t width, int64_t color, int64_t alpha,
                        int64_t cap, int64_t join, int64_t limit, int64_t dash, int64_t gap) {
    int k, n;
    float hw;
    if (a3_win_index(win) < 0) return a3_set_error(A3_E_WIN_MISSING, "路径描边");
    if (!g_path_ok || g_path_win != a3_win_index(win)) return a3_set_error(A3_E_WIN_MISSING, "路径未开始");
    if (cap<0 || cap>2 || join<0 || join>2 || limit<1 || dash<0 || gap<0 || (!dash != !gap)) return 0;
    n = g_path.n;
    if (n == 0) return 0;
    if (width <= 0) width = 1;
    hw = (float)width * 0.5f;
    if (g_path.overflow) return a3_set_error(A3_E_LIMIT, "路径边数过多");

    g_stroke.n = 0;
    g_stroke.overflow = 0;
    int first=0, last=-1, closed=0;
    float phase=0, period=(float)dash+(float)gap;
    for (k = 0; k < n && !g_stroke.overflow; k++) {
        if (k > last) {
            first=last=k;
            while (last+1<n && !g_contour_start[last+1]) ++last;
            closed = last>first && g_path.e[first].x0==g_path.e[last].x1 && g_path.e[first].y0==g_path.e[last].y1;
            phase=0;
        }
        float x0 = g_path.e[k].x0, y0 = g_path.e[k].y0;
        float x1 = g_path.e[k].x1, y1 = g_path.e[k].y1;
        float dx = x1 - x0, dy = y1 - y0;
        float len = sqrtf(dx * dx + dy * dy);
        float nx, ny;
        if (len <= 0.0001f) continue;
        nx = -dy / len * hw;
        ny = dx / len * hw;
        float ux=dx/len, uy=dy/len;
        for (float s=0; s<len && !g_stroke.overflow;) {
            int ink = !dash || phase < dash;
            float step = dash ? (ink ? dash-phase : period-phase) : len;
            float end = s+step < len ? s+step : len;
            if (end<=s) break;
            if (ink) {
                int head = (k==first && (!closed || dash)) || (dash && phase==0);
                int tail = (k==last && (!closed || dash)) || (dash && end-s>=step);
                float from=s-(head && cap==2 ? hw : 0), to=end+(tail && cap==2 ? hw : 0);
                float ax=x0+ux*from, ay=y0+uy*from, bx=x0+ux*to, by=y0+uy*to;
                edge_add(&g_stroke,ax+nx,ay+ny,bx+nx,by+ny);
                edge_add(&g_stroke,bx+nx,by+ny,bx-nx,by-ny);
                edge_add(&g_stroke,bx-nx,by-ny,ax-nx,ay-ny);
                edge_add(&g_stroke,ax-nx,ay-ny,ax+nx,ay+ny);
                if (cap==1 && head) a3_emit_circle(&g_stroke,ax,ay,hw);
                if (cap==1 && tail) a3_emit_circle(&g_stroke,bx,by,hw);
                if (!tail && end==len)
                    a3_stroke_join(g_path.e[k],g_path.e[k==last ? first : k+1],hw,(int)join,(float)limit);
            }
            if (dash) {
                if (s+step<=len) phase=ink ? (float)dash : 0.f;
                else phase+=end-s;
            }
            s=end;
        }
    }
    if (g_stroke.overflow) return a3_set_error(A3_E_LIMIT, "描边轮廓过大");
    if (g_stroke.n == 0) return 0;
    return a3_path_fill_brush(&g_stroke, win, 0, (uint32_t)color, 0u, 0.0f, 0.0f, 0.0f, 0.0f,
                               (int)alpha, 0);
}

int64_t a3_path_stroke(int64_t win,int64_t width,int64_t color,int64_t alpha,int64_t cap) {
    return a3_stroke_style(win,width,color,alpha,cap,0,4,0,0);
}

// D4：路径裁剪（任意路径当裁剪区，边缘抗锯齿）
// 之后每次 a3_put 都把 alpha 乘以掩码覆盖率。
// 与矩形裁剪（a3_clip_ok）自动求交，不用特判；嵌套时新掩码与父掩码求交。
// 代价：每层一张 canvas 大小的字节掩码（1920×1080 ≈ 2MB），所以深度限 4。
int64_t a3_clip_push_path(int64_t win) {
    int i = a3_win_index(win);
    A3Window* w;
    unsigned char* m;
    size_t need;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "路径裁剪");
    if (!g_path_ok || g_path.n == 0) return a3_set_error(A3_E_WIN_MISSING, "路径未开始");
    if (g_path.overflow) return a3_set_error(A3_E_LIMIT, "路径边数过多");
    w = &g.wins[i];
    if (w->pclip_n >= A3_MAX_PATHCLIP) return a3_set_error(A3_E_LIMIT, "路径裁剪栈溢出");
    need = (size_t)w->canvas_w * (size_t)w->canvas_h;
    if (need == 0) return 0;
    m = (unsigned char*)a3_alloc(need);
    if (!m) return a3_set_error(A3_E_LIMIT, "裁剪掩码分配失败");
    if (!rasterize(&g_path, w->canvas_w, w->canvas_h, (float)w->canvas_h, 0, 0, m)) {
        a3_free(m);
        return 0;
    }
    if (w->pclip_n > 0) {
        const unsigned char* par = w->pclip[w->pclip_n - 1];
        if (par) {
            size_t k;
            for (k = 0; k < need; k++) m[k] = (unsigned char)((int)m[k] * (int)par[k] / 255);
        }
    }
    w->pclip[w->pclip_n++] = m;
    return 1;
}

int64_t a3_clip_pop_path(int64_t win) {
    int i = a3_win_index(win);
    A3Window* w;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "路径裁剪弹出");
    w = &g.wins[i];
    if (w->pclip_n <= 0) return 0;
    w->pclip_n--;
    if (w->pclip[w->pclip_n]) a3_free(w->pclip[w->pclip_n]);
    w->pclip[w->pclip_n] = 0;
    return 1;
}



static uint16_t g_a3_font_name[32];
static int g_a3_font_name_ready = 0;
static void* g_a3_fonts[8][128];
static char g_a3_font_families[8][64];
static int g_a3_font_family_n = 0;
static void* g_a3_font_bufs[8];

// 每个 family 对应一个内置光栅实例（0 = 没有）。family 0 是"默认字体"。
static A3FONT* g_a3_fonts_native[8];
static int g_a3_font_native_ready = 0;

static int a3_text_mode(void) {
    static int mode = -1;
    char buf[16];
    if (mode >= 0) return mode;
    mode = 0;   // auto
    if (GetEnvironmentVariableA("AUI3_TEXT", buf, (uint32_t)sizeof(buf)) > 0) {
        if (buf[0] == 'g' || buf[0] == 'G') mode = 1;        // gdi
        else if (buf[0] == 'n' || buf[0] == 'N') mode = 2;   // native
    }
    return mode;
}

static void a3_native_init(void) {
    if (g_a3_font_native_ready) return;
    g_a3_font_native_ready = 1;
    a3f_set_alloc(a3_alloc, a3_free);
}

// 取某 family 的内置字体；family 0（默认）没注册时退到任意已加载的字体。
static A3FONT* a3_native_font(int family) {
    if (a3_text_mode() == 1) return 0;           // 强制 GDI
    if (family < 0 || family > 7) family = 0;
    if (g_a3_fonts_native[family]) return g_a3_fonts_native[family];
    if (family == 0) {
        int i;
        for (i = 1; i < 8; i++) {
            if (g_a3_fonts_native[i]) return g_a3_fonts_native[i];
        }
    }
    return 0;
}

// 把字体字节注册成内置光栅（字节由调用方保活）
// 字体回退链
// 按码点选择可用字体。
// 典型场景：拉丁字体 + 中文回退字体，混排时才不会出现豆腐块。
// 顺序：主字体优先，其余已加载字体按 family 序号补在后面。
// 混排时基线统一由主字体决定，避免逐字跳动。
#define A3_MAX_FALLBACK 8

static int a3_native_order(int family, A3FONT** ord) {
    int n = 0, i;
    A3FONT* p = a3_native_font(family);
    if (p) ord[n++] = p;
    for (i = 0; i < 8 && n < A3_MAX_FALLBACK; i++) {
        A3FONT* f = g_a3_fonts_native[i];
        if (!f || f == p) continue;
        ord[n++] = f;
    }
    return n;
}

static A3FONT* a3_pick_font(A3FONT** ord, int n, unsigned cp) {
    int i;
    for (i = 0; i < n; i++) {
        if (a3f_has_cp(ord[i], cp)) return ord[i];
    }
    return (n > 0) ? ord[0] : 0;
}

static void a3_font_name_init(void) {
    if (g_a3_font_name_ready) return;
    g_a3_font_name_ready = 1;
    MultiByteToWideChar(65001, 0, "微软雅黑", -1, g_a3_font_name, 32);
    if (g_a3_font_name[0] == 0) {
        MultiByteToWideChar(65001, 0, "Segoe UI", -1, g_a3_font_name, 32);
    }
}

static int a3_font_family_index(const char* family) {
    int i;
    if (!family || !family[0]) return 0;
    for (i = 1; i <= g_a3_font_family_n && i < 8; i++) {
        if (a3_strcmp(g_a3_font_families[i], family) == 0) return i;
    }
    return 0; // 查询缺失字体不应注册一个空槽
}

static void* a3_font(int size, int family) {
#ifdef A3UI_NO_GDI_TEXT
    (void)size; (void)family;
    return 0;
#else
    uint16_t fname[64];
    const uint16_t* face = g_a3_font_name;
    if (size < 8) size = 8;
    if (size > 96) size = 96;
    if (family < 0 || family > 7) family = 0;
    if (family > 0 && g_a3_font_families[family][0]) {
        if (MultiByteToWideChar(65001, 0, g_a3_font_families[family], -1, fname, 64) > 0) {
            face = fname;
        }
    }
    if (!g_a3_fonts[family][size]) {
        a3_font_name_init();
        // 高度负数 = 字符高度；DEFAULT_CHARSET/ANTIALIASED_QUALITY
        g_a3_fonts[family][size] = CreateFontW(-size, 0, 0, 0, 500, 0, 0, 0, 1, 0, 0, 6, 0, face);
    }
    return g_a3_fonts[family][size];
#endif
}

static void a3_fonts_free(void) {
#ifdef _WIN32
    int i;
    for (i = 0; i < 8; i++) {
        if (g_a3_fonts_native[i]) { a3f_close(g_a3_fonts_native[i]); g_a3_fonts_native[i] = 0; }
    }
#ifndef A3UI_NO_GDI_TEXT
    {
        int j;
        for (i = 0; i < 8; i++) {
            for (j = 0; j < 128; j++) {
                if (g_a3_fonts[i][j]) { DeleteObject(g_a3_fonts[i][j]); g_a3_fonts[i][j] = 0; }
            }
        }
    }
#endif
    for (i = 0; i < 8; i++) {
        if (g_a3_font_bufs[i]) { a3_free(g_a3_font_bufs[i]); g_a3_font_bufs[i] = 0; }
    }
    g_a3_font_name_ready = 0;
    g_a3_font_family_n = 0;
#endif
}

int64_t a3_font_has(const char* family) {
    if (!family || !family[0]) return 0;
    return a3_font_family_index(family) ? 1 : 0;
}

// 仅兼容构建使用系统字体注册。默认构建在内置解析器确认成功后才占槽。
#ifndef A3UI_NO_GDI_TEXT
static int a3_add_font_mem(void* data, uint32_t len) {
    void* u = LoadLibraryA("gdi32.dll");
    typedef void* (WINAPI* A3_PFN_ADDFONT2)(void*, uint32_t, void*, uint32_t*);
    A3_PFN_ADDFONT2 addfont;
    uint32_t loaded = 0;
    if (!u || !data || len == 0) return 0;
    addfont = (A3_PFN_ADDFONT2)GetProcAddress(u, "AddFontMemResourceEx");
    if (!addfont) return 0;
    return (addfont(data, len, 0, &loaded) && loaded > 0) ? 1 : 0;
}
#endif

// 接管 data（包括错误和已注册的情况）。字体对象的生命周期短于字节缓冲。
static int a3_register_font(const char* family, void* data, int64_t len) {
    int idx;
    A3FONT* font;
    if (!data) return 0;
    if (!family || !family[0] || a3_strlen(family) >= 64 || len <= 0) goto fail;
    idx = a3_font_family_index(family);
    if (idx) { a3_free(data); return 1; }
    if (g_a3_font_family_n >= 7) goto fail;
    a3_native_init();
    font = a3f_open(data, (size_t)len);
#ifndef A3UI_NO_GDI_TEXT
    if (!a3_add_font_mem(data, (uint32_t)len) && !font) goto fail;
#else
    if (!font) goto fail;
#endif
    idx = ++g_a3_font_family_n;
    a3_strncpy(g_a3_font_families[idx], family, 64);
    g_a3_font_bufs[idx] = data;
    g_a3_fonts_native[idx] = font;
    return 1;
fail:
    a3_free(data);
    return 0;
}

int64_t a3_font_load_file(const char* path, const char* family) {
    int64_t len = 0;
    if (!path || !path[0] || !family || !family[0]) return 0;
    char* data = a3_read_file_bytes(path, &len);
    return a3_register_font(family, data, len);
}

static void* a3_find_resource_w(const char* name, int type) {
#ifdef _WIN32
    void* k32 = GetModuleHandleA("kernel32.dll");
    typedef void* (WINAPI* A3_PFN_FINDRESW)(void*, const uint16_t*, const uint16_t*);
    A3_PFN_FINDRESW fn;
    uint16_t wname[128];
    if (!k32 || !name) return 0;
    fn = (A3_PFN_FINDRESW)GetProcAddress(k32, "FindResourceW");
    if (!fn) return 0;
    if (MultiByteToWideChar(65001, 0, name, -1, wname, 128) <= 0) return 0;
    return fn(GetModuleHandleA(0), wname, (const uint16_t*)(intptr_t)type);
#else
    (void)name; (void)type;
    return 0;
#endif
}

// 读取 exe 里的 AUI3FONTNAMES（"序号<TAB>family" 行）+ AUI3FONT<n> RCDATA。
static void a3_fonts_load_embedded(void) {
#ifdef _WIN32
    void* hinst = GetModuleHandleA(0);
    void* k32 = GetModuleHandleA("kernel32.dll");
    typedef void* (WINAPI* A3_PFN_LOADRES)(void*, void*);
    typedef uint32_t (WINAPI* A3_PFN_SIZERES)(void*, void*);
    typedef void* (WINAPI* A3_PFN_LOCKRES)(void*);
    A3_PFN_LOADRES loadres;
    A3_PFN_SIZERES sizeres;
    A3_PFN_LOCKRES lockres;
    void* r;
    void* h;
    uint32_t n;
    const unsigned char* p;
    if (!hinst || !k32) return;
    loadres = (A3_PFN_LOADRES)GetProcAddress(k32, "LoadResource");
    sizeres = (A3_PFN_SIZERES)GetProcAddress(k32, "SizeofResource");
    lockres = (A3_PFN_LOCKRES)GetProcAddress(k32, "LockResource");
    if (!loadres || !sizeres || !lockres) return;
    r = a3_find_resource_w("AUI3FONTNAMES", 10);
    if (!r) return;
    h = loadres(hinst, r);
    n = sizeres(hinst, r);
    if (!h || n == 0) return;
    p = (const unsigned char*)lockres(h);
    if (!p) return;
    {
        uint32_t i = 0;
        while (i < n) {
            char family[64];
            char resname[32];
            int idx = 0;
            int flen = 0;
            void* fr;
            void* fh;
            uint32_t fn;
            void* fb;
            while (i < n && (p[i] == '\r' || p[i] == '\n' || p[i] == ' ' || p[i] == '\t')) i++;
            while (i < n && p[i] >= '0' && p[i] <= '9') { idx = idx * 10 + (p[i] - '0'); i++; }
            if (i < n && p[i] == '\t') i++;
            while (i < n && p[i] != '\r' && p[i] != '\n' && flen < 63) { family[flen++] = (char)p[i]; i++; }
            family[flen] = 0;
            while (i < n && p[i] != '\n') i++;
            if (i < n) i++;
            if (idx < 0 || idx > 7 || flen == 0) continue;
            resname[0] = 'A'; resname[1] = 'U'; resname[2] = 'I'; resname[3] = '3';
            resname[4] = 'F'; resname[5] = 'O'; resname[6] = 'N'; resname[7] = 'T';
            if (idx >= 10) { resname[8] = (char)('0' + idx / 10); resname[9] = (char)('0' + idx % 10); resname[10] = 0; }
            else { resname[8] = (char)('0' + idx); resname[9] = 0; }
            fr = a3_find_resource_w(resname, 10);
            if (!fr) continue;
            fh = loadres(hinst, fr);
            fn = sizeres(hinst, fr);
            fb = lockres(fh);
            if (!fb || fn == 0) continue;
            {
                void* copy = a3_alloc(fn);
                if (!copy) continue;
                a3_memcpy(copy, fb, fn);
                a3_register_font(family, copy, (int64_t)fn);
            }
        }
    }
#endif
}

static int a3_utf8_to_w(const char* utf8, uint16_t* wbuf, int cap) {
    int n;
    if (!utf8 || !wbuf || cap <= 1) return 0;
    n = MultiByteToWideChar(65001, 0, utf8, -1, 0, 0);
    if (n <= 0) { wbuf[0] = 0; return 0; }
    if (n <= cap) {
        if (!MultiByteToWideChar(65001,0,utf8,-1,wbuf,cap)) { wbuf[0]=0; return 0; }
        return n-1;
    }
    // MultiByteToWideChar(...,-1,...) 不接受截短的目标；按完整码点切 UTF-8 前缀。
    int bytes=0, units=0;
    while (utf8[bytes]) {
        unsigned lead=(unsigned char)utf8[bytes];
        int count=lead<128 ? 1 : lead<224 ? 2 : lead<240 ? 3 : 4;
        int add=count==4 ? 2 : 1;
        if (units+add>=cap) break;
        for (int i=1; i<count; i++) if ((utf8[bytes+i] & 192)!=128) { wbuf[0]=0; return 0; }
        bytes+=count; units+=add;
    }
    n=bytes ? MultiByteToWideChar(65001,0,utf8,bytes,wbuf,cap-1) : 0;
    wbuf[n]=0;
    return n;
}

// 内置光栅：UTF-16 → 码位，逐字推进（不建位图）
static int a3_native_next_cp(const uint16_t* w, int n, int i, unsigned* cp) {
    unsigned c = w[i];
    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < n && w[i + 1] >= 0xDC00 && w[i + 1] <= 0xDFFF) {
        *cp = 0x10000u + ((c - 0xD800u) << 10) + (w[i + 1] - 0xDC00u);
        return i + 2;
    }
    *cp = c;
    return i + 1;
}

// 按所选字体计算每个码点的宽度。
static int a3_text_width_native(A3FONT** ord, int nord, const uint16_t* w, int n, int size, int* out_h) {
    int i = 0, total = 0;
    while (i < n) {
        unsigned cp;
        A3FONT* f;
        i = a3_native_next_cp(w, n, i, &cp);
        f = a3_pick_font(ord, nord, cp);
        if (!f) continue;
        total += a3f_advance(f, cp, size);
    }
    if (out_h) {
        A3FONT* m = (nord > 0) ? ord[0] : 0;
        *out_h = m ? (a3f_ascent(m, size) + a3f_descent(m, size)) : size;
    }
    return total;
}

// 把一行 UTF-16 画到窗口。返回推进总宽（与 GDI 路径的返回值语义一致）。
static int a3_text_draw_native(A3FONT** ord, int nord, A3Window* w, int x, int y, int size,
                               uint32_t color, int alpha, const uint16_t* wbuf, int n) {
    int i = 0, pen = x;
    A3FONT* m = (nord > 0) ? ord[0] : 0;
    int base = y + (m ? a3f_descent(m, size) : 0);
    while (i < n) {
        unsigned cp;
        A3GLYPH* g;
        A3FONT* f;
        i = a3_native_next_cp(wbuf, n, i, &cp);
        f = a3_pick_font(ord, nord, cp);
        g = f ? a3f_glyph(f, cp, size) : 0;
        if (!g) break;
        if (g->alpha && g->w > 0 && g->h > 0) {
            int row, col;
            for (row = 0; row < g->h; row++) {
                int ly = base + g->by - row;       // by = 基线到顶部（Y 向上）
                const unsigned char* src = g->alpha + (size_t)row * (size_t)g->w;
                for (col = 0; col < g->w; col++) {
                    int cov = (int)src[col];
                    int a;
                    if (cov <= 0) continue;
                    a = cov * alpha / 255;
                    if (a <= 0) continue;
                    a3_put(w, pen + g->bx + col, ly, color, a);
                }
            }
        }
        pen += g->advance;
    }
    return pen - x;
}

static int a3_text_width(const uint16_t* w, int n, int size, int family, int* out_h) {
    A3FONT* nf = a3_native_font(family);
    if (nf) {
        A3FONT* ord[A3_MAX_FALLBACK];
        int nord = a3_native_order(family, ord);
        return a3_text_width_native(ord, nord, w, n, size, out_h);
    }
    if (a3_text_mode() == 2) {
        if (out_h) *out_h = size;
        return 0;
    }
#ifdef A3UI_NO_GDI_TEXT
    // 去 GDI 构建：没有字体就是量不出来（GetTextExtentPoint32W/GetTextMetricsW 编掉）
    if (out_h) *out_h = size;
    return 0;
#else
    {
        A3_HDC dc;
        A3_HGDIOBJ old;
        A3_SIZE sz;
        int h = size;
        if (!w || n <= 0) return 0;
        dc = CreateCompatibleDC(0);
        if (!dc) return n * size / 2;
        old = SelectObject(dc, a3_font(size, family));
        sz.cx = 0; sz.cy = 0;
        GetTextExtentPoint32W(dc, w, n, &sz);
        if (out_h) {
            A3_TEXTMETRICW tm;
            a3_memset(&tm, 0, sizeof(tm));
            if (GetTextMetricsW(dc, &tm) && tm.tmHeight > 0) h = tm.tmHeight;
            *out_h = h;
        }
        SelectObject(dc, old);
        DeleteDC(dc);
        return sz.cx;
    }
#endif  // A3UI_NO_GDI_TEXT
}

int64_t a3_text_measure(const char* utf8, int64_t size) {
    uint16_t wbuf[1024];
    int n = a3_utf8_to_w(utf8, wbuf, 1024);
    int h = (int)size;
    int w = a3_text_width(wbuf, n, (int)size, 0, &h);
    return ((int64_t)w << 32) | (int64_t)(uint32_t)h;
}

// W2：文本命中测试（坐标 ↔ 字符索引），O(n)
static int a3_text_caret_adv(const char* utf8, int size, int family,
                             int* adv, int cap, int* ncp) {
    uint16_t wbuf[1024];
    int n = a3_utf8_to_w(utf8, wbuf, 1024);
    A3FONT* ord[A3_MAX_FALLBACK];
    int nord = a3_native_order(family, ord);
    int i = 0, cpn = 0;
    while (i < n && cpn < cap) {
        unsigned cp;
        A3FONT* f;
        i = a3_native_next_cp(wbuf, n, i, &cp);
        f = nord > 0 ? a3_pick_font(ord, nord, cp) : 0;
        // 没有任何字体时也要给个合理推定：ASCII 半角、其余全角
        adv[cpn] = f ? a3f_advance(f, cp, size) : ((cp < 0x80) ? (size / 2) : size);
        cpn++;
    }
    if (ncp) *ncp = cpn;
    return 1;
}

int64_t a3_text_hit_test(const char* utf8, int64_t size, int64_t family, int64_t px) {
    static int adv[1024];
    int ncp = 0, i, x = 0, best = 0;
    int64_t bestd = 0;
    if (!utf8) return 0;
    if (size <= 0) size = 16;
    a3_text_caret_adv(utf8, (int)size, (int)family, adv, 1024, &ncp);
    bestd = (px < 0) ? -px : px;
    for (i = 0; i < ncp; i++) {
        int mid = x + adv[i] / 2;          // 过半就归到后一个边界
        if (px > mid) { x += adv[i]; continue; }
        {
            int64_t d = px - x;
            if (d < 0) d = -d;
            if (d < bestd) { bestd = d; best = i; }
        }
        return best;
    }
    return ncp;
}

// 第 index 个码点边界的 x 偏移（画光标用）
int64_t a3_text_index_x(const char* utf8, int64_t size, int64_t family, int64_t index) {
    static int adv[1024];
    int ncp = 0, i, x = 0;
    if (!utf8) return 0;
    if (size <= 0) size = 16;
    if (index < 0) index = 0;
    a3_text_caret_adv(utf8, (int)size, (int)family, adv, 1024, &ncp);
    if (index > ncp) index = ncp;
    for (i = 0; i < (int)index; i++) x += adv[i];
    return x;
}

int64_t a3_text(int64_t win, int64_t x, int64_t y, int64_t size, int64_t color, int64_t alpha, int64_t family, const char* utf8, int64_t align, int64_t wrap, int64_t maxw) {
    int i = a3_win_index(win);
    A3Window* w;
    uint16_t wbuf[1024];
    int n;
    int tw, th;
    int x0;
    A3_HDC dc;
    A3_HGDIOBJ bmp, oldbmp, oldfont;
    A3_BITMAPINFO bmi;
    void* bits = 0;
    int bw, bh;
    int row, col;
    if (i < 0) return a3_set_error(A3_E_WIN_MISSING, "文本");
    w = &g.wins[i];
    n = a3_utf8_to_w(utf8, wbuf, 1024);
    if (n <= 0) return 0;
    tw = 0; th = (int)size;
    tw = a3_text_width(wbuf, n, (int)size, (int)family, &th);
    if (tw <= 0) return 0;
    if (th <= 0) th = (int)size;
    // 自动换行：一次扫描的线性排版。
    if (wrap == 1 && maxw > 0 && tw > maxw) {
        // 每个码点：在 UTF-16 里的起点 + 推进量（代理对算一个码点）
        static int cp_at[1024];
        static int cp_adv[1024];
        int cpn = 0;
        int k2 = 0;
        int line_h;
        {
            A3FONT* nf0 = a3_native_font((int)family);
            while (k2 < n && cpn < 1024) {
                unsigned cp;
                int nx = a3_native_next_cp(wbuf, n, k2, &cp);
                cp_at[cpn] = k2;
                if (nf0) {
                    A3FONT* ord[A3_MAX_FALLBACK];
                    int nord = a3_native_order((int)family, ord);
                    A3FONT* pf = a3_pick_font(ord, nord, cp);
                    cp_adv[cpn] = pf ? a3f_advance(pf, cp, (int)size) : 0;
                } else {
                    cp_adv[cpn] = a3_text_width(wbuf + k2, nx - k2, (int)size, (int)family, 0);
                }
                cpn++;
                k2 = nx;
            }
            line_h = (int)th + 2;
            if (nf0) {
                int lh = a3f_line_height(nf0, (int)size);
                if (lh > 0) line_h = lh;
            }
        }
        {
            int pos = 0;
            int line = 0;
            int total = tw;
            while (pos < cpn && line < 64) {
                int take = 0;
                int acc = 0;
                while (pos + take < cpn && acc + cp_adv[pos + take] <= maxw) {
                    acc += cp_adv[pos + take];
                    take++;
                }
                if (take <= 0) take = 1;                 // 一个字符就超宽：也至少放一个，避免死循环
                {
                    int u16from = cp_at[pos];
                    int u16to = (pos + take < cpn) ? cp_at[pos + take] : n;
                    char linebuf[8192];
                    int blen = WideCharToMultiByte(65001, 0, wbuf + u16from, u16to - u16from,
                                                   linebuf, (int)sizeof(linebuf) - 1, 0, 0);
                    if (blen > 0) {
                        linebuf[blen] = 0;
                        a3_text(win, x, y - line * line_h, size, color, alpha, family, linebuf,
                                align, 0, maxw);
                    }
                }
                pos += take;
                line++;
            }
            return total;
        }
    }
    // 最大宽：v1.0 先做截断 + 省略号（逐字回退，保证不越界）。
    if (maxw > 0 && tw > maxw) {
        while (n > 1) {
            int nw;
            wbuf[n - 1] = 0;
            nw = a3_text_width(wbuf, n - 1, (int)size, (int)family, 0);
            if (nw <= maxw) { n = n - 1; tw = nw; break; }
            n = n - 1;
        }
        if (n >= 1 && a3_text_width(wbuf, n, (int)size, (int)family, 0) + (int)size <= maxw) {
            wbuf[n] = 0x2026; wbuf[n + 1] = 0; n = n + 1;
            tw = a3_text_width(wbuf, n, (int)size, (int)family, 0);
        }
    }
    x0 = (int)x;
    if (align == 1) x0 -= tw / 2;
    else if (align == 2) x0 -= tw;

    // 内置光栅优先：有字体就用它，不再建 DIB/TextOutW
    {
        A3FONT* nf = a3_native_font((int)family);
        if (nf) {
            A3FONT* ord[A3_MAX_FALLBACK];
            int nord = a3_native_order(family, ord);
            (void)a3_text_draw_native(ord, nord, w, x0, (int)y, (int)size, (uint32_t)color, (int)alpha, wbuf, n);
            return tw;
        }
        if (a3_text_mode() == 2) return 0;   // 强制 native 且无字体：什么都不画
    }

#ifdef A3UI_NO_GDI_TEXT
    // 去 GDI 构建：没有字体就不画（TextOutW/SetBkMode/SetTextColor 全部编掉）
    (void)dc; (void)bmp; (void)oldbmp; (void)oldfont; (void)bits; (void)bmi; (void)bw; (void)bh;
    return 0;
#else
    bw = tw + 8;
    bh = th + 8;
    if (bw <= 0 || bh <= 0 || bw > 4096 || bh > 4096) return 0;
    dc = CreateCompatibleDC(0);
    if (!dc) return 0;
    a3_memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = 40;
    bmi.bmiHeader.biWidth = bw;
    bmi.bmiHeader.biHeight = -bh;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmp = CreateDIBSection(dc, &bmi, 0, &bits, 0, 0);
    if (!bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        DeleteDC(dc);
        return 0;
    }
    oldbmp = SelectObject(dc, bmp);
    oldfont = SelectObject(dc, a3_font((int)size, (int)family));
    SetBkMode(dc, 1 /*TRANSPARENT*/);
    SetTextColor(dc, 0x00FFFFFF);
    TextOutW(dc, 4, 4, wbuf, n);
    {
        uint32_t* px = (uint32_t*)bits;
        for (row = 0; row < bh; row++) {
            int ly = (int)y + (th - 1 - row);
            for (col = 0; col < bw; col++) {
                uint32_t p = px[row * bw + col];
                int cov = (int)(p & 0xFF);
                int cg = (int)((p >> 8) & 0xFF);
                int cr = (int)((p >> 16) & 0xFF);
                // ClearType 的 R/G/B 覆盖率不等；取最大通道，避免只用蓝色导致笔画偏细。
                if (cg > cov) cov = cg;
                if (cr > cov) cov = cr;
                if (cov <= 0) continue;
                {
                    int a = cov * (int)alpha / 255;
                    int lx = x0 + (col - 4);
                    if (a <= 0) continue;
                    a3_put(w, lx, ly, (uint32_t)color, a);
                }
            }
        }
    }
    SelectObject(dc, oldfont);
    SelectObject(dc, oldbmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    return tw;
#endif  // A3UI_NO_GDI_TEXT
}

// W2 后半：富文本 run（同一行里多字体 / 多字号 / 多颜色）
// 做成流式接口而不是传结构体数组：
// a3_run_begin(win,x,y,size,color,alpha,family) → 一段文本流的起点与默认样式
// a3_run_text(utf8, color, size, family)        → 追加一段（传 -1 表示沿用默认）
// a3_run_end()                                  → 返回这一行的总推进宽度
// 各段共用 a3_text 的字体回退、缓存和度量。
static struct {
    int active;
    int64_t win;
    int x0;
    int pen;
    int y;
    int size;
    int color;
    int alpha;
    int family;
} g_run;

int64_t a3_run_begin(int64_t win, int64_t x, int64_t y, int64_t size, int64_t color,
                     int64_t alpha, int64_t family) {
    if (a3_win_index(win) < 0) return a3_set_error(A3_E_WIN_MISSING, "富文本");
    if (size <= 0) size = 16;
    g_run.active = 1;
    g_run.win = win;
    g_run.x0 = (int)x;
    g_run.pen = (int)x;
    g_run.y = (int)y;
    g_run.size = (int)size;
    g_run.color = (int)color;
    g_run.alpha = (int)alpha;
    g_run.family = (int)family;
    return 1;
}

int64_t a3_run_text(const char* utf8, int64_t color, int64_t size, int64_t family) {
    int w;
    if (!g_run.active) return a3_set_error(A3_E_WIN_MISSING, "富文本未开始");
    if (!utf8 || !utf8[0]) return 0;
    w = (int)a3_text(g_run.win, g_run.pen, g_run.y,
                     (size > 0) ? (int)size : g_run.size,
                     (color >= 0) ? (uint32_t)color : (uint32_t)g_run.color,
                     g_run.alpha,
                     (family >= 0) ? (int)family : g_run.family,
                     utf8, 0, 0, 0);
    g_run.pen += w;
    return w;
}

// 返回从起点算起的总推进宽度
int64_t a3_run_end(void) {
    int total;
    if (!g_run.active) return 0;
    g_run.active = 0;
    total = g_run.pen - g_run.x0;   // 返回宽度，不是绝对笔位置
    return total;
}

// 当前推进量（相对起点）：段间插图标/下划线时用
int64_t a3_run_pen(void) { return g_run.active ? (int64_t)(g_run.pen - g_run.x0) : 0; }
// 剪贴板（输入框 Ctrl+C/V；CF_UNICODETEXT）
static char g_clip_buf[8192*3+1];
int64_t a3_clip_set(const char* utf8) {
#ifdef _WIN32
    void* u;
    void* k;
    typedef int (WINAPI *PFN_OPEN)(void*);
    typedef int (WINAPI *PFN_EMPTY)(void);
    typedef void* (WINAPI *PFN_SET)(uint32_t, void*);
    typedef int (WINAPI *PFN_CLOSE)(void);
    typedef void* (WINAPI *PFN_GALLOC)(uint32_t, size_t);
    typedef void* (WINAPI *PFN_GLOCK)(void*);
    typedef int (WINAPI *PFN_GUNLOCK)(void*);
    typedef int (WINAPI *PFN_GFREE)(void*);
    PFN_OPEN op; PFN_EMPTY em; PFN_SET st; PFN_CLOSE cl;
    PFN_GALLOC ga; PFN_GLOCK gl; PFN_GUNLOCK gu; PFN_GFREE gf;
    uint16_t wbuf[8192];
    int n, i, ok = 0;
    void* mem;
    if (!utf8) return 0;
    // 剪切只有在完整文本交给系统后才可删除原选区。拒绝截断与无效输入。
    n = MultiByteToWideChar(65001, 8, utf8, -1, wbuf, 8192);
    if (n <= 0) return 0;
    u = GetModuleHandleA("user32.dll");
    k = GetModuleHandleA("kernel32.dll");
    if (!u || !k) return 0;
    op = (PFN_OPEN)GetProcAddress(u, "OpenClipboard");
    em = (PFN_EMPTY)GetProcAddress(u, "EmptyClipboard");
    st = (PFN_SET)GetProcAddress(u, "SetClipboardData");
    cl = (PFN_CLOSE)GetProcAddress(u, "CloseClipboard");
    ga = (PFN_GALLOC)GetProcAddress(k, "GlobalAlloc");
    gl = (PFN_GLOCK)GetProcAddress(k, "GlobalLock");
    gu = (PFN_GUNLOCK)GetProcAddress(k, "GlobalUnlock");
    gf = (PFN_GFREE)GetProcAddress(k, "GlobalFree");
    if (!op || !em || !st || !cl || !ga || !gl || !gu || !gf) return 0;
    mem = ga(0x0002u /*GMEM_MOVEABLE*/, (size_t)n * 2u);
    if (!mem) return 0;
    void* dst = gl(mem);
    if (!dst) { gf(mem); return 0; }
    a3_memcpy(dst,wbuf,(size_t)n*2u);
    gu(mem);
    for (i = 0; i < 20; i++) { if (op(0)) { ok = 1; break; } Sleep(5); }
    if (!ok) { gf(mem); return 0; }
    ok = em() && st(13 /*CF_UNICODETEXT*/, mem) != 0;
    cl();
    if (!ok) gf(mem);
    return ok;
#else
    (void)utf8;
    return 0;
#endif
}

const char* a3_clip_get(void) {
#ifdef _WIN32
    void* u;
    void* k;
    typedef int (WINAPI *PFN_OPEN)(void*);
    typedef void* (WINAPI *PFN_GET)(uint32_t);
    typedef int (WINAPI *PFN_CLOSE)(void);
    typedef void* (WINAPI *PFN_GLOCK)(void*);
    typedef int (WINAPI *PFN_GUNLOCK)(void*);
    PFN_OPEN op; PFN_GET gt; PFN_CLOSE cl; PFN_GLOCK gl; PFN_GUNLOCK gu;
    void* mem;
    const uint16_t* src;
    int i, ok = 0, n = 0;
    g_clip_buf[0] = 0;
    u = GetModuleHandleA("user32.dll");
    k = GetModuleHandleA("kernel32.dll");
    if (!u || !k) return g_clip_buf;
    op = (PFN_OPEN)GetProcAddress(u, "OpenClipboard");
    gt = (PFN_GET)GetProcAddress(u, "GetClipboardData");
    cl = (PFN_CLOSE)GetProcAddress(u, "CloseClipboard");
    gl = (PFN_GLOCK)GetProcAddress(k, "GlobalLock");
    gu = (PFN_GUNLOCK)GetProcAddress(k, "GlobalUnlock");
    if (!op || !gt || !cl || !gl || !gu) return g_clip_buf;
    for (i = 0; i < 20; i++) { if (op(0)) { ok = 1; break; } Sleep(5); }
    if (!ok) return g_clip_buf;
    mem = gt(13);
    if (mem) {
        src = (const uint16_t*)gl(mem);
        if (src) {
            n = WideCharToMultiByte(65001, 0, src, -1, g_clip_buf, (int)sizeof(g_clip_buf) - 1, 0, 0);
            gu(mem);
        }
    }
    cl();
    if (n <= 0) g_clip_buf[0] = 0;
    return g_clip_buf;
#else
    return "";
#endif
}

#define A3_MAX_IMAGES 128
typedef struct {
    int used;
    char path[A3_MAX_PATH];
    int w, h;
    unsigned char* rgba;
    int64_t bytes;
    int64_t tick;
    int is_svg;
    NSVGimage* svg;
    char* svg_src;       // nsvgParse 可能引用输入串；与 svg 同生命周期
    int frame_count;     // GIF 全部帧；静态图为 1
    int* frame_delays;   // GIF 帧延迟（厘秒），stb 分配
} A3Image;
static A3Image g_a3_images[A3_MAX_IMAGES];
static int64_t g_img_tick = 0;
static int64_t g_img_total = 0;
static int64_t g_img_evictions = 0;

static void a3_image_cache_add(int slot, int64_t bytes) {
    int i;
    g_a3_images[slot].tick = ++g_img_tick;
    g_img_total += bytes;
    while (g_img_total > 64 * 1024 * 1024) {
        int victim = -1;
        int64_t best = 0;
        for (i = 0; i < A3_MAX_IMAGES; i++) {
            if (!g_a3_images[i].used || i == slot) continue;
            if (victim < 0 || g_a3_images[i].tick < best) { victim = i; best = g_a3_images[i].tick; }
        }
        if (victim < 0) break;
        g_img_evictions++;
        a3_image_free(victim + 1);
    }
}

static int a3_is_svg_path(const char* path) {
    int n = a3_strlen(path);
    const char* e;
    if (n < 4) return 0;
    e = path + n - 4;
    if (e[0] != '.') return 0;
    return (e[1] == 's' || e[1] == 'S') && (e[2] == 'v' || e[2] == 'V') &&
           (e[3] == 'g' || e[3] == 'G');
}

static int a3_is_gif_path(const char* path) {
    int n = a3_strlen(path);
    const char* e;
    if (n < 4) return 0;
    e = path + n - 4;
    if (e[0] != '.') return 0;
    return (e[1] == 'g' || e[1] == 'G') && (e[2] == 'i' || e[2] == 'I') &&
           (e[3] == 'f' || e[3] == 'F');
}

static char* a3_read_file_bytes_raw(const char* path, int64_t* out_len) {
#ifdef _WIN32
    A3_HFILE h;
    uint32_t size, got;
    char* buf;
    uint16_t wpath[1024];
    if (out_len) *out_len = 0;
    if (!path) return 0;
    if (a3_utf8_to_w(path, wpath, 1024) <= 0) return 0;
    h = CreateFileW(wpath, 0x80000000u /*GENERIC_READ*/, 1 /*FILE_SHARE_READ*/, 0, 3 /*OPEN_EXISTING*/, 0x80, 0);
    if (h == (A3_HFILE)(intptr_t)-1 || h == 0) return 0;
    size = GetFileSize(h, 0);
    if (size == 0 || size > 64u * 1024u * 1024u) { CloseHandle(h); return 0; }
    buf = (char*)a3_alloc(size);
    if (!buf) { CloseHandle(h); return 0; }
    got = 0;
    if (!ReadFile(h, buf, size, &got, 0) || got == 0) {
        a3_free(buf);
        CloseHandle(h);
        return 0;
    }
    CloseHandle(h);
    if (out_len) *out_len = (int64_t)got;
    return buf;
#else
    (void)path; (void)out_len;
    return 0;
#endif
}

// 运行时资源以 exe 目录为基准，开发期以工程根为基准。
// 先按调用方给的路径（cwd/工程根）读取，失败再试 exe 目录、AUI3_PROJECT_ROOT。
static int a3_path_is_abs(const char* p) {
    if (!p || !p[0]) return 0;
    if (p[0] == '/' || p[0] == '\\') return 1;
    if (p[1] == ':' && ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z'))) return 1;
    return 0;
}

static int a3_exe_dir(char* out, int cap) {
    int n, i;
    if (!out || cap <= 1) return 0;
    n = (int)GetModuleFileNameA(0, out, (uint32_t)cap);
    if (n <= 0 || n >= cap) return 0;
    i = n - 1;
    while (i >= 0 && out[i] != '\\' && out[i] != '/') i--;
    if (i <= 0) return 0;
    out[i] = 0;
    return 1;
}

static char* a3_read_file_bytes(const char* path, int64_t* out_len) {
    char dir[1024];
    char full[2048];
    char* r;
    if (out_len) *out_len = 0;
    r = a3_read_file_bytes_raw(path, out_len);
    if (r) return r;
    if (!path || !path[0] || a3_path_is_abs(path)) return 0;
    if (a3_exe_dir(dir, (int)sizeof(dir))) {
        if (a3_strlen(dir) + a3_strlen(path) + 2 < sizeof(full)) {
            a3_strcpy(full, dir);
            a3_strcat(full, "\\");
            a3_strcat(full, path);
            r = a3_read_file_bytes_raw(full, out_len);
            if (r) return r;
        }
    }
    {
        uint32_t n = GetEnvironmentVariableA("AUI3_PROJECT_ROOT", dir, (uint32_t)sizeof(dir));
        if (n > 0 && n < sizeof(dir) && a3_strlen(dir) + a3_strlen(path) + 2 < sizeof(full)) {
            a3_strcpy(full, dir);
            a3_strcat(full, "\\");
            a3_strcat(full, path);
            r = a3_read_file_bytes_raw(full, out_len);
            if (r) return r;
        }
    }
    return 0;
}

int64_t a3_image_load(const char* path) {
    int i;
    int free_slot = -1;
    int64_t len = 0;
    char* data;
    int w = 0, h = 0, comp = 0;
    unsigned char* rgba;
    int is_svg = 0;
    NSVGimage* svg = 0;
    char* svg_src = 0;
    if (!path || !path[0]) return -1;
    for (i = 0; i < A3_MAX_IMAGES; i++) {
        if (g_a3_images[i].used && a3_strcmp(g_a3_images[i].path, path) == 0) {
            g_a3_images[i].tick = ++g_img_tick;
            return i + 1;
        }
        if (!g_a3_images[i].used && free_slot < 0) free_slot = i;
    }
    if (free_slot < 0) return -1;
    data = a3_read_file_bytes(path, &len);
    if (!data || len <= 0) {
        if (data) a3_free(data);
        return -1;
    }
    is_svg = a3_is_svg_path(path);
    if (is_svg) {
        // nsvgParse 需要 NUL 结尾且会修改输入串；自己保留一份到图片释放。
        svg_src = (char*)a3_alloc((size_t)len + 1u);
        if (!svg_src) { a3_free(data); return -1; }
        a3_memcpy(svg_src, data, (size_t)len);
        svg_src[len] = 0;
        a3_free(data);
        svg = nsvgParse(svg_src, "px", 96.0f);
        if (!svg) { a3_free(svg_src); a3_set_error(A3_E_RES_FORMAT, "SVG 解析失败"); return -1; }
        w = (int)(svg->width + 0.5f);
        h = (int)(svg->height + 0.5f);
        if (w <= 0 || h <= 0 || w > 4096 || h > 4096) {
            nsvgDelete(svg);
            a3_free(svg_src);
            a3_set_error(A3_E_RES_FORMAT, "SVG 尺寸无效");
            return -1;
        }
        g_a3_images[free_slot].used = 1;
        a3_strncpy(g_a3_images[free_slot].path, path, A3_MAX_PATH);
        g_a3_images[free_slot].w = w;
        g_a3_images[free_slot].h = h;
        g_a3_images[free_slot].rgba = 0;
        g_a3_images[free_slot].bytes = (int64_t)len;
        g_a3_images[free_slot].is_svg = 1;
        g_a3_images[free_slot].svg = svg;
        g_a3_images[free_slot].svg_src = svg_src;
        g_a3_images[free_slot].frame_count = 1;
        g_a3_images[free_slot].frame_delays = 0;
        a3_image_cache_add(free_slot, (int64_t)len);
        return free_slot + 1;
    }
    if (a3_is_gif_path(path)) {
        int frames = 0;
        int* delays = 0;
        rgba = stbi_load_gif_from_memory((const stbi_uc*)data, (int)len, &delays,
                                         &w, &h, &frames, &comp, 4);
        a3_free(data);
        if (!rgba || frames <= 0 || w <= 0 || h <= 0) {
            if (rgba) stbi_image_free(rgba);
            if (delays) stbi_image_free(delays);
            a3_set_error(A3_E_RES_FORMAT, "GIF 解码失败");
            return -1;
        }
        if (w > 4096 || h > 4096 || frames > 4096) {
            stbi_image_free(rgba);
            if (delays) stbi_image_free(delays);
            a3_set_error(A3_E_RES_FORMAT, "GIF 尺寸/帧数超限");
            return -1;
        }
        g_a3_images[free_slot].used = 1;
        a3_strncpy(g_a3_images[free_slot].path, path, A3_MAX_PATH);
        g_a3_images[free_slot].w = w;
        g_a3_images[free_slot].h = h;
        g_a3_images[free_slot].rgba = rgba;
        g_a3_images[free_slot].bytes = (int64_t)w * (int64_t)h * 4 * (int64_t)frames;
        g_a3_images[free_slot].is_svg = 0;
        g_a3_images[free_slot].svg = 0;
        g_a3_images[free_slot].svg_src = 0;
        g_a3_images[free_slot].frame_count = frames;
        g_a3_images[free_slot].frame_delays = delays;
        a3_image_cache_add(free_slot, (int64_t)w * (int64_t)h * 4 * (int64_t)frames);
        return free_slot + 1;
    }
    rgba = stbi_load_from_memory((const stbi_uc*)data, (int)len, &w, &h, &comp, 4);
    a3_free(data);
    if (!rgba || w <= 0 || h <= 0) {
        if (rgba) stbi_image_free(rgba);
        return -1;
    }
    if (w > 4096 || h > 4096) { stbi_image_free(rgba); return -1; }
    g_a3_images[free_slot].used = 1;
    a3_strncpy(g_a3_images[free_slot].path, path, A3_MAX_PATH);
    g_a3_images[free_slot].w = w;
    g_a3_images[free_slot].h = h;
    g_a3_images[free_slot].rgba = rgba;
    g_a3_images[free_slot].bytes = (int64_t)w * (int64_t)h * 4;
    g_a3_images[free_slot].is_svg = 0;
    g_a3_images[free_slot].svg = 0;
    g_a3_images[free_slot].svg_src = 0;
    g_a3_images[free_slot].frame_count = 1;
    g_a3_images[free_slot].frame_delays = 0;
    a3_image_cache_add(free_slot, (int64_t)w * (int64_t)h * 4);
    return free_slot + 1;
}

// a3_pixels 输出自上而下的 BGRA。句柄为 0 时创建图片，后续帧复用同尺寸的像素区。
int64_t a3_image_bgra(int64_t img, int64_t w, int64_t h, int64_t addr, int64_t bytes) {
    int slot;
    A3Image* im;
    const unsigned char* src = (const unsigned char*)(intptr_t)addr;
    if (!src || w < 1 || h < 1 || w > 4096 || h > 4096 || bytes < w*h*4) return -1;
    if (img == 0) {
        for (slot = 0; slot < A3_MAX_IMAGES && g_a3_images[slot].used; ++slot) {}
        if (slot == A3_MAX_IMAGES) return -1;
        im = &g_a3_images[slot];
        im->rgba = (unsigned char*)a3_alloc((size_t)(w*h*4));
        if (!im->rgba) return -1;
        im->used = 1;
        im->w = (int)w;
        im->h = (int)h;
        im->frame_count = 1;
        im->bytes = w*h*4;
        a3_image_cache_add(slot, im->bytes);
    } else {
        if (img < 1 || img > A3_MAX_IMAGES) return -1;
        slot = (int)img - 1;
        im = &g_a3_images[slot];
        if (!im->used || im->path[0] || im->w != w || im->h != h || !im->rgba) return -1;
        im->tick = ++g_img_tick;
    }
    for (size_t i = 0; i < (size_t)im->bytes; i += 4) {
        im->rgba[i] = src[i+2];
        im->rgba[i+1] = src[i+1];
        im->rgba[i+2] = src[i];
        im->rgba[i+3] = src[i+3];
    }
    return slot + 1;
}

int64_t a3_image_frame_count(int64_t h) {
    int i = (int)h - 1;
    if (i < 0 || i >= A3_MAX_IMAGES || !g_a3_images[i].used) return 0;
    return g_a3_images[i].frame_count > 0 ? g_a3_images[i].frame_count : 1;
}

int64_t a3_image_frame_delay(int64_t h, int64_t frame) {
    int i = (int)h - 1;
    int f;
    if (i < 0 || i >= A3_MAX_IMAGES || !g_a3_images[i].used) return 0;
    if (!g_a3_images[i].frame_delays) return 100;
    f = (int)frame;
    if (f < 0) f = 0;
    if (f >= g_a3_images[i].frame_count) f = g_a3_images[i].frame_count - 1;
    if (g_a3_images[i].frame_delays[f] <= 0) return 100;
    if (g_a3_images[i].frame_delays[f] < 20) return 20;
    return (int64_t)g_a3_images[i].frame_delays[f];
}

int64_t a3_image_size(int64_t h) {
    int i = (int)h - 1;
    if (i < 0 || i >= A3_MAX_IMAGES || !g_a3_images[i].used) return 0;
    return ((int64_t)g_a3_images[i].w << 32) | (int64_t)(uint32_t)g_a3_images[i].h;
}

static int a3_image_draw_svg(int wi, A3Image* im, int x, int y, int dw, int dh, int a, int rr) {
    NSVGrasterizer* r;
    unsigned char* buf;
    float sx, sy, scale;
    int ty, tx;
    if (!im->svg) return a3_set_error(A3_E_RES_FORMAT, "SVG 句柄无效");
    r = nsvgCreateRasterizer();
    if (!r) return a3_set_error(A3_E_INTERNAL, "SVG 光栅器创建失败");
    buf = (unsigned char*)a3_alloc((size_t)dw * (size_t)dh * 4u);
    if (!buf) { nsvgDeleteRasterizer(r); return a3_set_error(A3_E_LIMIT, "SVG 光栅缓冲分配失败"); }
    sx = (float)dw / (float)im->w;
    sy = (float)dh / (float)im->h;
    scale = sx < sy ? sx : sy;
    if (scale <= 0.0f) scale = 1.0f;
    nsvgRasterize(r, im->svg, 0.0f, 0.0f, scale, buf, dw, dh, dw * 4);
    for (ty = 0; ty < dh; ty++) {
        int ly = y + ty;
        int srow = dh - 1 - ty;   // nanosvg 输出行 0 在上；AUI 左下原点
        for (tx = 0; tx < dw; tx++) {
            unsigned char* p;
            int sa;
            if (x + tx < 0 || ly < 0 || x + tx >= g.wins[wi].canvas_w || ly >= g.wins[wi].canvas_h) continue;
            if (rr > 0) {
                int dx = 0, dy = 0;
                if (tx < rr) dx = rr - tx;
                else if (tx >= dw - rr) dx = tx - (dw - rr - 1);
                if (ty < rr) dy = rr - ty;
                else if (ty >= dh - rr) dy = ty - (dh - rr - 1);
                if (dx > 0 && dy > 0 && dx * dx + dy * dy > rr * rr) continue;
            }
            p = buf + ((size_t)srow * (size_t)dw + (size_t)tx) * 4u;
            sa = (int)p[3] * a / 255;
            if (sa > 0) {
                uint32_t rgb = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[2];
                a3_put(&g.wins[wi], x + tx, ly, rgb, sa);
            }
        }
    }
    a3_free(buf);
    nsvgDeleteRasterizer(r);
    return 1;
}

int64_t a3_image_draw_frame(int64_t win, int64_t img, int64_t frame, int64_t x, int64_t y, int64_t w, int64_t h, int64_t alpha, int64_t radius) {
    int wi = a3_win_index(win);
    int ii = (int)img - 1;
    A3Image* im;
    int dw = (int)w, dh = (int)h, rr = (int)radius;
    int ty, tx;
    int a = (int)alpha;
    int f;
    unsigned char* base;
    if (wi < 0) return a3_set_error(A3_E_WIN_MISSING, "图片");
    if (ii < 0 || ii >= A3_MAX_IMAGES || !g_a3_images[ii].used) return a3_set_error(A3_E_RES_MISSING, "图片句柄无效");
    im = &g_a3_images[ii];
    if (dw <= 0 || dh <= 0) return 0;
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    if (rr > 0) {
        int maxr = dw < dh ? dw / 2 : dh / 2;
        if (rr > maxr) rr = maxr;
    }
    if (im->is_svg) {
        return a3_image_draw_svg(wi, im, (int)x, (int)y, dw, dh, a, rr);
    }
    if (im->frame_count <= 0) im->frame_count = 1;
    f = (int)frame;
    if (f < 0) f = 0;
    f = f % im->frame_count;
    base = im->rgba ? im->rgba + (size_t)f * (size_t)im->w * (size_t)im->h * 4u : 0;
    if (!base) return a3_set_error(A3_E_RES_MISSING, "图片帧无效");
    for (ty = 0; ty < dh; ty++) {
        int ly = (int)y + ty;
        int sy = (dh - 1 - ty) * im->h / dh;
        for (tx = 0; tx < dw; tx++) {
            int lx = (int)x + tx;
            int sx = tx * im->w / dw;
            if (lx < 0 || ly < 0 || lx >= g.wins[wi].canvas_w || ly >= g.wins[wi].canvas_h) continue;
            if (rr > 0) {
                int dx = 0, dy = 0;
                if (tx < rr) dx = rr - tx;
                else if (tx >= dw - rr) dx = tx - (dw - rr - 1);
                if (ty < rr) dy = rr - ty;
                else if (ty >= dh - rr) dy = ty - (dh - rr - 1);
                if (dx > 0 && dy > 0 && dx * dx + dy * dy > rr * rr) continue;
            }
            {
                unsigned char* p = base + ((size_t)sy * (size_t)im->w + (size_t)sx) * 4u;
                int sa = (int)p[3] * a / 255;
                if (sa > 0) {
                    uint32_t rgb = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[2];
                    a3_put(&g.wins[wi], lx, ly, rgb, sa);
                }
            }
        }
    }
    return 1;
}

int64_t a3_image_draw(int64_t win, int64_t img, int64_t x, int64_t y, int64_t w, int64_t h, int64_t alpha, int64_t radius) {
    return a3_image_draw_frame(win, img, 0, x, y, w, h, alpha, radius);
}

int64_t a3_image_free(int64_t img) {
    int i = (int)img - 1;
    if (i < 0 || i >= A3_MAX_IMAGES || !g_a3_images[i].used) return 0;
    if (g_a3_images[i].rgba) stbi_image_free(g_a3_images[i].rgba);
    if (g_a3_images[i].frame_delays) stbi_image_free(g_a3_images[i].frame_delays);
    if (g_a3_images[i].svg) nsvgDelete(g_a3_images[i].svg);
    if (g_a3_images[i].svg_src) a3_free(g_a3_images[i].svg_src);
    g_img_total -= g_a3_images[i].bytes;
    if (g_img_total < 0) g_img_total = 0;
    a3_memset(&g_a3_images[i], 0, sizeof(A3Image));
    return 1;
}

int64_t a3_image_cache_clear(void) {
    int i;
    for (i = 0; i < A3_MAX_IMAGES; i++) {
        if (g_a3_images[i].used) a3_image_free(i + 1);
    }
    g_img_total = 0;
    return 1;
}

int64_t a3_image_cache_bytes(void) { return g_img_total; }
int64_t a3_image_cache_evictions(void) { return g_img_evictions; }

const char* a3_debug_overlay(void) {
    a3_strcpy(g.info_buf, "AUI3 M1 | fps=? | backend=CPU | win=? | layer=? | id=?");
    return g.info_buf;
}

// ABI 层：AT 侧通过 外部("atl_a3_*") 类型化声明调用。
//       AtlObj*（AT 侧 s，装箱字符串）；字符串返回为 AtlObj*（AT 侧 -> s）。
#ifndef AUI3_SELFTEST
static const char* a3w_str(AtlObj* v) {
    if (!v) return "";
    return atl_to_cstr(v);
}

long long atl_a3_init(long long headless) { return a3_init(headless); }
long long atl_a3_should_quit(void) { return a3_should_quit(); }
long long atl_a3_render_active(void) { return a3_render_active(); }
long long atl_a3_shutdown(void) { return a3_shutdown(); }
long long atl_a3_is_init(void) { return a3_is_init(); }
long long atl_a3_limits(long long a, long long b, long long c, long long d, long long e) { return a3_limits(a, b, c, d, e); }
long long atl_a3_set_strict(long long on) { return a3_set_strict(on); }
long long atl_a3_set_debug(long long on) { return a3_set_debug(on); }
long long atl_a3_set_backend(long long b) { return a3_set_backend(b); }
long long atl_a3_backend_cap(long long b) { return a3_backend_cap(b); }
AtlObj*  atl_a3_backend_info(void) { return atl_str(a3_backend_info()); }

long long atl_a3_layer(long long n) { return a3_layer(n); }
long long atl_a3_sublayer(long long n) { return a3_sublayer(n); }
long long atl_a3_set_parent(long long parent) { return a3_set_parent(parent); }
long long atl_a3_independent(long long on) { return a3_independent(on); }
long long atl_a3_create(long long w, long long h, AtlObj* title) { return a3_create(w, h, a3w_str(title)); }
long long atl_a3_create_ex(long long w, long long h, AtlObj* title, AtlObj* path) { return a3_create_ex(w, h, a3w_str(title), a3w_str(path)); }
long long atl_a3_title(long long win, AtlObj* title) { return a3_title(win, a3w_str(title)); }
long long atl_a3_pos(long long win, long long x, long long y) { return a3_pos(win, x, y); }
long long atl_a3_size(long long win, long long w, long long h) { return a3_size(win, w, h); }
long long atl_a3_border(long long win, long long on) { return a3_border(win, on); }
long long atl_a3_drag(long long win, long long on) { return a3_drag(win, on); }
long long atl_a3_begin_drag(long long win) { return a3_begin_drag(win); }
long long atl_a3_minimize(long long win) { return a3_minimize(win); }
long long atl_a3_maximize(long long win, long long on) { return a3_maximize(win, on); }
long long atl_a3_topmost(long long win, long long mode) { return a3_topmost(win, mode); }
long long atl_a3_visible(long long win, long long on) { return a3_visible(win, on); }
long long atl_a3_fullscreen(long long win, long long on) { return a3_fullscreen(win, on); }
long long atl_a3_window_alpha(long long win, long long a) { return a3_window_alpha(win, a); }
long long atl_a3_destroy(long long win) { return a3_destroy(win); }
long long atl_a3_keep(long long win) { return a3_keep(win); }
long long atl_a3_hide(long long win) { return a3_hide(win); }
long long atl_a3_show(long long win, long long activate) { return a3_show(win, activate); }
long long atl_a3_register_hotkey(long long win, long long id, long long mods, long long vk) { return a3_register_hotkey(win, id, mods, vk); }
long long atl_a3_unregister_hotkey(long long win, long long id) { return a3_unregister_hotkey(win, id); }
long long atl_a3_clip_children(long long on) { return a3_clip_children(on); }
long long atl_a3_owner(long long win, long long owner) { return a3_owner(win, owner); }
long long atl_a3_modal(long long win, long long on) { return a3_modal(win, on); }
long long atl_a3_window_enabled(long long win) { return a3_window_enabled(win); }
long long atl_a3_find(AtlObj* path) { return a3_find(a3w_str(path)); }
long long atl_a3_id(long long win) { return a3_id(win); }
long long atl_a3_parent_id(long long win) { return a3_parent_id(win); }
AtlObj*  atl_a3_info(long long win) { return atl_str(a3_info(win)); }
long long atl_a3_dpi(long long win) { return a3_dpi(win); }
long long atl_a3_window_handle(long long win) { return a3_window_handle(win); }

long long atl_a3_resolution(long long win, long long w, long long h) { return a3_resolution(win, w, h); }
long long atl_a3_scale_mode(long long win, long long m) { return a3_scale_mode(win, m); }
long long atl_a3_canvas(long long win) { return a3_canvas(win); }
long long atl_a3_physical(long long win) { return a3_physical(win); }

long long atl_a3_begin(long long win) { return a3_begin(win); }
long long atl_a3_present(long long win) { return a3_present(win); }
long long atl_a3_present_all(void) { return a3_present_all(); }
long long atl_a3_present_pixel(long long win, long long x, long long y) { return a3_present_pixel(win, x, y); }
long long atl_a3_present_read_pixel(long long win, long long x, long long y) {
    int i = a3_win_index(win);
    if (i < 0) return -1;
    return a3_backend_read_pixel_ex(&g.wins[i], (int)x, (int)y);
}
long long atl_a3_frame_lock(void) { return a3_frame_lock(); }
long long atl_a3_frame_unlock(void) { return a3_frame_unlock(); }
long long atl_a3_clear(long long win, long long color, long long a) { return a3_clear(win, color, a); }
long long atl_a3_fill_rect(long long win, long long x, long long y, long long w, long long h, long long color, long long a) { return a3_fill_rect(win, x, y, w, h, color, a); }
long long atl_a3_fill_round(long long win, long long x, long long y, long long w, long long h, long long r, long long color, long long a) { return a3_fill_round(win, x, y, w, h, r, color, a); }
long long atl_a3_stroke_rect(long long win, long long x, long long y, long long w, long long h, long long t, long long color, long long a) { return a3_stroke_rect(win, x, y, w, h, t, color, a); }
long long atl_a3_line(long long win, long long x0, long long y0, long long x1, long long y1, long long color, long long a) { return a3_line(win, x0, y0, x1, y1, color, a); }
long long atl_a3_circle(long long win, long long cx, long long cy, long long r, long long color, long long a) { return a3_circle(win, cx, cy, r, color, a); }
long long atl_a3_fill_circle(long long win, long long cx, long long cy, long long r, long long color, long long a) { return a3_fill_circle(win, cx, cy, r, color, a); }
long long atl_a3_polygon(long long win, long long addr, long long n, long long color, long long a, long long fill) { return a3_polygon(win, addr, n, color, a, fill); }
// D1：路径几何 / 矩阵变换 的 ABI 包装（AT 侧只有一层薄转发）
long long atl_a3_transform_reset(void) { return a3_transform_reset(); }
long long atl_a3_transform_translate(long long tx, long long ty) { return a3_transform_translate(tx, ty); }
long long atl_a3_transform_scale(long long permille) { return a3_transform_scale(permille); }
long long atl_a3_transform_rotate(long long deg256) { return a3_transform_rotate(deg256); }
long long atl_a3_transform_push(void) { return a3_transform_push(); }
long long atl_a3_transform_pop(void) { return a3_transform_pop(); }
long long atl_a3_transform_matrix(long long a, long long b, long long c, long long d, long long x, long long y) {
    return a3_transform_matrix(a,b,c,d,x,y);
}
long long atl_a3_gradient_stop(long long pos, long long color) { return a3_gradient_stop(pos,color); }
long long atl_a3_path_fill_stops(long long win,long long x,long long y,long long x2,long long y2,long long a,long long radial,long long rule) {
    return a3_path_fill_stops(win,x,y,x2,y2,a,radial,rule);
}
long long atl_a3_surface(long long win,long long x,long long y,long long w,long long h,long long r,long long top,long long bottom,long long alpha,long long stroke,long long width) {
    return a3_surface(win,x,y,w,h,r,top,bottom,alpha,stroke,width);
}
long long atl_a3_shadow(long long win,long long x,long long y,long long w,long long h,long long r,long long blur,long long color,long long a) {
    return a3_shadow(win,x,y,w,h,r,blur,color,a);
}
long long atl_a3_path_begin(long long win) { return a3_path_begin(win); }
long long atl_a3_path_move_to(long long win, long long x, long long y) { return a3_path_move_to(win, x, y); }
long long atl_a3_path_line_to(long long win, long long x, long long y) { return a3_path_line_to(win, x, y); }
long long atl_a3_path_quad_to(long long win, long long cx, long long cy, long long x, long long y) { return a3_path_quad_to(win, cx, cy, x, y); }
long long atl_a3_path_cubic_to(long long win, long long ax, long long ay, long long bx, long long by, long long x, long long y) { return a3_path_cubic_to(win, ax, ay, bx, by, x, y); }
long long atl_a3_path_close(long long win) { return a3_path_close(win); }
long long atl_a3_path_fill(long long win, long long color, long long a, long long rule) { return a3_path_fill(win, color, a, rule); }
long long atl_a3_path_fill_linear(long long win, long long c0, long long c1, long long x0, long long y0, long long x1, long long y1, long long a) { return a3_path_fill_linear(win, c0, c1, x0, y0, x1, y1, a); }
long long atl_a3_path_fill_radial(long long win, long long c0, long long c1, long long cx, long long cy, long long r, long long a) { return a3_path_fill_radial(win, c0, c1, cx, cy, r, a); }
long long atl_a3_path_stroke(long long win, long long w, long long color, long long a, long long cap) { return a3_path_stroke(win, w, color, a, cap); }
long long atl_a3_stroke_style(long long win,long long w,long long color,long long a,long long cap,long long join,long long limit,long long dash,long long gap) {
    return a3_stroke_style(win,w,color,a,cap,join,limit,dash,gap);
}
long long atl_a3_clip_push(long long win, long long x, long long y, long long w, long long h) { return a3_clip_push(win, x, y, w, h); }
long long atl_a3_clip_pop(long long win) { return a3_clip_pop(win); }
long long atl_a3_clip_push_path(long long win) { return a3_clip_push_path(win); }
long long atl_a3_clip_pop_path(long long win) { return a3_clip_pop_path(win); }
long long atl_a3_set_blend(long long win, long long mode) { return a3_set_blend(win, mode); }
long long atl_a3_text(long long win, long long x, long long y, long long size, long long color, long long a, long long family, AtlObj* utf8, long long align, long long wrap, long long maxw) {
    return a3_text(win, x, y, size, color, a, family, a3w_str(utf8), align, wrap, maxw);
}
// 系统排版是独立、可选的渲染通路。坐标从位图左上转换到 AUI 的左下。
typedef struct { A3Window* dst; int x,y; uint32_t rgb; } A3MaskContext;
static void a3_layout_blit(void* user, const unsigned char* mask, int w, int h) {
    A3MaskContext* c = (A3MaskContext*)user;
    for (int row=0; row<h; ++row) {
        const unsigned char* src = mask + row*w;
        for (int col=0; col<w; ++col) {
            if (src[col]) a3_put(c->dst, c->x+col, c->y+h-1-row, c->rgb, src[col]);
        }
    }
}
static int a3_layout_ready(long long w, long long h, long long size) {
    if (!g_layout_proc && a3_backend_dll_load())
        g_layout_proc = (A3LayoutProc)GetProcAddress(g_a3b_dll, "a3b_layout");
    return g_layout_proc && w > 0 && h > 0 && w <= 65536 && h <= 65536 && size >= 1 && size <= 1024;
}
long long atl_a3_layout(long long mode, long long win, AtlObj* text, long long x, long long y,
        long long w, long long h, long long size, long long color, long long weight, long long flags, AtlObj* family) {
    if (mode < 0 || mode > 4 || !a3_layout_ready(w,h,size)) return -1;
    A3LayoutQuery q = {a3w_str(text),a3w_str(family),(int)size,(int)weight,(int)w,(int)h,(int)flags,
                       (int)mode,(int)x,(int)y,0,0};
    A3MaskContext ctx;
    if (mode == 2) {
        int i = a3_win_index(win);
        if (i < 0 || x < -65536 || x > 65536 || y < -65536 || y > 65536) return -1;
        ctx.dst = &g.wins[i]; ctx.x = (int)x; ctx.y = (int)y; ctx.rgb = (uint32_t)color;
        q.sink = a3_layout_blit; q.context = &ctx;
    }
    return g_layout_proc(&q);
}
typedef struct { long long win, color, alpha; int left, top; } A3RangeContext;
static void a3_layout_rect(void* user, int x, int y, int w, int h) {
    A3RangeContext* ctx = (A3RangeContext*)user;
    a3_fill_rect(ctx->win, ctx->left+x, ctx->top-y-h, w, h, ctx->color, ctx->alpha);
}
long long atl_a3_layout_range(long long win, AtlObj* text, long long start, long long end,
        long long x, long long y, long long w, long long h, long long size, long long color,
        long long alpha, long long weight, long long flags, AtlObj* family) {
    if (!a3_layout_ready(w,h,size) || a3_win_index(win) < 0 || x < -65536 || x > 65536 ||
            y < -65536 || y > 65536 || start < 0 || start > 65536 || end < 0 || end > 65536 ||
            alpha < 0 || alpha > 255) return -1;
    A3RangeContext ctx = {win,color,alpha,(int)x,(int)(y+h)};
    A3RangeTarget target = {a3_layout_rect,&ctx};
    A3LayoutQuery q = {a3w_str(text),a3w_str(family),(int)size,(int)weight,(int)w,(int)h,(int)flags,
                       5,(int)start,(int)end,0,&target};
    return g_layout_proc(&q);
}
#include "atl_a3_effects.inc"
long long atl_a3_text_measure(AtlObj* utf8, long long size) { return a3_text_measure(a3w_str(utf8), size); }
long long atl_a3_text_hit_test(AtlObj* utf8, long long size, long long family, long long px) { return a3_text_hit_test(a3w_str(utf8), size, family, px); }
long long atl_a3_text_index_x(AtlObj* utf8, long long size, long long family, long long index) { return a3_text_index_x(a3w_str(utf8), size, family, index); }
// 文字能力报告——把"能做到哪一步"变成可查询、可断言的事实
// 位掩码，置 1 表示支持。用途：应用可以在启动时查一次，据此决定排版策略
int64_t a3_text_caps(void) {
    int64_t caps = 0;
    caps |= 1;      // 基本排版
    caps |= 2;      // 回退
    caps |= 4;      // 富文本 run
    return caps;
}
long long atl_a3_text_caps(void) { return a3_text_caps(); }
long long atl_a3_uia_publish(long long win, long long ct, AtlObj* name, long long en, AtlObj* help, AtlObj* aid) {
    return a3_uia_publish(win, ct, a3w_str(name), en, a3w_str(help), a3w_str(aid));
}
AtlObj* atl_a3_uia_probe_str(long long prop) { return atl_str(a3_uia_probe_str(prop)); }
AtlObj* atl_a3_uia_probe_raw(void) { return atl_str(a3_uia_probe_raw()); }
long long atl_a3_uia_probe_int(long long prop) { return a3_uia_probe_int(prop); }
long long atl_a3_uia_take_invokes(void) { return a3_uia_take_invokes(); }
long long atl_a3_uia_probe_invoke(void) { return a3_uia_probe_invoke(); }
long long atl_a3_uia_tree_begin(void) { return a3_uia_tree_begin(); }
long long atl_a3_uia_tree_add(long long d, long long t, AtlObj* n, long long en, AtlObj* h, AtlObj* aid, long long x, long long y, long long w, long long hh) {
    return a3_uia_tree_add(d, t, a3w_str(n), en, a3w_str(h), a3w_str(aid), x, y, w, hh);
}
long long atl_a3_uia_tree_commit(void) { return a3_uia_tree_commit(); }
long long atl_a3_access_state(long long index,long long id,long long flags,long long value,long long min,long long max,long long step,AtlObj* text) {
    if (index<0 || index>=g_uia_nelem) return 0;
    A3UiaElem* e = &g_uia_elems[index];
    e->id=(int)id; e->flags=(int)flags; e->value=(int)value;
    e->min=(int)min; e->max=(int)max; e->step=(int)step;
    if ((flags & 32) && !(flags & 64)) a3_uia_copy(e->text,a3w_str(text),sizeof(e->text));
    return 1;
}
long long atl_a3_access_publish(long long win) { return a3_access_publish(win); }
// 关闭自动发布时立即撤销窗口树和未派发的操作，重新启用后按新快照发布。
long long atl_a3_access_clear(void) {
    if (g_access) {
        for (int i = 0; i < A3_MAX_WINDOWS; ++i) {
            if (g.wins[i].hwnd) g_access(g.wins[i].hwnd,4,0,0,0);
        }
    }
    return 1;
}
long long atl_a3_access_next(long long win) {
    int i = a3_win_index(win);
    if (!g_access || i < 0 || !g.wins[i].hwnd || !g_access(g.wins[i].hwnd,2,0,0,&g_uia_action)) return 0;
    return ((long long)g_uia_action.id << 8) | g_uia_action.kind;
}
long long atl_a3_access_number(void) { return g_uia_action.value; }
AtlObj* atl_a3_access_text(void) { return atl_str(g_uia_action.text); }
long long atl_a3_uia_tree_count(void) { return a3_uia_tree_count(); }
long long atl_a3_uia_nav_first_child(long long i) { return a3_uia_nav_first_child(i); }
long long atl_a3_uia_nav_next_sibling(long long i) { return a3_uia_nav_next_sibling(i); }
long long atl_a3_uia_nav_parent(long long i) { return a3_uia_nav_parent(i); }
AtlObj* atl_a3_uia_elem_name(long long i) { return atl_str(a3_uia_elem_name(i)); }
long long atl_a3_uia_elem_type(long long i) { return a3_uia_elem_type(i); }
long long atl_a3_uia_elem_rect(long long i) { return a3_uia_elem_rect(i); }
long long atl_a3_uia_com_walk(void) { return a3_uia_com_walk_count(); }
long long atl_a3_run_begin(long long win, long long x, long long y, long long size, long long color, long long a, long long family) { return a3_run_begin(win, x, y, size, color, a, family); }
long long atl_a3_run_text(AtlObj* utf8, long long color, long long size, long long family) { return a3_run_text(a3w_str(utf8), color, size, family); }
long long atl_a3_run_end(void) { return a3_run_end(); }
long long atl_a3_run_pen(void) { return a3_run_pen(); }
long long atl_a3_font_family(AtlObj* name) { return a3_font_family_index(a3w_str(name)); }
long long atl_a3_font_has(AtlObj* name) { return a3_font_has(a3w_str(name)); }
long long atl_a3_font_load(AtlObj* path, AtlObj* family) { return a3_font_load_file(a3w_str(path), a3w_str(family)); }
long long atl_a3_clip_set(AtlObj* s) { return a3_clip_set(a3w_str(s)); }
AtlObj* atl_a3_clip_get(void) { return atl_str(a3_clip_get()); }
AtlObj* atl_a3_state_path(void) { return atl_str(a3_state_path()); }
long long atl_a3_ctl_state_begin(void) { return a3_ctl_state_begin(); }
long long atl_a3_ctl_state_put(long long win, AtlObj* t, AtlObj* n, AtlObj* f, AtlObj* v) {
    return a3_ctl_state_put(win, a3w_str(t), a3w_str(n), a3w_str(f), a3w_str(v));
}
long long atl_a3_ctl_state_end(void) { return a3_ctl_state_end(); }
AtlObj* atl_a3_ctl_state_get(long long win, AtlObj* t, AtlObj* n, AtlObj* f) {
    return atl_str(a3_ctl_state_get(win, a3w_str(t), a3w_str(n), a3w_str(f)));
}
long long atl_a3_read_pixel(long long win, long long x, long long y) { return a3_read_pixel(win, x, y); }
long long atl_a3_read_pixel_a(long long win, long long x, long long y) { return a3_read_pixel_a(win, x, y); }
long long atl_a3_pixels(long long win, long long addr, long long max) { return a3_pixels(win, addr, max); }
long long atl_a3_screenshot(long long win, AtlObj* path) { return a3_screenshot(win, a3w_str(path)); }

long long atl_a3_image_load(AtlObj* path) { return a3_image_load(a3w_str(path)); }
long long atl_a3_image_bgra(long long img, long long w, long long h, long long addr, long long bytes) {
    return a3_image_bgra(img,w,h,addr,bytes);
}
long long atl_a3_image_size(long long h) { return a3_image_size(h); }
long long atl_a3_image_draw(long long win, long long img, long long x, long long y, long long w, long long h, long long a, long long r) { return a3_image_draw(win, img, x, y, w, h, a, r); }
long long atl_a3_image_draw_frame(long long win, long long img, long long frame, long long x, long long y, long long w, long long h, long long a, long long r) { return a3_image_draw_frame(win, img, frame, x, y, w, h, a, r); }
long long atl_a3_image_frame_count(long long h) { return a3_image_frame_count(h); }
long long atl_a3_image_frame_delay(long long h, long long f) { return a3_image_frame_delay(h, f); }
long long atl_a3_image_free(long long img) { return a3_image_free(img); }
long long atl_a3_image_cache_clear(void) { return a3_image_cache_clear(); }
long long atl_a3_image_cache_bytes(void) { return a3_image_cache_bytes(); }
long long atl_a3_image_cache_evictions(void) { return a3_image_cache_evictions(); }

long long atl_a3_pump(void) { return a3_pump(); }
long long atl_a3_poll(long long win, long long addr) { return a3_poll(win, addr); }
long long atl_a3_event_count(long long win) { return a3_event_count(win); }
long long atl_a3_event_type(long long win) { return a3_event_type(win); }
long long atl_a3_event_key(long long win) { return a3_event_key(win); }
long long atl_a3_event_x(long long win) { return a3_event_x(win); }
long long atl_a3_event_y(long long win) { return a3_event_y(win); }
long long atl_a3_event_ch(long long win) { return a3_event_ch(win); }
long long atl_a3_event_pop(long long win) { return a3_event_pop(win); }
long long atl_a3_hit_test(long long win, long long x, long long y) { return a3_hit_test(win, x, y); }
long long atl_a3_os_hit_test(long long win, long long x, long long y) { return a3_os_hit_test(win, x, y); }
long long atl_a3_inject_event(long long win, long long type, long long key, long long x, long long y, long long ch) { return a3_inject_event(win, type, key, x, y, ch); }
long long atl_a3_key_down(long long vk) { return a3_key_down(vk); }
long long atl_a3_mouse(void) { return a3_mouse(); }
long long atl_a3_cursor(long long vk) { return a3_cursor(vk); }
long long atl_a3_focus(long long win) { return a3_focus(win); }
long long atl_a3_task_live(void) { return a3_task_live(); }
AtlObj* atl_a3_ime_text(long long win) { return atl_str(a3_ime_text(win)); }
long long atl_a3_ime_active(long long win) { return a3_ime_active(win); }
long long atl_a3_ime_cursor(long long win) { return a3_ime_cursor(win); }
AtlObj* atl_a3_ime_result(long long win) { return atl_str(a3_ime_result(win)); }
long long atl_a3_ime_clear_result(long long win) { return a3_ime_clear_result(win); }
long long atl_a3_inject_ime(long long win, AtlObj* text, long long cursor, long long active, AtlObj* commit) {
    return a3_inject_ime(win, a3w_str(text), cursor, active, a3w_str(commit));
}

long long atl_a3_now_ms(void) { return a3_now_ms(); }
long long atl_a3_sleep(long long ms) { return a3_sleep(ms); }
long long atl_a3_fps(long long win, long long fps) { return a3_fps(win, fps); }
long long atl_a3_vsync(long long win, long long on) { return a3_vsync(win, on); }
long long atl_a3_wait_frame(long long win) { return a3_wait_frame(win); }

AtlObj*  atl_a3_last_error(void) { return atl_str(a3_last_error()); }
long long atl_a3_fatal(long long code, AtlObj* msg) { return a3_fatal(code, a3w_str(msg)); }
long long atl_a3_warn(long long code, AtlObj* msg) { return a3_warn(code, a3w_str(msg)); }
long long atl_a3_log(AtlObj* msg) { return a3_log(a3w_str(msg)); }
AtlObj*  atl_a3_debug_overlay(void) { return atl_str(a3_debug_overlay()); }
#endif // AUI3_SELFTEST

// 无 CRT 下的 memcpy/memset 默认处理（仅供 AT 附加 obj；selftest 用 libc）
#ifndef AUI3_SELFTEST
#ifdef _WIN32
void* memcpy(void* d, const void* s, size_t n) { return a3_memcpy(d, s, n); }
void* memset(void* d, int c, size_t n) { return a3_memset(d, c, n); }
#endif
#endif
