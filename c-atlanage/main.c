// Atlanage编译器v0.1 主驱动
#include "common.h"
#include "lexer.h"
#include "ast.h"
#include "parser.h"
#include "semantic.h"
#include "codegen.h"

#ifdef _WIN32
#define CP_UTF8 65001
extern __declspec(dllimport) const wchar_t* __stdcall GetCommandLineW(void);
extern __declspec(dllimport) wchar_t** __stdcall CommandLineToArgvW(const wchar_t*, int*);
extern __declspec(dllimport) int __stdcall MultiByteToWideChar(unsigned int, unsigned long, const char*, int, wchar_t*, int);
extern __declspec(dllimport) int __stdcall WideCharToMultiByte(unsigned int, unsigned long, const wchar_t*, int, char*, int, const char*, int*);
extern __declspec(dllimport) void* __stdcall LocalFree(void*);
#endif

// 宽字符转 UTF-8（返回 malloc 的字符串，调用者负责释放）
static char* wide_to_utf8(const wchar_t* w) {
    if (!w) return NULL;
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 0) return NULL;
    char* buf = (char*)malloc((size_t)n);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, n, NULL, NULL);
    return buf;
}

static char* read_file(const char* path, size_t* out_len) {
#ifdef _WIN32
    // path 是 UTF-8 编码，转宽字符后用 _wfopen 打开（避免 ANSI 代码页问题）
    int wlen = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
    FILE* f = NULL;
    if (wlen > 0) {
        wchar_t* wpath = (wchar_t*)malloc(sizeof(wchar_t) * wlen);
        MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, wlen);
        f = _wfopen(wpath, L"rb");
        if (!f) {
            // _wfopen 失败，尝试用 fopen
            f = fopen(path, "rb");
        }
        free(wpath);
    } else {
        f = fopen(path, "rb");
    }
#else
    FILE* f = fopen(path, "rb");
#endif
    if (!f) { fprintf(stderr, "atlanage: 无法打开文件 '%s'\n", path); exit(1); }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* buf = atl_alloc((size_t)sz + 1);
    size_t rd = fread(buf, 1, (size_t)sz, f);
    buf[rd] = 0;
    fclose(f);
    // 跳过 UTF-8 BOM (EF BB BF) — BOM 会导致 lexer 卡死（utf8_is_ident_char(U+FEFF)=false，pos 不前进）
    if (rd >= 3 && (unsigned char)buf[0] == 0xEF && (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF) {
        memmove(buf, buf + 3, rd - 3 + 1);
        rd -= 3;
    }
    if (out_len) *out_len = rd;
    return buf;
}

// 预处理：引用.文件(path) 文本包含

// 从文件路径提取目录部分（返回 malloc 的字符串）
static char* extract_dir(const char* path) {
    if (!path) return atl_strdup("./");
    const char* last_sep = NULL;
    for (const char* p = path; *p; p++) {
        if (*p == '/' || *p == '\\') last_sep = p;
    }
    if (!last_sep) return atl_strdup("./");
    size_t dlen = (size_t)(last_sep - path) + 1;
    char* dir = (char*)malloc(dlen + 1);
    memcpy(dir, path, dlen);
    dir[dlen] = 0;
    return dir;
}

// 拼接目录和文件名（返回 malloc 的字符串）
static char* join_path(const char* dir, const char* name) {
    if (!dir || !name) return atl_strdup(name ? name : "");
    // 绝对路径直接返回（Windows: X:\...  Unix: /...）
    if ((name[0] && name[1] == ':') || name[0] == '/' || name[0] == '\\') return atl_strdup(name);
    size_t dlen = strlen(dir);
    size_t nlen = strlen(name);
    char* p = (char*)malloc(dlen + nlen + 1);
    memcpy(p, dir, dlen);
    memcpy(p + dlen, name, nlen);
    p[dlen + nlen] = 0;
    return p;
}

// 从内容中提取指定行范围 [start, end]（1-indexed，含端点）
static char* extract_lines(const char* content, size_t len, int start, int end, size_t* out_len) {
    SBuf out; sbuf_init(&out);
    int line = 1;
    size_t i = 0;
    while (i < len && line <= end) {
        size_t line_start = i;
        while (i < len && content[i] != '\n') i++;
        if (i < len) i++;  // 包含换行
        if (line >= start) {
            sbuf_putn(&out, content + line_start, i - line_start);
        }
        line++;
    }
    *out_len = out.len;
    return sbuf_done(&out);
}

// 预处理：处理 引用.文件(path) 和 引用.文件(path[start~end])
// 递归处理包含文件中的 引用.文件()
// stack: 当前包含链（循环包含检测）；depth: 嵌套深度

// 检查 src[i] 是否位于行首（该行前面只有空白）。
// 预处理指令只认行首，避免字符串/注释里的同名文本被误当指令处理
static int is_at_line_start(const char* src, size_t i) {
    while (i > 0 && src[i - 1] != '\n') {
        char c = src[i - 1];
        if (c != ' ' && c != '\t') return 0;
        i--;
    }
    return 1;
}

#define PP_MAX_DEPTH 64

