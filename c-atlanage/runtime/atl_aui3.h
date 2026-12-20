// AUI3 原生窗口、绘制和输入接口。
#ifndef ATL_AUI3_H
#define ATL_AUI3_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// 限额
#define A3_MAX_LAYERS        16
#define A3_MAX_WINDOWS       1024
#define A3_MAX_CONTROLS      4096
#define A3_MAX_TEXTURE       4096
#define A3_DEFAULT_MEM_MB    256
#define A3_MAX_PATH          260
#define A3_MAX_CLIP          16
#define A3_MAX_PATHCLIP      4      // 路径裁剪嵌套深度（每层一张 canvas 大小的掩码）
#define A3_EVENT_SLOTS       256

// 窗口种类 / 状态
#define A3_KIND_INTERNAL     0
#define A3_KIND_INDEPENDENT  1
#define A3_KIND_CHILD        2

#define A3_ST_CLOSED         0
#define A3_ST_KEPT           1   // 窗.关：隐藏、保留资源、不穿透
#define A3_ST_HIDDEN         2   // 窗.隐：隐藏、穿透
#define A3_ST_VISIBLE        3

// 后端
#define A3_BACKEND_AUTO      0
#define A3_BACKEND_GL        1
#define A3_BACKEND_GDI       2
#define A3_BACKEND_CPU       3
#define A3_BACKEND_VK        4
#define A3_BACKEND_D3D       5
#define A3_BACKEND_D2D       6

// 缩放模式
#define A3_SCALE_FIT         0   // 适应（letterbox，默认）
#define A3_SCALE_STRETCH     1   // 拉伸
#define A3_SCALE_CROP        2   // 裁剪
#define A3_SCALE_NATIVE      3   // 原始

// 置顶模式
#define A3_TOP_NORMAL        0
#define A3_TOP_TOPMOST       1
#define A3_TOP_FOCUS         2

// 事件类型（与 V1/V2 32B 协议兼容 + 扩展）
#define A3_EV_KEYDOWN        1
#define A3_EV_MOUSEMOVE      2
#define A3_EV_MOUSEDOWN      3
#define A3_EV_MOUSEUP        4
#define A3_EV_WHEEL          5
#define A3_EV_CLOSE          6
#define A3_EV_RESIZE         7
#define A3_EV_CHAR           8
#define A3_EV_KEYUP          9
#define A3_EV_DPICHANGED     10
#define A3_EV_FOCUS          11
#define A3_EV_HOTKEY         13

// 错误码
#define A3_E_LAYER_MISSING   101
#define A3_E_LAYER_DUP       102
#define A3_E_LAYER_CREATE    103
#define A3_E_LAYER_IN_BLOCK  104
#define A3_E_WIN_MISSING     201
#define A3_E_WIN_ID          202
#define A3_E_INTERNAL_TOP    203
#define A3_E_LIMIT           204
#define A3_E_BACKEND         301
#define A3_E_BACKEND_INIT    302
#define A3_E_CTRL_DUP        401
#define A3_E_TPL_MISSING     402
#define A3_E_CTRL_MEMBER     403
#define A3_E_LAYOUT          501
#define A3_E_ANIM_TARGETS    601
#define A3_E_ANIM_TARGET     602
#define A3_E_RES_MISSING     701
#define A3_E_RES_FORMAT      702
#define A3_E_MOD_CYCLE       801
#define A3_E_MOD_PRIVATE     802
#define A3_E_INTERNAL        900

// 主数据结构（公开给 selftest / ABI 层）
typedef struct A3Clip {
    int32_t x, y, w, h;
} A3Clip;

