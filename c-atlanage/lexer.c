// Atlanage词法分析器实现
#include "lexer.h"
#include "atl_lib.h"

// 关键字是否UTF-8多字节(中文)
static int kw_is_multibyte(const char* s) {
    return (unsigned char)s[0] >= 0x80;
}

// 关键字表
typedef struct { const char* text; TokenType type; } KwEntry;
static const KwEntry keywords[] = {
    {"设",       TOK_SET},
    {"存在",     TOK_EXIST},
    {"如果",     TOK_IF},
    {"又如果",   TOK_ELIF},
    {"否则",     TOK_ELSE},
    {"选择",     TOK_SELECT},
    {"情况",     TOK_CASE},
    {"默认",     TOK_DEFAULT},
    {"跳出",     TOK_BREAK},
    {"继续",     TOK_CONTINUE},
    {"循环",     TOK_LOOP},
    {"返回值",   TOK_RETURN},
    {"声明",     TOK_DECLARE},
    {"构造",     TOK_CTOR},
    {"函数",     TOK_FUNC},
    {"类",       TOK_CLASS},
    {"继承",     TOK_EXTENDS},
    {"创建",     TOK_CREATE},
    {"公开",     TOK_PUBLIC},
    {"私有",     TOK_PRIVATE},
    {"私有的",   TOK_PRIVATE},
    {"受保护的", TOK_PROTECTED},
    {"列表",     TOK_LIST},
    {"数组",     TOK_ARRAY},
    {"组集",     TOK_GROUP},
    {"包",       TOK_PACKAGE},
    {"Token类型",  TOK_ENUM_KW},
    {"Token结构",  TOK_STRUCT_KW},
    {"监听",     TOK_LISTEN},
    {"games",    TOK_GAMES},
    {"当",       TOK_WHEN},
    {"每帧",     TOK_GAMES},
    {"显示",     TOK_SHOW},
    // "引用" 不作为关键字：它既能作变量名(测试18)又能作模块前缀(引用.引子名)
    // 在parser层按上下文识别
    {"汇编",     TOK_ASM},
    {"创建引子", TOK_HOOK},
    {"读取文件", TOK_READFILE},
    {"时间",     TOK_TIME_KW},
    {"等待",     TOK_WAIT},
    {"秒",       TOK_SEC},
    {"分",       TOK_MIN},
    {"时",       TOK_HOUR},
    {"end",      TOK_END},
    {"销毁",     TOK_DESTROY},
    {"抛出",     TOK_THROW},
    {"尝试",     TOK_TRY},
    {"捕获",     TOK_CATCH},
    {"最终",     TOK_FINALLY},
    {"固定",     TOK_CONST},
    {"接口",     TOK_INTERFACE},
    {"实现",     TOK_IMPLEMENTS},
    {"静态",     TOK_STATIC},
    {"直到",     TOK_UNTIL},
    {"真",       TOK_TRUE},
    {"假",       TOK_FALSE},
    {"空",       TOK_NULL},
    {"True",     TOK_TRUE},
    {"False",    TOK_FALSE},
    {NULL, 0}
};

// 在raw lexeme中找关键字完全匹配
// 返回匹配长度(字节)，0=无匹配；*out_type=匹配的token类型
// 只做完全匹配：raw lexeme必须等于关键字，避免拆分"循环测试"等标识符
static int match_keyword(const char* s, size_t len, TokenType* out_type) {
    for (int i = 0; keywords[i].text; i++) {
        size_t klen = strlen(keywords[i].text);
        if (klen != len) continue;
        if (memcmp(s, keywords[i].text, klen) != 0) continue;
        *out_type = keywords[i].type;
        return (int)klen;
    }
    return 0;
}

TokenType keyword_lookup(const char* s, int len) {
    TokenType t;
    if (match_keyword(s, (size_t)len, &t) == len) return t;
    return TOK_IDENT;
}

// 词法分析器
void lexer_init(Lexer* L, const char* src, size_t len) {
    L->src = src;
    L->pos = 0;
    L->end = len;
    L->line = 1;
    L->col = 1;
    L->has_peek = 0;
    memset(&L->cur, 0, sizeof(Token));
    memset(&L->peek, 0, sizeof(Token));
}

static void advance_char(Lexer* L) {
    if (L->pos >= L->end) return;
    unsigned char c = (unsigned char)L->src[L->pos];
    if (c == '\n') { L->line++; L->col = 1; }
    else if (c < 0x80) { L->col++; }
    else {
        // UTF-8多字节字符按1列
        L->col++;
    }
    L->pos++;
}

