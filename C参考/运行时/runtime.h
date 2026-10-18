#pragma once
#include <stdint.h>

typedef enum {
    ATL_NULL = 0, ATL_BOOL, ATL_INT, ATL_FLOAT,
    ATL_STRING, ATL_LIST, ATL_FUNC, ATL_INSTANCE, ATL_REF, ATL_RAW, ATL_ERROR,
    ATL_RESULT = 11,
    ATL_TASK = 12,
    ATL_CHAN = 13
} AtlTag;

typedef struct AtlObj AtlObj;
typedef struct AtlList AtlList;
typedef struct AtlInstance AtlInstance;

typedef struct DictIdx DictIdx;
typedef struct {
    AtlObj** items;
    size_t  len;
    size_t  cap;
    DictIdx* dict_idx;
} AtlListData;

typedef struct {
    char**   field_names;
    AtlObj** field_vals;
    size_t   nfields;
    char*    cls_name;
} AtlInstanceData;

typedef struct {
    AtlObj** slot;
} AtlRefData;

typedef struct {
    void* ptr;
    size_t size;
} AtlRawData;

struct AtlObj {
    AtlTag tag;
    int32_t str_writable;
    union {
        long long  i;
        double     f;
        char*      s;
        AtlListData* list;
        struct { void* fn_addr; const char* name; } func;
        AtlInstanceData* inst;
        AtlRefData* ref;
        AtlRawData* raw;
        struct { AtlObj* msg; long long line; } err;
    } as;
};

AtlObj* atl_null(void);
int     atl_is_null(AtlObj* v);
AtlObj* atl_bool(int b);
AtlObj* atl_int(long long v);
AtlObj* atl_float(double v);
AtlObj* atl_str(const char* s);
AtlObj* atl_str_take(char* s);
AtlObj* atl_list_new(void);
AtlObj* atl_instance_new(const char* cls_name, size_t nfields);
AtlObj* atl_ref_new(AtlObj** slot);
AtlObj* atl_raw_new(void* ptr, size_t size);

int atl_truthy(AtlObj* v);

const char* atl_to_cstr(AtlObj* v);
AtlObj* atl_to_str(AtlObj* v);

AtlObj* atl_add(AtlObj* a, AtlObj* b);
AtlObj* atl_sub(AtlObj* a, AtlObj* b);
AtlObj* atl_mul(AtlObj* a, AtlObj* b);
AtlObj* atl_div(AtlObj* a, AtlObj* b);
AtlObj* atl_mod(AtlObj* a, AtlObj* b);
AtlObj* atl_neg(AtlObj* a);
AtlObj* atl_not(AtlObj* a);

AtlObj* atl_band(AtlObj* a, AtlObj* b);
AtlObj* atl_bor(AtlObj* a, AtlObj* b);
AtlObj* atl_bxor(AtlObj* a, AtlObj* b);
AtlObj* atl_bnot(AtlObj* a);
AtlObj* atl_shl(AtlObj* a, AtlObj* b);
AtlObj* atl_shr(AtlObj* a, AtlObj* b);

AtlObj* atl_eq(AtlObj* a, AtlObj* b);
AtlObj* atl_ne(AtlObj* a, AtlObj* b);
AtlObj* atl_lt(AtlObj* a, AtlObj* b);
AtlObj* atl_gt(AtlObj* a, AtlObj* b);
AtlObj* atl_le(AtlObj* a, AtlObj* b);
AtlObj* atl_ge(AtlObj* a, AtlObj* b);

AtlObj* atl_deref(AtlObj* ref);
AtlObj* atl_deref_set(AtlObj* ref, AtlObj* val);

AtlObj* atl_list_get(AtlObj* list, AtlObj* idx);
AtlObj* atl_list_set(AtlObj* list, AtlObj* idx, AtlObj* val);
AtlObj* atl_list_add(AtlObj* list, AtlObj* elem);
AtlObj* atl_list_resize(AtlObj* list, AtlObj* n);
AtlObj* atl_list_len(AtlObj* list);

AtlObj* atl_instance_get(AtlObj* inst, size_t field_idx);
AtlObj* atl_instance_set(AtlObj* inst, size_t field_idx, AtlObj* val);

AtlObj* atl_func_wrap(void* fn_addr, const char* name);

