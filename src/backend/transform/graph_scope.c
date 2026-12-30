/*
 * graph_scope.c
 *    Which database a query reads: main, or a graph named by MATCH ... FROM
 *
 * The transform, the executor and the SQL functions all read the graph tables
 * by their plain names, which SQLite resolves to main. A query that reads one
 * attached graph runs in a scope, and gql_prepare() qualifies those names in
 * every statement of the query (GQLITE-T-0568).
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gql_thread_local.h"
#include "transform/graph_scope.h"
#include "transform/sql_builder.h"

/* ---- The scope and its SQL ---- */

static GQL_THREAD_LOCAL const char *g_scope = NULL;

const char *gql_scope_enter(const char *graph)
{
    const char *before = g_scope;
    g_scope = graph;
    return before;
}

const char *gql_scope_current(void)
{
    return g_scope;
}

static bool is_word_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '$' || (unsigned char)c >= 0x80;
}

static bool word_is(const char *w, size_t len, const char *kw)
{
    return strlen(kw) == len && sqlite3_strnicmp(w, kw, (int)len) == 0;
}

static bool is_graph_table(const char *w, size_t len)
{
    static const char *tables[] = {
        "nodes", "edges", "node_labels", "property_keys",
        "node_props_int", "node_props_text", "node_props_real", "node_props_bool", "node_props_json",
        "edge_props_int", "edge_props_text", "edge_props_real", "edge_props_bool", "edge_props_json",
        NULL
    };
    for (int i = 0; tables[i]; i++) {
        if (word_is(w, len, tables[i])) return true;
    }
    return false;
}

/* Where a name stands, for each open parenthesis */
enum { AT_OTHER, AT_TABLE, AT_AFTER_TABLE };

char *gql_scope_sql(const char *sql)
{
    if (!g_scope || !sql) return NULL;

    size_t cap = 64, depth = 0;
    unsigned char *at = malloc(cap);
    if (!at) return NULL;
    at[0] = AT_OTHER;
    dynamic_buffer out;
    dbuf_init(&out);

    const char *copied = sql;   /* everything before it is in `out` */
    const char *p = sql;
    while (*p) {
        char c = *p;
        if (c == '\'' || c == '"' || c == '`') {
            /* A quoted text or name: a doubled quote stays inside */
            for (p++; *p && (*p != c || p[1] == c); p++) {
                if (*p == c) p++;
            }
            if (*p) p++;
            if (at[depth] == AT_TABLE) at[depth] = AT_AFTER_TABLE;
        } else if (is_word_char(c)) {
            const char *w = p;
            while (is_word_char(*p)) p++;
            size_t len = (size_t)(p - w);
            if (word_is(w, len, "from") || word_is(w, len, "join")) {
                at[depth] = AT_TABLE;
            } else if (word_is(w, len, "select") || word_is(w, len, "where") || word_is(w, len, "group") ||
                       word_is(w, len, "order") || word_is(w, len, "having") || word_is(w, len, "limit") ||
                       word_is(w, len, "union") || word_is(w, len, "window")) {
                at[depth] = AT_OTHER;
            } else if (at[depth] == AT_TABLE) {
                at[depth] = AT_AFTER_TABLE;
                if (*p != '.' && is_graph_table(w, len)) {
                    dbuf_appendf(&out, "%.*s\"", (int)(w - copied), copied);
                    for (const char *g = g_scope; *g; g++) {
                        if (*g == '"') dbuf_append_char(&out, '"');
                        dbuf_append_char(&out, *g);
                    }
                    dbuf_append(&out, "\".");
                    copied = w;
                }
            }
        } else {
            if (c == '(') {
                /* FROM ( ... ): a subquery, or a join that starts with a table */
                unsigned char inner = at[depth] == AT_TABLE ? AT_TABLE : AT_OTHER;
                if (depth + 1 == cap) {
                    unsigned char *grown = realloc(at, cap * 2);
                    if (!grown) { free(at); dbuf_free(&out); return NULL; }
                    at = grown;
                    cap *= 2;
                }
                at[++depth] = inner;
            } else if (c == ')') {
                if (depth > 0) depth--;
                if (at[depth] == AT_TABLE) at[depth] = AT_AFTER_TABLE;
            } else if (c == ',' && at[depth] == AT_AFTER_TABLE) {
                at[depth] = AT_TABLE;
            }
            p++;
        }
    }
    dbuf_append(&out, copied);
    free(at);
    return dbuf_finish(&out);
}

