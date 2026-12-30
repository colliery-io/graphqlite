/*
 * MATCH clause transformation
 * Converts MATCH patterns into SQL SELECT queries
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "transform/cypher_transform.h"
#include "gql_thread_local.h"
#include "transform/transform_helpers.h"
#include "transform/sql_builder.h"
#include "parser/cypher_debug.h"

/* Forward declarations */
/* I-0047 P3: accumulate a bound-rel OPTIONAL endpoint constraint to be flushed
 * onto the last LEFT JOIN's ON after the path loop (see pending_optional_on). */
static void transform_ctx_append_pending_optional_on(cypher_transform_context *ctx,
                                                     const char *cond)
{
    if (!ctx || !cond || !cond[0]) return;
    if (!ctx->pending_optional_on) {
        ctx->pending_optional_on = strdup(cond);
        return;
    }
    size_t old_len = strlen(ctx->pending_optional_on);
    size_t add_len = strlen(cond) + 6; /* " AND " + NUL */
    char *grown = realloc(ctx->pending_optional_on, old_len + add_len);
    if (!grown) return;
    strcat(grown, " AND ");
    strcat(grown, cond);
    ctx->pending_optional_on = grown;
}

/* The alias of the node_labels join of a node. The alias of a node of an outer
 * scope is its id expression (`x.id`), and a dot is not valid in an alias
 * (GQLITE-T-0566). */
static void label_join_alias(char *out, size_t n, const char *node_alias, int i)
{
    snprintf(out, n, "_nl_%s_%d", node_alias, i);
    for (char *c = out; *c; c++) if (*c == '.') *c = '_';
}

static int transform_match_pattern(cypher_transform_context *ctx, ast_node *pattern, bool optional);

/* GQLITE-T-0411: an inline property whose value is a list or map literal
 * (`(n {l: [3]})`) filters by JSON value. It was ignored, so the pattern
 * matched every node. `id_ref` is the entity id SQL. Returns 0, or -1. */
static int append_json_prop_filter(cypher_transform_context *ctx, bool is_edge,
                                   const char *id_ref, const char *key, ast_node *value)
{
    bool saved_cmp = ctx->in_comparison;
    ctx->in_comparison = false;
    char *v = cypher_transform_capture_expression(ctx, value);
    ctx->in_comparison = saved_cmp;
    if (!v) return -1;
    char *esc_key = escape_sql_string(key);
    dynamic_buffer cond;
    dbuf_init(&cond);
    dbuf_appendf(&cond,
        "%s IN (SELECT pj.%s FROM %s pj JOIN property_keys pk ON pj.key_id = pk.id "
        "WHERE pk.key = '%s' AND json(pj.value) = json(%s))",
        id_ref, is_edge ? "edge_id" : "node_id", is_edge ? "edge_props_json" : "node_props_json",
        esc_key ? esc_key : key, v);
    sql_where(ctx->unified_builder, dbuf_get(&cond));
    dbuf_free(&cond);
    free(esc_key);
    free(v);
    return 0;
}

/* GQLITE-T-0421: an inline property whose value is any other expression
 * (`(n {id: i})` with i from UNWIND or WITH, `{k: x + 1}`, `{k: toUpper(s)}`)
 * filters by the value. It was dropped, so the pattern matched every node.
 * The value is compared with the property table of its own type
 * (_gql_typetag, where text has no tag). A null value matches nothing. */
static int append_expr_prop_filter(cypher_transform_context *ctx, bool is_edge,
                                   const char *id_ref, const char *key, ast_node *value)
{
    bool saved_cmp = ctx->in_comparison;
    ctx->in_comparison = false;
    char *v = cypher_transform_capture_expression(ctx, value);
    ctx->in_comparison = saved_cmp;
    if (!v) return -1;
    if (ast_yields_boolean(value)) {
        /* `{x: (NOT n:A)}`: a boolean by its shape is 1 / 0 with no tag in
         * SQL. It thus never reached the boolean table (GQLITE-T-0519). */
        size_t n = strlen(v) + 32;
        char *tagged = malloc(n);
        if (!tagged) { free(v); return -1; }
        snprintf(tagged, n, "_gql_retag((%s), 'bool')", v);
        free(v);
        v = tagged;
    }
    char *esc_key = escape_sql_string(key);
    const char *k = esc_key ? esc_key : key;
    const char *col = is_edge ? "edge_id" : "node_id";
    const char *pfx = is_edge ? "edge_props" : "node_props";
    dynamic_buffer cond;
    dbuf_init(&cond);
    dbuf_appendf(&cond,
        "%s IN ("
        "SELECT t.%s FROM %s_text t JOIN property_keys pk ON t.key_id = pk.id "
        "WHERE pk.key = '%s' AND t.value = (%s) AND typeof(%s) = 'text' AND _gql_typetag(%s) IS NULL "
        "UNION ALL SELECT t.%s FROM %s_int t JOIN property_keys pk ON t.key_id = pk.id "
        "WHERE pk.key = '%s' AND t.value = (%s) AND _gql_typetag(%s) IN ('int', 'real') "
        "UNION ALL SELECT t.%s FROM %s_real t JOIN property_keys pk ON t.key_id = pk.id "
        "WHERE pk.key = '%s' AND t.value = (%s) AND _gql_typetag(%s) IN ('int', 'real') "
        "UNION ALL SELECT t.%s FROM %s_bool t JOIN property_keys pk ON t.key_id = pk.id "
        "WHERE pk.key = '%s' AND _gql_typetag(%s) = 'bool' "
        "AND t.value = (CASE WHEN (%s) IN ('true', '1', 1) THEN 1 ELSE 0 END) "
        "UNION ALL SELECT t.%s FROM %s_json t JOIN property_keys pk ON t.key_id = pk.id "
        "WHERE pk.key = '%s' AND _gql_typetag(%s) = 'json' AND json(t.value) = json(%s))",
        id_ref,
        col, pfx, k, v, v, v,
        col, pfx, k, v, v,
        col, pfx, k, v, v,
        col, pfx, k, v, v,
        col, pfx, k, v, v);
    sql_where(ctx->unified_builder, dbuf_get(&cond));
    dbuf_free(&cond);
    free(esc_key);
    free(v);
    return 0;
}
static int generate_node_match(cypher_transform_context *ctx, cypher_node_pattern *node, const char *alias, bool optional);
/* Perf review F2 (defined further down, used by generate_node_match) */
static void stash_consumed_anchor(cypher_transform_context *ctx, const char *alias,
                                  const char *key, cypher_literal *lit);
static void anchor_where_lookups(cypher_transform_context *ctx, const ast_node *w, const char *var,
                                 dynamic_buffer *out, int *emitted);

/* An inline property pair that generate_node_match used as the driving JOIN.
 * The pair is recorded in the context, not removed from the AST. The same
 * MATCH is transformed again for RETURN after SET, REMOVE and DELETE, and
 * that transform must still filter on it (GQLITE-T-0393, GQLITE-T-0400). */
static void mark_pair_consumed(cypher_transform_context *ctx, const cypher_map_pair *pair)
{
    if (!ctx || !pair) return;
    if (ctx->consumed_count == ctx->consumed_cap) {
        int cap = ctx->consumed_cap ? ctx->consumed_cap * 2 : 4;
        const void **grown = realloc(ctx->consumed_pairs, (size_t)cap * sizeof(*grown));
        if (!grown) return;
        ctx->consumed_pairs = grown;
        ctx->consumed_cap = cap;
    }
    ctx->consumed_pairs[ctx->consumed_count++] = pair;
}

static bool pair_consumed(cypher_transform_context *ctx, const cypher_map_pair *pair)
{
    if (!ctx) return false;
    for (int i = 0; i < ctx->consumed_count; i++) {
        if (ctx->consumed_pairs[i] == pair) return true;
    }
    return false;
}

static int generate_relationship_match(cypher_transform_context *ctx, cypher_rel_pattern *rel,
                                     cypher_node_pattern *source_node, cypher_node_pattern *target_node,
                                     int rel_index, bool optional, path_type ptype,
                                     bool src_deferred, bool tgt_deferred);
/* T-0320 transitional alias: the previous call sites used the no-defer
 * variant. Keep a thin wrapper for clarity at the path-loop call site
 * that already computed the flags. */
static inline int generate_relationship_match_with_defer(
    cypher_transform_context *ctx, cypher_rel_pattern *rel,
    cypher_node_pattern *source_node, cypher_node_pattern *target_node,
    int rel_index, bool optional, path_type ptype,
    bool src_deferred, bool tgt_deferred)
{
    return generate_relationship_match(ctx, rel, source_node, target_node,
                                       rel_index, optional, ptype,
                                       src_deferred, tgt_deferred);
}

/*
 * Generate the proper node id reference for join conditions.
 * For regular nodes: returns "alias.id"
 * For projected variables (from WITH): returns just the alias (which IS the id)
 *
 * Returns a static buffer. It is not thread-safe and must be used immediately.
 * If var_name is NULL, falls back to using alias.id.
 */
static const char *get_node_id_ref(cypher_transform_context *ctx,
                                   const char *alias,
                                   const char *var_name)
{
    static GQL_THREAD_LOCAL char id_ref_buf[512];

    /* Check if this is a projected variable or a post-WITH node/edge (alias_is_id) */
    bool skip_id_suffix = var_name &&
        (transform_var_is_projected(ctx->var_ctx, var_name) ||
         transform_var_alias_is_id(ctx->var_ctx, var_name));

    if (skip_id_suffix && var_name && !transform_var_alias_is_id(ctx->var_ctx, var_name)) {
        /* A projected value: an id, or a node as JSON.
         * `WITH {k: a} AS m WITH m.k AS nd MATCH (x)<--(nd)` compared the
         * edge with the JSON text (GQLITE-T-0519). */
        snprintf(id_ref_buf, sizeof(id_ref_buf),
                 "(CASE WHEN typeof(%s) = 'integer' THEN %s WHEN json_valid(%s) THEN json_extract(%s, '$.id') END)",
                 alias, alias, alias, alias);
    } else if (skip_id_suffix) {
        /* For post-WITH variables, the alias IS the id value */
        snprintf(id_ref_buf, sizeof(id_ref_buf), "%s", alias);
    } else {
        /* For regular nodes, use alias.id */
        snprintf(id_ref_buf, sizeof(id_ref_buf), "%s.id", alias);
    }

    return id_ref_buf;
}

/* Is this node of an OPTIONAL path already in scope? It is when it is an
 * alias already joined, or a variable bound by an earlier clause. The second
 * case includes a node carried through WITH / UNWIND, whose alias is its id
 * column (GQLITE-T-0436). */
static bool optional_path_node_is_bound(cypher_transform_context *ctx,
                                        cypher_node_pattern *np, const char *alias)
{
    if (np->variable && transform_var_lookup(ctx->var_ctx, np->variable) &&
        (transform_var_is_bound(ctx->var_ctx, np->variable) ||
         transform_var_alias_is_id(ctx->var_ctx, np->variable) ||
         transform_var_is_projected(ctx->var_ctx, np->variable)))
        return true;
    if (!alias) return false;
    const char *fs = dbuf_get(&ctx->unified_builder->from);
    const char *js = dbuf_get(&ctx->unified_builder->joins);
    char needle[80];
    snprintf(needle, sizeof(needle), " AS %s", alias);
    return (fs && strstr(fs, needle)) || (js && strstr(js, needle));
}

/* " AND EXISTS (... label IN (...))" for a node written `(n:A|B)`, owned.
 * NULL when the node has no alternatives (GQLITE-T-0125). */
char *label_alternatives_cond(cypher_transform_context *ctx, cypher_node_pattern *node,
                              const char *id_expr)
{
    if (!node || !node->label_alternatives || node->label_alternatives->count == 0) return NULL;
    dynamic_buffer b;
    dbuf_init(&b);
    dbuf_appendf(&b, " AND EXISTS (SELECT 1 FROM %s WHERE node_id = %s AND label IN (",
                 get_graph_table(ctx, "node_labels"), id_expr);
    for (int i = 0; i < node->label_alternatives->count; i++) {
        const char *label = get_label_string(node->label_alternatives->items[i]);
        char *esc = escape_sql_string(label ? label : "");
        dbuf_appendf(&b, "%s'%s'", i > 0 ? ", " : "", esc ? esc : "");
        free(esc);
    }
    dbuf_append(&b, "))");
    char *out = strdup(dbuf_get(&b));
    dbuf_free(&b);
    return out;
}

/* Transform a MATCH clause into SQL */
/* OPTIONAL MATCH (a)-[:R]->(b {k: v}): the inline properties of an optional
 * pattern with a relationship were not applied at all. The new node was
 * joined on the relationship only, so every neighbour came back. In 1.0.0,
 * `MATCH (r) OPTIONAL MATCH (r)-[:OUT]->(t {name: 'o1'})` gave o1 and o2
 * (GQLITE-T-0554).
 * `(b {k: v})` means `(b) WHERE b.k = v`. The WHERE of an OPTIONAL MATCH is
 * applied where it belongs (the ON of the optional joins), so each inline
 * property moves there. An anonymous element gets a hidden name.
 * Variable-length relationships keep their map. */
static void optional_lift_inline_properties(cypher_transform_context *ctx, cypher_match *match)
{
    ast_node *lifted = NULL;
    for (int pi = 0; match->pattern && pi < match->pattern->count; pi++) {
        ast_node *pn = match->pattern->items[pi];
        if (!pn || pn->type != AST_NODE_PATH) continue;
        cypher_path *path = (cypher_path*)pn;
        if (!path->elements || path->elements->count < 3) continue;
        /* An anonymous node between two relationships gets a hidden name. The
         * emission that joins the whole pattern as one unit needs a name for
         * it. Without one, a pattern whose last node failed its label gave a
         * null row for each first hop (GQLITE-T-0555). */
        for (int ei = 2; ei < path->elements->count - 2; ei += 2) {
            ast_node *el = path->elements->items[ei];
            if (!el || el->type != AST_NODE_NODE_PATTERN) continue;
            cypher_node_pattern *np = (cypher_node_pattern*)el;
            if (np->variable) continue;
            char gen[48];
            snprintf(gen, sizeof(gen), "__gql_opt_%d", ctx->global_alias_counter++);
            np->variable = strdup(gen);
        }
        for (int ei = 0; ei < path->elements->count; ei++) {
            ast_node *el = path->elements->items[ei];
            if (!el) continue;
            ast_node **props = NULL;
            char **var = NULL;
            if (el->type == AST_NODE_NODE_PATTERN) {
                props = &((cypher_node_pattern*)el)->properties;
                var = &((cypher_node_pattern*)el)->variable;
            } else if (el->type == AST_NODE_REL_PATTERN && !((cypher_rel_pattern*)el)->varlen) {
                props = &((cypher_rel_pattern*)el)->properties;
                var = &((cypher_rel_pattern*)el)->variable;
            }
            if (!props || !*props || (*props)->type != AST_NODE_MAP) continue;
            cypher_map *map = (cypher_map*)*props;
            if (!map->pairs || map->pairs->count == 0) continue;
            if (!*var) {
                char gen[48];
                snprintf(gen, sizeof(gen), "__gql_opt_%d", ctx->global_alias_counter++);
                *var = strdup(gen);
                if (!*var) continue;
            }
            for (int k = 0; k < map->pairs->count; k++) {
                cypher_map_pair *pair = (cypher_map_pair*)map->pairs->items[k];
                if (!pair || !pair->key || !pair->value) continue;
                ast_node *lhs = (ast_node*)make_property((ast_node*)make_identifier(*var, el->location),
                                                        pair->key, el->location);
                ast_node *eq = (ast_node*)make_binary_op(BINARY_OP_EQ, lhs, pair->value, el->location);
                pair->value = NULL;                      /* moved */
                lifted = lifted ? (ast_node*)make_binary_op(BINARY_OP_AND, lifted, eq, el->location) : eq;
            }
            ast_node_free(*props);
            *props = NULL;
        }
    }
    if (!lifted) return;
    if (match->where) {
        match->where->parenthesized = true;
        match->where = (ast_node*)make_binary_op(BINARY_OP_AND, lifted, match->where, match->where->location);
    } else {
        match->where = lifted;
    }
}

/* Does `e` read the variable `var` directly: `var`, `var.k` or `f(var)`? */
static bool expr_reads_var(const ast_node *e, const char *var)
{
    if (!e || !var) return false;
    if (e->type == AST_NODE_IDENTIFIER) {
        const cypher_identifier *id = (const cypher_identifier*)e;
        return id->name && strcmp(id->name, var) == 0;
    }
    if (e->type == AST_NODE_PROPERTY) return expr_reads_var(((const cypher_property*)e)->expr, var);
    if (e->type == AST_NODE_FUNCTION_CALL) {
        const cypher_function_call *f = (const cypher_function_call*)e;
        for (int i = 0; f->args && i < f->args->count; i++)
            if (expr_reads_var(f->args->items[i], var)) return true;
    }
    return false;
}

static bool is_lookup_value(const ast_node *e)
{
    if (!e) return false;
    if (e->type == AST_NODE_PARAMETER) return true;
    return e->type == AST_NODE_LITERAL &&
           ((const cypher_literal*)e)->literal_type != LITERAL_NULL;
}

/* An AND-ed condition of the WHERE that pins `var`. `strict`: only
 * `var.k = <literal or parameter>`, which an index answers. Otherwise any `=`
 * or IN that reads the variable. */
static bool where_pins_var(const ast_node *w, const char *var, bool strict)
{
    if (!w || !var || w->type != AST_NODE_BINARY_OP) return false;
    const cypher_binary_op *op = (const cypher_binary_op*)w;
    if (op->op_type == BINARY_OP_AND)
        return where_pins_var(op->left, var, strict) || where_pins_var(op->right, var, strict);
    if (op->op_type != BINARY_OP_EQ && (strict || op->op_type != BINARY_OP_IN)) return false;
    if (!strict) return expr_reads_var(op->left, var) || expr_reads_var(op->right, var);
    const ast_node *l = op->left, *r = op->right;
    if (l && l->type != AST_NODE_PROPERTY) { const ast_node *t = l; l = r; r = t; }
    return l && l->type == AST_NODE_PROPERTY && is_lookup_value(r) &&
           ((const cypher_property*)l)->expr &&
           ((const cypher_property*)l)->expr->type == AST_NODE_IDENTIFIER &&
           expr_reads_var(l, var);
}

/* Is this end of a pattern selective: bound by an earlier clause, or with a
 * property to look up? `strict` as in where_pins_var. */
static bool path_end_is_pinned(cypher_transform_context *ctx, const cypher_node_pattern *np,
                               const ast_node *where, bool strict)
{
    if (np->variable && transform_var_lookup(ctx->var_ctx, np->variable)) return true;
    if (np->properties) {
        if (!strict || np->properties->type != AST_NODE_MAP) return !strict;
        const cypher_map *map = (const cypher_map*)np->properties;
        for (int k = 0; map->pairs && k < map->pairs->count; k++) {
            const cypher_map_pair *pair = (const cypher_map_pair*)map->pairs->items[k];
            if (pair && pair->key && is_lookup_value(pair->value)) return true;
        }
    }
    return where_pins_var(where, np->variable, strict);
}

/* The joins of a pattern are CROSS JOINs, so SQLite walks it as written.
 * `(a:P)-[:R]->(b:P {i: 500})` read every P and its relationships to find one b
 * (2.6 s on 100,000 nodes, against 0.03 ms written from b). When only the right
 * end is pinned, turn the pattern round: `(b)<-[:R]-(a)` is the same pattern.
 * This does not apply to the following (GQLITE-T-0560):
 * - a named path (the order of its elements is its value)
 * - a named variable-length relationship (the order of its list)
 * - a shortest path
 * - a relationship bound before */
static void start_paths_at_pinned_end(cypher_transform_context *ctx, cypher_match *match)
{
    for (int pi = 0; match->pattern && pi < match->pattern->count; pi++) {
        ast_node *pn = match->pattern->items[pi];
        if (!pn || pn->type != AST_NODE_PATH) continue;
        cypher_path *path = (cypher_path*)pn;
        int n = path->elements ? path->elements->count : 0;
        if (n < 3 || path->var_name || path->type != PATH_TYPE_NORMAL) continue;
        bool plain = true;
        for (int i = 0; i < n && plain; i++) {
            ast_node *el = path->elements->items[i];
            if (!el || el->type != (i % 2 ? AST_NODE_REL_PATTERN : AST_NODE_NODE_PATTERN)) { plain = false; break; }
            if (i % 2) {
                cypher_rel_pattern *r = (cypher_rel_pattern*)el;
                if ((r->varlen && r->variable) || (r->variable && transform_var_lookup(ctx->var_ctx, r->variable))) plain = false;
            }
        }
        if (!plain) continue;
        if (path_end_is_pinned(ctx, (cypher_node_pattern*)path->elements->items[0], match->where, false) ||
            !path_end_is_pinned(ctx, (cypher_node_pattern*)path->elements->items[n - 1], match->where, true))
            continue;
        for (int i = 0, j = n - 1; i < j; i++, j--) {
            ast_node *t = path->elements->items[i];
            path->elements->items[i] = path->elements->items[j];
            path->elements->items[j] = t;
        }
        for (int i = 1; i < n; i += 2) {
            cypher_rel_pattern *r = (cypher_rel_pattern*)path->elements->items[i];
            bool left = r->left_arrow;
            r->left_arrow = r->right_arrow;
            r->right_arrow = left;
        }
    }
}

