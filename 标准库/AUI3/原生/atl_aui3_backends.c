// AUI3 v1.1 后端呈现 DLL：D3D11 / Direct2D / Vulkan
// 只做上屏：软件 ARGB 缓冲是唯一光栅器。D3D/D2D 链接 MinGW 导入库；
// Vulkan 通过 vulkan-1.dll 动态加载，避免新增内置链接器导入映射。
#define WIN32_LEAN_AND_MEAN
#define INITGUID
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d2d1.h>
#define VK_USE_PLATFORM_WIN32_KHR
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <stdlib.h>
#include <string.h>

#define A3B_D3D 5
#define A3B_D2D 6
#define A3B_VK  4

static ID3D11Device* g_dev = 0;
static ID3D11DeviceContext* g_ctx = 0;
static IDXGISwapChain* g_sc = 0;
static ID3D11Texture2D* g_bb = 0;
static ID3D11Texture2D* g_tex = 0;
static HWND g_hwnd = 0;
static int g_w = 0, g_h = 0;
static unsigned char* g_tmp = 0;
static size_t g_tmp_cap = 0;
static ID2D1Factory* g_d2d = 0;
static ID3D11Texture2D* g_stage = 0;
static int g_stage_w = 0, g_stage_h = 0;

static void d3d_release(void) {
    if (g_tex) { g_tex->lpVtbl->Release(g_tex); g_tex = 0; }
    if (g_bb) { g_bb->lpVtbl->Release(g_bb); g_bb = 0; }
    if (g_sc) { g_sc->lpVtbl->Release(g_sc); g_sc = 0; }
    if (g_ctx) { g_ctx->lpVtbl->Release(g_ctx); g_ctx = 0; }
    if (g_dev) { g_dev->lpVtbl->Release(g_dev); g_dev = 0; }
    g_hwnd = 0; g_w = 0; g_h = 0;
}

static int d3d_init(HWND hwnd, int w, int h) {
    DXGI_SWAP_CHAIN_DESC sd;
    D3D11_TEXTURE2D_DESC td;
    HRESULT hr;
    if (g_hwnd == hwnd && g_w == w && g_h == h && g_sc) {
        if (g_bb && g_tex) return 1;
        if (!g_bb) {
            hr = g_sc->lpVtbl->GetBuffer(g_sc, 0, &IID_ID3D11Texture2D, (void**)&g_bb);
            if (FAILED(hr)) return 0;
        }
        memset(&td, 0, sizeof(td));
        td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        hr = g_dev->lpVtbl->CreateTexture2D(g_dev, &td, 0, &g_tex);
        return SUCCEEDED(hr);
    }
    if (g_sc && g_hwnd == hwnd && (g_w != w || g_h != h)) {
        if (g_tex) { g_tex->lpVtbl->Release(g_tex); g_tex = 0; }
        if (g_bb) { g_bb->lpVtbl->Release(g_bb); g_bb = 0; }
        g_w = w; g_h = h;
        hr = g_sc->lpVtbl->ResizeBuffers(g_sc, 0, w, h, DXGI_FORMAT_B8G8R8A8_UNORM, 0);
        if (FAILED(hr)) { d3d_release(); return 0; }
        hr = g_sc->lpVtbl->GetBuffer(g_sc, 0, &IID_ID3D11Texture2D, (void**)&g_bb);
        if (FAILED(hr)) { d3d_release(); return 0; }
        memset(&td, 0, sizeof(td));
        td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        hr = g_dev->lpVtbl->CreateTexture2D(g_dev, &td, 0, &g_tex);
        return SUCCEEDED(hr);
    }
    d3d_release();
    memset(&sd, 0, sizeof(sd));
    sd.BufferDesc.Width = w;
    sd.BufferDesc.Height = h;
    sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 1;
    sd.OutputWindow = hwnd;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    hr = D3D11CreateDeviceAndSwapChain(0, D3D_DRIVER_TYPE_HARDWARE, 0, 0, 0, 0,
                                       D3D11_SDK_VERSION, &sd, &g_sc, &g_dev, 0, &g_ctx);
    if (FAILED(hr)) { d3d_release(); return 0; }
    hr = g_sc->lpVtbl->GetBuffer(g_sc, 0, &IID_ID3D11Texture2D, (void**)&g_bb);
    if (FAILED(hr)) { d3d_release(); return 0; }
    memset(&td, 0, sizeof(td));
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    hr = g_dev->lpVtbl->CreateTexture2D(g_dev, &td, 0, &g_tex);
    if (FAILED(hr)) { d3d_release(); return 0; }
    g_hwnd = hwnd; g_w = w; g_h = h;
    return 1;
}

