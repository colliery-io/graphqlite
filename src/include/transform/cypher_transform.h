#ifndef CYPHER_TRANSFORM_H
#define CYPHER_TRANSFORM_H

#include "graphqlite_sqlite.h"
#include "parser/cypher_ast.h"
#include "transform/transform_variables.h"
#include "transform/sql_builder.h"

/* Forward declarations */
typedef struct cypher_transform_context cypher_transform_context;
typedef struct cypher_query_result cypher_query_result;

/* Path types for shortest path support */
typedef enum {
    TRANSFORM_PATH_NORMAL,          /* Regular path matching */
    TRANSFORM_PATH_SHORTEST,        /* shortestPath(): single shortest path */
    TRANSFORM_PATH_ALL_SHORTEST     /* allShortestPaths(): all paths of minimum length */
} transform_path_type;

/* Transform context: tracks state during AST transformation */
/* An outer variable seeded into a subquery body (GQLITE-T-0513). */
struct subquery_outer_var {
    const char *name;
    const char *alias;      /* projected source, or the entity's id expression */
    bool projected;
    bool scalar;
    bool edge;
};

struct cypher_transform_context {
    sqlite3 *db;                    /* SQLite database connection */

    /* Unified variable tracking (includes path variables) */
    transform_var_context *var_ctx;

    /* SQL generation */
    char *sql_buffer;               /* Generated SQL query */
    size_t sql_size;
    size_t sql_capacity;

    /* CTE count for generating unique CTE names */
    int cte_count;

    /* Parameter tracking for parameterized queries */
    char **param_names;             /* Parameter names in order of appearance */
    int param_count;
    int param_capacity;

    /* Error handling */
    bool has_error;
    char *error_message;
    
    /* Context flags */
    bool in_comparison;             /* True when transforming expressions in comparison context */
    bool prop_tag_mode;             /* GQLITE-A-0007: transform_property_access emits the
                                     * property's type tag ('bool', 'json' or NULL), not
                                     * its value. Sets prop_tag_unknown when it cannot */
    bool prop_tag_unknown;
    bool in_union;                  /* True when transforming UNION branches (skip buffer reset) */
    bool emit_hydrated_path;        /* True when a path expression must emit the full
                                     * {nodes,rels} JSON object inline (for example as a
                                     * list element under UNWIND). Otherwise it emits
                                     * elem_ids for executor post-hydration.
                                     * GQLITE-T-0340 sub-C. */
    
    /* Unique alias counters */
    int global_alias_counter;       /* Global counter for all unnamed entities (like AGE) */
    int with_cte_counter;           /* Counter for WITH CTE names (_with_N) */
    int unwind_cte_counter;         /* Counter for UNWIND CTE names (_unwind_N) */
    /* T-0370: number of pipeline snapshots (`_gql_pipe_N` temp tables)
     * taken by a SET that follows a WITH/UNWIND CTE. They let the read half
     * of the query see pre-write values. Non-zero defers the final prepare
     * to the executor (the temp table only exists after pre_exec_dml). */
    int pipe_snapshot_count;
    int reduce_counter;             /* Counter for REDUCE CTE names (_reduce_N) */
    int prop_join_counter;          /* Counter for property JOIN aliases */
    int quantifier_counter;         /* Counter for list-predicate json_each aliases (_je_N) */
    int anon_node_counter;          /* Cumulative counter for anonymous nodes */
    int anon_node_base;             /* Base offset for the current pattern's anon nodes */


    /* I-0047 P3: bound-rel endpoint constraint for an OPTIONAL MATCH. The rel
     * handler stashes it. It is flushed onto the last LEFT JOIN's ON after
     * the path loop (when the fresh target node's join exists). Emitting it
     * inline as WHERE would filter the preserved anchor row (Match7 [4],
     * MatchWhere6 [5]: a bound rel reused in the reverse direction). Owned. */
    char *pending_optional_on;