int transform_match_clause(cypher_transform_context *ctx, cypher_match *match)
{
    if (ctx && match && match->optional) optional_lift_inline_properties(ctx, match);
    else if (ctx && match) start_paths_at_pinned_end(ctx, match);

    /* Joins before this clause: only a MATCH that starts the query groups its
     * leading-OPTIONAL joins (Graph6 [6], not Aggregation5 [2]). */
    size_t joins_at_start = sql_builder_joins_len(ctx->unified_builder);

    CYPHER_DEBUG("Transforming %s MATCH clause", match->optional ? "OPTIONAL" : "regular");

    if (!ctx || !match) {
        return -1;
    }

    /* Mark this as a read query */
    if (ctx->query_type == QUERY_TYPE_UNKNOWN) {
        ctx->query_type = QUERY_TYPE_READ;
    } else if (ctx->query_type == QUERY_TYPE_WRITE) {
        ctx->query_type = QUERY_TYPE_MIXED;
    }

    /* SQL builder mode is now determined at query level */

    /* Unified builder handles SELECT in RETURN clause, so there is no need to start
     * SELECT here */

    /* Multi-graph support: set current graph for table prefixing */
    ctx->current_graph = match->from_graph;

    /* Save variable count before processing patterns (for multi-graph support) */
    int var_count_before = transform_var_count(ctx->var_ctx);

    /* Each pattern's base for its anonymous `n_<j>` aliases is the counter here
     * plus the elements of the patterns before it (transform_match_pattern).
     * The constraint pass below can then name the same tables. It used the last
     * pattern's base for every pattern: `MATCH ()-[r]->(), (c)` gave "no such
     * column: n_3.id" (GQLITE-T-0516). */
    int anon_run = ctx->anon_node_counter;

    /* Process each pattern in the MATCH. This only adds table joins */
    const ast_node *outer_where = ctx->match_where;
    ctx->match_where = match->optional ? NULL : match->where;
    for (int i = 0; i < match->pattern->count; i++) {
        ast_node *pattern = match->pattern->items[i];

        if (pattern->type != AST_NODE_PATH) {
            ctx->has_error = true;
            ctx->error_message = strdup("Invalid pattern type in MATCH");
            ctx->match_where = outer_where;
            return -1;
        }

        if (transform_match_pattern(ctx, pattern, match->optional) < 0) {
            ctx->match_where = outer_where;
            return -1;
        }
    }
    ctx->match_where = outer_where;

    /* A walk of a later clause can start at a node this WHERE pins. This is
     * only for a variable that this clause made. In a subquery, a WHERE on a
     * variable from outside must not reach the clauses after the subquery. */
    if (!match->optional && match->where) {
        int n_vars = transform_var_count(ctx->var_ctx);
        for (int i = var_count_before; i < n_vars; i++) {
            transform_var *v = transform_var_at(ctx->var_ctx, i);
            if (v && v->name && v->kind == VAR_KIND_NODE)
                anchor_where_lookups(ctx, match->where, v->name, NULL, NULL);
        }
    }

    /* Multi-graph support: set graph on all newly registered variables */
    if (match->from_graph) {
        int var_count_after = transform_var_count(ctx->var_ctx);
        for (int i = var_count_before; i < var_count_after; i++) {
            transform_var *var = transform_var_at(ctx->var_ctx, i);
            if (var && var->name) {
                transform_var_set_graph(ctx->var_ctx, var->name, match->from_graph);
            }
        }
    }

    /* Now add WHERE constraints for all patterns */
    /* All constraints go through unified builder's sql_where() */
    
    /* For OPTIONAL MATCH, skip pattern constraint generation (constraints are in JOIN ON clauses) */
    if (match->optional) {
        goto handle_where_clause;
    }
    for (int i = 0; i < match->pattern->count; i++) {
        ast_node *pattern = match->pattern->items[i];
        cypher_path *path = (cypher_path*)pattern;
        ctx->anon_node_base = anon_run;
        anon_run += path->elements->count;
        
        /* Add constraints for each node in this pattern */
        for (int j = 0; j < path->elements->count; j++) {
            ast_node *element = path->elements->items[j];
            
            if (element->type == AST_NODE_NODE_PATTERN) {
                cypher_node_pattern *node = (cypher_node_pattern*)element;
                
                /* Use unified variable system for node variables */
                const char *alias;
                /* The alias of an anonymous node. It is declared at this scope
                 * because `alias` is read after the else block below. With a
                 * block-local buffer, an -O2 build reused its stack (garbage
                 * table alias in release builds, GQLITE-T-0430). */
                char temp_alias[32];
                if (node->variable) {
                    transform_var *var = transform_var_lookup(ctx->var_ctx, node->variable);
                    if (var && (var->kind == VAR_KIND_EDGE || var->kind == VAR_KIND_PATH)) {
                        ctx->has_error = true;
                        char msg[256];
                        snprintf(msg, sizeof(msg),
                                 "SyntaxError: VariableTypeConflict: Variable `%s` is already bound as a %s and cannot be used as a node",
                                 node->variable,
                                 var->kind == VAR_KIND_EDGE ? "relationship" : "path");
                        ctx->error_message = strdup(msg);
                        return -1;
                    }
                    if (!var) {
                        /* New variable: register it */
                        char *gen_alias = get_next_default_alias(ctx);
                        if (!gen_alias) {
                            ctx->has_error = true;
                            ctx->error_message = strdup("Failed to allocate alias");
                            return -1;
                        }
                        const char *label = has_labels(node) ? get_label_string(node->labels->items[0]) : NULL;
                        if (transform_var_register_node(ctx->var_ctx, node->variable, gen_alias, label) < 0) {
                            free(gen_alias);
                            ctx->has_error = true;
                            ctx->error_message = strdup("Failed to add node variable");
                            return -1;
                        }
                        free(gen_alias);
                    }
                    alias = transform_var_get_alias(ctx->var_ctx, node->variable);
                    if (!alias) {
                        ctx->has_error = true;
                        ctx->error_message = strdup("Failed to get node variable alias");
                        return -1;
                    }
                } else {
                    /* Anonymous node: use legacy approach for now */
                    snprintf(temp_alias, sizeof(temp_alias), "n_%d", ctx->anon_node_base + j);
                    alias = temp_alias;
                }
                
                /* Labels are now handled via JOIN in generate_node_match, so skip
                 * EXISTS */

                /* Add property VALUE constraints (the JOINs are in generate_node_match) */
                if (node->properties && node->properties->type == AST_NODE_MAP) {
                    cypher_map *map = (cypher_map*)node->properties;
                    if (map->pairs) {
                        for (int k = 0; k < map->pairs->count; k++) {
                            cypher_map_pair *pair = (cypher_map_pair*)map->pairs->items[k];
                            /* Skip the pair used as the driving JOIN */
                            if (!pair->key || pair_consumed(ctx, pair)) continue;
                            if (pair->value && pair->value->type == AST_NODE_LITERAL) {
                                /* Emit a per-property EXISTS subquery keyed by the
                                 * pair's key instead of reusing the first-pair
                                 * join's _prop_<alias>.value. Fixes GQLITE-T-0191:
                                 * {k1:v1, k2:v2, ...} previously generated
                                 * `_prop_<alias>.value = v1 AND _prop_<alias>.value = v2 ...`
                                 * which is impossible. */
                                cypher_literal *lit = (cypher_literal*)pair->value;
                                dynamic_buffer cond;
                                dbuf_init(&cond);

                                /* T-0307 follow-on: use get_node_id_ref, so a
                                 * WITH-bound node's alias (a column reference
                                 * like _with_0.a) is used directly. This
                                 * avoids an invalid `.id` suffix. */
                                char node_id_ref[256];
                                snprintf(node_id_ref, sizeof(node_id_ref), "%s",
                                         get_node_id_ref(ctx, alias, node->variable));

                                if (lit->literal_type == LITERAL_NULL) {
                                    /* Key should not exist on the node (in any scalar table). */
                                    dbuf_appendf(&cond,
                                        "NOT EXISTS(SELECT 1 FROM node_props_text npt "
                                        "JOIN property_keys pk ON npt.key_id = pk.id "
                                        "WHERE npt.node_id = %s AND pk.key = '%s') AND "
                                        "NOT EXISTS(SELECT 1 FROM node_props_int npi "
                                        "JOIN property_keys pk ON npi.key_id = pk.id "
                                        "WHERE npi.node_id = %s AND pk.key = '%s') AND "
                                        "NOT EXISTS(SELECT 1 FROM node_props_real npr "
                                        "JOIN property_keys pk ON npr.key_id = pk.id "
                                        "WHERE npr.node_id = %s AND pk.key = '%s') AND "
                                        "NOT EXISTS(SELECT 1 FROM node_props_bool npb "
                                        "JOIN property_keys pk ON npb.key_id = pk.id "
                                        "WHERE npb.node_id = %s AND pk.key = '%s')",
                                        node_id_ref, sql_esc_tmp(pair->key), node_id_ref, sql_esc_tmp(pair->key),
                                        node_id_ref, sql_esc_tmp(pair->key), node_id_ref, sql_esc_tmp(pair->key));
                                } else {
                                    const char *prop_table = "node_props_text";
                                    char value_sql[128];
                                    switch (lit->literal_type) {
                                        case LITERAL_STRING: {
                                            prop_table = "node_props_text";
                                            char *escaped = escape_sql_string(lit->value.string);
                                            snprintf(value_sql, sizeof(value_sql), "'%s'",
                                                     escaped ? escaped : lit->value.string);
                                            free(escaped);
                                            break;
                                        }
                                        case LITERAL_INTEGER:
                                            prop_table = "node_props_int";
                                            snprintf(value_sql, sizeof(value_sql), "%lld",
                                                     (long long)lit->value.integer);
                                            break;
                                        case LITERAL_DECIMAL:
                                            prop_table = "node_props_real";
                                            gql_sql_real(value_sql, sizeof(value_sql), lit->value.decimal);
                                            break;
                                        case LITERAL_BOOLEAN:
                                            prop_table = "node_props_bool";
                                            snprintf(value_sql, sizeof(value_sql), "%d",
                                                     lit->value.boolean ? 1 : 0);
                                            break;
                                        default:
                                            value_sql[0] = '\0';
                                            break;
                                    }
                                    dbuf_appendf(&cond,
                                        "EXISTS(SELECT 1 FROM %s t "
                                        "JOIN property_keys pk ON pk.id = t.key_id "
                                        "WHERE t.node_id = %s AND pk.key = '%s' AND t.value = %s)",
                                        prop_table, node_id_ref, sql_esc_tmp(pair->key), value_sql);
                                }

                                if (!dbuf_is_empty(&cond)) {
                                    sql_where(ctx->unified_builder, dbuf_get(&cond));
                                }
                                dbuf_free(&cond);
                            } else if (pair->value && pair->value->type == AST_NODE_PARAMETER) {
                                /* Handle parameter in property filter */
                                cypher_parameter *param = (cypher_parameter*)pair->value;
                                dynamic_buffer cond;
                                dbuf_init(&cond);
                                char node_id_ref[256];
                                snprintf(node_id_ref, sizeof(node_id_ref), "%s",
                                         get_node_id_ref(ctx, alias, node->variable));

                                /* Perf review F1: an index-driven semi-join over
                                 * the four typed tables. The previous OR of four
                                 * correlated EXISTS subqueries forced SQLite to
                                 * SCAN nodes and probe per row (~100x slower than a
                                 * literal at 10K nodes).
                                 * Each UNION ALL branch is a (key_id, value) lookup
                                 * on the typed table's covering index. Whichever
                                 * type the parameter binds to at run time finds its
                                 * rows. String, int, real, and bool params thus all
                                 * still match, and the SQL text stays independent
                                 * of parameter values. */
                                char *esc_key = escape_sql_string(pair->key);
                                const char *key_sql = esc_key ? esc_key : pair->key;
                                dbuf_appendf(&cond,
                                    "%s IN ("
                                    "SELECT npt.node_id FROM node_props_text npt "
                                    "JOIN property_keys pk ON npt.key_id = pk.id "
                                    "WHERE pk.key = '%s' AND npt.value = :%s AND :%s__gqlt = 'text' "
                                    "UNION ALL SELECT npi.node_id FROM node_props_int npi "
                                    "JOIN property_keys pk ON npi.key_id = pk.id "
                                    "WHERE pk.key = '%s' AND npi.value = :%s AND :%s__gqlt = 'num' "
                                    "UNION ALL SELECT npr.node_id FROM node_props_real npr "
                                    "JOIN property_keys pk ON npr.key_id = pk.id "
                                    "WHERE pk.key = '%s' AND npr.value = :%s AND :%s__gqlt = 'num' "
                                    "UNION ALL SELECT npb.node_id FROM node_props_bool npb "
                                    "JOIN property_keys pk ON npb.key_id = pk.id "
                                    "WHERE pk.key = '%s' AND npb.value = :%s AND :%s__gqlt = 'bool' "
                                    /* GQLITE-T-0411: a list or map parameter */
                                    "UNION ALL SELECT npj.node_id FROM node_props_json npj "
                                    "JOIN property_keys pk ON npj.key_id = pk.id "
                                    "WHERE pk.key = '%s' AND json(npj.value) = "
                                    "(CASE WHEN json_valid(:%s) THEN json(:%s) END) AND :%s__gqlt = 'json'"
                                    ")",
                                    node_id_ref,
                                    key_sql, param->name, param->name,
                                    key_sql, param->name, param->name,
                                    key_sql, param->name, param->name,
                                    key_sql, param->name, param->name,
                                    key_sql, param->name, param->name, param->name);
                                free(esc_key);

                                sql_where(ctx->unified_builder, dbuf_get(&cond));
                                dbuf_free(&cond);
                            } else if (pair->value && (pair->value->type == AST_NODE_LIST ||
                                                       pair->value->type == AST_NODE_MAP)) {
                                if (append_json_prop_filter(ctx, false,
                                        get_node_id_ref(ctx, alias, node->variable),
                                        pair->key, pair->value) < 0) return -1;
                            } else if (pair->value && pair->value->type == AST_NODE_PROPERTY) {
                                /* Handle a property access RHS like `item.id` where
                                 * `item` is an UNWIND-projected variable
                                 * (GQLITE-T-0185). Resolve the base through var_ctx
                                 * to its SQL alias (for example `_unwind_0.value`).
                                 * Then emit json_extract(<alias>, '$.<field>') as
                                 * the comparison RHS. */
                                cypher_property *prop = (cypher_property*)pair->value;
                                if (prop->expr && prop->expr->type == AST_NODE_IDENTIFIER && prop->property_name) {
                                    cypher_identifier *base_id = (cypher_identifier*)prop->expr;
                                    const char *base_alias = transform_var_get_alias(ctx->var_ctx, base_id->name);
                                    if (base_alias) {
                                        dynamic_buffer cond;
                                        dbuf_init(&cond);
                                        dbuf_appendf(&cond,
                                            "("
                                            "EXISTS(SELECT 1 FROM node_props_text npt "
                                            "JOIN property_keys pk ON npt.key_id = pk.id "
                                            "WHERE npt.node_id = %s.id AND pk.key = '%s' "
                                            "AND npt.value = _gql_map_get(%s, '%s', 0)) OR "
                                            "EXISTS(SELECT 1 FROM node_props_int npi "
                                            "JOIN property_keys pk ON npi.key_id = pk.id "
                                            "WHERE npi.node_id = %s.id AND pk.key = '%s' "
                                            "AND npi.value = _gql_map_get(%s, '%s', 0)) OR "
                                            "EXISTS(SELECT 1 FROM node_props_real npr "
                                            "JOIN property_keys pk ON npr.key_id = pk.id "
                                            "WHERE npr.node_id = %s.id AND pk.key = '%s' "
                                            "AND npr.value = _gql_map_get(%s, '%s', 0)) OR "
                                            "EXISTS(SELECT 1 FROM node_props_bool npb "
                                            "JOIN property_keys pk ON npb.key_id = pk.id "
                                            "WHERE npb.node_id = %s.id AND pk.key = '%s' "
                                            "AND npb.value = _gql_map_get(%s, '%s', 0))"
                                            ")",
                                            alias, sql_esc_tmp(pair->key), base_alias, sql_esc_tmp(prop->property_name),
                                            alias, sql_esc_tmp(pair->key), base_alias, sql_esc_tmp(prop->property_name),
                                            alias, sql_esc_tmp(pair->key), base_alias, sql_esc_tmp(prop->property_name),
                                            alias, sql_esc_tmp(pair->key), base_alias, sql_esc_tmp(prop->property_name));
                                        sql_where(ctx->unified_builder, dbuf_get(&cond));
                                        dbuf_free(&cond);
                                        continue;
                                    }
                                }
                                if (append_expr_prop_filter(ctx, false,
                                        get_node_id_ref(ctx, alias, node->variable),
                                        pair->key, pair->value) < 0) return -1;
                            } else if (pair->value) {
                                if (append_expr_prop_filter(ctx, false,
                                        get_node_id_ref(ctx, alias, node->variable),
                                        pair->key, pair->value) < 0) return -1;
                            }
                        }
                    }
                }
            } else if (element->type == AST_NODE_REL_PATTERN) {
                /* Handle relationship patterns, which need surrounding nodes */
                if (j == 0 || j + 1 >= path->elements->count) {
                    continue; /* Skip invalid relationship positions */
                }
                
                ast_node *prev_element = path->elements->items[j - 1];
                ast_node *next_element = path->elements->items[j + 1];
                
                if (prev_element->type != AST_NODE_NODE_PATTERN || next_element->type != AST_NODE_NODE_PATTERN) {
                    continue; /* Skip if not properly connected to nodes */
                }
                
                cypher_rel_pattern *rel = (cypher_rel_pattern*)element;
                cypher_node_pattern *source_node = (cypher_node_pattern*)prev_element;
                cypher_node_pattern *target_node = (cypher_node_pattern*)next_element;

                /* Skip variable-length relationships. They are handled in
                 * generate_relationship_match */
                if (rel->varlen) {
                    continue;
                }

                /* Get aliases using unified variable system */
                const char *source_alias, *target_alias, *edge_alias;

                /* Source node alias */
                if (source_node->variable) {
                    source_alias = transform_var_get_alias(ctx->var_ctx, source_node->variable);
                    if (!source_alias) {
                        /* Should have been added already, but add if missing */
                        char *gen_alias = get_next_default_alias(ctx);
                        if (gen_alias) {
                            transform_var_register_node(ctx->var_ctx, source_node->variable, gen_alias, NULL);
                            free(gen_alias);
                            source_alias = transform_var_get_alias(ctx->var_ctx, source_node->variable);
                        }
                    }
                    if (!source_alias) continue;
                } else {
                    static GQL_THREAD_LOCAL char temp_source[32];
                    snprintf(temp_source, sizeof(temp_source), "n_%d", ctx->anon_node_base + (j - 1));
                    source_alias = temp_source;
                }

                /* Target node alias */
                if (target_node->variable) {
                    target_alias = transform_var_get_alias(ctx->var_ctx, target_node->variable);
                    if (!target_alias) {
                        /* Should have been added already, but add if missing */
                        char *gen_alias = get_next_default_alias(ctx);
                        if (gen_alias) {
                            transform_var_register_node(ctx->var_ctx, target_node->variable, gen_alias, NULL);
                            free(gen_alias);
                            target_alias = transform_var_get_alias(ctx->var_ctx, target_node->variable);
                        }
                    }
                    if (!target_alias) continue;
                } else {
                    static GQL_THREAD_LOCAL char temp_target[32];
                    snprintf(temp_target, sizeof(temp_target), "n_%d", ctx->anon_node_base + (j + 1));
                    target_alias = temp_target;
                }

                /* Edge alias */
                if (rel->variable) {
                    edge_alias = transform_var_get_alias(ctx->var_ctx, rel->variable);
                    if (!edge_alias) {
                        /* New relationship variable */
                        char *gen_alias = get_next_default_alias(ctx);
                        if (gen_alias) {
                            transform_var_register_edge(ctx->var_ctx, rel->variable, gen_alias, rel->type);
                            free(gen_alias);
                            edge_alias = transform_var_get_alias(ctx->var_ctx, rel->variable);
                        }
                    }
                    if (!edge_alias) continue;
                } else {
                    /* This should not happen with AGE pattern, because anonymous
                     * rels get names assigned */
                    ctx->has_error = true;
                    ctx->error_message = strdup("Internal error: anonymous relationship without assigned name");
                    return -1;
                }

                /* Bound relationship from WITH: generate_relationship_match
                 * already emitted the endpoint/edge constraints via subqueries.
                 * Skip the legacy edge_alias.source_id constraint, which would
                 * produce invalid SQL like `_with_0.r.source_id`. */
                if (rel->variable &&
                    transform_var_alias_is_id(ctx->var_ctx, rel->variable)) {
                    continue;
                }

                /* Add relationship direction constraints using unified builder */
                dynamic_buffer rel_cond;
                dbuf_init(&rel_cond);

                /* Handle relationship direction */
                /* Get proper id references (handles projected variables from WITH) */
                char source_id_ref[256], target_id_ref[256];
                snprintf(source_id_ref, sizeof(source_id_ref), "%s",
                         get_node_id_ref(ctx, source_alias, source_node->variable));
                snprintf(target_id_ref, sizeof(target_id_ref), "%s",
                         get_node_id_ref(ctx, target_alias, target_node->variable));

                if (rel->left_arrow && !rel->right_arrow) {
                    /* <-[:TYPE]- (reversed: target -> source) */
                    dbuf_appendf(&rel_cond, "%s.source_id = %s AND %s.target_id = %s",
                              edge_alias, target_id_ref, edge_alias, source_id_ref);
                } else if (!rel->left_arrow && !rel->right_arrow) {
                    /* -[:TYPE]- or -- (undirected: match both directions) */
                    dbuf_appendf(&rel_cond, "((%s.source_id = %s AND %s.target_id = %s) OR (%s.source_id = %s AND %s.target_id = %s))",
                              edge_alias, source_id_ref, edge_alias, target_id_ref,
                              edge_alias, target_id_ref, edge_alias, source_id_ref);
                } else {
                    /* -[:TYPE]-> (forward only) */
                    dbuf_appendf(&rel_cond, "%s.source_id = %s AND %s.target_id = %s",
                              edge_alias, source_id_ref, edge_alias, target_id_ref);
                }

                /* Add relationship type constraint if specified */
                if (rel->type) {
                    /* Single type (legacy support) */
                    char *escaped = escape_sql_string(rel->type);
                    dbuf_appendf(&rel_cond, " AND %s.type = '%s'", edge_alias, escaped ? escaped : rel->type);
                    free(escaped);
                } else if (rel->types && rel->types->count > 0) {
                    /* Multiple types: generate OR conditions */
                    dbuf_appendf(&rel_cond, " AND (");
                    for (int t = 0; t < rel->types->count; t++) {
                        if (t > 0) {
                            dbuf_appendf(&rel_cond, " OR ");
                        }
                        /* Type names are stored as string literals in the list */
                        cypher_literal *type_lit = (cypher_literal*)rel->types->items[t];
                        char *type_escaped = escape_sql_string(type_lit->value.string);
                        dbuf_appendf(&rel_cond, "%s.type = '%s'", edge_alias, type_escaped ? type_escaped : type_lit->value.string);
                        free(type_escaped);
                    }
                    dbuf_appendf(&rel_cond, ")");
                }

                sql_where(ctx->unified_builder, dbuf_get(&rel_cond));
                dbuf_free(&rel_cond);

                /* Add inline property constraints for the relationship.
                 * Pattern like (a)-[r:KNOWS {name: 'x'}]->(b) should match
                 * only edges whose `name` property is 'x'. */
                if (rel->properties && rel->properties->type == AST_NODE_MAP) {
                    cypher_map *m = (cypher_map*)rel->properties;
                    if (m->pairs) {
                        for (int pi = 0; pi < m->pairs->count; pi++) {
                            cypher_map_pair *pair = (cypher_map_pair*)m->pairs->items[pi];
                            if (!pair->key || !pair->value) continue;
                            if (pair->value->type == AST_NODE_PARAMETER) {
                                /* Parameter in a relationship property filter, for
                                 * example ()-[r:KNOWS {tag: $t}]->(). Mirror the
                                 * node-pattern parameter handling: OR conditions
                                 * across each edge property type table, so string,
                                 * int, real, and bool params all match correctly.
                                 * (GitHub #96: previously parameters here were
                                 * silently skipped, so the filter matched every
                                 * edge of the type.) */
                                cypher_parameter *param = (cypher_parameter*)pair->value;
                                char *esc_key = escape_sql_string(pair->key);
                                const char *key_sql = esc_key ? esc_key : pair->key;
                                dynamic_buffer cond;
                                dbuf_init(&cond);
                                /* Perf review F1: same semi-join shape as the node
                                 * case.
                                 * The unary `+` stops SQLite from using the IN-list
                                 * as an inner rowid term. An edge pattern is
                                 * usually probed via idx_edges_source from a
                                 * scanned node. Without `+`, the planner looped
                                 * over every matching edge id per outer node (125
                                 * ms vs 3 ms at 10K nodes). As a filter, the list
                                 * is materialised once and checked per row. */
                                dbuf_appendf(&cond,
                                    "+%s.id IN ("
                                    "SELECT ept.edge_id FROM edge_props_text ept "
                                    "JOIN property_keys pk ON ept.key_id = pk.id "
                                    "WHERE pk.key = '%s' AND ept.value = :%s AND :%s__gqlt = 'text' "
                                    "UNION ALL SELECT epi.edge_id FROM edge_props_int epi "
                                    "JOIN property_keys pk ON epi.key_id = pk.id "
                                    "WHERE pk.key = '%s' AND epi.value = :%s AND :%s__gqlt = 'num' "
                                    "UNION ALL SELECT epr.edge_id FROM edge_props_real epr "
                                    "JOIN property_keys pk ON epr.key_id = pk.id "
                                    "WHERE pk.key = '%s' AND epr.value = :%s AND :%s__gqlt = 'num' "
                                    "UNION ALL SELECT epb.edge_id FROM edge_props_bool epb "
                                    "JOIN property_keys pk ON epb.key_id = pk.id "
                                    "WHERE pk.key = '%s' AND epb.value = :%s AND :%s__gqlt = 'bool' "
                                    /* GQLITE-T-0411: a list or map parameter */
                                    "UNION ALL SELECT epj.edge_id FROM edge_props_json epj "
                                    "JOIN property_keys pk ON epj.key_id = pk.id "
                                    "WHERE pk.key = '%s' AND json(epj.value) = "
                                    "(CASE WHEN json_valid(:%s) THEN json(:%s) END) AND :%s__gqlt = 'json'"
                                    ")",
                                    edge_alias,
                                    key_sql, param->name, param->name,
                                    key_sql, param->name, param->name,
                                    key_sql, param->name, param->name,
                                    key_sql, param->name, param->name,
                                    key_sql, param->name, param->name, param->name);
                                free(esc_key);
                                sql_where(ctx->unified_builder, dbuf_get(&cond));
                                dbuf_free(&cond);
                                continue;
                            }
                            if (pair->value->type == AST_NODE_LIST || pair->value->type == AST_NODE_MAP) {
                                char ref[300];
                                snprintf(ref, sizeof(ref), "+%s.id", edge_alias);
                                if (append_json_prop_filter(ctx, true, ref, pair->key, pair->value) < 0)
                                    return -1;
                                continue;
                            }
                            if (pair->value->type != AST_NODE_LITERAL) {
                                char ref[300];
                                snprintf(ref, sizeof(ref), "+%s.id", edge_alias);
                                if (append_expr_prop_filter(ctx, true, ref, pair->key, pair->value) < 0)
                                    return -1;
                                continue;
                            }
                            cypher_literal *lit = (cypher_literal*)pair->value;
                            const char *tbl = NULL;
                            char val_buf[256] = "";
                            switch (lit->literal_type) {
                                case LITERAL_STRING: tbl = "edge_props_text";
                                    { char *esc = escape_sql_string(lit->value.string);
                                      snprintf(val_buf, sizeof(val_buf), "'%s'", esc ? esc : lit->value.string);
                                      free(esc); } break;
                                case LITERAL_INTEGER: tbl = "edge_props_int";
                                    snprintf(val_buf, sizeof(val_buf), "%lld", (long long)lit->value.integer); break;
                                case LITERAL_DECIMAL: tbl = "edge_props_real";
                                    gql_sql_real(val_buf, sizeof(val_buf), lit->value.decimal); break;
                                case LITERAL_BOOLEAN: tbl = "edge_props_bool";
                                    snprintf(val_buf, sizeof(val_buf), "%d", lit->value.boolean ? 1 : 0); break;
                                default: continue;
                            }
                            if (!tbl) continue;
                            char *esc_key = escape_sql_string(pair->key);
                            char prop_cond[1024];
                            snprintf(prop_cond, sizeof(prop_cond),
                                "EXISTS (SELECT 1 FROM %s ep JOIN property_keys pk ON ep.key_id = pk.id "
                                "WHERE ep.edge_id = %s.id AND pk.key = '%s' AND ep.value = %s)",
                                tbl, edge_alias, esc_key ? esc_key : pair->key, val_buf);
                            free(esc_key);
                            sql_where(ctx->unified_builder, prop_cond);
                        }
                    }
                }
            }
        }
    }

handle_where_clause:
    /* Handle the WHERE clause if present: capture the expression to unified
     * builder */
    if (match->where) {
        /* Save current sql_buffer state (transform_expression uses it temporarily) */
        char *saved_buffer = NULL;
        size_t saved_size = ctx->sql_size;
        if (saved_size > 0) {
            saved_buffer = strdup(ctx->sql_buffer);
            if (!saved_buffer) {
                ctx->has_error = true;
                ctx->error_message = strdup("Memory allocation failed");
                return -1;
            }
        }

        /* Clear sql_buffer temporarily */
        ctx->sql_size = 0;
        if (ctx->sql_buffer) {
            ctx->sql_buffer[0] = '\0';
        }

        /* Transform the WHERE expression, which appends to sql_buffer. Perf
         * review F7: the root is a top-level conjunct. */
        ctx->where_conjunct = true;
        int where_rc = transform_expression(ctx, match->where);
        ctx->where_conjunct = false;
        if (where_rc < 0) {
            free(saved_buffer);
            return -1;
        }

        /* Add the expression to the appropriate clause.
         * For OPTIONAL MATCH, append to the last LEFT JOIN's ON clause
         * rather than the outer WHERE, so NULL rows are preserved (issue #34b). */
        if (ctx->sql_size > 0) {
            if (match->optional && sql_builder_joins_len(ctx->unified_builder) == joins_at_start) {
                /* OPTIONAL MATCH of variables that are all bound, with a
                 * WHERE: `MATCH (p) OPTIONAL MATCH (p) WHERE p.x IS NULL`
                 * (GQLITE-T-0540). The pattern added no join. The WHERE thus
                 * went onto the last join of an earlier clause (it filtered
                 * the rows of that clause) or after the FROM ("near AND").
                 * An OPTIONAL MATCH keeps each row, and nulls only the
                 * variables it brings in. It brings in none here, so it and
                 * its WHERE change nothing. */
            } else if (match->optional) {
                sql_join_append_on(ctx->unified_builder, ctx->sql_buffer);

                /* T-0320: for each defer pair recorded by the rel handler,
                 * produce a rewritten copy of the WHERE and inject it into
                 * the edge JOIN's ON clause. The copy has
                 * `<edge_alias>.<endpoint_col>` in place of
                 * `<deferred_alias>.id`. This pushes the predicate filter
                 * PRE-LEFT-JOIN, so non-matching inner rows do not multiply
                 * outer rows. MatchWhere6 [1]/[2]/[3] family. */
                for (int dp = 0; dp < ctx->optional_defer_pairs_count; dp++) {
                    const char *edge_a = ctx->optional_defer_pairs[dp].edge_alias;
                    /* One rewritten copy per join: every deferred alias of
                     * that join is replaced in the same copy. A WHERE can
                     * read two of them (`q.n = 'q' AND o.n = 'o'`, or a node
                     * and a relationship). It then does not name a table
                     * joined later ("ON clause references tables to its
                     * right", GQLITE-T-0463). */
                    bool seen = false;
                    for (int dq = 0; dq < dp && !seen; dq++)
                        seen = strcmp(ctx->optional_defer_pairs[dq].edge_alias, edge_a) == 0;
                    if (seen) continue;
                    char *rewritten = strdup(ctx->sql_buffer);
                    if (!rewritten) continue;
                    int n_occ = 0;
                    for (int dq = dp; dq < ctx->optional_defer_pairs_count; dq++) {
                        if (strcmp(ctx->optional_defer_pairs[dq].edge_alias, edge_a) != 0) continue;
                        const char *def_alias = ctx->optional_defer_pairs[dq].deferred_alias;
                        const char *col = ctx->optional_defer_pairs[dq].endpoint_col;
                        /* `<def_alias>.id` becomes `<edge_a>.<col>`, or the
                         * expression itself when the endpoint is one. */
                        char needle[80];
                        snprintf(needle, sizeof(needle), "%s.id", def_alias);
                        size_t nlen = strlen(needle);
                        char repl[600];
                        if (col[0] == '(') snprintf(repl, sizeof(repl), "%s", col);
                        else snprintf(repl, sizeof(repl), "%s.%s", edge_a, col);
                        size_t rlen = strlen(repl);
                        int occ = 0;
                        for (const char *q = rewritten; (q = strstr(q, needle)) != NULL; q += nlen) {
                            /* whole alias only: `_gql_default_alias_1.id` is not
                             * `_gql_default_alias_11.id` */
                            if (q > rewritten && (isalnum((unsigned char)q[-1]) || q[-1] == '_')) continue;
                            occ++;
                        }
                        if (occ == 0) continue;
                        n_occ += occ;
                        size_t cap = strlen(rewritten) + (size_t)occ * (rlen > nlen ? rlen - nlen : 0) + 1;
                        char *out = malloc(cap);
                        if (!out) continue;
                        char *op = out;
                        const char *cur = rewritten;
                        for (;;) {
                            const char *hit = strstr(cur, needle);
                            while (hit && hit > rewritten &&
                                   (isalnum((unsigned char)hit[-1]) || hit[-1] == '_'))
                                hit = strstr(hit + nlen, needle);
                            if (!hit) { strcpy(op, cur); break; }
                            memcpy(op, cur, (size_t)(hit - cur)); op += hit - cur;
                            memcpy(op, repl, rlen); op += rlen;
                            cur = hit + nlen;
                        }
                        free(rewritten);
                        rewritten = out;
                    }
                    /* Inject into the edge JOIN's ON. Find ` AS <edge_a> ` in
                     * the joins buffer. The end of that JOIN's ON is the
                     * position of the next " LEFT JOIN" / " JOIN" / " CROSS
                     * JOIN" or end-of-buffer. Insert " AND <rewritten>"
                     * there. */
                    sql_builder *b = ctx->unified_builder;
                    const char *jbuf = dbuf_get(&b->joins);
                    if (!jbuf) { free(rewritten); continue; }
                    char marker[80];
                    snprintf(marker, sizeof(marker), " AS %s", edge_a);
                    const char *anchor = NULL;
                    /* Find last occurrence of the marker. */
                    for (const char *p = jbuf; (p = strstr(p, marker)) != NULL; p++) {
                        anchor = p;
                    }
                    if (!anchor) { free(rewritten); continue; }
                    /* Move past the marker. */
                    anchor += strlen(marker);
                    /* Find the start of the next JOIN keyword. */
                    const char *next_left = strstr(anchor, " LEFT JOIN ");
                    const char *next_inner = strstr(anchor, " JOIN ");
                    const char *next_cross = strstr(anchor, " CROSS JOIN ");
                    const char *insertion = NULL;
                    if (next_left) insertion = next_left;
                    if (next_inner && (!insertion || next_inner < insertion)) insertion = next_inner;
                    if (next_cross && (!insertion || next_cross < insertion)) insertion = next_cross;
                    if (n_occ == 0) {
                        /* A WHERE on the relationship itself (`r <> r2`) must
                         * filter the edge join too. Otherwise a rejected edge
                         * leaves a null row (Match7 [11], GQLITE-T-0449).
                         * A WHERE on outer variables only must do so too.
                         * Otherwise each edge gave its own null row, and a
                         * named relationship stayed bound (GQLITE-T-0470).
                         * The WHERE cannot name a table joined after this
                         * one. */
                        char edge_ref[96];
                        snprintf(edge_ref, sizeof(edge_ref), "%s.", edge_a);
                        bool later_ref = false;
                        for (const char *p = insertion; p && !later_ref && (p = strstr(p, " AS ")) != NULL; p += 4) {
                            const char *nm = p + 4;
                            size_t nl = strcspn(nm, " ");
                            if (nl == 0 || nl > 70) continue;
                            char ref[80];
                            snprintf(ref, sizeof(ref), "%.*s.", (int)nl, nm);
                            for (const char *q = rewritten; (q = strstr(q, ref)) != NULL; q++) {
                                if (q > rewritten && (isalnum((unsigned char)q[-1]) || q[-1] == '_')) continue;
                                later_ref = true;
                                break;
                            }
                        }
                        if (later_ref && !strstr(rewritten, edge_ref)) { free(rewritten); continue; }
                    }
                    if (!insertion) {
                        /* End of buffer: just append. */
                        dbuf_appendf(&b->joins, " AND %s", rewritten);
                    } else {
                        /* Build replacement: prefix + " AND <rewritten>" + suffix. */
                        size_t prefix_len = insertion - jbuf;
                        size_t old_jlen = strlen(jbuf);
                        size_t inj_len = 5 + strlen(rewritten); /* " AND " */
                        char *new_jbuf = malloc(old_jlen + inj_len + 1);
                        if (new_jbuf) {
                            memcpy(new_jbuf, jbuf, prefix_len);
                            memcpy(new_jbuf + prefix_len, " AND ", 5);
                            memcpy(new_jbuf + prefix_len + 5, rewritten, strlen(rewritten));
                            memcpy(new_jbuf + prefix_len + inj_len,
                                   jbuf + prefix_len, old_jlen - prefix_len);
                            new_jbuf[old_jlen + inj_len] = '\0';
                            /* Replace the joins buffer. */
                            dbuf_clear(&b->joins);
                            dbuf_append(&b->joins, new_jbuf);
                            free(new_jbuf);
                        }
                    }
                    free(rewritten);
                }
            } else {
                sql_where(ctx->unified_builder, ctx->sql_buffer);
            }
        }

        /* T-0320: clear defer-pair tracking after WHERE is processed, so
         * subsequent MATCH clauses do not see stale pairs. */
        cypher_transform_clear_defer_pairs(ctx);

        /* Restore sql_buffer */
        ctx->sql_size = saved_size;
        if (saved_buffer) {
            strcpy(ctx->sql_buffer, saved_buffer);
            free(saved_buffer);
        } else if (ctx->sql_buffer) {
            ctx->sql_buffer[0] = '\0';
        }
    }

    /* I-0047 P3: flush any stashed bound-rel OPTIONAL endpoint constraint onto
     * the last LEFT JOIN's ON (the fresh target node's join, now emitted).
     * Runs whether or not a WHERE clause was present (Match7 [4],
     * MatchWhere6 [5]). */
    if (ctx->pending_optional_on) {
        sql_join_append_on(ctx->unified_builder, ctx->pending_optional_on);
        free(ctx->pending_optional_on);
        ctx->pending_optional_on = NULL;
    }

    /* A leading OPTIONAL MATCH matches as one unit (Graph6 [6]). */
    if (match->optional && joins_at_start == 0) {
        sql_builder_group_anchor_joins(ctx->unified_builder);
    }

    /* Clear current graph after MATCH processing */
    ctx->current_graph = NULL;

    return 0;
}