static int d3d_present(HWND hwnd, int cw, int ch, int sw, int sh, const uint32_t* src) {
    unsigned char* dst;
    int y, x;
    HRESULT hr;
    if (!d3d_init(hwnd, cw, ch)) return 0;
    if (!src || sw <= 0 || sh <= 0 || cw <= 0 || ch <= 0) return 0;
    if (g_tmp_cap < (size_t)cw * (size_t)ch * 4u) {
        unsigned char* p = (unsigned char*)realloc(g_tmp, (size_t)cw * (size_t)ch * 4u);
        if (!p) return 0;
        g_tmp = p; g_tmp_cap = (size_t)cw * (size_t)ch * 4u;
    }
    dst = g_tmp;
    for (y = 0; y < ch; y++) {
        int sy = (ch - 1 - y) * sh / ch;
        if (sy < 0) sy = 0;
        if (sy >= sh) sy = sh - 1;
        for (x = 0; x < cw; x++) {
            int sx = x * sw / cw;
            uint32_t v = src[(size_t)sy * (size_t)sw + (size_t)sx];
            unsigned char* d = dst + ((size_t)y * (size_t)cw + (size_t)x) * 4u;
            d[0] = (unsigned char)(v & 0xFF);
            d[1] = (unsigned char)((v >> 8) & 0xFF);
            d[2] = (unsigned char)((v >> 16) & 0xFF);
            d[3] = (unsigned char)((v >> 24) & 0xFF);
        }
    }
    g_ctx->lpVtbl->UpdateSubresource(g_ctx, (ID3D11Resource*)g_tex, 0, 0, dst, (UINT)cw * 4u, 0);
    g_ctx->lpVtbl->CopyResource(g_ctx, (ID3D11Resource*)g_bb, (ID3D11Resource*)g_tex);
    hr = g_sc->lpVtbl->Present(g_sc, 0, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        d3d_release();
        return 0;
    }
    return SUCCEEDED(hr) ? 1 : 0;
}

static int d3d_read_pixel(HWND hwnd, int x, int y) {
    D3D11_TEXTURE2D_DESC td;
    D3D11_MAPPED_SUBRESOURCE m;
    uint32_t v = 0xFFFFFFFFu;
    if (!g_dev || !g_ctx || !g_tex) return -1;
    if (x < 0 || y < 0 || x >= g_w || y >= g_h) return -1;
    if (!g_stage || g_stage_w != g_w || g_stage_h != g_h) {
        if (g_stage) { g_stage->lpVtbl->Release(g_stage); g_stage = 0; }
        memset(&td, 0, sizeof(td));
        td.Width = (UINT)g_w; td.Height = (UINT)g_h; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(g_dev->lpVtbl->CreateTexture2D(g_dev, &td, 0, &g_stage))) { g_stage = 0; return -1; }
        g_stage_w = g_w; g_stage_h = g_h;
    }
    g_ctx->lpVtbl->CopyResource(g_ctx, (ID3D11Resource*)g_stage, (ID3D11Resource*)g_tex);
    memset(&m, 0, sizeof(m));
    if (FAILED(g_ctx->lpVtbl->Map(g_ctx, (ID3D11Resource*)g_stage, 0, D3D11_MAP_READ, 0, &m))) return -1;
    v = *(const uint32_t*)((const unsigned char*)m.pData + (size_t)y * m.RowPitch + (size_t)x * 4u);
    g_ctx->lpVtbl->Unmap(g_ctx, (ID3D11Resource*)g_stage, 0);
    /* BGRA -> 0xAARRGGBB（与 a3_read_pixel 一致） */
    return (int)((v & 0xFF000000u) | (((v >> 16) & 0xFFu) << 16) | (v & 0xFF00u) | (v & 0xFFu));
}

static int d2d_available(void) {    if (!g_d2d) {
        HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, 0, (void**)&g_d2d);
        if (FAILED(hr)) return 0;
    }
    return g_d2d ? 1 : 0;
}

