/*
 * transform_expr_predicate.c
 *    Predicate expression transformations for Cypher queries
 *
 * This file contains transformations for predicate expressions:
 * - EXISTS { pattern }: pattern existence check
 * - EXISTS(n.property): property existence check
 * - all/any/none/single(x IN list WHERE predicate): list predicates
 * - reduce(acc = initial, x IN list | expr): list reduction
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "transform/cypher_transform.h"
#include "transform/transform_expr_predicate.h"
#include "transform/transform_helpers.h"
#include "transform/transform_validate.h"
#include "parser/cypher_ast.h"
#include "parser/cypher_debug.h"

/* I-0047 P1: emit the rel-type predicate (bare boolean, no connector)
 * for a varlen EXISTS-pattern subquery. Returns true if a predicate was
 * appended. */
static bool ep_append_type_pred(cypher_transform_context *ctx,
                                cypher_rel_pattern *rel)
{
    if (rel->type) {
        append_sql(ctx, "e.type = ");
        append_string_literal(ctx, rel->type);
        return true;
    } else if (rel->types && rel->types->count > 0) {
        append_sql(ctx, "(");
        for (int t = 0; t < rel->types->count; t++) {
            if (t > 0) append_sql(ctx, " OR ");
            append_sql(ctx, "e.type = ");
            const char *tn = get_label_string(rel->types->items[t]);
            append_string_literal(ctx, tn ? tn : "");
        }
        append_sql(ctx, ")");
        return true;
    }
    return false;
}

/* The id expression of a node variable of the outer scope, or false when the
 * pattern node is not bound there. An alias can be the id itself (a node carried
 * through WITH, or seeded into an EXISTS { } body), a value (the variable of a
 * list comprehension: an id, or the node as JSON), or a table alias. */
static bool ep_bound_id(cypher_transform_context *ctx, cypher_node_pattern *node, char *out, size_t n)
{
    const char *alias = node->variable ? transform_var_get_alias(ctx->var_ctx, node->variable) : NULL;
    if (!alias) return false;
    if (transform_var_alias_is_id(ctx->var_ctx, node->variable))
        snprintf(out, n, "%s", alias);
    else if (transform_var_is_projected(ctx->var_ctx, node->variable))
        snprintf(out, n, "(CASE WHEN typeof(%s) = 'text' AND json_valid(%s) "
                         "THEN json_extract(%s, '$.id') ELSE %s END)", alias, alias, alias, alias);
    else
        snprintf(out, n, "%s.id", alias);
    return true;
}

/* " AND <condition>" for each label condition of a pattern node, on `id`. */
static void ep_append_node_conds(cypher_transform_context *ctx, cypher_node_pattern *node, const char *id)
{
    for (int j = 0; has_labels(node) && j < node->labels->count; j++) {
        const char *lbl = get_label_string(node->labels->items[j]);
        if (!lbl) continue;
        append_sql(ctx, " AND EXISTS (SELECT 1 FROM node_labels WHERE node_id = %s AND label = ", id);
        append_string_literal(ctx, lbl);
        append_sql(ctx, ")");
    }
    /* `:A|B` (GQLITE-T-0439). */
    char *alt = label_alternatives_cond(ctx, node, id);
    if (alt) { append_sql(ctx, "%s", alt); free(alt); }
}

static void ep_append_rel_type(cypher_transform_context *ctx, cypher_rel_pattern *rel)
{
    if (rel->type || (rel->types && rel->types->count > 0)) {
        append_sql(ctx, " AND ");
        ep_append_type_pred(ctx, rel);
    }
}

/* One end of a variable-length existence test: the walk goes from `start_id`,
 * the bound end, along `dirs` (1 = forward, 2 = backward, 3 = the two). */
typedef struct {
    cypher_rel_pattern *rel;
    cypher_node_pattern *start, *end;
    const char *start_id;
    const char *end_id;      /* NULL when the end is not bound */
    int dirs, min_hops, max_hops;   /* max_hops < 0: no limit */
} ep_walk;

/* "SELECT 1 FROM <nodes that the walk reaches>". Each node is visited one time
 * (for each depth, when there is a maximum), so a graph with cycles costs no
 * more than its size. This is exact for a minimum of 0 or 1: when a walk
 * reaches a different node, the shortest walk does not repeat a relationship. */
static void ep_append_reach(cypher_transform_context *ctx, const ep_walk *w, bool other_node_only)
{
    char cte[32], id[48];
    snprintf(cte, sizeof(cte), "_epv_%d", ctx->cte_count++);
    snprintf(id, sizeof(id), "%s.id", cte);
    bool depth = w->max_hops >= 0;

    append_sql(ctx, "WITH RECURSIVE %s(id%s) AS (", cte, depth ? ", depth" : "");
    if (w->min_hops == 0) {
        append_sql(ctx, "SELECT %s%s", w->start_id, depth ? ", 0" : "");
    } else {
        for (int d = 1, first = 1; d <= 2; d++) {
            if (!(w->dirs & d)) continue;
            append_sql(ctx, "%sSELECT e.%s%s FROM edges e WHERE e.%s = %s", first ? "" : " UNION ",
                       d == 1 ? "target_id" : "source_id", depth ? ", 1" : "",
                       d == 1 ? "source_id" : "target_id", w->start_id);
            ep_append_rel_type(ctx, w->rel);
            first = 0;
        }
    }
    for (int d = 1; d <= 2; d++) {
        if (!(w->dirs & d)) continue;
        /* CROSS JOIN: the walk is the outer loop (GQLITE-T-0558) */
        append_sql(ctx, " UNION SELECT e.%s%s FROM %s w CROSS JOIN edges e ON e.%s = w.id WHERE ",
                   d == 1 ? "target_id" : "source_id", depth ? ", w.depth + 1" : "", cte,
                   d == 1 ? "source_id" : "target_id");
        if (depth) append_sql(ctx, "w.depth < %d", w->max_hops);
        else append_sql(ctx, "1");
        ep_append_rel_type(ctx, w->rel);
    }
    append_sql(ctx, ") SELECT 1 FROM %s WHERE %s IS NOT NULL", cte, id);
    if (other_node_only) append_sql(ctx, " AND %s <> %s", id, w->start_id);
    if (w->end_id) append_sql(ctx, " AND %s = %s", id, w->end_id);
    ep_append_node_conds(ctx, w->end, id);
    ep_append_node_conds(ctx, w->start, w->start_id);
}

/* "SELECT 1 FROM <walks that repeat no relationship>", as MATCH walks. A walk
 * can visit a node again (GQLITE-T-0566). `closed`: only the walks back to the
 * start, and none at all when the start does not satisfy the end's conditions. */