/* A name for the CTE of a variable-length relationship that the query does
 * not have yet: `_varlen_path_<no>`, from `no` up in steps of 100
 * (GQLITE-T-0554). Gives the number used. */
static int varlen_cte_free_name(cypher_transform_context *ctx, int no, char *out, size_t out_size)
{
    for (;;) {
        char probe[72];
        snprintf(out, out_size, "_varlen_path_%d", no);
        snprintf(probe, sizeof(probe), "%s(", out);
        const char *c1 = dbuf_get(&ctx->unified_builder->cte);
        const char *c2 = dbuf_get(&ctx->unified_builder->pre_cte);
        if (!((c1 && strstr(c1, probe)) || (c2 && strstr(c2, probe)))) return no;
        no += 100;
    }
}

/* A variable can hold a relationship as a value, out of a list or a map:
 * `WITH last(relationships(p)) AS e MATCH (a)-[e]->(b)`, `UNWIND rels AS e`.
 * It binds the pattern to that relationship (GQLITE-T-0552: it was refused as
 * a value).
 * Before the path is transformed, the relationship's row is joined by the id
 * of the value. The variable becomes the id column of that row, as a
 * relationship carried by `WITH r` is (`_with_0.r`).
 * A value that is not a relationship, or null, has no row: a MATCH finds
 * nothing for it, and an OPTIONAL MATCH gives nulls. A literal stays a
 * VariableTypeConflict (Match2 [13]). */
static void bind_relationship_values(cypher_transform_context *ctx, cypher_path *path, bool optional)
{
    for (int i = 0; path->elements && i < path->elements->count; i++) {
        ast_node *el = path->elements->items[i];
        if (!el || el->type != AST_NODE_REL_PATTERN) continue;
        cypher_rel_pattern *rel = (cypher_rel_pattern*)el;
        if (!rel->variable || rel->varlen) continue;
        transform_var *rv = transform_var_lookup(ctx->var_ctx, rel->variable);
        /* A relationship bound by an earlier MATCH, in an OPTIONAL MATCH:
         * `MATCH (a)-[e]->(b) OPTIONAL MATCH (x)-[e]->(y)`. Its alias is a
         * table of the earlier clause, and the optional pattern joined its
         * new nodes ON 1=1, so x was every node (GQLITE-T-0552). As an id
         * column it takes the path of a relationship carried by WITH, which
         * joins the pattern as one unit on the id. */
        /* (a variable that exists before its pattern is transformed was
         * bound by an earlier clause) */
        if (optional && rv && rv->kind == VAR_KIND_EDGE && !rv->alias_is_id &&
            rv->table_alias && !strchr(rv->table_alias, '.') && !rv->cte_name) {
            char id_col[96];
            snprintf(id_col, sizeof(id_col), "%s.id", rv->table_alias);
            transform_var_register_edge(ctx->var_ctx, rel->variable, id_col, NULL);
            transform_var_set_alias_is_id(ctx->var_ctx, rel->variable, true);
            transform_var_set_bound(ctx->var_ctx, rel->variable, true);
            /* That path asks which end node is in scope. A node of an
             * earlier MATCH is: its table is joined already. Say so now,
             * before this pattern joins its own new nodes. */
            for (int k = i - 1; k <= i + 1; k += 2) {
                if (k < 0 || k >= path->elements->count) continue;
                ast_node *ne = path->elements->items[k];
                if (!ne || ne->type != AST_NODE_NODE_PATTERN) continue;
                cypher_node_pattern *np = (cypher_node_pattern*)ne;
                if (!np->variable || !transform_var_lookup(ctx->var_ctx, np->variable)) continue;
                if (optional_path_node_is_bound(ctx, np, transform_var_get_alias(ctx->var_ctx, np->variable)))
                    transform_var_set_bound(ctx->var_ctx, np->variable, true);
            }
            continue;
        }
        if (!rv || rv->kind != VAR_KIND_PROJECTED || rv->is_scalar_value) continue;
        const char *val = transform_var_get_alias(ctx->var_ctx, rel->variable);
        if (!val) continue;
        char *fresh = get_next_default_alias(ctx);
        char *on = fresh ? sqlite3_mprintf(
            "%s.id = (CASE WHEN typeof(%s) = 'text' AND json_valid(%s) AND "
            "json_type(%s, '$.startNode') IS NOT NULL THEN json_extract(%s, '$.id') END)",
            fresh, val, val, val, val) : NULL;
        if (!on) { free(fresh); continue; }
        /* The value is a column of a WITH / UNWIND table (`_with_0.e`): that
         * table must be in FROM before the relationship's row joins it. */
        char src[64] = "";
        const char *dot = strchr(val, '.');
        if (dot) {
            const char *start = dot;
            while (start > val && (isalnum((unsigned char)start[-1]) || start[-1] == '_')) start--;
            size_t len = (size_t)(dot - start);
            if (len > 0 && len < sizeof(src)) { memcpy(src, start, len); src[len] = '\0'; }
        }
        bool in_from = src[0] && !dbuf_is_empty(&ctx->unified_builder->from) &&
                       strstr(dbuf_get(&ctx->unified_builder->from), src) != NULL;
        bool in_joins = src[0] && !dbuf_is_empty(&ctx->unified_builder->joins) &&
                        strstr(dbuf_get(&ctx->unified_builder->joins), src) != NULL;
        bool outer_ref = false;
        for (int oi = 0; src[0] && oi < ctx->correlated_outer_count; oi++)
            if (ctx->correlated_outer_aliases[oi] && strcmp(ctx->correlated_outer_aliases[oi], src) == 0)
                outer_ref = true;
        if (src[0] && !in_from && !in_joins && !outer_ref) {
            if (!dbuf_is_empty(&ctx->unified_builder->from))
                sql_join(ctx->unified_builder, SQL_JOIN_CROSS, src, NULL, NULL);
            else
                sql_from(ctx->unified_builder, src, NULL);
        }
        sql_join(ctx->unified_builder, SQL_JOIN_LEFT, "edges", fresh, on);
        char id_col[96];
        snprintf(id_col, sizeof(id_col), "%s.id", fresh);
        transform_var_register_edge(ctx->var_ctx, rel->variable, id_col, NULL);
        transform_var_set_alias_is_id(ctx->var_ctx, rel->variable, true);
        transform_var_set_bound(ctx->var_ctx, rel->variable, true);
        sqlite3_free(on);
        free(fresh);
    }
}

