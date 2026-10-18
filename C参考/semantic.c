#include "semantic.h"
#include "lexer.h"
#include "atl_lib.h"

Vec g_sem_classes;
Vec g_sem_funcs;
Vec g_sem_hooks;
Vec g_sem_lambdas;
Vec g_sem_globals;
Vec g_sem_global_decls;
Vec g_sem_global_consts;
Vec g_sem_entries;
Vec g_top_exprs;
SemFunc g_top_func;
Vec g_field_inits;

CompilerOptions g_opt = {0, 0, 0};

static int g_next_id = 1;
static int g_suppress_var_warn = 0;

typedef struct SemCtx SemCtx;
static SemNode* sem_new_node(int kind);
static SemNode* sem_new_node2(int kind, int offset);
void sem_analyze_func(AstNode* func, SemClass* owner_cls);
void sem_analyze_func_sm(AstNode* func, SemClass* owner_cls, SemMethod* sm);
static void resolve_node(AstNode* node, SemCtx* ctx);

static SemNode* sem_new_node(int kind) {
    SemNode* n = (SemNode*)calloc(1, sizeof(SemNode));
    n->kind = kind;
    return n;
}
static SemNode* sem_new_node2(int kind, int offset) {
    SemNode* n = sem_new_node(kind);
    n->offset = offset;
    return n;
}

SemClass* sem_find_class(const char* name) {
    if (!name) return NULL;
    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* c = (SemClass*)g_sem_classes.data[i];
        if (c->name && strcmp(c->name, name) == 0) return c;
    }
    return NULL;
}

SemClass* sem_resolve_class_name(const char* name) {
    if (!name) return NULL;

    SemClass* c = sem_find_class(name);
    if (c) return c;

    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* cl = (SemClass*)g_sem_classes.data[i];
        if (cl->pkg_name) {
            char buf[256];
            snprintf(buf, sizeof buf, "%s.%s", cl->pkg_name, cl->name);
            if (strcmp(buf, name) == 0) return cl;
        }
    }
    return NULL;
}

int sem_find_field(SemClass* cls, const char* name) {
    if (!cls || !name) return -1;
    for (size_t i = 0; i < cls->fields.len; i++) {
        char* fn = (char*)cls->fields.data[i];
        if (fn && strcmp(fn, name) == 0) return (int)i;
    }
    return -1;
}

SemClass* sem_find_field_type(SemClass* cls, int fi) {
    if (!cls || fi < 0 || fi >= (int)cls->field_types.len) return NULL;
    return (SemClass*)cls->field_types.data[fi];
}

void sem_set_field_type(SemClass* cls, int fi, SemClass* type_cls) {
    if (!cls || fi < 0) return;

    while ((int)cls->field_types.len <= fi) {
        vec_push(&cls->field_types, NULL);
    }
    cls->field_types.data[fi] = type_cls;
}

SemMethod* sem_find_method(SemClass* cls, const char* name) {
    if (!cls || !name) return NULL;

    for (size_t i = 0; i < cls->methods.len; i++) {
        SemMethod* m = (SemMethod*)cls->methods.data[i];
        if (m->name && strcmp(m->name, name) == 0) return m;
    }

    if (cls->parent_cls) return sem_find_method(cls->parent_cls, name);
    return NULL;
}

SemMethod* sem_find_topfunc(const char* name) {
    if (!name) return NULL;
    for (size_t i = 0; i < g_sem_funcs.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
        if (m->name && strcmp(m->name, name) == 0) return m;
    }
    return NULL;
}

SemMethod* sem_find_hook(const char* name) {
    if (!name) return NULL;
    for (size_t i = 0; i < g_sem_hooks.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_hooks.data[i];
        if (m->name && strcmp(m->name, name) == 0) return m;
    }
    return NULL;
}

int sem_find_global(const char* name) {
    if (!name) return -1;
    for (size_t i = 0; i < g_sem_globals.len; i++) {
        char* gn = (char*)g_sem_globals.data[i];
        if (gn && strcmp(gn, name) == 0) return (int)i + 1;
    }
    return -1;
}

static int sem_global_is_const(int gi) {
    if (gi <= 0 || (size_t)gi > g_sem_global_consts.len) return 0;
    return (intptr_t)g_sem_global_consts.data[gi - 1];
}

typedef struct { char* cls; char* field; int access; } FieldAccessEntry;
static Vec g_field_access;

static void sem_register_field_access(const char* cls, const char* field, int access) {
    FieldAccessEntry* e = (FieldAccessEntry*)calloc(1, sizeof(*e));
    e->cls = atl_strdup(cls);
    e->field = atl_strdup(field);
    e->access = access;
    vec_push(&g_field_access, e);
}

static int sem_field_access_of(SemClass* cls, const char* field) {
    if (!cls || !field) return ACCESS_PUBLIC;
    SemClass* cur = cls;
    while (cur) {
        for (size_t i = 0; i < g_field_access.len; i++) {
            FieldAccessEntry* e = (FieldAccessEntry*)g_field_access.data[i];
            if (e && strcmp(e->cls, cur->name) == 0 && strcmp(e->field, field) == 0)
                return e->access;
        }
        cur = cur->parent_cls;
    }
    return ACCESS_PUBLIC;
}

static int sem_check_member_access(SemClass* target, const char* member, SemClass* cur_cls, int line, int col) {
    if (!target || !member) return 1;
    if (target == cur_cls) return 1;
    int access = ACCESS_PUBLIC;
    SemMethod* m = sem_find_method(target, member);
    if (m) {
        access = m->access;
    } else {
        access = sem_field_access_of(target, member);
    }
    if (access == ACCESS_PUBLIC) return 1;
    if (access == ACCESS_PROTECTED && cur_cls) {

        for (SemClass* p = cur_cls->parent_cls; p; p = p->parent_cls) {
            if (p == target) return 1;
        }
    }
    const char* kind = (access == ACCESS_PRIVATE) ? "私有" : "受保护";
    const char* what = m ? "方法" : "字段";
    error_at(line, col, "不能访问类「%s」的%s%s「%s」（当前上下文%s）",
             target->name, kind, what, member, cur_cls ? cur_cls->name : "顶层");
    return 0;
}

static int sem_check_method_call(SemMethod* m, SemClass* cur_cls, int line, int col) {
    if (!m || !m->owner) return 1;
    return sem_check_member_access(m->owner, m->name, cur_cls, line, col);
}

static SemClass* collect_class(AstNode* node, char* pkg_name) {
    SemClass* c = (SemClass*)calloc(1, sizeof(SemClass));
    c->name = atl_strdup(node->cls_name);
    c->parent = node->cls_parent ? atl_strdup(node->cls_parent) : NULL;
    c->id = g_next_id++;
    c->pkg_name = pkg_name ? atl_strdup(pkg_name) : NULL;
    vec_init(&c->fields);
    vec_init(&c->field_types);
    vec_init(&c->methods);
    vec_init(&c->static_fields);
    vec_init(&c->implements);

    if (node->cls_implements.len > 0) {
        for (size_t ii = 0; ii < node->cls_implements.len; ii++) {
            vec_push(&c->implements, atl_strdup((char*)node->cls_implements.data[ii]));
        }
    }

    int cur_access = ACCESS_PRIVATE;

    for (size_t i = 0; i < node->cls_members.len; i++) {
        AstNode* m = (AstNode*)node->cls_members.data[i];
        if (m->type == AST_ACCESS_LABEL) {
            cur_access = m->access_kind;
            continue;
        }
        if (m->type == AST_FUNC) {
            SemMethod* sm = (SemMethod*)calloc(1, sizeof(SemMethod));
            sm->name = atl_strdup(m->fn_name);
            sm->is_ctor = m->is_ctor;
            sm->owner = c;
            sm->func = m;
            sm->nparams = (int)m->fn_params.len;
            sm->id = g_next_id++;
            sm->kind = 0;
            sm->access = cur_access;
            if (cur_access == ACCESS_STATIC) {
                sm->is_static = 1;
                sm->access = ACCESS_PUBLIC;
            }
            sm->vararg = m->fn_vararg;
            vec_init(&sm->param_defaults);
            for (size_t pd = 0; pd < m->fn_param_defaults.len; pd++) {
                vec_push(&sm->param_defaults, m->fn_param_defaults.data[pd]);
            }
            vec_push(&c->methods, sm);
        } else if (m->type == AST_VARDECL) {

            for (size_t j = 0; j < m->var_names.len; j++) {
                char* fn = (char*)m->var_names.data[j];
                if (cur_access == ACCESS_STATIC) {

                    vec_push(&c->static_fields, atl_strdup(fn));
                    sem_register_field_access(c->name, fn, ACCESS_PUBLIC);

                    if (j < m->var_inits.len) {
                        AstNode* init = (AstNode*)m->var_inits.data[j];
                        if (init) {
                            FieldInitEntry* e = (FieldInitEntry*)calloc(1, sizeof(*e));
                            e->cls = atl_strdup(c->name);
                            e->field = atl_strdup(fn);
                            e->init = init;
                            e->is_static = 1;
                            vec_push(&g_field_inits, e);
                        }
                    }
                    continue;
                }
                vec_push(&c->fields, atl_strdup(fn));
                sem_register_field_access(c->name, fn, cur_access);

                if (j < m->var_inits.len) {
                    AstNode* init = (AstNode*)m->var_inits.data[j];
                    if (init) {
                        FieldInitEntry* e = (FieldInitEntry*)calloc(1, sizeof(*e));
                        e->cls = atl_strdup(c->name);
                        e->field = atl_strdup(fn);
                        e->init = init;
                        vec_push(&g_field_inits, e);
                    }
                }
            }
        } else if (m->type == AST_LIST_DECL || m->type == AST_ARRAY_DECL || m->type == AST_GROUP_DECL) {

            if (m->sval) {
                if (cur_access == ACCESS_STATIC) {
                    vec_push(&c->static_fields, atl_strdup(m->sval));
                    sem_register_field_access(c->name, m->sval, ACCESS_PUBLIC);
                    if (m->arr_init) {
                        FieldInitEntry* e = (FieldInitEntry*)calloc(1, sizeof(*e));
                        e->cls = atl_strdup(c->name);
                        e->field = atl_strdup(m->sval);
                        e->init = m->arr_init;
                        e->is_static = 1;
                        vec_push(&g_field_inits, e);
                    }
                    continue;
                }
                vec_push(&c->fields, atl_strdup(m->sval));
                sem_register_field_access(c->name, m->sval, cur_access);
                if (m->arr_init) {
                    FieldInitEntry* e = (FieldInitEntry*)calloc(1, sizeof(*e));
                    e->cls = atl_strdup(c->name);
                    e->field = atl_strdup(m->sval);
                    e->init = m->arr_init;
                    vec_push(&g_field_inits, e);
                }
            }
        } else if (m->type == AST_CLASS) {

            SemClass* inner = collect_class(m, pkg_name);
            vec_push(&g_sem_classes, inner);
        }
    }
    c->nfields = (int)c->fields.len;
    return c;
}

static char* flatten_name_chain(AstNode* obj) {
    if (!obj) return NULL;
    if (obj->type == AST_VAR) return atl_strdup(obj->sval);
    if (obj->type == AST_MEMBER) {
        char* base = flatten_name_chain(obj->obj);
        if (!base) return NULL;
        size_t bl = strlen(base);
        const char* mem = obj->member ? obj->member : "";
        size_t ml = strlen(mem);
        char* r = (char*)malloc(bl + ml + 2);
        memcpy(r, base, bl);
        r[bl] = '.';
        memcpy(r + bl + 1, mem, ml);
        r[bl + 1 + ml] = '\0';
        free(base);
        return r;
    }
    return NULL;
}

static void collect_package(AstNode* node) {
    char* pkg_name = node->pkg_name;

    int cur_access = ACCESS_PUBLIC;
    for (size_t i = 0; i < node->pkg_members.len; i++) {
        AstNode* m = (AstNode*)node->pkg_members.data[i];
        if (m->type == AST_ACCESS_LABEL) {
            cur_access = m->access_kind;
            continue;
        }
        if (m->type == AST_CLASS) {
            SemClass* c = collect_class(m, pkg_name);
            c->access = cur_access;
            vec_push(&g_sem_classes, c);
        } else if (m->type == AST_FUNC) {
            SemMethod* sm = (SemMethod*)calloc(1, sizeof(SemMethod));
            sm->name = atl_strdup(m->fn_name);
            sm->owner = NULL;
            sm->func = m;
            sm->nparams = (int)m->fn_params.len;
            sm->id = g_next_id++;
            sm->kind = 1;
            sm->access = cur_access;
            sm->pkg_name = atl_strdup(pkg_name);

            char buf[256];
            snprintf(buf, sizeof buf, "%s.%s", pkg_name, m->fn_name);
            free(sm->name);
            sm->name = atl_strdup(buf);
            vec_push(&g_sem_funcs, sm);
        } else if (m->type == AST_HOOK) {

            SemMethod* sm = (SemMethod*)calloc(1, sizeof(SemMethod));
            char buf[256];
            snprintf(buf, sizeof buf, "%s.%s", pkg_name, m->hk_name);
            sm->name = atl_strdup(buf);
            sm->owner = NULL;
            sm->func = m;
            sm->nparams = (int)m->hk_param_types.len;
            sm->id = g_next_id++;
            sm->kind = 2;
            sm->pkg_name = atl_strdup(pkg_name);
            vec_push(&g_sem_hooks, sm);
        } else if (m->type == AST_VARDECL) {

            for (size_t j = 0; j < m->var_names.len; j++) {
                char* vn = (char*)m->var_names.data[j];
                char buf[256];
                snprintf(buf, sizeof buf, "%s.%s", pkg_name, vn);
                free(vn);
                m->var_names.data[j] = atl_strdup(buf);
                vec_push(&g_sem_globals, atl_strdup(buf));
                vec_push(&g_sem_global_consts, (void*)(intptr_t)(m->is_const ? 1 : 0));
            }
            vec_push(&g_sem_global_decls, m);
        } else if (m->type == AST_PACKAGE) {

            char full[512];
            snprintf(full, sizeof full, "%s.%s", pkg_name ? pkg_name : "", m->pkg_name ? m->pkg_name : "");
            free(m->pkg_name);
            m->pkg_name = atl_strdup(full);
            collect_package(m);
        } else {

            warn_at(m->line, m->col, "包「%s」内不支持的成员类型，已忽略", pkg_name ? pkg_name : "?");
        }
    }
}

static void collect_decl(AstNode* node) {
    switch (node->type) {
        case AST_CLASS: {
            SemClass* c = collect_class(node, NULL);
            vec_push(&g_sem_classes, c);
            break;
        }
        case AST_INTERFACE: {

            SemClass* c = (SemClass*)calloc(1, sizeof(SemClass));
            c->name = atl_strdup(node->cls_name);
            c->parent = node->if_parent ? atl_strdup(node->if_parent) : NULL;
            c->id = g_next_id++;
            c->pkg_name = NULL;
            c->is_interface = 1;
            vec_init(&c->fields);
            vec_init(&c->field_types);
            vec_init(&c->methods);
            vec_init(&c->enum_vals);
            vec_init(&c->static_fields);
            vec_init(&c->implements);

            for (size_t i = 0; i < node->if_methods.len; i++) {
                AstNode* m = (AstNode*)node->if_methods.data[i];
                SemMethod* sm = (SemMethod*)calloc(1, sizeof(SemMethod));
                sm->name = atl_strdup(m->fn_name);
                sm->is_ctor = 0;
                sm->owner = c;
                sm->func = m;
                sm->nparams = (int)m->fn_params.len;
                sm->id = g_next_id++;
                sm->kind = 0;
                sm->access = ACCESS_PUBLIC;
                sm->vararg = m->fn_vararg;
                vec_init(&sm->param_defaults);
                for (size_t pd = 0; pd < m->fn_param_defaults.len; pd++) {
                    vec_push(&sm->param_defaults, m->fn_param_defaults.data[pd]);
                }
                vec_push(&c->methods, sm);
            }
            vec_push(&g_sem_classes, c);
            break;
        }
        case AST_FUNC: {

            SemMethod* sm = (SemMethod*)calloc(1, sizeof(SemMethod));
            sm->name = atl_strdup(node->fn_name);
            sm->owner = NULL;
            sm->func = node;
            sm->nparams = (int)node->fn_params.len;
            sm->id = g_next_id++;
            sm->kind = 1;
            sm->vararg = node->fn_vararg;
            vec_init(&sm->param_defaults);
            for (size_t pd = 0; pd < node->fn_param_defaults.len; pd++) {
                vec_push(&sm->param_defaults, node->fn_param_defaults.data[pd]);
            }
            vec_push(&g_sem_funcs, sm);
            break;
        }
        case AST_HOOK: {
            SemMethod* sm = (SemMethod*)calloc(1, sizeof(SemMethod));
            sm->name = atl_strdup(node->hk_name);
            sm->owner = NULL;
            sm->func = node;
            sm->nparams = (int)node->hk_param_types.len;
            sm->id = g_next_id++;
            sm->kind = 2;
            vec_push(&g_sem_hooks, sm);
            break;
        }
        case AST_PACKAGE:
            collect_package(node);
            break;
        case AST_VARDECL: {

            for (size_t j = 0; j < node->var_names.len; j++) {
                char* vn = (char*)node->var_names.data[j];
                vec_push(&g_sem_globals, atl_strdup(vn));
                vec_push(&g_sem_global_consts, (void*)(intptr_t)(node->is_const ? 1 : 0));
            }

            vec_push(&g_sem_global_decls, node);
            break;
        }
        case AST_ENUM: {

            SemClass* c = (SemClass*)calloc(1, sizeof(SemClass));
            c->name = atl_strdup(node->enum_name);
            c->id = g_next_id++;
            vec_init(&c->fields);
            vec_init(&c->field_types);
            vec_init(&c->methods);
            vec_init(&c->enum_vals);

            for (size_t i = 0; i < node->enum_members.len; i++) {
                vec_push(&c->enum_vals, atl_strdup((char*)node->enum_members.data[i]));
            }
            c->nfields = 0;
            vec_push(&g_sem_classes, c);
            break;
        }
        case AST_STRUCT: {

            SemClass* c = (SemClass*)calloc(1, sizeof(SemClass));
            c->name = atl_strdup(node->struct_name);
            c->id = g_next_id++;
            vec_init(&c->fields);
            vec_init(&c->field_types);
            vec_init(&c->methods);
            for (size_t i = 0; i < node->struct_fields.len; i++) {
                char* fn = (char*)node->struct_fields.data[i];
                vec_push(&c->fields, atl_strdup(fn));
            }
            c->nfields = (int)c->fields.len;
            vec_push(&g_sem_classes, c);
            break;
        }
        case AST_EXPRSTMT: {

            int is_entry_expr = 0;
            if (node->operand && node->operand->type == AST_METHODCALL) {
                const char* mn = node->operand->method_name;
                if (mn && strlen(mn) >= 6 &&
                    (strncmp(mn, "测试", 6) == 0 || strncmp(mn, "运行", 6) == 0)) {

                    AstNode* oc = node->operand->obj;
                    while (oc) {
                        if (oc->type == AST_METHODCALL || oc->type == AST_MEMBER || oc->type == AST_INDEX) {
                            oc = oc->obj;
                        } else if (oc->type == AST_CALL) {
                            oc = oc->callee;
                        } else {
                            break;
                        }
                    }
                    if (oc && oc->type == AST_VAR && oc->sval) {
                        SemClass* c2 = sem_find_class(oc->sval);
                        if (c2) is_entry_expr = 1;
                    }
                }
            }
            if (!is_entry_expr) vec_push(&g_top_exprs, node);
            break;
        }
        case AST_ASSIGN: {

            if (node->lhs && node->lhs->type == AST_VAR && node->lhs->sval &&
                node->rhs && node->rhs->type == AST_NEW) {
                AstNode* vd = ast_new(AST_VARDECL, node->line, node->col);
                vec_push(&vd->var_names, atl_strdup(node->lhs->sval));
                vec_push(&vd->var_inits, node->rhs);
                vec_push(&g_sem_globals, atl_strdup(node->lhs->sval));
                vec_push(&g_sem_global_consts, (void*)(intptr_t)0);
                vec_push(&g_sem_global_decls, vd);
            } else {
                vec_push(&g_top_exprs, node);
            }
            break;
        }
        case AST_IF:
        case AST_LOOP:
        case AST_SELECT:

            vec_push(&g_top_exprs, node);
            break;
        case AST_LISTEN_EVENT:

            vec_push(&g_top_exprs, node);
            break;
        case AST_WHEN:

            vec_push(&g_top_exprs, node);
            break;
        default:
            break;
    }
}