// Vulkan（动态加载，只做 buffer->image 呈现）
static HMODULE g_vk_mod = 0;
static PFN_vkGetInstanceProcAddr g_vk_gipa = 0;
static PFN_vkGetDeviceProcAddr g_vk_gdpa = 0;
static PFN_vkCreateInstance g_vk_create_instance = 0;
static PFN_vkEnumerateInstanceExtensionProperties g_vk_enum_ext = 0;
static PFN_vkCreateWin32SurfaceKHR g_vk_create_surface = 0;
static PFN_vkEnumeratePhysicalDevices g_vk_enum_phys = 0;
static PFN_vkGetPhysicalDeviceQueueFamilyProperties g_vk_queue_props = 0;
static PFN_vkGetPhysicalDeviceSurfaceSupportKHR g_vk_surface_support = 0;
static PFN_vkCreateDevice g_vk_create_device = 0;
static PFN_vkGetDeviceQueue g_vk_get_queue = 0;
static PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR g_vk_surface_caps = 0;
static PFN_vkGetPhysicalDeviceSurfaceFormatsKHR g_vk_surface_formats = 0;
static PFN_vkGetPhysicalDeviceSurfacePresentModesKHR g_vk_present_modes = 0;
static PFN_vkCreateSwapchainKHR g_vk_create_swapchain = 0;
static PFN_vkDestroySwapchainKHR g_vk_destroy_swapchain = 0;
static PFN_vkGetSwapchainImagesKHR g_vk_get_images = 0;
static PFN_vkCreateCommandPool g_vk_create_pool = 0;
static PFN_vkAllocateCommandBuffers g_vk_alloc_cmd = 0;
static PFN_vkCreateBuffer g_vk_create_buffer = 0;
static PFN_vkGetBufferMemoryRequirements g_vk_buf_req = 0;
static PFN_vkAllocateMemory g_vk_alloc_mem = 0;
static PFN_vkBindBufferMemory g_vk_bind_buf = 0;
static PFN_vkMapMemory g_vk_map_fn = 0;
static PFN_vkUnmapMemory g_vk_unmap = 0;
static PFN_vkCreateSemaphore g_vk_create_sem = 0;
static PFN_vkAcquireNextImageKHR g_vk_acquire = 0;
static PFN_vkQueueSubmit g_vk_submit = 0;
static PFN_vkQueuePresentKHR g_vk_present = 0;
static PFN_vkQueueWaitIdle g_vk_queue_wait = 0;
static PFN_vkBeginCommandBuffer g_vk_begin = 0;
static PFN_vkEndCommandBuffer g_vk_end = 0;
static PFN_vkCmdPipelineBarrier g_vk_barrier = 0;
static PFN_vkCmdCopyBufferToImage g_vk_copy = 0;
static PFN_vkDestroySurfaceKHR g_vk_destroy_surface = 0;

static VkInstance g_vk_inst = 0;
static VkPhysicalDevice g_vk_phys = 0;
static VkDevice g_vk_dev = 0;
static VkQueue g_vk_q = 0;
static VkSurfaceKHR g_vk_surf = 0;
static VkSwapchainKHR g_vk_sc = 0;
static VkExtent2D g_vk_ext;
static VkFormat g_vk_fmt;
static uint32_t g_vk_qfam = 0;
static uint32_t g_vk_nimg = 0;
static VkImage g_vk_imgs[8];
static VkCommandPool g_vk_pool = 0;
static VkCommandBuffer g_vk_cmd = 0;
static VkBuffer g_vk_buf = 0;
static VkDeviceMemory g_vk_mem = 0;
static void* g_vk_map = 0;
static VkSemaphore g_vk_sem = 0;
static HWND g_vk_hwnd = 0;
static int g_vk_ok = 0;
static int g_vk_w = 0, g_vk_h = 0;

static int vk_load(void) {
    if (g_vk_mod) return 1;
    g_vk_mod = LoadLibraryA("vulkan-1.dll");
    if (!g_vk_mod) return 0;
    g_vk_gipa = (PFN_vkGetInstanceProcAddr)GetProcAddress(g_vk_mod, "vkGetInstanceProcAddr");
    g_vk_create_instance = (PFN_vkCreateInstance)GetProcAddress(g_vk_mod, "vkCreateInstance");
    g_vk_enum_ext = (PFN_vkEnumerateInstanceExtensionProperties)GetProcAddress(g_vk_mod, "vkEnumerateInstanceExtensionProperties");
    return (g_vk_gipa && g_vk_create_instance) ? 1 : 0;
}

static int vk_init(HWND hwnd, int w, int h);
static int vk_present(HWND hwnd, int cw, int ch, int sw, int sh, const uint32_t* src);