static void ep_append_trail(cypher_transform_context *ctx, const ep_walk *w, bool closed)
{
    char cte[32], id[48];
    snprintf(cte, sizeof(cte), "_epv_%d", ctx->cte_count++);
    snprintf(id, sizeof(id), "%s.id", cte);
    int max_hops = w->max_hops >= 0 ? w->max_hops : 100;   /* the limit of MATCH */

    append_sql(ctx, "WITH RECURSIVE %s(id, depth, visited) AS (", cte);
    for (int d = 1, first = 1; d <= 2; d++) {
        if (!(w->dirs & d)) continue;
        append_sql(ctx, "%sSELECT e.%s, 1, ',' || e.id || ',' FROM edges e WHERE e.%s = %s", first ? "" : " UNION ALL ",
                   d == 1 ? "target_id" : "source_id", d == 1 ? "source_id" : "target_id", w->start_id);
        ep_append_rel_type(ctx, w->rel);
        ep_append_node_conds(ctx, w->start, w->start_id);
        if (closed) {
            if (w->end_id) append_sql(ctx, " AND %s = %s", w->start_id, w->end_id);
            ep_append_node_conds(ctx, w->end, w->start_id);
        }
        first = 0;
    }
    for (int d = 1; d <= 2; d++) {
        if (!(w->dirs & d)) continue;
        append_sql(ctx, " UNION ALL SELECT e.%s, w.depth + 1, w.visited || e.id || ',' "
                        "FROM %s w CROSS JOIN edges e ON e.%s = w.id "
                        "WHERE w.depth < %d AND instr(w.visited, ',' || e.id || ',') = 0",
                   d == 1 ? "target_id" : "source_id", cte, d == 1 ? "source_id" : "target_id", max_hops);
        ep_append_rel_type(ctx, w->rel);
    }
    append_sql(ctx, ") SELECT 1 FROM %s WHERE %s.depth >= %d", cte, cte, w->min_hops);
    if (closed) {
        append_sql(ctx, " AND %s = %s", id, w->start_id);
    } else {
        if (w->end_id) append_sql(ctx, " AND %s = %s", id, w->end_id);
        ep_append_node_conds(ctx, w->end, id);
    }
}

/* I-0047 P1, GQLITE-T-0566: `(a)-[*..]-(b)` in an existence test (Pattern1
 * [10]/[17]/[18]), with one end or the two ends bound in the outer scope. Emits
 * the body of EXISTS ( ), a walk from the bound end. Returns false for each
 * other shape: the caller then transforms the pattern as a MATCH. */
static bool emit_exists_varlen_path(cypher_transform_context *ctx, cypher_path *path)
{
    if (!path->elements || path->elements->count != 3) return false;
    ast_node *e0 = path->elements->items[0];
    ast_node *e1 = path->elements->items[1];
    ast_node *e2 = path->elements->items[2];
    if (e0->type != AST_NODE_NODE_PATTERN ||
        e1->type != AST_NODE_REL_PATTERN ||
        e2->type != AST_NODE_NODE_PATTERN) return false;

    cypher_rel_pattern *rel = (cypher_rel_pattern*)e1;
    cypher_node_pattern *lnode = (cypher_node_pattern*)e0;
    cypher_node_pattern *rnode = (cypher_node_pattern*)e2;
    if (!rel->varlen || rel->variable) return false;
    if (lnode->properties || rnode->properties || rel->properties ||
        lnode->where || rnode->where || rel->where) return false;

    char lid[400], rid[400];
    bool lbound = ep_bound_id(ctx, lnode, lid, sizeof(lid));
    bool rbound = ep_bound_id(ctx, rnode, rid, sizeof(rid));
    if (!lbound && !rbound) return false;

    cypher_varlen_range *range = (cypher_varlen_range*)rel->varlen;
    ep_walk w = { .rel = rel, .start = lnode, .end = rnode, .start_id = lid,
                  .end_id = rbound ? rid : NULL, .dirs = 3,
                  .min_hops = range->min_hops >= 0 ? range->min_hops : 1,
                  .max_hops = range->max_hops > 0 ? range->max_hops : -1 };
    if (rel->left_arrow != rel->right_arrow) w.dirs = rel->left_arrow ? 2 : 1;
    if (!lbound) {
        w.start = rnode; w.end = lnode; w.start_id = rid; w.end_id = NULL;
        if (w.dirs != 3) w.dirs = 3 - w.dirs;
    }

    if (w.min_hops >= 2) {
        ep_append_trail(ctx, &w, false);
    } else if (w.dirs == 3 && w.min_hops == 1) {
        /* Undirected: a walk back to the start can use one relationship two
         * times, so that case needs the walks themselves. */
        append_sql(ctx, "SELECT 1 WHERE EXISTS (");
        ep_append_reach(ctx, &w, true);
        append_sql(ctx, ") OR EXISTS (");
        ep_append_trail(ctx, &w, true);
        append_sql(ctx, ")");
    } else {
        ep_append_reach(ctx, &w, false);
    }
    return true;
}

/* Transform EXISTS expression */
/* The SQL of a subquery EXISTS { <query> } in `wrap` (a format with one
 * %s): "EXISTS (%s)" for EXISTS, "(SELECT count(*) FROM (%s))" for COUNT
 * { } (GQLITE-T-0485). */
static char *subquery_branch_sql(cypher_transform_context *ctx, cypher_query *q, char **outer_ref);

static cypher_return *subquery_return(cypher_query *q)
{
    for (int i = 0; q && q->clauses && i < q->clauses->count; i++)
        if (q->clauses->items[i] && q->clauses->items[i]->type == AST_NODE_RETURN)
            return (cypher_return *)q->clauses->items[i];
    return NULL;
}

/* EXISTS { A UNION B } and COUNT { A UNION [ALL] B } (GQLITE-T-0537): each
 * branch is transformed as its own subquery, with the outer variables. The
 * branches are joined with UNION or UNION ALL.
 *
 * A branch with no RETURN has no columns in Cypher. It gets `RETURN 1` for
 * the transform, so UNION keeps one row of it and UNION ALL keeps each row.
 *
 * A branch whose RETURN has ORDER BY, SKIP or LIMIT is wrapped in a SELECT
 * (SQL takes them only after the last branch). When the only outer references
 * are inside the wrapped SELECTs, SQLite 3.53 then runs a UNION ALL of such
 * branches once for all outer rows. A reference to an outer variable beside the
 * wrapper keeps it correlated. */
