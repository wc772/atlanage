// runtime.h - Atlanage 运行时（v0.1 临时方案，用libc封装）
#pragma once
#include <stdint.h>

// ===== 值标签 =====
typedef enum {
    ATL_NULL = 0, ATL_BOOL, ATL_INT, ATL_FLOAT,
    ATL_STRING, ATL_LIST, ATL_FUNC, ATL_INSTANCE, ATL_REF, ATL_RAW, ATL_ERROR,
    ATL_RESULT = 11,   // 结果对象: [8]=is_success [16]=value [24]=error (与 atl_rt.at 布局一致)
    ATL_TASK = 12,     // 任务对象: [8]=fn [16]=handle [24]=result (语言级并发 异步{})
    ATL_CHAN = 13      // 通道对象: 道() 有界队列 (语言级并发)
} AtlTag;

// ===== 前向声明 =====
typedef struct AtlObj AtlObj;
typedef struct AtlList AtlList;
typedef struct AtlInstance AtlInstance;

// ===== 列表（组集）=====
typedef struct DictIdx DictIdx;   // 字典哈希索引（定义在 runtime.c，普通列表为 NULL）
typedef struct {
    AtlObj** items;
    size_t  len;
    size_t  cap;
    DictIdx* dict_idx;  // 字典哈希索引（仅字典用途列表非 NULL；追加字段不影响 atl_rt.at 既有偏移）
} AtlListData;

// ===== 实例（类对象）=====
typedef struct {
    char**   field_names;
    AtlObj** field_vals;
    size_t   nfields;
    char*    cls_name;
} AtlInstanceData;

// ===== 引用（指针）=====
typedef struct {
    AtlObj** slot;  // 指向某个变量槽
} AtlRefData;

// ===== 裸内存缓冲区（内存.分配可执行 等返回）=====
typedef struct {
    void* ptr;   // 基地址
    size_t size; // 大小
} AtlRawData;

// ===== 值对象（全装箱）=====
struct AtlObj {
    AtlTag tag;
    int32_t str_writable;  // T6: 字符串对象 1=堆可写(独占可原地追加), 0=静态只读; 其他类型忽略(0)
    union {
        long long  i;       // ATL_INT, ATL_BOOL(0/1)
        double     f;       // ATL_FLOAT
        char*      s;       // ATL_STRING (UTF-8, owned)
        AtlListData* list;  // ATL_LIST
        struct { void* fn_addr; const char* name; } func; // ATL_FUNC
        AtlInstanceData* inst; // ATL_INSTANCE
        AtlRefData* ref;    // ATL_REF
        AtlRawData* raw;    // ATL_RAW
        struct { AtlObj* msg; long long line; } err; // ATL_ERROR（异常对象）
    } as;
};

// ===== 构造器 =====
AtlObj* atl_null(void);
int     atl_is_null(AtlObj* v);      // 是否为 空（null 指针或 ATL_NULL 单例，供 ?. 判断）
AtlObj* atl_bool(int b);
AtlObj* atl_int(long long v);
AtlObj* atl_float(double v);
AtlObj* atl_str(const char* s);          // 复制
AtlObj* atl_str_take(char* s);           // 转移所有权
AtlObj* atl_list_new(void);
AtlObj* atl_instance_new(const char* cls_name, size_t nfields);
AtlObj* atl_ref_new(AtlObj** slot);
AtlObj* atl_raw_new(void* ptr, size_t size);   // 裸内存缓冲区（内存.分配可执行 等）

// ===== 真值判定 =====
int atl_truthy(AtlObj* v);

// ===== 值转字符串（用于打印和拼接）=====
const char* atl_to_cstr(AtlObj* v);  // 返回临时buffer，不可跨调用
AtlObj* atl_to_str(AtlObj* v);       // 返回新的AtlObj字符串

// ===== 算术 helper（类型自动提升，字符串+任意=拼接）=====
AtlObj* atl_add(AtlObj* a, AtlObj* b);
AtlObj* atl_sub(AtlObj* a, AtlObj* b);
AtlObj* atl_mul(AtlObj* a, AtlObj* b);
AtlObj* atl_div(AtlObj* a, AtlObj* b);
AtlObj* atl_mod(AtlObj* a, AtlObj* b);
AtlObj* atl_neg(AtlObj* a);
AtlObj* atl_not(AtlObj* a);