typedef struct A3Window {
    int64_t id;
    int64_t parent_id;
    int32_t seq;
    int32_t kind;
    int32_t layer_no;
    int32_t state;
    int32_t canvas_w, canvas_h;
    int32_t phys_w, phys_h;
    int32_t scale_mode;
    int32_t dpi;
    int32_t backend;
    int32_t topmost;
    int32_t border;
    int32_t drag;              // 背景左键拖动窗口
    int32_t passthrough;
    int32_t window_alpha;      // 0..255
    int32_t visible;
    int32_t focused;
    int32_t dirty;
    // IME：组合串/提交串（UTF-8）；组合串由绘制层读取，提交串由事件层消费。
    char ime_text[3073];        // 1024 个 UTF-16 码元转换为 UTF-8 的上限
    char** ime_queue;          // 仅有提交时分配，按事件槽保存，不影响 32 字节事件 ABI
    char* ime_polled;
    int32_t ime_active;
    int32_t ime_cursor;
    uint16_t pending_surrogate;
    uint32_t* pixels;          // straight 0xAARRGGBB, 左下原点
    struct A3Visual* visuals;  // 按需分配，窗口之间不共享离屏层
    int visual_n;
    uint32_t* glass_scratch;
    size_t glass_capacity;
    int glass_device;
    int captured_button;
    char title[128];
    char path[A3_MAX_PATH];
    A3Clip clips[A3_MAX_CLIP];
    int32_t clip_n;
    // D4 路径裁剪：每层一张"覆盖率掩码"（canvas 大小，行序与设备一致），NULL = 未启用
    unsigned char* pclip[A3_MAX_PATHCLIP];
    int32_t pclip_n;
    // D5 合成模式：0=src-over 1=相加 2=相乘 3=滤色 4=差值
    int32_t blend_mode;
    // 事件环形队列（G3 输入）
    uint8_t ev[A3_EVENT_SLOTS * 32];
    int32_t ev_head, ev_tail;
    // 平台句柄（G3 填）
    void* hwnd;
    void* hdc;
    void* glrc;
    void* gltex;
    int32_t gl_ready;
    int32_t gl_w, gl_h;
    int32_t gl_fail;
    int32_t fallback_backend;
    int32_t gdi_ready;
    void* ulw_dc;
    void* ulw_bmp;
    void* ulw_old;
    void* ulw_bits;
    int32_t ulw_w, ulw_h;
    void* composition;
    int32_t canvas_driver;
    uint32_t uploaded_pixels;
    int32_t use_comp, fullscreen, saved_border;
    int32_t saved_x, saved_y, saved_w, saved_h;
    int32_t saved_style;
    int32_t pos_x, pos_y;
    int32_t client_w, client_h;
    int32_t child_clip;
    int32_t owner_id;
    int32_t modal;
} A3Window;

typedef struct A3LayerCfg {
    int32_t has_layer;
    int32_t layer_no;
    int32_t sublayer_no;
    int64_t parent_id;
    int32_t independent;
    int32_t resolution_w, resolution_h;
    int32_t backend;
    int32_t scale_mode;
    int32_t topmost;
    int32_t border;
    int32_t drag;
    int32_t fps;
    int32_t vsync;
    int32_t child_clip;
} A3LayerCfg;

typedef struct A3Group {
    int32_t initialized;
    int32_t headless;
    int32_t strict;
    int32_t debug;
    int32_t backend_default;
    int32_t fps;
    int32_t vsync;
    int32_t limits_layers, limits_windows, limits_controls, limits_texture, limits_mem_mb;
    int64_t next_id;
    int32_t win_count;
    int32_t focused_win;
    int64_t frame_no;
    int64_t start_ms;
    int32_t class_registered;
    int32_t main_index;      // 内部层窗口组的主窗口槽（-1=无）
    int32_t quit;            // 真实窗口关闭 → 运行循环退出
    int32_t child_clip;
    void* hinstance;
    A3Window wins[A3_MAX_WINDOWS];
    A3LayerCfg pending;
    char last_error[512];
    char info_buf[768];
    char state_path[512];
    void* render_thread;
    void* render_lock;
    int32_t render_stop;
    int32_t render_ready;
} A3Group;

// 生命周期
int64_t a3_init(int64_t headless);
int64_t a3_shutdown(void);
int64_t a3_should_quit(void);
int64_t a3_render_active(void);
int64_t a3_is_init(void);
int64_t a3_limits(int64_t layers, int64_t wins, int64_t controls, int64_t texture, int64_t mem_mb);
int64_t a3_set_strict(int64_t on);
int64_t a3_set_debug(int64_t on);
int64_t a3_set_backend(int64_t backend);
int64_t a3_backend_cap(int64_t backend);
const char* a3_backend_info(void);