int gql_prepare(sqlite3 *db, const char *sql, int nbyte, sqlite3_stmt **stmt, const char **tail)
{
    if (!g_scope) return sqlite3_prepare_v2(db, sql, nbyte, stmt, tail);
    char *scoped = gql_scope_sql(sql);
    if (!scoped) {
        *stmt = NULL;
        return SQLITE_NOMEM;
    }
    int rc = sqlite3_prepare_v2(db, scoped, -1, stmt, NULL);
    free(scoped);
    /* The callers that read `tail` use it only to find a second statement. */
    if (tail) *tail = sql + strlen(sql);
    return rc;
}

/* ---- The graphs of a query ---- */

typedef void (*child_fn)(ast_node *child, void *arg);

static void each_item(ast_list *list, child_fn fn, void *arg)
{
    for (int i = 0; list && i < list->count; i++) {
        if (list->items[i]) fn(list->items[i], arg);
    }
}

/* Call `fn` for each child of a node, in the order of the query text */
static void each_child(ast_node *n, child_fn fn, void *arg)
{
#define ONE(x) do { if (x) fn((ast_node *)(x), arg); } while (0)
#define ALL(x) each_item((x), fn, arg)
    switch (n->type) {
        case AST_NODE_QUERY: case AST_NODE_SINGLE_QUERY: ALL(((cypher_query *)n)->clauses); break;
        case AST_NODE_UNION: ONE(((cypher_union *)n)->left); ONE(((cypher_union *)n)->right); break;
        case AST_NODE_MATCH: ALL(((cypher_match *)n)->pattern); ONE(((cypher_match *)n)->where); break;
        case AST_NODE_RETURN: {
            cypher_return *r = (cypher_return *)n;
            ALL(r->items); ALL(r->order_by); ONE(r->skip); ONE(r->limit);
            break;
        }
        case AST_NODE_WITH: {
            cypher_with *w = (cypher_with *)n;
            ALL(w->items); ALL(w->order_by); ONE(w->skip); ONE(w->limit); ONE(w->where);
            break;
        }
        case AST_NODE_WHERE: ONE(((cypher_where *)n)->expr); break;
        case AST_NODE_CREATE: ALL(((cypher_create *)n)->pattern); break;
        case AST_NODE_MERGE:
            ALL(((cypher_merge *)n)->pattern);
            ALL(((cypher_merge *)n)->on_create);
            ALL(((cypher_merge *)n)->on_match);
            break;
        case AST_NODE_SET: ALL(((cypher_set *)n)->items); break;
        case AST_NODE_SET_ITEM: ONE(((cypher_set_item *)n)->property); ONE(((cypher_set_item *)n)->expr); break;
        case AST_NODE_DELETE: ALL(((cypher_delete *)n)->items); break;
        case AST_NODE_DELETE_ITEM: ONE(((cypher_delete_item *)n)->expr); break;
        case AST_NODE_REMOVE: ALL(((cypher_remove *)n)->items); break;
        case AST_NODE_REMOVE_ITEM: ONE(((cypher_remove_item *)n)->target); break;
        case AST_NODE_UNWIND: ONE(((cypher_unwind *)n)->expr); break;
        case AST_NODE_FOREACH: ONE(((cypher_foreach *)n)->list_expr); ALL(((cypher_foreach *)n)->body); break;
        case AST_NODE_CALL_SUBQUERY: ALL(((cypher_call_subquery *)n)->branches); break;
        case AST_NODE_CALL_PROCEDURE:
            ALL(((cypher_call_procedure *)n)->args);
            ONE(((cypher_call_procedure *)n)->where);
            break;
        case AST_NODE_PATH: ALL(((cypher_path *)n)->elements); break;
        case AST_NODE_NODE_PATTERN: ONE(((cypher_node_pattern *)n)->properties); break;
        case AST_NODE_REL_PATTERN: ONE(((cypher_rel_pattern *)n)->properties); break;
        case AST_NODE_PROPERTY: ONE(((cypher_property *)n)->expr); break;
        case AST_NODE_LABEL_EXPR: ONE(((cypher_label_expr *)n)->expr); break;
        case AST_NODE_NOT_EXPR: ONE(((cypher_not_expr *)n)->expr); break;
        case AST_NODE_NULL_CHECK: ONE(((cypher_null_check *)n)->expr); break;
        case AST_NODE_BINARY_OP: ONE(((cypher_binary_op *)n)->left); ONE(((cypher_binary_op *)n)->right); break;
        case AST_NODE_FUNCTION_CALL: ALL(((cypher_function_call *)n)->args); break;
        case AST_NODE_EXISTS_EXPR: {
            cypher_exists_expr *e = (cypher_exists_expr *)n;
            if (e->expr_type == EXISTS_TYPE_PATTERN) ALL(e->expr.pattern);
            else if (e->expr_type == EXISTS_TYPE_PROPERTY) ONE(e->expr.property);
            else ONE(e->expr.query);
            ONE(e->where_clause);
            break;
        }
        case AST_NODE_LIST: ALL(((cypher_list *)n)->items); break;
        case AST_NODE_LIST_COMPREHENSION: {
            cypher_list_comprehension *l = (cypher_list_comprehension *)n;
            ONE(l->list_expr); ONE(l->where_expr); ONE(l->transform_expr);
            break;
        }
        case AST_NODE_PATTERN_COMPREHENSION: {
            cypher_pattern_comprehension *l = (cypher_pattern_comprehension *)n;
            ALL(l->pattern); ONE(l->where_expr); ONE(l->collect_expr);
            break;
        }
        case AST_NODE_MAP: ALL(((cypher_map *)n)->pairs); break;
        case AST_NODE_MAP_PAIR: ONE(((cypher_map_pair *)n)->value); break;
        case AST_NODE_MAP_PROJECTION:
            ONE(((cypher_map_projection *)n)->base_expr);
            ALL(((cypher_map_projection *)n)->items);
            break;
        case AST_NODE_MAP_PROJECTION_ITEM: ONE(((cypher_map_projection_item *)n)->expr); break;
        case AST_NODE_CASE_EXPR: {
            cypher_case_expr *k = (cypher_case_expr *)n;
            ONE(k->operand); ALL(k->when_clauses); ONE(k->else_expr);
            break;
        }
        case AST_NODE_WHEN_CLAUSE: ONE(((cypher_when_clause *)n)->condition); ONE(((cypher_when_clause *)n)->result); break;
        case AST_NODE_LIST_PREDICATE: ONE(((cypher_list_predicate *)n)->list_expr); ONE(((cypher_list_predicate *)n)->predicate); break;
        case AST_NODE_REDUCE_EXPR: {
            cypher_reduce_expr *r = (cypher_reduce_expr *)n;
            ONE(r->initial_value); ONE(r->list_expr); ONE(r->expression);
            break;
        }
        case AST_NODE_SUBSCRIPT: {
            cypher_subscript *s = (cypher_subscript *)n;
            ONE(s->expr); ONE(s->index); ONE(s->slice_start); ONE(s->slice_end);
            break;
        }
        case AST_NODE_RETURN_ITEM: ONE(((cypher_return_item *)n)->expr); break;
        case AST_NODE_ORDER_BY: ONE(((cypher_order_by_item *)n)->expr); break;
        default: break;
    }
#undef ONE
#undef ALL
}