static char *subquery_union_sql(cypher_transform_context *ctx, ast_node *node)
{
    if (!node) return NULL;
    if (node->type == AST_NODE_QUERY) {
        cypher_query *q = (cypher_query *)node;
        cypher_return *ret = subquery_return(q);
        if (!ret) {
            ast_list *items = ast_list_create();
            ast_list_append(items, (ast_node *)make_return_item(
                (ast_node *)make_integer_literal(1, 0), strdup("_gql_row")));
            cypher_return *made = make_cypher_return(false, items, NULL, NULL, NULL);
            ast_list_append(q->clauses, (ast_node *)made);
            char *sql = subquery_branch_sql(ctx, q, NULL);
            q->clauses->count--;
            ast_node_free((ast_node *)made);
            return sql;
        }
        bool paged = (ret->order_by && ret->order_by->count > 0) || ret->skip || ret->limit;
        char *outer_ref = NULL;
        char *sql = subquery_branch_sql(ctx, q, paged ? &outer_ref : NULL);
        if (!sql || !paged) { free(outer_ref); return sql; }
        char *wrapped = outer_ref
            ? sqlite3_mprintf("SELECT * FROM (%s) WHERE typeof(%s) IS NOT NULL", sql, outer_ref)
            : sqlite3_mprintf("SELECT * FROM (%s)", sql);
        free(sql); free(outer_ref);
        char *out = wrapped ? strdup(wrapped) : NULL;
        sqlite3_free(wrapped);
        return out;
    }
    if (node->type != AST_NODE_UNION) return NULL;
    cypher_union *u = (cypher_union *)node;
    char *l = subquery_union_sql(ctx, u->left);
    if (!l) return NULL;
    char *r = subquery_union_sql(ctx, u->right);
    if (!r) { free(l); return NULL; }
    char *joined = sqlite3_mprintf("%s %s %s", l, u->all ? "UNION ALL" : "UNION", r);
    free(l); free(r);
    char *out = joined ? strdup(joined) : NULL;
    sqlite3_free(joined);
    return out;
}

static int emit_query_subquery(cypher_transform_context *ctx, cypher_exists_expr *exists_expr,
                               const char *wrap)
{
    ast_node *body = exists_expr->expr.query;
    char *sql = NULL;
    if (body && body->type == AST_NODE_UNION) {
        cypher_union_align_columns(body);
        char *verr = NULL;
        if (transform_validate_union((cypher_union *)body, &verr) < 0) {
            ctx->has_error = true;
            free(ctx->error_message);
            ctx->error_message = verr ? verr : strdup("Invalid UNION in a subquery");
            return -1;
        }
        sql = subquery_union_sql(ctx, body);
    } else {
        sql = subquery_branch_sql(ctx, (cypher_query *)body, NULL);
    }
    if (!sql) {
        if (!ctx->has_error) {
            ctx->has_error = true;
            ctx->error_message = strdup("Failed to transform EXISTS subquery");
        }
        return -1;
    }
    append_sql(ctx, wrap, sql);
    free(sql);
    return 0;
}

/* The SQL of one query of a subquery body. Returns NULL with the error in ctx.
 * `outer_ref`, when given, gets an SQL expression of one outer variable (NULL
 * when the outer scope has none). */
static char *subquery_branch_sql(cypher_transform_context *ctx, cypher_query *q, char **outer_ref)
{
    if (outer_ref) *outer_ref = NULL;
    /* GQLITE-T-0139: EXISTS { <read-only query> }. Transform the body in a
     * CHILD context whose variable scope is seeded with every outer variable,
     * bound to its outer alias. The body's pattern references to outer
     * variables then become correlated references. Counters continue from the
     * outer values, so inner aliases and CTE names cannot shadow outer ones.
     * The result is embedded as EXISTS (<sql>). Nested EXISTS { } recurse. */
    if (!q || q->base.type != AST_NODE_QUERY || !q->clauses || q->clauses->count == 0) {
        ctx->has_error = true;
        ctx->error_message = strdup("EXISTS subquery is empty");
        return NULL;
    }
    cypher_transform_context *sub = cypher_transform_create_context_ex(ctx->db, false);
    if (!sub) {
        ctx->has_error = true;
        ctx->error_message = strdup("Out of memory in EXISTS subquery");
        return NULL;
    }
    sub->global_alias_counter = ctx->global_alias_counter + 1;
    sub->with_cte_counter = ctx->with_cte_counter + 100;
    sub->anon_node_base = ctx->anon_node_base + 1000;
    sub->current_graph = ctx->current_graph;   /* borrowed, not owned */
    int n_outer = transform_var_count(ctx->var_ctx);
    char **outer_tokens = calloc((size_t)(n_outer > 0 ? n_outer : 1), sizeof(char*));
    int outer_token_count = 0;
    /* How each outer variable was seeded, for a WITH in the body to keep
     * it (GQLITE-T-0513). Names and aliases are copies. */
    struct subquery_outer_var *outer_vars = calloc((size_t)(n_outer > 0 ? n_outer : 1), sizeof(*outer_vars));
    int outer_var_count = 0;
    for (int vi = 0; vi < n_outer; vi++) {
        transform_var *v = transform_var_at(ctx->var_ctx, vi);
        if (!v || !v->name) continue;
        if (transform_var_is_path(ctx->var_ctx, v->name)) continue;
        const char *alias = transform_var_get_alias(ctx->var_ctx, v->name);
        if (!alias) continue;
        if (transform_var_is_projected(ctx->var_ctx, v->name)) {
            if (outer_ref && !*outer_ref) *outer_ref = strdup(alias);
            transform_var_register_projected(sub->var_ctx, v->name, alias);
            /* Its table (`_je_0` of `_je_0.value`, `_with_0` of `_with_0.x`)
             * is of the outer query: the body must not put it in its own
             * FROM. `[x IN nodes | COUNT { (x)-->() }]` was "no such table:
             * _je_0" (GQLITE-T-0553). */
            if (outer_tokens) {
                const char *dot = strchr(alias, '.');
                const char *start = dot;
                while (dot && start > alias && (isalnum((unsigned char)start[-1]) || start[-1] == '_')) start--;
                if (dot && dot > start) {
                    size_t tl = (size_t)(dot - start);
                    char *tok = malloc(tl + 1);
                    if (tok) { memcpy(tok, start, tl); tok[tl] = '\0'; outer_tokens[outer_token_count++] = tok; }
                }
            }
            transform_var_set_bound(sub->var_ctx, v->name, true);
            if (transform_var_is_scalar_value(ctx->var_ctx, v->name)) {
                transform_var_set_scalar_value(sub->var_ctx, v->name, true);
            }
            if (outer_vars) {
                struct subquery_outer_var *o = &outer_vars[outer_var_count++];
                o->name = strdup(v->name); o->alias = strdup(alias); o->projected = true;
                o->scalar = transform_var_is_scalar_value(ctx->var_ctx, v->name);
            }
            continue;
        }
        /* Register the outer entity the way a WITH does: the "alias" IS its id
         * expression. That is `<alias>.id`, or the alias itself when the outer
         * var is already a post-WITH id column. generate_node_match then JOINs
         * the inner table on that id. It does not re-emit FROM nodes AS
         * <alias>, which would shadow the outer alias and break the
         * correlation. */
        char id_expr[300];
        if (transform_var_alias_is_id(ctx->var_ctx, v->name)) {
            snprintf(id_expr, sizeof(id_expr), "%s", alias);
        } else {
            snprintf(id_expr, sizeof(id_expr), "%s.id", alias);
        }
        if (outer_ref && !*outer_ref) *outer_ref = strdup(id_expr);
        if (transform_var_is_edge(ctx->var_ctx, v->name)) {
            transform_var_register_edge(sub->var_ctx, v->name, id_expr, NULL);
        } else {
            transform_var_register_node(sub->var_ctx, v->name, id_expr, NULL);
        }
        transform_var_set_bound(sub->var_ctx, v->name, true);
        transform_var_set_alias_is_id(sub->var_ctx, v->name, true);
        if (outer_vars) {
            struct subquery_outer_var *o = &outer_vars[outer_var_count++];
            o->name = strdup(v->name); o->alias = strdup(id_expr);
            o->edge = transform_var_is_edge(ctx->var_ctx, v->name);
            o->scalar = transform_var_is_scalar_value(ctx->var_ctx, v->name);
        }
        /* Remember the outer table token so the body never adds it to FROM. */
        if (outer_tokens) {
            const char *dot = strchr(id_expr, '.');
            const char *start = dot ? dot : id_expr + strlen(id_expr);
            while (start > id_expr && (isalnum((unsigned char)start[-1]) || start[-1] == '_')) start--;
            size_t tl = (size_t)((dot ? dot : id_expr + strlen(id_expr)) - start);
            char *tok = malloc(tl + 1);
            if (tok) { memcpy(tok, start, tl); tok[tl] = '\0'; outer_tokens[outer_token_count++] = tok; }
        }
        if (transform_var_is_scalar_value(ctx->var_ctx, v->name)) {
            transform_var_set_scalar_value(sub->var_ctx, v->name, true);
        }
    }
    /* Outer variables behave like bindings from a previous clause. */
    transform_var_mark_inherited(sub->var_ctx);
    sub->correlated_outer_aliases = (const char **)outer_tokens;
    sub->correlated_outer_count = outer_token_count;
    sub->outer_vars = outer_vars;
    sub->outer_var_count = outer_var_count;
    int rc = cypher_transform_read_query_sql(sub, q);
    sub->correlated_outer_aliases = NULL;
    sub->correlated_outer_count = 0;
    sub->outer_vars = NULL;
    sub->outer_var_count = 0;
    for (int ti = 0; ti < outer_token_count; ti++) free(outer_tokens[ti]);
    free(outer_tokens);
    for (int oi = 0; oi < outer_var_count; oi++) {
        free((char *)outer_vars[oi].name);
        free((char *)outer_vars[oi].alias);
    }
    free(outer_vars);
    if (rc < 0 || sub->sql_size == 0) {
        ctx->has_error = true;
        free(ctx->error_message);
        ctx->error_message = strdup(sub->error_message ? sub->error_message
                                                       : "Failed to transform EXISTS subquery");
        cypher_transform_free_context(sub);
        return NULL;
    }
    ctx->global_alias_counter = sub->global_alias_counter + 1;
    char *out = strdup(sub->sql_buffer);
    cypher_transform_free_context(sub);
    return out;
}

