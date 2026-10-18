#include "atl_lib.h"
#include "runtime.h"
#include "common.h"

#ifndef WINAPI
#define WINAPI __stdcall
#endif
typedef void*     GL_HWND;
typedef void*     GL_HINSTANCE;
typedef void*     GL_HDC;
typedef void*     GL_HGLRC;
typedef void*     GL_HMODULE;
typedef uint64_t  GL_WPARAM;
typedef int64_t   GL_LPARAM;
typedef int64_t   GL_LRESULT;
typedef uint32_t  GL_UINT;
typedef int32_t   GL_BOOL;
typedef uint32_t  GL_DWORD;

typedef GL_LRESULT (WINAPI *GL_WNDPROC)(GL_HWND, GL_UINT, GL_WPARAM, GL_LPARAM);

typedef struct {
    GL_UINT    cbSize;
    GL_UINT    style;
    GL_WNDPROC lpfnWndProc;
    int32_t    cbClsExtra;
    int32_t    cbWndExtra;
    GL_HINSTANCE hInstance;
    void*      hIcon;
    void*      hCursor;
    void*      hbrBackground;
    const char* lpszMenuName;
    const char* lpszClassName;
    void*      hIconSm;
} GL_WNDCLASSEXA;

typedef struct {
    GL_HWND   hwnd;
    GL_UINT   message;
    GL_WPARAM wParam;
    GL_LPARAM lParam;
    uint32_t  time;
    int32_t   pt_x, pt_y;
} GL_MSG;

typedef struct { int32_t left, top, right, bottom; } GL_RECT;

typedef struct {
    uint16_t nSize, nVersion;
    uint32_t dwFlags;
    uint8_t  iPixelType, cColorBits, cRedBits, cRedShift, cGreenBits, cGreenShift,
             cBlueBits, cBlueShift, cAlphaBits, cAlphaShift, cAccumBits,
             cAccumRedBits, cAccumGreenBits, cAccumBlueBits, cAccumAlphaBits,
             cDepthBits, cStencilBits, cAuxBuffers, iLayerType;
    uint8_t  bReserved;
    uint32_t dwLayerMask, dwVisibleMask, dwDamageMask;
} GL_PFD;

#define GL_WS_OVERLAPPEDWINDOW 0x00CF0000
#define GL_WS_VISIBLE          0x10000000
#define GL_WM_DESTROY          0x0002
#define GL_WM_PAINT            0x000F
#define GL_WM_ERASEBKGND       0x0014
#define GL_WM_SIZE             0x0005
#define GL_WM_CLOSE            0x0010
#define GL_WM_KEYDOWN          0x0100
#define GL_WM_KEYUP            0x0101
#define GL_WM_MOUSEMOVE        0x0200
#define GL_WM_LBUTTONDOWN      0x0201
#define GL_WM_LBUTTONUP        0x0202
#define GL_WM_RBUTTONDOWN      0x0203
#define GL_WM_RBUTTONUP        0x0204
#define GL_WM_MBUTTONDOWN      0x0207
#define GL_WM_MBUTTONUP        0x0208
#define GL_WM_MOUSEWHEEL       0x020A
#define GL_WM_CHAR             0x0102
#define GL_PM_REMOVE           0x0001
#define GL_SW_SHOW             5
#define GL_SW_HIDE             0

#define GL_PFD_DRAW_TO_WINDOW  0x00000004
#define GL_PFD_SUPPORT_OPENGL  0x00000020
#define GL_PFD_DOUBLEBUFFER    0x00000001
#define GL_PFD_TYPE_RGBA       0
#define GL_PFD_MAIN_PLANE      0

__declspec(dllimport) GL_HMODULE WINAPI LoadLibraryA(const char*);
__declspec(dllimport) void*     WINAPI GetProcAddress(GL_HMODULE, const char*);
__declspec(dllimport) GL_HMODULE WINAPI GetModuleHandleA(const char*);

__declspec(dllimport) uint16_t  WINAPI RegisterClassExA(const GL_WNDCLASSEXA*);
__declspec(dllimport) GL_HWND   WINAPI CreateWindowExA(uint32_t, const char*, const char*, uint32_t, int, int, int, int, GL_HWND, void*, GL_HINSTANCE, void*);
__declspec(dllimport) GL_LRESULT WINAPI DefWindowProcA(GL_HWND, GL_UINT, GL_WPARAM, GL_LPARAM);
__declspec(dllimport) GL_BOOL   WINAPI DestroyWindow(GL_HWND);
__declspec(dllimport) GL_BOOL   WINAPI ShowWindow(GL_HWND, int);
__declspec(dllimport) GL_BOOL   WINAPI SetWindowTextA(GL_HWND, const char*);
__declspec(dllimport) GL_BOOL   WINAPI GetClientRect(GL_HWND, GL_RECT*);
__declspec(dllimport) GL_BOOL   WINAPI AdjustWindowRect(GL_RECT*, uint32_t, int);
__declspec(dllimport) GL_BOOL   WINAPI PeekMessageA(GL_MSG*, GL_HWND, GL_UINT, GL_UINT, GL_UINT);
__declspec(dllimport) GL_BOOL   WINAPI TranslateMessage(const GL_MSG*);
__declspec(dllimport) GL_LRESULT WINAPI DispatchMessageA(const GL_MSG*);

__declspec(dllimport) GL_HDC    WINAPI GetDC(GL_HWND);
__declspec(dllimport) int       WINAPI ReleaseDC(GL_HWND, GL_HDC);
__declspec(dllimport) void*     WINAPI LoadCursorA(GL_HINSTANCE, const char*);
__declspec(dllimport) int       WINAPI ChoosePixelFormat(GL_HDC, const GL_PFD*);
__declspec(dllimport) GL_BOOL   WINAPI SetPixelFormat(GL_HDC, int, const GL_PFD*);
__declspec(dllimport) GL_BOOL   WINAPI SwapBuffers(GL_HDC);

typedef struct { int32_t cx, cy; } GL_SIZE;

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
} GL_BMIH;
__declspec(dllimport) void*     WINAPI CreateFontW(int, int, int, int, int, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, const unsigned short*);
__declspec(dllimport) GL_BOOL   WINAPI DeleteObject(void*);
__declspec(dllimport) GL_HDC    WINAPI CreateCompatibleDC(GL_HDC);
__declspec(dllimport) GL_BOOL   WINAPI DeleteDC(GL_HDC);
__declspec(dllimport) void*     WINAPI SelectObject(GL_HDC, void*);
__declspec(dllimport) void*     WINAPI CreateDIBSection(GL_HDC, const void*, uint32_t, void**, void*, uint32_t);
__declspec(dllimport) int       WINAPI SetBkMode(GL_HDC, int);
__declspec(dllimport) uint32_t  WINAPI SetTextColor(GL_HDC, uint32_t);
__declspec(dllimport) GL_BOOL   WINAPI TextOutW(GL_HDC, int, int, const unsigned short*, int);
__declspec(dllimport) GL_BOOL   WINAPI GetTextExtentPoint32W(GL_HDC, const unsigned short*, int, GL_SIZE*);