// ===== 位运算 =====
AtlObj* atl_band(AtlObj* a, AtlObj* b);  // 按位与
AtlObj* atl_bor(AtlObj* a, AtlObj* b);   // 按位或
AtlObj* atl_bxor(AtlObj* a, AtlObj* b);  // 按位异或
AtlObj* atl_bnot(AtlObj* a);             // 按位取反
AtlObj* atl_shl(AtlObj* a, AtlObj* b);   // 左移
AtlObj* atl_shr(AtlObj* a, AtlObj* b);   // 右移

// ===== 比较 =====
AtlObj* atl_eq(AtlObj* a, AtlObj* b);
AtlObj* atl_ne(AtlObj* a, AtlObj* b);
AtlObj* atl_lt(AtlObj* a, AtlObj* b);
AtlObj* atl_gt(AtlObj* a, AtlObj* b);
AtlObj* atl_le(AtlObj* a, AtlObj* b);
AtlObj* atl_ge(AtlObj* a, AtlObj* b);

// ===== 引用 =====
AtlObj* atl_deref(AtlObj* ref);
AtlObj* atl_deref_set(AtlObj* ref, AtlObj* val);

// ===== 列表操作 =====
AtlObj* atl_list_get(AtlObj* list, AtlObj* idx);
AtlObj* atl_list_set(AtlObj* list, AtlObj* idx, AtlObj* val);
AtlObj* atl_list_add(AtlObj* list, AtlObj* elem);
AtlObj* atl_list_resize(AtlObj* list, AtlObj* n);
AtlObj* atl_list_len(AtlObj* list);

// ===== 实例操作 =====
AtlObj* atl_instance_get(AtlObj* inst, size_t field_idx);
AtlObj* atl_instance_set(AtlObj* inst, size_t field_idx, AtlObj* val);

// ===== 函数值包装 =====
AtlObj* atl_func_wrap(void* fn_addr, const char* name);

// ===== 内置函数 =====
AtlObj* atl_print(AtlObj* args_list);     // 打印(...)  args_list是AtlObj列表
AtlObj* atl_errprint(AtlObj* args_list);  // 错误打印(...)
AtlObj* atl_input(AtlObj* prompt);        // 输入(prompt)
AtlObj* atl_input_ref(AtlObj* prompt, AtlObj** slot);  // 输入(prompt, &var)：结果写回变量槽
AtlObj* atl_num(AtlObj* s);               // 数值("123")
AtlObj* atl_chr(AtlObj* n);               // 字符(65)
AtlObj* atl_codepoint(AtlObj* s);         // 码点(s) 返回字符串首字符的Unicode码点
AtlObj* atl_toint(AtlObj* s);             // 整数(s) 强制转整数
AtlObj* atl_tofloat(AtlObj* s);           // 浮点(s) 强制转浮点（T5 浮点解箱兜底）
AtlObj* atl_str_append_self(AtlObj* s, AtlObj* suffix); // T6 字符串累加器原地追加（独占）
AtlObj* atl_format(AtlObj* args_list);    // 格式化(fmt, args...)
AtlObj* atl_millis(void);                 // 毫秒时间()
AtlObj* atl_micros(void);                 // 微秒时间()
AtlObj* atl_time_str(void);               // 时间 (表达式)
AtlObj* atl_show_one(AtlObj* v);          // 显示 << 单个值（不换行）
AtlObj* atl_show_end(void);               // <<end 换行
AtlObj* atl_show_input(AtlObj* args_list, long long w, long long h);  // 显示<<...<<end 弹窗输入
AtlObj* atl_sleep_ms(long long ms);       // 等待 毫秒