/* COUNT { ... }: the parser's __gql_count_subquery(EXISTS { query })
 * (GQLITE-T-0485). */
int transform_count_subquery(cypher_transform_context *ctx, cypher_function_call *fc)
{
    if (!fc || !fc->args || fc->args->count != 1 || !fc->args->items[0] ||
        fc->args->items[0]->type != AST_NODE_EXISTS_EXPR ||
        ((cypher_exists_expr *)fc->args->items[0])->expr_type != EXISTS_TYPE_QUERY) {
        ctx->has_error = true;
        ctx->error_message = strdup("Invalid COUNT subquery");
        return -1;
    }
    return emit_query_subquery(ctx, (cypher_exists_expr *)fc->args->items[0],
                               "(SELECT count(*) FROM (%s))");
}

/* A property map anywhere in a pattern: (n)-[{rel: 1}]->(), ({prop: 42}). */
static bool pattern_has_properties(ast_list *pattern)
{
    for (int i = 0; pattern && i < pattern->count; i++) {
        ast_node *p = pattern->items[i];
        if (!p || p->type != AST_NODE_PATH) continue;
        cypher_path *path = (cypher_path *)p;
        for (int j = 0; path->elements && j < path->elements->count; j++) {
            ast_node *e = path->elements->items[j];
            if (!e) continue;
            if (e->type == AST_NODE_NODE_PATTERN && ((cypher_node_pattern *)e)->properties) return true;
            if (e->type == AST_NODE_REL_PATTERN && ((cypher_rel_pattern *)e)->properties) return true;
        }
    }
    return false;
}

/* Two or more relationships in one path: `(a)--(b)--()`. Each must be a
 * different relationship, as in MATCH. The pattern emitter below let one
 * relationship match twice, so `(a)--(b)--()` was true for a `b` with one
 * relationship (GQLITE-T-0540). The MATCH transform keeps them apart. */
static bool pattern_has_two_relationships(ast_list *pattern)
{
    for (int i = 0; pattern && i < pattern->count; i++) {
        ast_node *p = pattern->items[i];
        if (!p || p->type != AST_NODE_PATH) continue;
        cypher_path *path = (cypher_path *)p;
        int rels = 0;
        for (int j = 0; path->elements && j < path->elements->count; j++)
            if (path->elements->items[j] && path->elements->items[j]->type == AST_NODE_REL_PATTERN) rels++;
        if (rels >= 2) return true;
    }
    return false;
}

/* A variable-length relationship anywhere in a pattern. */
static bool pattern_has_varlen(ast_list *pattern)
{
    for (int i = 0; pattern && i < pattern->count; i++) {
        ast_node *p = pattern->items[i];
        if (!p || p->type != AST_NODE_PATH) continue;
        cypher_path *path = (cypher_path *)p;
        for (int j = 0; path->elements && j < path->elements->count; j++) {
            ast_node *e = path->elements->items[j];
            if (e && e->type == AST_NODE_REL_PATTERN && ((cypher_rel_pattern *)e)->varlen) return true;
        }
    }
    return false;
}

/* One node and nothing else: `EXISTS { (p:L) }` emitted a WHERE with no
 * FROM (GQLITE-T-0520). */