// 跳过空白和注释
static void skip_ws(Lexer* L) {
    while (L->pos < L->end) {
        unsigned char c = (unsigned char)L->src[L->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            advance_char(L);
        } else if (c == '/' && L->pos + 1 < L->end && L->src[L->pos+1] == '/') {
            // 单行注释
            while (L->pos < L->end && L->src[L->pos] != '\n') advance_char(L);
        } else {
            break;
        }
    }
}

// 读取字符串字面量（已处于开引号位置）
static Token read_string(Lexer* L) {
    Token t = {0};
    t.line = L->line; t.col = L->col;
    t.type = TOK_STRING;
    advance_char(L); // 消费开引号
    SBuf sb; sbuf_init(&sb);
    while (L->pos < L->end) {
        char c = L->src[L->pos];
        if (c == '"') { advance_char(L); break; }
        if (c == '\\') {
            advance_char(L);
            if (L->pos >= L->end) break;
            char e = L->src[L->pos];
            int x_consumed = 0;  // \x 分支已消费转义字符，跳过 switch 后的统一 advance
            switch (e) {
                case 'n': sbuf_putc(&sb, '\n'); break;
                case 't': sbuf_putc(&sb, '\t'); break;
                case 'r': sbuf_putc(&sb, '\r'); break;
                case '"': sbuf_putc(&sb, '"'); break;
                case '\\': sbuf_putc(&sb, '\\'); break;
                case '0': sbuf_putc(&sb, '\0'); break;
                case 'x': {
                    // \xHH：只消费实际存在的十六进制位（0~2 个），
                    // 避免 \x4" 这类写法把闭引号吞掉导致字符串越界扫到下一个引号
                    advance_char(L);  // 消费 'x'
                    int hv = 0, nh = 0;
                    while (L->pos < L->end && nh < 2 &&
                           atl_isxdigit((unsigned char)L->src[L->pos])) {
                        char hc = (char)L->src[L->pos];
                        hv = hv * 16 + (hc <= '9' ? hc - '0' : (hc | 0x20) - 'a' + 10);
                        advance_char(L);
                        nh++;
                    }
                    if (nh == 0) sbuf_putc(&sb, 'x');  // 无十六进制位：按字面 'x' 处理
                    else sbuf_putc(&sb, (char)hv);
                    x_consumed = 1;
                    break;
                }
                default: sbuf_putc(&sb, '\\'); sbuf_putc(&sb, e); break;  // 未知转义: 保留 '\' 原样(对齐 AT 侧)
            }
            if (!x_consumed) advance_char(L);
        } else {
            sbuf_putc(&sb, c);
            advance_char(L);
        }
    }
    if (L->pos >= L->end) {
        // 字符串未闭合就到达文件末尾
        error_at(t.line, t.col, "未闭合的字符串字面量");
    }
    t.sval = sbuf_done(&sb);
    t.start = NULL; t.length = 0;
    return t;
}

// 读取数字
static Token read_number(Lexer* L) {
    Token t = {0};
    t.line = L->line; t.col = L->col;
    t.type = TOK_INT;
    size_t start = L->pos;
    int is_hex = 0, is_float = 0;
    if (L->src[L->pos] == '0' && L->pos + 1 < L->end &&
        (L->src[L->pos+1] == 'x' || L->src[L->pos+1] == 'X')) {
        is_hex = 1;
        advance_char(L); advance_char(L);
        while (L->pos < L->end && atl_isxdigit((unsigned char)L->src[L->pos]))
            advance_char(L);
    } else {
        while (L->pos < L->end && atl_isdigit((unsigned char)L->src[L->pos]))
            advance_char(L);
        if (L->pos < L->end && L->src[L->pos] == '.' &&
            L->pos + 1 < L->end && atl_isdigit((unsigned char)L->src[L->pos+1])) {
            is_float = 1; t.type = TOK_FLOAT;
            advance_char(L);
            while (L->pos < L->end && atl_isdigit((unsigned char)L->src[L->pos]))
                advance_char(L);
        }
    }
    int len = (int)(L->pos - start);
    t.start = L->src + start;
    t.length = len;
    char* buf = atl_strndup(L->src + start, len);
    if (is_hex) t.ival = atl_strtoll(buf + 2, NULL, 16);
    else if (is_float) t.fval = atl_atof(buf);
    else t.ival = atl_strtoll(buf, NULL, 10);
    atl_free(buf);
    return t;
}