static void resolve_inheritance(void) {

    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* c = (SemClass*)g_sem_classes.data[i];
        if (c->parent) {
            c->parent_cls = sem_find_class(c->parent);
            if (!c->parent_cls) {
                error_at(0, 0, "继承的父类 '%s' 不存在（类 %s）", c->parent, c->name);
            }
        }
    }

    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* c = (SemClass*)g_sem_classes.data[i];
        SemClass* p = c->parent_cls;
        int depth = 0;
        while (p) {
            if (p == c) {
                error_at(0, 0, "类 '%s' 存在循环继承", c->name);
                c->parent_cls = NULL;
                break;
            }
            p = p->parent_cls;
            if (++depth > 1024) { error_at(0, 0, "类 '%s' 继承链过长", c->name); break; }
        }
    }

    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* c = (SemClass*)g_sem_classes.data[i];
        if (c->parent_cls && c->parent_cls->nfields >= 0) {

        }
    }

    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* c = (SemClass*)g_sem_classes.data[i];
        if (c->parent_cls) {

            Vec all_fields; vec_init(&all_fields);
            SemClass* p = c->parent_cls;
            while (p) {

                Vec tmp; vec_init(&tmp);
                SemClass* pp = p;
                while (pp) {

                    for (int k = (int)pp->fields.len - 1; k >= 0; k--) {

                    }
                    pp = pp->parent_cls;
                }

                for (size_t j = 0; j < p->fields.len; j++) {
                    char* fn = (char*)p->fields.data[j];

                    int found = 0;
                    for (size_t k = 0; k < all_fields.len; k++) {
                        if (strcmp((char*)all_fields.data[k], fn) == 0) { found = 1; break; }
                    }
                    if (!found) vec_push(&all_fields, atl_strdup(fn));
                }
                p = p->parent_cls;
            }

            Vec new_fields; vec_init(&new_fields);
            for (size_t j = 0; j < all_fields.len; j++) {
                vec_push(&new_fields, all_fields.data[j]);
            }
            for (size_t j = 0; j < c->fields.len; j++) {
                char* fn = (char*)c->fields.data[j];
                int found = 0;
                for (size_t k = 0; k < new_fields.len; k++) {
                    if (strcmp((char*)new_fields.data[k], fn) == 0) { found = 1; break; }
                }
                if (!found) vec_push(&new_fields, fn);
            }
            c->fields = new_fields;
            c->nfields = (int)c->fields.len;
        }
    }
}

static void check_interfaces(void) {

    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* c = (SemClass*)g_sem_classes.data[i];
        if (!c->is_interface || !c->parent) continue;
        SemClass* pi = sem_find_class(c->parent);
        if (!pi) {
            error_at(0, 0, "接口继承的父接口 '%s' 不存在（接口 %s）", c->parent, c->name);
            continue;
        }
        if (!pi->is_interface) {
            error_at(0, 0, "接口 %s 只能继承接口，'%s' 不是接口", c->name, c->parent);
            continue;
        }

        for (size_t j = 0; j < pi->methods.len; j++) {
            SemMethod* pm = (SemMethod*)pi->methods.data[j];
            int found = 0;
            for (size_t k = 0; k < c->methods.len; k++) {
                SemMethod* cm = (SemMethod*)c->methods.data[k];
                if (strcmp(cm->name, pm->name) == 0) { found = 1; break; }
            }
            if (!found) vec_push(&c->methods, pm);
        }
    }

    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* c = (SemClass*)g_sem_classes.data[i];
        if (c->is_interface || c->implements.len == 0) continue;
        for (size_t j = 0; j < c->implements.len; j++) {
            const char* iname = (char*)c->implements.data[j];
            SemClass* ic = sem_find_class(iname);
            if (!ic) {
                error_at(0, 0, "类 %s 实现的接口 '%s' 不存在", c->name, iname);
                continue;
            }
            if (!ic->is_interface) {
                error_at(0, 0, "'%s' 不是接口，类 %s 不能实现它", iname, c->name);
                continue;
            }
            for (size_t k = 0; k < ic->methods.len; k++) {
                SemMethod* im = (SemMethod*)ic->methods.data[k];
                SemMethod* found = sem_find_method(c, im->name);
                if (!found) {
                    error_at(0, 0, "类 %s 未实现接口 %s 的方法「%s」", c->name, iname, im->name);
                }
            }
        }
    }
}

struct SemCtx {
    SemFunc*  func;
    SemClass* cls;
};

static SemLocal* sem_find_local(SemFunc* f, const char* name) {
    if (!f || !name) return NULL;
    for (size_t i = 0; i < f->locals.len; i++) {
        SemLocal* l = (SemLocal*)f->locals.data[i];
        if (l->name && strcmp(l->name, name) == 0) return l;
    }

    static const char* numerals[10] = {"一","二","三","四","五","六","七","八","九","十"};
    if (strncmp(name, "参数", 6) == 0) {
        for (int k = 0; k < 10; k++) {
            if (strcmp(name + 6, numerals[k]) == 0) {
                char pname[32];
                snprintf(pname, sizeof pname, "参数%d", k + 1);
                for (size_t i = 0; i < f->locals.len; i++) {
                    SemLocal* l = (SemLocal*)f->locals.data[i];
                    if (l->name && strcmp(l->name, pname) == 0) return l;
                }
                return NULL;
            }
        }
    }
    return NULL;
}

static SemLocal* sem_add_local(SemFunc* f, const char* name) {
    SemLocal* l = (SemLocal*)calloc(1, sizeof(SemLocal));
    l->name = atl_strdup(name);

    vec_push(&f->locals, l);
    return l;
}

static SemClass* sem_find_local_type(SemFunc* f, const char* name) {
    if (!f || !name) return NULL;
    for (size_t i = 0; i < f->locals.len; i++) {
        SemLocal* l = (SemLocal*)f->locals.data[i];
        if (l->name && strcmp(l->name, name) == 0) return l->type_cls;
    }
    return NULL;
}

static Vec g_sem_global_types;

static SemClass* sem_find_global_type(const char* name) {
    if (!name) return NULL;
    for (size_t i = 0; i < g_sem_globals.len; i++) {
        char* gn = (char*)g_sem_globals.data[i];
        if (gn && strcmp(gn, name) == 0) {
            if (i < g_sem_global_types.len) {
                return (SemClass*)g_sem_global_types.data[i];
            }
            return NULL;
        }
    }
    return NULL;
}

static void sem_set_global_type(const char* name, SemClass* cls) {
    if (!name) return;
    for (size_t i = 0; i < g_sem_globals.len; i++) {
        char* gn = (char*)g_sem_globals.data[i];
        if (gn && strcmp(gn, name) == 0) {
            if (i < g_sem_global_types.len) {
                g_sem_global_types.data[i] = cls;
            } else {

                while (g_sem_global_types.len < i) {
                    vec_push(&g_sem_global_types, NULL);
                }
                vec_push(&g_sem_global_types, cls);
            }
            return;
        }
    }
}

static int lookup_builtin(const char* name) {
    if (!name) return 0;
    if (strcmp(name, "打印") == 0) return B_PRINT;
    if (strcmp(name, "错误打印") == 0) return B_ERRPRINT;
    if (strcmp(name, "输入") == 0) return B_INPUT;
    if (strcmp(name, "数值") == 0) return B_NUM;
    if (strcmp(name, "字符") == 0) return B_CHR;
    if (strcmp(name, "格式化") == 0) return B_FORMAT;
    if (strcmp(name, "毫秒时间") == 0) return B_MILLIS;
    if (strcmp(name, "微秒时间") == 0) return B_MICROS;
    if (strcmp(name, "创建") == 0) return B_FILE_CREATE;
    if (strcmp(name, "创建文件夹") == 0) return B_MKDIR;
    if (strcmp(name, "文件") == 0) return B_FILE_READ;
    if (strcmp(name, "打开文件") == 0) return B_FILE_OPEN;
    if (strcmp(name, "关闭文件") == 0) return B_FILE_CLOSE;
    if (strcmp(name, "写入文件") == 0) return B_FILE_WRITE;
    if (strcmp(name, "读取文件") == 0) return B_FILE_READ;
    if (strcmp(name, "二进制写入") == 0) return B_BIN_WRITE;
    if (strcmp(name, "字节读取") == 0) return B_BIN_READ;
    if (strcmp(name, "写入字节") == 0) return B_WRITE_BYTES;
    if (strcmp(name, "读取字节") == 0) return B_READ_BYTES;
    if (strcmp(name, "文件大小") == 0) return B_FILE_SIZE;
    if (strcmp(name, "字符串构建") == 0) return B_SB_BUILD;
    if (strcmp(name, "追加") == 0) return B_SB_APPEND;
    if (strcmp(name, "清空") == 0) return B_SB_CLEAR;
    if (strcmp(name, "监听") == 0) return B_LISTEN;
    if (strcmp(name, "games") == 0) return B_GAMES;
    if (strcmp(name, "分配") == 0) return B_MEM_ALLOC;
    if (strcmp(name, "释放") == 0) return B_MEM_FREE;
    if (strcmp(name, "再分配") == 0) return B_MEM_REALLOC;
    if (strcmp(name, "分配可执行内存") == 0) return B_MEM_ALLOC_EXEC;
    if (strcmp(name, "设为可执行") == 0) return B_MEM_SET_EXEC;
    if (strcmp(name, "码点") == 0) return B_CODEPOINT;
    if (strcmp(name, "整数") == 0) return B_TOINT;
    if (strcmp(name, "分割行") == 0) return B_SPLIT_LINES;
    if (strcmp(name, "内存报告") == 0) return B_MEM_REPORT;
    if (strcmp(name, "检索从") == 0) return B_FIND_FROM;
    if (strcmp(name, "字典获取") == 0) return B_DICT_GET;
    if (strcmp(name, "字典设置") == 0) return B_DICT_SET;
    if (strcmp(name, "浮点位数") == 0) return B_FP_BITS;
    return 0;
}

static int lookup_strmethod(const char* name) {
    if (!name) return 0;
    if (strcmp(name, "长度") == 0) return SM_LEN;
    if (strcmp(name, "包含") == 0) return SM_CONTAINS;
    if (strcmp(name, "子字符串") == 0) return SM_SUB;
    if (strcmp(name, "以开始") == 0) return SM_STARTS;
    if (strcmp(name, "以结束") == 0) return SM_ENDS;
    if (strcmp(name, "检索") == 0) return SM_FIND_COUNT;
    if (strcmp(name, "检索行") == 0) return SM_FIND_LINE;
    if (strcmp(name, "添加") == 0) return SM_LIST_ADD;
    if (strcmp(name, "字节") == 0) return SM_BYTE;
    if (strcmp(name, "字节子串") == 0) return SM_BYTE_SUB;

    if (strcmp(name, "大写") == 0) return SM_UPPER;
    if (strcmp(name, "小写") == 0) return SM_LOWER;
    if (strcmp(name, "替换") == 0) return SM_REPLACE;
    if (strcmp(name, "分割") == 0) return SM_SPLIT;
    if (strcmp(name, "去除空白") == 0) return SM_TRIM;
    if (strcmp(name, "重复") == 0) return SM_REPEAT;
    if (strcmp(name, "等值") == 0) return SM_EQUALS;

    if (strcmp(name, "删除") == 0) return SM_LIST_DELETE;
    if (strcmp(name, "清空") == 0) return SM_LIST_CLEAR;
    if (strcmp(name, "排序") == 0) return SM_LIST_SORT;
    if (strcmp(name, "反转") == 0) return SM_LIST_REVERSE;
    if (strcmp(name, "查找") == 0) return SM_LIST_FIND;
    if (strcmp(name, "个数") == 0) return SM_LIST_COUNT;
    if (strcmp(name, "存在键") == 0) return SM_DICT_HAS_KEY;
    if (strcmp(name, "删除键") == 0) return SM_DICT_DELETE_KEY;
    if (strcmp(name, "键列表") == 0) return SM_DICT_KEYS;
    if (strcmp(name, "值列表") == 0) return SM_DICT_VALUES;

    if (strcmp(name, "映射") == 0) return SM_LIST_MAP;
    if (strcmp(name, "过滤") == 0) return SM_LIST_FILTER;
    if (strcmp(name, "归并") == 0) return SM_LIST_REDUCE;
    return 0;
}