// 检查 full_path 是否已在包含栈中（循环包含检测）
static int pp_path_in_stack(Vec* stack, const char* full_path) {
    for (size_t i = 0; i < stack->len; i++) {
        const char* p = (const char*)stack->data[i];
        if (p && strcmp(p, full_path) == 0) return 1;
    }
    return 0;
}

static char* preprocess_includes(const char* src, size_t src_len, const char* base_path,
                                 size_t* out_len, Vec* stack, int depth) {
    static const unsigned char pat[] = {
        0xE5, 0xBC, 0x95,  // 引
        0xE7, 0x94, 0xA8,  // 用
        0x2E,
        0xE6, 0x96, 0x87,  // 文
        0xE4, 0xBB, 0xB6,  // 件
        0x28                // (
    };
    size_t pat_len = sizeof(pat);

    SBuf out; sbuf_init(&out);
    size_t i = 0;

    while (i < src_len) {
        if (is_at_line_start(src, i) && i + pat_len <= src_len && memcmp(src + i, pat, pat_len) == 0) {
            size_t pos = i + pat_len;
            // 跳过空白
            while (pos < src_len && (src[pos] == ' ' || src[pos] == '\t')) pos++;

            // 解析路径（带引号或不带引号）
            char path_buf[1024];
            size_t path_len = 0;

            if (pos < src_len && (src[pos] == '"' || src[pos] == '\'')) {
                char quote = src[pos++];
                while (pos < src_len && src[pos] != quote) {
                    if (path_len < sizeof(path_buf) - 1) path_buf[path_len++] = src[pos];
                    pos++;
                }
                if (pos < src_len) pos++;  // 跳过结束引号
            } else {
                while (pos < src_len && src[pos] != '[' && src[pos] != ')' &&
                       src[pos] != ' ' && src[pos] != '\t') {
                    if (path_len < sizeof(path_buf) - 1) path_buf[path_len++] = src[pos];
                    pos++;
                }
            }
            path_buf[path_len] = 0;

            // 跳过空白
            while (pos < src_len && (src[pos] == ' ' || src[pos] == '\t')) pos++;

            // 解析可选的 [start~end]
            int range_start = -1, range_end = -1;
            if (pos < src_len && src[pos] == '[') {
                pos++;
                int s = 0;
                while (pos < src_len && src[pos] >= '0' && src[pos] <= '9') {
                    s = s * 10 + (src[pos] - '0'); pos++;
                }
                range_start = s;
                if (pos < src_len && src[pos] == '~') pos++;
                int e = 0;
                while (pos < src_len && src[pos] >= '0' && src[pos] <= '9') {
                    e = e * 10 + (src[pos] - '0'); pos++;
                }
                range_end = e;
                if (pos < src_len && src[pos] == ']') pos++;
            }

            // 跳过空白
            while (pos < src_len && (src[pos] == ' ' || src[pos] == '\t')) pos++;

            // 期望 )
            if (pos < src_len && src[pos] == ')') pos++;
            else { fprintf(stderr, "atlanage: 引用.文件() 缺少 )\n"); exit(1); }

            // 可选分号
            if (pos < src_len && src[pos] == ';') pos++;

            // 读取包含文件
            char* dir = extract_dir(base_path);
            char* full_path = join_path(dir, path_buf);
            free(dir);

            // 循环包含检测 + 深度上限（防止互相包含导致无限递归栈溢出）
            if (depth >= PP_MAX_DEPTH) {
                fprintf(stderr, "atlanage: 包含嵌套过深 (超过 %d 层): %s\n", PP_MAX_DEPTH, full_path);
                exit(1);
            }
            if (pp_path_in_stack(stack, full_path)) {
                fprintf(stderr, "atlanage: 检测到循环包含: %s\n", full_path);
                exit(1);
            }

            printf("[包含] %s", full_path);
            if (range_start > 0) printf(" [行 %d~%d]", range_start, range_end);
            printf("\n");

            size_t inc_len = 0;
            char* inc_content = read_file(full_path, &inc_len);

            // 行范围截取
            if (range_start > 0 && range_end > 0) {
                size_t ranged_len = 0;
                char* ranged = extract_lines(inc_content, inc_len, range_start, range_end, &ranged_len);
                free(inc_content);
                inc_content = ranged;
                inc_len = ranged_len;
            }

            // 递归处理包含文件中的 引用.文件()
            vec_push(stack, full_path);
            size_t rec_len = 0;
            char* rec_content = preprocess_includes(inc_content, inc_len, full_path, &rec_len, stack, depth + 1);
            vec_pop(stack);
            free(inc_content);

            // 追加到输出
            sbuf_putn(&out, rec_content, rec_len);
            sbuf_putc(&out, '\n');
            free(rec_content);
            free(full_path);

            i = pos;
        } else {
            sbuf_putc(&out, src[i]);
            i++;
        }
    }

    *out_len = out.len;
    return sbuf_done(&out);
}

// 预处理：引用.模块导入(path) 引子导入