// 检查从 p 开始是否是完整的时间单位关键字（秒/分/时）
// 完整意味着后面是 EOF 或非标识符字符
static int is_time_unit_boundary(const char* p, size_t remaining) {
    // 秒 = E7 A7 92, 分 = E5 88 86, 时 = E6 97 B6
    static const char* units[] = {"\xe7\xa7\x92", "\xe5\x88\x86", "\xe6\x97\xb6"};
    for (int i = 0; i < 3; i++) {
        if (remaining >= 3 && memcmp(p, units[i], 3) == 0) {
            if (remaining == 3) return 1;
            int b;
            uint32_t next_cp = utf8_decode(p + 3, &b);
            if (!utf8_is_ident_char(next_cp)) return 1;
            return 0;
        }
    }
    return 0;
}

// 统计前 n 字节中的 UTF-8 字符数（用于关键字回退时的列号重算）
static size_t utf8_char_count_n(const char* s, size_t n) {
    size_t cnt = 0, i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) i += 1;
        else if ((c & 0xE0) == 0xC0) i += 2;
        else if ((c & 0xF0) == 0xE0) i += 3;
        else i += 4;
        cnt++;
    }
    return cnt;
}

// 读取标识符或关键字(可能拆分多次)
// 算法: 读取连续标识符字符为raw, 然后做最长关键字前缀匹配
static Token read_ident_or_kw(Lexer* L) {
    Token t = {0};
    t.line = L->line; t.col = L->col;
    size_t start = L->pos;
    int has_non_ascii = 0;
    // 读取raw lexeme
    while (L->pos < L->end) {
        unsigned char c = (unsigned char)L->src[L->pos];
        if (c < 0x80) {
            // ASCII
            if (!(atl_isalnum(c) || c == '_')) break;
            advance_char(L);
        } else {
            // UTF-8多字节，检查是否标识符字符
            int b;
            uint32_t cp = utf8_decode(L->src + L->pos, &b);
            if (!utf8_is_ident_char(cp)) break;
            // 时间单位边界检查：只有当已读取部分全是ASCII时才拆分
            size_t cur_len = L->pos - start;
            if (!has_non_ascii && cur_len > 0 && is_time_unit_boundary(L->src + L->pos, L->end - L->pos)) {
                break;
            }
            has_non_ascii = 1;
            for (int i = 0; i < b; i++) advance_char(L);
        }
    }
    size_t raw_len = L->pos - start;
    // 防御：如果 raw_len=0（无效 UTF-8 字符如 BOM、非常规码点），advance_char 跳过避免无限循环
    if (raw_len == 0) {
        error_at(L->line, L->col, "无效字符 (0x%02X)", (unsigned char)L->src[L->pos]);
        advance_char(L);
        L->bad_char = 1;
        return t;
    }
    // 检查是否是Windows路径 (IDENT:\...)
    // 如 W:\date\abc.txt — 标识符后跟:\则继续扫描整个路径
    if (raw_len > 0 && L->pos < L->end && L->src[L->pos] == ':' &&
        L->pos + 1 < L->end && L->src[L->pos+1] == '\\') {
        while (L->pos < L->end) {
            unsigned char c = (unsigned char)L->src[L->pos];
            if (c == ':' || c == '\\' || c == '/' || c == '.' ||
                atl_isalnum(c) || c == '_' || c == '-') {
                advance_char(L);
            } else {
                break;
            }
        }
        raw_len = L->pos - start;
        // 作为IDENT返回（路径字符串）
        t.type = TOK_IDENT;
        t.sval = atl_strndup(L->src + start, raw_len);
        t.start = L->src + start;
        t.length = (int)raw_len;
        return t;
    }
    const char* raw = L->src + start;
    // 最长关键字前缀匹配
    TokenType kw_type;
    int kw_len = match_keyword(raw, raw_len, &kw_type);
    if (kw_len > 0) {
        // 匹配到关键字
        t.type = kw_type;
        t.start = raw;
        t.length = kw_len;
        if ((size_t)kw_len < raw_len) {
            L->col = t.col + (int)utf8_char_count_n(L->src + start, (size_t)kw_len);
            L->pos = start + kw_len;
        }
        return t;
    }
    // 标识符
    t.type = TOK_IDENT;
    t.start = raw;
    t.length = (int)raw_len;
    t.sval = atl_strndup(raw, raw_len);
    return t;
}