AtlObj* atl_print(AtlObj* args_list);
AtlObj* atl_errprint(AtlObj* args_list);
AtlObj* atl_input(AtlObj* prompt);
AtlObj* atl_input_ref(AtlObj* prompt, AtlObj** slot);
AtlObj* atl_num(AtlObj* s);
AtlObj* atl_chr(AtlObj* n);
AtlObj* atl_codepoint(AtlObj* s);
AtlObj* atl_toint(AtlObj* s);
AtlObj* atl_tofloat(AtlObj* s);
AtlObj* atl_str_append_self(AtlObj* s, AtlObj* suffix);
AtlObj* atl_format(AtlObj* args_list);
AtlObj* atl_millis(void);
AtlObj* atl_micros(void);
AtlObj* atl_time_str(void);
AtlObj* atl_show_one(AtlObj* v);
AtlObj* atl_show_end(void);
AtlObj* atl_show_input(AtlObj* args_list, long long w, long long h);
AtlObj* atl_sleep_ms(long long ms);

AtlObj* atl_str_len(AtlObj* s);
AtlObj* atl_str_contains(AtlObj* s, AtlObj* sub);
AtlObj* atl_str_sub(AtlObj* s, AtlObj* a, AtlObj* b);
AtlObj* atl_str_starts(AtlObj* s, AtlObj* sub);
AtlObj* atl_str_ends(AtlObj* s, AtlObj* sub);
AtlObj* atl_str_find_count(AtlObj* s, AtlObj* sub);
AtlObj* atl_str_find_line(AtlObj* s, AtlObj* h);
AtlObj* atl_str_find_pos(AtlObj* s, AtlObj* h);
AtlObj* atl_str_byte(AtlObj* s, AtlObj* i);
AtlObj* atl_str_byte_sub(AtlObj* s, AtlObj* a, AtlObj* b);
AtlObj* atl_str_split_lines(AtlObj* s);
AtlObj* atl_str_from_mem(AtlObj* addr, AtlObj* len);
void atl_mem_report(const char* tag);
void atl_mem_probe_add(const char* s, size_t n);
AtlObj* atl_str_find_from(AtlObj* s, AtlObj* ch, AtlObj* from);
AtlObj* atl_dict_get(AtlObj* dict, AtlObj* key);
AtlObj* atl_dict_set(AtlObj* dict, AtlObj* key, AtlObj* val);

AtlObj* atl_str_upper(AtlObj* s);
AtlObj* atl_str_lower(AtlObj* s);
AtlObj* atl_str_replace(AtlObj* s, AtlObj* old, AtlObj* nw);
AtlObj* atl_str_split(AtlObj* s, AtlObj* sep);
AtlObj* atl_str_trim(AtlObj* s);
AtlObj* atl_str_repeat(AtlObj* s, AtlObj* n);
AtlObj* atl_str_equals(AtlObj* s, AtlObj* other);

AtlObj* atl_contains(AtlObj* obj, AtlObj* elem);
AtlObj* atl_list_delete(AtlObj* list, AtlObj* idx);
AtlObj* atl_list_clear(AtlObj* list);
AtlObj* atl_list_sort(AtlObj* list);
AtlObj* atl_list_reverse(AtlObj* list);
AtlObj* atl_list_contains(AtlObj* list, AtlObj* elem);
AtlObj* atl_list_find(AtlObj* list, AtlObj* elem);
AtlObj* atl_dict_has_key(AtlObj* dict, AtlObj* key);
AtlObj* atl_dict_delete_key(AtlObj* dict, AtlObj* key);
AtlObj* atl_dict_keys(AtlObj* dict);
AtlObj* atl_dict_values(AtlObj* dict);

AtlObj* atl_list_map(AtlObj* list, AtlObj* fn);
AtlObj* atl_list_filter(AtlObj* list, AtlObj* fn);
AtlObj* atl_list_reduce(AtlObj* list, AtlObj* init, AtlObj* fn);

typedef struct ExcFrame {
    void* rsp;
    void* rip;
    void* rbp;
    struct ExcFrame* prev;
} ExcFrame;
extern ExcFrame* atl_exc_top;
extern AtlObj*   atl_exc_value_obj;
AtlObj*  atl_exc_value(void);
void     atl_exc_pop(void);
void     atl_throw(AtlObj* val, long long line);
void     atl_rethrow(void);
AtlObj*  atl_throw_prepare(AtlObj* val, long long line);
void     atl_uncaught_exit(AtlObj* err);