// 从源文本中提取所有 `创建引子 名(...){...};` 块，追加到 out
static void extract_hooks(const char* src, size_t src_len, SBuf* out) {
    // 创建引子 的 UTF-8 字节序列
    static const unsigned char hook_pat[] = {
        0xE5, 0x88, 0x9B,  // 创
        0xE5, 0xBB, 0xBA,  // 建
        0xE5, 0xBC, 0x95,  // 引
        0xE5, 0xAD, 0x90   // 子
    };
    size_t hook_pat_len = sizeof(hook_pat);

    size_t i = 0;
    while (i < src_len) {
        // 必须位于行首，避免字符串/注释里的 创建引子 文本被误提取
        if (is_at_line_start(src, i) && i + hook_pat_len <= src_len && memcmp(src + i, hook_pat, hook_pat_len) == 0) {
            size_t hook_start = i;
            size_t pos = i + hook_pat_len;
            // 跳过空白
            while (pos < src_len && (src[pos] == ' ' || src[pos] == '\t')) pos++;
            while (pos < src_len && src[pos] != '(' && src[pos] != ' ' &&
                   src[pos] != '\t' && src[pos] != '\n') pos++;
            // 跳过空白
            while (pos < src_len && (src[pos] == ' ' || src[pos] == '\t')) pos++;
            // 参数列表 (...)（平衡括号）
            if (pos < src_len && src[pos] == '(') {
                int depth = 1; pos++;
                while (pos < src_len && depth > 0) {
                    if (src[pos] == '(') depth++;
                    else if (src[pos] == ')') depth--;
                    pos++;
                }
            }
            // 跳过空白
            while (pos < src_len && (src[pos] == ' ' || src[pos] == '\t')) pos++;
            // 函数体 {...}（平衡大括号）
            if (pos < src_len && src[pos] == '{') {
                int depth = 1; pos++;
                while (pos < src_len && depth > 0) {
                    if (src[pos] == '{') depth++;
                    else if (src[pos] == '}') depth--;
                    pos++;
                }
            }
            // 跳过空白
            while (pos < src_len && (src[pos] == ' ' || src[pos] == '\t')) pos++;
            // 可选分号
            if (pos < src_len && src[pos] == ';') pos++;
            // 复制整个块到输出
            sbuf_putn(out, src + hook_start, pos - hook_start);
            sbuf_putc(out, '\n');
            i = pos;
        } else {
            i++;
        }
    }
}

// 预处理：处理 引用.模块导入(path) — 从文件导入引子声明
// 识别 引用.模块导入(path); 语句，读取文件，提取所有 创建引子 声明并注入

// 检查文件是否存在（Windows 下用宽字符路径，支持中文路径）
static int file_exists(const char* path) {
#ifdef _WIN32
    int wlen = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
    if (wlen > 0) {
        wchar_t* wpath = (wchar_t*)malloc(sizeof(wchar_t) * wlen);
        MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, wlen);
        FILE* f = _wfopen(wpath, L"rb");
        free(wpath);
        if (f) { fclose(f); return 1; }
        return 0;
    }
#endif
    FILE* f = fopen(path, "rb");
    if (f) { fclose(f); return 1; }
    return 0;
}

static char* preprocess_module_imports(const char* src, size_t src_len, const char* base_path,
                                       size_t* out_len, Vec* stack, int depth) {
    static const unsigned char pat[] = {
        0xE5, 0xBC, 0x95,  // 引
        0xE7, 0x94, 0xA8,  // 用
        0x2E,
        0xE6, 0xA8, 0xA1,  // 模
        0xE5, 0x9D, 0x97,  // 块
        0xE5, 0xAF, 0xBC,  // 导
        0xE5, 0x85, 0xA5,  // 入
        0x28                // (
    };
    size_t pat_len = sizeof(pat);

    SBuf out; sbuf_init(&out);
    size_t i = 0;

    while (i < src_len) {
        // 必须位于行首，避免字符串/注释里的同名文本被误当导入
        if (is_at_line_start(src, i) && i + pat_len <= src_len && memcmp(src + i, pat, pat_len) == 0) {
            size_t pos = i + pat_len;
            // 跳过空白
            while (pos < src_len && (src[pos] == ' ' || src[pos] == '\t')) pos++;

            // 解析路径（带引号或不带引号）
            char path_buf[1024];
            size_t path_len = 0;
            if (pos < src_len && (src[pos] == '"' || src[pos] == '\'')) {
                char quote = src[pos++];
                while (pos < src_len && src[pos] != quote) {
                    if (path_len < sizeof(path_buf) - 1) path_buf[path_len++] = src[pos];
                    pos++;
                }
                if (pos < src_len) pos++;  // 跳过结束引号
            } else {
                while (pos < src_len && src[pos] != ')' && src[pos] != ' ' && src[pos] != '\t') {
                    if (path_len < sizeof(path_buf) - 1) path_buf[path_len++] = src[pos];
                    pos++;
                }
            }
            path_buf[path_len] = 0;

            // 跳过空白
            while (pos < src_len && (src[pos] == ' ' || src[pos] == '\t')) pos++;
            // 期望 )
            if (pos < src_len && src[pos] == ')') pos++;
            // 可选分号
            if (pos < src_len && src[pos] == ';') pos++;

            // 读取模块文件
            char* dir = extract_dir(base_path);
            char* full_path = join_path(dir, path_buf);
            free(dir);

            if (!file_exists(full_path)) {
                // 文件不存在：原样输出，不处理
                fprintf(stderr, "atlanage: 警告~ 模块导入文件不存在: %s（保留原语句）\n", full_path);
                sbuf_putn(&out, src + i, pos - i);
                free(full_path);
                i = pos;
                continue;
            }

            printf("[导入] %s\n", full_path);
            size_t mod_len = 0;
            char* mod_content = read_file(full_path, &mod_len);

            // 循环导入检测 + 深度上限
            if (depth >= PP_MAX_DEPTH) {
                fprintf(stderr, "atlanage: 模块导入嵌套过深 (超过 %d 层): %s\n", PP_MAX_DEPTH, full_path);
                exit(1);
            }
            if (pp_path_in_stack(stack, full_path)) {
                fprintf(stderr, "atlanage: 检测到循环模块导入: %s\n", full_path);
                exit(1);
            }

            // 提取所有 创建引子 声明
            SBuf hooks; sbuf_init(&hooks);
            extract_hooks(mod_content, mod_len, &hooks);

            // 递归处理模块文件中的 引用.模块导入()
            vec_push(stack, full_path);
            size_t rec_len = 0;
            char* rec_content = preprocess_module_imports(hooks.data, hooks.len, full_path, &rec_len, stack, depth + 1);
            vec_pop(stack);
            free(hooks.data);

            sbuf_putn(&out, rec_content, rec_len);
            sbuf_putc(&out, '\n');
            free(rec_content);
            free(mod_content);
            free(full_path);

            i = pos;
        } else {
            sbuf_putc(&out, src[i]);
            i++;
        }
    }

    *out_len = out.len;
    return sbuf_done(&out);
}