/* Transform a single pattern (path) */
static int transform_match_pattern(cypher_transform_context *ctx, ast_node *pattern, bool optional)
{
    cypher_path *path = (cypher_path*)pattern;

    CYPHER_DEBUG("Transforming %s path with %d elements", optional ? "OPTIONAL" : "regular", path->elements->count);

    bind_relationship_values(ctx, path, optional);

    /* Allocate a fresh range of anon-node alias indices for this pattern.
     * Anonymous `n_<j>` aliases then do not collide with anon nodes from
     * sibling patterns / preceding MATCH clauses. */
    ctx->anon_node_base = ctx->anon_node_counter;
    ctx->anon_node_counter += path->elements->count;
    
    /* If the path has a variable name, register it as a path variable.
     * T-0333 (Match6 [5]/[7]/[9]): if the path has a name (for example
     * `MATCH p = (a:L)<--(:M)`), the path projection needs to reference every
     * element by alias to build the hydrated path. Anonymous nodes/rels would
     * emit `null` and produce broken `[id,null,null]` strings. Synthesize
     * names here, so the subsequent MATCH-emission pass registers each one
     * and the path projection can resolve them. */
    if (path->var_name) {
        for (int j = 0; j < path->elements->count; j++) {
            ast_node *el = path->elements->items[j];
            if (el->type == AST_NODE_NODE_PATTERN) {
                cypher_node_pattern *np = (cypher_node_pattern*)el;
                if (!np->variable || !np->variable[0]) {
                    char gen[48];
                    snprintf(gen, sizeof(gen), "_pv_n%d_%d", ctx->anon_node_base, j);
                    np->variable = strdup(gen);
                }
            } else if (el->type == AST_NODE_REL_PATTERN) {
                cypher_rel_pattern *rp = (cypher_rel_pattern*)el;
                if (!rp->variable || !rp->variable[0]) {
                    char gen[48];
                    snprintf(gen, sizeof(gen), "_pv_e%d_%d", ctx->anon_node_base, j);
                    rp->variable = strdup(gen);
                }
            }
        }
        CYPHER_DEBUG("Registering path variable: %s with %d elements", path->var_name, path->elements->count);
        if (register_path_variable(ctx, path->var_name, path) < 0) {
            /* register_path_variable already set a specific message if it
             * detected a conflict. Only fall back to a generic message if
             * none is present. */
            if (!ctx->error_message) {
                ctx->has_error = true;
                ctx->error_message = strdup("Failed to register path variable");
            }
            return -1;
        }
        CYPHER_DEBUG("Successfully registered path variable: %s", path->var_name);
    } else {
        CYPHER_DEBUG("Path has no variable name - skipping registration");
    }
    
    /* For now, handle simple node patterns */
    /* TODO: Handle relationship patterns */

    /* T-0320: for OPTIONAL MATCH paths, compute per-element "defer to rel
     * handler" flags. A node element is deferred when:
     *   - this MATCH is OPTIONAL,
     *   - the node is NEW in this MATCH (not bound by prior clause),
     *   - the node is adjacent to a non-varlen relationship pattern,
     *   - AT LEAST ONE other endpoint of that rel IS bound.
     *
     * Deferred nodes are NOT emitted by the path-element loop. The rel
     * handler emits them as
     * `LEFT JOIN nodes AS X ON X.id = edge.<src|tgt>_id` AFTER the edge LEFT
     * JOIN. X is then correlated through the edge. This preserves OPTIONAL
     * semantics: X is null when no edge matches. The varlen path uses a
     * separate code path (already restructured for some shapes). */
    /* T-0330: detect multi-rel OPTIONAL paths eligible for the
     * combined-EXISTS collapse. Eligibility:
     *  - OPTIONAL MATCH.
     *  - 2+ non-varlen rels.
     *  - No user-visible rel variables (synthetic ones from AGE
     *    are OK).
     *  - No named path captures this rel.
     *  - At least one unbound intermediate node.
     *
     * When eligible, emit ONE `LEFT JOIN nodes AS X ON EXISTS(...)` that
     * encodes the FULL chain, and skip all per-rel emissions. Without this,
     * rel1's EXISTS populates the intermediate b even when rel2 does not
     * match. That is wrong per Cypher 'all-or-none' OPTIONAL semantics. */
    bool path_combined_exists = false;
    bool path_has_user_rel_var = false;
    /* GQLITE-T-0556: a variable-length relationship next to other
     * relationships. Each relationship had its own LEFT JOIN, so a later hop
     * that failed left the row of the walk:
     * `OPTIONAL MATCH (a)-[:R*]->(b)-[:S]->(c)` gave b with a null c. The
     * walk goes into the derived table below with the other hops. A walk with
     * a variable is joined back to its row after it. */
    bool path_has_varlen = false;
    if (optional && path->elements && path->elements->count >= 5) {
        int n_rels = 0;
        bool all_eligible = true;
        bool has_user_rel_var = false;
        for (int j = 0; j < path->elements->count; j++) {
            ast_node *el = path->elements->items[j];
            if (el->type != AST_NODE_REL_PATTERN) continue;
            cypher_rel_pattern *r = (cypher_rel_pattern *)el;
            if (r->varlen) {
                /* a walk variable bound before (a list of relationships
                 * from a WITH) pins the walk: not here */
                if (r->variable && transform_var_lookup(ctx->var_ctx, r->variable)) { all_eligible = false; break; }
                path_has_varlen = true;
                n_rels++;
                continue;
            }
            /* A named relationship is bound back from the derived table below
             * (GQLITE-T-0463). The legacy EXISTS form cannot do this, and
             * falls back to per-relationship emission. */
            if (r->variable &&
                strncmp(r->variable, "_gql_default_alias_", 19) != 0) {
                has_user_rel_var = true;
            }
            n_rels++;
        }
        bool has_path_var = false;
        for (int vi = 0; vi < ctx->var_ctx->count; vi++) {
            if (ctx->var_ctx->vars[vi].kind == VAR_KIND_PATH) {
                has_path_var = true;
                break;
            }
        }
        /* Restrict to paths where every INTERMEDIATE node (between two rels)
         * has a user variable. Anonymous intermediates cannot be referenced
         * as `<alias>.id` inside the EXISTS subquery. The existing per-rel
         * emission handles them correctly via edge.target_id =
         * edge2.source_id implicit chains. */
        bool intermediates_named = true;
        for (int j = 2; j < path->elements->count - 2; j += 2) {
            ast_node *el = path->elements->items[j];
            if (el->type != AST_NODE_NODE_PATTERN) continue;
            cypher_node_pattern *np = (cypher_node_pattern *)el;
            if (!np->variable) {
                intermediates_named = false;
                break;
            }
        }
        /* The derived table joins to the rows of the clauses before. An
         * OPTIONAL MATCH that starts the query has none. This emission then
         * gave a SELECT with no FROM ("no such column"), for any leading
         * `OPTIONAL MATCH (a)-->(b)-->(c)` with a named middle node
         * (GQLITE-T-0555). The per-relationship emission groups a leading
         * optional pattern as one unit. */
        bool has_outer_rows = ctx->unified_builder && !dbuf_is_empty(&ctx->unified_builder->from);
        if (all_eligible && (!has_path_var || path_has_varlen) && n_rels >= 2 && n_rels <= 16 && intermediates_named && has_outer_rows) {
            path_combined_exists = true;
            path_has_user_rel_var = has_user_rel_var;
        } else {
            path_has_varlen = false;
        }
    }
    /* GQLITE-T-0336 (P3, MatchWhere6 [5]): a single BOUND relationship
     * (`WITH r ... OPTIONAL MATCH (a2)<-[r]-(b2) WHERE ...`) whose two
     * endpoints are both fresh. Neither endpoint can anchor the other, so
     * the per-rel emission either cross-multiplies or filters the anchor
     * row away. Route it through the derived-table chain below, which
     * pins the edge by id and yields both endpoint ids. */
    if (!path_combined_exists && optional && path->elements &&
        path->elements->count == 3 &&
        path->elements->items[0]->type == AST_NODE_NODE_PATTERN &&
        path->elements->items[1]->type == AST_NODE_REL_PATTERN &&
        path->elements->items[2]->type == AST_NODE_NODE_PATTERN) {
        cypher_rel_pattern *r = (cypher_rel_pattern *)path->elements->items[1];
        cypher_node_pattern *s0 = (cypher_node_pattern *)path->elements->items[0];
        cypher_node_pattern *s2 = (cypher_node_pattern *)path->elements->items[2];
        bool rel_bound = r->variable && !r->varlen &&
                         transform_var_alias_is_id(ctx->var_ctx, r->variable);
        bool s0_fresh = s0->variable && !transform_var_lookup(ctx->var_ctx, s0->variable);
        bool s2_fresh = s2->variable && !transform_var_lookup(ctx->var_ctx, s2->variable);
        bool has_path_var = false;
        for (int vi = 0; vi < ctx->var_ctx->count; vi++) {
            if (ctx->var_ctx->vars[vi].kind == VAR_KIND_PATH) { has_path_var = true; break; }
        }
        if (rel_bound && s0_fresh && s2_fresh && !has_path_var &&
            !s0->properties && !s2->properties) {
            path_combined_exists = true;
        }
        /* A relationship with both endpoints fresh and nothing bound. No
         * outer row anchors the path, so each start node that failed the
         * WHERE gave its own null row. The derived table matches the whole
         * path, then joins it to the outer row (GQLITE-T-0470). */
        bool rel_fresh = !r->varlen &&
                         (!r->variable || !transform_var_lookup(ctx->var_ctx, r->variable));
        bool s0_new = !s0->variable || !transform_var_lookup(ctx->var_ctx, s0->variable);
        bool s2_new = !s2->variable || !transform_var_lookup(ctx->var_ctx, s2->variable);
        bool outer_rows = ctx->unified_builder && !dbuf_is_empty(&ctx->unified_builder->from);
        if (!path_combined_exists && outer_rows && rel_fresh && s0_new && s2_new && !has_path_var &&
            !s0->properties && !s2->properties) {
            path_combined_exists = true;
            path_has_user_rel_var = r->variable &&
                strncmp(r->variable, "_gql_default_alias_", 19) != 0;
        }
    }

    bool *defer_to_rel = NULL;
    if (optional && path->elements && path->elements->count > 0) {
        /* Three ranges of flags:
         * - [0, n): the node at i is deferred to a rel next to it.
         * - [n, 2n): rel i emits its deferred source.
         * - [2n, 3n): rel i emits its deferred target.
         * A node deferred to the previous rel is in scope for the next one,
         * which must not emit it again (Match7 [19]: `(a)-->(b)-[*]->(c)`
         * lost the varlen start = b condition). */
        defer_to_rel = calloc((size_t)path->elements->count * 3, sizeof(bool));
        if (!defer_to_rel) {
            ctx->has_error = true;
            ctx->error_message = strdup("Out of memory in path emission analysis");
            return -1;
        }
        for (int j = 0; j < path->elements->count; j++) {
            ast_node *el = path->elements->items[j];
            if (el->type != AST_NODE_REL_PATTERN) continue;
            if (j == 0 || j + 1 >= path->elements->count) continue;
            cypher_rel_pattern *r = (cypher_rel_pattern *)el;
            /* Bound rels (for example
             * `WITH r ... OPTIONAL MATCH ...-[r]-...`) use a WHERE-based
             * constraint emission, not a fresh edge JOIN. The endpoint node
             * JOINs must come from the path loop's generate_node_match, so do
             * not defer them. */
            if (r->variable &&
                transform_var_alias_is_id(ctx->var_ctx, r->variable)) {
                continue;
            }
            ast_node *prev = path->elements->items[j - 1];
            ast_node *next = path->elements->items[j + 1];
            if (prev->type != AST_NODE_NODE_PATTERN ||
                next->type != AST_NODE_NODE_PATTERN) continue;
            cypher_node_pattern *src = (cypher_node_pattern *)prev;
            cypher_node_pattern *tgt = (cypher_node_pattern *)next;

            /* An endpoint is "available" for the edge JOIN's ON in two cases:
             * (a) a prior clause bound it, OR (b) an earlier rel in THIS path
             * deferred it. In case (b) it will be in scope by the time this
             * rel handler runs. */
            bool src_avail = false, tgt_avail = false;
            if (src->variable) {
                transform_var *v = transform_var_lookup(ctx->var_ctx, src->variable);
                src_avail = (v != NULL);
            }
            if (tgt->variable) {
                transform_var *v = transform_var_lookup(ctx->var_ctx, tgt->variable);
                tgt_avail = (v != NULL);
            }
            /* Pre-deferred from an earlier rel in this same path. The
             * previous rel handler emits a deferred node, so it is in scope
             * for the next rel. */
            if (!src_avail && defer_to_rel[j - 1]) src_avail = true;
            if (!tgt_avail && defer_to_rel[j + 1]) tgt_avail = true;

            /* Defer the unavailable endpoint when the OTHER endpoint
             * is available (so this rel's ON can anchor to it). */
            int n_el = path->elements->count;
            if (!src_avail && tgt_avail) {
                defer_to_rel[j - 1] = true;
                defer_to_rel[n_el + j] = true;
            }
            if (src_avail && !tgt_avail) {
                defer_to_rel[j + 1] = true;
                defer_to_rel[2 * n_el + j] = true;
            }
        }
    }

    /* T-0330: emit the combined-EXISTS LEFT JOIN for eligible
     * multi-rel OPTIONAL paths, BEFORE the per-element loop.
     * Skips the per-rel and per-intermediate-node emissions
     * inside the loop. */
    bool *combined_node_skip = NULL;
    if (path_combined_exists) {
        combined_node_skip = calloc(path->elements->count, sizeof(bool));
        if (!combined_node_skip) {
            ctx->has_error = true;
            ctx->error_message = strdup("Out of memory in path combined-EXISTS");
            free(defer_to_rel);
            return -1;
        }
        /* Assign aliases to all node positions in the path. Bound vars
         * already have aliases, new vars get registered, and anonymous nodes
         * get synthetic n_<index>. */
        const char *node_alias[64] = {0};
        int n_count = path->elements->count;
        if (n_count > 64) n_count = 64;
        for (int j = 0; j < n_count; j++) {
            ast_node *el = path->elements->items[j];
            if (el->type != AST_NODE_NODE_PATTERN) continue;
            cypher_node_pattern *np = (cypher_node_pattern *)el;
            if (np->variable) {
                const char *al = transform_var_get_alias(ctx->var_ctx, np->variable);
                if (!al) {
                    char *gen = get_next_default_alias(ctx);
                    if (gen) {
                        const char *lbl = has_labels(np) ? get_label_string(np->labels->items[0]) : NULL;
                        transform_var_register_node(ctx->var_ctx, np->variable, gen, lbl);
                        free(gen);
                        al = transform_var_get_alias(ctx->var_ctx, np->variable);
                    }
                }
                node_alias[j] = al;
            } else {
                static GQL_THREAD_LOCAL char anon_buf[64][32];
                snprintf(anon_buf[j], sizeof(anon_buf[j]), "n_%d", ctx->anon_node_base + j);
                node_alias[j] = anon_buf[j];
            }
        }

        /* GQLITE-T-0336 (P3): when TWO OR MORE nodes of the chain are
         * unbound, one `LEFT JOIN nodes AS X ON EXISTS(...)` per node cannot
         * work. The EXISTS for the first node references the alias of a node
         * joined later ("ON clause references tables to its right",
         * MatchWhere6 [7]).
         * Materialise the whole chain once as a derived table that yields the
         * node id of every position. LEFT JOIN it on the bound positions,
         * then LEFT JOIN each unbound node on its id column. A WHERE on the
         * OPTIONAL MATCH is pushed into the derived table's ON through the
         * T-0320 defer-pair rewrite (`<alias>.id` -> `<derived>.p<j>`), so
         * the chain is all-or-none. */
        {
            int unbound_count = 0;
            bool derived_ok = true;
            bool is_bound_pos[64] = {0};
            for (int j = 0; j < n_count; j++) {
                ast_node *el = path->elements->items[j];
                if (el->type != AST_NODE_NODE_PATTERN) continue;
                cypher_node_pattern *np = (cypher_node_pattern *)el;
                bool bound = optional_path_node_is_bound(ctx, np, node_alias[j]);
                is_bound_pos[j] = bound;
                if (!bound) {
                    unbound_count++;
                    /* Inline properties on an unbound chain node are not
                     * folded into the derived table. Keep the legacy path. */
                    if (np->properties) derived_ok = false;
                }
            }
            if (derived_ok && (unbound_count >= 2 || (path_has_varlen && unbound_count >= 1))) {
                char *dt_alias = get_next_default_alias(ctx);
                if (!dt_alias) {
                    ctx->has_error = true;
                    ctx->error_message = strdup("Out of memory in OPTIONAL derived table");
                    free(combined_node_skip);
                    free(defer_to_rel);
                    return -1;
                }
                dynamic_buffer dt; dbuf_init(&dt);
                dynamic_buffer bound_rel_on; dbuf_init(&bound_rel_on);
                dynamic_buffer dt_extra_sel; dbuf_init(&dt_extra_sel);
                dbuf_append(&dt, "(SELECT ");
                bool first_sel = true;
                for (int j = 0; j < n_count; j++) {
                    if (path->elements->items[j]->type != AST_NODE_NODE_PATTERN) continue;
                    if (!first_sel) dbuf_append(&dt, ", ");
                    first_sel = false;
                    dbuf_appendf(&dt, "_n%d.id AS p%d", j, j);
                }
                size_t dt_sel_end = 0; (void)dt_sel_end;
                dbuf_append(&dt, "__EXTRA_SEL__");
                dbuf_append(&dt, " FROM ");
                int ri = 0;
                bool dt_rel_is_walk[64] = {0};
                char dt_walk_cte[16][64];
                bool dt_fail = false;
                for (int j = 0; j < path->elements->count; j++) {
                    if (path->elements->items[j]->type != AST_NODE_REL_PATTERN) continue;
                    cypher_rel_pattern *wr = (cypher_rel_pattern *)path->elements->items[j];
                    if (ri > 0) dbuf_append(&dt, ", ");
                    if (wr->varlen && ri < 64) {
                        /* the walk, as its recursive CTE (in the direction
                         * of the pattern: start_id is the node on the left) */
                        char walk_cte[64];
                        varlen_cte_free_name(ctx, j, walk_cte, sizeof(walk_cte));
                        if (generate_varlen_cte(ctx, wr, NULL, NULL, walk_cte, NULL) < 0) dt_fail = true;
                        dbuf_appendf(&dt, "%s _ce%d", walk_cte, ri);
                        dt_rel_is_walk[ri] = true;
                        if (ri < 16) snprintf(dt_walk_cte[ri], sizeof(dt_walk_cte[ri]), "%s", walk_cte);
                    } else {
                        dbuf_appendf(&dt, "%s _ce%d", get_graph_table(ctx, "edges"), ri);
                    }
                    ri++;
                }
                if (dt_fail) {
                    ctx->has_error = true;
                    ctx->error_message = strdup("Failed to generate variable-length CTE");
                    dbuf_free(&dt); dbuf_free(&bound_rel_on); dbuf_free(&dt_extra_sel);
                    free(dt_alias); free(combined_node_skip); free(defer_to_rel);
                    return -1;
                }
                int dt_rels = ri;
                for (int j = 0; j < n_count; j++) {
                    if (path->elements->items[j]->type != AST_NODE_NODE_PATTERN) continue;
                    dbuf_appendf(&dt, ", %s _n%d", get_graph_table(ctx, "nodes"), j);
                }
                dbuf_append(&dt, " WHERE ");
                ri = 0;
                bool first_c = true;
                for (int j = 0; j < path->elements->count; j++) {
                    ast_node *el = path->elements->items[j];
                    if (el->type != AST_NODE_REL_PATTERN) continue;
                    cypher_rel_pattern *r = (cypher_rel_pattern *)el;
                    if (!first_c) dbuf_append(&dt, " AND ");
                    first_c = false;
                    if (r->varlen) {
                        cypher_varlen_range *range = (cypher_varlen_range *)r->varlen;
                        int min_h = range->min_hops >= 0 ? range->min_hops : 1;
                        int max_h = range->max_hops;   /* -1: no upper bound */
                        dbuf_appendf(&dt, "(_ce%d.start_id = _n%d.id AND _ce%d.end_id = _n%d.id AND _ce%d.depth >= %d",
                                     ri, j - 1, ri, j + 1, ri, min_h);
                        if (max_h >= 0) dbuf_appendf(&dt, " AND _ce%d.depth <= %d", ri, max_h);
                        if (max_h >= 0 && min_h > max_h) dbuf_append(&dt, " AND 0");
                        dbuf_append(&dt, ")");
                        /* a walk with a variable: its list of relationship
                         * ids comes out, to find the walk's row again */
                        if (r->variable)
                            dbuf_appendf(&dt_extra_sel, ", _ce%d.visited AS _ce%d_vis", ri, ri);
                        ri++;
                        continue;      /* type and properties are in the CTE */
                    }
                    if (r->left_arrow && !r->right_arrow) {
                        dbuf_appendf(&dt, "(_ce%d.source_id = _n%d.id AND _ce%d.target_id = _n%d.id)",
                                     ri, j + 1, ri, j - 1);
                    } else if (!r->left_arrow && !r->right_arrow) {
                        dbuf_appendf(&dt, "((_ce%d.source_id = _n%d.id AND _ce%d.target_id = _n%d.id) "
                                          "OR (_ce%d.source_id = _n%d.id AND _ce%d.target_id = _n%d.id))",
                                     ri, j - 1, ri, j + 1, ri, j + 1, ri, j - 1);
                    } else {
                        dbuf_appendf(&dt, "(_ce%d.source_id = _n%d.id AND _ce%d.target_id = _n%d.id)",
                                     ri, j - 1, ri, j + 1);
                    }
                    if (r->type) {
                        char *esc = escape_sql_string(r->type);
                        dbuf_appendf(&dt, " AND _ce%d.type = '%s'", ri, esc ? esc : r->type);
                        free(esc);
                    } else if (r->types && r->types->count > 0) {
                        dbuf_appendf(&dt, " AND _ce%d.type IN (", ri);
                        for (int t = 0; t < r->types->count; t++) {
                            cypher_literal *tl = (cypher_literal *)r->types->items[t];
                            char *esc = escape_sql_string(tl->value.string);
                            dbuf_appendf(&dt, "%s'%s'", t ? ", " : "", esc ? esc : tl->value.string);
                            free(esc);
                        }
                        dbuf_append(&dt, ")");
                    }
                    if (r->variable && !transform_var_alias_is_id(ctx->var_ctx, r->variable) &&
                        strncmp(r->variable, "_gql_default_alias_", 19) != 0) {
                        /* A named, new relationship: its edge id comes out of
                         * the derived table and is joined back below. */
                        dbuf_appendf(&dt_extra_sel, ", _ce%d.id AS _ce%d_id", ri, ri);
                    }
                    if (r->variable && transform_var_alias_is_id(ctx->var_ctx, r->variable)) {
                        /* Bound relationship: pin the edge to the bound id.
                         * The id is an outer column, so it goes in the ON. */
                        const char *rid = transform_var_get_alias(ctx->var_ctx, r->variable);
                        if (rid) dbuf_appendf(&bound_rel_on, "%s_ce%d_id = %s",
                                              dbuf_is_empty(&bound_rel_on) ? "" : " AND ", ri, rid);
                        dbuf_appendf(&dt_extra_sel, ", _ce%d.id AS _ce%d_id", ri, ri);
                    }
                    ri++;
                }
                for (int a = 0; a < dt_rels; a++)
                    for (int b = a + 1; b < dt_rels; b++) {
                        bool wa = a < 64 && dt_rel_is_walk[a], wb = b < 64 && dt_rel_is_walk[b];
                        if (!wa && !wb)
                            dbuf_appendf(&dt, " AND _ce%d.id <> _ce%d.id", a, b);
                        else if (wa != wb)
                            /* a walk does not use the relationship of a
                             * fixed hop of the same pattern */
                            dbuf_appendf(&dt, " AND _ce%d.visited NOT LIKE '%%,' || _ce%d.id || ',%%'",
                                         wa ? a : b, wa ? b : a);
                        /* two walks: not checked against each other, as in
                         * the per-relationship emission */
                    }
                /* Labels of the unbound chain nodes live inside the chain. */
                for (int j = 0; j < n_count; j++) {
                    ast_node *el = path->elements->items[j];
                    if (el->type != AST_NODE_NODE_PATTERN || is_bound_pos[j]) continue;
                    cypher_node_pattern *np = (cypher_node_pattern *)el;
                    { char idx[32]; snprintf(idx, sizeof(idx), "_n%d.id", j);
                      char *alt = label_alternatives_cond(ctx, np, idx);
                      if (alt) { dbuf_append(&dt, alt); free(alt); } }
                    if (!has_labels(np)) continue;
                    for (int li = 0; li < np->labels->count; li++) {
                        char *esc = escape_sql_string(get_label_string(np->labels->items[li]));
                        dbuf_appendf(&dt, " AND EXISTS (SELECT 1 FROM %s WHERE node_id = _n%d.id AND label = '%s')",
                                     get_graph_table(ctx, "node_labels"), j,
                                     esc ? esc : get_label_string(np->labels->items[li]));
                        free(esc);
                    }
                }
                dbuf_append(&dt, ")");
                /* Splice the bound-rel id columns into the SELECT list. */
                {
                    const char *raw = dbuf_get(&dt);
                    const char *mark = strstr(raw, "__EXTRA_SEL__");
                    dynamic_buffer spliced; dbuf_init(&spliced);
                    if (mark) {
                        dbuf_appendf(&spliced, "%.*s", (int)(mark - raw), raw);
                        dbuf_append(&spliced, dbuf_get(&dt_extra_sel) ? dbuf_get(&dt_extra_sel) : "");
                        dbuf_append(&spliced, mark + strlen("__EXTRA_SEL__"));
                    } else {
                        dbuf_append(&spliced, raw);
                    }
                    dbuf_free(&dt);
                    dt = spliced;
                }

                /* ON: tie the derived table to every bound position. */
                dynamic_buffer on; dbuf_init(&on);
                bool first_on = true;
                if (!dbuf_is_empty(&bound_rel_on)) {
                    /* `<dt>._ceN_id = <bound id>` for each pinned edge. */
                    const char *b = dbuf_get(&bound_rel_on);
                    dynamic_buffer pref; dbuf_init(&pref);
                    for (const char *q = b; *q; ) {
                        if (strncmp(q, "_ce", 3) == 0) { dbuf_appendf(&pref, "%s.", dt_alias); }
                        dbuf_appendf(&pref, "%c", *q);
                        q++;
                    }
                    dbuf_append(&on, dbuf_get(&pref));
                    dbuf_free(&pref);
                    first_on = false;
                }
                for (int j = 0; j < n_count; j++) {
                    ast_node *el = path->elements->items[j];
                    if (el->type != AST_NODE_NODE_PATTERN || !is_bound_pos[j]) continue;
                    cypher_node_pattern *np = (cypher_node_pattern *)el;
                    char ref[256];
                    snprintf(ref, sizeof(ref), "%s", get_node_id_ref(ctx, node_alias[j], np->variable));
                    if (!first_on) dbuf_append(&on, " AND ");
                    first_on = false;
                    dbuf_appendf(&on, "%s.p%d = %s", dt_alias, j, ref);
                }
                if (first_on) dbuf_append(&on, "1=1");
                sql_join(ctx->unified_builder, SQL_JOIN_LEFT, dbuf_get(&dt), dt_alias, dbuf_get(&on));
                /* Each named, new relationship hangs off its edge id. */
                {
                    int rj = 0;
                    for (int j = 0; j < path->elements->count; j++) {
                        ast_node *el = path->elements->items[j];
                        if (el->type != AST_NODE_REL_PATTERN) continue;
                        cypher_rel_pattern *r = (cypher_rel_pattern *)el;
                        if (r->varlen) {
                            /* The walk variable is the walk's row: join the
                             * CTE again on its ends and its relationships. */
                            char *wa = r->variable && rj < 16 ? get_next_default_alias(ctx) : NULL;
                            if (wa) {
                                char on_w[400];
                                snprintf(on_w, sizeof(on_w),
                                         "%s.start_id = %s.p%d AND %s.end_id = %s.p%d AND %s.visited = %s._ce%d_vis",
                                         wa, dt_alias, j - 1, wa, dt_alias, j + 1, wa, dt_alias, rj);
                                sql_join(ctx->unified_builder, SQL_JOIN_LEFT, dt_walk_cte[rj], wa, on_w);
                                transform_var_register_edge(ctx->var_ctx, r->variable, wa, r->type);
                                transform_var_set_cte(ctx->var_ctx, r->variable, dt_walk_cte[rj]);
                                free(wa);
                            }
                            rj++;
                            continue;
                        }
                        if (r->variable && !transform_var_alias_is_id(ctx->var_ctx, r->variable) &&
                            strncmp(r->variable, "_gql_default_alias_", 19) != 0) {
                            char *ea = get_next_default_alias(ctx);
                            if (ea) {
                                char on_e[160];
                                snprintf(on_e, sizeof(on_e), "%s.id = %s._ce%d_id", ea, dt_alias, rj);
                                sql_join(ctx->unified_builder, SQL_JOIN_LEFT,
                                         get_graph_table(ctx, "edges"), ea, on_e);
                                transform_var_register_edge(ctx->var_ctx, r->variable, ea, r->type);
                                /* An OPTIONAL WHERE on it filters the derived
                                 * table (all-or-none), as for the nodes. */
                                char col[24];
                                snprintf(col, sizeof(col), "_ce%d_id", rj);
                                cypher_transform_record_defer_pair(ctx, dt_alias, ea, col);
                                free(ea);
                            }
                        }
                        rj++;
                    }
                }
                dbuf_free(&on);
                dbuf_free(&dt);
                dbuf_free(&bound_rel_on);
                dbuf_free(&dt_extra_sel);

                /* Each unbound node hangs off its id column. Record the defer
                 * pair, so the OPTIONAL WHERE is rewritten into the derived
                 * table's ON (all-or-none). */
                for (int j = 0; j < n_count; j++) {
                    ast_node *el = path->elements->items[j];
                    if (el->type != AST_NODE_NODE_PATTERN) continue;
                    if (is_bound_pos[j]) { combined_node_skip[j] = true; continue; }
                    char on_cond[256], col[16];
                    snprintf(on_cond, sizeof(on_cond), "%s.id = %s.p%d", node_alias[j], dt_alias, j);
                    snprintf(col, sizeof(col), "p%d", j);
                    sql_join(ctx->unified_builder, SQL_JOIN_LEFT, get_graph_table(ctx, "nodes"),
                             node_alias[j], on_cond);
                    cypher_transform_record_defer_pair(ctx, dt_alias, node_alias[j], col);
                    combined_node_skip[j] = true;
                }
                free(dt_alias);
                goto skip_combined_exists;
            }
        }

        if (path_has_user_rel_var || path_has_varlen) {
            /* The EXISTS form cannot bind a named relationship: emit the
             * relationships one by one (GQLITE-T-0463). It has no walk
             * either. */
            free(combined_node_skip);
            combined_node_skip = NULL;
            path_combined_exists = false;
            goto skip_combined_exists;
        }
        /* Build combined EXISTS body:
         *   SELECT 1 FROM edges e_0, edges e_1, ...
         *   WHERE e_k.src/tgt = node_aliases AND pairwise e_i.id <> e_j.id.
         * Direction handled per rel (left/right arrow flags). */
        dynamic_buffer ec; dbuf_init(&ec);
        dbuf_append(&ec, "EXISTS (SELECT 1 FROM ");
        int rel_idx = 0;
        for (int j = 0; j < path->elements->count; j++) {
            ast_node *el = path->elements->items[j];
            if (el->type != AST_NODE_REL_PATTERN) continue;
            if (rel_idx > 0) dbuf_append(&ec, ", ");
            dbuf_appendf(&ec, "edges _ce%d", rel_idx);
            rel_idx++;
        }
        int total_rels = rel_idx;
        dbuf_append(&ec, " WHERE ");
        rel_idx = 0;
        bool first_cond = true;
        for (int j = 0; j < path->elements->count; j++) {
            ast_node *el = path->elements->items[j];
            if (el->type != AST_NODE_REL_PATTERN) continue;
            cypher_rel_pattern *r = (cypher_rel_pattern *)el;
            const char *src_a = node_alias[j - 1];
            const char *tgt_a = node_alias[j + 1];
            if (!src_a || !tgt_a) {
                dbuf_free(&ec);
                /* Degrade: fall back to per-rel emission. The loop below
                 * reads both buffers: keep defer_to_rel, drop the skips. */
                free(combined_node_skip);
                combined_node_skip = NULL;
                path_combined_exists = false;
                goto skip_combined_exists;
            }
            /* get_node_id_ref returns a static buffer. Copy each result into
             * a local before the next call. Otherwise both src_id and tgt_id
             * alias the same memory. */
            /* Pass the variable: a node carried through WITH is its own id
             * (`_with_0.a`, not `_with_0.a.id`, GQLITE-T-0436). */
            char src_id[256], tgt_id[256];
            snprintf(src_id, sizeof(src_id), "%s",
                     get_node_id_ref(ctx, src_a,
                                     ((cypher_node_pattern *)path->elements->items[j - 1])->variable));
            snprintf(tgt_id, sizeof(tgt_id), "%s",
                     get_node_id_ref(ctx, tgt_a,
                                     ((cypher_node_pattern *)path->elements->items[j + 1])->variable));
            if (!first_cond) dbuf_append(&ec, " AND ");
            first_cond = false;
            if (r->left_arrow && !r->right_arrow) {
                /* <-[…]- reversed */
                dbuf_appendf(&ec,
                    "(_ce%d.source_id = %s AND _ce%d.target_id = %s)",
                    rel_idx, tgt_id, rel_idx, src_id);
            } else if (!r->left_arrow && !r->right_arrow) {
                /* Undirected */
                dbuf_appendf(&ec,
                    "((_ce%d.source_id = %s AND _ce%d.target_id = %s) "
                    "OR (_ce%d.source_id = %s AND _ce%d.target_id = %s))",
                    rel_idx, src_id, rel_idx, tgt_id,
                    rel_idx, tgt_id, rel_idx, src_id);
            } else {
                dbuf_appendf(&ec,
                    "(_ce%d.source_id = %s AND _ce%d.target_id = %s)",
                    rel_idx, src_id, rel_idx, tgt_id);
            }
            if (r->type) {
                char *esc = escape_sql_string(r->type);
                dbuf_appendf(&ec, " AND _ce%d.type = '%s'", rel_idx, esc ? esc : r->type);
                free(esc);
            }
            rel_idx++;
        }
        /* Pairwise edge-uniqueness. */
        for (int a = 0; a < total_rels; a++) {
            for (int b = a + 1; b < total_rels; b++) {
                dbuf_appendf(&ec, " AND _ce%d.id <> _ce%d.id", a, b);
            }
        }
        dbuf_append(&ec, ")");

        /* Emit the LEFT JOIN for each unbound intermediate node.
         * Bound endpoints (a, c) are already in scope from prior
         * MATCH/clause. New intermediate nodes get a LEFT JOIN
         * nodes AS X ON <combined EXISTS>. */
        for (int j = 0; j < path->elements->count; j++) {
            ast_node *el = path->elements->items[j];
            if (el->type != AST_NODE_NODE_PATTERN) continue;
            cypher_node_pattern *np = (cypher_node_pattern *)el;
            const char *al = node_alias[j];
            if (optional_path_node_is_bound(ctx, np, al)) {
                combined_node_skip[j] = true;  /* Already in scope, skip path-loop emission. */
                continue;
            }
            /* Unbound intermediate: emit LEFT JOIN nodes AS al ON <ec>. */
            sql_join(ctx->unified_builder, SQL_JOIN_LEFT,
                     get_graph_table(ctx, "nodes"), al, dbuf_get(&ec));
            combined_node_skip[j] = true;
        }
        dbuf_free(&ec);
    }
skip_combined_exists:

    for (int i = 0; i < path->elements->count; i++) {
        /* T-0330: skip path-element emission for nodes already
         * handled by the combined-EXISTS LEFT JOIN, and rel
         * patterns (which are subsumed by the combined EXISTS). */
        if (combined_node_skip) {
            ast_node *el = path->elements->items[i];
            if (el->type == AST_NODE_REL_PATTERN) continue;
            if (el->type == AST_NODE_NODE_PATTERN && combined_node_skip[i]) continue;
        }
        if (defer_to_rel && defer_to_rel[i]) {
            /* T-0320: this node will be emitted by the rel handler
             * via the edge JOIN. Still need to register the variable
             * so downstream lookups resolve to the alias the rel
             * handler will use. */
            ast_node *el = path->elements->items[i];
            if (el->type == AST_NODE_NODE_PATTERN) {
                cypher_node_pattern *n = (cypher_node_pattern *)el;
                if (n->variable) {
                    transform_var *v = transform_var_lookup(ctx->var_ctx, n->variable);
                    if (!v) {
                        char *gen_alias = get_next_default_alias(ctx);
                        if (gen_alias) {
                            const char *label = has_labels(n) ? get_label_string(n->labels->items[0]) : NULL;
                            transform_var_register_node(ctx->var_ctx, n->variable, gen_alias, label);
                            free(gen_alias);
                        }
                    }
                }
            }
            continue;
        }
        ast_node *element = path->elements->items[i];
        
        if (element->type == AST_NODE_NODE_PATTERN) {
            cypher_node_pattern *node = (cypher_node_pattern*)element;
            
            /* Use unified variable system */
            const char *alias;
            bool need_from_clause = false;

            if (node->variable) {
                transform_var *var = transform_var_lookup(ctx->var_ctx, node->variable);
                if (var && (var->kind == VAR_KIND_EDGE || var->kind == VAR_KIND_PATH)) {
                    ctx->has_error = true;
                    char msg[256];
                    snprintf(msg, sizeof(msg),
                             "SyntaxError: VariableTypeConflict: Variable `%s` is already bound as a %s and cannot be used as a node",
                             node->variable,
                             var->kind == VAR_KIND_EDGE ? "relationship" : "path");
                    ctx->error_message = strdup(msg);
                    return -1;
                }
                if (var && var->is_scalar_value) {
                    ctx->has_error = true;
                    char msg[256];
                    snprintf(msg, sizeof(msg),
                             "SyntaxError: VariableTypeConflict: Variable `%s` is already bound to a scalar value and cannot be used as a node",
                             node->variable);
                    ctx->error_message = strdup(msg);
                    return -1;
                }
                if (var) {
                    /* Variable exists: check if it is from WITH (projected or
                     * alias_is_id) */
                    bool is_from_with = (var->kind == VAR_KIND_PROJECTED) ||
                                       transform_var_alias_is_id(ctx->var_ctx, node->variable);
                    if (is_from_with) {
                        /* Variable from WITH: use the CTE and do not add the nodes
                         * table */
                        alias = transform_var_get_alias(ctx->var_ctx, node->variable);
                        if (!alias) {
                            ctx->has_error = true;
                            ctx->error_message = strdup("Failed to get alias for projected variable");
                            return -1;
                        }
                        /* Extract the CTE name from source_expr ("_with_0.p" gives
                         * "_with_0"). The alias may be a function-wrapped id
                         * reference, such as "json_extract(_unwind_0.value,
                         * '$.id')" for a node unwound from collect(). In that case
                         * the CTE token is the identifier that ends at the first
                         * '.'. Scan back from the dot to the start of that token. */
                        char cte_name[64];
                        const char *dot = strchr(alias, '.');
                        if (dot) {
                            const char *start = dot;
                            while (start > alias &&
                                   (isalnum((unsigned char)start[-1]) || start[-1] == '_')) {
                                start--;
                            }
                            size_t len = dot - start;
                            if (len >= sizeof(cte_name)) len = sizeof(cte_name) - 1;
                            strncpy(cte_name, start, len);
                            cte_name[len] = '\0';
                        } else {
                            strncpy(cte_name, alias, sizeof(cte_name) - 1);
                            cte_name[sizeof(cte_name) - 1] = '\0';
                        }
                        /* Add CTE to FROM clause if not already there */
                        bool cte_in_from = !dbuf_is_empty(&ctx->unified_builder->from) &&
                                           strstr(dbuf_get(&ctx->unified_builder->from), cte_name) != NULL;
                        bool cte_in_joins = !dbuf_is_empty(&ctx->unified_builder->joins) &&
                                            strstr(dbuf_get(&ctx->unified_builder->joins), cte_name) != NULL;
                        /* GQLITE-T-0139: an outer alias seeded into an
                         * EXISTS { } body is a correlated reference, not a
                         * source to scan. */
                        bool is_outer_ref = false;
                        for (int oi = 0; oi < ctx->correlated_outer_count; oi++) {
                            if (ctx->correlated_outer_aliases[oi] &&
                                strcmp(ctx->correlated_outer_aliases[oi], cte_name) == 0) {
                                is_outer_ref = true;
                                break;
                            }
                        }
                        if (!cte_in_from && !cte_in_joins && !is_outer_ref) {
                            /* Add as CROSS JOIN if FROM already exists, otherwise as FROM */
                            if (!dbuf_is_empty(&ctx->unified_builder->from)) {
                                sql_join(ctx->unified_builder, SQL_JOIN_CROSS, cte_name, NULL, NULL);
                            } else {
                                sql_from(ctx->unified_builder, cte_name, NULL);
                            }
                        }
                            need_from_clause = false; /* Do not add nodes table */

                        /* T-0307: a WITH-bound variable can be re-bound with
                         * additional label predicates (for example
                         * `WITH a1 MATCH (a1:X)`). The label check must still
                         * be enforced. Previously the entire node attach was
                         * skipped, which silently dropped the predicate. Emit
                         * each label as an EXISTS WHERE condition against
                         * node_labels. */
                        /* The variable holds the node's id (`WITH a`) or the
                         * node as a value (`WITH {k: a} AS m WITH m.k AS a`,
                         * `UNWIND [a] AS a`). The label check compared the
                         * value with node_id. `MATCH (a:L)` thus had no rows
                         * for a node that came out of a list or a map
                         * (GQLITE-T-0540). */
                        char *label_id = sqlite3_mprintf(
                            "(CASE WHEN typeof(%s) = 'text' AND json_valid(%s) "
                            "THEN json_extract(%s, '$.id') ELSE %s END)",
                            alias, alias, alias, alias);
                        const char *lid = label_id ? label_id : alias;
                        { char *alt = label_alternatives_cond(ctx, node, lid);
                          if (alt) { sql_where(ctx->unified_builder, alt + 5 /* skip " AND " */); free(alt); } }
                        if (has_labels(node)) {
                            const char *graph_prefix = ctx->current_graph ? ctx->current_graph : "";
                            for (int li = 0; li < node->labels->count; li++) {
                                const char *label = get_label_string(node->labels->items[li]);
                                if (!label) continue;
                                char *esc_label = escape_sql_string(label);
                                char *where_buf = sqlite3_mprintf(
                                    "EXISTS (SELECT 1 FROM %snode_labels WHERE node_id = %s AND label = '%s')",
                                    graph_prefix, lid,
                                    esc_label ? esc_label : label);
                                free(esc_label);
                                if (where_buf) sql_where(ctx->unified_builder, where_buf);
                                sqlite3_free(where_buf);
                            }
                        }
                        sqlite3_free(label_id);
                    } else {
                        /* Regular variable: reuse alias, check if we need FROM
                         * clause */
                        alias = transform_var_get_alias(ctx->var_ctx, node->variable);
                        if (!alias) {
                            ctx->has_error = true;
                            ctx->error_message = strdup("Failed to get alias for existing variable");
                            return -1;
                        }
                        /* Check if this alias is already in the unified builder */
                        bool alias_in_builder_from = !dbuf_is_empty(&ctx->unified_builder->from) &&
                                                     strstr(dbuf_get(&ctx->unified_builder->from), alias) != NULL;
                        bool alias_in_builder_joins = !dbuf_is_empty(&ctx->unified_builder->joins) &&
                                                      strstr(dbuf_get(&ctx->unified_builder->joins), alias) != NULL;
                        if (!alias_in_builder_from && !alias_in_builder_joins) {
                            need_from_clause = true;
                        }
                    }
                } else {
                    /* New variable: register it */
                    char *gen_alias = get_next_default_alias(ctx);
                    if (!gen_alias) {
                        ctx->has_error = true;
                        ctx->error_message = strdup("Failed to allocate alias");
                        return -1;
                    }
                    const char *label = has_labels(node) ? get_label_string(node->labels->items[0]) : NULL;
                    if (transform_var_register_node(ctx->var_ctx, node->variable, gen_alias, label) < 0) {
                        free(gen_alias);
                        ctx->has_error = true;
                        ctx->error_message = strdup("Failed to add node variable in pattern");
                        return -1;
                    }
                    free(gen_alias);
                    alias = transform_var_get_alias(ctx->var_ctx, node->variable);
                    if (!alias) {
                        ctx->has_error = true;
                        ctx->error_message = strdup("Failed to get alias for node variable in pattern");
                        return -1;
                    }
                    need_from_clause = true;
                }
            } else {
                /* Anonymous node: use generated alias */
                static GQL_THREAD_LOCAL char temp_alias[32];
                snprintf(temp_alias, sizeof(temp_alias), "n_%d", ctx->anon_node_base + i);
                alias = temp_alias;
                need_from_clause = true;
            }
            
            /* Generate SQL for this node if needed */
            if (need_from_clause) {
                if (generate_node_match(ctx, node, alias, optional) < 0) {
                    return -1;
                }
            }
            
        } else if (element->type == AST_NODE_REL_PATTERN) {
            /* Handle relationship patterns, which need surrounding nodes */
            if (i == 0 || i + 1 >= path->elements->count) {
                ctx->has_error = true;
                ctx->error_message = strdup("Relationship pattern must be between nodes");
                return -1;
            }
            
            ast_node *prev_element = path->elements->items[i - 1];
            ast_node *next_element = path->elements->items[i + 1];
            
            if (prev_element->type != AST_NODE_NODE_PATTERN || next_element->type != AST_NODE_NODE_PATTERN) {
                ctx->has_error = true;
                ctx->error_message = strdup("Relationship must connect node patterns");
                return -1;
            }
            
            cypher_rel_pattern *rel = (cypher_rel_pattern*)element;
            cypher_node_pattern *source_node = (cypher_node_pattern*)prev_element;
            cypher_node_pattern *target_node = (cypher_node_pattern*)next_element;
            
            /* AGE pattern: Assign default name to anonymous relationships */
            if (!rel->variable) {
                char *default_name = get_next_default_alias(ctx);
                rel->variable = default_name;
                /* Note: This modifies the AST, ensuring consistent naming across passes */
            }
            
            /* Generate relationship match SQL.
             * T-0320: pass the defer flags so the rel handler knows
             * to emit deferred-source/target node LEFT JOINs after
             * the edge LEFT JOIN. */
            bool src_deferred = defer_to_rel ? defer_to_rel[path->elements->count + i] : false;
            bool tgt_deferred = defer_to_rel ? defer_to_rel[2 * path->elements->count + i] : false;
            if (generate_relationship_match_with_defer(ctx, rel, source_node, target_node, i, optional,
                                                       path->type, src_deferred, tgt_deferred) < 0) {
                free(defer_to_rel);
                return -1;
            }
        }
    }

    /* T-0327: enforce Cypher relationship uniqueness. Within a single MATCH
     * path, each physical edge can appear at most once across all rel
     * patterns. Collect the edge aliases used by this path and emit pairwise
     * `e_i.id <> e_j.id` constraints.
     * Without this, patterns like `(n)-->(k)<--(n)` over a 2-edge graph
     * reused the same edge in both rel slots and produced extra rows.
     * Undirected patterns like `(a)--(b)--(c)` over symmetric data gave
     * double-count rows. Match6 [10]/[11]/[12]/[13] family.
     *
     * Skip rels whose edge alias is not actually emitted as a table: a varlen
     * CTE, a bound-rel column-ref, or a T-0320 EXISTS collapse. In the last
     * case the edge is hidden inside an EXISTS subquery, so the alias would
     * not be present in the joins buffer. */
    {
        const char *edge_aliases[16];  /* Plenty for any sane path. */
        int n_edges = 0;
        const char *js = dbuf_get(&ctx->unified_builder->joins);
        for (int i = 0; i < path->elements->count && n_edges < 16; i++) {
            ast_node *el = path->elements->items[i];
            if (el->type != AST_NODE_REL_PATTERN) continue;
            cypher_rel_pattern *r = (cypher_rel_pattern *)el;
            if (r->varlen) continue;  /* Varlen has its own uniqueness via path_ids. */
            if (r->variable && transform_var_alias_is_id(ctx->var_ctx, r->variable)) continue;
            if (!r->variable) continue;
            const char *ea = transform_var_get_alias(ctx->var_ctx, r->variable);
            if (!ea) continue;
            /* Confirm the edge is actually emitted as a table in the joins
             * buffer (`edges AS <alias>` substring). If not, the edge is
             * implicit (for example inside an EXISTS subquery from the T-0320
             * collapse) and has no `id` column to reference. */
            char needle[80];
            snprintf(needle, sizeof(needle), "edges AS %s", ea);
            if (!js || !strstr(js, needle)) continue;
            edge_aliases[n_edges++] = ea;
        }
        for (int i = 0; i < n_edges; i++) {
            for (int j = i + 1; j < n_edges; j++) {
                char where_buf[320];
                if (optional)
                    /* An OPTIONAL path that did not match has null edges:
                     * keep its row (GQLITE-T-0463). */
                    snprintf(where_buf, sizeof(where_buf),
                             "(%s.id IS NULL OR %s.id IS NULL OR %s.id <> %s.id)",
                             edge_aliases[i], edge_aliases[j], edge_aliases[i], edge_aliases[j]);
                else
                    snprintf(where_buf, sizeof(where_buf), "%s.id <> %s.id",
                             edge_aliases[i], edge_aliases[j]);
                sql_where(ctx->unified_builder, where_buf);
            }
        }

        /* T-0339 follow-up: extend path-wide rel-uniqueness across varlen
         * segments. Each varlen's `visited` (the comma-separated edge ids it
         * traversed) must not include any non-varlen rel id used by the same
         * path. Without this, `MATCH …()-[r]-()-[*0..1]-(m)` would count
         * varlen paths that re-use the bound r (Match4 [7]: 84, not 32).
         * Cross-varlen disjointness is a further refinement. It is not yet
         * implemented (no current TCK scenario depends on it). */
        const char *varlen_aliases[16];
        int n_varlen = 0;
        if (js) {
            const char *p = js;
            while ((p = strstr(p, "_varlen_path_")) != NULL && n_varlen < 16) {
                const char *as = strstr(p, " AS ");
                if (!as) break;
                as += 4;
                const char *end = as;
                while (*end && (isalnum((unsigned char)*end) || *end == '_')) end++;
                if (end > as) {
                    /* dup the alias substring into a small static pool so
                     * its lifetime spans the WHERE emission. */
                    static GQL_THREAD_LOCAL char pool[16][80];
                    static GQL_THREAD_LOCAL int pool_idx = 0;
                    int slot = pool_idx++ % 16;
                    size_t alen = (size_t)(end - as);
                    if (alen >= sizeof(pool[slot])) alen = sizeof(pool[slot]) - 1;
                    memcpy(pool[slot], as, alen);
                    pool[slot][alen] = '\0';
                    varlen_aliases[n_varlen++] = pool[slot];
                }
                p = end;
            }
        }
        /* Emit as a WHERE constraint, ONLY when the current path is NOT
         * optional. For OPTIONAL MATCH, a WHERE constraint on the varlen
         * filters the preserved-anchor row when the varlen unexpectedly
         * matched something (Match7 [19]). A proper ON-level filter requires
         * deeper join-builder work and is deferred. */
        if (!optional) {
            for (int vi = 0; vi < n_varlen; vi++) {
                for (int ei = 0; ei < n_edges; ei++) {
                    char where_buf[320];
                    snprintf(where_buf, sizeof(where_buf),
                        "%s.visited NOT LIKE '%%,' || CAST(%s.id AS TEXT) || ',%%'",
                        varlen_aliases[vi], edge_aliases[ei]);
                    sql_where(ctx->unified_builder, where_buf);
                }
            }
            for (int vi = 0; vi < n_varlen; vi++) {
                for (int i = 0; i < path->elements->count; i++) {
                    ast_node *el = path->elements->items[i];
                    if (el->type != AST_NODE_REL_PATTERN) continue;
                    cypher_rel_pattern *r = (cypher_rel_pattern *)el;
                    if (r->varlen) continue;
                    if (!r->variable) continue;
                    if (!transform_var_alias_is_id(ctx->var_ctx, r->variable)) continue;
                    const char *colref = transform_var_get_alias(ctx->var_ctx, r->variable);
                    if (!colref) continue;
                    char where_buf[320];
                    snprintf(where_buf, sizeof(where_buf),
                        "%s.visited NOT LIKE '%%,' || CAST(%s AS TEXT) || ',%%'",
                        varlen_aliases[vi], colref);
                    sql_where(ctx->unified_builder, where_buf);
                }
            }
        }
    }

    free(defer_to_rel);
    free(combined_node_skip);
    return 0;
}