typedef struct {
    const char *graph;   /* the first attached graph */
    bool more;           /* a second graph, or main */
    int in_expr;         /* inside EXISTS { } or COUNT { }: a MATCH with no FROM reads the graph around it */
} graph_use;

static void find_graphs(ast_node *n, void *arg)
{
    graph_use *u = arg;
    switch (n->type) {
        case AST_NODE_MATCH: {
            const char *g = ((cypher_match *)n)->from_graph;
            if (g && !u->graph) u->graph = g;
            else if (g ? strcmp(g, u->graph) != 0 : u->in_expr == 0) u->more = true;
            break;
        }
        case AST_NODE_CREATE: case AST_NODE_MERGE: case AST_NODE_SET: case AST_NODE_DELETE:
        case AST_NODE_REMOVE: case AST_NODE_FOREACH: case AST_NODE_CALL_PROCEDURE:
            u->more = true;
            break;
        default:
            break;
    }
    bool expr = n->type == AST_NODE_EXISTS_EXPR;
    u->in_expr += expr;
    each_child(n, find_graphs, u);
    u->in_expr -= expr;
}

/* ---- A query with more than one graph ---- */

typedef struct {
    const char *name;
    const char *graph;   /* NULL for main */
} scoped_var;

typedef struct {
    scoped_var *vars;
    int count, cap;
    bool wrote;          /* at or after a write clause */
    char *error;
} var_scope;