static int lookup_modcall(const char* mod, const char* method) {
    if (!mod || !method) return 0;

    if (strcmp(mod, "数学") == 0) {
        if (strcmp(method, "加") == 0) return MC_MATH_ADD;
        if (strcmp(method, "减") == 0) return MC_MATH_SUB;
        if (strcmp(method, "乘") == 0) return MC_MATH_MUL;
        if (strcmp(method, "除") == 0) return MC_MATH_DIV;
        if (strcmp(method, "绝对值") == 0) return MC_MATH_ABS;
        if (strcmp(method, "取整") == 0) return MC_MATH_FLOOR;
        if (strcmp(method, "取余") == 0) return MC_MATH_MOD;
        if (strcmp(method, "平均值") == 0) return MC_MATH_AVG;
        if (strcmp(method, "最大") == 0 || strcmp(method, "最大值") == 0) return MC_MATH_MAX;
        if (strcmp(method, "最小") == 0 || strcmp(method, "最小值") == 0) return MC_MATH_MIN;
    }

    if (strcmp(mod, "网络") == 0) {
        if (strcmp(method, "获取") == 0) return MC_NET_GET;
        if (strcmp(method, "提交") == 0) return MC_NET_POST;
        if (strcmp(method, "解析") == 0) return MC_NET_RESOLVE;
        if (strcmp(method, "延迟") == 0 || strcmp(method, "延时") == 0) return MC_NET_PING;
        if (strcmp(method, "检活") == 0) return MC_NET_ALIVE;
        if (strcmp(method, "获取文件") == 0) return MC_NET_GET_FILE;
    }

    if (strcmp(mod, "进程") == 0) {
        if (strcmp(method, "创建") == 0) return MC_PROC_CREATE;
        if (strcmp(method, "等待") == 0) return MC_PROC_WAIT;
        if (strcmp(method, "加入") == 0) return MC_PROC_JOIN;
        if (strcmp(method, "自身编号") == 0) return MC_THREAD_ID;
        if (strcmp(method, "自身") == 0) return MC_THREAD_ID;
    }

    if (strcmp(mod, "同步") == 0) {
        if (strcmp(method, "锁创建") == 0) return MC_SYNC_LOCK_CREATE;
        if (strcmp(method, "加锁") == 0 || strcmp(method, "锁获取") == 0) return MC_SYNC_LOCK;
        if (strcmp(method, "解锁") == 0 || strcmp(method, "锁释放") == 0) return MC_SYNC_UNLOCK;
    }

    if (strcmp(mod, "字符串构建") == 0) {
        if (strcmp(method, "追加") == 0) return MC_SB_APPEND;
        if (strcmp(method, "构建") == 0) return MC_SB_BUILD;
        if (strcmp(method, "清空") == 0) return MC_SB_CLEAR;
    }

    if (strcmp(mod, "原子") == 0) {
        if (strcmp(method, "增加") == 0) return MC_ATOMIC_INC;
        if (strcmp(method, "减少") == 0) return MC_ATOMIC_DEC;
    }

    if (strcmp(mod, "内存") == 0) {
        if (strcmp(method, "分配") == 0) return MC_MEM_ALLOC;
        if (strcmp(method, "释放") == 0) return MC_MEM_FREE;
        if (strcmp(method, "再分配") == 0) return MC_MEM_REALLOC;
        if (strcmp(method, "分配可执行内存") == 0) return MC_MEM_ALLOC_EXEC;
        if (strcmp(method, "分配可执行") == 0) return MC_MEM_ALLOC_EXEC;
        if (strcmp(method, "设为可执行") == 0) return MC_MEM_SET_EXEC;
        if (strcmp(method, "读字节") == 0) return MC_MEM_READBYTE;
        if (strcmp(method, "写字节") == 0) return MC_MEM_WRITEBYTE;
        if (strcmp(method, "执行") == 0) return MC_MEM_EXEC;
    }

    if (strcmp(mod, "系统") == 0) {
        if (strcmp(method, "执行") == 0) return MC_SYS_EXEC;
        if (strcmp(method, "获取函数") == 0) return MC_SYS_GETFN;
        if (strcmp(method, "调用") == 0) return MC_SYS_CALL;
        if (strcmp(method, "切换目录") == 0) return MC_SYS_CHDIR;
        if (strcmp(method, "获取目录") == 0) return MC_SYS_GETCWD;
    }

    if (strcmp(mod, "JSON") == 0 || strcmp(mod, "json") == 0) {
        if (strcmp(method, "解析") == 0) return MC_JSON_PARSE;
        if (strcmp(method, "序列化") == 0) return MC_JSON_SER;
    }

    if (strcmp(mod, "正则") == 0) {
        if (strcmp(method, "匹配") == 0) return MC_REGEX_MATCH;
    }

    if (strcmp(mod, "文件") == 0) {
        if (strcmp(method, "创建") == 0) return MC_FILE_CREATE;
        if (strcmp(method, "打开") == 0) return MC_FILE_OPEN;
        if (strcmp(method, "关闭") == 0) return MC_FILE_CLOSE;
        if (strcmp(method, "写入") == 0) return MC_FILE_WRITE;
        if (strcmp(method, "读取") == 0) return MC_FILE_READ;
        if (strcmp(method, "二进制写入") == 0) return MC_BIN_WRITE;
        if (strcmp(method, "字节读取") == 0) return MC_BIN_READ;
        if (strcmp(method, "遍历目录") == 0) return MC_FILE_LIST_DIR;
        if (strcmp(method, "删除") == 0) return MC_FILE_DELETE;
        if (strcmp(method, "删除目录") == 0) return MC_FILE_RMDIR;
        if (strcmp(method, "读入内存") == 0) return MC_FILE_LOAD_MEM;
        if (strcmp(method, "写入内存") == 0) return MC_FILE_SAVE_MEM;
    }

    if (strcmp(mod, "字符串") == 0) {
        if (strcmp(method, "从内存") == 0) return MC_STR_FROM_MEM;
        if (strcmp(method, "包含") == 0) return MC_STR_CONTAINS;
    }

    if (strcmp(mod, "引用") == 0) {
        if (strcmp(method, "模块导入") == 0) return MC_MOD_IMPORT;
        if (strcmp(method, "数学") == 0 || strcmp(method, "JSON") == 0 ||
            strcmp(method, "正则") == 0 || strcmp(method, "系统") == 0 ||
            strcmp(method, "文件") == 0 || strcmp(method, "字符串") == 0 ||
            strcmp(method, "网络") == 0 || strcmp(method, "进程") == 0 ||
            strcmp(method, "内存") == 0 || strcmp(method, "同步") == 0 ||
            strcmp(method, "原子") == 0 || strcmp(method, "时间") == 0 ||
            strcmp(method, "图形") == 0 || strcmp(method, "图像") == 0)
            return MC_MOD_IMPORT;
    }

    if (strcmp(mod, "图形") == 0) {

        if (strcmp(method, "窗口.创建") == 0) return MC_GFX_WIN_OPEN;
        if (strcmp(method, "窗口.关闭") == 0) return MC_GFX_WIN_CLOSE;
        if (strcmp(method, "窗口.标题") == 0) return MC_GFX_WIN_TITLE;
        if (strcmp(method, "窗口.大小") == 0) return MC_GFX_WIN_SIZE;
        if (strcmp(method, "窗口.全屏") == 0) return MC_GFX_WIN_FULLSCREEN;
        if (strcmp(method, "窗口.垂直同步") == 0) return MC_GFX_WIN_VSYNC;
        if (strcmp(method, "窗口.帧率") == 0) return MC_GFX_WIN_FPS;
        if (strcmp(method, "窗口") == 0) return MC_GFX_WIN_QUERY;

        if (strcmp(method, "设备.呈现") == 0) return MC_GFX_PRESENT;
        if (strcmp(method, "设备.清屏") == 0) return MC_GFX_CLEAR;
        if (strcmp(method, "设备.开始帧") == 0) return MC_GFX_BEGIN_FRAME;
        if (strcmp(method, "设备.结束帧") == 0) return MC_GFX_END_FRAME;

        if (strcmp(method, "绘制.像素") == 0) return MC_GFX_DRAW_PIXEL;
        if (strcmp(method, "绘制.线") == 0) return MC_GFX_DRAW_LINE;
        if (strcmp(method, "绘制.矩形") == 0) return MC_GFX_FILL_RECT;
        if (strcmp(method, "绘制.圆") == 0) return MC_GFX_DRAW_CIRCLE;
        if (strcmp(method, "绘制.三角形") == 0) return MC_GFX_DRAW_TRIANGLE;
        if (strcmp(method, "绘制.多边形") == 0) return MC_GFX_DRAW_POLYGON;
        if (strcmp(method, "绘制.文本") == 0) return MC_GFX_DRAW_TEXT;

        if (strcmp(method, "事件.轮询") == 0) return MC_GFX_POLL;

        if (strcmp(method, "帧缓冲.地址") == 0) return MC_GFX_FB_PIXELS;
        if (strcmp(method, "帧缓冲.尺寸") == 0) return MC_GFX_FB_SIZE;
    }

    if (strcmp(mod, "图像") == 0) {
        if (strcmp(method, "创建") == 0) return MC_GFX_LOAD_BMP;
        if (strcmp(method, "绘制") == 0) return MC_GFX_DRAW_BMP;
        if (strcmp(method, "尺寸") == 0) return MC_GFX_TEXT_SIZE;
    }

    if (strcmp(mod, "GL") == 0) {
        if (strcmp(method, "窗口.创建") == 0) return MC_GL_WIN_CREATE;
        if (strcmp(method, "窗口.关闭") == 0) return MC_GL_WIN_CLOSE;
        if (strcmp(method, "窗口.显示") == 0) return MC_GL_WIN_SHOW;
        if (strcmp(method, "窗口.标题") == 0) return MC_GL_WIN_TITLE;
        if (strcmp(method, "呈现") == 0) return MC_GL_PRESENT;
        if (strcmp(method, "清屏") == 0) return MC_GL_CLEAR;
        if (strcmp(method, "事件.轮询") == 0) return MC_GL_POLL;
        if (strcmp(method, "版本") == 0) return MC_GL_VERSION;
        if (strcmp(method, "渲染器") == 0) return MC_GL_RENDERER;
        if (strcmp(method, "获取函数") == 0) return MC_GL_GETPROC;
        if (strcmp(method, "调用") == 0) return MC_GL_CALL;
        if (strcmp(method, "调用原始") == 0) return MC_GL_CALL_RAW;
        if (strcmp(method, "开始") == 0) return MC_GL_BEGIN;
        if (strcmp(method, "结束") == 0) return MC_GL_END;
        if (strcmp(method, "顶点") == 0) return MC_GL_VERTEX;
        if (strcmp(method, "颜色") == 0) return MC_GL_COLOR;
        if (strcmp(method, "矩阵") == 0) return MC_GL_MATRIX_MODE;
        if (strcmp(method, "单位矩阵") == 0) return MC_GL_LOAD_IDENTITY;
        if (strcmp(method, "正交") == 0) return MC_GL_ORTHO;
        if (strcmp(method, "旋转") == 0) return MC_GL_ROTATE;
        if (strcmp(method, "平移") == 0) return MC_GL_TRANSLATE;
        if (strcmp(method, "缩放") == 0) return MC_GL_SCALE;
        if (strcmp(method, "绘制数组") == 0) return MC_GL_DRAW_ARRAYS;
        if (strcmp(method, "内存.写") == 0) return MC_GPU_MEM_WRITE;
        if (strcmp(method, "内存.读") == 0) return MC_GPU_MEM_READ;
        if (strcmp(method, "内存.清零") == 0) return MC_GPU_MEM_ZERO;
        if (strcmp(method, "内存.写浮点") == 0) return MC_GPU_MEM_WRITEF;
        if (strcmp(method, "内存.写字符串") == 0) return MC_GPU_MEM_PUTS;
        if (strcmp(method, "文本.绘制") == 0) return MC_GL_TEXT_DRAW;
        if (strcmp(method, "设置当前") == 0) return MC_GL_SET_CURRENT;
        if (strcmp(method, "垂直同步") == 0) return MC_GL_SET_VSYNC;
    if (strcmp(method, "呈现GDI") == 0) return MC_GL_PRESENT_GDI;
        if (strcmp(method, "窗口.大小") == 0) return MC_GL_WIN_SIZE;
        if (strcmp(method, "消息泵") == 0) return MC_GL_MSG_PUMP;
        if (strcmp(method, "事件.取出") == 0) return MC_GL_EVENT_TAKE;
    }

    if (strcmp(mod, "输入") == 0) {
        if (strcmp(method, "按键按下") == 0) return MC_INPUT_KEY_DOWN;
        if (strcmp(method, "按键按下瞬间") == 0) return MC_INPUT_KEY_PRESSED;
        if (strcmp(method, "鼠标位置") == 0) return MC_INPUT_MOUSE_POS;
        if (strcmp(method, "鼠标按钮") == 0) return MC_INPUT_MOUSE_BUTTON;
        if (strcmp(method, "同步") == 0) return MC_INPUT_SYNC;
    }

    if (strcmp(mod, "VK") == 0) {
        if (strcmp(method, "载入") == 0) return MC_VK_LOAD;
        if (strcmp(method, "版本") == 0) return MC_VK_VERSION;
        if (strcmp(method, "获取函数") == 0) return MC_VK_GETPROC;
        if (strcmp(method, "加载函数") == 0) return MC_VK_GETPROC_LDR;
        if (strcmp(method, "模块句柄") == 0) return MC_VK_MODULE_HANDLE;
        if (strcmp(method, "调用") == 0) return MC_VK_CALL;
        if (strcmp(method, "调用原始") == 0) return MC_VK_CALL_RAW;
        if (strcmp(method, "调用地址") == 0) return MC_VK_CALL_ADDR;
        if (strcmp(method, "窗口.创建") == 0) return MC_VK_WIN_CREATE;
        if (strcmp(method, "窗口.关闭") == 0) return MC_VK_WIN_CLOSE;
        if (strcmp(method, "窗口.显示") == 0) return MC_VK_WIN_SHOW;
        if (strcmp(method, "事件.轮询") == 0) return MC_VK_POLL;
        if (strcmp(method, "内存.写") == 0) return MC_GPU_MEM_WRITE;
        if (strcmp(method, "内存.读") == 0) return MC_GPU_MEM_READ;
        if (strcmp(method, "内存.清零") == 0) return MC_GPU_MEM_ZERO;
        if (strcmp(method, "内存.写浮点") == 0) return MC_GPU_MEM_WRITEF;
        if (strcmp(method, "内存.写字符串") == 0) return MC_GPU_MEM_PUTS;
    }
    return 0;
}

static void resolve_node(AstNode* node, SemCtx* ctx);

static void prescan_global_types(AstNode* node) {
    if (!node) return;
    switch (node->type) {
        case AST_BLOCK:
            for (size_t i = 0; i < node->children.len; i++)
                prescan_global_types((AstNode*)node->children.data[i]);
            break;
        case AST_IF:
            prescan_global_types(node->cond);
            prescan_global_types(node->then_block);
            prescan_global_types(node->else_block);
            break;
        case AST_LOOP:
            prescan_global_types(node->loop_init);
            prescan_global_types(node->loop_cond);
            prescan_global_types(node->loop_step);
            prescan_global_types(node->loop_body);
            prescan_global_types(node->loop_count);
            prescan_global_types(node->loop_item);
            prescan_global_types(node->loop_item2);
            break;
        case AST_RETURN:
            prescan_global_types(node->ret_value);
            break;
        case AST_ASSIGN:

            if (node->lhs && node->lhs->type == AST_VAR && node->lhs->sval &&
                node->rhs && node->rhs->type == AST_NEW && node->rhs->new_cls_name) {
                const char* vn = node->lhs->sval;
                if (sem_find_global(vn) >= 0) {
                    SemClass* rc = sem_resolve_class_name(node->rhs->new_cls_name);
                    if (rc) sem_set_global_type(vn, rc);
                }
            }
            prescan_global_types(node->lhs);
            prescan_global_types(node->rhs);
            break;
        case AST_BINARY:
            prescan_global_types(node->lhs);
            prescan_global_types(node->rhs);
            break;
        case AST_UNARY:
            prescan_global_types(node->operand);
            break;
        case AST_MEMBER:
            prescan_global_types(node->obj);
            break;
        case AST_INDEX:
            prescan_global_types(node->obj);
            prescan_global_types(node->index);
            break;
        case AST_CALL:
            prescan_global_types(node->callee);
            for (size_t i = 0; i < node->args.len; i++)
                prescan_global_types((AstNode*)node->args.data[i]);
            break;
        case AST_METHODCALL:
            prescan_global_types(node->obj);
            for (size_t i = 0; i < node->args.len; i++)
                prescan_global_types((AstNode*)node->args.data[i]);
            break;
        case AST_LIST_LIT:
        case AST_DICT_LIT:
            for (size_t i = 0; i < node->children.len; i++)
                prescan_global_types((AstNode*)node->children.data[i]);
            break;
        case AST_NEW:
            for (size_t i = 0; i < node->new_args.len; i++)
                prescan_global_types((AstNode*)node->new_args.data[i]);
            break;
        default:
            break;
    }
}