// ===== 字符串方法（测试09）=====
AtlObj* atl_str_len(AtlObj* s);                  // .长度
AtlObj* atl_str_contains(AtlObj* s, AtlObj* sub);// .包含(sub)
AtlObj* atl_str_sub(AtlObj* s, AtlObj* a, AtlObj* b); // .子字符串(a,b)
AtlObj* atl_str_starts(AtlObj* s, AtlObj* sub);  // .以开始(sub)
AtlObj* atl_str_ends(AtlObj* s, AtlObj* sub);    // .以结束(sub)
AtlObj* atl_str_find_count(AtlObj* s, AtlObj* sub);  // .检索(s) 次数
AtlObj* atl_str_find_line(AtlObj* s, AtlObj* h);     // .检索(h) 行号
AtlObj* atl_str_find_pos(AtlObj* s, AtlObj* h);      // .检索(h[0]) 位置
AtlObj* atl_str_byte(AtlObj* s, AtlObj* i);           // .字节(i) 返回第i字节的整数值
AtlObj* atl_str_byte_sub(AtlObj* s, AtlObj* a, AtlObj* b); // .字节子串(start,end) 按字节偏移提取子串
AtlObj* atl_str_split_lines(AtlObj* s);                   // 分割行(s) 按换行符分割，返回 ATL_LIST
AtlObj* atl_str_from_mem(AtlObj* addr, AtlObj* len);      // 从内存地址创建字符串
void atl_mem_report(const char* tag);                     // 内存报告：输出对象分配统计到 stderr
void atl_mem_probe_add(const char* s, size_t n);          // 调试采样：记录字符串内容样本
AtlObj* atl_str_find_from(AtlObj* s, AtlObj* ch, AtlObj* from); // 检索从(s,ch,from) 从 from 起找 ch 位置
AtlObj* atl_dict_get(AtlObj* dict, AtlObj* key);  // 字典获取(dict,key) → 值或空
AtlObj* atl_dict_set(AtlObj* dict, AtlObj* key, AtlObj* val);  // 字典设置(dict,key,val)

// ===== 字符串方法扩容（介绍2.md）=====
AtlObj* atl_str_upper(AtlObj* s);                       // .大写() 转大写（ASCII）
AtlObj* atl_str_lower(AtlObj* s);                       // .小写() 转小写（ASCII）
AtlObj* atl_str_replace(AtlObj* s, AtlObj* old, AtlObj* nw); // .替换(旧,新) 替换所有子串
AtlObj* atl_str_split(AtlObj* s, AtlObj* sep);          // .分割(分隔符) → ATL_LIST
AtlObj* atl_str_trim(AtlObj* s);                        // .去除空白() 去首尾空白
AtlObj* atl_str_repeat(AtlObj* s, AtlObj* n);           // .重复(次数)
AtlObj* atl_str_equals(AtlObj* s, AtlObj* other);       // .等值(其他) 内容相等

// ===== 容器方法扩容（介绍2.md）=====
AtlObj* atl_contains(AtlObj* obj, AtlObj* elem);                   // .包含(元素) 通用（字符串/列表）
AtlObj* atl_list_delete(AtlObj* list, AtlObj* idx);     // .删除(索引)
AtlObj* atl_list_clear(AtlObj* list);                   // .清空()
AtlObj* atl_list_sort(AtlObj* list);                    // .排序() 从小到大（数字）
AtlObj* atl_list_reverse(AtlObj* list);                 // .反转()
AtlObj* atl_list_contains(AtlObj* list, AtlObj* elem);  // .包含(元素)
AtlObj* atl_list_find(AtlObj* list, AtlObj* elem);      // .查找(元素) → 索引或 -1
AtlObj* atl_dict_has_key(AtlObj* dict, AtlObj* key);    // .存在键(键)
AtlObj* atl_dict_delete_key(AtlObj* dict, AtlObj* key); // .删除键(键)
AtlObj* atl_dict_keys(AtlObj* dict);                    // .键列表() → ATL_LIST
AtlObj* atl_dict_values(AtlObj* dict);                  // .值列表() → ATL_LIST

// ===== 函数式方法（介绍2.md）=====
AtlObj* atl_list_map(AtlObj* list, AtlObj* fn);     // .映射(函数(项){...}) → 新列表
AtlObj* atl_list_filter(AtlObj* list, AtlObj* fn);  // .过滤(函数(项){...}) → 新列表
AtlObj* atl_list_reduce(AtlObj* list, AtlObj* init, AtlObj* fn); // .归并(初始, 函数(累加,项){...})