// 预处理：引用.包导入(包名) 包导入
// 包 = 入口文件 + atp.json 清单。包导入: 按包名搜索 <文件目录>/包/<包名>/ 及
// -包路径= 附加根目录 → 读清单找入口 → 入口全文包进 包 <包名> { } 注入。
// 命名空间隔离复用现有 包{} 机制（包名.函数() / 包名.类 跨包解析已支持）。
// 缺包/清单错 → 硬报错（区别于 模块导入 的"保留原语句+警告"——包是具名依赖）

static const char* g_pkg_paths = NULL;  // -包路径=dir1;dir2 附加包搜索根目录（分号分隔）

// 名单 = parser.c is_module_name 13 个 + lookup_modcall 附加 mod（文件/线程/通道/道）+ 引用
static const char* pkg_forbidden_names[] = {
    "网络","进程","同步","原子","内存","系统","数学","JSON","正则",
    "字符串构建","字符串","图形","图像","文件","线程","通道","道","引用",
    "GL","VK","输入", NULL
};

static int pkg_name_forbidden(const char* name) {
    for (int i = 0; pkg_forbidden_names[i]; i++)
        if (strcmp(name, pkg_forbidden_names[i]) == 0) return 1;
    return 0;
}

// 从清单文本取 key 的值（行级 key: value，忽略空行/注释行）; 返回 malloc 或 NULL
static char* manifest_value(const char* content, size_t len, const char* key) {
    size_t key_len = strlen(key);
    size_t i = 0;
    while (i < len) {
        size_t line_start = i;
        while (i < len && content[i] != '\n') i++;
        size_t line_end = i;  // 不含 \n
        if (i < len) i++;     // 跳过 \n
        // 行内解析: 去前导空白 → 匹配 key: → 取值(去前后空白/去 \r)
        size_t j = line_start;
        while (j < line_end && (content[j] == ' ' || content[j] == '\t')) j++;
        if (j < line_end && (content[j] == '#')) continue;  // 注释行
        if (j + key_len <= line_end && memcmp(content + j, key, key_len) == 0 &&
            j + key_len < line_end && content[j + key_len] == ':') {
            size_t v = j + key_len + 1;
            while (v < line_end && (content[v] == ' ' || content[v] == '\t')) v++;
            size_t v_end = line_end;
            while (v_end > v && (content[v_end - 1] == ' ' || content[v_end - 1] == '\t' ||
                                 content[v_end - 1] == '\r')) v_end--;
            char* val = (char*)malloc(v_end - v + 1);
            memcpy(val, content + v, v_end - v);
            val[v_end - v] = 0;
            return val;
        }
    }
    return NULL;
}

static char* pkg_candidate_dir(const char* root, const char* pkg_name) {
    size_t rlen = strlen(root);
    size_t nlen = strlen(pkg_name);
    char* p = (char*)malloc(rlen + 2 + nlen + 2);
    memcpy(p, root, rlen);
    size_t o = rlen;
    if (o > 0 && p[o - 1] != '/' && p[o - 1] != '\\') p[o++] = '/';
    memcpy(p + o, pkg_name, nlen);
    o += nlen;
    p[o++] = '/';
    p[o] = 0;
    return p;
}