// 读取运算符
static Token read_operator(Lexer* L) {
    Token t = {0};
    t.line = L->line; t.col = L->col;
    t.start = L->src + L->pos;
    char c = L->src[L->pos];
    char c2 = (L->pos + 1 < L->end) ? L->src[L->pos+1] : 0;
    // 两字符运算符
    if (c == '<' && c2 == '<') { t.type = TOK_SHL; t.length = 2; advance_char(L); advance_char(L); return t; }
    if (c == '>' && c2 == '>') { t.type = TOK_SHR; t.length = 2; advance_char(L); advance_char(L); return t; }
    if (c == '=' && c2 == '=') { t.type = TOK_EQ; t.length = 2; advance_char(L); advance_char(L); return t; }
    if (c == '!' && c2 == '=') { t.type = TOK_NE; t.length = 2; advance_char(L); advance_char(L); return t; }
    if (c == '>' && c2 == '=') { t.type = TOK_GE; t.length = 2; advance_char(L); advance_char(L); return t; }
    if (c == '<' && c2 == '=') { t.type = TOK_LE; t.length = 2; advance_char(L); advance_char(L); return t; }
    if (c == '&' && c2 == '&') { t.type = TOK_AND; t.length = 2; advance_char(L); advance_char(L); return t; }
    if (c == '|' && c2 == '|') { t.type = TOK_OR; t.length = 2; advance_char(L); advance_char(L); return t; }
    if (c == '+' && c2 == '=') { t.type = TOK_PLUSEQ; t.length = 2; advance_char(L); advance_char(L); return t; }
    if (c == '-' && c2 == '=') { t.type = TOK_MINUSEQ; t.length = 2; advance_char(L); advance_char(L); return t; }
    if (c == '+' && c2 == '+') { t.type = TOK_INC; t.length = 2; advance_char(L); advance_char(L); return t; }
    if (c == '-' && c2 == '-') { t.type = TOK_DEC; t.length = 2; advance_char(L); advance_char(L); return t; }
    if (c == '?' && c2 == '.') { t.type = TOK_OPT_ACCESS; t.length = 2; advance_char(L); advance_char(L); return t; }
    // 单字符
    static const struct { char ch; TokenType tt; } singles[] = {
        {'+', TOK_PLUS}, {'-', TOK_MINUS}, {'*', TOK_STAR}, {'/', TOK_SLASH},
        {'%', TOK_PERCENT}, {'>', TOK_GT}, {'<', TOK_LT}, {'=', TOK_ASSIGN},
        {'!', TOK_NOT}, {'&', TOK_AMP}, {'.', TOK_DOT}, {',', TOK_COMMA},
        {';', TOK_SEMI}, {':', TOK_COLON}, {'(', TOK_LPAREN}, {')', TOK_RPAREN},
        {'{', TOK_LBRACE}, {'}', TOK_RBRACE}, {'[', TOK_LBRACKET}, {']', TOK_RBRACKET},
        {'|', TOK_BOR}, {'^', TOK_BXOR},
        {'\\', TOK_BACKSLASH},  // 裸反斜杠
        {'~', TOK_TILDE}, {0, 0}
    };
    for (int i = 0; singles[i].ch; i++) {
        if (c == singles[i].ch) {
            t.type = singles[i].tt;
            t.length = 1;
            advance_char(L);
            return t;
        }
    }
    error_at(L->line, L->col, "未知字符 '%c' (0x%02X)", c, (unsigned char)c);
    advance_char(L);
    L->bad_char = 1;
    return t;
}

void lexer_next(Lexer* L) {
    if (L->has_peek) {
        L->cur = L->peek;
        L->has_peek = 0;
        return;
    }
    for (;;) {
        skip_ws(L);
        memset(&L->cur, 0, sizeof(Token));
        L->bad_char = 0;
        if (L->pos >= L->end) {
            L->cur.type = TOK_EOF;
            L->cur.line = L->line;
            L->cur.col = L->col;
            return;
        }
        unsigned char c = (unsigned char)L->src[L->pos];
        if (c == '"') { L->cur = read_string(L); return; }
        if (atl_isdigit(c)) { L->cur = read_number(L); return; }
        if (c == '_' || atl_isalpha(c) || c >= 0x80) {
            L->cur = read_ident_or_kw(L);
            if (L->bad_char) continue;
            return;
        }
        L->cur = read_operator(L);
        if (L->bad_char) continue;
        return;
    }
}

Token lexer_peek(Lexer* L) {
    if (L->has_peek) return L->peek;
    Token saved_cur = L->cur;
    lexer_next(L);
    L->peek = L->cur;
    L->cur = saved_cur;
    L->has_peek = 1;
    return L->peek;
}