    /* Query type tracking */
    enum {
        QUERY_TYPE_UNKNOWN,
        QUERY_TYPE_READ,            /* MATCH, RETURN */
        QUERY_TYPE_WRITE,           /* CREATE, SET, DELETE */
        QUERY_TYPE_MIXED            /* Both read and write */
    } query_type;

    /* Multi-graph support: current graph for MATCH clause processing */
    const char *current_graph;      /* Active graph name (borrowed pointer, not owned) */

    /* GQLITE-T-0139: used inside an EXISTS { ... } body. These are the table
     * tokens of the OUTER query's aliases that were seeded into this context
     * as bound entities (for example "_gql_default_alias_0", "_with_0").
     * generate_node_match must not add them to FROM, because they are
     * correlated references to the enclosing query. Borrowed pointers. The
     * EXISTS emitter owns them. */
    const char **correlated_outer_aliases;
    int correlated_outer_count;

    /* GQLITE-T-0513: inside an EXISTS / COUNT { } body, how each outer
     * variable was seeded, so a WITH in the body does not drop it. Cypher
     * keeps the outer variables in scope for the whole subquery
     * (EXISTS { WITH count(*) AS c MATCH (person)-->() }). Borrowed: the
     * subquery emitter owns it. */
    const struct subquery_outer_var *outer_vars;
    int outer_var_count;

    /* Unified SQL builder for clause-based SQL generation */
    sql_builder *unified_builder;

    /* Perf review F2: generate_node_match consumes a node's first inline
     * literal pair into the driving JOIN. The pair then goes in
     * consumed_pairs so the per-property filters skip it. The AST is not
     * changed, because a MATCH is transformed again for RETURN after
     * SET/REMOVE/DELETE (GQLITE-T-0393, GQLITE-T-0400). The pair's
     * `SELECT node_id ...` fragment is remembered here, keyed by node alias.
     * A later variable-length CTE can then still anchor at that node. */
    char **anchor_aliases;
    char **anchor_sqls;
    int anchor_count;
    int anchor_cap;
    /* The WHERE of the MATCH whose patterns are being joined (borrowed, NULL
     * outside that pass): its lookups anchor a walk too (GQLITE-T-0559). */
    const ast_node *match_where;
    const void **consumed_pairs;
    int consumed_count;
    int consumed_cap;

    /* Perf review F6: per-statement cache of property key name -> id (per
     * graph prefix). Property access then filters on key_id directly and does
     * not join property_keys by name in every typed-table branch. */
    char **pk_graphs;
    char **pk_names;
    int *pk_ids;
    int pk_count;
    int pk_cap;

    /* Perf review F7: true only while transforming a top-level conjunct of a
     * WHERE clause (the root expression and the operands of ANDs below it).
     * There NULL and FALSE are equivalent, so `n.prop <op> literal` may be
     * rewritten into an index-driven `id IN (SELECT ...)` without changing
     * results. Everywhere else (NOT, OR, CASE, RETURN, function args) the
     * three-valued form is kept. transform_expression() clears it for any
     * non-binary node. transform_binary_operation() keeps it only for AND. */
    bool where_conjunct;

    /* T-0310: byte length of the CTE prefix that prepend_cte_to_sql
     * wrote at the start of sql_buffer. Zero if no CTE prefix was
     * prepended. Used by cypher_transform_query to know where the
     * SELECT body starts when splitting DML out of raw_output. The
     * DML half needs the same CTE prefix to resolve any CTE-bound
     * variable references. */
    size_t cte_prefix_len;

    /* T-0320 helpers (defined in cypher_transform.c). */
    /* T-0320: OPTIONAL MATCH defer-pair tracking for WHERE rewrite.
     * Each entry records (edge_alias, deferred_node_alias,
     * deferred_endpoint_col). At WHERE-handling time, the WHERE
     * SQL is scanned for references to <deferred_node_alias>.id.
     * A rewritten copy, with the alias replaced by
     * <edge_alias>.<endpoint_col>, is appended to the edge JOIN's
     * ON clause. This pushes the WHERE filter PRE-LEFT-JOIN, so
     * non-matching inner rows are excluded and do not produce
     * outer×candidate cartesian rows. */
    struct {
        char *edge_alias;          /* owned */
        char *deferred_alias;      /* owned */
        char *endpoint_col;        /* "source_id" or "target_id" (owned) */
    } *optional_defer_pairs;
    int optional_defer_pairs_count;
    int optional_defer_pairs_capacity;
};

