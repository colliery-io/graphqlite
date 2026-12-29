/*
 * Unified Variable Tracking System
 * Replaces dual variable/entity tracking with single consistent system
 */

#ifndef TRANSFORM_VARIABLES_H
#define TRANSFORM_VARIABLES_H

#include <stdbool.h>
#include "parser/cypher_ast.h"

/* Forward declarations */
typedef struct transform_var transform_var;
typedef struct transform_var_context transform_var_context;

/* Variable kinds, unified from VAR_TYPE_* and ENTITY_TYPE_* */
typedef enum {
    VAR_KIND_NODE,       /* Node/vertex variable */
    VAR_KIND_EDGE,       /* Edge/relationship variable */
    VAR_KIND_PATH,       /* Path variable */
    VAR_KIND_PROJECTED,  /* WITH-projected variable (value is direct) */
    VAR_KIND_AGGREGATED  /* Result of aggregation */
} var_kind;

/* Path types for shortest path support */
typedef enum {
    VAR_PATH_NORMAL,        /* Regular path matching */
    VAR_PATH_SHORTEST,      /* shortestPath(): single shortest path */
    VAR_PATH_ALL_SHORTEST,  /* allShortestPaths(): all paths of minimum length */
    VAR_PATH_COMPREHENSION  /* T-0332: emits fully hydrated path JSON for use inside json_group_array */
} var_path_type;

/* Unified variable structure */
struct transform_var {
    char *name;              /* Cypher variable name (for example, "n", "r") */
    char *table_alias;       /* SQL alias (for example, "n_0", "e_1") */
    var_kind kind;           /* Variable kind */

    /* Scope tracking */
    int declared_in_clause;  /* Which clause index declared this */
    bool is_visible;         /* Currently in scope? */
    bool is_bound;           /* Has a value assigned? */
    bool alias_is_id;        /* True if table_alias IS the id value (post-WITH) */
    bool is_scalar_value;    /* True if bound from a scalar literal. It cannot
                              * be re-used as a node/relationship pattern var. */

    /* Multi-graph support */
    char *graph;             /* Source graph name (NULL = default graph) */

    /* For nodes/edges: optional label info */
    char *label;             /* Primary label if known */

    /* For path variables */
    ast_list *path_elements; /* AST nodes in the path */
    var_path_type path_type; /* Type of path */
    char *cte_name;          /* CTE name for variable-length paths */

    /* For projected variables */
    char *source_expr;       /* Original expression (for WITH aliasing) */
    char *tag_expr;          /* GQLITE-A-0007: SQL of the type tag column
                              * that travels with source_expr across a CTE
                              * ('bool', 'json', ...). NULL when none */

    /* T-0333 (Unwind1 [12]): used when this projected var holds a
     * list-of-nodes or list-of-edges (for example, `collect(n) AS bees`).
     * Records the inner kind so a subsequent UNWIND can re-bind elements as
     * nodes/edges instead of opaque projected scalars.
     * VAR_KIND_PROJECTED = "unknown / scalar". */
    var_kind list_inner_kind;
};

/* Variable context: manages all variables during transformation */
struct transform_var_context {
    transform_var *vars;
    int count;
    int capacity;
    int current_clause;      /* Current clause index for scope tracking */
};

/* Context lifecycle */
transform_var_context *transform_var_ctx_create(void);
void transform_var_ctx_free(transform_var_context *ctx);
void transform_var_ctx_reset(transform_var_context *ctx);

/* Variable registration: returns 0 on success, -1 on error */
int transform_var_register(transform_var_context *ctx,
                          const char *name,
                          var_kind kind,
                          const char *table_alias);

int transform_var_register_node(transform_var_context *ctx,
                               const char *name,
                               const char *table_alias,
                               const char *label);

int transform_var_register_edge(transform_var_context *ctx,
                               const char *name,
                               const char *table_alias,
                               const char *type);

int transform_var_register_path(transform_var_context *ctx,
                               const char *name,
                               const char *table_alias,
                               ast_list *elements,
                               var_path_type path_type);

/* GQLITE-A-0007: set (or clear, with NULL) the type tag column of a
 * projected variable. Get it, or NULL. */
int transform_var_set_tag(transform_var_context *ctx, const char *name, const char *tag_expr);
const char *transform_var_get_tag(transform_var_context *ctx, const char *name);

int transform_var_register_projected(transform_var_context *ctx,
                                    const char *name,
                                    const char *source_expr);

/* Variable lookup: returns NULL if not found or not visible */
transform_var *transform_var_lookup(transform_var_context *ctx,
                                   const char *name);

/* Lookup by kind: returns NULL if not found, not visible, or wrong kind */
transform_var *transform_var_lookup_node(transform_var_context *ctx,
                                        const char *name);

transform_var *transform_var_lookup_edge(transform_var_context *ctx,
                                        const char *name);

transform_var *transform_var_lookup_path(transform_var_context *ctx,
                                        const char *name);

/* Convenience getters */
const char *transform_var_get_alias(transform_var_context *ctx,
                                   const char *name);

bool transform_var_is_edge(transform_var_context *ctx, const char *name);
bool transform_var_is_path(transform_var_context *ctx, const char *name);
bool transform_var_is_projected(transform_var_context *ctx, const char *name);
bool transform_var_is_bound(transform_var_context *ctx, const char *name);
bool transform_var_alias_is_id(transform_var_context *ctx, const char *name);

/* Scope management */
void transform_var_enter_clause(transform_var_context *ctx);
void transform_var_exit_clause(transform_var_context *ctx);

/* Mark all current clause variables as inherited (for next clause) */
void transform_var_mark_inherited(transform_var_context *ctx);

/* Project specific variables for WITH clause. Hides non-projected */
int transform_var_project(transform_var_context *ctx,
                         const char **names,
                         int count);

/* Set CTE name for path variable */
int transform_var_set_cte(transform_var_context *ctx,
                         const char *name,
                         const char *cte_name);

/* Set bound status */
int transform_var_set_bound(transform_var_context *ctx,
                           const char *name,
                           bool is_bound);

/* Set is_scalar_value flag (var bound from a literal scalar) */
int transform_var_set_scalar_value(transform_var_context *ctx,
                                   const char *name, bool scalar);
bool transform_var_is_scalar_value(transform_var_context *ctx, const char *name);

/* Set alias_is_id flag (for post-WITH node/edge variables) */
int transform_var_set_alias_is_id(transform_var_context *ctx,
                                  const char *name,
                                  bool alias_is_id);

/* Set graph for multi-graph support */
int transform_var_set_graph(transform_var_context *ctx,
                           const char *name,
                           const char *graph);

/* Get graph for variable (returns NULL if not set or variable not found) */
const char *transform_var_get_graph(transform_var_context *ctx,
                                   const char *name);

/* Iteration helpers */
int transform_var_count(transform_var_context *ctx);
transform_var *transform_var_at(transform_var_context *ctx, int index);

/* Truncate to saved count (for pattern comprehension save/restore) */
void transform_var_truncate_to(transform_var_context *ctx, int count);

/* For a scope that rebinds a name (a list comprehension variable). Save the
 * binding (a copy, NULL when the name is unbound), and put it back after.
 * Restoring NULL removes the name (GQLITE-T-0468). */
transform_var *transform_var_save(transform_var_context *ctx, const char *name);
void transform_var_restore(transform_var_context *ctx, const char *name, transform_var *saved);

/* Debug helper */
void transform_var_dump(transform_var_context *ctx);

#endif /* TRANSFORM_VARIABLES_H */