typedef void (WINAPI *PFN_glClear)(GL_UINT);
typedef void (WINAPI *PFN_glClearColor)(float, float, float, float);
typedef void (WINAPI *PFN_glBegin)(GL_UINT);
typedef void (WINAPI *PFN_glEnd)(void);
typedef void (WINAPI *PFN_glVertex2d)(double, double);
typedef void (WINAPI *PFN_glVertex3d)(double, double, double);
typedef void (WINAPI *PFN_glColor3d)(double, double, double);
typedef void (WINAPI *PFN_glColor4d)(double, double, double, double);
typedef void (WINAPI *PFN_glViewport)(int, int, int, int);
typedef void (WINAPI *PFN_glMatrixMode)(GL_UINT);
typedef void (WINAPI *PFN_glLoadIdentity)(void);
typedef void (WINAPI *PFN_glOrtho)(double, double, double, double, double, double);
typedef void (WINAPI *PFN_glRotated)(double, double, double, double);
typedef void (WINAPI *PFN_glTranslated)(double, double, double);
typedef void (WINAPI *PFN_glScaled)(double, double, double);
typedef void (WINAPI *PFN_glDrawArrays)(GL_UINT, int, int);
typedef void (WINAPI *PFN_glFlush)(void);
typedef const uint8_t* (WINAPI *PFN_glGetString)(GL_UINT);
typedef GL_HGLRC (WINAPI *PFN_wglCreateContext)(GL_HDC);
typedef GL_BOOL (WINAPI *PFN_wglMakeCurrent)(GL_HDC, GL_HGLRC);
typedef GL_BOOL (WINAPI *PFN_wglDeleteContext)(GL_HGLRC);
typedef void*   (WINAPI *PFN_wglGetProcAddress)(const char*);

typedef void (WINAPI *PFN_glGenTextures)(int, GL_UINT*);
typedef void (WINAPI *PFN_glDeleteTextures)(int, const GL_UINT*);
typedef void (WINAPI *PFN_glBindTexture)(GL_UINT, GL_UINT);
typedef void (WINAPI *PFN_glTexImage2D)(GL_UINT, int, int, int, int, int, GL_UINT, GL_UINT, const void*);
typedef void (WINAPI *PFN_glTexParameteri)(GL_UINT, GL_UINT, int);
typedef void (WINAPI *PFN_glPixelStorei)(GL_UINT, int);
typedef void (WINAPI *PFN_glEnable)(GL_UINT);
typedef void (WINAPI *PFN_glDisable)(GL_UINT);
typedef void (WINAPI *PFN_glBlendFunc)(GL_UINT, GL_UINT);
typedef void (WINAPI *PFN_glTexCoord2f)(float, float);
typedef void (WINAPI *PFN_glColor4f)(float, float, float, float);
typedef void (WINAPI *PFN_glReadPixels)(int, int, int, int, uint32_t, uint32_t, void*);
typedef void (WINAPI *PFN_glReadBuffer)(uint32_t);

typedef int (WINAPI *PFN_wglSwapIntervalEXT)(int);

static PFN_glClear        p_glClear;
static PFN_glClearColor   p_glClearColor;
static PFN_glBegin        p_glBegin;
static PFN_glEnd          p_glEnd;
static PFN_glVertex2d     p_glVertex2d;
static PFN_glVertex3d     p_glVertex3d;
static PFN_glColor3d      p_glColor3d;
static PFN_glColor4d      p_glColor4d;
static PFN_glViewport     p_glViewport;
static PFN_glMatrixMode   p_glMatrixMode;
static PFN_glLoadIdentity p_glLoadIdentity;
static PFN_glOrtho        p_glOrtho;
static PFN_glRotated      p_glRotated;
static PFN_glTranslated   p_glTranslated;
static PFN_glScaled       p_glScaled;
static PFN_glDrawArrays   p_glDrawArrays;
static PFN_glFlush        p_glFlush;
static PFN_glGetString    p_glGetString;
static PFN_wglCreateContext p_wglCreateContext;
static PFN_wglMakeCurrent   p_wglMakeCurrent;
static PFN_wglDeleteContext p_wglDeleteContext;
static PFN_wglGetProcAddress p_wglGetProcAddress;
static PFN_glGenTextures     p_glGenTextures;
static PFN_glDeleteTextures  p_glDeleteTextures;
static PFN_glBindTexture     p_glBindTexture;
static PFN_glTexImage2D      p_glTexImage2D;
static PFN_glTexParameteri   p_glTexParameteri;
static PFN_glPixelStorei     p_glPixelStorei;
static PFN_glEnable          p_glEnable;
static PFN_glDisable         p_glDisable;
static PFN_glBlendFunc       p_glBlendFunc;
static PFN_glTexCoord2f      p_glTexCoord2f;
static PFN_glColor4f         p_glColor4f;
static PFN_glReadPixels      p_glReadPixels;
static PFN_glReadBuffer      p_glReadBuffer;
static PFN_wglSwapIntervalEXT p_wglSwapIntervalEXT;

#define GL_COLOR_BUFFER_BIT 0x00004000
#define GL_DEPTH_BUFFER_BIT 0x00000100
#define GL_MODELVIEW        0x1700
#define GL_PROJECTION       0x1701
#define GL_VERSION          0x1F02
#define GL_RENDERER         0x1F01

#define GL_TEXTURE_2D           0x0DE1
#define GL_RGBA                 0x1908
#define GL_BACK                 0x0405
#define GL_PACK_ALIGNMENT       0x0D05
#define GL_UNSIGNED_BYTE        0x1401
#define GL_UNPACK_ALIGNMENT     0x0CF5
#define GL_QUADS                0x0007
#define GL_TEXTURE_MIN_FILTER   0x2801
#define GL_TEXTURE_MAG_FILTER   0x2800
#define GL_TEXTURE_WRAP_S       0x2802
#define GL_TEXTURE_WRAP_T       0x2803
#define GL_LINEAR               0x2601
#define GL_CLAMP                0x2900
#define GL_BLEND                0x0BE2
#define GL_SRC_ALPHA            0x0302
#define GL_ONE_MINUS_SRC_ALPHA  0x0303

typedef struct {
    uint32_t type;
    uint32_t key_code;
    uint32_t mouse_x;
    uint32_t mouse_y;
    int32_t  wheel_delta;
    uint32_t char_code;
    uint32_t new_w;
    uint32_t new_h;
} GLEvent;

#define GL_MAX_WINDOWS 8
typedef struct {
    GL_HWND   hwnd;
    GL_HDC    hdc;
    GL_HGLRC  hglrc;
    int       w, h;
    int       closed;
    GLEvent   queue[256];
    int       q_head, q_tail;
} GLWindow;

static GLWindow g_gl_wins[GL_MAX_WINDOWS];
static int g_gl_class_registered = 0;
static int g_gl_loaded = 0;
static int g_gl_current = -1;

static unsigned char g_keys[256];
static unsigned char g_keys_prev[256];
static int g_mouse_x, g_mouse_y;
static int g_mouse_buttons;