static void collect_locals(AstNode* node, SemCtx* ctx) {
    if (!node) return;
    switch (node->type) {
        case AST_BLOCK:
            for (size_t i = 0; i < node->children.len; i++)
                collect_locals((AstNode*)node->children.data[i], ctx);
            break;
        case AST_VARDECL: {

            for (size_t i = 0; i < node->var_names.len; i++) {
                char* vn = (char*)node->var_names.data[i];
                if (ctx->cls) {
                    int fi = sem_find_field(ctx->cls, vn);
                    if (fi >= 0) continue;
                }

                if (sem_find_local(ctx->func, vn)) continue;
                SemLocal* l = sem_add_local(ctx->func, vn);
                if (node->is_const) l->is_const = 1;
            }

            for (size_t i = 0; i < node->var_inits.len; i++) {
                AstNode* init = (AstNode*)node->var_inits.data[i];
                if (init) {
                    collect_locals(init, ctx);

                    if (i < node->var_names.len) {
                        const char* vn2 = (const char*)node->var_names.data[i];
                        if (init->type == AST_NEW && init->new_cls_name) {
                            SemClass* rc = sem_resolve_class_name(init->new_cls_name);
                            if (rc) {
                                SemLocal* l2 = sem_find_local(ctx->func, vn2);
                                if (l2) l2->type_cls = rc;
                            }
                        }
                    }
                }
            }
            break;
        }
        case AST_IF:
            collect_locals(node->cond, ctx);
            collect_locals(node->then_block, ctx);
            collect_locals(node->else_block, ctx);
            break;
        case AST_LOOP:
            collect_locals(node->loop_init, ctx);
            collect_locals(node->loop_cond, ctx);
            collect_locals(node->loop_step, ctx);
            collect_locals(node->loop_count, ctx);

            if (node->loop_kind == LOOP_FOREACH && node->loop_item && node->loop_item->sval) {
                const char* vn = node->loop_item->sval;
                if (!(ctx->cls && sem_find_field(ctx->cls, vn) >= 0) &&
                    !sem_find_local(ctx->func, vn)) {
                    sem_add_local(ctx->func, vn);
                }
            }

            if (node->loop_kind == LOOP_FOREACH && node->loop_item2 && node->loop_item2->sval) {
                const char* vn2 = node->loop_item2->sval;
                if (!(ctx->cls && sem_find_field(ctx->cls, vn2) >= 0) &&
                    !sem_find_local(ctx->func, vn2)) {
                    sem_add_local(ctx->func, vn2);
                }
            }
            collect_locals(node->loop_item, ctx);
            collect_locals(node->loop_item2, ctx);
            collect_locals(node->loop_body, ctx);
            break;
        case AST_SELECT:
            collect_locals(node->subject, ctx);
            for (size_t i = 0; i < node->children.len; i++) {
                AstNode* c = (AstNode*)node->children.data[i];
                if (c->case_cond) collect_locals(c->case_cond, ctx);
                if (c->lhs) collect_locals(c->lhs, ctx);
                for (size_t j = 0; j < c->children.len; j++)
                    collect_locals((AstNode*)c->children.data[j], ctx);
            }
            break;
        case AST_RETURN:
            collect_locals(node->ret_value, ctx);
            break;
        case AST_ASSIGN:

            if (node->lhs && node->lhs->type == AST_VAR && node->lhs->sval) {
                const char* vn = node->lhs->sval;
                SemLocal* l = NULL;
                int is_global = 0;
                if (ctx->cls && sem_find_field(ctx->cls, vn) >= 0) {

                } else if (sem_find_global(vn) >= 0) {

                    is_global = 1;
                } else if (ctx->func && ctx->func->pkg_name) {

                    char pbuf[256];
                    snprintf(pbuf, sizeof pbuf, "%s.%s", ctx->func->pkg_name, vn);
                    if (sem_find_global(pbuf) >= 0) {
                        is_global = 1;
                    } else {
                        l = sem_find_local(ctx->func, vn);
                        if (!l && ctx->func) l = sem_add_local(ctx->func, vn);
                    }
                } else {
                    l = sem_find_local(ctx->func, vn);

                    if (!l && ctx->func) l = sem_add_local(ctx->func, vn);
                }

                if (node->rhs && node->rhs->type == AST_NEW && node->rhs->new_cls_name) {
                    SemClass* rc = sem_resolve_class_name(node->rhs->new_cls_name);
                    if (rc) {
                        if (l) l->type_cls = rc;
                        if (is_global) sem_set_global_type(vn, rc);

                        if (ctx->cls) {
                            int fi = sem_find_field(ctx->cls, vn);
                            if (fi >= 0) {
                                sem_set_field_type(ctx->cls, fi, rc);
                            }
                        }
                    }
                }
            }
            collect_locals(node->lhs, ctx);
            collect_locals(node->rhs, ctx);
            break;
        case AST_BINARY:
            collect_locals(node->lhs, ctx);
            collect_locals(node->rhs, ctx);
            break;
        case AST_UNARY:
            collect_locals(node->operand, ctx);
            break;
        case AST_MEMBER:
            collect_locals(node->obj, ctx);
            break;
        case AST_INDEX:
            collect_locals(node->obj, ctx);
            collect_locals(node->index, ctx);
            break;
        case AST_CALL:
            collect_locals(node->callee, ctx);
            for (size_t i = 0; i < node->args.len; i++)
                collect_locals((AstNode*)node->args.data[i], ctx);

            if (node->block_arg) collect_locals(node->block_arg, ctx);
            break;
        case AST_METHODCALL:
            collect_locals(node->obj, ctx);
            for (size_t i = 0; i < node->args.len; i++)
                collect_locals((AstNode*)node->args.data[i], ctx);
            break;
        case AST_LIST_LIT:
        case AST_DICT_LIT:
            for (size_t i = 0; i < node->children.len; i++)
                collect_locals((AstNode*)node->children.data[i], ctx);
            break;
        case AST_NEW:
            for (size_t i = 0; i < node->new_args.len; i++)
                collect_locals((AstNode*)node->new_args.data[i], ctx);
            break;

        case AST_PAIR:
            collect_locals(node->pair_left, ctx);
            collect_locals(node->pair_right, ctx);
            break;
        case AST_COLOR_SUFFIX:
            collect_locals(node->base_expr, ctx);
            collect_locals(node->color_expr, ctx);
            if (node->alpha_expr) collect_locals(node->alpha_expr, ctx);
            for (size_t i = 0; i < node->named_args.len; i++)
                collect_locals(((AstNode*)node->named_args.data[i])->lhs, ctx);
            break;
        case AST_TRANSFORM:
            collect_locals(node->from_expr, ctx);
            collect_locals(node->to_expr, ctx);
            break;
        case AST_REF:
            collect_locals(node->operand, ctx);
            break;
        case AST_DEREF:
            collect_locals(node->operand, ctx);
            break;
        case AST_HOOKCALL:
            for (size_t i = 0; i < node->args.len; i++)
                collect_locals((AstNode*)node->args.data[i], ctx);
            collect_locals(node->lhs, ctx);
            break;
        case AST_MODCALL:
        for (size_t i = 0; i < node->args.len; i++)
            collect_locals((AstNode*)node->args.data[i], ctx);
        for (size_t i = 0; i < node->second_args.len; i++)
            collect_locals((AstNode*)node->second_args.data[i], ctx);
        if (node->block_arg) collect_locals(node->block_arg, ctx);
        break;
        case AST_BUTTON_SUFFIX:
            if (node->base_expr) collect_locals(node->base_expr, ctx);
            break;
        case AST_BUTTON_HANDLER:
            if (node->fn_body) collect_locals(node->fn_body, ctx);
            break;
        case AST_FUNC: {

            if (!node->fn_name || node->fn_name[0] == '\0') break;

            int found = 0;
            for (size_t i = 0; i < g_sem_funcs.len; i++) {
                SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
                if (m->func == node) { found = 1; break; }
            }
            if (!found) {
                SemMethod* sm = (SemMethod*)calloc(1, sizeof(SemMethod));
                sm->name = atl_strdup(node->fn_name);
                sm->owner = NULL;
                sm->func = node;
                sm->nparams = (int)node->fn_params.len;
                sm->id = g_next_id++;
                sm->kind = 1;
                vec_push(&g_sem_funcs, sm);
            }
            break;
        }
        case AST_WAIT:
            collect_locals(node->wait_expr, ctx);
            break;
        case AST_INPUT:
            collect_locals(node->in_prompt, ctx);
            collect_locals(node->in_target, ctx);
            break;
        case AST_DESTROY:
            collect_locals(node->operand, ctx);
            break;
        case AST_SHOW:
            for (size_t i = 0; i < node->show_args.len; i++)
                collect_locals((AstNode*)node->show_args.data[i], ctx);
            break;
        case AST_LISTEN:
            collect_locals(node->listen_cond, ctx);
            collect_locals(node->listen_body, ctx);
            break;
        case AST_LISTEN_EVENT: {

            for (size_t i = 0; i < node->filters.len; i++) {
                AstNode* fa = (AstNode*)node->filters.data[i];
                if (fa && fa->type == AST_NAMED_ARG) collect_locals(fa->lhs, ctx);
            }
            break;
        }
        case AST_WHEN:

            break;
        case AST_TRY:
            collect_locals(node->then_block, ctx);
            if (node->catch_var) {
                if (!(ctx->cls && sem_find_field(ctx->cls, node->catch_var) >= 0) &&
                    !sem_find_local(ctx->func, node->catch_var)) {
                    sem_add_local(ctx->func, node->catch_var);
                }
            }
            collect_locals(node->catch_block, ctx);
            collect_locals(node->finally_block, ctx);
            break;
        case AST_THROW:
            collect_locals(node->operand, ctx);
            break;
        case AST_GAMES:
            collect_locals(node->games_body, ctx);
            break;
        case AST_ASM:
            break;
        case AST_READFILE:
            collect_locals(node->rf_body, ctx);
            break;
        case AST_EXPRSTMT:
            collect_locals(node->operand, ctx);
            break;
        case AST_LIST_DECL:
        case AST_ARRAY_DECL:
        case AST_GROUP_DECL: {

            if (node->sval) {
                const char* vn = node->sval;
                if (!(ctx->cls && sem_find_field(ctx->cls, vn) >= 0) &&
                    !sem_find_local(ctx->func, vn)) {
                    sem_add_local(ctx->func, vn);
                }
            }
            collect_locals(node->arr_init, ctx);
            break;
        }
        default:
            break;
    }
}

static SemNode* resolve_var(const char* name, SemCtx* ctx, int line, int col) {

    static const struct { const char* name; long long val; } colors[] = {
        {"红", 0x0000FF}, {"绿", 0x00FF00}, {"蓝", 0xFF0000},
        {"白", 0xFFFFFF}, {"黑", 0x000000}, {"黄", 0x00FFFF},
        {"紫", 0xFF00FF}, {"青", 0xFFFF00}, {"橙", 0x00A5FF},
        {"粉", 0xCBC0FF}, {"灰", 0x808080}, {"深蓝", 0x1E1E2E},
        {"深绿", 0x006400}, {NULL, 0}
    };
    for (int i = 0; colors[i].name; i++) {
        if (strcmp(name, colors[i].name) == 0) {
            SemNode* n = sem_new_node(SN_CONST);
            n->ival = colors[i].val;
            n->type_kind = T_INT;
            return n;
        }
    }

    SemLocal* l = sem_find_local(ctx->func, name);
    if (l) {
        return sem_new_node2(SN_LOCAL, l->offset);
    }

    if (ctx->cls) {
        int fi = sem_find_field(ctx->cls, name);
        if (fi >= 0) {
            SemNode* n = sem_new_node(SN_FIELD);
            n->offset = fi;
            n->cls = ctx->cls;
            return n;
        }
    }

    int gi = sem_find_global(name);

    if (gi < 0 && ctx->func && ctx->func->pkg_name) {
        char pbuf[256];
        snprintf(pbuf, sizeof pbuf, "%s.%s", ctx->func->pkg_name, name);
        gi = sem_find_global(pbuf);
    }
    if (gi >= 0) {
        return sem_new_node2(SN_GLOBAL, gi);
    }

    SemClass* c = sem_resolve_class_name(name);
    if (c) {
        SemNode* n = sem_new_node(SN_CLASS);
        n->cls = c;
        return n;
    }

    if (strcmp(name, "参数") == 0) {
        return sem_new_node(SN_SPECIAL);
    }
    if (strcmp(name, "时间") == 0) {
        return sem_new_node(SN_BUILTIN_VAR);
    }

    SemMethod* h = sem_find_hook(name);
    if (h) {
        SemNode* n = sem_new_node(SN_GLOBAL);
        n->target_id = h->id;
        return n;
    }

    SemMethod* f = sem_find_topfunc(name);
    if (f) {
        SemNode* n = sem_new_node(SN_GLOBAL);
        n->target_id = f->id;
        return n;
    }

    if (ctx->cls) {
        SemMethod* m = sem_find_method(ctx->cls, name);
        if (m) {
            SemNode* n = sem_new_node(SN_GLOBAL);
            n->target_id = m->id;
            return n;
        }
    }

    if (!g_suppress_var_warn) {
        warn_at(line, col, "未定义的变量「%s」，按全局空值处理", name ? name : "?");
    }
    return sem_new_node(SN_GLOBAL);
}

static const char* sem_caller_pkg(SemCtx* ctx) {
    if (ctx->func && ctx->func->pkg_name) return ctx->func->pkg_name;
    if (ctx->cls && ctx->cls->pkg_name) return ctx->cls->pkg_name;
    return NULL;
}

static int sem_check_pkg_member_access(int access, const char* target_pkg,
                                       SemCtx* ctx, int line, int col) {
    if (access == ACCESS_PUBLIC) return 1;
    const char* cp = sem_caller_pkg(ctx);
    if (target_pkg && cp && strcmp(cp, target_pkg) == 0) return 1;
    error_at(line, col, "包成员不能跨包访问（%s 的%s成员）",
             target_pkg ? target_pkg : "?",
             access == ACCESS_PRIVATE ? "私有" : "受保护");
    return 0;
}

static int sem_check_pkg_class_access(SemClass* c, SemCtx* ctx, int line, int col) {
    if (!c || !c->pkg_name || c->access == ACCESS_PUBLIC) return 1;
    return sem_check_pkg_member_access(c->access, c->pkg_name, ctx, line, col);
}

static void bind_named_args(AstNode* node, SemMethod* sm) {
    if (!node || !sm || !sm->func) return;
    AstNode* fn = sm->func;
    Vec* params = &fn->fn_params;
    int nparam = (int)params->len;
    if (nparam <= 0) return;
    int has_named = 0;
    for (size_t i = 0; i < node->args.len; i++) {
        AstNode* a = (AstNode*)node->args.data[i];
        if (a && a->type == AST_NAMED_ARG) { has_named = 1; break; }
    }
    if (!has_named) return;
    AstNode** by_name = (AstNode**)atl_alloc(sizeof(AstNode*) * (size_t)nparam);
    int* by_hit = (int*)atl_alloc(sizeof(int) * (size_t)nparam);
    for (int i = 0; i < nparam; i++) { by_name[i] = NULL; by_hit[i] = 0; }
    Vec positional; vec_init(&positional);
    for (size_t i = 0; i < node->args.len; i++) {
        AstNode* a = (AstNode*)node->args.data[i];
        if (a && a->type == AST_NAMED_ARG) {
            for (int k = 0; k < nparam; k++) {
                if (!by_hit[k] && strcmp((char*)params->data[k], a->sval) == 0) {
                    by_name[k] = a->lhs; by_hit[k] = 1; break;
                }
            }
        } else {
            vec_push(&positional, a);
        }
    }
    Vec ordered; vec_init(&ordered);
    size_t pos_idx = 0;

    Vec* defaults = &fn->fn_param_defaults;
    for (int i = 0; i < nparam; i++) {
        if (by_hit[i]) {
            vec_push(&ordered, by_name[i]);
        } else if (pos_idx < positional.len) {
            vec_push(&ordered, positional.data[pos_idx++]);
        } else if (defaults && i < (int)defaults->len && defaults->data[i]) {

            vec_push(&ordered, defaults->data[i]);
        } else if (i < (int)pos_idx || positional.len > 0) {

            vec_push(&ordered, NULL);
        } else {

            break;
        }
    }
    while (pos_idx < positional.len) vec_push(&ordered, positional.data[pos_idx++]);
    vec_free(&node->args);
    node->args = ordered;
    vec_free(&positional);
    free(by_name);
    free(by_hit);
}

static const char* modcall_param_names(const char* name) {
    if (strcmp(name, "GL.窗口.创建") == 0) return "宽|高|标题";
    if (strcmp(name, "GL.窗口.关闭") == 0) return "窗口";
    if (strcmp(name, "GL.窗口.显示") == 0) return "窗口|开关";
    if (strcmp(name, "GL.窗口.标题") == 0) return "窗口|标题";
    if (strcmp(name, "GL.呈现") == 0) return "窗口";
    if (strcmp(name, "GL.清屏") == 0) return "红|绿|蓝|透明度";
    if (strcmp(name, "GL.事件.轮询") == 0) return "窗口|缓冲|阻塞";
    if (strcmp(name, "GL.文本.绘制") == 0) return "窗口|x|y|字号|红|绿|蓝|透明度|文本";
    if (strcmp(name, "GL.设置当前") == 0) return "窗口";
    if (strcmp(name, "GL.垂直同步") == 0) return "窗口|开启";
    if (strcmp(name, "GL.呈现GDI") == 0) return "窗口";
    if (strcmp(name, "GL.窗口.大小") == 0) return "窗口|缓冲";
    if (strcmp(name, "GL.消息泵") == 0) return "窗口";
    if (strcmp(name, "GL.事件.取出") == 0) return "窗口|缓冲";
    if (strcmp(name, "字符串.包含") == 0) return "字符串|子串";
    if (strcmp(name, "GL.颜色") == 0) return "红|绿|蓝|透明度";
    if (strcmp(name, "GL.正交") == 0) return "左|右|下|上|近|远";
    if (strcmp(name, "VK.窗口.创建") == 0) return "宽|高|标题";
    if (strcmp(name, "VK.窗口.关闭") == 0) return "窗口";
    if (strcmp(name, "VK.窗口.显示") == 0) return "窗口|开关";
    if (strcmp(name, "VK.事件.轮询") == 0) return "窗口|缓冲|阻塞";
    if (strcmp(name, "输入.按键按下") == 0) return "键";
    if (strcmp(name, "输入.按键按下瞬间") == 0) return "键";
    if (strcmp(name, "输入.鼠标位置") == 0) return "缓冲";
    if (strcmp(name, "输入.鼠标按钮") == 0) return "按钮";

    return NULL;
}

static int split_modcall_params(const char* pstr, char** out, int max) {
    int n = 0;
    const char* s = pstr;
    while (*s && n < max) {
        const char* e = s;
        while (*e && *e != '|') e++;
        size_t len = (size_t)(e - s);
        out[n] = (char*)atl_alloc(len + 1);
        for (size_t j = 0; j < len; j++) out[n][j] = s[j];
        out[n][len] = 0;
        n++;
        s = *e ? e + 1 : e;
    }
    return n;
}

static int event_id_lookup(const char* name) {
    if (!name) return 0;
    if (strcmp(name, "键盘按下") == 0) return 1;
    if (strcmp(name, "鼠标移动") == 0) return 2;
    if (strcmp(name, "鼠标点击") == 0) return 3;
    if (strcmp(name, "鼠标抬起") == 0) return 4;
    if (strcmp(name, "滚轮") == 0) return 5;
    if (strcmp(name, "关闭窗口") == 0) return 6;
    if (strcmp(name, "大小变化") == 0) return 7;
    if (strcmp(name, "字符输入") == 0) return 8;
    if (strcmp(name, "键盘松开") == 0) return 9;
    return 0;
}

static void bind_named_args_modcall(AstNode* node, const char* mname) {
    if (!node) return;
    int has_named = 0;
    for (size_t i = 0; i < node->args.len; i++) {
        AstNode* a = (AstNode*)node->args.data[i];
        if (a && a->type == AST_NAMED_ARG) { has_named = 1; break; }
    }
    if (!has_named) return;
    const char* pstr = modcall_param_names(mname);
    if (!pstr) {
        error_at(node->line, node->col, "modcall「%s」未注册形参名, 不支持命名参数", mname);
        return;
    }
    char* pnames[32];
    int nparam = split_modcall_params(pstr, pnames, 32);
    AstNode** by_name = (AstNode**)atl_alloc(sizeof(AstNode*) * (size_t)nparam);
    int* by_hit = (int*)atl_alloc(sizeof(int) * (size_t)nparam);
    for (int i = 0; i < nparam; i++) { by_name[i] = NULL; by_hit[i] = 0; }
    Vec positional; vec_init(&positional);
    for (size_t i = 0; i < node->args.len; i++) {
        AstNode* a = (AstNode*)node->args.data[i];
        if (a && a->type == AST_NAMED_ARG) {
            int hit = 0;
            for (int k = 0; k < nparam; k++) {
                if (!by_hit[k] && strcmp(pnames[k], a->sval) == 0) {
                    by_name[k] = a->lhs; by_hit[k] = 1; hit = 1; break;
                }
            }
            if (!hit) {
                int known = 0;
                for (int k2 = 0; k2 < nparam; k2++)
                    if (strcmp(pnames[k2], a->sval) == 0) { known = 1; break; }
                error_at(node->line, node->col, known ? "重复命名参数「%s」(modcall %s)" : "未知命名参数「%s」(modcall %s)", a->sval, mname);
            }
        } else {
            vec_push(&positional, a);
        }
    }
    Vec ordered; vec_init(&ordered);
    size_t pos_idx = 0;
    for (int i = 0; i < nparam; i++) {
        if (by_hit[i]) vec_push(&ordered, by_name[i]);
        else if (pos_idx < positional.len) vec_push(&ordered, positional.data[pos_idx++]);
    }
    while (pos_idx < positional.len) vec_push(&ordered, positional.data[pos_idx++]);
    vec_free(&node->args);
    node->args = ordered;
    vec_free(&positional);
    for (int i = 0; i < nparam; i++) atl_free(pnames[i]);
    atl_free(by_name);
    atl_free(by_hit);
}