/* Result structure for executed queries */
struct cypher_query_result {
    /* Result data */
    sqlite3_stmt *stmt;             /* Prepared statement (for reads) */
    int rows_affected;              /* For write operations */

    /* T-0310: DML to exec BEFORE stepping `stmt`. Owned string. Set
     * when transform_set/delete/remove emitted into raw_output AND
     * the query has a trailing read. Executor runs sqlite3_exec on
     * this then steps stmt. cypher_free_result frees this. */
    char *pre_exec_dml;

    /* T-0370: final SQL text whose prepare is deferred until pre_exec_dml
     * has run (it reads a `_gql_pipe_N` temp table created by that DML).
     * Owned string. NULL when `stmt` was prepared at transform time. */
    char *deferred_sql;

    /* Column information */
    char **column_names;
    int column_count;

    /* Error information */
    bool has_error;
    char *error_message;
};

/* Transform context management */
cypher_transform_context* cypher_transform_create_context(sqlite3 *db);
/* Perf review F8: the executor registers the helper UDFs once at creation.
 * Re-registering all of them per transform context cost ~10-20 us per
 * query miss, so executor code passes register_udfs = false. */
cypher_transform_context* cypher_transform_create_context_ex(sqlite3 *db, bool register_udfs);

/* Perf review F6: resolve a property key to its property_keys.id at
 * transform time (cached per context). Returns -1 when unknown. Callers
 * then keep the name join, which stays correct if the key is created later. */
int cypher_transform_property_key_id(cypher_transform_context *ctx, const char *gprefix, const char *key);
void cypher_transform_free_context(cypher_transform_context *ctx);

/* T-0320 helpers: record/clear OPTIONAL-MATCH defer pairs. */
void cypher_transform_record_defer_pair(cypher_transform_context *ctx,
                                        const char *edge_alias,
                                        const char *deferred_alias,
                                        const char *endpoint_col);
void cypher_transform_clear_defer_pairs(cypher_transform_context *ctx);

/* Main transform entry point */
cypher_query_result* cypher_transform_query(cypher_transform_context *ctx, cypher_query *query);

/* GQLITE-T-0139: transform a READ-ONLY query (MATCH / OPTIONAL MATCH / WITH /
 * UNWIND / RETURN) into SQL in ctx->sql_buffer WITHOUT preparing it. The text
 * can then be embedded as a correlated subquery. Updating clauses are
 * rejected with SyntaxError: InvalidClauseComposition. Returns 0, or -1 with
 * ctx->error_message set. */
int cypher_transform_read_query_sql(cypher_transform_context *ctx, cypher_query *query);

/* Generate SQL only (for EXPLAIN). Returns 0 on success, -1 on error */
int cypher_transform_generate_sql(cypher_transform_context *ctx, cypher_query *query);

/* Individual clause transformers */
int transform_match_clause(cypher_transform_context *ctx, cypher_match *match);
int transform_create_clause(cypher_transform_context *ctx, cypher_create *create);
int transform_set_clause(cypher_transform_context *ctx, cypher_set *set);
int transform_delete_clause(cypher_transform_context *ctx, cypher_delete *delete_clause);
int transform_remove_clause(cypher_transform_context *ctx, cypher_remove *remove);
int transform_return_clause(cypher_transform_context *ctx, cypher_return *ret);
int transform_with_clause(cypher_transform_context *ctx, cypher_with *with);
int transform_unwind_clause(cypher_transform_context *ctx, cypher_unwind *unwind);
int transform_foreach_clause(cypher_transform_context *ctx, cypher_foreach *foreach);
int transform_load_csv_clause(cypher_transform_context *ctx, cypher_load_csv *load_csv);
int transform_where_clause(cypher_transform_context *ctx, ast_node *where);