static unsigned short* gl_utf8_to_wstr(const char* s) {
    if (!s) return NULL;
    size_t n = 0;
    for (const char* p = s; *p; ) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x80) { p += 1; }
        else if ((c & 0xE0) == 0xC0) { p += 2; }
        else if ((c & 0xF0) == 0xE0) { p += 3; }
        else if ((c & 0xF8) == 0xF0) { p += 4; }
        else p += 1;
        n++;
    }
    unsigned short* w = (unsigned short*)atl_malloc((n + 1) * 2);
    if (!w) return NULL;
    size_t o = 0;
    for (const char* p = s; *p; ) {
        unsigned char c = (unsigned char)*p;
        uint32_t cp = 0;
        int len = 1;
        if (c < 0x80) { cp = c; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
        else { cp = '?'; len = 1; }
        for (int k = 1; k < len; k++) {
            if (!p[k]) break;
            cp = (cp << 6) | ((unsigned char)p[k] & 0x3F);
        }
        p += len;
        if (cp < 0x10000) { w[o++] = (unsigned short)cp; }
        else { cp -= 0x10000; w[o++] = (unsigned short)(0xD800 + (cp >> 10)); w[o++] = (unsigned short)(0xDC00 + (cp & 0x3FF)); }
    }
    w[o] = 0;
    return w;
}

__declspec(dllimport) GL_HWND WINAPI CreateWindowExW(uint32_t, const unsigned short*, const unsigned short*, uint32_t, int, int, int, int, GL_HWND, void*, GL_HINSTANCE, void*);