static bool pattern_is_single_node(ast_list *pattern)
{
    if (!pattern || pattern->count != 1 || !pattern->items[0] ||
        pattern->items[0]->type != AST_NODE_PATH) return false;
    cypher_path *path = (cypher_path *)pattern->items[0];
    return path->elements && path->elements->count == 1;
}

/* A pattern predicate with property maps, as the subquery EXISTS { MATCH
 * pattern [WHERE ...] }. The pattern emitter below ignored every property map,
 * so WHERE (n)-[{rel: 1}]->() matched any relationship (GQLITE-T-0514). The AST
 * nodes are borrowed for the call and handed back. */
static int emit_pattern_as_query(cypher_transform_context *ctx, cypher_exists_expr *exists_expr)
{
    cypher_match *m = make_cypher_match(exists_expr->expr.pattern, exists_expr->where_clause, false, NULL);
    ast_list *clauses = ast_list_create();
    if (!m || !clauses) {
        ctx->has_error = true;
        ctx->error_message = strdup("Out of memory in a pattern predicate");
        return -1;
    }
    ast_list_append(clauses, (ast_node *)m);
    cypher_query *q = make_cypher_query(clauses, false);
    cypher_exists_expr as_query = *exists_expr;
    as_query.expr_type = EXISTS_TYPE_QUERY;
    as_query.expr.query = (ast_node *)q;
    as_query.where_clause = NULL;
    int rc = emit_query_subquery(ctx, &as_query, "EXISTS (%s)");
    m->pattern = NULL;           /* borrowed: owned by exists_expr */
    m->where = NULL;
    ast_node_free((ast_node *)q);
    return rc;
}