static void append_ui_block_end(AstNode* block, SemCtx* ctx) {
    if (!block || block->type != AST_BLOCK) return;
    if (block->children.len > 0) {
        AstNode* last = (AstNode*)block->children.data[block->children.len - 1];
        if (last && last->type == AST_CALL && last->callee && last->callee->type == AST_VAR &&
            last->callee->sval && strcmp(last->callee->sval, "__控件块结束") == 0)
            return;
    }
    AstNode* pop = ast_new(AST_CALL, block->line, block->col);
    pop->callee = ast_var("__控件块结束", block->line, block->col);
    vec_push(&block->children, pop);
    resolve_node(pop, ctx);
}

static SemNode* resolve_call(AstNode* node, SemCtx* ctx) {

    AstNode* callee = node->callee;
    const char* name = NULL;
    if (callee && callee->type == AST_VAR) name = callee->sval;
    int n_args = (int)node->args.len;

    if (name) {

        int bid = lookup_builtin(name);

        if (bid == B_FILE_READ && n_args == 3) bid = B_FILE_READ_LINES;
        if (bid) {
            SemNode* n = sem_new_node(SN_BUILTIN);
            n->builtin_id = bid;
            n->n_args = n_args;
            return n;
        }

        if (ctx->cls) {
            SemMethod* m = sem_find_method(ctx->cls, name);
            if (m) {
                bind_named_args(node, m);
                n_args = (int)node->args.len;
                SemNode* n = sem_new_node(SN_METHOD);
                n->target_id = m->id;
                n->cls = m->owner;
                n->n_args = n_args;

                n->type_kind = m->ret_type_kind;
                return n;
            }
        }

        SemMethod* f = sem_find_topfunc(name);
        if (!f) {

            const char* pkg = sem_caller_pkg(ctx);
            if (pkg) {
                char pbuf[256];
                snprintf(pbuf, sizeof pbuf, "%s.%s", pkg, name);
                f = sem_find_topfunc(pbuf);
            }
        }
        if (f) {
            bind_named_args(node, f);
            n_args = (int)node->args.len;
            SemNode* n = sem_new_node(SN_FUNC);
            n->target_id = f->id;
            n->n_args = n_args;
            n->type_kind = f->ret_type_kind;
            return n;
        }

        SemMethod* h = sem_find_hook(name);
        if (h) {
            SemNode* n = sem_new_node(SN_FUNC);
            n->target_id = h->id;
            n->n_args = n_args;
            n->type_kind = h->ret_type_kind;
            return n;
        }

        SemLocal* l = sem_find_local(ctx->func, name);
        if (l) {
            SemNode* n = sem_new_node(SN_LAMBDA);
            n->offset = l->offset;
            n->n_args = n_args;
            return n;
        }
    }

    if (name) {
        warn_at(node->line, node->col, "调用未定义的函数「%s」，将做运行时派发（很可能得到空）", name);
    }
    SemNode* n = sem_new_node(SN_DISPATCH);
    n->n_args = n_args;
    return n;
}

static SemNode* resolve_methodcall(AstNode* node, SemCtx* ctx) {
    const char* method = node->method_name;
    int n_args = (int)node->args.len;
    AstNode* obj = node->obj;

    if (obj && obj->type == AST_VAR) {
        const char* oname = obj->sval;
        SemClass* c = sem_resolve_class_name(oname);
        if (c) {
            SemMethod* m = sem_find_method(c, method);
            if (m) {

                sem_check_pkg_class_access(c, ctx, node->line, node->col);
                sem_check_method_call(m, ctx->cls, node->line, node->col);
                SemNode* n = sem_new_node(SN_METHOD);
                n->target_id = m->id;
                n->cls = c;
                n->n_args = n_args;
                n->type_kind = m->ret_type_kind;
                return n;
            }
        }

        for (size_t i = 0; i < g_sem_funcs.len; i++) {
            SemMethod* sm = (SemMethod*)g_sem_funcs.data[i];
            if (sm->name) {

                char buf[256];
                snprintf(buf, sizeof buf, "%s.%s", oname, method);
                if (strcmp(sm->name, buf) == 0) {

                    sem_check_pkg_member_access(sm->access, sm->pkg_name, ctx, node->line, node->col);
                    SemNode* n = sem_new_node(SN_PKGFUNC);
                    n->target_id = sm->id;
                    n->n_args = n_args;
                    n->type_kind = sm->ret_type_kind;
                    return n;
                }
            }
        }
    }

    if (obj && obj->type == AST_MEMBER) {
        char* flat = flatten_name_chain(obj);
        if (flat) {
            for (size_t i = 0; i < g_sem_funcs.len; i++) {
                SemMethod* sm = (SemMethod*)g_sem_funcs.data[i];
                if (sm->name) {
                    char buf[256];
                    snprintf(buf, sizeof buf, "%s.%s", flat, method);
                    if (strcmp(sm->name, buf) == 0) {

                        sem_check_pkg_member_access(sm->access, sm->pkg_name, ctx, node->line, node->col);
                        SemNode* n = sem_new_node(SN_PKGFUNC);
                        n->target_id = sm->id;
                        n->n_args = n_args;
                        n->type_kind = sm->ret_type_kind;
                        free(flat);
                        return n;
                    }
                }
            }
            free(flat);
        }
    }

    if (obj && obj->type == AST_NEW) {
        SemClass* c = sem_resolve_class_name(obj->new_cls_name);
        if (c) {
            SemMethod* m = sem_find_method(c, method);
            if (m) {
                sem_check_method_call(m, ctx->cls, node->line, node->col);
                SemNode* n = sem_new_node(SN_METHOD);
                n->target_id = m->id;
                n->cls = c;
                n->n_args = n_args;
                n->type_kind = m->ret_type_kind;
                return n;
            }
        }
    }

    if (obj && obj->type == AST_VAR && obj->sval) {
        SemClass* lc = sem_find_local_type(ctx->func, obj->sval);
        if (lc) {
            SemMethod* m = sem_find_method(lc, method);
            if (m) {
                sem_check_method_call(m, ctx->cls, node->line, node->col);
                SemNode* n = sem_new_node(SN_METHOD);
                n->target_id = m->id;
                n->cls = lc;
                n->n_args = n_args;
                n->type_kind = m->ret_type_kind;
                return n;
            }
        }
    }

    if (obj && obj->type == AST_VAR && obj->sval) {
        SemClass* gc = sem_find_global_type(obj->sval);
        if (gc) {
            SemMethod* m = sem_find_method(gc, method);
            if (m) {
                sem_check_method_call(m, ctx->cls, node->line, node->col);
                SemNode* n = sem_new_node(SN_METHOD);
                n->target_id = m->id;
                n->cls = gc;
                n->n_args = n_args;
                n->type_kind = m->ret_type_kind;
                return n;
            }
        }
    }

    if (obj && obj->type == AST_VAR && obj->sval && ctx->cls) {
        int fi = sem_find_field(ctx->cls, obj->sval);
        if (fi >= 0) {
            SemClass* fc = sem_find_field_type(ctx->cls, fi);
            if (fc) {
                SemMethod* m = sem_find_method(fc, method);
                if (m) {
                    sem_check_method_call(m, ctx->cls, node->line, node->col);
                    SemNode* n = sem_new_node(SN_METHOD);
                    n->target_id = m->id;
                    n->cls = fc;
                    n->n_args = n_args;
                    n->type_kind = m->ret_type_kind;
                    return n;
                }
            }
        }
    }

    if (obj && obj->type == AST_MEMBER && obj->sem) {
        SemNode* obj_sem = (SemNode*)obj->sem;
        if (obj_sem->kind == SN_MEM_FIELD && obj_sem->cls && obj_sem->offset >= 0) {
            SemClass* fc = sem_find_field_type(obj_sem->cls, obj_sem->offset);
            if (fc) {
                SemMethod* m = sem_find_method(fc, method);
                if (m) {
                    sem_check_method_call(m, ctx->cls, node->line, node->col);
                    SemNode* n = sem_new_node(SN_METHOD);
                    n->target_id = m->id;
                    n->cls = fc;
                    n->n_args = n_args;
                    n->type_kind = m->ret_type_kind;
                    return n;
                }
            }
        }
    }

    if (obj && obj->type == AST_MEMBER && obj->sem) {
        SemNode* os = (SemNode*)obj->sem;
        if (os->kind == SN_MEM_FIELD && os->offset < 0) {
            SemNode* n = sem_new_node(SN_DISPATCH);
            n->n_args = n_args;
            return n;
        }
    }

    int sm = lookup_strmethod(method);
    if (sm) {

        if (sm == SM_FIND_COUNT && n_args >= 1) {
            AstNode* a0 = (AstNode*)node->args.data[0];
            if (a0->type == AST_INDEX) sm = SM_FIND_POS;
            else if (a0->type == AST_VAR && a0->sval && strcmp(a0->sval, "h") == 0) sm = SM_FIND_LINE;
        }
        SemNode* n = sem_new_node(SN_STRMETHOD);
        n->strmethod_id = sm;
        n->n_args = n_args;
        return n;
    }

    SemNode* n = sem_new_node(SN_DISPATCH);
    n->n_args = n_args;
    return n;
}

static SemNode* resolve_member(AstNode* node, SemCtx* ctx) {
    const char* member = node->member;
    AstNode* obj = node->obj;

    if (obj && obj->type == AST_VAR) {
        const char* oname = obj->sval;
        SemClass* c = sem_resolve_class_name(oname);

        if (c && member) {
            for (size_t i = 0; i < c->enum_vals.len; i++) {
                if (strcmp((char*)c->enum_vals.data[i], member) == 0) {
                    SemNode* n = sem_new_node(SN_MEM_ENUM);
                    n->enum_val = (int)i;
                    n->type_kind = T_INT;
                    return n;
                }
            }

            for (size_t i = 0; i < c->static_fields.len; i++) {
                if (strcmp((char*)c->static_fields.data[i], member) == 0) {
                    SemNode* n = sem_new_node(SN_MEM_STATIC_FIELD);
                    n->cls = c;
                    n->offset = (int)i;
                    return n;
                }
            }
        }

        if (c == NULL && member) {
            char gname[256];
            snprintf(gname, sizeof gname, "%s.%s", oname, member);
            int gi = sem_find_global(gname);
            if (gi >= 0) {
                return sem_new_node2(SN_GLOBAL, gi);
            }
        }
    }

    if (obj && obj->type == AST_MEMBER) {
        char* flat = flatten_name_chain(obj);
        if (flat) {
            char gname[256];
            snprintf(gname, sizeof gname, "%s.%s", flat, member);
            int gi = sem_find_global(gname);
            free(flat);
            if (gi >= 0) {
                return sem_new_node2(SN_GLOBAL, gi);
            }
        }
    }

    if (obj && obj->type == AST_VAR && obj->sval && strcmp(obj->sval, "参数") == 0) {
        if (strcmp(member, "个数") == 0) {
            return sem_new_node(SN_MEM_ARGC);
        }
    }

    if (member && strcmp(member, "长度") == 0) {
        return sem_new_node(SN_MEM_STRLEN);
    }

    if (member && strcmp(member, "长度") == 0) {

        return sem_new_node(SN_MEM_LISTLEN);
    }

    if (member && strcmp(member, "个数") == 0) {
        return sem_new_node(SN_MEM_LISTLEN);
    }

    if (obj && obj->type == AST_VAR) {

        if (ctx->cls) {
            int fi = sem_find_field(ctx->cls, member);
            if (fi >= 0) {
                SemNode* n = sem_new_node(SN_MEM_FIELD);
                n->offset = fi;
                n->cls = ctx->cls;
                return n;
            }
        }

        if (obj->sval) {
            SemClass* lc = sem_find_local_type(ctx->func, obj->sval);
            if (lc) {
                int fi = sem_find_field(lc, member);
                if (fi >= 0) {
                    SemNode* n = sem_new_node(SN_MEM_FIELD);
                    n->offset = fi;
                    n->cls = lc;
                    if (!sem_check_member_access(lc, member, ctx->cls, node->line, node->col)) {

                        n->offset = -1;
                    }
                    return n;
                }
            }
        }
    }

    if (obj && obj->type == AST_NEW) {
        SemClass* c = sem_resolve_class_name(obj->new_cls_name);
        if (c) {
            int fi = sem_find_field(c, member);
            if (fi >= 0) {
                SemNode* n = sem_new_node(SN_MEM_FIELD);
                n->offset = fi;
                n->cls = c;
                if (!sem_check_member_access(c, member, ctx->cls, node->line, node->col)) {
                    n->offset = -1;
                }
                return n;
            }
        }
    }

    if (obj && obj->type == AST_VAR) {
        warn_at(node->line, node->col, "字段「%s」的对象类型未知，改用运行时字段访问", member ? member : "?");
    }

    SemNode* n = sem_new_node(SN_MEM_FIELD);
    n->offset = -1;
    return n;
}