// 层 / 窗口
int64_t a3_layer(int64_t n);
int64_t a3_sublayer(int64_t n);
int64_t a3_independent(int64_t on);
int64_t a3_create(int64_t w, int64_t h, const char* title);
int64_t a3_create_ex(int64_t w, int64_t h, const char* title, const char* path);
int64_t a3_title(int64_t win, const char* title);
int64_t a3_pos(int64_t win, int64_t x, int64_t y);
int64_t a3_size(int64_t win, int64_t w, int64_t h);
int64_t a3_border(int64_t win, int64_t on);
int64_t a3_clip_children(int64_t on);
int64_t a3_owner(int64_t win, int64_t owner);
int64_t a3_modal(int64_t win, int64_t on);
int64_t a3_window_enabled(int64_t win);int64_t a3_drag(int64_t win, int64_t on);
int64_t a3_begin_drag(int64_t win);
int64_t a3_minimize(int64_t win);
int64_t a3_maximize(int64_t win, int64_t on);
int64_t a3_topmost(int64_t win, int64_t mode);
int64_t a3_visible(int64_t win, int64_t on);
int64_t a3_fullscreen(int64_t win, int64_t on);
int64_t a3_window_alpha(int64_t win, int64_t a);
int64_t a3_destroy(int64_t win);
int64_t a3_keep(int64_t win);
int64_t a3_hide(int64_t win);
int64_t a3_show(int64_t win, int64_t activate);
int64_t a3_find(const char* path);
int64_t a3_id(int64_t win);
int64_t a3_parent_id(int64_t win);
const char* a3_info(int64_t win);
int64_t a3_dpi(int64_t win);
int64_t a3_window_handle(int64_t win);

// 虚拟画布 / 缩放
int64_t a3_resolution(int64_t win_or_pending, int64_t w, int64_t h);
int64_t a3_scale_mode(int64_t win_or_pending, int64_t mode);
int64_t a3_canvas(int64_t win);
int64_t a3_physical(int64_t win);

// 帧 / 绘制
int64_t a3_begin(int64_t win);
int64_t a3_present(int64_t win);
int64_t a3_present_all(void);
int64_t a3_present_pixel(int64_t win, int64_t x, int64_t y);
int64_t a3_clear(int64_t win, int64_t color, int64_t alpha);
int64_t a3_fill_rect(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h, int64_t color, int64_t alpha);
int64_t a3_fill_round(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h, int64_t r, int64_t color, int64_t alpha);
int64_t a3_stroke_rect(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h, int64_t t, int64_t color, int64_t alpha);
int64_t a3_line(int64_t win, int64_t x0, int64_t y0, int64_t x1, int64_t y1, int64_t color, int64_t alpha);
int64_t a3_circle(int64_t win, int64_t cx, int64_t cy, int64_t r, int64_t color, int64_t alpha);
int64_t a3_fill_circle(int64_t win, int64_t cx, int64_t cy, int64_t r, int64_t color, int64_t alpha);
int64_t a3_polygon(int64_t win, int64_t pts_addr, int64_t n, int64_t color, int64_t alpha, int64_t fill);
// 路径几何 / 矩阵变换
// 坐标同 AUI3：左下原点、Y 向上。变换在发点时作用，之后按设备空间处理。
int64_t a3_transform_reset(void);
int64_t a3_transform_push(void);
int64_t a3_transform_pop(void);
int64_t a3_transform_matrix(int64_t a, int64_t b, int64_t c, int64_t d, int64_t x, int64_t y);
int64_t a3_gradient_stop(int64_t position, int64_t color);
int64_t a3_stroke_style(int64_t win, int64_t width, int64_t color, int64_t alpha,
                        int64_t cap, int64_t join, int64_t limit, int64_t dash, int64_t gap);
int64_t a3_path_fill_stops(int64_t win, int64_t x, int64_t y, int64_t x2, int64_t y2, int64_t alpha, int64_t radial, int64_t rule);
int64_t a3_surface(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h, int64_t r, int64_t top, int64_t bottom, int64_t alpha, int64_t stroke, int64_t width);
int64_t a3_shadow(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h, int64_t r, int64_t blur, int64_t color, int64_t alpha);
int64_t atl_a3_visual_push(int64_t win);
int64_t atl_a3_glass_device(int64_t win, int64_t mode);
int64_t atl_a3_visual_pop(int64_t win, int64_t cx2, int64_t cy2, int64_t scale, int64_t dx, int64_t dy, int64_t alpha);
int64_t atl_a3_glass(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h, int64_t r,
                     int64_t blur, int64_t bend, int64_t tint, int64_t density, int64_t light, int64_t hot_x, int64_t hot_y);