// 搜索包目录: 找到返回 malloc 的目录路径（以 '/' 结尾），找不到返回 NULL
static char* find_pkg_dir(const char* base_path, const char* pkg_name) {
    char* dir = extract_dir(base_path);
    char* root = join_path(dir, "包/");
    char* cand = pkg_candidate_dir(root, pkg_name);
    free(root);
    char* man = join_path(cand, "atp.json");
    if (file_exists(man)) { free(man); free(dir); return cand; }
    free(man); free(cand);
    char* dep_root = join_path(dir, "依赖/");
    char* cand2 = pkg_candidate_dir(dep_root, pkg_name);
    free(dep_root);
    char* man2 = join_path(cand2, "atp.json");
    if (file_exists(man2)) { free(man2); free(dir); return cand2; }
    free(man2); free(cand2);
    free(dir);
    if (g_pkg_paths) {
        char* copy = atl_strdup(g_pkg_paths);
        char* save = NULL;
        for (char* tok = strtok(copy, ";"); tok; tok = strtok(NULL, ";")) {
            if (!tok[0]) continue;
            char* c2 = pkg_candidate_dir(tok, pkg_name);
            char* m2 = join_path(c2, "atp.json");
            if (file_exists(m2)) { free(m2); free(copy); return c2; }
            free(m2); free(c2);
        }
        free(copy);
    }
    return NULL;
}

// 版本解析: 主.次.修 数字逐段（缺段补 0）; 返回 0=相等
static void pkg_version_parse(const char* v, int out[3]) {
    int seg = 0, cur = 0;
    for (const char* p = v; *p && seg < 3; p++) {
        if (*p >= '0' && *p <= '9') cur = cur * 10 + (*p - '0');
        else if (*p == '.') { out[seg++] = cur; cur = 0; }
        else break;
    }
    if (seg < 3) out[seg] = cur;
}
static int pkg_version_cmp(const char* a, const char* b) {
    int an[3] = {0, 0, 0}, bn[3] = {0, 0, 0};
    pkg_version_parse(a, an);
    pkg_version_parse(b, bn);
    for (int i = 0; i < 3; i++) {
        if (an[i] != bn[i]) return an[i] < bn[i] ? -1 : 1;
    }
    return 0;
}

// 版本要求判定: 要求 对 实际 → 1=满足 0=不满足
static int pkg_version_satisfies(const char* req, const char* actual) {
    if (!req[0] || strcmp(req, "latest") == 0) return 1;
    if (req[0] == '^') {
        int an[3] = {0, 0, 0}, bn[3] = {0, 0, 0};
        pkg_version_parse(actual, an);
        pkg_version_parse(req + 1, bn);
        if (an[0] != bn[0]) return 0;
        return pkg_version_cmp(actual, req + 1) >= 0 ? 1 : 0;
    }
    if (req[0] == '>' && req[1] == '=') {
        return pkg_version_cmp(actual, req + 2) >= 0 ? 1 : 0;
    }
    return pkg_version_cmp(actual, req) == 0 ? 1 : 0;
}

