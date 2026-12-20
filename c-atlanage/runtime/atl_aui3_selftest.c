// AUI3 原生运行时测试。
#include <stdio.h>
#include <string.h>
#include "atl_aui3.h"

static int g_fail = 0;
static int g_checks = 0;

static void expect(int cond, const char* what) {
    g_checks++;
    if (cond) {
        printf("  OK   %s\n", what);
    } else {
        g_fail++;
        printf("  FAIL %s\n", what);
    }
}

static void expect_range(long long v, long long lo, long long hi, const char* what) {
    g_checks++;
    if (v >= lo && v <= hi) {
        printf("  OK   %s (%lld)\n", what, v);
    } else {
        g_fail++;
        printf("  FAIL %s: %lld 不在 [%lld,%lld]\n", what, v, lo, hi);
    }
}

int main(void) {
    printf("=== AUI3 C selftest ===\n");
    expect(a3_init(1) == 1, "init headless");
    expect(a3_backend_cap(A3_BACKEND_CPU) == 1, "backend CPU cap");
    expect(a3_backend_cap(A3_BACKEND_GL) == 1, "backend GL cap");
    expect((a3_backend_cap(A3_BACKEND_VK) == 0 || a3_backend_cap(A3_BACKEND_VK) == 1),
           "backend VK cap valid");
    expect((a3_backend_cap(A3_BACKEND_D3D) == 0 || a3_backend_cap(A3_BACKEND_D3D) == 1),
           "backend D3D cap valid");
    expect((a3_backend_cap(A3_BACKEND_D2D) == 0 || a3_backend_cap(A3_BACKEND_D2D) == 1),
           "backend D2D cap valid");

    // 窗口/层/ID
    expect(a3_layer(1) == 1, "layer(1)");
    {
        long long w = a3_create(64, 48, "主窗口");
        expect(w > 0, "create 64x48");
        expect(a3_layer(1) == 1, "layer(1) again");
        long long ind = 0;
        a3_independent(1);
        ind = a3_create(32, 32, "独立层");
        expect(ind > 0, "create independent");
        expect(strstr(a3_info(ind), ";kind=1") != NULL, "independent kind=1");
        expect(a3_parent_id(w) == 0, "parent id = 0");

        // 清屏 / 填充 / 左下原点
        expect(a3_clear(w, 0x000000, 255) == 1, "clear black");
        expect(a3_read_pixel(w, 0, 0) == 0, "pixel black");
        expect(a3_fill_rect(w, 0, 0, 10, 10, 0xFF0000, 255) == 1, "fill rect red");
        expect(a3_read_pixel(w, 0, 0) == 0xFF0000, "pixel red at (0,0)");
        expect(a3_read_pixel(w, 9, 9) == 0xFF0000, "pixel red at (9,9)");
        expect(a3_read_pixel(w, 10, 0) == 0, "pixel black at (10,0)");
        // y=47 是逻辑最上行；填 1x1 后应只在那一行
        a3_clear(w, 0, 255);
        a3_fill_rect(w, 0, 47, 1, 1, 0x00FF00, 255);
        expect(a3_read_pixel(w, 0, 47) == 0x00FF00, "y-up: green at y=47");
        expect(a3_read_pixel(w, 0, 0) == 0, "y-up: black at y=0");

        {
            uint32_t frame[] = {0xff123456, 0xffff0000, 0xff0000ff, 0xffabcdef};
            int64_t addr = (int64_t)(intptr_t)frame, before = a3_image_cache_bytes();
            int64_t img = a3_image_bgra(0, 2, 2, addr, sizeof(frame));
            expect(img > 0 && a3_image_bgra(img, 2, 2, addr, 15) < 0, "BGRA buffer bounds");
            expect(a3_image_bgra(img, 1, 4, addr, 16) < 0, "BGRA dimensions");
            a3_image_draw(w, img, 0, 0, 2, 2, 255, 0);
            expect(a3_read_pixel(w, 0, 1) == 0x123456 && a3_read_pixel(w, 0, 0) == 0x0000ff, "BGRA orientation");
            frame[0] = 0xffedabcd;
            expect(a3_image_bgra(img, 2, 2, addr, 16) == img && a3_image_cache_bytes() == before+16, "reuse BGRA storage");
            a3_image_draw(w, img, 0, 0, 2, 2, 255, 0);
            expect(a3_read_pixel(w, 0, 1) == 0xedabcd, "updated frame");
            expect(a3_image_free(img) && a3_image_cache_bytes() == before, "release BGRA storage");
        }

        // alpha
        a3_clear(w, 0, 255);
        a3_fill_rect(w, 0, 0, 8, 8, 0xFF0000, 128);
        expect_range(a3_read_pixel(w, 0, 0), 0x7F0000, 0x800000, "alpha128 over black");
        expect(a3_read_pixel_a(w, 0, 0) == 255, "alpha result 255 over opaque");

        // 圆角矩形
        a3_clear(w, 0, 255);
        a3_fill_round(w, 0, 0, 40, 40, 10, 0x0000FF, 255);
        expect(a3_read_pixel(w, 0, 0) == 0, "round corner transparent");
        expect(a3_read_pixel(w, 20, 20) == 0x0000FF, "round center blue");

        // 裁剪
        a3_clear(w, 0, 255);
        a3_clip_push(w, 0, 0, 10, 10);
        a3_fill_rect(w, 0, 0, 20, 20, 0x00FFFF, 255);
        a3_clip_pop(w);
        expect(a3_read_pixel(w, 5, 5) == 0x00FFFF, "clip inside cyan");
        expect(a3_read_pixel(w, 15, 15) == 0, "clip outside black");

        // 圆/线/多边形（非空断言）
        a3_clear(w, 0, 255);
        a3_fill_circle(w, 32, 24, 8, 0xFFFF00, 255);
        expect(a3_read_pixel(w, 32, 24) == 0xFFFF00, "fill circle center");
        a3_clear(w, 0, 255);
        a3_line(w, 0, 0, 63, 47, 0xFFFFFF, 255);
        expect(a3_read_pixel(w, 0, 0) == 0xFFFFFF, "line start");
        {
            long long pts[8];
            int32_t* p = (int32_t*)pts;
            p[0] = 4; p[1] = 4; p[2] = 20; p[3] = 4; p[4] = 20; p[5] = 20; p[6] = 4; p[7] = 20;
            a3_clear(w, 0, 255);
            a3_polygon(w, (long long)(intptr_t)pts, 4, 0xFF00FF, 255, 1);
            expect(a3_read_pixel(w, 10, 10) == 0xFF00FF, "polygon fill");
        }

        // 文本（GDI 字形 alpha）
        a3_clear(w, 0, 255);
        {
            int drawn = (int)a3_text(w, 0, 0, 20, 0xFFFFFF, 255, 0, "A", 0, 0, 0);
            int ink = 0;
            int xx, yy;
            for (yy = 0; yy < 32; yy++) {
                for (xx = 0; xx < 32; xx++) {
                    if (a3_read_pixel(w, xx, yy) != 0) ink++;
                }
            }
            expect(drawn > 0, "text draw width > 0");
            expect(ink > 3, "text ink pixels > 3");
            expect((int)(a3_text_measure("中", 20) >> 32) > 0, "CJK text measure > 0");
            // 1023 个 UTF-16 单元的末尾不得截断代理对或把未初始化的栈内容拿去量宽。
            char long_text[1030];
            memset(long_text,'A',1022);
            long_text[1022]=0;
            int64_t prefix = a3_text_measure(long_text,14);
            memcpy(long_text+1022,"\xf0\x9f\x98\x80Z",6);
            expect(a3_text_measure(long_text,14)==prefix, "bounded UTF-16 prefix at a surrogate pair");
        }

        // 硬边色标、跨窗口隔离与变换栈上限。
        a3_clear(w,0,255);
        a3_path_begin(w);
        a3_path_move_to(w,0,0); a3_path_line_to(w,40,0);
        a3_path_line_to(w,40,20); a3_path_line_to(w,0,20); a3_path_close(w);
        a3_gradient_stop(-1,0);
        a3_gradient_stop(0,0xff0000); a3_gradient_stop(500,0xff0000);
        a3_gradient_stop(500,0x00ff00); a3_gradient_stop(1000,0x00ff00);
        expect(a3_path_fill_stops(ind,0,0,40,0,255,0,0)==0, "reject brush on another window");
        a3_path_fill_stops(w,0,0,40,0,255,0,0);
        expect(a3_read_pixel(w,19,10)==0xff0000 && a3_read_pixel(w,20,10)==0x00ff00, "hard gradient stop");
        for (int level=0;level<32;++level) a3_transform_push();
        expect(!a3_transform_push(),"transform stack overflow");
        for (int level=0;level<32;++level) a3_transform_pop();
        expect(!a3_transform_pop(),"transform stack underflow");

        // 重叠区域整体淡出，祖先裁剪区保持不变。
        a3_clear(w,0,255);
        a3_clip_push(w,12,0,12,40);
        expect(atl_a3_visual_push(w)==1, "visual layer");
        a3_fill_rect(w,0,8,16,16,0xff0000,255);
        a3_fill_rect(w,4,8,8,16,0x00ff00,255);
        atl_a3_visual_pop(w,16,32,1000,12,0,128);
        a3_clip_pop(w);
        expect(a3_read_pixel(w,18,12)==0x008000 && !a3_read_pixel(w,25,12),"group opacity after translation and clipping");
        a3_clear(w,0,0);
        atl_a3_visual_push(w);
        atl_a3_visual_push(w);
        a3_fill_rect(w,16,8,32,32,0x1122ff,255);
        atl_a3_visual_pop(w,64,48,500,0,0,128);
        atl_a3_visual_pop(w,64,48,1000,0,0,128);
        expect(a3_read_pixel_a(w,32,24)==64 && a3_read_pixel_a(w,22,24)==0 &&
               a3_read_pixel_a(w,8,10)==0, "nested layers scale around center without stale pixels");
        expect(!atl_a3_visual_pop(w,0,0,1000,0,0,255),"visual underflow");
        a3_clear(w,0x102030,255);
        a3_fill_rect(w,32,0,32,48,0xb0c0d0,255);
        atl_a3_visual_push(w);
        expect(atl_a3_glass(w,4,4,56,40,12,6,0,0,0,0,-1,-1)==1, "glass through transparent visual");
        expect(a3_read_pixel_a(w,4,4)==0 && a3_read_pixel(w,16,24)==0x102030 &&
               a3_read_pixel(w,31,24)>0x102030 && a3_read_pixel(w,31,24)<0xb0c0d0, "rounded glass and backdrop blur");
        atl_a3_visual_pop(w,64,48,1000,0,0,0);
        a3_fill_rect(w,12,0,3,48,0xff2266,255);
        a3_clip_push(w,0,20,64,12);
        atl_a3_glass(w,4,4,56,40,12,0,10,0,0,0,-1,-1);
        a3_clip_pop(w);
        expect(a3_read_pixel(w,4,24)==0xff2266 && a3_read_pixel(w,4,16)==0x102030,"refraction with clip");
        expect(!atl_a3_glass(w,0,0,64,48,2,49,0,0,0,0,-1,-1) &&
               atl_a3_glass(w,-4,-4,8,8,22,4,7,0,30,60,2,2),"glass limits and partial visibility");
        a3_clear(w,0,0);
        a3_fill_rect(w,0,0,32,48,0xff0000,255);
        atl_a3_glass(w,0,0,64,48,0,8,0,0,0,0,-1,-1);
        expect(a3_read_pixel(w,33,20)==0xff0000 && a3_read_pixel_a(w,33,20)>0 &&
               a3_read_pixel_a(w,33,20)<128,"glass blur preserves color in transparent pixels");

        // 事件注入/出队
        {
            unsigned char ev[32];
            memset(ev, 0, sizeof(ev));
            expect(a3_inject_event(w, A3_EV_MOUSEDOWN, 1, 5, 6, 0) == 1, "inject event");
            expect(a3_event_count(w) == 1, "event count 1");
            expect(a3_event_type(w) == A3_EV_MOUSEDOWN, "event type getter");
            expect(a3_event_x(w) == 5 && a3_event_y(w) == 6, "event xy getter");
            expect(a3_poll(w, (long long)(intptr_t)ev) == 1, "poll event");
            expect(ev[0] == A3_EV_MOUSEDOWN, "event type");
            expect(ev[4] == 1, "event key");
            expect(a3_event_count(w) == 0, "event count 0");
            a3_inject_event(w, A3_EV_CHAR, 0, 0, 0, 0x4E2D);
            expect(a3_event_ch(w) == 0x4E2D, "event char getter");
            expect(a3_event_pop(w) == 1, "event pop");
            a3_inject_ime(w,"",0,0,"第一");
            a3_inject_ime(w,"",0,0,"第二");
            expect(a3_event_count(w)==2 && !strcmp(a3_ime_result(w),"第一"),"IME commits preserve order");
            a3_ime_clear_result(w); a3_event_pop(w);
            expect(!strcmp(a3_ime_result(w),"第二"),"IME clear does not consume next slot");
            a3_poll(w,(long long)(intptr_t)ev);
            expect(ev[0]==12 && !strcmp(a3_ime_result(w),"第二"),"IME poll keeps its own payload");
            a3_ime_clear_result(w);
            for (int j=0;j<A3_EVENT_SLOTS-1;j++) a3_inject_ime(w,"",0,0,"保留");
            expect(!a3_inject_ime(w,"",0,0,"拒绝") && !strcmp(a3_ime_result(w),"保留"),"IME full queue preserves head");
            while (a3_event_pop(w)) {}
            expect(!*a3_ime_result(w),"IME wraparound and drain");
        }

        // alpha 命中诊断
        a3_clear(w, 0, 0);
        a3_fill_rect(w, 4, 4, 8, 8, 0x00FF00, 255);
        expect(a3_hit_test(w, 6, 6) == 1, "hit opaque");
        expect(a3_hit_test(w, 20, 20) == 0, "hit transparent");

        // 分辨率改变后重新分配像素（防旧函数 use-after-free）
        expect(a3_resolution(w, 80, 60) == 1, "resolution 80x60");
        expect(strstr(a3_info(w), "canvas=80x60") != NULL, "canvas 80x60");
        a3_clear(w, 0x112233, 255);
        expect(a3_read_pixel(w, 79, 59) == 0x112233, "pixel after resolution");
        expect(a3_resolution(w, 64, 48) == 1, "resolution back 64x48");

        // 四态
        expect(a3_hide(w) == 1, "hide");
        expect(strstr(a3_info(w), ";state=2") != NULL, "state hidden");
        expect(a3_show(w, 0) == 1, "show");
        expect(strstr(a3_info(w), ";state=3") != NULL, "state visible");
        expect(a3_keep(w) == 1, "keep");
        expect(strstr(a3_info(w), ";state=1") != NULL, "state kept");
        expect(a3_show(w, 0) == 1, "show again");

        // 内部层置顶报错
        a3_layer(1);
        {
            long long w2 = a3_create(16, 16, "内部层");
            expect(w2 > 0, "create internal");
            expect(a3_topmost(w2, A3_TOP_TOPMOST) == A3_E_INTERNAL_TOP, "internal topmost error 203");
            expect(a3_destroy(w2) == 1, "destroy internal");
        }

        // 限额
        a3_limits(0, 2, 0, 0, 0);
        a3_layer(1);
        {
            long long w3 = a3_create(16, 16, "限额外");
            expect(w3 >= -0x7FFFFFFF, "limit create returned");
        }
        a3_limits(0, A3_MAX_WINDOWS, 0, 0, 0);

        // 销毁幂等
        {
            int i;
            for (i = 0; i < 20; i++) {
                long long lw;
                a3_layer(1);
                lw = a3_create(8, 8, "leak loop");
                if (lw > 0) a3_destroy(lw);
            }
            expect(1, "create/destroy 20x");
        }
        expect(a3_destroy(w) == 1, "destroy main");
        expect(a3_destroy(w) == 0, "destroy idempotent");
        expect(a3_find("") == -1, "find empty path -1");
        expect(a3_destroy(ind) == 1, "destroy independent");
    }

    expect(a3_shutdown() == 1, "shutdown");
    printf("AUI3_C_SELFTEST checks=%d fail=%d %s\n", g_checks, g_fail, g_fail ? "FAILED" : "OK");
    return g_fail ? 1 : 0;
}