int64_t a3_transform_translate(int64_t tx, int64_t ty);
int64_t a3_transform_scale(int64_t permille);
int64_t a3_transform_rotate(int64_t deg256);
int64_t a3_path_begin(int64_t win);
int64_t a3_path_move_to(int64_t win, int64_t x, int64_t y);
int64_t a3_path_line_to(int64_t win, int64_t x, int64_t y);
int64_t a3_path_quad_to(int64_t win, int64_t cx, int64_t cy, int64_t x, int64_t y);
int64_t a3_path_cubic_to(int64_t win, int64_t c1x, int64_t c1y, int64_t c2x, int64_t c2y,
                         int64_t x, int64_t y);
int64_t a3_path_close(int64_t win);
// rule: 0 = nonzero（默认）, 1 = even-odd
int64_t a3_path_fill(int64_t win, int64_t color, int64_t alpha, int64_t rule);
// 渐变画笔：线性沿 (x0,y0)→(x1,y1)；径向以 (cx,cy) 为心、r 为半径
int64_t a3_path_fill_linear(int64_t win, int64_t c0, int64_t c1,
                            int64_t x0, int64_t y0, int64_t x1, int64_t y1, int64_t alpha);
int64_t a3_path_fill_radial(int64_t win, int64_t c0, int64_t c1,
                            int64_t cx, int64_t cy, int64_t r, int64_t alpha);
int64_t a3_clip_push(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h);
int64_t a3_clip_pop(int64_t win);
// 路径裁剪：把当前路径当作裁剪区压栈 / 弹栈（与矩形裁剪自动求交）
int64_t a3_clip_push_path(int64_t win);
int64_t a3_clip_pop_path(int64_t win);
// 合成模式：0=src-over 1=相加 2=相乘 3=滤色 4=差值（只影响绘制，不影响 clear）
int64_t a3_set_blend(int64_t win, int64_t mode);
int64_t a3_text(int64_t win, int64_t x, int64_t y, int64_t size, int64_t color, int64_t alpha, int64_t family, const char* utf8, int64_t align, int64_t wrap, int64_t maxw);
int64_t a3_clip_set(const char* utf8);
const char* a3_clip_get(void);
const char* a3_state_path(void);
int64_t a3_ctl_state_begin(void);
int64_t a3_ctl_state_put(int64_t win, const char* type, const char* name, const char* field, const char* value);
int64_t a3_ctl_state_end(void);
const char* a3_ctl_state_get(int64_t win, const char* type, const char* name, const char* field);
int64_t a3_text_measure(const char* utf8, int64_t size);
// W2 文本命中测试（O(n)）：px→码点索引；索引→x 偏移
int64_t a3_text_hit_test(const char* utf8, int64_t size, int64_t family, int64_t px);
int64_t a3_text_index_x(const char* utf8, int64_t size, int64_t family, int64_t index);
// 富文本 run（流式）：begin → text* → end；段间只推进笔位置
int64_t a3_run_begin(int64_t win, int64_t x, int64_t y, int64_t size, int64_t color, int64_t alpha, int64_t family);
// 文字能力位掩码：bit0 基本排版 bit1 回退 bit2 富文本；bit3 shaping bit4 BiDi bit5 组合符号 bit6 kern bit7 纵排（当前都 0）
int64_t a3_text_caps(void);
// UIA 桥接（AT 推送语义，C 侧通过 IRawElementProviderSimple 暴露）
int64_t a3_uia_publish(int64_t win, int64_t control_type, const char* name,
                       int64_t enabled, const char* help, const char* aid);
const char* a3_uia_probe_str(int64_t prop_id);
int64_t a3_uia_probe_int(int64_t prop_id);
int64_t a3_uia_take_invokes(void);
int64_t a3_uia_probe_invoke(void);
// UIA 子树：AT 侧按先序流式推送（带 depth），C 侧按 depth 现算父子兄弟
int64_t a3_uia_tree_begin(void);
int64_t a3_uia_tree_add(int64_t depth, int64_t type, const char* name, int64_t enabled,
                        const char* help, const char* aid,
                        int64_t x, int64_t y, int64_t w, int64_t h);