static char* preprocess_package_imports(const char* src, size_t src_len, const char* base_path,
                                        size_t* out_len, Vec* stack, int depth, Vec* pkg_names) {
    static const unsigned char pat[] = {
        0xE5, 0xBC, 0x95,  // 引
        0xE7, 0x94, 0xA8,  // 用
        0x2E,
        0xE5, 0x8C, 0x85,  // 包
        0xE5, 0xAF, 0xBC,  // 导
        0xE5, 0x85, 0xA5,  // 入
        0x28                // (
    };
    size_t pat_len = sizeof(pat);

    SBuf out; sbuf_init(&out);
    size_t i = 0;

    while (i < src_len) {
        if (is_at_line_start(src, i) && i + pat_len <= src_len && memcmp(src + i, pat, pat_len) == 0) {
            size_t pos = i + pat_len;
            // 跳过空白
            while (pos < src_len && (src[pos] == ' ' || src[pos] == '\t')) pos++;

            // 解析包名（带引号或不带引号）
            char name_buf[256];
            size_t name_len = 0;
            if (pos < src_len && (src[pos] == '"' || src[pos] == '\'')) {
                char quote = src[pos++];
                while (pos < src_len && src[pos] != quote) {
                    if (name_len < sizeof(name_buf) - 1) name_buf[name_len++] = src[pos];
                    pos++;
                }
                if (pos < src_len) pos++;  // 跳过结束引号
            } else {
                while (pos < src_len && src[pos] != ')' && src[pos] != ' ' && src[pos] != '\t') {
                    if (name_len < sizeof(name_buf) - 1) name_buf[name_len++] = src[pos];
                    pos++;
                }
            }
            name_buf[name_len] = 0;

            // 跳过空白
            while (pos < src_len && (src[pos] == ' ' || src[pos] == '\t')) pos++;
            // 可选第二参数: 版本（引用.包导入("名", "1.2.0")）——编译期版本检查
            char ver_buf[64];
            ver_buf[0] = 0;
            if (pos < src_len && src[pos] == ',') {
                pos++;
                while (pos < src_len && (src[pos] == ' ' || src[pos] == '\t')) pos++;
                if (pos < src_len && (src[pos] == '"' || src[pos] == '\'')) {
                    char q = src[pos++];
                    size_t vlen = 0;
                    while (pos < src_len && src[pos] != q) {
                        if (vlen < sizeof(ver_buf) - 1) ver_buf[vlen++] = src[pos];
                        pos++;
                    }
                    if (pos < src_len) pos++;
                    ver_buf[vlen] = 0;
                }
                while (pos < src_len && (src[pos] == ' ' || src[pos] == '\t')) pos++;
            }
            // 期望 ) 和可选分号
            if (pos < src_len && src[pos] == ')') pos++;
            if (pos < src_len && src[pos] == ';') pos++;

            if (pkg_name_forbidden(name_buf)) {
                fprintf(stderr, "atlanage: 包名 '%s' 与内置模块/库同名，无法作为包名\n", name_buf);
                exit(1);
            }

            // 搜索包目录（以清单 atp.json 可打开判定）
            char* pkg_dir = find_pkg_dir(base_path, name_buf);
            if (!pkg_dir) {
                fprintf(stderr, "atlanage: 包不存在: %s（搜索 <文件目录>/包/<包名>/ 及 -包路径= 目录）\n", name_buf);
                exit(1);
            }

            // 读清单 atp.json
            char* man_path = join_path(pkg_dir, "atp.json");
            size_t man_len = 0;
            char* man_content = read_file(man_path, &man_len);
            free(man_path);

            char* m_name = manifest_value(man_content, man_len, "包名");
            char* m_entry = manifest_value(man_content, man_len, "入口");
            char* m_dep = manifest_value(man_content, man_len, "依赖");
            free(man_content);

            if (!m_name || strcmp(m_name, name_buf) != 0) {
                fprintf(stderr, "atlanage: 包 '%s' 的清单 包名 缺失或不符（清单 包名: %s）\n",
                        name_buf, m_name ? m_name : "(无)");
                free(m_name); free(m_entry); free(m_dep); free(pkg_dir);
                exit(1);
            }
            free(m_name);
            if (ver_buf[0]) {
                char* m_ver = manifest_value(man_content, man_len, "版本");
                if (!m_ver || !m_ver[0]) {
                    fprintf(stderr, "atlanage: 包 '%s' 的清单缺少 版本（导入声明版本 %s）\n", name_buf, ver_buf);
                    free(m_ver); free(m_entry); free(m_dep); free(pkg_dir);
                    exit(1);
                }
                if (!pkg_version_satisfies(ver_buf, m_ver)) {
                    fprintf(stderr, "atlanage: 包 '%s' 版本不符: 导入要求 %s, 清单版本 %s\n", name_buf, ver_buf, m_ver);
                    free(m_ver); free(m_entry); free(m_dep); free(pkg_dir);
                    exit(1);
                }
                free(m_ver);
            }
            if (!m_entry || !m_entry[0]) {
                fprintf(stderr, "atlanage: 包 '%s' 的清单缺少 入口\n", name_buf);
                free(m_entry); free(m_dep); free(pkg_dir);
                exit(1);
            }
            free(m_dep);

            char* entry_path = join_path(pkg_dir, m_entry);
            free(m_entry);
            if (!file_exists(entry_path)) {
                fprintf(stderr, "atlanage: 包 '%s' 的入口文件不存在: %s\n", name_buf, entry_path);
                free(entry_path); free(pkg_dir);
                exit(1);
            }

            // 深度/循环/重复导入检测（循环检测与 引用.文件/模块导入 共用 stack）
            if (depth >= PP_MAX_DEPTH) {
                fprintf(stderr, "atlanage: 包导入嵌套过深 (超过 %d 层): %s\n", PP_MAX_DEPTH, entry_path);
                free(entry_path); free(pkg_dir);
                exit(1);
            }
            if (pp_path_in_stack(stack, entry_path)) {
                fprintf(stderr, "atlanage: 检测到循环包导入: %s\n", entry_path);
                free(entry_path); free(pkg_dir);
                exit(1);
            }
            // 重复导入同名包 → 跳过 + 警告（防重复符号定义，相当于 pragma once）
            {
                int dup = 0;
                for (size_t k = 0; k < pkg_names->len; k++) {
                    const char* pn = (const char*)pkg_names->data[k];
                    if (pn && strcmp(pn, name_buf) == 0) { dup = 1; break; }
                }
                if (dup) {
                    fprintf(stderr, "atlanage: 警告~ 包 '%s' 已被导入，跳过重复导入\n", name_buf);
                    free(entry_path); free(pkg_dir);
                    i = pos;
                    continue;
                }
            }

            printf("[包导入] %s\n", entry_path);

            size_t entry_len = 0;
            char* entry_content = read_file(entry_path, &entry_len);

            // 包块注入: 包 <包名> { 入口全文 } → 复用现有 包{} 命名空间隔离
            SBuf wrapped; sbuf_init(&wrapped);
            sbuf_puts(&wrapped, "包 ");
            sbuf_puts(&wrapped, name_buf);
            sbuf_puts(&wrapped, " {\n");
            sbuf_putn(&wrapped, entry_content, entry_len);
            sbuf_puts(&wrapped, "\n}\n");
            free(entry_content);

            // 递归: 展开入口内的 包导入 + 模块导入（基准=入口所在目录）
            vec_push(stack, entry_path);
            vec_push(pkg_names, atl_strdup(name_buf));
            size_t rec_len = 0;
            char* rec = preprocess_package_imports(wrapped.data, wrapped.len, entry_path, &rec_len, stack, depth + 1, pkg_names);
            free(wrapped.data);
            size_t rec2_len = 0;
            char* rec2 = preprocess_module_imports(rec, rec_len, entry_path, &rec2_len, stack, depth + 1);
            free(rec);
            vec_pop(stack);
            // pkg_names 不弹出 —— 重复导入跳过是全局去重（pragma once 语义）

            sbuf_putn(&out, rec2, rec2_len);
            sbuf_putc(&out, '\n');
            free(rec2);
            free(pkg_dir);
            free(entry_path);

            i = pos;
        } else {
            sbuf_putc(&out, src[i]);
            i++;
        }
    }

    *out_len = out.len;
    return sbuf_done(&out);
}