int transform_exists_expression(cypher_transform_context *ctx, cypher_exists_expr *exists_expr)
{
    CYPHER_DEBUG("Transforming EXISTS expression");

    if (!exists_expr) {
        ctx->has_error = true;
        ctx->error_message = strdup("Invalid EXISTS expression");
        return -1;
    }

    switch (exists_expr->expr_type) {
        case EXISTS_TYPE_QUERY:
            return emit_query_subquery(ctx, exists_expr, "EXISTS (%s)");
        case EXISTS_TYPE_PATTERN:
            {
                CYPHER_DEBUG("Transforming EXISTS pattern expression");

                if (!exists_expr->expr.pattern || exists_expr->expr.pattern->count == 0) {
                    ctx->has_error = true;
                    ctx->error_message = strdup("EXISTS pattern expression is empty");
                    return -1;
                }
                if (pattern_has_properties(exists_expr->expr.pattern) ||
                    pattern_has_two_relationships(exists_expr->expr.pattern) ||
                    pattern_is_single_node(exists_expr->expr.pattern))
                    return emit_pattern_as_query(ctx, exists_expr);

                /* I-0047 P1: a variable-length relationship needs a recursive
                 * walk, not the single-hop join below. A shape that the walk
                 * does not model runs as a MATCH. An inner WHERE was ignored
                 * (GQLITE-T-0566). */
                if (pattern_has_varlen(exists_expr->expr.pattern)) {
                    size_t mark = ctx->sql_size;
                    append_sql(ctx, "EXISTS (");
                    if (exists_expr->expr.pattern->count == 1 && !exists_expr->where_clause &&
                        emit_exists_varlen_path(ctx, (cypher_path *)exists_expr->expr.pattern->items[0])) {
                        append_sql(ctx, ")");
                        return ctx->has_error ? -1 : 0;
                    }
                    ctx->sql_size = mark;
                    ctx->sql_buffer[mark] = '\0';
                    return emit_pattern_as_query(ctx, exists_expr);
                }

                /* Generate SQL EXISTS subquery with pattern matching */
                append_sql(ctx, "EXISTS (");

                /* For each pattern in the EXISTS clause, we need to generate a subquery */
                /* that checks if the pattern exists in the database */
                ast_node *pattern = exists_expr->expr.pattern->items[0];

                if (pattern->type == AST_NODE_PATH) {
                    cypher_path *path = (cypher_path*)pattern;

                    /* Simple pattern like (n)-[r]->(m) */
                    if (path->elements && path->elements->count >= 1) {

                        /* Start with SELECT 1 to make it an existence check */
                        append_sql(ctx, "SELECT 1 FROM ");

                        bool first_table = true;
                        char node_aliases[10][32];  /* Support up to 10 nodes in pattern */
                        char node_ids[10][400];     /* each node's id expression */
                        bool node_is_external[10];  /* Track which nodes are from outer context */
                        int node_count = 0;

                        /* Brace form may carry an inner WHERE that references
                         * the subquery's own pattern variables (for example
                         * `m`, `r`). Register those inner variables against
                         * their subquery aliases, so that transform_expression
                         * can resolve them. Truncate the var context back after
                         * the subquery SQL is emitted (this mirrors the
                         * pattern-comprehension save/restore). */
                        int exists_saved_vars = transform_var_count(ctx->var_ctx);

                        /* Process each element in the path */
                        for (int i = 0; i < path->elements->count; i++) {
                            ast_node *element = path->elements->items[i];

                            if (element->type == AST_NODE_NODE_PATTERN) {
                                cypher_node_pattern *node = (cypher_node_pattern*)element;

                                /* Check if this node variable exists in outer context */
                                const char *outer_alias = NULL;
                                if (node->variable) {
                                    outer_alias = transform_var_get_alias(ctx->var_ctx, node->variable);
                                }

                                if (outer_alias) {
                                    /* Use the alias from the outer query. Do not
                                     * add it to FROM. */
                                    strncpy(node_aliases[node_count], outer_alias,
                                           sizeof(node_aliases[node_count]) - 1);
                                    node_aliases[node_count][sizeof(node_aliases[node_count]) - 1] = '\0';
                                    /* An outer variable whose alias is its id
                                     * expression: an entity seeded into an
                                     * EXISTS { } body (`<alias>.id`,
                                     * GQLITE-T-0139), or a node carried through
                                     * WITH / UNWIND (`_with_0.a`,
                                     * GQLITE-T-0450). Otherwise the id is
                                     * `<alias>.id`. */
                                    if (transform_var_alias_is_id(ctx->var_ctx, node->variable)) {
                                        snprintf(node_ids[node_count], sizeof(node_ids[node_count]), "%s", outer_alias);
                                    } else if (transform_var_is_projected(ctx->var_ctx, node->variable)) {
                                        /* An id, or a node held as a value: the
                                         * variable of a list comprehension or of a
                                         * list predicate. `[x IN nodes WHERE
                                         * (x)-->()]` compared the relationship with
                                         * the JSON text and kept nothing
                                         * (GQLITE-T-0553). */
                                        snprintf(node_ids[node_count], sizeof(node_ids[node_count]),
                                                 "(CASE WHEN typeof(%s) = 'text' AND json_valid(%s) "
                                                 "THEN json_extract(%s, '$.id') ELSE %s END)",
                                                 outer_alias, outer_alias, outer_alias, outer_alias);
                                    } else {
                                        snprintf(node_ids[node_count], sizeof(node_ids[node_count]), "%s.id", outer_alias);
                                    }
                                    node_is_external[node_count] = true;
                                } else {
                                    /* Generate new alias and add to FROM */
                                    if (!first_table) {
                                        append_sql(ctx, ", ");
                                    }
                                    snprintf(node_aliases[node_count], sizeof(node_aliases[node_count]),
                                            "n%d", node_count);
                                    append_sql(ctx, "nodes AS %s", node_aliases[node_count]);
                                    snprintf(node_ids[node_count], sizeof(node_ids[node_count]), "%s.id", node_aliases[node_count]);
                                    node_is_external[node_count] = false;
                                    /* Register the inner node var so an inner WHERE
                                     * can reference it (ExistentialSubquery1 [2]). */
                                    if (node->variable && exists_expr->where_clause) {
                                        transform_var_register_node(ctx->var_ctx, node->variable,
                                                                    node_aliases[node_count], NULL);
                                    }
                                    first_table = false;
                                }
                                node_count++;

                            } else if (element->type == AST_NODE_REL_PATTERN && i > 0) {
                                /* Relationship pattern: -[variable:TYPE]-> */
                                cypher_rel_pattern *rel = (cypher_rel_pattern*)element;
                                if (!first_table) {
                                    append_sql(ctx, ", ");
                                }
                                append_sql(ctx, "edges AS e%d", i/2);  /* Relationships are at odd indices */
                                /* Register the inner rel var for the inner WHERE
                                 * (ExistentialSubquery1 [4]: `type(r) = 'NA'`). */
                                if (rel->variable && exists_expr->where_clause) {
                                    char ealias[16];
                                    snprintf(ealias, sizeof(ealias), "e%d", i/2);
                                    transform_var_register_edge(ctx->var_ctx, rel->variable,
                                                                ealias, rel->type);
                                }
                                first_table = false;
                            }
                        }

                        /* Add WHERE clause for joins and constraints. `1` first:
                         * `EXISTS { () }` has no condition, and an empty WHERE
                         * was invalid SQL (GQLITE-T-0519). */
                        append_sql(ctx, " WHERE 1");

                        bool first_condition = false;
                        int rel_index = 0;

                        /* Generate join conditions between nodes and relationships */
                        for (int i = 0; i < path->elements->count; i++) {
                            ast_node *element = path->elements->items[i];

                            if (element->type == AST_NODE_REL_PATTERN && i > 0 && i < path->elements->count - 1) {
                                cypher_rel_pattern *rel = (cypher_rel_pattern*)element;

                                if (!first_condition) {
                                    append_sql(ctx, " AND ");
                                }

                                /* Join source node with relationship, respecting direction */
                                int left_node = i / 2;
                                int right_node = left_node + 1;

                                if (rel->left_arrow && !rel->right_arrow) {
                                    /* Incoming: <-[]-  means edge goes right_node -> left_node */
                                    append_sql(ctx, "e%d.source_id = %s AND e%d.target_id = %s",
                                              rel_index, node_ids[right_node],
                                              rel_index, node_ids[left_node]);
                                } else if (!rel->left_arrow && !rel->right_arrow) {
                                    /* Undirected: -[]-  match either direction */
                                    append_sql(ctx, "((e%d.source_id = %s AND e%d.target_id = %s) OR (e%d.source_id = %s AND e%d.target_id = %s))",
                                              rel_index, node_ids[left_node],
                                              rel_index, node_ids[right_node],
                                              rel_index, node_ids[right_node],
                                              rel_index, node_ids[left_node]);
                                } else {
                                    /* Outgoing: -[]->  (default) */
                                    append_sql(ctx, "e%d.source_id = %s AND e%d.target_id = %s",
                                              rel_index, node_ids[left_node],
                                              rel_index, node_ids[right_node]);
                                }

                                /* Add relationship type constraint if specified */
                                if (rel->type) {
                                    append_sql(ctx, " AND e%d.type = ", rel_index);
                                    append_string_literal(ctx, rel->type);
                                }

                                rel_index++;
                                first_condition = false;
                            } else if (element->type == AST_NODE_NODE_PATTERN) {
                                cypher_node_pattern *node = (cypher_node_pattern*)element;

                                /* Add label constraints if specified: one
                                 * condition per label */
                                if (has_labels(node)) {
                                    for (int j = 0; j < node->labels->count; j++) {
                                        const char *label = get_label_string(node->labels->items[j]);
                                        if (label) {
                                            if (!first_condition) {
                                                append_sql(ctx, " AND ");
                                            }

                                            int current_node = (i == 0) ? 0 : i / 2;
                                            append_sql(ctx, "EXISTS (SELECT 1 FROM node_labels WHERE node_id = %s AND label = ",
                                                      node_ids[current_node]);
                                            append_string_literal(ctx, label);
                                            append_sql(ctx, ")");
                                            first_condition = false;
                                        }
                                    }
                                }
                                /* `:A|B` (GQLITE-T-0439). */
                                {
                                    int alt_node = (i == 0) ? 0 : i / 2;
                                    char *alt = label_alternatives_cond(ctx, node, node_ids[alt_node]);
                                    if (alt) {
                                        /* alt starts with " AND " */
                                        append_sql(ctx, "%s", first_condition ? alt + 5 : alt);
                                        first_condition = false;
                                        free(alt);
                                    }
                                }
                            }
                        }

                        /* Fold the inner WHERE predicate into the subquery,
                         * now that the pattern's own variables are registered.
                         * ExistentialSubquery1 [2]/[4]. */
                        if (exists_expr->where_clause) {
                            append_sql(ctx, first_condition ? "(" : " AND (");
                            if (transform_condition(ctx, exists_expr->where_clause) < 0) {
                                transform_var_truncate_to(ctx->var_ctx, exists_saved_vars);
                                return -1;
                            }
                            append_sql(ctx, ")");
                            first_condition = false;
                        }

                        /* Restore the outer variable scope. */
                        transform_var_truncate_to(ctx->var_ctx, exists_saved_vars);
                    } else {
                        /* Empty pattern: should not happen */
                        append_sql(ctx, "SELECT 0");
                    }
                } else {
                    /* Unsupported pattern type */
                    ctx->has_error = true;
                    ctx->error_message = strdup("Unsupported pattern type in EXISTS expression");
                    return -1;
                }

                append_sql(ctx, ")");
                return 0;
            }

        case EXISTS_TYPE_PROPERTY:
            {
                CYPHER_DEBUG("Transforming EXISTS property expression");

                if (!exists_expr->expr.property) {
                    ctx->has_error = true;
                    ctx->error_message = strdup("EXISTS property expression is empty");
                    return -1;
                }

                /* Generate property existence check */
                /* This should be a property access like n.property */
                if (exists_expr->expr.property->type == AST_NODE_PROPERTY) {
                    cypher_property *prop = (cypher_property*)exists_expr->expr.property;

                    if (prop->expr->type == AST_NODE_IDENTIFIER) {
                        cypher_identifier *id = (cypher_identifier*)prop->expr;
                        const char *alias = transform_var_get_alias(ctx->var_ctx, id->name);

                        if (!alias) {
                            ctx->has_error = true;
                            char error[256];
                            snprintf(error, sizeof(error), transform_var_is_path(ctx->var_ctx, id->name) ? "SyntaxError: InvalidArgumentType: EXISTS property: `%s` is a path" : "SyntaxError: UndefinedVariable: EXISTS property: `%s` is not defined", id->name);
                            ctx->error_message = strdup(error);
                            return -1;
                        }

                        /* Multi-graph support: get graph prefix for table references */
                        const char *graph = transform_var_get_graph(ctx->var_ctx, id->name);
                        const char *gprefix = "";
                        char gprefix_buf[64] = "";
                        if (graph && graph[0] != '\0') {
                            snprintf(gprefix_buf, sizeof(gprefix_buf), "%s.", graph);
                            gprefix = gprefix_buf;
                        }

                        /* Generate SQL to check if property exists */
                        append_sql(ctx, "(");
                        append_sql(ctx, "EXISTS (SELECT 1 FROM %snode_props_text npt JOIN %sproperty_keys pk ON npt.key_id = pk.id WHERE npt.node_id = %s.id AND pk.key = ", gprefix, gprefix, alias);
                        append_string_literal(ctx, prop->property_name);
                        append_sql(ctx, ") OR ");
                        append_sql(ctx, "EXISTS (SELECT 1 FROM %snode_props_int npi JOIN %sproperty_keys pk ON npi.key_id = pk.id WHERE npi.node_id = %s.id AND pk.key = ", gprefix, gprefix, alias);
                        append_string_literal(ctx, prop->property_name);
                        append_sql(ctx, ") OR ");
                        append_sql(ctx, "EXISTS (SELECT 1 FROM %snode_props_real npr JOIN %sproperty_keys pk ON npr.key_id = pk.id WHERE npr.node_id = %s.id AND pk.key = ", gprefix, gprefix, alias);
                        append_string_literal(ctx, prop->property_name);
                        append_sql(ctx, ") OR ");
                        append_sql(ctx, "EXISTS (SELECT 1 FROM %snode_props_bool npb JOIN %sproperty_keys pk ON npb.key_id = pk.id WHERE npb.node_id = %s.id AND pk.key = ", gprefix, gprefix, alias);
                        append_string_literal(ctx, prop->property_name);
                        append_sql(ctx, ")");
                        append_sql(ctx, ")");

                        return 0;
                    } else {
                        ctx->has_error = true;
                        ctx->error_message = strdup("EXISTS property must reference a variable");
                        return -1;
                    }
                } else {
                    ctx->has_error = true;
                    ctx->error_message = strdup("EXISTS property expression must be a property access");
                    return -1;
                }
            }

        default:
            ctx->has_error = true;
            ctx->error_message = strdup("Unknown EXISTS expression type");
            return -1;
    }
}