static void resolve_node(AstNode* node, SemCtx* ctx) {
    if (!node) return;
    switch (node->type) {
        case AST_BLOCK:
            for (size_t i = 0; i < node->children.len; i++)
                resolve_node((AstNode*)node->children.data[i], ctx);
            break;
        case AST_VARDECL:
            for (size_t i = 0; i < node->var_inits.len; i++) {
                AstNode* init = (AstNode*)node->var_inits.data[i];
                if (init) {
                    resolve_node(init, ctx);

                    if (init->sem) {
                        int init_kind = ((SemNode*)init->sem)->type_kind;
                        if (init_kind != T_UNKNOWN && i < node->var_names.len) {
                            const char* vname = (const char*)node->var_names.data[i];
                            SemLocal* l = sem_find_local(ctx->func, vname);
                            if (l && l->type_kind == T_UNKNOWN) {
                                l->type_kind = init_kind;
                            }
                        }
                    }
                }
            }
            break;
        case AST_ASSIGN:

            if (node->lhs && node->lhs->type == AST_VAR) {

                const char* name = node->lhs->sval;
                SemLocal* l = sem_find_local(ctx->func, name);
                if (l) {
                    if (l->is_const)
                        error_at(node->line, node->col, "常量不可赋值: %s（固定 声明的值不能修改）", name);
                    node->lhs->sem = sem_new_node2(SN_LOCAL, l->offset);
                } else if (ctx->cls) {
                    int fi = sem_find_field(ctx->cls, name);
                    if (fi >= 0) {
                        SemNode* n = sem_new_node(SN_FIELD);
                        n->offset = fi;
                        n->cls = ctx->cls;
                        node->lhs->sem = n;
                    } else {
                        int gi = sem_find_global(name);

                        if (gi < 0 && ctx->func && ctx->func->pkg_name) {
                            char pbuf[256];
                            snprintf(pbuf, sizeof pbuf, "%s.%s", ctx->func->pkg_name, name);
                            gi = sem_find_global(pbuf);
                        }
                        if (gi >= 0) {
                            if (sem_global_is_const(gi))
                                error_at(node->line, node->col, "常量不可赋值: %s（固定 声明的值不能修改）", name);
                            node->lhs->sem = sem_new_node2(SN_GLOBAL, gi);
                        } else {

                            if (ctx->func) {
                                SemLocal* nl = sem_add_local(ctx->func, name);
                                node->lhs->sem = sem_new_node2(SN_LOCAL, nl->offset);
                            } else {
                                error_at(node->line, node->col, "顶层赋值给未声明的变量: %s", name);
                            }
                        }
                    }
                } else {
                    int gi = sem_find_global(name);

                    if (gi < 0 && ctx->func && ctx->func->pkg_name) {
                        char pbuf[256];
                        snprintf(pbuf, sizeof pbuf, "%s.%s", ctx->func->pkg_name, name);
                        gi = sem_find_global(pbuf);
                    }
                    if (gi >= 0) {
                        if (sem_global_is_const(gi))
                            error_at(node->line, node->col, "常量不可赋值: %s（固定 声明的值不能修改）", name);
                        node->lhs->sem = sem_new_node2(SN_GLOBAL, gi);
                    } else {

                        if (ctx->func) {
                            SemLocal* nl = sem_add_local(ctx->func, name);
                            node->lhs->sem = sem_new_node2(SN_LOCAL, nl->offset);
                        } else {
                            error_at(node->line, node->col, "顶层赋值给未声明的变量: %s", name);
                        }
                    }
                }
            } else if (node->lhs) {
                resolve_node(node->lhs, ctx);
            }
            if (node->rhs) resolve_node(node->rhs, ctx);

            if (node->rhs && node->rhs->sem && node->lhs && node->lhs->type == AST_VAR) {
                int rhs_kind = ((SemNode*)node->rhs->sem)->type_kind;
                if (rhs_kind != T_UNKNOWN) {
                    const char* name = node->lhs->sval;
                    SemLocal* l = sem_find_local(ctx->func, name);
                    if (l && l->type_kind == T_UNKNOWN) {
                        l->type_kind = rhs_kind;
                    }
                }
            }

            if (node->lhs && node->lhs->type == AST_VAR && node->lhs->sem) {
                SemNode* sn = (SemNode*)node->lhs->sem;
                if (sn->kind == SN_LOCAL) {
                    SemLocal* l = sem_find_local(ctx->func, node->lhs->sval);
                    if (l) sn->type_kind = l->type_kind;
                }
            }
            break;
        case AST_IF:
            resolve_node(node->cond, ctx);
            resolve_node(node->then_block, ctx);
            resolve_node(node->else_block, ctx);
            break;
        case AST_LOOP:
            resolve_node(node->loop_init, ctx);
            resolve_node(node->loop_cond, ctx);
            resolve_node(node->loop_step, ctx);
            resolve_node(node->loop_count, ctx);
            resolve_node(node->loop_item, ctx);
            resolve_node(node->loop_item2, ctx);
            resolve_node(node->loop_body, ctx);
            break;
        case AST_SELECT:
            resolve_node(node->subject, ctx);
            for (size_t i = 0; i < node->children.len; i++) {
                AstNode* c = (AstNode*)node->children.data[i];
                if (c->case_cond) resolve_node(c->case_cond, ctx);
                if (c->lhs) resolve_node(c->lhs, ctx);
                for (size_t j = 0; j < c->children.len; j++)
                    resolve_node((AstNode*)c->children.data[j], ctx);
            }
            break;
        case AST_RETURN:
            resolve_node(node->ret_value, ctx);
            break;
        case AST_VAR:
            node->sem = resolve_var(node->sval, ctx, node->line, node->col);
            if (node->sem) {
                SemNode* sn = (SemNode*)node->sem;
                if (sn->kind == SN_LOCAL) {
                    SemLocal* l = sem_find_local(ctx->func, node->sval);
                    if (l) sn->type_kind = l->type_kind;
                }

            }
            break;
        case AST_BINARY:
            resolve_node(node->lhs, ctx);
            resolve_node(node->rhs, ctx);
            {
                int lt = node->lhs && node->lhs->sem ? ((SemNode*)node->lhs->sem)->type_kind : T_UNKNOWN;
                int rt = node->rhs && node->rhs->sem ? ((SemNode*)node->rhs->sem)->type_kind : T_UNKNOWN;
                int rt_kind = T_UNKNOWN;
                switch (node->op) {

                    case TOK_PLUS:
                        if (lt == T_INT && rt == T_INT) rt_kind = T_INT;
                        else if (lt == T_STR || rt == T_STR) rt_kind = T_STR;
                        else if (lt == T_FLOAT || rt == T_FLOAT) rt_kind = T_FLOAT;
                        break;

                    case TOK_MINUS: case TOK_STAR: case TOK_SLASH: case TOK_PERCENT:
                        if (lt == T_INT && rt == T_INT) rt_kind = T_INT;
                        else if (lt == T_FLOAT || rt == T_FLOAT) rt_kind = T_FLOAT;
                        else if (lt == T_STR || rt == T_STR) rt_kind = T_STR;
                        break;

                    case TOK_EQ: case TOK_NE: case TOK_LT: case TOK_GT: case TOK_LE: case TOK_GE:
                        rt_kind = T_BOOL;
                        break;

                    case TOK_AMP: case TOK_BOR: case TOK_BXOR: case TOK_SHL: case TOK_SHR:
                        if (lt == T_INT && rt == T_INT) rt_kind = T_INT;
                        break;

                    case TOK_AND: case TOK_OR:
                        rt_kind = T_BOOL;
                        break;
                }
                if (!node->sem) node->sem = sem_new_node(SN_NONE);
                ((SemNode*)node->sem)->type_kind = rt_kind;
            }
            break;
        case AST_UNARY:
            resolve_node(node->operand, ctx);
            {
                int ot = node->operand && node->operand->sem ? ((SemNode*)node->operand->sem)->type_kind : T_UNKNOWN;
                int rt_kind = T_UNKNOWN;
                switch (node->op) {
                    case TOK_MINUS:
                        if (ot == T_INT) rt_kind = T_INT;
                        else if (ot == T_FLOAT) rt_kind = T_FLOAT;
                        break;
                    case TOK_NOT:
                        rt_kind = T_BOOL;
                        break;
                    case TOK_STAR:
                        rt_kind = T_UNKNOWN;
                        break;

                    default:
                        rt_kind = ot;
                        break;
                }
                if (!node->sem) node->sem = sem_new_node(SN_NONE);
                ((SemNode*)node->sem)->type_kind = rt_kind;
            }
            break;
        case AST_MEMBER:
            resolve_node(node->obj, ctx);
            node->sem = resolve_member(node, ctx);
            break;
        case AST_INDEX:
            resolve_node(node->obj, ctx);
            resolve_node(node->index, ctx);
            break;
        case AST_CALL:

            g_suppress_var_warn = 1;
            resolve_node(node->callee, ctx);
            g_suppress_var_warn = 0;
            for (size_t i = 0; i < node->args.len; i++)
                resolve_node((AstNode*)node->args.data[i], ctx);

            if (node->block_arg) {
                append_ui_block_end(node->block_arg, ctx);
                resolve_node(node->block_arg, ctx);
            }
            node->sem = resolve_call(node, ctx);
            break;
        case AST_METHODCALL:
            resolve_node(node->obj, ctx);
            for (size_t i = 0; i < node->args.len; i++)
                resolve_node((AstNode*)node->args.data[i], ctx);
            node->sem = resolve_methodcall(node, ctx);
            break;
        case AST_LIST_LIT:
        case AST_DICT_LIT:
            for (size_t i = 0; i < node->children.len; i++)
                resolve_node((AstNode*)node->children.data[i], ctx);
            break;
        case AST_NEW:

            {
                SemClass* c = sem_resolve_class_name(node->new_cls_name);

                sem_check_pkg_class_access(c, ctx, node->line, node->col);
                SemNode* n = sem_new_node(SN_CLASS);
                n->cls = c;

                SemMethod* ctor_method = c ? sem_find_method(c, "构造") : NULL;
                n->target_id = ctor_method ? ctor_method->id : 0;
                node->sem = n;
            }
            for (size_t i = 0; i < node->new_args.len; i++)
                resolve_node((AstNode*)node->new_args.data[i], ctx);
            break;

        case AST_PAIR:
            resolve_node(node->pair_left, ctx);
            resolve_node(node->pair_right, ctx);
            break;
        case AST_NAMED_ARG:
            resolve_node(node->lhs, ctx);
            break;
        case AST_COLOR_SUFFIX:
            resolve_node(node->base_expr, ctx);
            resolve_node(node->color_expr, ctx);
            if (node->alpha_expr) resolve_node(node->alpha_expr, ctx);
            for (size_t i = 0; i < node->named_args.len; i++)
                resolve_node(((AstNode*)node->named_args.data[i])->lhs, ctx);
            break;
        case AST_TRANSFORM:
            resolve_node(node->from_expr, ctx);
            resolve_node(node->to_expr, ctx);

            {
                int lt = node->from_expr && node->from_expr->sem ? ((SemNode*)node->from_expr->sem)->type_kind : T_UNKNOWN;
                int rt = node->to_expr && node->to_expr->sem ? ((SemNode*)node->to_expr->sem)->type_kind : T_UNKNOWN;
                int rt_kind = T_UNKNOWN;
                if (lt == T_INT && rt == T_INT) rt_kind = T_INT;
                else rt_kind = rt;
                if (!node->sem) node->sem = sem_new_node(SN_NONE);
                ((SemNode*)node->sem)->type_kind = rt_kind;
            }
            break;
        case AST_REF:
            resolve_node(node->operand, ctx);
            break;
        case AST_DEREF:
            resolve_node(node->operand, ctx);
            break;
        case AST_HOOKCALL: {

            SemMethod* h = sem_find_hook(node->method_name);
            if (h) {
                SemNode* n = sem_new_node(SN_FUNC);
                n->target_id = h->id;
                n->n_args = (int)node->args.len;
                n->type_kind = h->ret_type_kind;
                node->sem = n;
            } else {

                int mc = 0;
                const char* dot = strchr(node->method_name, '.');
                if (dot) {
                    char mod_buf[64];
                    size_t mod_len = (size_t)(dot - node->method_name);
                    if (mod_len < sizeof(mod_buf)) {
                        memcpy(mod_buf, node->method_name, mod_len);
                        mod_buf[mod_len] = '\0';
                        mc = lookup_modcall(mod_buf, dot + 1);
                    }
                }
                SemNode* n = sem_new_node(mc ? SN_MODCALL : SN_FUNC);
                n->modcall_id = mc;
                n->target_id = 0;
                n->n_args = (int)node->args.len;
                n->type_kind = T_UNKNOWN;
                node->sem = n;
            }
            for (size_t i = 0; i < node->args.len; i++)
                resolve_node((AstNode*)node->args.data[i], ctx);
            resolve_node(node->lhs, ctx);
            break;
        }
        case AST_MODCALL: {
        char mc_mname[256];
        snprintf(mc_mname, sizeof mc_mname, "%s.%s", node->mod_name, node->method_name);
        int mc = lookup_modcall(node->mod_name, node->method_name);
        if (mc != 0) bind_named_args_modcall(node, mc_mname);
        SemNode* n = NULL;
        int ui_fallback = 0;
        if (mc == 0) {

            if (node->mod_name && (strcmp(node->mod_name, "界面") == 0 || strcmp(node->mod_name, "主题") == 0)) {
                char uifn[256];
                snprintf(uifn, sizeof uifn, "%s_%s", node->mod_name, node->method_name ? node->method_name : "");
                SemMethod* ui_fn = sem_find_topfunc(uifn);
                if (ui_fn) {
                    n = sem_new_node(SN_FUNC);
                    n->target_id = ui_fn->id;
                    n->n_args = (int)node->args.len;
                    n->type_kind = ui_fn->ret_type_kind;
                    ui_fallback = 1;
                }

            }

            char hname[256];
            snprintf(hname, sizeof hname, "%s.%s", node->mod_name, node->method_name);
            SemMethod* ph = sem_find_hook(hname);
            if (ph) {
                n = sem_new_node(SN_FUNC);
                n->target_id = ph->id;
                n->n_args = (int)node->args.len;
                n->type_kind = ph->ret_type_kind;
            }

            if (!n && node->mod_name && node->method_name &&
                strcmp(node->mod_name, "输入") == 0 && strcmp(node->method_name, "处理") == 0) {
                SemMethod* th = sem_find_topfunc("__输入处理");
                if (th) {
                    n = sem_new_node(SN_FUNC);
                    n->target_id = th->id;
                    n->n_args = (int)node->args.len;
                    n->type_kind = th->ret_type_kind;
                } else {
                    error_at(node->line, node->col,
                        "「输入.处理」需要程序包含 监听(事件:...) 事件订阅");
                }
            }
        }
        if (!n) {
            n = sem_new_node(SN_MODCALL);
            n->modcall_id = mc;
            n->n_args = (int)node->args.len;
        }
        node->sem = n;
        for (size_t i = 0; i < node->args.len; i++)
            resolve_node((AstNode*)node->args.data[i], ctx);

        for (size_t i = 0; i < node->second_args.len; i++)
            resolve_node((AstNode*)node->second_args.data[i], ctx);

        if (ui_fallback && node->block_arg) append_ui_block_end(node->block_arg, ctx);
        if (node->block_arg) resolve_node(node->block_arg, ctx);
        break;
    }
        case AST_BUTTON_SUFFIX: {
            if (node->base_expr) {
                resolve_node(node->base_expr, ctx);
                node->sem = node->base_expr->sem;
            }
            break;
        }
        case AST_BUTTON_HANDLER:
            if (node->fn_body) resolve_node(node->fn_body, ctx);
            break;
        case AST_FUNC: {

            SemMethod* sm = (SemMethod*)calloc(1, sizeof(SemMethod));
            sm->name = atl_strdup("<lambda>");
            sm->owner = NULL;
            sm->func = node;
            sm->nparams = (int)node->fn_params.len;
            sm->id = g_next_id++;
            sm->kind = 3;
            vec_push(&g_sem_lambdas, sm);
            SemNode* n = sem_new_node(SN_LAMBDA);
            n->target_id = sm->id;
            node->sem = n;

            sem_analyze_func_sm(node, NULL, sm);
            break;
        }
        case AST_WAIT:
            resolve_node(node->wait_expr, ctx);
            break;
        case AST_INPUT:
            resolve_node(node->in_prompt, ctx);
            resolve_node(node->in_target, ctx);
            break;
        case AST_DESTROY: {

            resolve_node(node->operand, ctx);
            SemClass* cls = NULL;
            if (node->operand && node->operand->type == AST_VAR && node->operand->sval) {
                cls = sem_find_local_type(ctx->func, node->operand->sval);
                if (!cls) cls = sem_find_field_type(ctx->cls, sem_find_field(ctx->cls, node->operand->sval));
                if (!cls) cls = sem_find_global_type(node->operand->sval);
            }
            if (!cls && node->operand && node->operand->sem) {
                SemNode* os = (SemNode*)node->operand->sem;
                if (os->kind == SN_MEM_FIELD && os->cls) cls = os->cls;
            }
            SemNode* n = sem_new_node(SN_CLASS);
            n->cls = cls;
            if (cls) {

                char dtor_name[256];
                snprintf(dtor_name, sizeof dtor_name, "~%s", cls->name);
                SemMethod* dm = sem_find_method(cls, dtor_name);
                n->target_id = dm ? dm->id : 0;
            }
            node->sem = n;
            break;
        }
        case AST_SHOW:
            for (size_t i = 0; i < node->show_args.len; i++)
                resolve_node((AstNode*)node->show_args.data[i], ctx);
            break;
        case AST_LISTEN:
            resolve_node(node->listen_cond, ctx);
            resolve_node(node->listen_body, ctx);
            break;
        case AST_LISTEN_EVENT: {

            int evid = 0;
            if (node->event_expr && node->event_expr->type == AST_MODCALL &&
                node->event_expr->mod_name && strcmp(node->event_expr->mod_name, "输入") == 0) {
                evid = event_id_lookup(node->event_expr->method_name);
            }
            if (evid == 0) {
                const char* evname = "?";
                char ebuf[128];
                if (node->event_expr && node->event_expr->type == AST_MODCALL &&
                    node->event_expr->method_name) {
                    snprintf(ebuf, sizeof ebuf, "输入.%s", node->event_expr->method_name);
                    evname = ebuf;
                }
                error_at(node->line, node->col,
                    "未知事件「%s」(支持: 输入.键盘按下/键盘松开/鼠标移动/鼠标点击/鼠标抬起/滚轮/关闭窗口/大小变化/字符输入)",
                    evname);
            }

            AstNode* key_filter = NULL;
            for (size_t i = 0; i < node->filters.len; i++) {
                AstNode* fa = (AstNode*)node->filters.data[i];
                if (!fa || fa->type != AST_NAMED_ARG) continue;
                if (strcmp(fa->sval, "键") == 0) {
                    if (key_filter) error_at(fa->line, fa->col, "重复的过滤器「键」");
                    AstNode* fv = fa->lhs;

                    if (fv && fv->type == AST_CALL && fv->callee &&
                        fv->callee->type == AST_VAR && fv->callee->sval &&
                        strcmp(fv->callee->sval, "码点") == 0) {
                        key_filter = fv;
                    } else if (fv && fv->type == AST_LITERAL && fv->lit_kind == LIT_STRING) {
                        AstNode* cpc = ast_new(AST_CALL, fv->line, fv->col);
                        cpc->callee = ast_var("码点", fv->line, fv->col);
                        vec_push(&cpc->args, fv);
                        fa->lhs = cpc;
                        key_filter = cpc;
                    } else if (fv && fv->type == AST_LITERAL && fv->lit_kind == LIT_INT) {
                        key_filter = fv;
                    } else if (fv && fv->type == AST_VAR && fv->sval &&
                               (strcmp(fv->sval, "左") == 0 || strcmp(fv->sval, "右") == 0 ||
                                strcmp(fv->sval, "中") == 0)) {

                        long long bcode = 1;
                        if (strcmp(fv->sval, "右") == 0) bcode = 2;
                        else if (strcmp(fv->sval, "中") == 0) bcode = 3;
                        AstNode* bl = ast_literal_int(bcode, fv->line, fv->col);
                        fa->lhs = bl;
                        key_filter = bl;
                    } else {
                        error_at(fa->line, fa->col,
                            "过滤器「键」的值仅支持 字符串/整数/鼠标按钮名(左/右/中)");
                    }
                } else {
                    error_at(fa->line, fa->col, "未知事件过滤器「%s」(M1 仅支持 键)",
                             fa->sval ? fa->sval : "?");
                }
            }

            AstNode* cc = ast_new(AST_CALL, node->line, node->col);
            cc->callee = ast_var("__事件订阅", node->line, node->col);
            vec_push(&cc->args, ast_literal_int(evid, node->line, node->col));
            vec_push(&cc->args, key_filter ? key_filter : ast_literal_int(0, node->line, node->col));
            vec_push(&cc->args, node->lambda_func);
            vec_push(&cc->args, ast_literal_int(0, node->line, node->col));
            node->call_node = cc;

            resolve_node(cc, ctx);
            node->sem = cc->sem;
            break;
        }
        case AST_WHEN: {

            AstNode* wc_r = ast_new(AST_CALL, node->line, node->col);
            wc_r->callee = ast_var("__控件事件", node->line, node->col);
            vec_push(&wc_r->args, ast_literal_str(node->method_name ? node->method_name : "", node->line, node->col));
            vec_push(&wc_r->args, node->lambda_func);
            node->call_node = wc_r;

            resolve_node(wc_r, ctx);
            node->sem = wc_r->sem;
            break;
        }
        case AST_TRY:
            resolve_node(node->then_block, ctx);
            if (node->catch_var) {

                SemLocal* l = sem_find_local(ctx->func, node->catch_var);
                if (l) node->sem = sem_new_node2(SN_LOCAL, l->offset);
            }
            resolve_node(node->catch_block, ctx);
            resolve_node(node->finally_block, ctx);
            break;
        case AST_THROW:
            resolve_node(node->operand, ctx);
            break;
        case AST_GAMES:
            resolve_node(node->games_body, ctx);
            break;
        case AST_ASM:
            break;
        case AST_READFILE:
            resolve_node(node->rf_body, ctx);
            break;
        case AST_EXPRSTMT:
            resolve_node(node->operand, ctx);
            break;
        case AST_LIST_DECL:
        case AST_ARRAY_DECL:
        case AST_GROUP_DECL:

            if (node->sval) {
                node->sem = resolve_var(node->sval, ctx, node->line, node->col);
            }
            resolve_node(node->arr_init, ctx);
            break;
        case AST_LITERAL:
            switch (node->lit_kind) {
                case LIT_INT:    node->sem = sem_new_node(SN_NONE); ((SemNode*)node->sem)->type_kind = T_INT; break;
                case LIT_FLOAT:  node->sem = sem_new_node(SN_NONE); ((SemNode*)node->sem)->type_kind = T_FLOAT; break;
                case LIT_STRING: node->sem = sem_new_node(SN_NONE); ((SemNode*)node->sem)->type_kind = T_STR; break;
                case LIT_TRUE:
                case LIT_FALSE:  node->sem = sem_new_node(SN_NONE); ((SemNode*)node->sem)->type_kind = T_BOOL; break;
                case LIT_NULL:   node->sem = sem_new_node(SN_NONE); ((SemNode*)node->sem)->type_kind = T_NULL; break;
            }
            break;
        default:
            break;
    }
}