/* Generate SQL for matching a node pattern
 *
 * Optimized approach: Use explicit JOINs for labels and properties instead of
 * EXISTS subqueries. This allows SQLite's optimizer to choose efficient join order.
 *
 * For a node (a:Label {prop: value}), we generate:
 *   JOIN node_labels nl_a ON nl_a.node_id = a.id AND nl_a.label = 'Label'
 *   JOIN node_props_int npi_a ON npi_a.node_id = a.id
 *   JOIN property_keys pk_a ON pk_a.id = npi_a.key_id AND pk_a.key = 'prop'
 *   WHERE npi_a.value = value
 */
static int generate_node_match(cypher_transform_context *ctx, cypher_node_pattern *node, const char *alias, bool optional)
{
    const char *first_label = has_labels(node) ? get_label_string(node->labels->items[0]) : NULL;
    CYPHER_DEBUG("Generating %s match for node %s (labels: %s, count: %d)",
                 optional ? "OPTIONAL" : "regular",
                 node->variable ? node->variable : "<anonymous>",
                 first_label ? first_label : "<no label>",
                 node->labels ? node->labels->count : 0);

    /* An earlier generate_relationship_match call may have added this alias
     * to FROM/joins already (OPTIONAL MATCH joins the target node through the
     * edge). In that case, skip re-adding it to avoid duplicate-alias SQL
     * errors.
     *
     * T-0261: also catch the case where the alias is at the END of the joins
     * buffer (no trailing space/newline). The varlen rel handler emits
     * `CROSS JOIN nodes AS n_3` via sql_join, which does not add a trailing
     * separator. The path loop then runs generate_node_match for the same
     * anon node, and previously emitted a duplicate join. Match4 [6] / Match5
     * [19]/[21]/[23]/[28]/[29] family. */
    {
        const char *from_str = dbuf_get(&ctx->unified_builder->from);
        const char *joins_str = dbuf_get(&ctx->unified_builder->joins);
        char needle[80];
        snprintf(needle, sizeof(needle), " AS %s ", alias);
        char needle_end[80];
        snprintf(needle_end, sizeof(needle_end), " AS %s\n", alias);
        size_t alias_len = strlen(alias);
        char suffix[80];
        snprintf(suffix, sizeof(suffix), " AS %s", alias);
        size_t suffix_len = strlen(suffix);
        bool found = false;
        if (from_str) {
            if (strstr(from_str, needle) || strstr(from_str, needle_end)) found = true;
            size_t flen = strlen(from_str);
            if (!found && flen >= suffix_len &&
                strcmp(from_str + flen - suffix_len, suffix) == 0) found = true;
        }
        if (!found && joins_str) {
            if (strstr(joins_str, needle) || strstr(joins_str, needle_end)) found = true;
            size_t jlen = strlen(joins_str);
            if (!found && jlen >= suffix_len &&
                strcmp(joins_str + jlen - suffix_len, suffix) == 0) found = true;
        }
        (void)alias_len;
        if (found) {
            CYPHER_DEBUG("Skipping duplicate node match for %s", alias);
            return 0;
        }
    }

    /* Check if there is already a FROM clause using the unified builder */
    bool has_from = !dbuf_is_empty(&ctx->unified_builder->from);
    sql_join_type jtype = optional ? SQL_JOIN_LEFT : SQL_JOIN_INNER;

    /* Check if node has properties. If so, start from property table for better
     * selectivity */
    bool has_properties = (node->properties && node->properties->type == AST_NODE_MAP);
    cypher_map *prop_map = has_properties ? (cypher_map*)node->properties : NULL;
    bool has_prop_pairs = has_properties && prop_map->pairs && prop_map->pairs->count > 0;

    /* Buffer for building ON conditions */
    dynamic_buffer on_cond;
    char prop_alias[64], pk_alias[64], node_alias_buf[64];

    if (!has_from) {
        /* First table in query: use FROM. An OPTIONAL MATCH takes the
         * anchored LEFT JOIN below. For OPTIONAL MATCH (n {name: 'Charlie'}),
         * a start from the property table gave no row at all when nothing
         * matched, not one null row (GQLITE-T-0513). */
        if (has_prop_pairs && !optional) {
            /* Start with property table for better selectivity */
            cypher_map_pair *first_pair = (cypher_map_pair*)prop_map->pairs->items[0];
            if (first_pair->key && first_pair->value && first_pair->value->type == AST_NODE_LITERAL) {
                cypher_literal *lit = (cypher_literal*)first_pair->value;
                const char *prop_table = NULL;
                switch (lit->literal_type) {
                    case LITERAL_INTEGER: prop_table = "node_props_int"; break;
                    case LITERAL_STRING:  prop_table = "node_props_text"; break;
                    case LITERAL_DECIMAL: prop_table = "node_props_real"; break;
                    case LITERAL_BOOLEAN: prop_table = "node_props_bool"; break;
                    default: break;
                }
                if (prop_table) {
                    /* FROM property_table */
                    snprintf(prop_alias, sizeof(prop_alias), "_prop_%s", alias);
                    sql_from(ctx->unified_builder, get_graph_table(ctx, prop_table), prop_alias);

                    /* JOIN property_keys with key filter and value filter */
                    snprintf(pk_alias, sizeof(pk_alias), "_pk_%s", alias);
                    dbuf_init(&on_cond);
                    dbuf_appendf(&on_cond, "%s.id = %s.key_id AND %s.key = '%s'",
                                 pk_alias, prop_alias, pk_alias, sql_esc_tmp(first_pair->key));
                    switch (lit->literal_type) {
                        case LITERAL_INTEGER:
                            dbuf_appendf(&on_cond, " AND %s.value = %lld", prop_alias, (long long)lit->value.integer);
                            break;
                        case LITERAL_STRING:
                            dbuf_appendf(&on_cond, " AND %s.value = '%s'", prop_alias, sql_esc_tmp(lit->value.string));
                            break;
                        case LITERAL_DECIMAL:
                            { char _rb[96]; dbuf_appendf(&on_cond, " AND %s.value = %s", prop_alias, gql_sql_real(_rb, sizeof(_rb), lit->value.decimal)); }
                            break;
                        case LITERAL_BOOLEAN:
                            dbuf_appendf(&on_cond, " AND %s.value = %d", prop_alias, lit->value.boolean ? 1 : 0);
                            break;
                        default:
                            break;
                    }
                    sql_join(ctx->unified_builder, SQL_JOIN_INNER, get_graph_table(ctx, "property_keys"), pk_alias, dbuf_get(&on_cond));
                    dbuf_free(&on_cond);

                    /* JOIN nodes */
                    dbuf_init(&on_cond);
                    dbuf_appendf(&on_cond, "%s.id = %s.node_id", alias, prop_alias);
                    sql_join(ctx->unified_builder, SQL_JOIN_INNER, get_graph_table(ctx, "nodes"), alias, dbuf_get(&on_cond));
                    dbuf_free(&on_cond);

                    /* Mark first property as handled */
                    stash_consumed_anchor(ctx, alias, first_pair->key, lit);
                    mark_pair_consumed(ctx, first_pair);
                } else {
                    sql_from(ctx->unified_builder, get_graph_table(ctx, "nodes"), alias);
                }
            } else {
                if (optional) {
                    /* GQLITE-T-0218 follow-up: OPTIONAL MATCH on an empty graph
                     * must return one row with NULL bindings, not zero rows.
                     * Anchor the FROM on a synthetic 1-row table so the LEFT
                     * JOIN to nodes always produces at least one row. */
                    sql_from(ctx->unified_builder, "(SELECT 1)", "_gql_anchor");
                    sql_join(ctx->unified_builder, SQL_JOIN_LEFT,
                             get_graph_table(ctx, "nodes"), alias, "1=1");
                } else {
                    sql_from(ctx->unified_builder, get_graph_table(ctx, "nodes"), alias);
                }
            }
        } else {
            if (optional) {
                sql_from(ctx->unified_builder, "(SELECT 1)", "_gql_anchor");
                /* Inline the label check into the LEFT JOIN's ON condition,
                 * so the anchor row produces NULL bindings when no node
                 * matches the label. The post-JOIN label JOINs below are then
                 * skipped (they would inner-join away the anchor). */
                /* Literal inline properties go in the ON with the labels. A
                 * node that does not match then leaves the one null row
                 * (OPTIONAL MATCH (n {name: 'Charlie'}), GQLITE-T-0513). */
                dynamic_buffer on_buf;
                dbuf_init(&on_buf);
                if (has_labels(node)) {
                    for (int li = 0; li < node->labels->count; li++) {
                        const char *lbl = get_label_string(node->labels->items[li]);
                        if (!lbl) continue;
                        char *esc = escape_sql_string(lbl);
                        if (!dbuf_is_empty(&on_buf)) dbuf_append(&on_buf, " AND ");
                        dbuf_appendf(&on_buf,
                                     "EXISTS (SELECT 1 FROM node_labels nl WHERE nl.node_id = %s.id AND nl.label = '%s')",
                                     alias, esc ? esc : lbl);
                        free(esc);
                    }
                }
                for (int pi = 0; has_prop_pairs && pi < prop_map->pairs->count; pi++) {
                    cypher_map_pair *pair = (cypher_map_pair*)prop_map->pairs->items[pi];
                    if (!pair || !pair->key || !pair->value || pair->value->type != AST_NODE_LITERAL) continue;
                    cypher_literal *lit = (cypher_literal*)pair->value;
                    const char *ptab = NULL;
                    char val[96];
                    switch (lit->literal_type) {
                        case LITERAL_INTEGER: ptab = "node_props_int"; snprintf(val, sizeof(val), "%lld", (long long)lit->value.integer); break;
                        case LITERAL_DECIMAL: ptab = "node_props_real"; gql_sql_real(val, sizeof(val), lit->value.decimal); break;
                        case LITERAL_BOOLEAN: ptab = "node_props_bool"; snprintf(val, sizeof(val), "%d", lit->value.boolean ? 1 : 0); break;
                        case LITERAL_STRING:  ptab = "node_props_text"; break;
                        default: break;
                    }
                    if (!ptab) continue;
                    if (!dbuf_is_empty(&on_buf)) dbuf_append(&on_buf, " AND ");
                    dbuf_appendf(&on_buf,
                                 "EXISTS (SELECT 1 FROM %s t JOIN %s pk ON pk.id = t.key_id "
                                 "WHERE t.node_id = %s.id AND pk.key = '%s' AND t.value = ",
                                 get_graph_table(ctx, ptab), get_graph_table(ctx, "property_keys"),
                                 alias, sql_esc_tmp(pair->key));
                    if (lit->literal_type == LITERAL_STRING)
                        dbuf_appendf(&on_buf, "'%s')", sql_esc_tmp(lit->value.string ? lit->value.string : ""));
                    else
                        dbuf_appendf(&on_buf, "%s)", val);
                    mark_pair_consumed(ctx, pair);
                }
                sql_join(ctx->unified_builder, SQL_JOIN_LEFT, get_graph_table(ctx, "nodes"), alias,
                         dbuf_is_empty(&on_buf) ? "1=1" : dbuf_get(&on_buf));
                dbuf_free(&on_buf);
            } else {
                sql_from(ctx->unified_builder, get_graph_table(ctx, "nodes"), alias);
            }
        }
    } else {
        /* Subsequent tables: use JOIN */
        if (has_prop_pairs) {
            /* Join via property table for better selectivity */
            cypher_map_pair *first_pair = (cypher_map_pair*)prop_map->pairs->items[0];
            if (first_pair->key && first_pair->value && first_pair->value->type == AST_NODE_LITERAL) {
                cypher_literal *lit = (cypher_literal*)first_pair->value;
                const char *prop_table = NULL;
                switch (lit->literal_type) {
                    case LITERAL_INTEGER: prop_table = "node_props_int"; break;
                    case LITERAL_STRING:  prop_table = "node_props_text"; break;
                    case LITERAL_DECIMAL: prop_table = "node_props_real"; break;
                    case LITERAL_BOOLEAN: prop_table = "node_props_bool"; break;
                    default: break;
                }
                if (prop_table) {
                    /* JOIN property_table */
                    snprintf(prop_alias, sizeof(prop_alias), "_prop_%s", alias);
                    sql_join(ctx->unified_builder, jtype, get_graph_table(ctx, prop_table), prop_alias, "1=1");

                    /* JOIN property_keys with key filter and value filter */
                    snprintf(pk_alias, sizeof(pk_alias), "_pk_%s", alias);
                    dbuf_init(&on_cond);
                    dbuf_appendf(&on_cond, "%s.id = %s.key_id AND %s.key = '%s'",
                                 pk_alias, prop_alias, pk_alias, sql_esc_tmp(first_pair->key));
                    switch (lit->literal_type) {
                        case LITERAL_INTEGER:
                            dbuf_appendf(&on_cond, " AND %s.value = %lld", prop_alias, (long long)lit->value.integer);
                            break;
                        case LITERAL_STRING:
                            dbuf_appendf(&on_cond, " AND %s.value = '%s'", prop_alias, sql_esc_tmp(lit->value.string));
                            break;
                        case LITERAL_DECIMAL:
                            { char _rb[96]; dbuf_appendf(&on_cond, " AND %s.value = %s", prop_alias, gql_sql_real(_rb, sizeof(_rb), lit->value.decimal)); }
                            break;
                        case LITERAL_BOOLEAN:
                            dbuf_appendf(&on_cond, " AND %s.value = %d", prop_alias, lit->value.boolean ? 1 : 0);
                            break;
                        default:
                            break;
                    }
                    sql_join(ctx->unified_builder, SQL_JOIN_INNER, get_graph_table(ctx, "property_keys"), pk_alias, dbuf_get(&on_cond));
                    dbuf_free(&on_cond);

                    /* JOIN nodes */
                    dbuf_init(&on_cond);
                    dbuf_appendf(&on_cond, "%s.id = %s.node_id", alias, prop_alias);
                    sql_join(ctx->unified_builder, SQL_JOIN_INNER, get_graph_table(ctx, "nodes"), alias, dbuf_get(&on_cond));
                    dbuf_free(&on_cond);

                    stash_consumed_anchor(ctx, alias, first_pair->key, lit);

                    mark_pair_consumed(ctx, first_pair);
                } else {
                    sql_join(ctx->unified_builder, jtype, get_graph_table(ctx, "nodes"), alias, "1=1");
                }
            } else {
                sql_join(ctx->unified_builder, jtype, get_graph_table(ctx, "nodes"), alias, "1=1");
            }
        } else {
            if (optional) {
                sql_join(ctx->unified_builder, SQL_JOIN_LEFT, get_graph_table(ctx, "nodes"), alias, "1=1");
            } else {
                sql_join(ctx->unified_builder, SQL_JOIN_CROSS, get_graph_table(ctx, "nodes"), alias, NULL);
            }
        }
    }

    /* Add label JOINs if specified, one JOIN per label for multi-label support.
     * Skip when we already inlined the label check into the LEFT JOIN's ON
     * condition (OPTIONAL MATCH first-node-no-FROM-no-props path above). */
    if (has_labels(node) && !(optional && !has_from && !has_prop_pairs)) {
        /* Get proper node id reference (handles projected variables from WITH) */
        const char *node_id = get_node_id_ref(ctx, alias, node->variable);

        if (optional) {
            /* I-0047 P3: an OPTIONAL node's label constraint must be inlined
             * into the node's own LEFT JOIN ON (as a correlated EXISTS). It
             * must not be emitted as a separate INNER node_labels join. An
             * INNER join drops the preserved anchor row whenever the optional
             * pattern does not match (for example a second
             * `OPTIONAL MATCH (b:Missing)` after a null-seeded first
             * optional). The first-node-no-FROM path above already inlines.
             * This covers every other optional node. */
            for (int i = 0; i < node->labels->count; i++) {
                const char *label = get_label_string(node->labels->items[i]);
                if (!label) continue;
                char *esc_label = escape_sql_string(label);
                char cond[512];
                /* sql_join_append_on prepends " AND " itself. */
                snprintf(cond, sizeof(cond),
                    "EXISTS (SELECT 1 FROM %s WHERE node_id = %s AND label = '%s')",
                    get_graph_table(ctx, "node_labels"), node_id,
                    esc_label ? esc_label : label);
                free(esc_label);
                sql_join_append_on(ctx->unified_builder, cond);
            }
        } else {
            for (int i = 0; i < node->labels->count; i++) {
                const char *label = get_label_string(node->labels->items[i]);
                if (label) {
                    char nl_alias[64];
                    label_join_alias(nl_alias, sizeof(nl_alias), alias, i);
                    dbuf_init(&on_cond);
                    { char *esc_label = escape_sql_string(label);
                      dbuf_appendf(&on_cond, "%s.node_id = %s AND %s.label = '%s'",
                                   nl_alias, node_id, nl_alias, esc_label ? esc_label : label);
                      free(esc_label); }
                    sql_join(ctx->unified_builder, SQL_JOIN_INNER, get_graph_table(ctx, "node_labels"), nl_alias, dbuf_get(&on_cond));
                    dbuf_free(&on_cond);
                }
            }
        }
    }

    /* `(n:A|B)`: one of the labels (GQLITE-T-0125). For OPTIONAL MATCH the
     * condition joins the node's ON, so a miss keeps the row. */
    {
        char *alt = label_alternatives_cond(ctx, node, get_node_id_ref(ctx, alias, node->variable));
        if (alt) {
            if (optional) sql_join_append_on(ctx->unified_builder, alt + 5);
            else sql_where(ctx->unified_builder, alt + 5);
            free(alt);
        }
    }

    return 0;
}