static void fail(var_scope *s, const char *fmt, ...)
{
    if (s->error) return;
    char msg[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);
    s->error = strdup(msg);
}

static const scoped_var *find_var(const var_scope *s, const char *name)
{
    for (int i = s->count - 1; name && i >= 0; i--) {
        if (strcmp(s->vars[i].name, name) == 0) return &s->vars[i];
    }
    return NULL;
}

static const char *attached_graph(const var_scope *s, const ast_node *n)
{
    if (!n || n->type != AST_NODE_IDENTIFIER) return NULL;
    const scoped_var *v = find_var(s, ((const cypher_identifier *)n)->name);
    return v ? v->graph : NULL;
}

/* A write clause, and each clause after it, reads properties by id from main */
static void check_read_after_write(var_scope *s, ast_node *var)
{
    const char *name = ((cypher_identifier *)var)->name;
    if (s->wrote) {
        fail(s, "MultiGraphError: read `%s` of the graph `%s` before the write: "
                "MATCH ... FROM %s WITH %s.name AS name CREATE (:Copy {name: name})",
             name, attached_graph(s, var), attached_graph(s, var), name);
    }
}

static void bind_var(var_scope *s, const char *name, const char *graph)
{
    if (!name) return;
    const scoped_var *v = find_var(s, name);
    if (v) {
        if (v->graph && !graph) {
            fail(s, "MultiGraphError: `%s` comes from the attached graph `%s`. A pattern of the main graph cannot use it",
                 name, v->graph);
        } else if (graph && (!v->graph || strcmp(v->graph, graph) != 0)) {
            fail(s, "MultiGraphError: `%s` comes from %s%s. A pattern of the graph `%s` cannot use it",
                 name, v->graph ? "the graph " : "the main graph", v->graph ? v->graph : "", graph);
        }
        return;
    }
    if (s->count == s->cap) {
        int cap = s->cap ? s->cap * 2 : 16;
        scoped_var *grown = realloc(s->vars, (size_t)cap * sizeof(*grown));
        if (!grown) { fail(s, "Memory allocation failed"); return; }
        s->vars = grown;
        s->cap = cap;
    }
    s->vars[s->count].name = name;
    s->vars[s->count++].graph = graph;
}

static void check(ast_node *n, void *arg);

/* The names of a pattern that reads `graph` */
static void bind_pattern(var_scope *s, ast_node *n, const char *graph)
{
    if (n->type == AST_NODE_PATH) {
        cypher_path *path = (cypher_path *)n;
        if (graph && path->type != PATH_TYPE_NORMAL) {
            fail(s, "MultiGraphError: shortestPath() cannot read the graph `%s` in a query that uses more than one graph", graph);
        }
        for (int i = 0; path->elements && i < path->elements->count; i++) bind_pattern(s, path->elements->items[i], graph);
        bind_var(s, path->var_name, graph);
    } else if (n->type == AST_NODE_NODE_PATTERN) {
        bind_var(s, ((cypher_node_pattern *)n)->variable, graph);
        each_child(n, check, s);
    } else if (n->type == AST_NODE_REL_PATTERN) {
        cypher_rel_pattern *rel = (cypher_rel_pattern *)n;
        if (graph && (rel->varlen || rel->properties)) {
            fail(s, "MultiGraphError: %s cannot read the graph `%s` in a query that uses more than one graph",
                 rel->varlen ? "a variable-length relationship" : "a relationship with a property map", graph);
        }
        bind_var(s, rel->variable, graph);
        each_child(n, check, s);
    }
}