/* Transform list predicate: all/any/none/single(x IN list WHERE predicate)
 *
 * Emits openCypher three-valued-logic semantics:
 *
 *   Let T = count of elements where (pred) is TRUE
 *       F = count where (pred) is FALSE
 *       N = count where (pred) is NULL
 *       TOT = T+F+N
 *
 *   all:    TOT=0 → TRUE ; F>0 → FALSE ; N>0 → NULL ; else TRUE
 *   any:    T>0 → TRUE  ; N>0 → NULL  ; else FALSE
 *   none:   T>0 → FALSE ; N>0 → NULL  ; else TRUE   (TOT=0 also TRUE)
 *   single: T>1 → FALSE ; N>0 → NULL  ; T=1 → TRUE  ; else FALSE
 *
 * SQL pattern:
 *   (SELECT CASE ... END FROM (SELECT (<pred>) AS p FROM json_each(<list>)))
 */
int transform_list_predicate(cypher_transform_context *ctx, cypher_list_predicate *pred)
{
    CYPHER_DEBUG("Transforming list predicate type %d", pred->pred_type);

    if (!pred || !pred->variable || !pred->list_expr || !pred->predicate) {
        ctx->has_error = true;
        ctx->error_message = strdup("Invalid list predicate");
        return -1;
    }

    /* The list reads the outer binding of the name (`any(x IN x.l WHERE
     * ...)`): translate it first. */
    char *list_sql = cypher_transform_capture_expression(ctx, pred->list_expr);
    if (!list_sql) return -1;

    /* The variable is bound inside the predicate only: save the outer
     * binding and put it back after. Only its alias was put back, as a
     * value: after `any(d IN [1, 2] WHERE d > 1)` a node `d` was a column
     * that did not exist (GQLITE-T-0540). */
    transform_var *saved_var = transform_var_save(ctx->var_ctx, pred->variable);

    /* Give this level's json_each a unique alias, so that nested quantifiers
     * (for example single(x IN ... WHERE none(y IN x ...))) do not shadow each
     * other. The inner json_each must not capture the outer iteration variable.
     * Map the predicate variable to "<alias>.value". (Quantifier6 family.) */
    char je_alias[32], je_value[40];
    snprintf(je_alias, sizeof(je_alias), "_je_%d", ctx->quantifier_counter++);
    snprintf(je_value, sizeof(je_value), "%s.value", je_alias);

    /* Register the predicate variable to map to <alias>.value, with the
     * element's type tag (a boolean stays a boolean). */
    transform_var_register_projected(ctx->var_ctx, pred->variable, je_value);
    {
        char tag[256];
        snprintf(tag, sizeof(tag),
                 "(CASE %s.type WHEN 'true' THEN 'bool' WHEN 'false' THEN 'bool' "
                 "WHEN 'array' THEN 'json' WHEN 'object' THEN 'json' WHEN 'text' THEN 'text' END)",
                 je_alias);
        transform_var_set_tag(ctx->var_ctx, pred->variable, tag);
    }

    /* all/any/none/single all use strict openCypher 3VL through the CASE below,
     * which uses SUM over json_each. (An earlier note claimed that `all` had to
     * keep a legacy "ignore NULL → TRUE" form to satisfy Precedence1 [14]–[28].
     * That conflict no longer exists: Precedence1 stays 55/55 under strict 3VL,
     * and strict 3VL fixes Quantifier4 [10].) */
    {
        /* all / any / none / single over null is null (GQLITE-T-0557). Before,
         * they gave the answer for an empty list. */
        append_sql(ctx, "(CASE WHEN (%s) IS NULL THEN NULL ELSE (SELECT CASE ", list_sql);
        switch (pred->pred_type) {
            case LIST_PRED_ALL:
                /* F>0 → FALSE ; N>0 → NULL ; else TRUE (strict 3VL,
                 * Quantifier4 [10]). */
                append_sql(ctx,
                    "WHEN SUM(CASE WHEN p IS NOT NULL AND NOT p THEN 1 ELSE 0 END) > 0 THEN 0 "
                    "WHEN SUM(CASE WHEN p IS NULL THEN 1 ELSE 0 END) > 0 THEN NULL "
                    "ELSE 1 ");
                break;
            case LIST_PRED_ANY:
                /* T>0 → TRUE ; N>0 → NULL ; else FALSE */
                append_sql(ctx,
                    "WHEN SUM(CASE WHEN p IS NOT NULL AND p THEN 1 ELSE 0 END) > 0 THEN 1 "
                    "WHEN SUM(CASE WHEN p IS NULL THEN 1 ELSE 0 END) > 0 THEN NULL "
                    "ELSE 0 ");
                break;
            case LIST_PRED_NONE:
                /* T>0 → FALSE ; N>0 → NULL ; else TRUE */
                append_sql(ctx,
                    "WHEN SUM(CASE WHEN p IS NOT NULL AND p THEN 1 ELSE 0 END) > 0 THEN 0 "
                    "WHEN SUM(CASE WHEN p IS NULL THEN 1 ELSE 0 END) > 0 THEN NULL "
                    "ELSE 1 ");
                break;
            case LIST_PRED_SINGLE:
                /* T>1 → FALSE ; N>0 → NULL ; T=1 → TRUE ; else FALSE */
                append_sql(ctx,
                    "WHEN SUM(CASE WHEN p IS NOT NULL AND p THEN 1 ELSE 0 END) > 1 THEN 0 "
                    "WHEN SUM(CASE WHEN p IS NULL THEN 1 ELSE 0 END) > 0 THEN NULL "
                    "WHEN SUM(CASE WHEN p IS NOT NULL AND p THEN 1 ELSE 0 END) = 1 THEN 1 "
                    "ELSE 0 ");
                break;
            default:
                break;
        }
        append_sql(ctx, "END FROM (SELECT (");
        int prc = transform_condition(ctx, pred->predicate);
        if (prc >= 0) append_sql(ctx, ") AS p FROM json_each(%s) AS %s)) END)", list_sql, je_alias);
        free(list_sql);
        transform_var_restore(ctx->var_ctx, pred->variable, saved_var);
        if (prc < 0) return -1;
    }

    return 0;
}