/* Generate SQL for matching a relationship pattern.
 *
 * T-0320: src_deferred / tgt_deferred indicate that the path-element loop did
 * NOT emit the corresponding endpoint node. This occurs when the pattern is
 * OPTIONAL MATCH with one bound + one new endpoint. The path loop then defers
 * the new endpoint, to be emitted VIA the edge join here. When set, this
 * handler:
 *   1. Builds the edge JOIN's ON referencing ONLY the bound endpoint(s).
 *   2. After the edge JOIN, emits
 *      `LEFT JOIN nodes AS X ON X.id = edge.<src|tgt>_id`, so X correlates
 *      through the edge. This preserves OPTIONAL semantics (X is null when no
 *      edge matched).
 *
 * Both flags are zero on the non-OPTIONAL / non-deferred path. */
/* Perf review F2: build a `SELECT node_id ...` set of the nodes that match a
 * pattern node's inline property map (literals and parameters). The varlen CTE
 * can then anchor its base case at the bound start node, instead of seeding a
 * walk from every edge in the graph.
 * Multiple pairs are ANDed: the first drives the set, and the others and the
 * labels filter it. Returns true if at least one usable pair or label was
 * emitted into `out`. */
static bool literal_anchor_fragment(const char *key, cypher_literal *lit, dynamic_buffer *out)
{
    const char *tbl = NULL;
    char val_buf[256] = "";
    switch (lit->literal_type) {
        case LITERAL_STRING: tbl = "node_props_text";
            { char *esc = escape_sql_string(lit->value.string);
              snprintf(val_buf, sizeof(val_buf), "'%s'", esc ? esc : lit->value.string);
              free(esc); } break;
        case LITERAL_INTEGER: tbl = "node_props_int";
            snprintf(val_buf, sizeof(val_buf), "%lld", (long long)lit->value.integer); break;
        case LITERAL_DECIMAL: tbl = "node_props_real";
            gql_sql_real(val_buf, sizeof(val_buf), lit->value.decimal); break;
        case LITERAL_BOOLEAN: tbl = "node_props_bool";
            snprintf(val_buf, sizeof(val_buf), "%d", lit->value.boolean ? 1 : 0); break;
        default: break;
    }
    if (!tbl) return false;
    char *esc_key = escape_sql_string(key);
    dbuf_appendf(out,
        "SELECT t.node_id FROM %s t JOIN property_keys pk ON pk.id = t.key_id "
        "WHERE pk.key = '%s' AND t.value = %s",
        tbl, esc_key ? esc_key : key, val_buf);
    free(esc_key);
    return true;
}

/* The nodes whose property `key_sql` (escaped) can equal a parameter. For a
 * list or a map: each node with a value of that kind, and the filter on the
 * node compares the elements (GQLITE-T-0562). */
void param_equality_node_ids(const char *key_sql, const char *param, dynamic_buffer *out)
{
    static const char *const src[][2] = {
        {"text", "text"}, {"int", "num"}, {"real", "num"}, {"bool", "bool"}};
    for (int i = 0; i < 4; i++)
        dbuf_appendf(out,
            "%sSELECT t.node_id FROM node_props_%s t JOIN property_keys pk ON pk.id = t.key_id "
            "WHERE pk.key = '%s' AND t.value = :%s AND :%s__gqlt = '%s'",
            i > 0 ? " UNION ALL " : "", src[i][0], key_sql, param, param, src[i][1]);
    dbuf_appendf(out, " UNION ALL SELECT t.node_id FROM node_props_json t "
                      "JOIN property_keys pk ON pk.id = t.key_id "
                      "WHERE pk.key = '%s' AND :%s__gqlt IN ('json', 'text')", key_sql, param);
}

static void stash_anchor(cypher_transform_context *ctx, const char *alias, const char *ids_sql);

/* Remember the anchor fragment for a literal pair that generate_node_match
 * is about to consume (mark_pair_consumed), keyed by the node alias. */
static void stash_consumed_anchor(cypher_transform_context *ctx, const char *alias,
                                  const char *key, cypher_literal *lit)
{
    if (!ctx || !alias || !key || !lit) return;
    dynamic_buffer one;
    dbuf_init(&one);
    if (literal_anchor_fragment(key, lit, &one)) stash_anchor(ctx, alias, dbuf_get(&one));
    dbuf_free(&one);
}

static void stash_anchor(cypher_transform_context *ctx, const char *alias, const char *ids_sql)
{
    if (ctx->anchor_count == ctx->anchor_cap) {
        int cap = ctx->anchor_cap ? ctx->anchor_cap * 2 : 4;
        char **a = realloc(ctx->anchor_aliases, (size_t)cap * sizeof(char *));
        char **s = realloc(ctx->anchor_sqls, (size_t)cap * sizeof(char *));
        if (a) ctx->anchor_aliases = a;
        if (s) ctx->anchor_sqls = s;
        if (!a || !s) return;
        ctx->anchor_cap = cap;
    }
    ctx->anchor_aliases[ctx->anchor_count] = strdup(alias);
    ctx->anchor_sqls[ctx->anchor_count] = strdup(ids_sql);
    if (ctx->anchor_aliases[ctx->anchor_count] && ctx->anchor_sqls[ctx->anchor_count]) {
        ctx->anchor_count++;
    } else {
        free(ctx->anchor_aliases[ctx->anchor_count]);
        free(ctx->anchor_sqls[ctx->anchor_count]);
    }
}

/* Add one set of node ids to the anchor: the first drives it (alias `_a`),
 * each later one filters it. */
static void append_anchor_set(dynamic_buffer *out, int *emitted, const char *ids_sql)
{
    dbuf_appendf(out, *emitted == 0 ? "SELECT _a.node_id FROM (%s) _a WHERE 1"
                                    : " AND _a.node_id IN (%s)", ids_sql);
    (*emitted)++;
}

/* Each AND-ed condition of `w` that an index answers for the node variable
 * `var`: `var.k <op> <literal>` and `var.k = $p`. The set holds every node
 * that can pass the condition. The WHERE still checks it. Appends to the
 * anchor `out`, or with out == NULL remembers it for the later clauses. */
static void anchor_where_lookups(cypher_transform_context *ctx, const ast_node *w, const char *var,
                                 dynamic_buffer *out, int *emitted)
{
    if (!w || !var || w->type != AST_NODE_BINARY_OP) return;
    const cypher_binary_op *op = (const cypher_binary_op*)w;
    if (op->op_type == BINARY_OP_AND) {
        anchor_where_lookups(ctx, op->left, var, out, emitted);
        anchor_where_lookups(ctx, op->right, var, out, emitted);
        return;
    }
    dynamic_buffer one;
    dbuf_init(&one);
    bool found = index_comparison_node_ids(ctx, w, var, &one);
    if (!found && op->op_type == BINARY_OP_EQ && op->left && op->right && !ctx->current_graph) {
        const ast_node *l = op->left, *r = op->right;
        if (l->type == AST_NODE_PARAMETER) { const ast_node *t = l; l = r; r = t; }
        if (l->type == AST_NODE_PROPERTY && r->type == AST_NODE_PARAMETER) {
            const cypher_property *pr = (const cypher_property*)l;
            const char *param = ((const cypher_parameter*)r)->name;
            if (pr->expr && pr->expr->type == AST_NODE_IDENTIFIER && expr_reads_var(pr->expr, var) &&
                pr->property_name && param) {
                char *esc = escape_sql_string(pr->property_name);
                if (esc) {
                    param_equality_node_ids(esc, param, &one);
                    found = true;
                }
                free(esc);
            }
        }
    }
    if (found) {
        if (out) append_anchor_set(out, emitted, dbuf_get(&one));
        else stash_anchor(ctx, transform_var_get_alias(ctx->var_ctx, var), dbuf_get(&one));
    }
    dbuf_free(&one);
}

static bool build_anchor_ids_sql(cypher_transform_context *ctx, const char *alias,
                                 cypher_node_pattern *node, dynamic_buffer *out)
{
    /* The property lookups drive the set and each label is checked on the
     * nodes they give. An INTERSECT with the label's nodes read all of them
     * to start one walk (GQLITE-T-0559). */
    int emitted = 0;
    dynamic_buffer labels;
    dbuf_init(&labels);

    /* A node carried by a WITH: its alias is a column of the WITH's table,
     * `_with_<n>.<col>`. The walk starts at the ids in that column. */
    int with_no = 0, dot = 0;
    if (ctx && alias && node && node->variable && transform_var_alias_is_id(ctx->var_ctx, node->variable) &&
        sscanf(alias, "_with_%d%n", &with_no, &dot) == 1 && dot > 0 && alias[dot] == '.') {
        dynamic_buffer ids;
        dbuf_init(&ids);
        dbuf_appendf(&ids, "SELECT %s AS node_id FROM _with_%d", alias + dot + 1, with_no);
        append_anchor_set(out, &emitted, dbuf_get(&ids));
        dbuf_free(&ids);
    }

    /* Pairs already consumed into the node's driving JOIN (see
     * stash_consumed_anchor). The pair loop below skips them. */
    if (ctx && alias) {
        for (int i = 0; i < ctx->anchor_count; i++) {
            if (strcmp(ctx->anchor_aliases[i], alias) != 0) continue;
            append_anchor_set(out, &emitted, ctx->anchor_sqls[i]);
        }
    }

    cypher_map *map = (node && node->properties && node->properties->type == AST_NODE_MAP)
                    ? (cypher_map*)node->properties : NULL;
    for (int k = 0; map && map->pairs && k < map->pairs->count; k++) {
        cypher_map_pair *pair = (cypher_map_pair*)map->pairs->items[k];
        if (!pair || !pair->key || !pair->value || pair_consumed(ctx, pair)) continue;

        dynamic_buffer one;
        dbuf_init(&one);
        char *esc_key = escape_sql_string(pair->key);
        const char *key_sql = esc_key ? esc_key : pair->key;

        if (pair->value->type == AST_NODE_LITERAL) {
            if (!literal_anchor_fragment(pair->key, (cypher_literal*)pair->value, &one)) {
                dbuf_free(&one); free(esc_key); continue;
            }
        } else if (pair->value->type == AST_NODE_PARAMETER) {
            cypher_parameter *param = (cypher_parameter*)pair->value;
            param_equality_node_ids(key_sql, param->name, &one);
        } else {
            dbuf_free(&one); free(esc_key); continue;
        }

        append_anchor_set(out, &emitted, dbuf_get(&one));
        dbuf_free(&one);
        free(esc_key);
    }

    if (ctx && node && node->variable && ctx->match_where &&
        transform_var_lookup_node(ctx->var_ctx, node->variable))
        anchor_where_lookups(ctx, ctx->match_where, node->variable, out, &emitted);

    /* The labels of the start node, written in this pattern or where the
     * variable was matched. The walk starts only at nodes that have them
     * (GQLITE-T-0558). The join on the start node checks them again. */
    if (ctx && node) {
        const char *one_label = NULL;
        if (!has_labels(node) && node->variable) {
            transform_var *v = transform_var_lookup(ctx->var_ctx, node->variable);
            if (v && v->kind == VAR_KIND_NODE && v->label && v->label[0]) one_label = v->label;
        }
        int n_labels = has_labels(node) ? node->labels->count : (one_label ? 1 : 0);
        for (int li = 0; li < n_labels; li++) {
            const char *label = has_labels(node) ? get_label_string(node->labels->items[li]) : one_label;
            if (!label) continue;
            char *esc = escape_sql_string(label);
            const char *tbl = get_graph_table(ctx, "node_labels");
            if (emitted == 0) {
                dbuf_appendf(out, "SELECT _a.node_id FROM %s _a WHERE _a.label = '%s'",
                             tbl, esc ? esc : label);
                emitted++;
            } else {
                dbuf_appendf(&labels, " AND EXISTS (SELECT 1 FROM %s _l WHERE _l.node_id = _a.node_id AND _l.label = '%s')",
                             tbl, esc ? esc : label);
            }
            free(esc);
        }
    }

    if (!dbuf_is_empty(&labels)) dbuf_append(out, dbuf_get(&labels));
    dbuf_free(&labels);
    return emitted > 0;
}