AtlObj* atl_sb_clear(void);
AtlObj* atl_sb_append(AtlObj* s);
AtlObj* atl_sb_build(void);

AtlObj* atl_file_create(AtlObj* path);
AtlObj* atl_file_open(AtlObj* path);
AtlObj* atl_file_close(AtlObj* handle);
AtlObj* atl_file_write(AtlObj* handle, AtlObj* text);
AtlObj* atl_file_read(AtlObj* path);
AtlObj* atl_file_read_lines(AtlObj* path, AtlObj* start, AtlObj* end);
AtlObj* atl_bin_write(AtlObj* path, AtlObj* offset, AtlObj* bytes);
AtlObj* atl_bin_read(AtlObj* path, AtlObj* offset, AtlObj* n);
AtlObj* atl_write_bytes(AtlObj* handle, AtlObj* addr, AtlObj* len);
AtlObj* atl_read_bytes(AtlObj* handle, AtlObj* addr, AtlObj* len);
AtlObj* atl_file_size(AtlObj* handle);
AtlObj* atl_dir_list(AtlObj* path);
AtlObj* atl_file_delete(AtlObj* path);
AtlObj* atl_dir_delete(AtlObj* path);
AtlObj* atl_file_load_mem(AtlObj* path);
AtlObj* atl_file_save_mem(AtlObj* path, AtlObj* offset, AtlObj* addr, AtlObj* len);

AtlObj* atl_mem_alloc(AtlObj* n);
AtlObj* atl_mem_free(AtlObj* p);
AtlObj* atl_mem_realloc(AtlObj* p, AtlObj* n);
AtlObj* atl_mem_alloc_exec(AtlObj* n);
AtlObj* atl_mem_set_exec(AtlObj* p, AtlObj* n);
AtlObj* atl_mem_readbyte(AtlObj* p, AtlObj* off);
AtlObj* atl_mem_writebyte(AtlObj* p, AtlObj* off, AtlObj* v);
AtlObj* atl_mem_exec(AtlObj* p);

AtlObj* atl_net_get(AtlObj* url);
AtlObj* atl_net_post(AtlObj* url, AtlObj* data);
AtlObj* atl_net_resolve(AtlObj* host);
AtlObj* atl_net_ping(AtlObj* host);
AtlObj* atl_net_alive(AtlObj* host);
AtlObj* atl_net_get_file(AtlObj* url, AtlObj* path);

void atl_func_register(const char* name, void* addr);
AtlObj* atl_proc_create(AtlObj* fn, AtlObj* args_list);
AtlObj* atl_proc_wait(AtlObj* t);
AtlObj* atl_proc_join(AtlObj* t);
AtlObj* atl_sync_lock_create(void);
AtlObj* atl_sync_lock(AtlObj* m);
AtlObj* atl_sync_unlock(AtlObj* m);
AtlObj* atl_atomic_inc(AtlObj* p);
AtlObj* atl_atomic_dec(AtlObj* p);
AtlObj* atl_thread_id(void);

AtlObj* atl_sys_exec(AtlObj* cmd);
AtlObj* atl_chdir(AtlObj* path);
AtlObj* atl_getcwd(void);
AtlObj* atl_mkdir(AtlObj* path);
AtlObj* atl_sys_getfn(AtlObj* dll, AtlObj* name);
AtlObj* atl_sys_call(AtlObj* fn, AtlObj* a1, AtlObj* a2, AtlObj* a3,
                    AtlObj* a4, AtlObj* a5, AtlObj* a6);

AtlObj* atl_json_parse(AtlObj* s);
AtlObj* atl_json_serialize(AtlObj* v);
AtlObj* atl_regex_match(AtlObj* s, AtlObj* pat);

AtlObj* atl_instance_destroy(AtlObj* inst);

AtlObj* atl_list_add_kv(AtlObj* list, AtlObj* key, AtlObj* val);

AtlObj* atl_bin_write_width(AtlObj* path, AtlObj* offset, AtlObj* data, AtlObj* width);