static void bind_patterns(var_scope *s, ast_list *patterns, const char *graph)
{
    for (int i = 0; patterns && i < patterns->count; i++) {
        if (patterns->items[i]) bind_pattern(s, patterns->items[i], graph);
    }
}

/* `n`, `n.a`, `n:Label`, `n.a[0]`: the variable that a write changes */
static void check_write_target(var_scope *s, ast_node *n)
{
    while (n && n->type != AST_NODE_IDENTIFIER) {
        if (n->type == AST_NODE_PROPERTY) n = ((cypher_property *)n)->expr;
        else if (n->type == AST_NODE_LABEL_EXPR) n = ((cypher_label_expr *)n)->expr;
        else if (n->type == AST_NODE_SUBSCRIPT) n = ((cypher_subscript *)n)->expr;
        else { check(n, s); return; }
    }
    const char *g = attached_graph(s, n);
    if (g) {
        fail(s, "MultiGraphError: `%s` comes from the attached graph `%s`, which is read-only. "
                "Open that database to change it", ((cypher_identifier *)n)->name, g);
    }
}

/* Functions that read the graph of their variable */
static bool reads_its_graph(const char *name)
{
    static const char *names[] = { "id", "labels", "keys", "properties", "type", "count", "graph", NULL };
    for (int i = 0; name && names[i]; i++) {
        if (sqlite3_stricmp(name, names[i]) == 0) return true;
    }
    return false;
}

/* After WITH, the main variables that it passes stay. A variable of an
 * attached graph cannot pass: check() refuses it. */
static void project(var_scope *s, cypher_with *w)
{
    var_scope next = {0};
    for (int i = 0; w->items && i < w->items->count; i++) {
        cypher_return_item *it = (cypher_return_item *)w->items->items[i];
        if (!it || !it->expr || it->expr->type != AST_NODE_IDENTIFIER) continue;
        const char *name = ((cypher_identifier *)it->expr)->name;
        if (find_var(s, name)) bind_var(&next, it->alias ? it->alias : name, NULL);
    }
    free(s->vars);
    s->vars = next.vars;
    s->count = next.count;
    s->cap = next.cap;
    if (next.error) { fail(s, "%s", next.error); free(next.error); }
}

/* A query inside this one. `outer`: it sees the variables around it. */
static void check_nested(var_scope *s, ast_node *query, bool outer)
{
    var_scope in = { .wrote = s->wrote };
    for (int i = 0; outer && i < s->count; i++) bind_var(&in, s->vars[i].name, s->vars[i].graph);
    check(query, &in);
    if (in.error) { fail(s, "%s", in.error); free(in.error); }
    free(in.vars);
}