static long long gl_to_i64(AtlObj* v) {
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
static double gl_to_f64(AtlObj* v) {
    if (!v) return 0;
    switch (v->tag) {
        case ATL_INT:   return (double)v->as.i;
        case ATL_FLOAT: return v->as.f;
        case ATL_BOOL:  return v->as.i ? 1.0 : 0.0;
        default:        return 0;
    }
}

static long long gl_bridge12(const long long* blk) {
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

typedef struct { const char* name; const char* sig; } GLSig;
static const GLSig g_gl_sigs[] = {
    {"glClearColor","ffff"}, {"glColor3f","fff"}, {"glColor4f","ffff"},
    {"glColor3d","ddd"}, {"glColor4d","dddd"},
    {"glVertex2f","ff"}, {"glVertex3f","fff"}, {"glVertex4f","ffff"},
    {"glVertex2d","dd"}, {"glVertex3d","ddd"}, {"glVertex4d","dddd"},
    {"glRotatef","ffff"}, {"glRotated","dddd"},
    {"glTranslatef","fff"}, {"glTranslated","ddd"},
    {"glScalef","fff"}, {"glScaled","ddd"},
    {"glOrtho","dddddd"}, {"glFrustum","dddddd"},
    {"glClearDepth","d"}, {"glDepthRangef","ff"}, {"glDepthRange","dd"},
    {"glPointSize","f"}, {"glLineWidth","f"}, {"glPolygonOffset","ff"},
    {"glBlendColor","ffff"},
    {"glUniform1f","if"}, {"glUniform2f","iff"}, {"glUniform3f","ifff"},
    {"glUniform4f","iffff"}, {"glUniform1d","id"},
    {"glTexParameterf","iif"}, {"glTexEnvf","iif"}, {"glMaterialf","iif"},
    {"glLightf","iif"},
    {NULL, NULL}
};

static const char* gl_sig_lookup(const char* name) {
    for (int i = 0; g_gl_sigs[i].name; i++)
        if (atl_strcmp(g_gl_sigs[i].name, name) == 0) return g_gl_sigs[i].sig;
    return NULL;
}

static int gl_load(void) {
    if (g_gl_loaded) return 1;
    GL_HMODULE h = LoadLibraryA("opengl32.dll");
    if (!h) return 0;
    #define GL_GET(store, name) do { *(void**)&store = GetProcAddress(h, name); } while (0)
    GL_GET(p_glClear, "glClear");
    GL_GET(p_glClearColor, "glClearColor");
    GL_GET(p_glBegin, "glBegin");
    GL_GET(p_glEnd, "glEnd");
    GL_GET(p_glVertex2d, "glVertex2d");
    GL_GET(p_glVertex3d, "glVertex3d");
    GL_GET(p_glColor3d, "glColor3d");
    GL_GET(p_glColor4d, "glColor4d");
    GL_GET(p_glViewport, "glViewport");
    GL_GET(p_glMatrixMode, "glMatrixMode");
    GL_GET(p_glLoadIdentity, "glLoadIdentity");
    GL_GET(p_glOrtho, "glOrtho");
    GL_GET(p_glRotated, "glRotated");
    GL_GET(p_glTranslated, "glTranslated");
    GL_GET(p_glScaled, "glScaled");
    GL_GET(p_glDrawArrays, "glDrawArrays");
    GL_GET(p_glFlush, "glFlush");
    GL_GET(p_glGetString, "glGetString");
    GL_GET(p_wglCreateContext, "wglCreateContext");
    GL_GET(p_wglMakeCurrent, "wglMakeCurrent");
    GL_GET(p_wglDeleteContext, "wglDeleteContext");
    GL_GET(p_wglGetProcAddress, "wglGetProcAddress");
    GL_GET(p_glGenTextures, "glGenTextures");
    GL_GET(p_glDeleteTextures, "glDeleteTextures");
    GL_GET(p_glBindTexture, "glBindTexture");
    GL_GET(p_glTexImage2D, "glTexImage2D");
    GL_GET(p_glTexParameteri, "glTexParameteri");
    GL_GET(p_glPixelStorei, "glPixelStorei");
    GL_GET(p_glEnable, "glEnable");
    GL_GET(p_glDisable, "glDisable");
    GL_GET(p_glBlendFunc, "glBlendFunc");
    GL_GET(p_glTexCoord2f, "glTexCoord2f");
    GL_GET(p_glColor4f, "glColor4f");
    GL_GET(p_glReadPixels, "glReadPixels");
    GL_GET(p_glReadBuffer, "glReadBuffer");
    #undef GL_GET
    g_gl_loaded = 1;
    return 1;
}

static int gl_win_idx(GL_HWND hwnd) {
    for (int i = 0; i < GL_MAX_WINDOWS; i++)
        if (g_gl_wins[i].hwnd == hwnd) return i;
    return -1;
}
static int gl_win_alloc(void) {
    for (int i = 0; i < GL_MAX_WINDOWS; i++)
        if (!g_gl_wins[i].hwnd) return i;
    return -1;
}
static void gl_enqueue(int idx, const GLEvent* ev) {
    GLWindow* w = &g_gl_wins[idx];
    int next = (w->q_tail + 1) % 256;
    if (next == w->q_head) return;
    w->queue[w->q_tail] = *ev;
    w->q_tail = next;
}
static int gl_dequeue(int idx, GLEvent* out) {
    GLWindow* w = &g_gl_wins[idx];
    if (w->q_head == w->q_tail) return 0;
    *out = w->queue[w->q_head];
    w->q_head = (w->q_head + 1) % 256;
    return 1;
}

static GL_LRESULT WINAPI gl_wndproc(GL_HWND hwnd, GL_UINT msg, GL_WPARAM wp, GL_LPARAM lp) {
    int idx = gl_win_idx(hwnd);
    if (idx < 0) return DefWindowProcA(hwnd, msg, wp, lp);
    GLEvent ev;
    atl_memset(&ev, 0, sizeof(ev));
    switch (msg) {
        case GL_WM_SIZE:
            ev.type = 7;
            ev.new_w = (uint32_t)(lp & 0xFFFF);
            ev.new_h = (uint32_t)((lp >> 16) & 0xFFFF);
            gl_enqueue(idx, &ev);
            if (g_gl_current == idx && p_glViewport)
                p_glViewport(0, 0, (int)ev.new_w, (int)ev.new_h);
            return 0;
        case GL_WM_KEYDOWN:
            g_keys[wp & 0xFF] = 1;
            ev.type = 1; ev.key_code = (uint32_t)wp;
            gl_enqueue(idx, &ev);
            return 0;
        case GL_WM_KEYUP:
            g_keys[wp & 0xFF] = 0;
            ev.type = 9; ev.key_code = (uint32_t)wp;
            gl_enqueue(idx, &ev);
            return 0;
        case GL_WM_CHAR:

            ev.type = 8; ev.char_code = (uint32_t)wp;
            gl_enqueue(idx, &ev);
            return 0;
        case GL_WM_MOUSEMOVE:
            g_mouse_x = (int16_t)(lp & 0xFFFF);
            g_mouse_y = (int16_t)((lp >> 16) & 0xFFFF);
            ev.type = 2;
            ev.mouse_x = (uint32_t)((int16_t)(lp & 0xFFFF));
            ev.mouse_y = (uint32_t)((int16_t)((lp >> 16) & 0xFFFF));
            gl_enqueue(idx, &ev);
            return 0;
        case GL_WM_LBUTTONDOWN:
        case GL_WM_RBUTTONDOWN:
        case GL_WM_MBUTTONDOWN:
            if (msg == GL_WM_LBUTTONDOWN) g_mouse_buttons |= 1;
            else if (msg == GL_WM_RBUTTONDOWN) g_mouse_buttons |= 2;
            else g_mouse_buttons |= 4;
            ev.type = 3;
            ev.key_code = (msg == GL_WM_LBUTTONDOWN) ? 1 : (msg == GL_WM_RBUTTONDOWN) ? 2 : 3;
            ev.mouse_x = (uint32_t)((int16_t)(lp & 0xFFFF));
            ev.mouse_y = (uint32_t)((int16_t)((lp >> 16) & 0xFFFF));
            gl_enqueue(idx, &ev);
            return 0;
        case GL_WM_LBUTTONUP:
        case GL_WM_RBUTTONUP:
        case GL_WM_MBUTTONUP:
            if (msg == GL_WM_LBUTTONUP) g_mouse_buttons &= ~1;
            else if (msg == GL_WM_RBUTTONUP) g_mouse_buttons &= ~2;
            else g_mouse_buttons &= ~4;
            ev.type = 4;
            ev.key_code = (msg == GL_WM_LBUTTONUP) ? 1 : (msg == GL_WM_RBUTTONUP) ? 2 : 3;
            gl_enqueue(idx, &ev);
            return 0;
        case GL_WM_MOUSEWHEEL:
            ev.type = 5;
            ev.wheel_delta = (int32_t)((int16_t)((wp >> 16) & 0xFFFF));
            gl_enqueue(idx, &ev);
            return 0;
        case GL_WM_CLOSE:
            ev.type = 6;
            gl_enqueue(idx, &ev);
            return 0;
        case GL_WM_DESTROY:
            g_gl_wins[idx].closed = 1;
            g_gl_wins[idx].hwnd = NULL;
            return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void gl_register_class(void) {
    if (g_gl_class_registered) return;
    GL_WNDCLASSEXA wc;
    atl_memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = gl_wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "AtlanageGLWnd";
    wc.hCursor = LoadCursorA(NULL, (const char*)(intptr_t)32512);
    RegisterClassExA(&wc);
    g_gl_class_registered = 1;
}

static int gl_window_create_internal(int w, int h, const char* title) {
    if (!gl_load()) return 0;
    if (w <= 0) w = 320;
    if (h <= 0) h = 240;
    int idx = gl_win_alloc();
    if (idx < 0) return 0;
    gl_register_class();
    unsigned short* wt = gl_utf8_to_wstr(title ? title : "AtlanageGL");

    GL_RECT adj = { 0, 0, w, h };
    AdjustWindowRect(&adj, GL_WS_OVERLAPPEDWINDOW, 0);
    int cw = adj.right - adj.left;
    int ch = adj.bottom - adj.top;
    GL_HWND hwnd = wt ? CreateWindowExW(0, L"AtlanageGLWnd", wt,
                     GL_WS_OVERLAPPEDWINDOW, 64, 64, cw, ch, NULL, NULL,
                     GetModuleHandleA(NULL), NULL)
                      : NULL;
    if (wt) atl_free(wt);
    if (!hwnd) return 0;
    GL_HDC hdc = GetDC(hwnd);
    GL_PFD pfd;
    atl_memset(&pfd, 0, sizeof(pfd));
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = GL_PFD_DRAW_TO_WINDOW | GL_PFD_SUPPORT_OPENGL | GL_PFD_DOUBLEBUFFER;
    pfd.iPixelType = GL_PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    pfd.iLayerType = GL_PFD_MAIN_PLANE;
    int fmt = ChoosePixelFormat(hdc, &pfd);
    if (!fmt || !SetPixelFormat(hdc, fmt, &pfd)) { ReleaseDC(hwnd, hdc); DestroyWindow(hwnd); return 0; }
    GL_HGLRC rc = p_wglCreateContext ? p_wglCreateContext(hdc) : NULL;
    if (!rc) { ReleaseDC(hwnd, hdc); DestroyWindow(hwnd); return 0; }
    p_wglMakeCurrent(hdc, rc);
    GLWindow* win = &g_gl_wins[idx];
    atl_memset(win, 0, sizeof(*win));
    win->hwnd = hwnd; win->hdc = hdc; win->hglrc = rc;
    win->w = w; win->h = h;
    if (p_glViewport) p_glViewport(0, 0, w, h);
    g_gl_current = idx;
    return idx + 1001;
}

static int gl_win_idx_by_id(long long id) {
    int idx = (int)(id - 1001);
    if (idx < 0 || idx >= GL_MAX_WINDOWS) return -1;
    if (!g_gl_wins[idx].hwnd) return -1;
    return idx;
}

static void gl_ensure_query_ctx(void) {
    if (g_gl_current >= 0 && g_gl_wins[g_gl_current].hwnd) return;
    gl_window_create_internal(1, 1, "AtlanageGLQuery");
}

#define GL_FONT_MIN_SIZE 8
#define GL_FONT_MAX_SIZE 72
#define GL_FONT_SLOTS    (GL_FONT_MAX_SIZE - GL_FONT_MIN_SIZE + 1)
#define GL_FW_NORMAL          400
#define GL_DEFAULT_CHARSET    1
#define GL_ANTIALIASED_QUALITY 4
#define GL_TRANSPARENT        1

typedef struct {
    void*     hfont;
    GL_HDC    hdc;
    void*     hbmp;
    void*     stock;
    uint32_t* bits;
    int       bw, bh;
} GLFontSlot;

static GLFontSlot g_gl_fonts[GL_FONT_SLOTS];

static int gl_font_size_clamp(int px) {
    if (px < GL_FONT_MIN_SIZE) return GL_FONT_MIN_SIZE;
    if (px > GL_FONT_MAX_SIZE) return GL_FONT_MAX_SIZE;
    return px;
}
static GLFontSlot* gl_font_slot_get(int px) { return &g_gl_fonts[px - GL_FONT_MIN_SIZE]; }

static int gl_font_slot_init(GLFontSlot* s, int px) {
    if (s->hfont) return 1;
    void* hf = CreateFontW(-px, 0, 0, 0, GL_FW_NORMAL, 0, 0, 0, GL_DEFAULT_CHARSET,
                           0, 0, GL_ANTIALIASED_QUALITY, 0,
                           (const unsigned short*)L"Microsoft YaHei UI");
    if (!hf) hf = CreateFontW(-px, 0, 0, 0, GL_FW_NORMAL, 0, 0, 0, GL_DEFAULT_CHARSET,
                              0, 0, GL_ANTIALIASED_QUALITY, 0,
                              (const unsigned short*)L"SimSun");
    if (!hf) return 0;
    GL_HDC dc = CreateCompatibleDC(NULL);
    if (!dc) { DeleteObject(hf); return 0; }
    void* stock = SelectObject(dc, hf);
    s->hfont = hf; s->hdc = dc; s->stock = stock;
    return 1;
}

static int gl_font_slot_bmp(GLFontSlot* s, int bw, int bh) {
    if (s->bits && s->bw >= bw && s->bh >= bh) return 1;
    GL_BMIH bmi;
    atl_memset(&bmi, 0, sizeof(bmi));
    bmi.biSize = sizeof(bmi);
    bmi.biWidth = bw;
    bmi.biHeight = -bh;
    bmi.biPlanes = 1;
    bmi.biBitCount = 32;
    bmi.biCompression = 0;
    void* bits = NULL;
    void* hbmp = CreateDIBSection(s->hdc, &bmi, 0, &bits, NULL, 0);
    if (!hbmp || !bits) { if (hbmp) DeleteObject(hbmp); return 0; }
    if (s->hbmp) { SelectObject(s->hdc, s->stock); DeleteObject(s->hbmp); }
    SelectObject(s->hdc, hbmp);
    s->hbmp = hbmp; s->bits = (uint32_t*)bits; s->bw = bw; s->bh = bh;
    return 1;
}

static int gl_font_slot_render(GLFontSlot* s, const unsigned short* wstr, int wlen) {
    GL_SIZE ext;
    if (!GetTextExtentPoint32W(s->hdc, wstr, wlen, &ext)) return 0;
    if (ext.cx <= 0 || ext.cy <= 0) return 0;
    if (!gl_font_slot_bmp(s, ext.cx, ext.cy)) return 0;
    atl_memset(s->bits, 0, (size_t)s->bw * (size_t)s->bh * 4);
    SetBkMode(s->hdc, GL_TRANSPARENT);
    SetTextColor(s->hdc, 0x00FFFFFF);
    if (!TextOutW(s->hdc, 0, 0, wstr, wlen)) return 0;
    int n = s->bw * s->bh;
    for (int i = 0; i < n; i++) {
        uint32_t px = s->bits[i];
        uint32_t rgb = px & 0x00FFFFFF;
        if (rgb) {
            uint32_t b = px & 0xFF, g = (px >> 8) & 0xFF, r = (px >> 16) & 0xFF;
            s->bits[i] = 0xFF000000u | (b << 16) | (g << 8) | r;
        } else {
            s->bits[i] = 0;
        }
    }
    return 1;
}

AtlObj* atl_gl_window_create(AtlObj* w_o, AtlObj* h_o, AtlObj* title_o) {
    int id = gl_window_create_internal((int)gl_to_i64(w_o), (int)gl_to_i64(h_o),
                                       title_o ? atl_to_cstr(title_o) : NULL);
    return atl_int(id);
}

AtlObj* atl_gl_window_close(AtlObj* id_o) {
    int idx = gl_win_idx_by_id(gl_to_i64(id_o));
    if (idx < 0) return atl_int(0);
    GLWindow* w = &g_gl_wins[idx];
    if (g_gl_current == idx) { p_wglMakeCurrent(NULL, NULL); g_gl_current = -1; }
    if (w->hglrc) { p_wglDeleteContext(w->hglrc); w->hglrc = NULL; }
    if (w->hdc) { ReleaseDC(w->hwnd, w->hdc); w->hdc = NULL; }
    if (w->hwnd) { DestroyWindow(w->hwnd); w->hwnd = NULL; }
    return atl_int(1);
}

AtlObj* atl_gl_window_show(AtlObj* id_o, AtlObj* show_o) {
    int idx = gl_win_idx_by_id(gl_to_i64(id_o));
    if (idx < 0) return atl_int(0);
    ShowWindow(g_gl_wins[idx].hwnd, gl_to_i64(show_o) ? GL_SW_SHOW : GL_SW_HIDE);

    if (gl_to_i64(show_o) && p_wglMakeCurrent)
        p_wglMakeCurrent(g_gl_wins[idx].hdc, g_gl_wins[idx].hglrc);
    return atl_int(1);
}

AtlObj* atl_gl_window_title(AtlObj* id_o, AtlObj* title_o) {
    int idx = gl_win_idx_by_id(gl_to_i64(id_o));
    if (idx < 0 || !title_o) return atl_int(0);
    unsigned short* wt = gl_utf8_to_wstr(atl_to_cstr(title_o));
    if (!wt) return atl_int(0);

    extern __declspec(dllimport) GL_BOOL WINAPI SetWindowTextW(GL_HWND, const unsigned short*);
    SetWindowTextW(g_gl_wins[idx].hwnd, wt);
    atl_free(wt);
    return atl_int(1);
}

AtlObj* atl_gl_present(AtlObj* id_o) {
    int idx = gl_win_idx_by_id(gl_to_i64(id_o));
    if (idx < 0) return atl_int(0);
    GLWindow* w = &g_gl_wins[idx];

    if (g_gl_current != idx) {
        if (!p_wglMakeCurrent || !p_wglMakeCurrent(w->hdc, w->hglrc)) return atl_int(0);
        g_gl_current = idx;
    }
    if (p_glFlush) p_glFlush();
    GL_BOOL sb = SwapBuffers(w->hdc);
    return atl_int(sb ? 1 : 0);
}

static uint32_t* g_gdi_px = NULL;
static int g_gdi_cap = 0;
AtlObj* atl_gl_present_gdi(AtlObj* id_o) {
    int idx = gl_win_idx_by_id(gl_to_i64(id_o));
    if (idx < 0) return atl_int(0);
    GLWindow* w = &g_gl_wins[idx];
    if (g_gl_current != idx) {
        if (!p_wglMakeCurrent || !p_wglMakeCurrent(w->hdc, w->hglrc)) return atl_int(0);
        g_gl_current = idx;
    }
    GL_RECT rc;
    if (!GetClientRect(w->hwnd, &rc)) return atl_int(0);
    int cw = rc.right, ch = rc.bottom;
    if (cw <= 0 || ch <= 0) return atl_int(0);
    if (!p_glReadPixels) return atl_int(0);
    int need = cw * ch * 4;
    if (!g_gdi_px || g_gdi_cap < need) {
        if (g_gdi_px) atl_free(g_gdi_px);
        g_gdi_px = (uint32_t*)atl_malloc((size_t)need);
        g_gdi_cap = need;
    }
    if (!g_gdi_px) return atl_int(0);

    if (p_glReadBuffer) p_glReadBuffer(GL_BACK);
    if (p_glPixelStorei) p_glPixelStorei(GL_PACK_ALIGNMENT, 1);
    p_glReadPixels(0, 0, cw, ch, GL_RGBA, GL_UNSIGNED_BYTE, g_gdi_px);

    GL_BMIH bmi;
    atl_memset(&bmi, 0, sizeof(bmi));
    bmi.biSize = sizeof(bmi);
    bmi.biWidth = cw;
    bmi.biHeight = -ch;
    bmi.biPlanes = 1;
    bmi.biBitCount = 32;
    bmi.biCompression = 0;
    void* bits = NULL;
    void* memdc = CreateCompatibleDC(NULL);
    void* bmp = memdc ? CreateDIBSection(memdc, &bmi, 0, &bits, NULL, 0) : NULL;
    if (!bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        if (memdc) DeleteDC(memdc);
        return atl_int(0);
    }
    void* old = SelectObject(memdc, bmp);
    uint32_t* dst = (uint32_t*)bits;
    for (int y = 0; y < ch; y++) {
        const uint32_t* src = g_gdi_px + (size_t)(ch - 1 - y) * (size_t)cw;
        uint32_t* d = dst + (size_t)y * (size_t)cw;
        for (int x = 0; x < cw; x++) {
            uint32_t p = src[x];
            uint32_t r = p & 0xFF, g = (p >> 8) & 0xFF, b = (p >> 16) & 0xFF;
            d[x] = 0xFF000000u | (b << 16) | (g << 8) | r;
        }
    }
    extern __declspec(dllimport) GL_BOOL WINAPI BitBlt(void*, int, int, int, int, void*, int, int, uint32_t);
    BitBlt(w->hdc, 0, 0, cw, ch, memdc, 0, 0, 0x00CC0020);
    SelectObject(memdc, old);
    DeleteObject(bmp);
    DeleteDC(memdc);
    return atl_int(1);
}

AtlObj* atl_gl_clear(AtlObj* r_o, AtlObj* g_o, AtlObj* b_o, AtlObj* a_o) {
    if (g_gl_current < 0) return atl_int(0);
    double r = gl_to_f64(r_o), g = gl_to_f64(g_o), b = gl_to_f64(b_o), a = gl_to_f64(a_o);
    if (r_o && r_o->tag == ATL_INT && r > 1.0) r /= 255.0;
    if (g_o && g_o->tag == ATL_INT && g > 1.0) g /= 255.0;
    if (b_o && b_o->tag == ATL_INT && b > 1.0) b /= 255.0;
    if (a_o && a_o->tag == ATL_INT && a > 1.0) a /= 255.0;
    p_glClearColor((float)r, (float)g, (float)b, (float)a);
    p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    return atl_int(1);
}

AtlObj* atl_gl_poll(AtlObj* id_o, AtlObj* buf_o, AtlObj* block_o) {
    int idx = gl_win_idx_by_id(gl_to_i64(id_o));
    if (idx < 0) return atl_int(-1);
    int block = (int)gl_to_i64(block_o);
    uint32_t* buf = buf_o ? (uint32_t*)(intptr_t)gl_to_i64(buf_o) : NULL;
    GL_MSG msg;
    for (;;) {
        if (PeekMessageA(&msg, NULL, 0, 0, GL_PM_REMOVE)) {
            if (msg.message == GL_WM_DESTROY && msg.hwnd == g_gl_wins[idx].hwnd) {

                p_wglMakeCurrent(NULL, NULL);
                g_gl_current = -1;
                return atl_int(-1);
            }
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
            continue;
        }
        GLEvent ev;
        if (gl_dequeue(idx, &ev)) {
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

AtlObj* atl_gl_msg_pump(AtlObj* id_o) {
    int idx = gl_win_idx_by_id(gl_to_i64(id_o));
    if (idx < 0) return atl_int(-1);
    if (g_gl_wins[idx].hwnd == NULL) return atl_int(-1);
    GL_MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, GL_PM_REMOVE)) {
        if (msg.message == GL_WM_DESTROY && msg.hwnd == g_gl_wins[idx].hwnd) {

            p_wglMakeCurrent(NULL, NULL);
            g_gl_current = -1;
            return atl_int(-1);
        }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return atl_int(1);
}

AtlObj* atl_gl_event_take(AtlObj* id_o, AtlObj* buf_o) {
    int idx = gl_win_idx_by_id(gl_to_i64(id_o));
    if (idx < 0) return atl_int(-1);
    uint32_t* buf = buf_o ? (uint32_t*)(intptr_t)gl_to_i64(buf_o) : NULL;
    GLEvent ev;
    if (!gl_dequeue(idx, &ev)) return atl_int(0);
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

AtlObj* atl_gl_window_size(AtlObj* id_o, AtlObj* buf_o) {
    int idx = gl_win_idx_by_id(gl_to_i64(id_o));
    if (idx < 0) return atl_int(-1);
    uint32_t* buf = buf_o ? (uint32_t*)(intptr_t)gl_to_i64(buf_o) : NULL;
    if (!buf) return atl_int(0);
    GL_RECT rc;
    if (!GetClientRect(g_gl_wins[idx].hwnd, &rc)) return atl_int(0);
    buf[0] = (uint32_t)(rc.right - rc.left);
    buf[1] = (uint32_t)(rc.bottom - rc.top);
    return atl_int(1);
}

AtlObj* atl_gl_version(AtlObj* d) { (void)d;
    gl_ensure_query_ctx();
    const uint8_t* v = p_glGetString ? p_glGetString(GL_VERSION) : NULL;
    return v ? atl_str((const char*)v) : atl_str("");
}
AtlObj* atl_gl_renderer(AtlObj* d) { (void)d;
    gl_ensure_query_ctx();
    const uint8_t* v = p_glGetString ? p_glGetString(GL_RENDERER) : NULL;
    return v ? atl_str((const char*)v) : atl_str("");
}

AtlObj* atl_gl_getproc(AtlObj* name_o) {
    if (!name_o) return atl_int(0);
    if (!gl_load()) return atl_int(0);
    const char* name = atl_to_cstr(name_o);
    void* p = p_wglGetProcAddress ? p_wglGetProcAddress(name) : NULL;
    if (!p) p = GetProcAddress(LoadLibraryA("opengl32.dll"), name);
    return atl_int((long long)(intptr_t)p);
}

static long long gl_call_impl(const char* name, AtlObj** args, int n) {
    if (!name || !gl_load()) return 0;
    void* p = p_wglGetProcAddress ? p_wglGetProcAddress(name) : NULL;
    if (!p) p = GetProcAddress(LoadLibraryA("opengl32.dll"), name);
    if (!p) return 0;
    const char* sig = gl_sig_lookup(name);
    long long vals[12]; double dvals[12];
    for (int i = 0; i < 12; i++) {
        AtlObj* a = i < n ? args[i] : NULL;
        vals[i] = gl_to_i64(a);
        dvals[i] = gl_to_f64(a);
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
    return gl_bridge12(blk);
}

AtlObj* atl_gl_call(AtlObj* name_o, AtlObj* a1, AtlObj* a2, AtlObj* a3, AtlObj* a4,
                    AtlObj* a5, AtlObj* a6, AtlObj* a7, AtlObj* a8, AtlObj* a9,
                    AtlObj* a10, AtlObj* a11, AtlObj* a12) {
    if (g_gl_current < 0) gl_ensure_query_ctx();
    AtlObj* args[12] = { a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12 };
    long long r = gl_call_impl(name_o ? atl_to_cstr(name_o) : NULL, args, 12);
    return atl_int(r);
}

AtlObj* atl_gl_call_raw(AtlObj* name_o, AtlObj* ret_o, AtlObj* a1, AtlObj* a2,
                        AtlObj* a3, AtlObj* a4, AtlObj* a5, AtlObj* a6, AtlObj* a7,
                        AtlObj* a8, AtlObj* a9, AtlObj* a10, AtlObj* a11, AtlObj* a12) {
    if (g_gl_current < 0) gl_ensure_query_ctx();
    AtlObj* args[12] = { a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12 };
    long long r = gl_call_impl(name_o ? atl_to_cstr(name_o) : NULL, args, 12);
    long long* out = (long long*)(intptr_t)gl_to_i64(ret_o);
    if (out) *out = r;
    return atl_int(r);
}

AtlObj* atl_gl_begin(AtlObj* mode_o) {
    if (g_gl_current < 0) return atl_int(0);
    p_glBegin((GL_UINT)gl_to_i64(mode_o));
    return atl_int(1);
}
AtlObj* atl_gl_end(AtlObj* d) { (void)d;
    if (g_gl_current < 0) return atl_int(0);
    p_glEnd();
    return atl_int(1);
}
AtlObj* atl_gl_vertex(AtlObj* x_o, AtlObj* y_o, AtlObj* z_o) {
    if (g_gl_current < 0) return atl_int(0);
    double x = gl_to_f64(x_o), y = gl_to_f64(y_o);
    if (z_o) { p_glVertex3d(x, y, gl_to_f64(z_o)); }
    else p_glVertex2d(x, y);
    return atl_int(1);
}
AtlObj* atl_gl_color(AtlObj* r_o, AtlObj* g_o, AtlObj* b_o, AtlObj* a_o) {
    if (g_gl_current < 0) return atl_int(0);
    double r = gl_to_f64(r_o), g = gl_to_f64(g_o), b = gl_to_f64(b_o);
    if (a_o) {
        double a = gl_to_f64(a_o);
        if (a_o->tag == ATL_INT && a > 1.0) a /= 255.0;
        if (r_o->tag == ATL_INT && r > 1.0) r /= 255.0;
        if (g_o->tag == ATL_INT && g > 1.0) g /= 255.0;
        if (b_o->tag == ATL_INT && b > 1.0) b /= 255.0;
        p_glColor4d(r, g, b, a);
    } else {
        if (r_o->tag == ATL_INT && r > 1.0) r /= 255.0;
        if (g_o->tag == ATL_INT && g > 1.0) g /= 255.0;
        if (b_o->tag == ATL_INT && b > 1.0) b /= 255.0;
        p_glColor3d(r, g, b);
    }
    return atl_int(1);
}
AtlObj* atl_gl_matrix_mode(AtlObj* m_o) {
    if (g_gl_current < 0) return atl_int(0);
    p_glMatrixMode((GL_UINT)gl_to_i64(m_o));
    return atl_int(1);
}
AtlObj* atl_gl_load_identity(AtlObj* d) { (void)d;
    if (g_gl_current < 0) return atl_int(0);
    p_glLoadIdentity();
    return atl_int(1);
}
AtlObj* atl_gl_ortho(AtlObj* l_o, AtlObj* r_o, AtlObj* b_o, AtlObj* t_o, AtlObj* n_o, AtlObj* f_o) {
    if (g_gl_current < 0) return atl_int(0);
    p_glOrtho(gl_to_f64(l_o), gl_to_f64(r_o), gl_to_f64(b_o), gl_to_f64(t_o),
              gl_to_f64(n_o), gl_to_f64(f_o));
    return atl_int(1);
}
AtlObj* atl_gl_rotate(AtlObj* a_o, AtlObj* x_o, AtlObj* y_o, AtlObj* z_o) {
    if (g_gl_current < 0) return atl_int(0);
    p_glRotated(gl_to_f64(a_o), gl_to_f64(x_o), gl_to_f64(y_o), gl_to_f64(z_o));
    return atl_int(1);
}
AtlObj* atl_gl_translate(AtlObj* x_o, AtlObj* y_o, AtlObj* z_o) {
    if (g_gl_current < 0) return atl_int(0);
    p_glTranslated(gl_to_f64(x_o), gl_to_f64(y_o), gl_to_f64(z_o));
    return atl_int(1);
}
AtlObj* atl_gl_scale(AtlObj* x_o, AtlObj* y_o, AtlObj* z_o) {
    if (g_gl_current < 0) return atl_int(0);
    p_glScaled(gl_to_f64(x_o), gl_to_f64(y_o), gl_to_f64(z_o));
    return atl_int(1);
}
AtlObj* atl_gl_draw_arrays(AtlObj* m_o, AtlObj* first_o, AtlObj* cnt_o) {
    if (g_gl_current < 0) return atl_int(0);
    p_glDrawArrays((GL_UINT)gl_to_i64(m_o), (int)gl_to_i64(first_o), (int)gl_to_i64(cnt_o));
    return atl_int(1);
}

AtlObj* atl_gpu_mem_write(AtlObj* p_o, AtlObj* off_o, AtlObj* v_o, AtlObj* sz_o) {
    uint8_t* p = (uint8_t*)(intptr_t)gl_to_i64(p_o);
    long long off = gl_to_i64(off_o);
    long long v = gl_to_i64(v_o);
    int sz = (int)gl_to_i64(sz_o);
    if (!p) return atl_int(0);
    switch (sz) {
        case 1: p[off] = (uint8_t)v; break;
        case 2: { uint16_t t = (uint16_t)v; atl_memcpy(p + off, &t, 2); break; }
        case 4: { uint32_t t = (uint32_t)v; atl_memcpy(p + off, &t, 4); break; }
        case 8: { uint64_t t = (uint64_t)v; atl_memcpy(p + off, &t, 8); break; }
        default: return atl_int(0);
    }
    return atl_int(1);
}
AtlObj* atl_gpu_mem_read(AtlObj* p_o, AtlObj* off_o, AtlObj* sz_o) {
    uint8_t* p = (uint8_t*)(intptr_t)gl_to_i64(p_o);
    long long off = gl_to_i64(off_o);
    int sz = (int)gl_to_i64(sz_o);
    if (!p) return atl_int(0);
    switch (sz) {
        case 1: return atl_int(p[off]);
        case 2: { uint16_t t; atl_memcpy(&t, p + off, 2); return atl_int(t); }
        case 4: { uint32_t t; atl_memcpy(&t, p + off, 4); return atl_int(t); }
        case 8: { uint64_t t; atl_memcpy(&t, p + off, 8); return atl_int((long long)t); }
    }
    return atl_int(0);
}
AtlObj* atl_gpu_mem_zero(AtlObj* p_o, AtlObj* n_o) {
    uint8_t* p = (uint8_t*)(intptr_t)gl_to_i64(p_o);
    long long n = gl_to_i64(n_o);
    if (!p || n <= 0) return atl_int(0);
    atl_memset(p, 0, (size_t)n);
    return atl_int(1);
}
AtlObj* atl_gpu_mem_writef(AtlObj* p_o, AtlObj* off_o, AtlObj* v_o) {
    uint8_t* p = (uint8_t*)(intptr_t)gl_to_i64(p_o);
    long long off = gl_to_i64(off_o);
    if (!p) return atl_int(0);
    double d = gl_to_f64(v_o);
    atl_memcpy(p + off, &d, 8);
    return atl_int(1);
}
AtlObj* atl_gpu_mem_puts(AtlObj* p_o, AtlObj* off_o, AtlObj* s_o) {
    uint8_t* p = (uint8_t*)(intptr_t)gl_to_i64(p_o);
    long long off = gl_to_i64(off_o);
    const char* s = s_o ? atl_to_cstr(s_o) : "";
    if (!p) return atl_int(0);
    size_t n = 0;
    while (s[n]) n++;
    atl_memcpy(p + off, s, n);
    p[off + n] = 0;
    return atl_int((long long)n);
}

AtlObj* atl_gl_text_draw(AtlObj* id_o, AtlObj* x_o, AtlObj* y_o, AtlObj* size_o,
                         AtlObj* r_o, AtlObj* g_o, AtlObj* b_o, AtlObj* a_o,
                         AtlObj* text_o) {
    int idx = gl_win_idx_by_id(gl_to_i64(id_o));
    if (idx < 0) return atl_int(0);
    const char* text = text_o ? atl_to_cstr(text_o) : "";
    unsigned short* wstr = gl_utf8_to_wstr(text);
    if (!wstr) return atl_int(0);
    int wlen = 0;
    while (wstr[wlen]) wlen++;
    if (wlen == 0) { atl_free(wstr); return atl_int(1); }

    GLWindow* w = &g_gl_wins[idx];

    if (g_gl_current != idx) {
        if (!p_wglMakeCurrent || !p_wglMakeCurrent(w->hdc, w->hglrc)) {
            atl_free(wstr); return atl_int(0);
        }
        g_gl_current = idx;
    }

    if (!p_glGenTextures || !p_glDeleteTextures || !p_glBindTexture ||
        !p_glTexImage2D || !p_glTexParameteri || !p_glPixelStorei ||
        !p_glEnable || !p_glDisable || !p_glBlendFunc ||
        !p_glTexCoord2f || !p_glColor4f) {
        atl_free(wstr); return atl_int(0);
    }

    int px = gl_font_size_clamp((int)gl_to_i64(size_o));
    GLFontSlot* s = gl_font_slot_get(px);
    if (!gl_font_slot_init(s, px) || !gl_font_slot_render(s, wstr, wlen)) {
        atl_free(wstr); return atl_int(0);
    }
    atl_free(wstr);

    GL_UINT tex = 0;
    p_glGenTextures(1, &tex);
    if (!tex) return atl_int(0);
    p_glBindTexture(GL_TEXTURE_2D, tex);
    p_glEnable(GL_TEXTURE_2D);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
    p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, s->bw, s->bh, 0,
                   GL_RGBA, GL_UNSIGNED_BYTE, s->bits);

    double r = gl_to_f64(r_o), g = gl_to_f64(g_o), b = gl_to_f64(b_o), a = gl_to_f64(a_o);
    if (r_o && r_o->tag == ATL_INT && r > 1.0) r /= 255.0;
    if (g_o && g_o->tag == ATL_INT && g > 1.0) g /= 255.0;
    if (b_o && b_o->tag == ATL_INT && b > 1.0) b /= 255.0;
    if (a_o && a_o->tag == ATL_INT && a > 1.0) a /= 255.0;
    p_glColor4f((float)r, (float)g, (float)b, (float)a);

    double x = gl_to_f64(x_o), y = gl_to_f64(y_o);
    p_glEnable(GL_BLEND);
    p_glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    p_glBegin(GL_QUADS);
    p_glTexCoord2f(0, 1); p_glVertex2d(x,         y);
    p_glTexCoord2f(1, 1); p_glVertex2d(x + s->bw, y);
    p_glTexCoord2f(1, 0); p_glVertex2d(x + s->bw, y + s->bh);
    p_glTexCoord2f(0, 0); p_glVertex2d(x,         y + s->bh);
    p_glEnd();
    p_glDisable(GL_BLEND);
    p_glDisable(GL_TEXTURE_2D);
    p_glBindTexture(GL_TEXTURE_2D, 0);
    p_glDeleteTextures(1, &tex);
    return atl_int(1);
}

AtlObj* atl_gl_set_current(AtlObj* id_o) {
    int idx = gl_win_idx_by_id(gl_to_i64(id_o));
    if (idx < 0) return atl_int(0);
    GLWindow* w = &g_gl_wins[idx];
    if (!p_wglMakeCurrent) return atl_int(0);
    if (!p_wglMakeCurrent(w->hdc, w->hglrc)) return atl_int(0);
    g_gl_current = idx;
    return atl_int(1);
}

AtlObj* atl_gl_set_vsync(AtlObj* id_o, AtlObj* on_o) {
    int idx = gl_win_idx_by_id(gl_to_i64(id_o));
    if (idx < 0) return atl_int(0);
    GLWindow* w = &g_gl_wins[idx];
    if (g_gl_current != idx) {
        if (!p_wglMakeCurrent || !p_wglMakeCurrent(w->hdc, w->hglrc)) return atl_int(0);
        g_gl_current = idx;
    }
    if (!p_wglGetProcAddress) return atl_int(0);
    if (!p_wglSwapIntervalEXT)
        p_wglSwapIntervalEXT = (PFN_wglSwapIntervalEXT)p_wglGetProcAddress("wglSwapIntervalEXT");
    if (!p_wglSwapIntervalEXT) return atl_int(0);
    p_wglSwapIntervalEXT(gl_to_i64(on_o) ? 1 : 0);
    return atl_int(1);
}

static int gl_key_code(AtlObj* v) {
    if (!v) return 0;
    if (v->tag == ATL_STRING && v->as.s) return (unsigned char)v->as.s[0];
    return (int)(gl_to_i64(v) & 0xFF);
}

AtlObj* atl_input_key_down(AtlObj* key_o) {
    return atl_int(g_keys[gl_key_code(key_o)] ? 1 : 0);
}

AtlObj* atl_input_key_pressed(AtlObj* key_o) {
    int k = gl_key_code(key_o);
    return atl_int(g_keys[k] && !g_keys_prev[k]);
}

AtlObj* atl_input_mouse_pos(AtlObj* buf_o) {
    int32_t* out = buf_o ? (int32_t*)(intptr_t)gl_to_i64(buf_o) : NULL;
    if (!out) return atl_int(0);
    out[0] = (int32_t)g_mouse_x;
    out[1] = (int32_t)g_mouse_y;
    return atl_int(1);
}

AtlObj* atl_input_mouse_button(AtlObj* btn_o) {
    long long b = gl_to_i64(btn_o);
    if (b == 1) return atl_int((g_mouse_buttons & 1) ? 1 : 0);
    if (b == 2) return atl_int((g_mouse_buttons & 2) ? 1 : 0);
    if (b == 3) return atl_int((g_mouse_buttons & 4) ? 1 : 0);
    return atl_int(0);
}

AtlObj* atl_input_sync(AtlObj* d) { (void)d;
    atl_memcpy(g_keys_prev, g_keys, sizeof(g_keys));
    return atl_int(1);
}