AtlObj* atl_games_tick(void);
AtlObj* atl_key_pressed(AtlObj* key);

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

AtlObj* atl_listen(AtlObj* cond, AtlObj* body);
AtlObj* atl_games_run(AtlObj* body);

AtlObj* atl_gfx_win_create(AtlObj* fb_w, AtlObj* fb_h, AtlObj* title);
AtlObj* atl_gfx_win_close(AtlObj* id);
AtlObj* atl_gfx_win_title(AtlObj* id, AtlObj* title);
AtlObj* atl_gfx_win_size(AtlObj* id, AtlObj* w, AtlObj* h);
AtlObj* atl_gfx_win_fullscreen(AtlObj* id, AtlObj* flag);
AtlObj* atl_gfx_win_query(AtlObj* id);
AtlObj* atl_gfx_present(AtlObj* id);
AtlObj* atl_gfx_poll(AtlObj* id, AtlObj* buf, AtlObj* block);
AtlObj* atl_gfx_fb_pixels(AtlObj* id);
AtlObj* atl_gfx_fb_size(AtlObj* id);
AtlObj* atl_gfx_clear(AtlObj* id, AtlObj* color);
AtlObj* atl_gfx_draw_rect(AtlObj* id, AtlObj* cx, AtlObj* cy, AtlObj* rw, AtlObj* rh, AtlObj* color, AtlObj* filled);
AtlObj* atl_gfx_draw_pixel(AtlObj* id, AtlObj* x, AtlObj* y, AtlObj* size, AtlObj* color, AtlObj* filled);
AtlObj* atl_gfx_draw_line(AtlObj* id, AtlObj* x1, AtlObj* y1, AtlObj* x2, AtlObj* y2, AtlObj* color, AtlObj* filled);
AtlObj* atl_gfx_draw_circle(AtlObj* id, AtlObj* cx, AtlObj* cy, AtlObj* r, AtlObj* color, AtlObj* filled);
AtlObj* atl_gfx_draw_triangle(AtlObj* id, AtlObj* x1, AtlObj* y1, AtlObj* x2, AtlObj* y2, AtlObj* x3, AtlObj* y3, AtlObj* color, AtlObj* filled);

AtlObj* atl_gfx_draw_text(AtlObj* id, AtlObj* x, AtlObj* y, AtlObj* text, AtlObj* size, AtlObj* color);
AtlObj* atl_gfx_text_size(AtlObj* id, AtlObj* text, AtlObj* size, AtlObj* w_addr, AtlObj* h_addr);
AtlObj* atl_gfx_load_bmp(AtlObj* path, AtlObj* out_w_addr, AtlObj* out_h_addr);
AtlObj* atl_gfx_draw_bmp(AtlObj* id, AtlObj* dx, AtlObj* dy, AtlObj* pixels, AtlObj* w, AtlObj* h);
AtlObj* atl_gfx_begin_frame(AtlObj* id);
AtlObj* atl_gfx_end_frame(AtlObj* id);
AtlObj* atl_gfx_set_current(AtlObj* id);
AtlObj* atl_gfx_button_reg(AtlObj* id, AtlObj* x, AtlObj* y, AtlObj* w, AtlObj* h, AtlObj* color, AtlObj* text);
AtlObj* atl_gfx_button_set_text(AtlObj* id, AtlObj* text);
AtlObj* atl_gfx_button_set_handler(AtlObj* id, void* fn);
AtlObj* atl_gfx_button_render(AtlObj* id);
AtlObj* atl_gfx_button_handle(AtlObj* id);
AtlObj* atl_gfx_button_check(AtlObj* id);
extern int atl_last_btn_id;

AtlObj* atl_method_call(AtlObj* obj, const char* name, AtlObj* args_list);
AtlObj* atl_module_import(AtlObj* path);
void atl_class_register(const char* cls, const char* parent);
void atl_method_register(const char* cls, const char* name, void* fn);
void atl_class_fields_register(const char* cls, const char** names, int nfields);
AtlObj* atl_field_get(AtlObj* obj, const char* name);
AtlObj* atl_field_set(AtlObj* obj, const char* name, AtlObj* val);

extern int    g_argc;
extern char** g_argv;

extern void __atl_main(void);

void atl_runtime_init(const char* cmdline);