void sem_analyze_func(AstNode* func, SemClass* owner_cls) {
    sem_analyze_func_sm(func, owner_cls, NULL);
}

static int infer_return_type(AstNode* node) {
    if (!node) return T_UNKNOWN;
    int rt = T_UNKNOWN;
    switch (node->type) {
        case AST_BLOCK:
            for (size_t i = 0; i < node->children.len; i++) {
                int t = infer_return_type((AstNode*)node->children.data[i]);
                if (t == T_UNKNOWN) continue;
                if (rt == T_UNKNOWN) rt = t;
                else if (rt != t) return T_UNKNOWN;
            }
            return rt;
        case AST_RETURN:
            if (node->ret_value && node->ret_value->sem) {
                return ((SemNode*)node->ret_value->sem)->type_kind;
            }
            return T_NULL;
        case AST_IF:
            rt = infer_return_type(node->then_block);
            int rt2 = infer_return_type(node->else_block);
            if (rt == T_UNKNOWN) return rt2;
            if (rt2 == T_UNKNOWN) return rt;
            if (rt != rt2) return T_UNKNOWN;
            return rt;
        case AST_LOOP:
            return infer_return_type(node->loop_body);
        default:
            return T_UNKNOWN;
    }
}

static int is_param_name(SemFunc* sf, const char* name) {
    if (!sf || !name) return 0;
    size_t lim = sf->nparams;
    if (lim > sf->locals.len) lim = sf->locals.len;
    for (size_t i = 0; i < lim; i++) {
        SemLocal* l = (SemLocal*)sf->locals.data[i];
        if (l->name && strcmp(l->name, name) == 0) return 1;
    }
    return 0;
}

static void infer_param_types(AstNode* node, SemFunc* sf) {
    if (!node) return;
    switch (node->type) {
        case AST_BLOCK:
            for (size_t i = 0; i < node->children.len; i++)
                infer_param_types((AstNode*)node->children.data[i], sf);
            break;
        case AST_VARDECL:
            for (size_t i = 0; i < node->var_inits.len; i++)
                if (node->var_inits.data[i])
                    infer_param_types((AstNode*)node->var_inits.data[i], sf);
            break;
        case AST_ASSIGN:
            if (node->lhs) infer_param_types(node->lhs, sf);
            if (node->rhs) infer_param_types(node->rhs, sf);
            break;
        case AST_IF:
            infer_param_types(node->cond, sf);
            infer_param_types(node->then_block, sf);
            infer_param_types(node->else_block, sf);
            break;
        case AST_LOOP:
            infer_param_types(node->loop_init, sf);
            infer_param_types(node->loop_cond, sf);
            infer_param_types(node->loop_step, sf);
            infer_param_types(node->loop_count, sf);
            infer_param_types(node->loop_item, sf);
            infer_param_types(node->loop_body, sf);
            break;
        case AST_RETURN:
            infer_param_types(node->ret_value, sf);
            break;
        case AST_BINARY: {
            if (node->lhs) infer_param_types(node->lhs, sf);
            if (node->rhs) infer_param_types(node->rhs, sf);
            int op = node->op;
            int is_int_op = (op == TOK_PLUS || op == TOK_MINUS || op == TOK_STAR ||
                             op == TOK_SLASH || op == TOK_PERCENT ||
                             op == TOK_EQ || op == TOK_NE || op == TOK_LT ||
                             op == TOK_GT || op == TOK_LE || op == TOK_GE ||
                             op == TOK_AMP || op == TOK_BOR || op == TOK_BXOR ||
                             op == TOK_SHL || op == TOK_SHR);
            if (!is_int_op) break;

            if (node->lhs && node->lhs->type == AST_VAR && node->lhs->sval &&
                node->rhs && node->rhs->sem) {
                int rt = ((SemNode*)node->rhs->sem)->type_kind;
                if (rt == T_INT && is_param_name(sf, node->lhs->sval)) {
                    SemLocal* l = sem_find_local(sf, node->lhs->sval);
                    if (l && l->type_kind == T_UNKNOWN) l->type_kind = T_INT;
                }
            }

            if (node->rhs && node->rhs->type == AST_VAR && node->rhs->sval &&
                node->lhs && node->lhs->sem) {
                int lt = ((SemNode*)node->lhs->sem)->type_kind;
                if (lt == T_INT && is_param_name(sf, node->rhs->sval)) {
                    SemLocal* l = sem_find_local(sf, node->rhs->sval);
                    if (l && l->type_kind == T_UNKNOWN) l->type_kind = T_INT;
                }
            }
            break;
        }
        case AST_UNARY:
            if (node->operand) infer_param_types(node->operand, sf);
            break;
        case AST_CALL:
            if (node->callee) infer_param_types(node->callee, sf);
            for (size_t i = 0; i < node->args.len; i++)
                infer_param_types((AstNode*)node->args.data[i], sf);
            break;
        case AST_METHODCALL:
            if (node->obj) infer_param_types(node->obj, sf);
            for (size_t i = 0; i < node->args.len; i++)
                infer_param_types((AstNode*)node->args.data[i], sf);
            break;
        case AST_MEMBER:
            if (node->obj) infer_param_types(node->obj, sf);
            break;
        case AST_INDEX:
            if (node->obj) infer_param_types(node->obj, sf);
            if (node->index) infer_param_types(node->index, sf);
            break;
        case AST_LIST_LIT:
        case AST_DICT_LIT:
            for (size_t i = 0; i < node->children.len; i++)
                infer_param_types((AstNode*)node->children.data[i], sf);
            break;
        case AST_LISTEN_EVENT:

            if (node->call_node) infer_param_types(node->call_node, sf);
            break;
        default:
            break;
    }
}

void sem_analyze_func_sm(AstNode* func, SemClass* owner_cls, SemMethod* sm) {
    SemFunc* sf = (SemFunc*)calloc(1, sizeof(SemFunc));
    sf->owner_cls = owner_cls;

    sf->pkg_name = (sm && sm->pkg_name) ? atl_strdup(sm->pkg_name) : NULL;
    vec_init(&sf->locals);

    if (func->type == AST_HOOK) {

        sf->nparams = (int)func->hk_param_types.len;
        for (size_t i = 0; i < func->hk_param_types.len; i++) {
            char pname[32];
            snprintf(pname, sizeof pname, "参数%d", (int)(i + 1));
            SemLocal* pl = sem_add_local(sf, pname);

            const char* tn = (const char*)func->hk_param_types.data[i];
            if (tn && strcmp(tn, "字符串") == 0) pl->type_kind = T_STR;
        }
    } else {
        sf->nparams = (int)func->fn_params.len;
        for (size_t i = 0; i < func->fn_params.len; i++) {
            char* pn = (char*)func->fn_params.data[i];
            sem_add_local(sf, pn);
        }
    }

    if (func->sem == NULL) {
        func->sem = sf;
    }
    if (sm) {
        sm->sem_func = sf;
    }

    SemCtx ctx;
    ctx.func = sf;
    ctx.cls = owner_cls;
    collect_locals(func->fn_body, &ctx);

    for (size_t i = 0; i < sf->locals.len; i++) {
        SemLocal* l = (SemLocal*)sf->locals.data[i];
        l->offset = -(int)((i + 1) * 8);
    }

    int locals_bytes = (int)sf->locals.len * 8;
    int temp_slots = 32;
    int frame = locals_bytes + temp_slots * 8;

    frame = (frame + 15) & ~15;
    sf->frame_size = frame;

    int is_lambda = (sm && sm->kind == 3);
    for (int iter = 0; iter < 4; iter++) {
        resolve_node(func->fn_body, &ctx);
        if (!is_lambda) {
            infer_param_types(func->fn_body, sf);
        }
        if (sm) {
            int new_ret = is_lambda ? T_UNKNOWN : infer_return_type(func->fn_body);
            if (new_ret == sm->ret_type_kind && iter > 0) break;
            sm->ret_type_kind = new_ret;
        } else {
            if (iter > 0) break;
        }
    }
}

static int is_entry_name(const char* name) {
    if (!name) return 0;

    if (strncmp(name, "测试", 6) == 0) return 1;
    if (strncmp(name, "运行", 6) == 0) return 1;
    return 0;
}

static void collect_entries(void) {
    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* c = (SemClass*)g_sem_classes.data[i];
        if (c->is_interface) continue;
        for (size_t j = 0; j < c->methods.len; j++) {
            SemMethod* m = (SemMethod*)c->methods.data[j];
            if (is_entry_name(m->name)) {
                SemEntry e;
                e.cls = c;
                e.method = m;
                vec_push(&g_sem_entries, malloc(sizeof(SemEntry)));
                memcpy(g_sem_entries.data[g_sem_entries.len - 1], &e, sizeof(SemEntry));
            }
        }
    }
}

static int dcs_reject(const char** why, const char* msg) {
    if (why && !*why) *why = msg;
    return 0;
}

static int g_dcs_line = 0;
static int g_dcs_otc_count = 0;

static int dcs_local_index(SemFunc* sf, const char* name) {
    if (!sf || !name) return -1;
    for (size_t i = 0; i < sf->locals.len; i++) {
        SemLocal* l = (SemLocal*)sf->locals.data[i];
        if (l->name && strcmp(l->name, name) == 0) return (int)i;
    }
    return -1;
}

static SemMethod* dcs_find_by_id(int id) {
    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* c = (SemClass*)g_sem_classes.data[i];
        for (size_t j = 0; j < c->methods.len; j++) {
            SemMethod* m = (SemMethod*)c->methods.data[j];
            if (m->id == id) return m;
        }
    }
    for (size_t i = 0; i < g_sem_funcs.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
        if (m->id == id) return m;
    }
    for (size_t i = 0; i < g_sem_hooks.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_hooks.data[i];
        if (m->id == id) return m;
    }
    for (size_t i = 0; i < g_sem_lambdas.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_lambdas.data[i];
        if (m->id == id) return m;
    }
    return NULL;
}

static void dcs_collect_all(Vec* out) {
    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* c = (SemClass*)g_sem_classes.data[i];
        for (size_t j = 0; j < c->methods.len; j++)
            vec_push(out, c->methods.data[j]);
    }
    for (size_t i = 0; i < g_sem_funcs.len; i++) vec_push(out, g_sem_funcs.data[i]);
    for (size_t i = 0; i < g_sem_hooks.len; i++) vec_push(out, g_sem_hooks.data[i]);
    for (size_t i = 0; i < g_sem_lambdas.len; i++) vec_push(out, g_sem_lambdas.data[i]);
}

static int dcs_expr_ok(AstNode* e, SemFunc* sf, const char** why) {
    if (!e) return 1;
    g_dcs_line = e->line;
    switch (e->type) {
        case AST_LITERAL:
            if (e->lit_kind == LIT_INT || e->lit_kind == LIT_TRUE || e->lit_kind == LIT_FALSE)
                return 1;
            return dcs_reject(why, "非整数常量（浮点/字符串/空）");
        case AST_VAR: {
            SemNode* sn = (SemNode*)e->sem;
            if (!sn) return dcs_reject(why, "变量无语义信息");
            if (sn->kind == SN_CONST) return 1;
            if (sn->kind != SN_LOCAL) return dcs_reject(why, "全局/成员/内建变量读写");
            int idx = dcs_local_index(sf, e->sval);
            if (idx < 0) return dcs_reject(why, "局部变量未找到");

            if (idx < sf->nparams) return 1;
            SemLocal* l = (SemLocal*)sf->locals.data[idx];
            if (l->type_kind != T_INT && l->type_kind != T_BOOL)
                return dcs_reject(why, "局部变量域不是 INT");
            return 1;
        }
        case AST_MEMBER: {
            SemNode* sn = (SemNode*)e->sem;
            if (sn && sn->kind == SN_MEM_ENUM) return 1;
            return dcs_reject(why, "成员访问（字符串/容器/类字段）");
        }
        case AST_BINARY: {
            int op = e->op;
            int allowed = (op == TOK_PLUS || op == TOK_MINUS || op == TOK_STAR ||
                           op == TOK_PERCENT || op == TOK_EQ || op == TOK_NE ||
                           op == TOK_LT || op == TOK_GT || op == TOK_LE ||
                           op == TOK_GE || op == TOK_AND || op == TOK_OR);
            if (!allowed) return dcs_reject(why, "运算符不在 v1 INT 白名单");
            if (!dcs_expr_ok(e->lhs, sf, why)) return 0;
            return dcs_expr_ok(e->rhs, sf, why);
        }
        case AST_UNARY:
            if (e->op == TOK_MINUS || e->op == TOK_NOT)
                return dcs_expr_ok(e->operand, sf, why);
            if (e->op == TOK_INC || e->op == TOK_DEC)
                return dcs_expr_ok(e->operand, sf, why);
            return dcs_reject(why, "取引用/未知一元运算");
        case AST_CALL: {
            SemNode* sn = (SemNode*)e->sem;
            if (!sn) return dcs_reject(why, "调用无语义信息");
            for (size_t i = 0; i < e->args.len; i++) {
                if (!dcs_expr_ok((AstNode*)e->args.data[i], sf, why)) return 0;
            }
            if (sn->kind == SN_FUNC || sn->kind == SN_METHOD || sn->kind == SN_PKGFUNC) {
                SemMethod* callee = dcs_find_by_id(sn->target_id);
                if (!callee) return dcs_reject(why, "被调函数未解析");
                if (!callee->sem_func || !callee->sem_func->dom_closed)
                    return dcs_reject(why, "被调函数域不闭合");
                if (callee->sem_func->dom_ret != DOM_INT)
                    return dcs_reject(why, "被调函数返回域不是 INT");
                return 1;
            }
            return dcs_reject(why, "内建/派发/lambda 调用结果被使用");
        }
        default:
            return dcs_reject(why, "非 v1 INT 域表达式（容器/浮点/引用等）");
    }
}

int sem_dcs_int_provable(AstNode* e, SemFunc* sf) {
    if (!e) return 0;
    switch (e->type) {
        case AST_LITERAL:
            return (e->lit_kind == LIT_INT || e->lit_kind == LIT_TRUE || e->lit_kind == LIT_FALSE);
        case AST_VAR: {
            SemNode* sn = (SemNode*)e->sem;
            if (!sn) return 0;
            if (sn->kind == SN_CONST) return 1;
            if (sn->kind != SN_LOCAL) return 0;
            int idx = dcs_local_index(sf, e->sval);
            if (idx < 0) return 0;
            SemLocal* l = (SemLocal*)sf->locals.data[idx];
            return l->type_kind == T_INT;
        }
        case AST_MEMBER: {
            SemNode* sn = (SemNode*)e->sem;
            return sn && sn->kind == SN_MEM_ENUM;
        }
        case AST_BINARY: {

            int op = e->op;
            int ok = (op == TOK_PLUS || op == TOK_MINUS || op == TOK_STAR ||
                      op == TOK_PERCENT || op == TOK_AMP || op == TOK_BOR ||
                      op == TOK_BXOR || op == TOK_SHL || op == TOK_SHR);
            if (!ok) return 0;
            return sem_dcs_int_provable(e->lhs, sf) && sem_dcs_int_provable(e->rhs, sf);
        }
        case AST_CALL: {
            SemNode* sn = (SemNode*)e->sem;
            return sn && sn->fast_call == 1;
        }
        default:
            return 0;
    }
}

static int dcs_lvalue_int_ok(AstNode* lhs, SemFunc* sf, const char** why) {
    if (!lhs || lhs->type != AST_VAR)
        return dcs_reject(why, "赋值目标不是局部变量");
    SemNode* sn = (SemNode*)lhs->sem;
    if (!sn || sn->kind != SN_LOCAL)
        return dcs_reject(why, "写入全局/字段");
    int idx = dcs_local_index(sf, lhs->sval);
    if (idx < 0) return dcs_reject(why, "局部变量未找到");
    if (idx < sf->nparams) return 1;
    SemLocal* l = (SemLocal*)sf->locals.data[idx];
    if (l->type_kind != T_INT && l->type_kind != T_BOOL)
        return dcs_reject(why, "赋值目标域不是 INT");
    return 1;
}