static void check(ast_node *n, void *arg)
{
    var_scope *s = arg;
    if (s->error) return;

    switch (n->type) {
        case AST_NODE_CREATE: case AST_NODE_MERGE: case AST_NODE_SET:
        case AST_NODE_DELETE: case AST_NODE_REMOVE: case AST_NODE_FOREACH:
            s->wrote = true;
            break;
        default:
            break;
    }

    switch (n->type) {
        case AST_NODE_UNION:
            check_nested(s, ((cypher_union *)n)->left, true);
            check_nested(s, ((cypher_union *)n)->right, true);
            return;

        case AST_NODE_MATCH: {
            cypher_match *m = (cypher_match *)n;
            bind_patterns(s, m->pattern, m->from_graph);
            if (m->where) check(m->where, s);
            return;
        }
        case AST_NODE_CREATE:
            bind_patterns(s, ((cypher_create *)n)->pattern, NULL);
            return;
        case AST_NODE_MERGE:
            bind_patterns(s, ((cypher_merge *)n)->pattern, NULL);
            each_item(((cypher_merge *)n)->on_create, check, s);
            each_item(((cypher_merge *)n)->on_match, check, s);
            return;
        case AST_NODE_SET_ITEM:
            check_write_target(s, ((cypher_set_item *)n)->property);
            if (((cypher_set_item *)n)->expr) check(((cypher_set_item *)n)->expr, s);
            return;
        case AST_NODE_REMOVE_ITEM:
            check_write_target(s, ((cypher_remove_item *)n)->target);
            return;
        case AST_NODE_DELETE_ITEM: {
            cypher_delete_item *d = (cypher_delete_item *)n;
            cypher_identifier id = { .base = { .type = AST_NODE_IDENTIFIER }, .name = d->variable };
            check_write_target(s, d->variable ? (ast_node *)&id : d->expr);
            return;
        }
        case AST_NODE_CALL_SUBQUERY: {
            ast_list *branches = ((cypher_call_subquery *)n)->branches;
            for (int i = 0; branches && i < branches->count; i++) check_nested(s, branches->items[i], true);
            return;
        }
        case AST_NODE_WITH:
        case AST_NODE_RETURN: {
            cypher_with *w = n->type == AST_NODE_WITH ? (cypher_with *)n : NULL;
            if (w ? (w->pass_all || w->star_plus) : ((cypher_return *)n)->return_all) {
                for (int i = 0; i < s->count; i++) {
                    cypher_identifier id = { .base = { .type = AST_NODE_IDENTIFIER }, .name = (char *)s->vars[i].name };
                    check((ast_node *)&id, s);
                }
            }
            each_child(n, check, s);
            if (w && !w->pass_all && !w->star_plus) project(s, w);
            return;
        }

        case AST_NODE_EXISTS_EXPR: {
            cypher_exists_expr *e = (cypher_exists_expr *)n;
            if (e->expr_type == EXISTS_TYPE_QUERY) { check_nested(s, e->expr.query, true); return; }
            if (e->expr_type == EXISTS_TYPE_PATTERN) {
                int before = s->count;
                bind_patterns(s, e->expr.pattern, NULL);
                if (e->where_clause) check(e->where_clause, s);
                s->count = before;
                return;
            }
            break;
        }
        case AST_NODE_PATTERN_COMPREHENSION: {
            cypher_pattern_comprehension *l = (cypher_pattern_comprehension *)n;
            int before = s->count;
            bind_patterns(s, l->pattern, NULL);
            if (l->where_expr) check(l->where_expr, s);
            if (l->collect_expr) check(l->collect_expr, s);
            s->count = before;
            return;
        }

        case AST_NODE_PROPERTY:
            if (attached_graph(s, ((cypher_property *)n)->expr)) {
                check_read_after_write(s, ((cypher_property *)n)->expr);
                return;
            }
            break;
        case AST_NODE_LABEL_EXPR:
            if (attached_graph(s, ((cypher_label_expr *)n)->expr)) {
                check_read_after_write(s, ((cypher_label_expr *)n)->expr);
                return;
            }
            break;
        case AST_NODE_FUNCTION_CALL: {
            cypher_function_call *f = (cypher_function_call *)n;
            if (f->args && f->args->count == 1 && attached_graph(s, f->args->items[0]) &&
                reads_its_graph(f->function_name)) {
                check_read_after_write(s, f->args->items[0]);
                return;
            }
            break;
        }
        case AST_NODE_IDENTIFIER: {
            const char *g = attached_graph(s, n);
            if (g) {
                const char *name = ((cypher_identifier *)n)->name;
                fail(s, "MultiGraphError: a query that uses more than one graph cannot use `%s` of the graph `%s` "
                        "as a value. Use its properties (`%s.name`, properties(%s)), labels(), type() or id()",
                     name, g, name, name);
            }
            return;
        }
        default:
            break;
    }
    each_child(n, check, s);
}

int gql_scope_analyze(ast_node *ast, const char **graph, char **error_message)
{
    *graph = NULL;
    if (!ast) return 0;
    graph_use use = {0};
    find_graphs(ast, &use);
    if (!use.graph) return 0;
    if (!use.more) {
        *graph = use.graph;
        return 0;
    }
    var_scope s = {0};
    check(ast, &s);
    free(s.vars);
    if (!s.error) return 0;
    if (error_message) *error_message = s.error;
    else free(s.error);
    return -1;
}