const char* tok_text(Token* t) {
    static char buf[64];
    if (t->sval) return t->sval;
    if (t->start && t->length > 0) {
        int n = t->length < 63 ? t->length : 63;
        atl_memcpy(buf, t->start, n);
        buf[n] = 0;
        return buf;
    }
    return "";
}

const char* tok_type_name(TokenType t) {
    switch (t) {
        case TOK_EOF: return "EOF";
        case TOK_INT: return "INT";
        case TOK_FLOAT: return "FLOAT";
        case TOK_STRING: return "STRING";
        case TOK_TRUE: return "TRUE";
        case TOK_FALSE: return "FALSE";
        case TOK_NULL: return "NULL";
        case TOK_IDENT: return "IDENT";
        case TOK_SET: return "设";
        case TOK_EXIST: return "存在";
        case TOK_IF: return "如果";
        case TOK_ELIF: return "又如果";
        case TOK_ELSE: return "否则";
        case TOK_SELECT: return "选择";
        case TOK_CASE: return "情况";
        case TOK_DEFAULT: return "默认";
        case TOK_BREAK: return "跳出";
        case TOK_CONTINUE: return "继续";
        case TOK_LOOP: return "循环";
        case TOK_RETURN: return "返回值";
        case TOK_DECLARE: return "声明";
        case TOK_CTOR: return "构造";
        case TOK_FUNC: return "函数";
        case TOK_CLASS: return "类";
        case TOK_EXTENDS: return "继承";
        case TOK_CREATE: return "创建";
        case TOK_PUBLIC: return "公开";
        case TOK_PRIVATE: return "私有";
        case TOK_PROTECTED: return "受保护的";
        case TOK_LIST: return "列表";
        case TOK_ARRAY: return "数组";
        case TOK_GROUP: return "组集";
        case TOK_PACKAGE: return "包";
        case TOK_ENUM_KW: return "Token类型";
        case TOK_STRUCT_KW: return "Token结构";
        case TOK_LISTEN: return "监听";
        case TOK_GAMES: return "games";
        case TOK_WHEN: return "当";
        case TOK_SHOW: return "显示";
        case TOK_REF: return "引用";
        case TOK_ASM: return "汇编";
        case TOK_HOOK: return "创建引子";
        case TOK_READFILE: return "读取文件";
        case TOK_TIME_KW: return "时间";
        case TOK_WAIT: return "等待";
        case TOK_SEC: return "秒";
        case TOK_MIN: return "分";
        case TOK_HOUR: return "时";
        case TOK_END: return "end";
        case TOK_DESTROY: return "销毁";
        case TOK_THROW: return "抛出";
        case TOK_TRY: return "尝试";
        case TOK_CATCH: return "捕获";
        case TOK_FINALLY: return "最终";
        case TOK_CONST: return "固定";
        case TOK_INTERFACE: return "接口";
        case TOK_IMPLEMENTS: return "实现";
        case TOK_STATIC: return "静态";
        case TOK_UNTIL: return "直到";
        case TOK_PLUS: return "+";
        case TOK_MINUS: return "-";
        case TOK_STAR: return "*";
        case TOK_SLASH: return "/";
        case TOK_PERCENT: return "%";
        case TOK_EQ: return "==";
        case TOK_NE: return "!=";
        case TOK_GT: return ">";
        case TOK_LT: return "<";
        case TOK_GE: return ">=";
        case TOK_LE: return "<=";
        case TOK_AND: return "&&";
        case TOK_OR: return "||";
        case TOK_NOT: return "!";
        case TOK_ASSIGN: return "=";
        case TOK_PLUSEQ: return "+=";
        case TOK_MINUSEQ: return "-=";
        case TOK_INC: return "++";
        case TOK_DEC: return "--";
        case TOK_AMP: return "&";
        case TOK_DOT: return ".";
        case TOK_OPT_ACCESS: return "?.";
        case TOK_COMMA: return ",";
        case TOK_SEMI: return ";";
        case TOK_COLON: return ":";
        case TOK_BACKSLASH: return "\\";
        case TOK_LPAREN: return "(";
        case TOK_RPAREN: return ")";
        case TOK_LBRACE: return "{";
        case TOK_RBRACE: return "}";
        case TOK_LBRACKET: return "[";
        case TOK_RBRACKET: return "]";
        case TOK_SHL: return "<<";
        case TOK_TILDE: return "~";
        case TOK_BAND: return "&";
        case TOK_BOR: return "|";
        case TOK_BXOR: return "^";
        case TOK_SHR: return ">>";
    }
    return "?";
}