static int generate_relationship_match(cypher_transform_context *ctx, cypher_rel_pattern *rel,
                                     cypher_node_pattern *source_node, cypher_node_pattern *target_node,
                                     int rel_index, bool optional, path_type ptype,
                                     bool src_deferred, bool tgt_deferred)
{
    (void)src_deferred; (void)tgt_deferred;  /* TODO: wire into emission */
    CYPHER_DEBUG("Generating %s match for relationship %s between nodes (varlen=%s)",
                 optional ? "OPTIONAL" : "regular",
                 rel->type ? rel->type : "<no type>",
                 rel->varlen ? "yes" : "no");

    /* Get aliases using unified variable system */
    const char *source_alias, *target_alias, *edge_alias;

    /* Source node */
    if (source_node->variable) {
        transform_var *src_var = transform_var_lookup(ctx->var_ctx, source_node->variable);
        if (src_var && (src_var->kind == VAR_KIND_EDGE || src_var->kind == VAR_KIND_PATH)) {
            ctx->has_error = true;
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "SyntaxError: VariableTypeConflict: Variable `%s` is already bound as a %s and cannot be used as a node",
                     source_node->variable,
                     src_var->kind == VAR_KIND_EDGE ? "relationship" : "path");
            ctx->error_message = strdup(msg);
            return -1;
        }
        source_alias = transform_var_get_alias(ctx->var_ctx, source_node->variable);
        if (!source_alias) {
            /* Add missing variable */
            char *gen_alias = get_next_default_alias(ctx);
            if (!gen_alias) return -1;
            transform_var_register_node(ctx->var_ctx, source_node->variable, gen_alias, NULL);
            free(gen_alias);
            source_alias = transform_var_get_alias(ctx->var_ctx, source_node->variable);
        }
        if (!source_alias) return -1;
    } else {
        static GQL_THREAD_LOCAL char temp_source[32];
        snprintf(temp_source, sizeof(temp_source), "n_%d", ctx->anon_node_base + (rel_index - 1));
        source_alias = temp_source;
    }

    /* Target node */
    if (target_node->variable) {
        transform_var *tgt_var = transform_var_lookup(ctx->var_ctx, target_node->variable);
        if (tgt_var && (tgt_var->kind == VAR_KIND_EDGE || tgt_var->kind == VAR_KIND_PATH)) {
            ctx->has_error = true;
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "SyntaxError: VariableTypeConflict: Variable `%s` is already bound as a %s and cannot be used as a node",
                     target_node->variable,
                     tgt_var->kind == VAR_KIND_EDGE ? "relationship" : "path");
            ctx->error_message = strdup(msg);
            return -1;
        }
        target_alias = transform_var_get_alias(ctx->var_ctx, target_node->variable);
        if (!target_alias) {
            /* Add missing variable */
            char *gen_alias = get_next_default_alias(ctx);
            if (!gen_alias) return -1;
            const char *label = has_labels(target_node) ? get_label_string(target_node->labels->items[0]) : NULL;
            transform_var_register_node(ctx->var_ctx, target_node->variable, gen_alias, label);
            free(gen_alias);
            target_alias = transform_var_get_alias(ctx->var_ctx, target_node->variable);
        }
        if (!target_alias) return -1;
    } else {
        static GQL_THREAD_LOCAL char temp_target[32];
        snprintf(temp_target, sizeof(temp_target), "n_%d", ctx->anon_node_base + (rel_index + 1));
        target_alias = temp_target;
    }

    /* Edge */
    if (rel->variable) {
        transform_var *rel_var = transform_var_lookup(ctx->var_ctx, rel->variable);
        if (rel_var && (rel_var->kind == VAR_KIND_NODE || rel_var->kind == VAR_KIND_PATH)) {
            ctx->has_error = true;
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "SyntaxError: VariableTypeConflict: Variable `%s` is already bound as a %s and cannot be used as a relationship",
                     rel->variable,
                     rel_var->kind == VAR_KIND_NODE ? "node" : "path");
            ctx->error_message = strdup(msg);
            return -1;
        }
        /* `WITH true AS r MATCH ()-[r]-()` (Match2 [13]). A list may name the
         * relationships of a variable-length pattern (`[rs*]`). */
        if (rel_var && !rel->varlen && (rel_var->is_scalar_value || rel_var->kind == VAR_KIND_PROJECTED)) {
            ctx->has_error = true;
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "SyntaxError: VariableTypeConflict: Variable `%s` is already bound to a value and cannot be used as a relationship",
                     rel->variable);
            ctx->error_message = strdup(msg);
            return -1;
        }
        edge_alias = transform_var_get_alias(ctx->var_ctx, rel->variable);
        if (!edge_alias) {
            /* Add new edge variable */
            char *gen_alias = get_next_default_alias(ctx);
            if (!gen_alias) return -1;
            transform_var_register_edge(ctx->var_ctx, rel->variable, gen_alias, rel->type);
            free(gen_alias);
            edge_alias = transform_var_get_alias(ctx->var_ctx, rel->variable);
        }
        if (!edge_alias) return -1;
    } else {
        /* Anonymous relationship: generate name and register */
        char *default_name = get_next_default_alias(ctx);
        char *gen_alias = get_next_default_alias(ctx);
        if (!default_name || !gen_alias) {
            free(default_name);
            free(gen_alias);
            return -1;
        }
        transform_var_register_edge(ctx->var_ctx, default_name, gen_alias, rel->type);
        edge_alias = transform_var_get_alias(ctx->var_ctx, default_name);
        free(default_name);
        free(gen_alias);
        if (!edge_alias) return -1;
    }
    
    /* Handle variable-length relationships differently: use recursive CTE */
    if (rel->varlen) {
        CYPHER_DEBUG("Handling variable-length relationship");

        /* Generate a unique CTE name. The number was the position of the
         * relationship in its pattern. Two MATCH clauses with a
         * variable-length relationship at the same position thus made two
         * CTEs of one name. `MATCH (a)-[:R*]->(b) MATCH (a)-[:S*]->(c)` was
         * "duplicate WITH table name: _varlen_path_1" (GQLITE-T-0554). A name
         * that the query has already gets the next free number. */
        char cte_name[64];
        int vl_no = varlen_cte_free_name(ctx, rel_index, cte_name, sizeof(cte_name));

        /* T-0309: mark this rel variable as varlen-bound so the RETURN
         * projector emits a list-of-edges JSON array (and the result
         * builder skips single-edge re-fetch). */
        /* A relationship list bound by an earlier WITH (`[rs*]`, Match4 [8]).
         * Its alias is a column ref. The path must use exactly those
         * relationships, in order. It keeps its binding. */
        char bound_rels[256] = "";
        if (rel->variable && edge_alias && strchr(edge_alias, '.')) {
            snprintf(bound_rels, sizeof(bound_rels), "%s", edge_alias);
        } else if (rel->variable) {
            transform_var_set_cte(ctx->var_ctx, rel->variable, cte_name);
        }

        /* Generate the recursive CTE (added to unified builder). When the
         * pattern's start node carries an inline property map, pass the
         * matching-node-id set. The CTE base case is then anchored there
         * (perf review F2: from 1.5 s to sub-millisecond at 10K nodes). */
        dynamic_buffer anchor_ids;
        dbuf_init(&anchor_ids);
        bool have_anchor = build_anchor_ids_sql(ctx, source_alias, source_node, &anchor_ids);
        int cte_rc = generate_varlen_cte(ctx, rel, source_alias, target_alias, cte_name,
                                         have_anchor ? dbuf_get(&anchor_ids) : NULL);
        dbuf_free(&anchor_ids);
        if (cte_rc < 0) {
            ctx->has_error = true;
            ctx->error_message = strdup("Failed to generate variable-length CTE");
            return -1;
        }

        /* Get min/max hops for filtering. min_hops == -1 means unspecified
         * (default to 1). An explicit 0 must be preserved, so zero-hop
         * matches include the start node. */
        cypher_varlen_range *range = (cypher_varlen_range*)rel->varlen;
        int min_hops = range->min_hops >= 0 ? range->min_hops : 1;
        int max_hops = range->max_hops;  /* -1 means unbounded */
        /* Empty interval `*M..N` with M > N must return zero rows. */
        bool empty_interval = (max_hops >= 0 && min_hops > max_hops);

        /* T-0306 follow-on: when the rel/target variables came from a prior
         * WITH (alias_is_id), their "alias" is actually a column reference
         * like `_with_0.rs`. As a SQL table alias it produces
         * `CROSS JOIN _varlen_path_1 AS _with_0.rs`, which does not parse
         * (SQLite sees `.` as a column accessor). Generate fresh internal
         * aliases for the JOIN and constrain via WHERE using the column refs.
         */
        /* A bound variable (via WITH) has an alias that is a column ref like
         * `_with_0.rs`. It has either alias_is_id=true (node/edge id from
         * WITH) or kind=VAR_KIND_PROJECTED (scalar projection). In both
         * cases, the alias contains a dot and cannot be used as a SQL table
         * alias. The simplest reliable detection is the substring `.`. */
        bool edge_alias_is_colref = (edge_alias && strchr(edge_alias, '.') != NULL);
        bool target_alias_is_colref = (target_alias && strchr(target_alias, '.') != NULL);
        char fresh_cte_alias[64];
        char fresh_target_alias[64];
        if (edge_alias_is_colref) {
            snprintf(fresh_cte_alias, sizeof(fresh_cte_alias),
                     "_vp_inner_%d", vl_no);
            edge_alias = fresh_cte_alias;
        }
        if (target_alias_is_colref) {
            snprintf(fresh_target_alias, sizeof(fresh_target_alias),
                     "_vp_tgt_%d", vl_no);
        }

        /* Join the main query with the CTE result using unified builder.
         * T-0261: for OPTIONAL MATCH, use LEFT JOIN with a placeholder ON
         * `1=1`. This has two results. (1) The no-match outer row is
         * preserved. (2) Subsequent constraint emission can use
         * sql_join_append_on to attach to this JOIN's ON clause. CROSS JOIN
         * has no ON, so append_on previously produced malformed SQL like
         * `CROSS JOIN ... AS alias AND (...)`. */
        if (optional) {
            sql_join(ctx->unified_builder, SQL_JOIN_LEFT, cte_name, edge_alias, "1=1");
        } else {
            sql_join(ctx->unified_builder, SQL_JOIN_CROSS, cte_name, edge_alias, NULL);
        }

        /* T-0306 follow-on: skip the target-node JOIN entirely when the
         * target var is bound via WITH. Its column-ref IS the id. No fresh
         * `nodes AS _with_0.x` is needed, and it would be invalid SQL anyway.
         * The WHERE constraint downstream uses the column-ref directly. */
        if (target_alias_is_colref) {
            goto skip_target_node_join;
        }

        /* T-0320: the path loop can defer the target endpoint to this handler
         * (OPTIONAL+varlen with unbound target). The target-node LEFT JOIN is
         * then emitted AFTER the constraints below via
         * `LEFT JOIN nodes AS target ON target.id = cte.end_id`. Skip the
         * existing in-handler target-node JOIN to avoid a duplicate
         * `CROSS JOIN nodes AS target` (with no ON). */
        if (tgt_deferred) {
            goto skip_target_node_join;
        }

        /* T-0261: also skip when the target alias is already in FROM/joins
         * (for example previously bound by a sibling MATCH clause). The
         * varlen path otherwise emits a duplicate
         * `CROSS JOIN nodes AS <alias>` that SQLite rejects with
         * `ambiguous column name`. Match7 [13]/[20] family. */
        {
            const char *from_str = dbuf_get(&ctx->unified_builder->from);
            const char *joins_str = dbuf_get(&ctx->unified_builder->joins);
            char needle1[80], needle2[80], suffix[80];
            snprintf(needle1, sizeof(needle1), " AS %s ", target_alias);
            snprintf(needle2, sizeof(needle2), " AS %s\n", target_alias);
            snprintf(suffix, sizeof(suffix), " AS %s", target_alias);
            size_t slen = strlen(suffix);
            bool target_in_scope = false;
            if (from_str) {
                if (strstr(from_str, needle1) || strstr(from_str, needle2)) target_in_scope = true;
                size_t flen = strlen(from_str);
                if (!target_in_scope && flen >= slen &&
                    strcmp(from_str + flen - slen, suffix) == 0) target_in_scope = true;
            }
            if (!target_in_scope && joins_str) {
                if (strstr(joins_str, needle1) || strstr(joins_str, needle2)) target_in_scope = true;
                size_t jlen = strlen(joins_str);
                if (!target_in_scope && jlen >= slen &&
                    strcmp(joins_str + jlen - slen, suffix) == 0) target_in_scope = true;
            }
            if (target_in_scope) goto skip_target_node_join;
        }

        /* Add target node to FROM clause, needed for the CTE join */
        bool target_has_properties = (target_node->properties && target_node->properties->type == AST_NODE_MAP);
        cypher_map *target_prop_map = target_has_properties ? (cypher_map*)target_node->properties : NULL;
        bool target_has_prop_pairs = target_has_properties && target_prop_map->pairs && target_prop_map->pairs->count > 0;

        dynamic_buffer on_cond;
        char prop_alias[64], pk_alias[64];

        if (target_has_prop_pairs) {
            /* Target node has properties: it needs a join via property table */
            cypher_map_pair *first_pair = (cypher_map_pair*)target_prop_map->pairs->items[0];
            if (first_pair->key && first_pair->value && first_pair->value->type == AST_NODE_LITERAL) {
                cypher_literal *lit = (cypher_literal*)first_pair->value;
                const char *prop_table = NULL;
                switch (lit->literal_type) {
                    case LITERAL_INTEGER: prop_table = "node_props_int"; break;
                    case LITERAL_STRING:  prop_table = "node_props_text"; break;
                    case LITERAL_DECIMAL: prop_table = "node_props_real"; break;
                    case LITERAL_BOOLEAN: prop_table = "node_props_bool"; break;
                    default: break;
                }
                if (prop_table) {
                    /* CROSS JOIN property table */
                    snprintf(prop_alias, sizeof(prop_alias), "_prop_%s", target_alias);
                    sql_join(ctx->unified_builder, SQL_JOIN_CROSS, get_graph_table(ctx, prop_table), prop_alias, NULL);

                    /* JOIN property_keys with key and value filter */
                    snprintf(pk_alias, sizeof(pk_alias), "_pk_%s", target_alias);
                    dbuf_init(&on_cond);
                    dbuf_appendf(&on_cond, "%s.id = %s.key_id AND %s.key = '%s'",
                                 pk_alias, prop_alias, pk_alias, sql_esc_tmp(first_pair->key));
                    switch (lit->literal_type) {
                        case LITERAL_INTEGER:
                            dbuf_appendf(&on_cond, " AND %s.value = %lld", prop_alias, (long long)lit->value.integer);
                            break;
                        case LITERAL_STRING:
                            dbuf_appendf(&on_cond, " AND %s.value = '%s'", prop_alias, sql_esc_tmp(lit->value.string));
                            break;
                        case LITERAL_DECIMAL:
                            { char _rb[96]; dbuf_appendf(&on_cond, " AND %s.value = %s", prop_alias, gql_sql_real(_rb, sizeof(_rb), lit->value.decimal)); }
                            break;
                        case LITERAL_BOOLEAN:
                            dbuf_appendf(&on_cond, " AND %s.value = %d", prop_alias, lit->value.boolean ? 1 : 0);
                            break;
                        default:
                            break;
                    }
                    sql_join(ctx->unified_builder, SQL_JOIN_INNER, get_graph_table(ctx, "property_keys"), pk_alias, dbuf_get(&on_cond));
                    dbuf_free(&on_cond);

                    /* JOIN nodes */
                    dbuf_init(&on_cond);
                    dbuf_appendf(&on_cond, "%s.id = %s.node_id", target_alias, prop_alias);
                    sql_join(ctx->unified_builder, SQL_JOIN_INNER, get_graph_table(ctx, "nodes"), target_alias, dbuf_get(&on_cond));
                    dbuf_free(&on_cond);

                    stash_consumed_anchor(ctx, target_alias, first_pair->key, lit);

                    mark_pair_consumed(ctx, first_pair);
                } else {
                    sql_join(ctx->unified_builder, SQL_JOIN_CROSS, get_graph_table(ctx, "nodes"), target_alias, NULL);
                }
            } else {
                sql_join(ctx->unified_builder, SQL_JOIN_CROSS, get_graph_table(ctx, "nodes"), target_alias, NULL);
            }
        } else {
            sql_join(ctx->unified_builder, SQL_JOIN_CROSS, get_graph_table(ctx, "nodes"), target_alias, NULL);
        }

skip_target_node_join: ;  /* null statement: a label may not precede a
        * declaration in C17 and earlier. Apple clang rejects
        * `label: char x[..]` outright (the release macos build). */
        /* Add label constraints for target node if specified.
         *
         * I-0047 P3: for OPTIONAL + varlen with a DEFERRED target
         * (`OPTIONAL MATCH (a)-[:T*]->(c:Label)` where c is unbound), the
         * target is LEFT-joined later via `c.id = cte.end_id`. A separate
         * INNER node_labels join for the label here would have two faults.
         * (a) It references the not-yet-joined target alias. (b) It drops the
         * anchor row when the optional does not match. Instead, fold the
         * label into the deferred target's LEFT JOIN ON as a correlated
         * EXISTS (built below). */
        char deferred_tgt_label_cond[512] = "";
        /* The same label conditions on the end of the walk itself
         * (`<walk>.end_id`), for the ON of the walk's LEFT JOIN. With the
         * conditions on the end node's join alone, a walk that ends at a node
         * without the label kept its row, with a null end node.
         * `OPTIONAL MATCH (a)-[:T*1..2]->(c:L)` gave a null row next to its
         * matches (GQLITE-T-0555). */
        dynamic_buffer walk_end_cond;
        dbuf_init(&walk_end_cond);
        char walk_end_id[160];
        snprintf(walk_end_id, sizeof(walk_end_id), "%s.end_id", edge_alias);
        {
            const char *tid = get_node_id_ref(ctx, target_alias, target_node->variable);
            char *alt = label_alternatives_cond(ctx, target_node, tid);
            if (alt) {
                if (optional && tgt_deferred) {
                    strncat(deferred_tgt_label_cond, alt,
                            sizeof(deferred_tgt_label_cond) - strlen(deferred_tgt_label_cond) - 1);
                    char *alt2 = label_alternatives_cond(ctx, target_node, walk_end_id);
                    if (alt2) { dbuf_append(&walk_end_cond, alt2); free(alt2); }
                } else
                    sql_where(ctx->unified_builder, alt + 5);
                free(alt);
            }
        }
        if (has_labels(target_node)) {
            const char *target_id = get_node_id_ref(ctx, target_alias, target_node->variable);

            if (optional && tgt_deferred) {
                for (int i = 0; i < target_node->labels->count; i++) {
                    const char *label = get_label_string(target_node->labels->items[i]);
                    if (!label) continue;
                    char *esc_label = escape_sql_string(label);
                    char one[256];
                    snprintf(one, sizeof(one),
                        " AND EXISTS (SELECT 1 FROM %s WHERE node_id = %s AND label = '%s')",
                        get_graph_table(ctx, "node_labels"), target_id,
                        esc_label ? esc_label : label);
                    free(esc_label);
                    strncat(deferred_tgt_label_cond, one,
                            sizeof(deferred_tgt_label_cond) - strlen(deferred_tgt_label_cond) - 1);
                    char *esc2 = escape_sql_string(label);
                    dbuf_appendf(&walk_end_cond,
                        " AND EXISTS (SELECT 1 FROM %s WHERE node_id = %s AND label = '%s')",
                        get_graph_table(ctx, "node_labels"), walk_end_id, esc2 ? esc2 : label);
                    free(esc2);
                }
            } else {
                for (int i = 0; i < target_node->labels->count; i++) {
                    const char *label = get_label_string(target_node->labels->items[i]);
                    if (label) {
                        char nl_alias[64];
                        label_join_alias(nl_alias, sizeof(nl_alias), target_alias, i);
                        dbuf_init(&on_cond);
                        { char *esc_label = escape_sql_string(label);
                          dbuf_appendf(&on_cond, "%s.node_id = %s AND %s.label = '%s'",
                                       nl_alias, target_id, nl_alias, esc_label ? esc_label : label);
                          free(esc_label); }
                        sql_join(ctx->unified_builder, SQL_JOIN_INNER, get_graph_table(ctx, "node_labels"), nl_alias, dbuf_get(&on_cond));
                        dbuf_free(&on_cond);
                    }
                }
            }
        }

        CYPHER_DEBUG("Added varlen CTE join: %s for relationship between %s and %s",
                     cte_name, source_alias, target_alias);

        /* Add WHERE constraints for the CTE join using unified builder.
         * T-0320: when the target is deferred (OPTIONAL+varlen with unbound
         * target), the target alias is not yet in scope. Skip the end_id
         * constraint here, and emit a target-node LEFT JOIN tied via
         * CTE.end_id AFTER the CTE join (below). The same applies to
         * src_deferred for OPTIONAL+varlen with unbound source. */
        char src_id_ref[256], tgt_id_ref[256];
        snprintf(src_id_ref, sizeof(src_id_ref), "%s",
                 get_node_id_ref(ctx, source_alias, source_node->variable));
        snprintf(tgt_id_ref, sizeof(tgt_id_ref), "%s",
                 get_node_id_ref(ctx, target_alias, target_node->variable));

        dbuf_init(&on_cond);
        bool varlen_first_cond = true;
        if (!src_deferred) {
            dbuf_appendf(&on_cond, "%s.start_id = %s", edge_alias, src_id_ref);
            varlen_first_cond = false;
        }
        if (!tgt_deferred) {
            if (varlen_first_cond) {
                dbuf_appendf(&on_cond, "%s.end_id = %s", edge_alias, tgt_id_ref);
                varlen_first_cond = false;
            } else {
                dbuf_appendf(&on_cond, " AND %s.end_id = %s", edge_alias, tgt_id_ref);
            }
        }
        if (varlen_first_cond) {
            dbuf_append(&on_cond, "1=1");
        }

        /* Always honor min_hops. Zero-hop rows come from the CTE base case we
         * just added. Bound-1 paths are excluded if min > 1. */
        if (min_hops >= 0) {
            dbuf_appendf(&on_cond, " AND %s.depth >= %d", edge_alias, min_hops);
        }
        /* Honor max_hops (the CTE already caps recursion at the internal
         * `max_hops` ceiling, but the user-given max may be lower). */
        if (max_hops >= 0) {
            dbuf_appendf(&on_cond, " AND %s.depth <= %d", edge_alias, max_hops);
        }
        /* Empty interval (min > max): unconditionally false. */
        if (empty_interval) {
            dbuf_appendf(&on_cond, " AND 0");
        }
        if (bound_rels[0]) {
            dbuf_appendf(&on_cond,
                " AND %s.visited = (SELECT ',' || group_concat(COALESCE(json_extract(value, '$.id'), value), ',') || ',' "
                "FROM json_each(%s))", edge_alias, bound_rels);
        }
        if (optional && tgt_deferred && dbuf_len(&walk_end_cond) > 0)
            dbuf_append(&on_cond, dbuf_get(&walk_end_cond));
        dbuf_free(&walk_end_cond);
        /* The labels of a start node that this pattern brings in
         * (`OPTIONAL MATCH (x:L)<-[:T*]-(t)` with t bound) go on the start of
         * the walk. They were not applied at all (GQLITE-T-0555). */
        if (optional && src_deferred) {
            char walk_start_id[160];
            snprintf(walk_start_id, sizeof(walk_start_id), "%s.start_id", edge_alias);
            char *alt = label_alternatives_cond(ctx, source_node, walk_start_id);
            if (alt) { dbuf_append(&on_cond, alt); free(alt); }
            for (int i = 0; has_labels(source_node) && i < source_node->labels->count; i++) {
                const char *label = get_label_string(source_node->labels->items[i]);
                if (!label) continue;
                char *esc = escape_sql_string(label);
                dbuf_appendf(&on_cond,
                    " AND EXISTS (SELECT 1 FROM %s WHERE node_id = %s AND label = '%s')",
                    get_graph_table(ctx, "node_labels"), walk_start_id, esc ? esc : label);
                free(esc);
            }
        }

        /* Add shortest path filtering based on path type */
        if (ptype == PATH_TYPE_SHORTEST || ptype == PATH_TYPE_ALL_SHORTEST) {
            CYPHER_DEBUG("Adding shortest path filtering (type=%d)", ptype);
            dbuf_appendf(&on_cond, " AND %s.depth = (SELECT MIN(sp.depth) FROM %s sp WHERE sp.start_id = %s AND sp.end_id = %s)",
                         edge_alias, cte_name, src_id_ref, tgt_id_ref);
        }

        /* T-0261: for OPTIONAL, attach varlen constraints to the LEFT
         * JOIN's ON clause so unmatched outer rows are preserved.
         * Non-optional uses WHERE (post-CROSS-JOIN filter). */
        if (optional) {
            sql_join_append_on(ctx->unified_builder, dbuf_get(&on_cond));
        } else {
            sql_where(ctx->unified_builder, dbuf_get(&on_cond));
        }
        dbuf_free(&on_cond);

        /* T-0320: emit deferred endpoint-node LEFT JOINs tied via the CTE
         * row's start_id / end_id. This preserves OPTIONAL semantics: when no
         * path matches, the CTE row is NULL, so the endpoint node is NULL
         * too. */
        if (optional && src_deferred) {
            const char *fs0 = dbuf_get(&ctx->unified_builder->from);
            const char *js0 = dbuf_get(&ctx->unified_builder->joins);
            char needle[80], suffix[80];
            snprintf(needle, sizeof(needle), " AS %s ", source_alias);
            snprintf(suffix, sizeof(suffix), " AS %s", source_alias);
            size_t slen = strlen(suffix);
            bool already = false;
            if (fs0 && (strstr(fs0, needle) ||
                        (strlen(fs0) >= slen &&
                         strcmp(fs0 + strlen(fs0) - slen, suffix) == 0))) already = true;
            if (!already && js0 && (strstr(js0, needle) ||
                        (strlen(js0) >= slen &&
                         strcmp(js0 + strlen(js0) - slen, suffix) == 0))) already = true;
            if (!already) {
                /* a WHERE on this node filters the walk (GQLITE-T-0555) */
                cypher_transform_record_defer_pair(ctx, edge_alias, source_alias, "start_id");
                char src_cond[256];
                snprintf(src_cond, sizeof(src_cond),
                         "%s.id = %s.start_id", source_alias, edge_alias);
                sql_join(ctx->unified_builder, SQL_JOIN_LEFT,
                         get_graph_table(ctx, "nodes"), source_alias, src_cond);
            }
        }
        if (optional && tgt_deferred) {
            const char *fs0 = dbuf_get(&ctx->unified_builder->from);
            const char *js0 = dbuf_get(&ctx->unified_builder->joins);
            char needle[80], suffix[80];
            snprintf(needle, sizeof(needle), " AS %s ", target_alias);
            snprintf(suffix, sizeof(suffix), " AS %s", target_alias);
            size_t slen = strlen(suffix);
            bool already = false;
            if (fs0 && (strstr(fs0, needle) ||
                        (strlen(fs0) >= slen &&
                         strcmp(fs0 + strlen(fs0) - slen, suffix) == 0))) already = true;
            if (!already && js0 && (strstr(js0, needle) ||
                        (strlen(js0) >= slen &&
                         strcmp(js0 + strlen(js0) - slen, suffix) == 0))) already = true;
            if (!already) {
                /* A WHERE on the end node filters the walk, not only the end
                 * node's join. Before,
                 * `OPTIONAL MATCH (a)-[:T*]->(c) WHERE c.k = 1` gave a null
                 * row for each walk that ends elsewhere (GQLITE-T-0555). */
                cypher_transform_record_defer_pair(ctx, edge_alias, target_alias, "end_id");
                char tgt_cond[768];
                snprintf(tgt_cond, sizeof(tgt_cond),
                         "%s.id = %s.end_id%s", target_alias, edge_alias,
                         deferred_tgt_label_cond);
                sql_join(ctx->unified_builder, SQL_JOIN_LEFT,
                         get_graph_table(ctx, "nodes"), target_alias, tgt_cond);
            }
        }

        return 0; /* Skip the rest of the relationship handling */
    }
    /* Add edges table, with LEFT JOIN for optional relationships */
    else {
        /* Check if the rel variable is bound from a prior WITH. alias_is_id
         * means its "alias" is actually a column expression like _with_0.r,
         * not a table alias. When it is bound, we must NOT add a new edges
         * JOIN with that column as alias. Instead, constrain endpoints to
         * match the bound edge's source/target via subqueries. */
        bool rel_is_bound = rel->variable &&
                            transform_var_alias_is_id(ctx->var_ctx, rel->variable);

        if (rel_is_bound) {
            /* Bound relationship: the edge expression edge_alias is the id of
             * an already-selected edge. Skip the edges JOIN.
             * generate_node_match adds the node JOINs separately. Just emit
             * WHERE constraints that tie the endpoint node aliases to the
             * bound edge's source/target. */
            const char *graph = ctx->current_graph ? ctx->current_graph : "";
            char src_subq[256], tgt_subq[256];
            snprintf(src_subq, sizeof(src_subq),
                     "(SELECT source_id FROM %sedges WHERE id = %s)", graph, edge_alias);
            snprintf(tgt_subq, sizeof(tgt_subq),
                     "(SELECT target_id FROM %sedges WHERE id = %s)", graph, edge_alias);

            char src_id_ref[256], tgt_id_ref[256];
            snprintf(src_id_ref, sizeof(src_id_ref), "%s",
                     get_node_id_ref(ctx, source_alias, source_node->variable));
            snprintf(tgt_id_ref, sizeof(tgt_id_ref), "%s",
                     get_node_id_ref(ctx, target_alias, target_node->variable));

            char cond[1024];
            if (rel->left_arrow && !rel->right_arrow) {
                snprintf(cond, sizeof(cond), "%s = %s AND %s = %s",
                         src_id_ref, tgt_subq, tgt_id_ref, src_subq);
            } else if (!rel->left_arrow && !rel->right_arrow) {
                snprintf(cond, sizeof(cond),
                         "((%s = %s AND %s = %s) OR (%s = %s AND %s = %s))",
                         src_id_ref, src_subq, tgt_id_ref, tgt_subq,
                         src_id_ref, tgt_subq, tgt_id_ref, src_subq);
            } else {
                snprintf(cond, sizeof(cond), "%s = %s AND %s = %s",
                         src_id_ref, src_subq, tgt_id_ref, tgt_subq);
            }
            /* I-0047 P3: for OPTIONAL MATCH the bound-rel endpoint constraints
             * are part of the optional pattern. If they are emitted as WHERE,
             * they filter the preserved anchor row (Match7 [4], MatchWhere6
             * [5]: a bound rel reused in the reverse direction). Stash them to
             * flush onto the target node's LEFT JOIN ON after the path loop.
             * Guard: this only works when exactly *one* endpoint is fresh (the
             * other in outer scope from a prior clause). If both are fresh,
             * the first is CROSS-joined and over-produces (Match7 [5]). If
             * both are bound, there is no fresh LEFT JOIN to attach to. */
            bool src_in_scope = source_node->variable && (
                transform_var_is_bound(ctx->var_ctx, source_node->variable) ||
                transform_var_alias_is_id(ctx->var_ctx, source_node->variable));
            bool tgt_in_scope = target_node->variable && (
                transform_var_is_bound(ctx->var_ctx, target_node->variable) ||
                transform_var_alias_is_id(ctx->var_ctx, target_node->variable));
            bool exactly_one_fresh = (src_in_scope != tgt_in_scope);
            if (optional && src_in_scope && tgt_in_scope) {
                /* Every variable of the optional pattern is bound. It brings
                 * in nothing, so it keeps each row as it is, match or not.
                 * `MATCH (a)-[e]->(b) OPTIONAL MATCH (a)<-[e]-(b)` dropped
                 * the row (GQLITE-T-0552). */
            } else if (optional && exactly_one_fresh) {
                transform_ctx_append_pending_optional_on(ctx, cond);
            } else {
                sql_where(ctx->unified_builder, cond);
            }

            /* If the new pattern specifies a relationship type, enforce it
             * against the bound edge's type. `MATCH ()-[r:T]->() WITH r
             * MATCH ()-[r:Y]->()` should match zero rows because r was
             * bound as type T but the second MATCH requires type Y. */
            if (rel->type) {
                char type_cond[512];
                char *esc = escape_sql_string(rel->type);
                snprintf(type_cond, sizeof(type_cond),
                         "(SELECT type FROM %sedges WHERE id = %s) = '%s'",
                         graph, edge_alias, esc ? esc : rel->type);
                free(esc);
                sql_where(ctx->unified_builder, type_cond);
            } else if (rel->types && rel->types->count > 0) {
                dynamic_buffer tc; dbuf_init(&tc);
                dbuf_appendf(&tc, "(SELECT type FROM %sedges WHERE id = %s) IN (",
                             graph, edge_alias);
                for (int t = 0; t < rel->types->count; t++) {
                    if (t > 0) dbuf_append(&tc, ", ");
                    cypher_literal *type_lit = (cypher_literal*)rel->types->items[t];
                    char *esc = escape_sql_string(type_lit->value.string);
                    dbuf_appendf(&tc, "'%s'", esc ? esc : type_lit->value.string);
                    free(esc);
                }
                dbuf_append(&tc, ")");
                sql_where(ctx->unified_builder, dbuf_get(&tc));
                dbuf_free(&tc);
            }

            CYPHER_DEBUG("Generated bound-rel match: %s as %s connects %s to %s",
                         rel->variable, edge_alias, source_alias, target_alias);
            return 0;
        }

        if (optional) {
            /* For OPTIONAL MATCH, we LEFT JOIN edges first, then target through edge */
            /* This ensures we get NULLs for unmatched patterns, not cartesian products */

            /* `(p)<-[r:K]-(q)` is the edge from q to p: below, source is the
             * edge's source. A left arrow matched nothing, because the
             * columns came from the positions (GQLITE-T-0125). */
            if (rel->left_arrow && !rel->right_arrow) {
                cypher_node_pattern *tn = source_node; source_node = target_node; target_node = tn;
                const char *ta = source_alias; source_alias = target_alias; target_alias = ta;
                bool td = src_deferred; src_deferred = tgt_deferred; tgt_deferred = td;
            } else if (!rel->left_arrow && !rel->right_arrow && src_deferred && !tgt_deferred) {
                /* An undirected relationship written with its bound end on
                 * the right. Read it from that end, so both edge directions
                 * are tried (GQLITE-T-0462: it was read as `(d)-->(a)`). */
                cypher_node_pattern *tn = source_node; source_node = target_node; target_node = tn;
                const char *ta = source_alias; source_alias = target_alias; target_alias = ta;
                src_deferred = false; tgt_deferred = true;
            }

            /* An anonymous relationship takes the same edge join as a named
             * one: one row per matching edge. A `c.id IN (SELECT ...)`
             * shortcut gave one row per node pair, so parallel edges
             * collapsed (GQLITE-T-0465). */

            /* Get proper source id reference (handles projected variables from WITH) */
            const char *source_id = get_node_id_ref(ctx, source_alias, source_node->variable);

            /* Check if the target node is already added (was bound by a prior
             * MATCH). When it is, fold target_id = bound_target.id into the edge
             * JOIN's ON clause, so the OPTIONAL pattern actually constrains on
             * the bound endpoint. Without this, the edge can match ANY target. */
            bool target_already_added = false;
            const char *from_str_pre = dbuf_get(&ctx->unified_builder->from);
            const char *joins_str_pre = dbuf_get(&ctx->unified_builder->joins);
            if (from_str_pre && strstr(from_str_pre, target_alias)) target_already_added = true;
            if (!target_already_added && joins_str_pre && strstr(joins_str_pre, target_alias))
                target_already_added = true;
            /* T-0306: the target's alias can be a cross-clause column ref (for
             * example "_with_0.a" from a prior WITH projection). The substring
             * search above then misses it, because FROM/JOIN holds only the CTE
             * name ("_with_0"). Detect WITH-bound variables (VAR_KIND_PROJECTED
             * or alias_is_id) and treat the target as already attached. We then
             * do not emit `LEFT JOIN nodes AS _with_0.a ON _with_0.a.id = ...`. */
            if (!target_already_added && target_node->variable) {
                transform_var *tv = transform_var_lookup(ctx->var_ctx, target_node->variable);
                if (tv && (tv->kind == VAR_KIND_PROJECTED ||
                           transform_var_alias_is_id(ctx->var_ctx, target_node->variable))) {
                    target_already_added = true;
                }
            }

            /* Build the edge JOIN condition.
             * T-0320: when src_deferred AND the source alias is NOT yet in
             * scope, the edge JOIN's ON cannot reference source_id_ref. We
             * emit the source node LEFT JOIN AFTER this edge JOIN. But a
             * PRIOR rel handler may already have emitted the source's alias
             * (as its target). The source then IS in scope. Emit the source
             * constraint normally, so the multi-rel chain stays connected. */
            bool src_alias_already_in_scope = false;
            {
                const char *fs0 = dbuf_get(&ctx->unified_builder->from);
                const char *js0 = dbuf_get(&ctx->unified_builder->joins);
                char needle[80], needle2[80], suffix[80];
                snprintf(needle, sizeof(needle), " AS %s ", source_alias);
                snprintf(needle2, sizeof(needle2), " AS %s\n", source_alias);
                snprintf(suffix, sizeof(suffix), " AS %s", source_alias);
                size_t slen = strlen(suffix);
                if (fs0) {
                    if (strstr(fs0, needle) || strstr(fs0, needle2)) src_alias_already_in_scope = true;
                    size_t flen = strlen(fs0);
                    if (!src_alias_already_in_scope && flen >= slen &&
                        strcmp(fs0 + flen - slen, suffix) == 0) src_alias_already_in_scope = true;
                }
                if (!src_alias_already_in_scope && js0) {
                    if (strstr(js0, needle) || strstr(js0, needle2)) src_alias_already_in_scope = true;
                    size_t jlen = strlen(js0);
                    if (!src_alias_already_in_scope && jlen >= slen &&
                        strcmp(js0 + jlen - slen, suffix) == 0) src_alias_already_in_scope = true;
                }
            }
            bool effective_src_defer = src_deferred && !src_alias_already_in_scope;
            /* A source node that is a table of this pattern and is not joined
             * yet cannot be named in the edge's ON. Join it after the edge,
             * on the edge's source. A leading `OPTIONAL MATCH (a)<-[:R]-(b)`
             * puts `b` here (the left arrow makes it the source), and it was
             * "no such column" (GQLITE-T-0555). */
            if (!effective_src_defer && !src_alias_already_in_scope && !strchr(source_alias, '.') &&
                !(source_node->variable &&
                  (transform_var_is_projected(ctx->var_ctx, source_node->variable) ||
                   transform_var_alias_is_id(ctx->var_ctx, source_node->variable))))
                effective_src_defer = true;
            /* An undirected relationship from a bound source to a new target
             * matches an edge either way round. The far end is whichever end
             * is not the source. (GQLITE-T-0449: the target was always read
             * as target_id, so only outgoing edges were found.) `far_end`
             * stands for `<edge>.target_id` below. */
            bool undirected_far = !rel->left_arrow && !rel->right_arrow &&
                                  !effective_src_defer && !target_already_added;
            char far_end[512];
            if (undirected_far) {
                snprintf(far_end, sizeof(far_end),
                         "(CASE WHEN %s.source_id = %s THEN %s.target_id ELSE %s.source_id END)",
                         edge_alias, source_id, edge_alias, edge_alias);
            } else {
                snprintf(far_end, sizeof(far_end), "%s.target_id", edge_alias);
            }
            dynamic_buffer edge_cond;
            dbuf_init(&edge_cond);
            bool first_cond = true;
            if (!effective_src_defer) {
                if (undirected_far) {
                    /* Edge ids from each index: SQLite does not use an index
                     * for `source_id = S OR target_id = S` here. */
                    const char *edges_tbl = get_graph_table(ctx, "edges");
                    dbuf_appendf(&edge_cond,
                                 "%s.id IN (SELECT _ue.id FROM %s _ue WHERE _ue.source_id = %s"
                                 " UNION ALL SELECT _ue.id FROM %s _ue WHERE _ue.target_id = %s)",
                                 edge_alias, edges_tbl, source_id, edges_tbl, source_id);
                } else
                    dbuf_appendf(&edge_cond, "%s.source_id = %s", edge_alias, source_id);
                first_cond = false;
            }
            if (target_already_added) {
                const char *target_id = get_node_id_ref(ctx, target_alias, target_node->variable);
                if (first_cond) {
                    dbuf_appendf(&edge_cond, "%s.target_id = %s", edge_alias, target_id);
                    first_cond = false;
                } else {
                    dbuf_appendf(&edge_cond, " AND %s.target_id = %s", edge_alias, target_id);
                }
            }
            if (first_cond) {
                /* No bound endpoint at all (both deferred). Anchor with a
                 * vacuous condition so subsequent ANDs stay valid. */
                dbuf_append(&edge_cond, "1=1");
            }

            /* Add relationship type constraint to edge JOIN */
            if (rel->type) {
                /* Single type (legacy support) */
                { char *esc = escape_sql_string(rel->type);
                  dbuf_appendf(&edge_cond, " AND %s.type = '%s'", edge_alias, esc ? esc : rel->type);
                  free(esc); }
            } else if (rel->types && rel->types->count > 0) {
                /* Multiple types: generate OR conditions */
                dbuf_append(&edge_cond, " AND (");
                for (int t = 0; t < rel->types->count; t++) {
                    if (t > 0) {
                        dbuf_append(&edge_cond, " OR ");
                    }
                    cypher_literal *type_lit = (cypher_literal*)rel->types->items[t];
                    { char *esc = escape_sql_string(type_lit->value.string);
                      dbuf_appendf(&edge_cond, "%s.type = '%s'", edge_alias, esc ? esc : type_lit->value.string);
                      free(esc); }
                }
                dbuf_append(&edge_cond, ")");
            }

            /* If the target node has labels, fold them into the edge JOIN
             * condition. The edge is then only matched when its target
             * actually has the required label(s). Otherwise the edge can
             * match and the target node's LEFT JOIN produces NULL, which
             * leaves r non-null when the pattern should not match. */
            const char *graph_prefix = ctx->current_graph ? ctx->current_graph : "";
            if (!target_already_added) {
                char *alt = label_alternatives_cond(ctx, target_node, far_end);
                if (alt) { dbuf_append(&edge_cond, alt); free(alt); }
            }
            if (!target_already_added && has_labels(target_node)) {
                for (int li = 0; li < target_node->labels->count; li++) {
                    const char *label = get_label_string(target_node->labels->items[li]);
                    if (!label) continue;
                    char *esc_label = escape_sql_string(label);
                    dbuf_appendf(&edge_cond,
                        " AND EXISTS (SELECT 1 FROM %snode_labels WHERE node_id = %s AND label = '%s')",
                        graph_prefix, far_end, esc_label ? esc_label : label);
                    free(esc_label);
                }
            }
            /* Likewise for a new source node (a left arrow puts the new node
             * there). An edge from a node without the label must not match.
             * Otherwise each such edge leaves its own null row
             * (GQLITE-T-0463). */
            if (effective_src_defer) {
                char sidx[160]; snprintf(sidx, sizeof(sidx), "%s.source_id", edge_alias);
                char *salt = label_alternatives_cond(ctx, source_node, sidx);
                if (salt) { dbuf_append(&edge_cond, salt); free(salt); }
                if (has_labels(source_node)) {
                    for (int li = 0; li < source_node->labels->count; li++) {
                        const char *label = get_label_string(source_node->labels->items[li]);
                        if (!label) continue;
                        char *esc_label = escape_sql_string(label);
                        dbuf_appendf(&edge_cond,
                            " AND EXISTS (SELECT 1 FROM %snode_labels WHERE node_id = %s.source_id AND label = '%s')",
                            graph_prefix, edge_alias, esc_label ? esc_label : label);
                        free(esc_label);
                    }
                }
            }

            /* T-0339 follow-up: skip the edges join if this alias is already
             * in scope from a prior MATCH clause (Match4 [7]). Same-pattern
             * re-use is now caught at validate-time
             * (RelationshipUniquenessViolation, Match3 [29]). */
            {
                const char *fs0 = dbuf_get(&ctx->unified_builder->from);
                const char *js0 = dbuf_get(&ctx->unified_builder->joins);
                char needle[80];
                snprintf(needle, sizeof(needle), "AS %s", edge_alias);
                bool already = (fs0 && strstr(fs0, needle)) ||
                               (js0 && strstr(js0, needle));
                if (!already) {
                    sql_join(ctx->unified_builder, SQL_JOIN_LEFT, get_graph_table(ctx, "edges"), edge_alias, dbuf_get(&edge_cond));
                }
            }
            dbuf_free(&edge_cond);

            /* T-0320: emit deferred source-node LEFT JOIN tied through the
             * edge. This preserves OPTIONAL semantics: when the edge does not
             * match, edge.source_id is NULL, so the source row is NULL too.
             * Skip if the source alias is already in FROM/joins, for example
             * when a previous rel handler joined this node as its own target.
             * This happens in multi-rel paths like (a)-[:R]->(x)-[:R]->(y),
             * where x's anon alias serves as both target of the first rel and
             * source of the second. */
            if (effective_src_defer) {
                /* T-0320: record this defer pair, so the WHERE handler can
                 * push predicates into the edge JOIN's ON via a rewritten
                 * copy (source_alias.id becomes edge.source_id). */
                cypher_transform_record_defer_pair(ctx, edge_alias, source_alias, "source_id");
                dynamic_buffer src_cond; dbuf_init(&src_cond);
                dbuf_appendf(&src_cond, "%s.id = %s.source_id",
                             source_alias, edge_alias);
                { char idx[160]; snprintf(idx, sizeof(idx), "%s.id", source_alias);
                  char *alt = label_alternatives_cond(ctx, source_node, idx);
                  if (alt) { dbuf_append(&src_cond, alt); free(alt); } }
                if (has_labels(source_node)) {
                    for (int li = 0; li < source_node->labels->count; li++) {
                        const char *label = get_label_string(source_node->labels->items[li]);
                        if (!label) continue;
                        char *esc_label = escape_sql_string(label);
                        dbuf_appendf(&src_cond,
                            " AND EXISTS (SELECT 1 FROM %snode_labels WHERE node_id = %s.id AND label = '%s')",
                            graph_prefix, source_alias,
                            esc_label ? esc_label : label);
                        free(esc_label);
                    }
                }
                sql_join(ctx->unified_builder, SQL_JOIN_LEFT,
                         get_graph_table(ctx, "nodes"), source_alias,
                         dbuf_get(&src_cond));
                dbuf_free(&src_cond);
            }
            /* target_already_added still applies to the block below. */

            if (!target_already_added) {
                /* T-0320: record this defer pair, so the WHERE handler can
                 * push predicates into the edge JOIN's ON via a rewritten
                 * copy (target_alias.id becomes edge.target_id). */
                if (tgt_deferred) {
                    cypher_transform_record_defer_pair(ctx, edge_alias, target_alias,
                                                       undirected_far ? far_end : "target_id");
                }
                /* For OPTIONAL MATCH with labels on the target, fold the label
                 * condition into the target node's LEFT JOIN ON clause. Nodes
                 * without the required label then produce NULLs. */
                if (has_labels(target_node)) {
                    dynamic_buffer target_cond;
                    dbuf_init(&target_cond);
                    dbuf_appendf(&target_cond, "%s.id = %s", target_alias, far_end);
                    { char idx[160]; snprintf(idx, sizeof(idx), "%s.id", target_alias);
                      char *alt = label_alternatives_cond(ctx, target_node, idx);
                      if (alt) { dbuf_append(&target_cond, alt); free(alt); } }

                    for (int i = 0; target_node->labels && i < target_node->labels->count; i++) {
                        const char *label = get_label_string(target_node->labels->items[i]);
                        if (label) {
                            { char *esc_label = escape_sql_string(label);
                              dbuf_appendf(&target_cond,
                                " AND EXISTS (SELECT 1 FROM %snode_labels WHERE node_id = %s.id AND label = '%s')",
                                ctx->current_graph ? ctx->current_graph : "",
                                target_alias, esc_label ? esc_label : label);
                              free(esc_label); }
                        }
                    }

                    sql_join(ctx->unified_builder, SQL_JOIN_LEFT,
                             get_graph_table(ctx, "nodes"), target_alias, dbuf_get(&target_cond));
                    dbuf_free(&target_cond);
                } else {
                    char target_cond[768];
                    snprintf(target_cond, sizeof(target_cond), "%s.id = %s", target_alias, far_end);
                    sql_join(ctx->unified_builder, SQL_JOIN_LEFT, get_graph_table(ctx, "nodes"), target_alias, target_cond);
                }
            }
        } else {
            /* Non-optional: use CROSS JOIN for edges (will be filtered by WHERE).
             * T-0339 follow-up: skip if this alias is already in scope from
             * a prior MATCH clause (Match4 [7]). Same-pattern re-use is
             * caught at validate-time (Match3 [29]). */
            const char *fs0 = dbuf_get(&ctx->unified_builder->from);
            const char *js0 = dbuf_get(&ctx->unified_builder->joins);
            char needle[80];
            snprintf(needle, sizeof(needle), "AS %s", edge_alias);
            bool already = (fs0 && strstr(fs0, needle)) ||
                           (js0 && strstr(js0, needle));
            if (!already) {
                sql_join(ctx->unified_builder, SQL_JOIN_CROSS, get_graph_table(ctx, "edges"), edge_alias, NULL);
            }
        }
    }
    
    /* Note: Relationship constraints will be added later in the WHERE clause phase */
    
    /* Register relationship variable if present */
    if (rel->variable) {
        /* Register in unified system */
        transform_var_register_edge(ctx->var_ctx, rel->variable, edge_alias, rel->type);
    } else {
        /* For unnamed relationships, we need a way to track them */
        /* Create a synthetic variable name based on position for tracking */
        char synthetic_var[32];
        snprintf(synthetic_var, sizeof(synthetic_var), "__unnamed_rel_%d", rel_index);
        /* Register in unified system */
        transform_var_register_edge(ctx->var_ctx, synthetic_var, edge_alias, rel->type);
    }
    
    CYPHER_DEBUG("Generated relationship match: %s connects %s to %s", 
                 edge_alias, source_alias, target_alias);
    
    return 0;
}

/* Transform WHERE clause expression (used by other modules) */
int transform_where_clause(cypher_transform_context *ctx, ast_node *where)
{
    CYPHER_DEBUG("Transforming WHERE clause expression, type: %s", 
                 where ? ast_node_type_name(where->type) : "NULL");
    
    if (!where) {
        return 0;
    }
    
    /* Debug the WHERE AST structure */
    if (where->type == AST_NODE_BINARY_OP) {
        cypher_binary_op *binop = (cypher_binary_op*)where;
        CYPHER_DEBUG("WHERE contains binary op: op_type=%d, left=%s, right=%s",
                     binop->op_type,
                     binop->left ? ast_node_type_name(binop->left->type) : "NULL",
                     binop->right ? ast_node_type_name(binop->right->type) : "NULL");
    }
    
    /* Transform the WHERE expression. The caller handles WHERE/AND keywords.
     * Perf review F7: the root is a top-level conjunct. */
    ctx->where_conjunct = true;
    int result = transform_expression(ctx, where);
    ctx->where_conjunct = false;
    CYPHER_DEBUG("WHERE transformation result: %d, SQL so far: %s", result, ctx->sql_buffer);
    return result;
}