static void usage(void) {
    fprintf(stderr,
        "Atlanage编译器v0.1 用法:\n"
        "  atlc [--lex|--parse|--ast|--asm|--run] 文件.at\n"
        "  --lex    仅词法分析，打印所有token\n"
        "  --parse  仅语法分析，打印错误\n"
        "  --ast    打印AST\n"
        "  --asm    生成NASM汇编到 文件.asm\n"
        "  --run    编译并运行\n"
        "可选旗标:\n"
        "  -nofastfn   关闭 DCS 快入口（默认开）\n"
        "  -fastotc    打开 RAI 运行时观测选择（默认关）\n"
        "  -Flash=R|1|2|3  挡位；R=只测量域覆盖\n");
    exit(1);
}

static int do_lex(const char* src, size_t len) {
    Lexer L;
    lexer_init(&L, src, len);
    int count = 0;
    while (1) {
        lexer_next(&L);
        Token* t = &L.cur;
        printf("%4d %3d:%-3d %-16s ", count++, t->line, t->col, tok_type_name(t->type));
        if (t->type == TOK_INT)        printf("ival=%lld", t->ival);
        else if (t->type == TOK_FLOAT) printf("fval=%g", t->fval);
        else if (t->type == TOK_STRING)printf("sval=\"%s\"", t->sval ? t->sval : "");
        else if (t->type == TOK_IDENT) printf("name=%s", t->sval ? t->sval : "");
        else if (t->start && t->length > 0) {
            printf("text=%.*s", t->length, t->start);
        }
        printf("\n");
        if (t->type == TOK_EOF) break;
    }
    return 0;
}

static int do_parse(const char* src, size_t len) {
    Vec decls; vec_init(&decls);
    Parser P; memset(&P, 0, sizeof(P));
    parse_program(&P, src, len, &decls);
    printf("解析完成: %zu 个顶层声明, %d 个错误\n", decls.len, g_ctx.error_count);
    return g_ctx.error_count ? 1 : 0;
}

static int do_ast(const char* src, size_t len) {
    Vec decls; vec_init(&decls);
    Parser P; memset(&P, 0, sizeof(P));
    parse_program(&P, src, len, &decls);
    for (size_t i = 0; i < decls.len; i++)
        ast_dump((AstNode*)decls.data[i], 0);
    return g_ctx.error_count ? 1 : 0;
}

// 生成汇编文件
// 返回 0 成功，非 0 失败
// out_asm_path: 接收生成的 .asm 文件路径（ASCII 安全路径）
static int do_codegen(const char* src, size_t len, const char* input_path, char* out_asm_path, size_t out_asm_cap) {
    Vec decls; vec_init(&decls);
    Parser P; memset(&P, 0, sizeof(P));
    parse_program(&P, src, len, &decls);
    if (g_ctx.error_count) {
        fprintf(stderr, "atlanage: 解析失败 %d 个错误\n", g_ctx.error_count);
        return 1;
    }
    sem_analyze(&decls);
    if (g_ctx.error_count) {
        // 语义错误（父类不存在/循环继承等）后不得继续生成汇编，否则输出错误产物
        fprintf(stderr, "atlanage: 语义分析失败 %d 个错误\n", g_ctx.error_count);
        return 1;
    }

    // 输出文件路径：用 ASCII 名字 _atl_build.asm，避免中文路径导致 nasm 失败
    // 放在当前工作目录下
    char asm_path[1024];
    snprintf(asm_path, sizeof asm_path, "_atl_build.asm");

    FILE* out = fopen(asm_path, "wb");
    if (!out) {
        fprintf(stderr, "atlanage: 无法写 %s\n", asm_path);
        return 1;
    }
    codegen_emit(out, &decls);
    fclose(out);
    printf("已生成汇编: %s\n", asm_path);
    if (out_asm_path) snprintf(out_asm_path, out_asm_cap, "%s", asm_path);
    return 0;
}