/* Expression transformers */
int transform_expression(cypher_transform_context *ctx, ast_node *expr);
/* Transform expr in a boolean position (CASE WHEN, comprehension and
 * EXISTS filters). WHERE roots get the same treatment through
 * transform_expression. */
int transform_condition(cypher_transform_context *ctx, ast_node *expr);
int transform_property_access(cypher_transform_context *ctx, cypher_property *prop);
/* GQLITE-A-0007: SQL of the type tag of a property read. The tag is 'bool' or
 * 'json' when it holds one, else NULL (int, real and text keep their SQLite
 * type). Returns NULL when the tag cannot be read this way. Caller frees. */
char *transform_property_tag_sql(cypher_transform_context *ctx, cypher_property *prop);
/* GQLITE-A-0007: SQL of the type tag of an expression, or NULL. Caller frees. */
char *cypher_expr_tag_sql(cypher_transform_context *ctx, ast_node *expr, const char *value_sql);
int transform_label_expression(cypher_transform_context *ctx, cypher_label_expr *label_expr);
int transform_not_expression(cypher_transform_context *ctx, cypher_not_expr *not_expr);
int transform_null_check(cypher_transform_context *ctx, cypher_null_check *null_check);
int transform_binary_operation(cypher_transform_context *ctx, cypher_binary_op *binary_op);
int transform_exists_expression(cypher_transform_context *ctx, cypher_exists_expr *exists_expr);
int transform_function_call(cypher_transform_context *ctx, cypher_function_call *func_call);
int transform_type_function(cypher_transform_context *ctx, cypher_function_call *func_call);
int transform_count_function(cypher_transform_context *ctx, cypher_function_call *func_call);
int transform_aggregate_function(cypher_transform_context *ctx, cypher_function_call *func_call);

/* Alias generation */
char* get_next_default_alias(cypher_transform_context *ctx);

/* Path variable registration (uses unified transform_var system) */
int register_path_variable(cypher_transform_context *ctx, const char *name, cypher_path *path);

/* SQL generation helpers. See docs/internal/sql-migration-inventory.md
 * for the I-0039 migration story.
 *
 * Two valid use cases:
 *
 *   1. **Internal expression scratchpad** (transform_expression and
 *      its dispatched function transforms). These write into
 *      ctx->sql_buffer as a scratch area. The calling code redirects
 *      it via transform_expression_to_string() to capture the
 *      resulting expression SQL. This is the *intended* internal
 *      API. Code in transform_expression / transform_expr_*.c /
 *      transform_func_*.c uses these heavily and should keep doing
 *      so until the broader expression machinery is rewritten.
 *
 *   2. **Direct DML emission** (transform_set/delete/remove/create,
 *      already migrated as of I-0039 S5+S6). NEW code in this
 *      category must use sql_raw() against unified_builder instead.
 *
 * The deprecation marker steers (2) toward sql_builder while
 * still allowing (1). The existing transform_expression internals
 * generate warnings but compile cleanly. The eventual rewrite of
 * transform_expression to a string-returning style is tracked
 * separately (see I-0039 Phase 5+). */
__attribute__((deprecated("DML use should go via sql_raw / sql_builder; expression-scratchpad use within transform_expression is OK — see docs/internal/sql-migration-inventory.md")))
void append_sql(cypher_transform_context *ctx, const char *format, ...);
/* append_identifier was unused as of 2026-05-20 and was removed.
 * To append a quoted SQL identifier for DML emission, use
 *   sql_raw(ctx->unified_builder, "\"%s\"", name)
 * To compose into the expression scratchpad, use
 *   append_sql(ctx, "\"%s\"", name)
 * (which routes through ctx->sql_buffer like the rest of the trio). */
__attribute__((deprecated("DML use should go via sql_raw / sql_builder; expression-scratchpad use within transform_expression is OK — see docs/internal/sql-migration-inventory.md")))
void append_string_literal(cypher_transform_context *ctx, const char *value);