static int dcs_stmt_ok(AstNode* s, SemFunc* sf, const char** why) {
    if (!s) return 1;
    g_dcs_line = s->line;
    switch (s->type) {
        case AST_BLOCK:
            for (size_t i = 0; i < s->children.len; i++) {
                if (!dcs_stmt_ok((AstNode*)s->children.data[i], sf, why)) return 0;
            }
            return 1;
        case AST_VARDECL:
            if (s->var_type_tag != 0) return dcs_reject(why, "列表/数组/组集声明");
            for (size_t i = 0; i < s->var_inits.len; i++) {
                if (!dcs_expr_ok((AstNode*)s->var_inits.data[i], sf, why)) return 0;
            }
            return 1;
        case AST_ASSIGN: {
            if (!dcs_lvalue_int_ok(s->lhs, sf, why)) return 0;
            if (s->op == TOK_INC || s->op == TOK_DEC) return 1;
            if (s->op != TOK_ASSIGN && s->op != TOK_PLUSEQ && s->op != TOK_MINUSEQ)
                return dcs_reject(why, "未知赋值运算");
            return dcs_expr_ok(s->rhs, sf, why);
        }
        case AST_IF:
            if (!dcs_expr_ok(s->cond, sf, why)) return 0;
            if (!dcs_stmt_ok(s->then_block, sf, why)) return 0;
            return dcs_stmt_ok(s->else_block, sf, why);
        case AST_LOOP: {
            if (s->loop_kind == LOOP_FOREACH)
                return dcs_reject(why, "foreach 容器迭代");
            if (s->loop_kind == LOOP_CFOR) {
                if (!dcs_stmt_ok(s->loop_init, sf, why)) return 0;
                if (!dcs_expr_ok(s->loop_cond, sf, why)) return 0;
                if (!dcs_stmt_ok(s->loop_step, sf, why)) return 0;
            } else if (s->loop_kind == LOOP_COUNT) {
                if (!dcs_expr_ok(s->loop_count, sf, why)) return 0;
            } else if (s->loop_kind == LOOP_COND || s->loop_kind == LOOP_UNTIL) {
                if (!dcs_expr_ok(s->loop_cond, sf, why)) return 0;
            }
            return dcs_stmt_ok(s->loop_body, sf, why);
        }
        case AST_RETURN:
            return s->ret_value ? dcs_expr_ok(s->ret_value, sf, why) : 1;
        case AST_BREAK:
        case AST_CONTINUE:
            return 1;
        case AST_EXPRSTMT: {
            AstNode* op = s->operand;
            if (!op) return 1;
            if (op->type == AST_CALL || op->type == AST_METHODCALL ||
                op->type == AST_MODCALL || op->type == AST_HOOKCALL) {

                return 1;
            }

            if (op->type == AST_UNARY && (op->op == TOK_INC || op->op == TOK_DEC))
                return dcs_lvalue_int_ok(op->operand, sf, why);
            return dcs_reject(why, "非调用表达式语句");
        }
        default:
            return dcs_reject(why, "不支持的语句（容器/字符串/异步/异常/汇编/显示等）");
    }
}

static const char* dcs_candidate_reason(SemMethod* m) {
    if (!m || !m->func || !m->sem_func) return "无函数体/无语义帧";
    if (!m->func->fn_body) return "无函数体（接口/抽象声明）";
    if (m->kind == 3) return "lambda 通过函数指针间接调用";
    if (m->kind == 2) return "引子按名动态调用";
    if (m->is_ctor) return "构造函数返回实例";
    if (m->sem_func->nparams > 4) return "参数超过 4 个（v1 放弃特化）";
    return NULL;
}

static void dcs_return_profile(AstNode* n, int* has_val, int* has_bare) {
    if (!n) return;
    switch (n->type) {
        case AST_RETURN:
            if (n->ret_value) *has_val = 1; else *has_bare = 1;
            return;
        case AST_BLOCK:
            for (size_t i = 0; i < n->children.len; i++)
                dcs_return_profile((AstNode*)n->children.data[i], has_val, has_bare);
            return;
        case AST_IF:
            dcs_return_profile(n->then_block, has_val, has_bare);
            dcs_return_profile(n->else_block, has_val, has_bare);
            return;
        case AST_LOOP:
            dcs_return_profile(n->loop_body, has_val, has_bare);
            return;
        case AST_TRY:
            dcs_return_profile(n->then_block, has_val, has_bare);
            dcs_return_profile(n->catch_block, has_val, has_bare);
            dcs_return_profile(n->finally_block, has_val, has_bare);
            return;
        case AST_READFILE:
            dcs_return_profile(n->rf_body, has_val, has_bare);
            return;
        case AST_SELECT:
            for (size_t i = 0; i < n->children.len; i++) {
                AstNode* c = (AstNode*)n->children.data[i];
                for (size_t j = 0; j < c->children.len; j++)
                    dcs_return_profile((AstNode*)c->children.data[j], has_val, has_bare);
            }
            return;
        default:
            return;
    }
}

static void dcs_analyze(void) {
    g_dcs_otc_count = 0;
    Vec all; vec_init(&all);
    dcs_collect_all(&all);

    for (size_t i = 0; i < all.len; i++) {
        SemMethod* m = (SemMethod*)all.data[i];
        SemFunc* sf = m ? m->sem_func : NULL;
        if (!sf) continue;
        int has_val = 0, has_bare = 0;
        dcs_return_profile(m->func->fn_body, &has_val, &has_bare);
        sf->dom_closed = 1;

        sf->dom_ret = (has_val && !has_bare) ? DOM_INT : DOM_TOP;
        sf->dom_reason[0] = 0;
        sf->n_dom_params = sf->nparams;
        if (sf->nparams > 0) {
            if (!sf->dom_params)
                sf->dom_params = (int*)calloc((size_t)sf->nparams, sizeof(int));
            for (int p = 0; p < sf->nparams; p++) sf->dom_params[p] = DOM_INT;
        }
    }

    int changed = 1;
    for (int iter = 0; iter < 32 && changed; iter++) {
        changed = 0;
        for (size_t i = 0; i < all.len; i++) {
            SemMethod* m = (SemMethod*)all.data[i];
            SemFunc* sf = m ? m->sem_func : NULL;
            if (!sf || !sf->dom_closed) continue;
            const char* why = dcs_candidate_reason(m);
            if (!why) {
                if (!dcs_stmt_ok(m->func->fn_body, sf, &why) && !why)
                    why = "函数体含未定域";
            }
            if (why) {
                sf->dom_closed = 0;
                snprintf(sf->dom_reason, sizeof sf->dom_reason, "%s", why);
                sf->dom_line = g_dcs_line;
                changed = 1;
            }
        }
    }

    for (size_t i = 0; i < all.len; i++) {
        SemMethod* m = (SemMethod*)all.data[i];
        SemFunc* sf = m ? m->sem_func : NULL;
        if (!sf) continue;
        if (!sf->dom_closed && sf->dom_params) {
            for (int p = 0; p < sf->n_dom_params; p++) sf->dom_params[p] = DOM_TOP;
            sf->dom_ret = DOM_TOP;
        } else if (sf->dom_closed) {

            int has_val = 0, has_bare = 0;
            dcs_return_profile(m->func->fn_body, &has_val, &has_bare);
            sf->dom_ret = (has_val && !has_bare) ? DOM_INT : DOM_TOP;
        }
    }
    vec_free(&all);
}

static void dcs_mark_walk(AstNode* n, SemFunc* sf) {
    if (!n) return;
    if (n->type == AST_FUNC) return;
    if (n->type == AST_CALL) {
        SemNode* s = (SemNode*)n->sem;
        if (s && (s->kind == SN_FUNC || s->kind == SN_METHOD || s->kind == SN_PKGFUNC)) {
            SemMethod* callee = dcs_find_by_id(s->target_id);
            if (callee && callee->sem_func && callee->func &&
                callee->sem_func->dom_closed && callee->sem_func->nparams <= 4 &&
                callee->ret_type_kind == T_INT &&
                callee->kind != 2 && callee->kind != 3 && !callee->is_ctor &&
                n->args.len == (size_t)callee->sem_func->nparams && n->args.len <= 4) {
                int ok = 1;
                for (size_t i = 0; i < n->args.len; i++) {
                    if (!sem_dcs_int_provable((AstNode*)n->args.data[i], sf)) { ok = 0; break; }
                }
                if (ok) {
                    s->fast_call = 1;
                    s->type_kind = T_INT;
                }
            }
        }

        if (g_opt.fast_otc && s && !s->fast_call && !s->otc_id &&
            (s->kind == SN_FUNC || s->kind == SN_PKGFUNC)) {
            SemMethod* callee = dcs_find_by_id(s->target_id);
            if (callee && callee->kind == 1 && callee->func && callee->sem_func &&
                callee->sem_func->dom_closed && callee->sem_func->nparams <= 4 &&
                callee->ret_type_kind == T_INT && !callee->is_ctor &&
                n->args.len == (size_t)callee->sem_func->nparams &&
                n->args.len >= 1 && n->args.len <= 4) {
                int all_boxed = 1;
                for (int i = 0; i < callee->sem_func->nparams; i++) {
                    SemLocal* pl = (SemLocal*)callee->sem_func->locals.data[i];
                    if (pl->type_kind == T_INT) { all_boxed = 0; break; }
                }
                if (all_boxed) s->otc_id = ++g_dcs_otc_count;
            }
        }
    }
    dcs_mark_walk(n->lhs, sf);
    dcs_mark_walk(n->rhs, sf);
    dcs_mark_walk(n->operand, sf);
    dcs_mark_walk(n->obj, sf);
    dcs_mark_walk(n->index, sf);
    dcs_mark_walk(n->callee, sf);
    dcs_mark_walk(n->cond, sf);
    dcs_mark_walk(n->then_block, sf);
    dcs_mark_walk(n->else_block, sf);
    dcs_mark_walk(n->ret_value, sf);
    dcs_mark_walk(n->loop_init, sf);
    dcs_mark_walk(n->loop_cond, sf);
    dcs_mark_walk(n->loop_count, sf);
    dcs_mark_walk(n->loop_step, sf);
    dcs_mark_walk(n->loop_body, sf);
    dcs_mark_walk(n->loop_item, sf);
    dcs_mark_walk(n->loop_item2, sf);
    dcs_mark_walk(n->catch_block, sf);
    dcs_mark_walk(n->finally_block, sf);
    dcs_mark_walk(n->rf_body, sf);
    for (size_t i = 0; i < n->children.len; i++)
        dcs_mark_walk((AstNode*)n->children.data[i], sf);
    for (size_t i = 0; i < n->args.len; i++)
        dcs_mark_walk((AstNode*)n->args.data[i], sf);
    for (size_t i = 0; i < n->second_args.len; i++)
        dcs_mark_walk((AstNode*)n->second_args.data[i], sf);
    for (size_t i = 0; i < n->var_inits.len; i++)
        dcs_mark_walk((AstNode*)n->var_inits.data[i], sf);
    for (size_t i = 0; i < n->show_args.len; i++)
        dcs_mark_walk((AstNode*)n->show_args.data[i], sf);
}

static void dcs_mark_fast_calls(void) {
    if (g_opt.no_fastfn || g_opt.flash == -1) return;
    Vec all; vec_init(&all);
    dcs_collect_all(&all);
    for (size_t i = 0; i < all.len; i++) {
        SemMethod* m = (SemMethod*)all.data[i];
        if (m && m->func && m->func->fn_body && m->sem_func)
            dcs_mark_walk(m->func->fn_body, m->sem_func);
    }
    vec_free(&all);
}

static void dcs_report(void) {
    Vec all; vec_init(&all);
    dcs_collect_all(&all);
    int total = 0, cand = 0, closed = 0;
    int dbg = getenv("ATL_DCS_DEBUG") != NULL;
    struct { const char* r; int n; } hist[32];
    int hn = 0;
    memset(hist, 0, sizeof hist);
    for (size_t i = 0; i < all.len; i++) {
        SemMethod* m = (SemMethod*)all.data[i];
        SemFunc* sf = m ? m->sem_func : NULL;
        if (!sf) continue;
        total++;
        const char* cr = dcs_candidate_reason(m);
        if (!cr) cand++;
        if (dbg) {
            const char* nm = (m->name && m->name[0]) ? m->name : "<anon>";
            if (sf->dom_closed) {
                fprintf(stderr, "[DCS] %-40s kind=%d np=%d ret=%d domret=%d closed=1\n",
                        nm, m->kind, sf->nparams, m->ret_type_kind, sf->dom_ret);
            } else {
                const char* rr = sf->dom_reason[0] ? sf->dom_reason : (cr ? cr : "未知");
                fprintf(stderr, "[DCS] %-40s kind=%d np=%d ret=%d domret=%d closed=0 行=%d 原因=%s\n",
                        nm, m->kind, sf->nparams, m->ret_type_kind, sf->dom_ret, sf->dom_line, rr);
            }
        }
        if (sf->dom_closed) {
            closed++;
            continue;
        }
        const char* r = sf->dom_reason[0] ? sf->dom_reason : (cr ? cr : "未知");
        int found = 0;
        for (int k = 0; k < hn; k++) {
            if (strcmp(hist[k].r, r) == 0) { hist[k].n++; found = 1; break; }
        }
        if (!found && hn < 32) { hist[hn].r = r; hist[hn].n = 1; hn++; }
    }
    fprintf(stderr, "[挡R] C 侧 DCS 域闭合：函数=%d 候选=%d 闭合=%d（%.1f%%）\n",
            total, cand, closed, cand > 0 ? 100.0 * closed / cand : 0.0);
    for (int a = 0; a < hn; a++) {
        for (int b = a + 1; b < hn; b++) {
            if (hist[b].n > hist[a].n) {
                const char* tr = hist[a].r; int tn = hist[a].n;
                hist[a].r = hist[b].r; hist[a].n = hist[b].n;
                hist[b].r = tr; hist[b].n = tn;
            }
        }
    }
    for (int k = 0; k < hn && k < 8; k++) {
        fprintf(stderr, "      %4d  %s\n", hist[k].n, hist[k].r);
    }
    vec_free(&all);
}

void sem_analyze(Vec* decls) {
    vec_init(&g_sem_classes);
    vec_init(&g_sem_funcs);
    vec_init(&g_sem_hooks);
    vec_init(&g_sem_lambdas);
    vec_init(&g_sem_globals);
    vec_init(&g_sem_global_decls);
    vec_init(&g_sem_global_consts);
    vec_init(&g_sem_global_types);
    vec_init(&g_sem_entries);
    vec_init(&g_field_access);
    vec_init(&g_field_inits);

    for (size_t i = 0; i < decls->len; i++) {
        collect_decl((AstNode*)decls->data[i]);
    }

    resolve_inheritance();

    check_interfaces();

    {
        SemCtx gctx;
        memset(&gctx, 0, sizeof(gctx));
        for (size_t i = 0; i < g_sem_global_decls.len; i++) {
            AstNode* decl = (AstNode*)g_sem_global_decls.data[i];
            for (size_t j = 0; j < decl->var_names.len; j++) {
                char* vn = (char*)decl->var_names.data[j];
                AstNode* init = (j < decl->var_inits.len) ? (AstNode*)decl->var_inits.data[j] : NULL;
                if (init) {
                    resolve_node(init, &gctx);

                    if (init->type == AST_NEW && init->new_cls_name) {
                        SemClass* rc = sem_resolve_class_name(init->new_cls_name);
                        if (rc) sem_set_global_type(vn, rc);
                    }

                    else if (init->type == AST_LIST_LIT) {
                        SemClass* rc = sem_find_class("ArrayList");
                        if (rc) sem_set_global_type(vn, rc);
                    }
                }
            }
        }

        for (size_t i = 0; i < g_field_inits.len; i++) {
            FieldInitEntry* e = (FieldInitEntry*)g_field_inits.data[i];
            if (e && e->init) resolve_node(e->init, &gctx);
        }
    }

    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* c = (SemClass*)g_sem_classes.data[i];
        for (size_t j = 0; j < c->methods.len; j++) {
            SemMethod* m = (SemMethod*)c->methods.data[j];
            if (m->func && m->func->fn_body)
                prescan_global_types(m->func->fn_body);
        }
    }
    for (size_t i = 0; i < g_sem_funcs.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
        if (m->func && m->func->fn_body)
            prescan_global_types(m->func->fn_body);
    }
    for (size_t i = 0; i < g_sem_hooks.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_hooks.data[i];
        if (m->func && m->func->fn_body)
            prescan_global_types(m->func->fn_body);
    }

    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* c = (SemClass*)g_sem_classes.data[i];
        for (size_t j = 0; j < c->methods.len; j++) {
            SemMethod* m = (SemMethod*)c->methods.data[j];
            sem_analyze_func_sm(m->func, c, m);
        }
    }

    for (size_t i = 0; i < g_sem_funcs.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
        sem_analyze_func_sm(m->func, NULL, m);
    }

    for (size_t i = 0; i < g_sem_hooks.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_hooks.data[i];
        sem_analyze_func_sm(m->func, NULL, m);
    }

    for (int pass35 = 0; pass35 < 2; pass35++) {
        for (size_t i = 0; i < g_sem_classes.len; i++) {
            SemClass* c = (SemClass*)g_sem_classes.data[i];
            for (size_t j = 0; j < c->methods.len; j++) {
                SemMethod* m = (SemMethod*)c->methods.data[j];
                if (m->func && m->func->fn_body && m->sem_func) {
                    SemCtx ctx35; ctx35.func = m->sem_func; ctx35.cls = c;
                    resolve_node(m->func->fn_body, &ctx35);
                }
            }
        }
        for (size_t i = 0; i < g_sem_funcs.len; i++) {
            SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
            if (m->func && m->func->fn_body && m->sem_func) {
                SemCtx ctx35; ctx35.func = m->sem_func; ctx35.cls = NULL;
                resolve_node(m->func->fn_body, &ctx35);
            }
        }
        for (size_t i = 0; i < g_sem_hooks.len; i++) {
            SemMethod* m = (SemMethod*)g_sem_hooks.data[i];
            if (m->func && m->func->fn_body && m->sem_func) {
                SemCtx ctx35; ctx35.func = m->sem_func; ctx35.cls = NULL;
                resolve_node(m->func->fn_body, &ctx35);
            }
        }
    }

    if (!g_opt.no_fastfn || g_opt.flash == -1) {
        dcs_analyze();
        dcs_mark_fast_calls();
        if (g_opt.flash == -1) dcs_report();
    }

    {
        SemCtx tctx;
        memset(&tctx, 0, sizeof(tctx));
        memset(&g_top_func, 0, sizeof(g_top_func));
        tctx.func = &g_top_func;
        for (size_t i = 0; i < g_top_exprs.len; i++) {
            collect_locals((AstNode*)g_top_exprs.data[i], &tctx);
        }

        for (size_t i = 0; i < g_top_func.locals.len; i++) {
            SemLocal* tl = (SemLocal*)g_top_func.locals.data[i];
            tl->offset = -(int)(i + 1) * 8;
        }
        g_top_func.frame_size = 0;
        for (size_t i = 0; i < g_top_exprs.len; i++) {
            resolve_node((AstNode*)g_top_exprs.data[i], &tctx);
        }
    }

    collect_entries();
}