static CRITICAL_SECTION g_vk_cs;
static volatile LONG g_vk_cs_ok = 0;

static void vk_enter(void) {
    if (InterlockedCompareExchange(&g_vk_cs_ok, 1, 0) == 0) {
        InitializeCriticalSection(&g_vk_cs);
        InterlockedExchange(&g_vk_cs_ok, 2);
    }
    while (g_vk_cs_ok != 2) Sleep(0);
    EnterCriticalSection(&g_vk_cs);
}

static void vk_leave(void) {
    LeaveCriticalSection(&g_vk_cs);
}

static int vk_init_locked(HWND hwnd, int w, int h) {
    VkApplicationInfo ai;
    VkInstanceCreateInfo ici;
    const char* exts[2];
    uint32_t n = 0;
    VkPhysicalDevice devs[8];
    uint32_t qn = 0;
    VkQueueFamilyProperties qp[16];
    uint32_t i, pick = 0xFFFFFFFFu;
    VkDeviceQueueCreateInfo qci;
    float prio = 1.0f;
    VkDeviceCreateInfo dci;
    const char* dexts[1];
    VkWin32SurfaceCreateInfoKHR sci;
    VkSwapchainCreateInfoKHR sw;
    VkSurfaceCapabilitiesKHR caps;
    uint32_t fn = 0;
    VkSurfaceFormatKHR fmts[16];
    int has_present = 0;
    if (!vk_load()) return 0;
    if (g_vk_hwnd == hwnd && g_vk_ok && g_vk_w == w && g_vk_h == h) return 1;
    if (g_vk_sc && (g_vk_w != w || g_vk_h != h)) {
        if (g_vk_destroy_swapchain) { g_vk_destroy_swapchain(g_vk_dev, g_vk_sc, 0); g_vk_sc = 0; }
        if (g_vk_buf) { PFN_vkDestroyBuffer db = (PFN_vkDestroyBuffer)g_vk_gipa(g_vk_inst, "vkDestroyBuffer"); if (db) db(g_vk_dev, g_vk_buf, 0); g_vk_buf = 0; }
        if (g_vk_mem) { PFN_vkFreeMemory fm = (PFN_vkFreeMemory)g_vk_gipa(g_vk_inst, "vkFreeMemory"); if (fm) fm(g_vk_dev, g_vk_mem, 0); g_vk_mem = 0; g_vk_map = 0; }
    }
    if (!g_vk_inst) {
        memset(&ai, 0, sizeof(ai));
        ai.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        ai.pApplicationName = "AUI3";
        ai.applicationVersion = 1;
        ai.pEngineName = "atlanage";
        ai.engineVersion = 1;
        ai.apiVersion = VK_API_VERSION_1_3;
        exts[0] = VK_KHR_SURFACE_EXTENSION_NAME;
        exts[1] = VK_KHR_WIN32_SURFACE_EXTENSION_NAME;
        memset(&ici, 0, sizeof(ici));
        ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ici.pApplicationInfo = &ai;
        ici.enabledExtensionCount = 2;
        ici.ppEnabledExtensionNames = exts;
        if (g_vk_create_instance(&ici, 0, &g_vk_inst) != VK_SUCCESS) return 0;
        g_vk_gipa = (PFN_vkGetInstanceProcAddr)GetProcAddress(g_vk_mod, "vkGetInstanceProcAddr");
        g_vk_create_surface = (PFN_vkCreateWin32SurfaceKHR)g_vk_gipa(g_vk_inst, "vkCreateWin32SurfaceKHR");
        g_vk_destroy_surface = (PFN_vkDestroySurfaceKHR)g_vk_gipa(g_vk_inst, "vkDestroySurfaceKHR");
        g_vk_enum_phys = (PFN_vkEnumeratePhysicalDevices)g_vk_gipa(g_vk_inst, "vkEnumeratePhysicalDevices");
        g_vk_queue_props = (PFN_vkGetPhysicalDeviceQueueFamilyProperties)g_vk_gipa(g_vk_inst, "vkGetPhysicalDeviceQueueFamilyProperties");
        g_vk_surface_support = (PFN_vkGetPhysicalDeviceSurfaceSupportKHR)g_vk_gipa(g_vk_inst, "vkGetPhysicalDeviceSurfaceSupportKHR");
        g_vk_create_device = (PFN_vkCreateDevice)g_vk_gipa(g_vk_inst, "vkCreateDevice");
        g_vk_get_queue = (PFN_vkGetDeviceQueue)g_vk_gipa(g_vk_inst, "vkGetDeviceQueue");
        g_vk_surface_caps = (PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR)g_vk_gipa(g_vk_inst, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
        g_vk_surface_formats = (PFN_vkGetPhysicalDeviceSurfaceFormatsKHR)g_vk_gipa(g_vk_inst, "vkGetPhysicalDeviceSurfaceFormatsKHR");
        g_vk_present_modes = (PFN_vkGetPhysicalDeviceSurfacePresentModesKHR)g_vk_gipa(g_vk_inst, "vkGetPhysicalDeviceSurfacePresentModesKHR");
        if (!g_vk_create_surface || !g_vk_enum_phys) return 0;
    }
    if (!g_vk_surf) {
        memset(&sci, 0, sizeof(sci));
        sci.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
        sci.hinstance = GetModuleHandleA(0);
        sci.hwnd = hwnd;
        if (g_vk_create_surface(g_vk_inst, &sci, 0, &g_vk_surf) != VK_SUCCESS) return 0;
    }
    if (!g_vk_phys) {
        if (g_vk_enum_phys(g_vk_inst, &n, 0) != VK_SUCCESS || n == 0) return 0;
        if (n > 8) n = 8;
        if (g_vk_enum_phys(g_vk_inst, &n, devs) != VK_SUCCESS) return 0;
        for (i = 0; i < n && pick == 0xFFFFFFFFu; i++) {
            uint32_t q;
            has_present = 0;
            g_vk_queue_props(devs[i], &qn, 0);
            if (qn > 16) qn = 16;
            g_vk_queue_props(devs[i], &qn, qp);
            for (q = 0; q < qn; q++) {
                VkBool32 sp = VK_FALSE;
                if (qp[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                    if (g_vk_surface_support && g_vk_surface_support(devs[i], q, g_vk_surf, &sp) == VK_SUCCESS && sp) {
                        pick = i; g_vk_qfam = q; has_present = 1; break;
                    }
                }
            }
        }
        if (pick == 0xFFFFFFFFu || !has_present) return 0;
        g_vk_phys = devs[pick];
        memset(&qci, 0, sizeof(qci));
        qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = g_vk_qfam;
        qci.queueCount = 1;
        qci.pQueuePriorities = &prio;
        dexts[0] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        memset(&dci, 0, sizeof(dci));
        dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        dci.enabledExtensionCount = 1;
        dci.ppEnabledExtensionNames = dexts;
        if (g_vk_create_device(g_vk_phys, &dci, 0, &g_vk_dev) != VK_SUCCESS) return 0;
        g_vk_gdpa = (PFN_vkGetDeviceProcAddr)g_vk_gipa(g_vk_inst, "vkGetDeviceProcAddr");
        if (!g_vk_gdpa) return 0;
        g_vk_get_queue = (PFN_vkGetDeviceQueue)g_vk_gdpa(g_vk_dev, "vkGetDeviceQueue");
        if (g_vk_get_queue) g_vk_get_queue(g_vk_dev, g_vk_qfam, 0, &g_vk_q);
        g_vk_create_swapchain = (PFN_vkCreateSwapchainKHR)g_vk_gdpa(g_vk_dev, "vkCreateSwapchainKHR");
        g_vk_destroy_swapchain = (PFN_vkDestroySwapchainKHR)g_vk_gdpa(g_vk_dev, "vkDestroySwapchainKHR");
        g_vk_get_images = (PFN_vkGetSwapchainImagesKHR)g_vk_gdpa(g_vk_dev, "vkGetSwapchainImagesKHR");
        g_vk_create_pool = (PFN_vkCreateCommandPool)g_vk_gdpa(g_vk_dev, "vkCreateCommandPool");
        g_vk_alloc_cmd = (PFN_vkAllocateCommandBuffers)g_vk_gdpa(g_vk_dev, "vkAllocateCommandBuffers");
        g_vk_create_buffer = (PFN_vkCreateBuffer)g_vk_gdpa(g_vk_dev, "vkCreateBuffer");
        g_vk_buf_req = (PFN_vkGetBufferMemoryRequirements)g_vk_gdpa(g_vk_dev, "vkGetBufferMemoryRequirements");
        g_vk_alloc_mem = (PFN_vkAllocateMemory)g_vk_gdpa(g_vk_dev, "vkAllocateMemory");
        g_vk_bind_buf = (PFN_vkBindBufferMemory)g_vk_gdpa(g_vk_dev, "vkBindBufferMemory");
        g_vk_map_fn = (PFN_vkMapMemory)g_vk_gdpa(g_vk_dev, "vkMapMemory");
        g_vk_unmap = (PFN_vkUnmapMemory)g_vk_gdpa(g_vk_dev, "vkUnmapMemory");
        g_vk_create_sem = (PFN_vkCreateSemaphore)g_vk_gdpa(g_vk_dev, "vkCreateSemaphore");
        g_vk_acquire = (PFN_vkAcquireNextImageKHR)g_vk_gdpa(g_vk_dev, "vkAcquireNextImageKHR");
        g_vk_submit = (PFN_vkQueueSubmit)g_vk_gdpa(g_vk_dev, "vkQueueSubmit");
        g_vk_present = (PFN_vkQueuePresentKHR)g_vk_gdpa(g_vk_dev, "vkQueuePresentKHR");
        g_vk_queue_wait = (PFN_vkQueueWaitIdle)g_vk_gdpa(g_vk_dev, "vkQueueWaitIdle");
        g_vk_begin = (PFN_vkBeginCommandBuffer)g_vk_gdpa(g_vk_dev, "vkBeginCommandBuffer");
        g_vk_end = (PFN_vkEndCommandBuffer)g_vk_gdpa(g_vk_dev, "vkEndCommandBuffer");
        g_vk_barrier = (PFN_vkCmdPipelineBarrier)g_vk_gdpa(g_vk_dev, "vkCmdPipelineBarrier");
        g_vk_copy = (PFN_vkCmdCopyBufferToImage)g_vk_gdpa(g_vk_dev, "vkCmdCopyBufferToImage");
        if (!g_vk_create_swapchain || !g_vk_get_images || !g_vk_create_pool || !g_vk_alloc_cmd ||
            !g_vk_create_buffer || !g_vk_buf_req || !g_vk_alloc_mem || !g_vk_bind_buf ||
            !g_vk_map_fn || !g_vk_create_sem || !g_vk_acquire || !g_vk_submit || !g_vk_present ||
            !g_vk_queue_wait || !g_vk_begin || !g_vk_end || !g_vk_barrier || !g_vk_copy) return 0;
        {
            VkCommandPoolCreateInfo pci;
            VkCommandBufferAllocateInfo cbi;
            VkSemaphoreCreateInfo si;
            memset(&pci, 0, sizeof(pci));
            pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            pci.flags = 0;
            pci.queueFamilyIndex = g_vk_qfam;
            if (g_vk_create_pool(g_vk_dev, &pci, 0, &g_vk_pool) != VK_SUCCESS) return 0;
            memset(&cbi, 0, sizeof(cbi));
            cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            cbi.commandPool = g_vk_pool;
            cbi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            cbi.commandBufferCount = 1;
            if (g_vk_alloc_cmd(g_vk_dev, &cbi, &g_vk_cmd) != VK_SUCCESS) return 0;
            memset(&si, 0, sizeof(si));
            si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            if (g_vk_create_sem(g_vk_dev, &si, 0, &g_vk_sem) != VK_SUCCESS) return 0;
        }
    }
    if (g_vk_surface_formats) {
        uint32_t fc = 16;
        if (g_vk_surface_formats(g_vk_phys, g_vk_surf, &fc, 0) == VK_SUCCESS) {
            if (fc > 16) fc = 16;
            if (g_vk_surface_formats(g_vk_phys, g_vk_surf, &fc, fmts) == VK_SUCCESS) {
                g_vk_fmt = (fc > 0) ? fmts[0].format : VK_FORMAT_B8G8R8A8_UNORM;
                for (fn = 0; fn < fc; fn++) if (fmts[fn].format == VK_FORMAT_B8G8R8A8_UNORM) { g_vk_fmt = fmts[fn].format; break; }
            }
        }
    }
    if (!g_vk_sc) {
        uint32_t fc = 16;
        if (g_vk_surface_caps && g_vk_surface_caps(g_vk_phys, g_vk_surf, &caps) != VK_SUCCESS) return 0;
        if (g_vk_surface_formats && g_vk_surface_formats(g_vk_phys, g_vk_surf, &fc, fmts) == VK_SUCCESS && fc > 0) {
            g_vk_fmt = fmts[0].format;
            for (fn = 0; fn < fc && fn < 16; fn++) if (fmts[fn].format == VK_FORMAT_B8G8R8A8_UNORM) { g_vk_fmt = fmts[fn].format; break; }
        } else {
            g_vk_fmt = VK_FORMAT_B8G8R8A8_UNORM;
        }
        memset(&sw, 0, sizeof(sw));
        sw.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        sw.surface = g_vk_surf;
        sw.minImageCount = caps.minImageCount + 1;
        sw.imageFormat = g_vk_fmt;
        sw.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        sw.imageExtent.width = (uint32_t)w;
        sw.imageExtent.height = (uint32_t)h;
        sw.imageArrayLayers = 1;
        sw.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        sw.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        sw.queueFamilyIndexCount = 1;
        sw.pQueueFamilyIndices = &g_vk_qfam;
        sw.preTransform = caps.currentTransform;
        sw.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        sw.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        sw.clipped = VK_TRUE;
        if (g_vk_create_swapchain(g_vk_dev, &sw, 0, &g_vk_sc) != VK_SUCCESS) return 0;
    }
    if (!g_vk_buf) {
        VkBufferCreateInfo bi;
        VkMemoryRequirements mr;
        VkMemoryAllocateInfo mai;
        VkPhysicalDeviceMemoryProperties mp;
        PFN_vkGetPhysicalDeviceMemoryProperties gp;
        uint32_t mem_type = 0xFFFFFFFFu;
        uint32_t i;
        uint32_t imgs = 8;
        if (g_vk_get_images(g_vk_dev, g_vk_sc, &imgs, g_vk_imgs) != VK_SUCCESS || imgs == 0) return 0;
        g_vk_nimg = imgs;
        memset(&bi, 0, sizeof(bi));
        bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size = (VkDeviceSize)w * (VkDeviceSize)h * 4u;
        bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (g_vk_create_buffer(g_vk_dev, &bi, 0, &g_vk_buf) != VK_SUCCESS) return 0;
        g_vk_buf_req(g_vk_dev, g_vk_buf, &mr);
        gp = (PFN_vkGetPhysicalDeviceMemoryProperties)g_vk_gipa(g_vk_inst, "vkGetPhysicalDeviceMemoryProperties");
        if (!gp) return 0;
        gp(g_vk_phys, &mp);
        for (i = 0; i < mp.memoryTypeCount; i++) {
            if ((mr.memoryTypeBits & (1u << i)) &&
                (mp.memoryTypes[i].propertyFlags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
                    (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
                mem_type = i; break;
            }
        }
        if (mem_type == 0xFFFFFFFFu) return 0;
        memset(&mai, 0, sizeof(mai));
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = mr.size;
        mai.memoryTypeIndex = mem_type;
        if (g_vk_alloc_mem(g_vk_dev, &mai, 0, &g_vk_mem) != VK_SUCCESS) return 0;
        if (g_vk_bind_buf(g_vk_dev, g_vk_buf, g_vk_mem, 0) != VK_SUCCESS) return 0;
        if (g_vk_map_fn(g_vk_dev, g_vk_mem, 0, VK_WHOLE_SIZE, 0, &g_vk_map) != VK_SUCCESS) return 0;
    }
    g_vk_hwnd = hwnd; g_vk_w = w; g_vk_h = h; g_vk_ok = 1;
    return 1;
}

static int vk_init(HWND hwnd, int w, int h) {
    return vk_init_locked(hwnd, w, h);
}

static int vk_present_locked(HWND hwnd, int cw, int ch, int sw, int sh, const uint32_t* src) {
    uint32_t idx = 0;
    VkCommandBufferBeginInfo bi;
    VkImageMemoryBarrier b1, b2;
    VkBufferImageCopy cp;
    VkSubmitInfo si;
    VkPresentInfoKHR pi;
    int y, x;
    if (!vk_init(hwnd, cw, ch)) return 0;
    if (!g_vk_map || !src) return 0;
    for (y = 0; y < ch; y++) {
        int sy = (ch - 1 - y) * sh / ch;
        for (x = 0; x < cw; x++) {
            int sx = x * sw / cw;
            ((uint32_t*)g_vk_map)[(size_t)y * (size_t)cw + (size_t)x] = src[(size_t)sy * (size_t)sw + (size_t)sx];
        }
    }
    if (g_vk_queue_wait) g_vk_queue_wait(g_vk_q);
    if (g_vk_acquire(g_vk_dev, g_vk_sc, UINT64_MAX, g_vk_sem, 0, &idx) != VK_SUCCESS) return 0;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    if (g_vk_begin(g_vk_cmd, &bi) != VK_SUCCESS) return 0;
    memset(&b1, 0, sizeof(b1));
    b1.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b1.srcAccessMask = 0;
    b1.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b1.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    b1.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b1.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b1.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b1.image = g_vk_imgs[idx];
    b1.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b1.subresourceRange.levelCount = 1;
    b1.subresourceRange.layerCount = 1;
    g_vk_barrier(g_vk_cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &b1);
    memset(&cp, 0, sizeof(cp));
    cp.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    cp.imageSubresource.layerCount = 1;
    cp.imageExtent.width = (uint32_t)cw;
    cp.imageExtent.height = (uint32_t)ch;
    cp.imageExtent.depth = 1;
    g_vk_copy(g_vk_cmd, g_vk_buf, g_vk_imgs[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
    memset(&b2, 0, sizeof(b2));
    b2.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b2.dstAccessMask = 0;
    b2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b2.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    b2.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b2.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b2.image = g_vk_imgs[idx];
    b2.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b2.subresourceRange.levelCount = 1;
    b2.subresourceRange.layerCount = 1;
    g_vk_barrier(g_vk_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, 0, 0, 0, 1, &b2);
    if (g_vk_end(g_vk_cmd) != VK_SUCCESS) return 0;
    memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &g_vk_sem;
    {
        VkPipelineStageFlags st = VK_PIPELINE_STAGE_TRANSFER_BIT;
        si.pWaitDstStageMask = &st;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &g_vk_cmd;
        if (g_vk_submit(g_vk_q, 1, &si, 0) != VK_SUCCESS) return 0;
    }
    if (g_vk_queue_wait) g_vk_queue_wait(g_vk_q);
    memset(&pi, 0, sizeof(pi));
    pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    pi.swapchainCount = 1;
    pi.pSwapchains = &g_vk_sc;
    pi.pImageIndices = &idx;
    if (g_vk_present(g_vk_q, &pi) != VK_SUCCESS) { g_vk_ok = 0; return 0; }
    return 1;
}

static int vk_present(HWND hwnd, int cw, int ch, int sw, int sh, const uint32_t* src) {
    int r;
    vk_enter();
    r = vk_present_locked(hwnd, cw, ch, sw, sh, src);
    vk_leave();
    return r;
}

static int vk_read_pixel(int x, int y) {
    uint32_t v;
    if (!g_vk_map || x < 0 || y < 0 || x >= g_vk_w || y >= g_vk_h) return -1;
    v = ((const uint32_t*)g_vk_map)[(size_t)y * (size_t)g_vk_w + (size_t)x];
    return (int)((v & 0xFF000000u) | (((v >> 16) & 0xFFu) << 16) | (v & 0xFF00u) | (v & 0xFFu));
}

__declspec(dllexport) int a3b_available(int backend) {
    if (backend == A3B_D3D || backend == A3B_D2D) {
        if (!LoadLibraryA("d3d11.dll") || !LoadLibraryA("dxgi.dll")) return 0;
        if (backend == A3B_D2D) return LoadLibraryA("d2d1.dll") ? 1 : 0;
        return 1;
    }
    if (backend == A3B_VK) {
        return vk_load() ? 1 : 0;
    }
    return 0;
}

__declspec(dllexport) int a3b_present(int backend, void* hwnd, int cw, int ch, int sw, int sh, const uint32_t* pixels) {
    if (backend == A3B_D3D) return d3d_present((HWND)hwnd, cw, ch, sw, sh, pixels);
    if (backend == A3B_D2D) {
        if (!d2d_available()) return 0;
        return d3d_present((HWND)hwnd, cw, ch, sw, sh, pixels);
    }
    if (backend == A3B_VK) return vk_present((HWND)hwnd, cw, ch, sw, sh, pixels);
    return 0;
}

__declspec(dllexport) int a3b_read_pixel(int backend, void* hwnd, int x, int y) {
    if (backend == A3B_D3D || backend == A3B_D2D) return d3d_read_pixel((HWND)hwnd, x, y);
    if (backend == A3B_VK) return vk_read_pixel(x, y);
    return -1;
}

__declspec(dllexport) const char* a3b_name(int backend) {
    if (backend == A3B_D3D) return "D3D11";
    if (backend == A3B_D2D) return "Direct2D";
    if (backend == A3B_VK) return "Vulkan";
    return "";
}