/* Capture transform_expression output into a malloc'd string instead
 * of writing into ctx->sql_buffer. Swaps sql_buffer around the call. The
 * expression's append_sql writes then go into a temporary buffer that
 * the caller takes ownership of. Use this in DML-emitting transforms
 * (transform_set.c value expressions and so on) that need to splice the
 * expression SQL into a sql_raw() emission without polluting
 * sql_buffer. Returns NULL on error. sql_buffer is restored either way.
 * I-0039 transitional helper. */
char *cypher_transform_capture_expression(cypher_transform_context *ctx, ast_node *expr);

/* I-0043 X1: new expression transform API.
 *
 * transform_expression_into(): transform `expr` and append the
 * resulting SQL into the caller-supplied `out` dynamic_buffer. Does
 * NOT touch ctx->sql_buffer (the legacy scratchpad). Returns 0 on
 * success, -1 on error.
 *
 * transform_expression_str(): transform `expr` and return the result
 * as a freshly-allocated NUL-terminated string. Caller frees. Returns
 * NULL on error.
 *
 * Both are transitional and currently delegate to the legacy
 * scratchpad path (sql_buffer swap, transform_expression, snapshot).
 * As individual AST cases are migrated under I-0043 X2.x they will be
 * routed to dynamic_buffer-native emitters. The old
 * transform_expression body will be deleted in X5. Callers that
 * want to use the new shape today can adopt these helpers without
 * waiting for the case-by-case migration. */
int transform_expression_into(cypher_transform_context *ctx,
                              ast_node *expr,
                              dynamic_buffer *out);
char *transform_expression_str(cypher_transform_context *ctx,
                               ast_node *expr);


/* Graph-aware table name helper. Uses the variable's associated graph */
void append_var_table(cypher_transform_context *ctx, const char *var_name, const char *table);

/* Get graph-prefixed table name using context's current_graph (for MATCH processing) */
/* Returns a static buffer: use it immediately or copy it */
const char *get_graph_table(cypher_transform_context *ctx, const char *table);

/* " AND EXISTS (... label IN (...))" for a node written `(n:A|B)`, owned.
 * NULL when the node has no alternatives (GQLITE-T-0125). */
char *label_alternatives_cond(cypher_transform_context *ctx, cypher_node_pattern *node,
                              const char *id_expr);

/* Parameter tracking */
int register_parameter(cypher_transform_context *ctx, const char *name);

/* SQL builder finalization: assembles unified_builder into sql_buffer */
int finalize_sql_generation(cypher_transform_context *ctx);

/* Variable-length relationship SQL generation */
/* `SELECT node_id ...` of the nodes for which `var.k <op> <literal>` can hold,
 * when an index answers it. Returns false (nothing appended) otherwise. */
bool index_comparison_node_ids(cypher_transform_context *ctx, const ast_node *expr,
                               const char *var, dynamic_buffer *out);

/* `SELECT node_id ...` of the nodes whose property can equal parameter
 * `param`. It gives every match, and maybe more for a list, a map or a
 * string, so the caller keeps the comparison. */
void param_equality_node_ids(const char *key_sql, const char *param, dynamic_buffer *out);

/* anchor_ids_sql: optional `SELECT node_id ...` restricting the start node
 * of every walk (NULL = unanchored). See build_anchor_ids_sql(). */
int generate_varlen_cte(cypher_transform_context *ctx, cypher_rel_pattern *rel,
                       const char *source_alias, const char *target_alias,
                       const char *cte_name,
                        const char *anchor_ids_sql);
void prepend_cte_to_sql(cypher_transform_context *ctx);

/* Result management */
void cypher_free_result(cypher_query_result *result);
bool cypher_result_next(cypher_query_result *result);
const char* cypher_result_get_string(cypher_query_result *result, int column);
int cypher_result_get_int(cypher_query_result *result, int column);

#endif /* CYPHER_TRANSFORM_H */