// 调用 nasm 汇编 + gcc 链接 + 运行
static int do_run(const char* src, size_t len, const char* input_path) {
    char asm_path[1024];
    if (do_codegen(src, len, input_path, asm_path, sizeof asm_path) != 0) return 1;

    // 全部使用 ASCII 路径
    const char* obj_path = "_atl_build.obj";
    const char* exe_path = "_atl_build.exe";

    char cmd[4096];

    // 1. nasm -f win64
    snprintf(cmd, sizeof cmd, "nasm -f win64 -o \"%s\" \"%s\"", obj_path, asm_path);
    printf("[汇编] %s\n", cmd);
    int rc = system(cmd);
    if (rc != 0) {
        fprintf(stderr, "atlanage: nasm 失败 (rc=%d)\n", rc);
        return rc;
    }

    // 2. gcc 链接（libc-free：atl_entry.obj + _atl_build.obj + atl_lib.obj + runtime.obj + common.obj）
    snprintf(cmd, sizeof cmd, "del /q \"%s\" 2>nul", exe_path);
    system(cmd);
    snprintf(cmd, sizeof cmd,
        "gcc -nostdlib -nodefaultlibs -nostartfiles -Wl,--exclude-libs,ALL -o \"%s\" "
        "atl_entry.obj \"%s\" atl_lib.obj runtime.obj common.obj -lkernel32 -luser32 -lwininet -lws2_32 -lshell32",
        exe_path, obj_path);
    printf("[链接] %s\n", cmd);
    rc = system(cmd);
    if (rc != 0) {
        fprintf(stderr, "atlanage: gcc 链接失败 (rc=%d)\n", rc);
        return rc;
    }

    printf("[运行] %s\n", exe_path);
    snprintf(cmd, sizeof cmd, ".\\%s", exe_path);
    rc = system(cmd);
    return rc;
}

int main(int argc, char** argv) {
#ifdef _WIN32
    int wargc = 0;
    wchar_t** wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (wargv && wargc >= 3) {
        // 转换 mode 和 path 为 UTF-8
        char* mode_u8 = wide_to_utf8(wargv[1]);
        char* path_u8 = wide_to_utf8(wargv[2]);
        if (mode_u8 && path_u8) {
            argv[1] = mode_u8;
            argv[2] = path_u8;
        }
    }
    // wargv 的内存 LocalFree 由系统在进程结束时释放
#endif
    if (argc < 3) usage();
    const char* mode = argv[1];
    const char* path = argv[2];
    // -包路径=dir1;dir2 附加包搜索根目录（- / -- 前缀均可，分号分隔）
    for (int ai = 3; ai < argc; ai++) {
        const char* a = argv[ai];
        const char* p = a;
        if (p[0] == '-') p++;
        if (p[0] == '-') p++;
        if (strncmp(p, "包路径=", strlen("包路径=")) == 0) {
            g_pkg_paths = p + strlen("包路径=");
        } else if (strcmp(p, "nofastfn") == 0) {
            g_opt.no_fastfn = 1;
        } else if (strcmp(p, "fastotc") == 0) {
            g_opt.fast_otc = 1;
        } else if (strncmp(p, "Flash=", 6) == 0) {
            const char* v = p + 6;
            if (v[0] == 'R' || v[0] == 'r') g_opt.flash = -1;
            else if (v[0] >= '0' && v[0] <= '4' && v[1] == '\0') g_opt.flash = v[0] - '0';
            else {
                fprintf(stderr, "atlanage: 无效挡位 -Flash=%s（只认 R/0/1/2/3/4）\n", v);
                exit(1);
            }
        }
    }
    size_t len = 0;
    char* src = read_file(path, &len);
    // 包含/导入链（循环检测），初始含主文件
    Vec pp_stack; vec_init(&pp_stack);
    vec_push(&pp_stack, (void*)path);
    // 预处理：处理 引用.文件(path) 文本包含
    size_t pp_len = 0;
    char* pp_src = preprocess_includes(src, len, path, &pp_len, &pp_stack, 0);
    free(src);
    src = pp_src;
    len = pp_len;
    Vec pkg_names; vec_init(&pkg_names);
    size_t ppi_len = 0;
    char* ppi_src = preprocess_package_imports(src, len, path, &ppi_len, &pp_stack, 0, &pkg_names);
    free(src);
    src = ppi_src;
    len = ppi_len;
    // 预处理：处理 引用.模块导入(path) 引子导入
    size_t mi_len = 0;
    char* mi_src = preprocess_module_imports(src, len, path, &mi_len, &pp_stack, 0);
    free(src);
    src = mi_src;
    len = mi_len;
    g_ctx.filename = path;
    g_ctx.src = src;
    g_ctx.srclen = len;

    int rc = 0;
    if      (!strcmp(mode, "--lex"))   rc = do_lex(src, len);
    else if (!strcmp(mode, "--parse")) rc = do_parse(src, len);
    else if (!strcmp(mode, "--ast"))   rc = do_ast(src, len);
    else if (!strcmp(mode, "--asm"))   rc = do_codegen(src, len, path, NULL, 0);
    else if (!strcmp(mode, "--run"))   rc = do_run(src, len, path);
    else { usage(); }

    free(src);
    return rc;
}