// ===== 异常处理（介绍2.md：抛出/尝试/捕获/最终）=====
// ExcFrame 由 codegen 在函数栈帧内内联保存（不用 __builtin_setjmp：
// 它要求 setjmp 与 longjmp 在同一函数，跨函数恢复帧会错乱）：
//   [0]=rsp  [8]=返回点rip  [16]=rbp  [24]=prev
typedef struct ExcFrame {
    void* rsp;              // 保存的栈指针
    void* rip;              // 返回点（try 语句内）
    void* rbp;              // 保存的帧指针（跨函数抛出后必须恢复）
    struct ExcFrame* prev;  // 异常帧链
} ExcFrame;
extern ExcFrame* atl_exc_top;      // 异常帧链顶（codegen 内联 push，atl_exc_pop 弹出）
extern AtlObj*   atl_exc_value_obj; // 当前异常对象（ATL_ERROR）
AtlObj*  atl_exc_value(void);        // 当前异常对象（ATL_ERROR：.信息/.行号）
void     atl_exc_pop(void);          // 正常退出 try：弹出异常帧
void     atl_throw(AtlObj* val, long long line);   // 抛出（asm 实现：恢复帧并跳转）
void     atl_rethrow(void);          // 重抛当前异常（尝试{...}最终{...} 无捕获时用）
AtlObj*  atl_throw_prepare(AtlObj* val, long long line); // 构造错误对象（asm atl_throw 调用）
void     atl_uncaught_exit(AtlObj* err);  // 无捕获：打印错误并退出（不返回）

// ===== 字符串构建器（测试20）=====
AtlObj* atl_sb_clear(void);
AtlObj* atl_sb_append(AtlObj* s);
AtlObj* atl_sb_build(void);

// ===== 文件操作（测试10）=====
AtlObj* atl_file_create(AtlObj* path);    // 文件.创建(path) 句柄（可写）
AtlObj* atl_file_open(AtlObj* path);      // 打开文件(path) 句柄
AtlObj* atl_file_close(AtlObj* handle);
AtlObj* atl_file_write(AtlObj* handle, AtlObj* text);
AtlObj* atl_file_read(AtlObj* path);      // 读取文件内容
AtlObj* atl_file_read_lines(AtlObj* path, AtlObj* start, AtlObj* end);  // 读取文件指定行范围
AtlObj* atl_bin_write(AtlObj* path, AtlObj* offset, AtlObj* bytes);
AtlObj* atl_bin_read(AtlObj* path, AtlObj* offset, AtlObj* n);
AtlObj* atl_write_bytes(AtlObj* handle, AtlObj* addr, AtlObj* len);  // 原始二进制写
AtlObj* atl_read_bytes(AtlObj* handle, AtlObj* addr, AtlObj* len);   // 原始二进制读
AtlObj* atl_file_size(AtlObj* handle);                                // 文件大小
AtlObj* atl_dir_list(AtlObj* path);                  // 文件.遍历目录(path) -> ArrayList<文件名>
AtlObj* atl_file_delete(AtlObj* path);               // 文件.删除(path) -> 真/假
AtlObj* atl_dir_delete(AtlObj* path);                // 文件.删除目录(path) 递归 -> 真/假
AtlObj* atl_file_load_mem(AtlObj* path);             // 文件.读入内存(path) -> 地址(0=失败)
AtlObj* atl_file_save_mem(AtlObj* path, AtlObj* offset, AtlObj* addr, AtlObj* len); // 文件.写入内存 -> 真/假

// ===== 内存操作（测试13）=====
AtlObj* atl_mem_alloc(AtlObj* n);
AtlObj* atl_mem_free(AtlObj* p);
AtlObj* atl_mem_realloc(AtlObj* p, AtlObj* n);
AtlObj* atl_mem_alloc_exec(AtlObj* n);
AtlObj* atl_mem_set_exec(AtlObj* p, AtlObj* n);
AtlObj* atl_mem_readbyte(AtlObj* p, AtlObj* off);          // 内存.读字节(地址, 偏移) -> 字节值
AtlObj* atl_mem_writebyte(AtlObj* p, AtlObj* off, AtlObj* v); // 内存.写字节(地址, 偏移, 值)
AtlObj* atl_mem_exec(AtlObj* p);                           // 内存.执行(地址) -> 调用可执行内存中的函数

// ===== 网络 =====
AtlObj* atl_net_get(AtlObj* url);
AtlObj* atl_net_post(AtlObj* url, AtlObj* data);
AtlObj* atl_net_resolve(AtlObj* host);
AtlObj* atl_net_ping(AtlObj* host);
AtlObj* atl_net_alive(AtlObj* host);
AtlObj* atl_net_get_file(AtlObj* url, AtlObj* path);  // 网络.获取文件(url, 本地路径) 流式落盘 -> 真/假