int64_t a3_uia_tree_commit(void);
int64_t a3_uia_tree_count(void);
int64_t a3_uia_nav_first_child(int64_t idx);
int64_t a3_uia_nav_next_sibling(int64_t idx);
int64_t a3_uia_nav_parent(int64_t idx);
const char* a3_uia_elem_name(int64_t idx);
int64_t a3_uia_elem_type(int64_t idx);
int64_t a3_uia_elem_rect(int64_t idx);
// 通过 COM vtable 从根做一次先序遍历，返回可达元素数（验证 GetFirstChild/NextSibling）
int64_t a3_uia_com_walk_count(void);
int64_t a3_run_text(const char* utf8, int64_t color, int64_t size, int64_t family);
int64_t a3_run_end(void);
int64_t a3_run_pen(void);
int64_t a3_font_load_file(const char* path, const char* family);
int64_t a3_font_has(const char* family);
int64_t a3_read_pixel(int64_t win, int64_t x, int64_t y);
int64_t a3_read_pixel_a(int64_t win, int64_t x, int64_t y);
int64_t a3_pixels(int64_t win, int64_t addr, int64_t max);
int64_t a3_screenshot(int64_t win, const char* path);

// 图片
int64_t a3_image_load(const char* path);
int64_t a3_image_bgra(int64_t img, int64_t w, int64_t h, int64_t addr, int64_t bytes);
int64_t a3_image_size(int64_t h);
int64_t a3_image_draw(int64_t win, int64_t img, int64_t x, int64_t y, int64_t w, int64_t h, int64_t alpha, int64_t radius);
int64_t a3_image_free(int64_t img);
int64_t a3_image_cache_clear(void);
int64_t a3_image_cache_bytes(void);
int64_t a3_image_cache_evictions(void);

// 输入 / 事件
int64_t a3_pump(void);
int64_t a3_poll(int64_t win, int64_t addr);
int64_t a3_event_count(int64_t win);
int64_t a3_event_type(int64_t win);
int64_t a3_event_key(int64_t win);
int64_t a3_event_x(int64_t win);
int64_t a3_event_y(int64_t win);
int64_t a3_event_ch(int64_t win);
int64_t a3_event_pop(int64_t win);
int64_t a3_hit_test(int64_t win, int64_t x, int64_t y);
int64_t a3_os_hit_test(int64_t win, int64_t x, int64_t y);
int64_t a3_inject_event(int64_t win, int64_t type, int64_t key, int64_t x, int64_t y, int64_t ch);
// IME：组合串/提交串；inject_ime 是自动化测试钩子（真实输入走 WM_IME_*）。
const char* a3_ime_text(int64_t win);
int64_t a3_ime_active(int64_t win);
int64_t a3_ime_cursor(int64_t win);
const char* a3_ime_result(int64_t win);
int64_t a3_ime_clear_result(int64_t win);
int64_t a3_inject_ime(int64_t win, const char* text, int64_t cursor, int64_t active, const char* commit);
int64_t a3_task_live(void);
int64_t a3_key_down(int64_t vk);
int64_t a3_mouse(void);
int64_t a3_cursor(int64_t vk);
int64_t a3_focus(int64_t win);

// 计时 / 循环
int64_t a3_now_ms(void);
int64_t a3_sleep(int64_t ms);
int64_t a3_fps(int64_t win, int64_t fps);
int64_t a3_vsync(int64_t win, int64_t on);
int64_t a3_wait_frame(int64_t win);

// 诊断
const char* a3_last_error(void);
int64_t a3_fatal(int64_t code, const char* msg);
int64_t a3_warn(int64_t code, const char* msg);
int64_t a3_log(const char* msg);
const char* a3_debug_overlay(void);

// 内部：错误/格式化/内存（selftest 也会用到）
const char* a3_err_text(int64_t code);
int64_t a3_set_error(int64_t code, const char* msg);
void* a3_alloc(size_t n);
void* a3_realloc(void* p, size_t n);
void a3_free(void* p);
void* a3_memcpy(void* d, const void* s, size_t n);
void* a3_memset(void* d, int c, size_t n);
int a3_strlen(const char* s);
int a3_strcmp(const char* a, const char* b);
int a3_strncmp(const char* a, const char* b, int n);
char* a3_strcpy(char* d, const char* s);
char* a3_strncpy(char* d, const char* s, int n);
char* a3_strcat(char* d, const char* s);
uint64_t a3_now_ms_raw(void);

#ifdef __cplusplus
}
#endif

#endif // ATL_AUI3_H