/* Transform reduce expression: reduce(acc = initial, x IN list | expr)
 *
 * SQL generation using recursive CTE:
 * (WITH RECURSIVE _reduce_N AS (
 *     SELECT initial AS acc, 0 AS idx
 *     UNION ALL
 *     SELECT (expression), idx + 1
 *     FROM _reduce_N, json_each(list)
 *     WHERE idx = json_each.key
 * )
 * SELECT acc FROM _reduce_N WHERE idx = json_array_length(list))
 */
int transform_reduce_expr(cypher_transform_context *ctx, cypher_reduce_expr *reduce)
{
    CYPHER_DEBUG("Transforming reduce expression");

    if (!reduce || !reduce->accumulator || !reduce->initial_value ||
        !reduce->variable || !reduce->list_expr || !reduce->expression) {
        ctx->has_error = true;
        ctx->error_message = strdup("Invalid reduce expression");
        return -1;
    }

    /* Generate unique CTE name */
    char cte_name[32];
    snprintf(cte_name, sizeof(cte_name), "_reduce_%d", ctx->reduce_counter++);

    /* The start value and the list read the outer bindings of the two
     * names: translate them first. */
    char *init_sql = cypher_transform_capture_expression(ctx, reduce->initial_value);
    if (!init_sql) return -1;
    char *list_sql = cypher_transform_capture_expression(ctx, reduce->list_expr);
    if (!list_sql) { free(init_sql); return -1; }

    /* The accumulator and the variable are bound inside reduce() only: save
     * the outer bindings and put them back after. Only the alias was put
     * back, as a value: after `reduce(acc = 0, r IN [1, 2] | acc + r)` a
     * relationship `r` was a column that did not exist (GQLITE-T-0540). */
    transform_var *saved_acc = transform_var_save(ctx->var_ctx, reduce->accumulator);
    transform_var *saved_var = transform_var_save(ctx->var_ctx, reduce->variable);

    append_sql(ctx, "(WITH RECURSIVE %s AS (SELECT %s AS acc, 0 AS idx UNION ALL SELECT (", cte_name, init_sql);
    free(init_sql);

    /* Register variables for the expression:
     * - accumulator maps to cte_name.acc
     * - variable maps to <cte_name>_e.value: each reduce() has its own
     *   json_each alias, so an inner reduce() reads the outer variable, not
     *   its own json_each (GQLITE-T-0493)
     */
    char acc_ref[64];
    snprintf(acc_ref, sizeof(acc_ref), "%s.acc", cte_name);
    char each_alias[48];
    snprintf(each_alias, sizeof(each_alias), "%s_e", cte_name);
    char var_ref[64];
    snprintf(var_ref, sizeof(var_ref), "%s.value", each_alias);
    transform_var_register_projected(ctx->var_ctx, reduce->accumulator, acc_ref);
    transform_var_register_projected(ctx->var_ctx, reduce->variable, var_ref);

    /* Transform the expression that computes new accumulator value */
    int rc = transform_expression(ctx, reduce->expression);
    if (rc >= 0)
        append_sql(ctx, "), %s.idx + 1 FROM %s, json_each(%s) AS %s WHERE %s.idx = %s.key) "
                        "SELECT acc FROM %s WHERE idx = json_array_length(%s))",
                   cte_name, cte_name, list_sql, each_alias, cte_name, each_alias, cte_name, list_sql);
    free(list_sql);

    /* the variable first: when both have one name, the accumulator's
     * saved binding is the outer one */
    transform_var_restore(ctx->var_ctx, reduce->variable, saved_var);
    transform_var_restore(ctx->var_ctx, reduce->accumulator, saved_acc);

    return rc < 0 ? -1 : 0;
}