// ===== 进程/同步/原子 =====
void atl_func_register(const char* name, void* addr);  // 注册顶层函数（codegen 在启动时调用）
AtlObj* atl_proc_create(AtlObj* fn, AtlObj* args_list);
AtlObj* atl_proc_wait(AtlObj* t);
AtlObj* atl_proc_join(AtlObj* t);
AtlObj* atl_sync_lock_create(void);
AtlObj* atl_sync_lock(AtlObj* m);
AtlObj* atl_sync_unlock(AtlObj* m);
AtlObj* atl_atomic_inc(AtlObj* p);
AtlObj* atl_atomic_dec(AtlObj* p);
AtlObj* atl_thread_id(void);

// ===== 系统 =====
AtlObj* atl_sys_exec(AtlObj* cmd);
AtlObj* atl_chdir(AtlObj* path);
AtlObj* atl_getcwd(void);
AtlObj* atl_mkdir(AtlObj* path);
AtlObj* atl_sys_getfn(AtlObj* dll, AtlObj* name);
AtlObj* atl_sys_call(AtlObj* fn, AtlObj* a1, AtlObj* a2, AtlObj* a3,
                    AtlObj* a4, AtlObj* a5, AtlObj* a6);

// ===== JSON/正则 =====
AtlObj* atl_json_parse(AtlObj* s);
AtlObj* atl_json_serialize(AtlObj* v);
AtlObj* atl_regex_match(AtlObj* s, AtlObj* pat);

// ===== 实例销毁 =====
AtlObj* atl_instance_destroy(AtlObj* inst);

// ===== 列表键值添加 =====
AtlObj* atl_list_add_kv(AtlObj* list, AtlObj* key, AtlObj* val);

// ===== 二进制写入指定位宽 =====
AtlObj* atl_bin_write_width(AtlObj* path, AtlObj* offset, AtlObj* data, AtlObj* width);

// ===== games 帧循环 / 键盘监听 =====
AtlObj* atl_games_tick(void);
AtlObj* atl_key_pressed(AtlObj* key);

// ===== 数学模块（测试15 引用.数学.*）=====
AtlObj* atl_math_add(AtlObj* a, AtlObj* b);
AtlObj* atl_math_sub(AtlObj* a, AtlObj* b);
AtlObj* atl_math_mul(AtlObj* a, AtlObj* b);
AtlObj* atl_math_div(AtlObj* a, AtlObj* b);
AtlObj* atl_math_abs(AtlObj* a);
AtlObj* atl_math_floor(AtlObj* a);
AtlObj* atl_math_mod(AtlObj* a, AtlObj* b);
AtlObj* atl_math_avg(AtlObj* args_list);
AtlObj* atl_math_max(AtlObj* args_list);
AtlObj* atl_math_min(AtlObj* args_list);

// ===== 监听/games（stub，测试17）=====
AtlObj* atl_listen(AtlObj* cond, AtlObj* body);
AtlObj* atl_games_run(AtlObj* body);

// ===== 图形模块（AUI / Layer 1）=====
// 窗口 ID 约定: 1000~1007 对应内部槽位 0~7;0 表示失败
// 命名遵循 介绍.md 的多级点分 API:图形.窗口.* / 图形.绘制.* / 图像.*
AtlObj* atl_gfx_win_create(AtlObj* fb_w, AtlObj* fb_h, AtlObj* title);
AtlObj* atl_gfx_win_close(AtlObj* id);
AtlObj* atl_gfx_win_title(AtlObj* id, AtlObj* title);
AtlObj* atl_gfx_win_size(AtlObj* id, AtlObj* w, AtlObj* h);   // w/h=0 查询,返回 (w<<16)|h
AtlObj* atl_gfx_win_fullscreen(AtlObj* id, AtlObj* flag);   // flag=1 进入,0 退出
AtlObj* atl_gfx_win_query(AtlObj* id);                        // 返回 1=存在,0=已关闭
AtlObj* atl_gfx_present(AtlObj* id);
AtlObj* atl_gfx_poll(AtlObj* id, AtlObj* buf, AtlObj* block);
AtlObj* atl_gfx_fb_pixels(AtlObj* id);   // 返回帧缓冲像素地址(整数)
AtlObj* atl_gfx_fb_size(AtlObj* id);     // 高16=宽 低16=高
AtlObj* atl_gfx_clear(AtlObj* id, AtlObj* color);   // color=0xBBGGRRFF
AtlObj* atl_gfx_draw_rect(AtlObj* id, AtlObj* cx, AtlObj* cy, AtlObj* rw, AtlObj* rh, AtlObj* color, AtlObj* filled);
AtlObj* atl_gfx_draw_pixel(AtlObj* id, AtlObj* x, AtlObj* y, AtlObj* size, AtlObj* color, AtlObj* filled);
AtlObj* atl_gfx_draw_line(AtlObj* id, AtlObj* x1, AtlObj* y1, AtlObj* x2, AtlObj* y2, AtlObj* color, AtlObj* filled);
AtlObj* atl_gfx_draw_circle(AtlObj* id, AtlObj* cx, AtlObj* cy, AtlObj* r, AtlObj* color, AtlObj* filled);
AtlObj* atl_gfx_draw_triangle(AtlObj* id, AtlObj* x1, AtlObj* y1, AtlObj* x2, AtlObj* y2, AtlObj* x3, AtlObj* y3, AtlObj* color, AtlObj* filled);
// 文本/BMP/双缓冲
AtlObj* atl_gfx_draw_text(AtlObj* id, AtlObj* x, AtlObj* y, AtlObj* text, AtlObj* size, AtlObj* color);
AtlObj* atl_gfx_text_size(AtlObj* id, AtlObj* text, AtlObj* size, AtlObj* w_addr, AtlObj* h_addr);
AtlObj* atl_gfx_load_bmp(AtlObj* path, AtlObj* out_w_addr, AtlObj* out_h_addr);
AtlObj* atl_gfx_draw_bmp(AtlObj* id, AtlObj* dx, AtlObj* dy, AtlObj* pixels, AtlObj* w, AtlObj* h);
AtlObj* atl_gfx_begin_frame(AtlObj* id);
AtlObj* atl_gfx_end_frame(AtlObj* id);
AtlObj* atl_gfx_set_current(AtlObj* id);   // 设置当前窗口上下文,返回上一个 id
AtlObj* atl_gfx_button_reg(AtlObj* id, AtlObj* x, AtlObj* y, AtlObj* w, AtlObj* h, AtlObj* color, AtlObj* text);
AtlObj* atl_gfx_button_set_text(AtlObj* id, AtlObj* text);
AtlObj* atl_gfx_button_set_handler(AtlObj* id, void* fn);  // 注册点击处理器 thunk 地址
AtlObj* atl_gfx_button_render(AtlObj* id);   // 渲染所有按钮到帧缓冲
AtlObj* atl_gfx_button_handle(AtlObj* id);   // 检测点击并派发处理器，返回 1=已派发
AtlObj* atl_gfx_button_check(AtlObj* id);  // 检查按钮点击,返回被点击按钮 id 或 -1
extern int atl_last_btn_id;  // 最近被点击的按钮 ID (-1=无)

// ===== 兜底方法分派（运行时按 tag 和方法名查表）=====
// name 参数是裸 C 字符串地址（codegen 用 lea 传 __atl_str_N 数据地址，非 AtlObj*）
AtlObj* atl_method_call(AtlObj* obj, const char* name, AtlObj* args_list);
AtlObj* atl_module_import(AtlObj* path);  // 声明性模块导入，运行期 no-op
void atl_class_register(const char* cls, const char* parent);       // 注册类与父类（启动时）
void atl_method_register(const char* cls, const char* name, void* fn);  // 注册类方法（启动时）
void atl_class_fields_register(const char* cls, const char** names, int nfields);  // 注册字段名表
AtlObj* atl_field_get(AtlObj* obj, const char* name);               // 动态字段读
AtlObj* atl_field_set(AtlObj* obj, const char* name, AtlObj* val);  // 动态字段写

// ===== 命令行参数（测试21）=====
extern int    g_argc;
extern char** g_argv;

// ===== 入口（codegen提供）=====
extern void __atl_main(void);

// ===== runtime初始化 =====
void atl_runtime_init(const char* cmdline);
