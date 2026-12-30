/*
 * executor_call_subquery.c
 *   CALL { } subquery executor. It handles outer-row iteration,
 *   WITH variable import and UNION branch dispatch.
 *   Moved from query_dispatch.c (I-0040 M1).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "executor/query_patterns.h"
#include "transform/graph_scope.h"
#include "executor/executor_internal.h"
#include "parser/cypher_debug.h"

/* GQLITE-T-0373: outer/inner MATCH rows export entity ids as `<var>_id` (node)
 * or `<var>_eid` (edge). Bind by the TRAILING suffix, so a variable called
 * `my_id` still works and edges land in the map as edges. They used to be bound
 * as nodes, so `l.w` / `type(l)` after a CALL resolved against the wrong table
 * and came back NULL. */
static void bind_exported_column(variable_map *map, const char *col_name, int value)
{
    if (!map || !col_name) return;
    size_t n = strlen(col_name);
    char var_name[128];
    if (n > 4 && strcmp(col_name + n - 4, "_eid") == 0 && n - 4 < sizeof(var_name)) {
        memcpy(var_name, col_name, n - 4); var_name[n - 4] = '\0';
        set_variable_edge_id(map, var_name, value);
        CYPHER_DEBUG("CALL: bound variable '%s' = edge %d", var_name, value);
    } else if (n > 3 && strcmp(col_name + n - 3, "_id") == 0 && n - 3 < sizeof(var_name)) {
        memcpy(var_name, col_name, n - 3); var_name[n - 3] = '\0';
        set_variable_node_id(map, var_name, value);
        CYPHER_DEBUG("CALL: bound variable '%s' = node %d", var_name, value);
    }
}

/* T-0301: does an inner-RETURN column value (always carried as text) look
 * like a SQL numeric literal? Such values are spliced into the post-CALL
 * evaluation SQL unquoted so `inner_n + 1` stays arithmetic. */
static bool call_value_is_numeric(const char *v)
{
    if (!v || !*v) return false;
    char *end = NULL;
    strtod(v, &end);
    return end && *end == '\0';
}

int handle_call_subquery(cypher_executor *executor, cypher_query *query,
                         cypher_result *result, clause_flags flags)
{
    (void)flags;
    CYPHER_DEBUG("Executing CALL {} subquery");

    if (!query || !query->clauses) {
        set_result_error(result, "Invalid query in CALL subquery handler");
        return -1;
    }

    /* Find the CALL clause position */
    int call_pos = -1;
    cypher_call_subquery *call_node = NULL;
    for (int i = 0; i < query->clauses->count; i++) {
        if (query->clauses->items[i]->type == AST_NODE_CALL_SUBQUERY) {
            call_pos = i;
            call_node = (cypher_call_subquery*)query->clauses->items[i];
            break;
        }
    }

    if (call_pos < 0 || !call_node) {
        set_result_error(result, "CALL subquery handler: no CALL clause found");
        return -1;
    }

    /* Get the inner query from the CALL node */
    if (!call_node->branches || call_node->branches->count == 0) {
        set_result_error(result, "CALL subquery has no inner query");
        return -1;
    }

    ast_node *inner_ast = call_node->branches->items[0];

    /*
     * Case 1: Standalone CALL with no outer MATCH
     * For example: CALL { MATCH (n) RETURN n }
     */
    if (call_pos == 0 && query->clauses->count == 1) {
        CYPHER_DEBUG("Standalone CALL — dispatching inner query directly");
        cypher_result *inner_result = cypher_executor_execute_ast(executor, inner_ast);
        if (!inner_result) {
            set_result_error(result, "Failed to execute CALL subquery");
            return -1;
        }

        /* Copy inner result to outer result */
        result->success = inner_result->success;
        if (inner_result->error_message) {
            result->error_message = strdup(inner_result->error_message);
        }
        result->row_count = inner_result->row_count;
        result->column_count = inner_result->column_count;
        result->nodes_created = inner_result->nodes_created;
        result->nodes_deleted = inner_result->nodes_deleted;
        result->relationships_created = inner_result->relationships_created;
        result->relationships_deleted = inner_result->relationships_deleted;
        result->properties_set = inner_result->properties_set;

        /* Transfer data ownership */
        result->column_names = inner_result->column_names;
        inner_result->column_names = NULL;
        result->data = inner_result->data;
        inner_result->data = NULL;
        result->data_types = inner_result->data_types;
        inner_result->data_types = NULL;
        result->agtype_data = inner_result->agtype_data;
        inner_result->agtype_data = NULL;
        result->use_agtype = inner_result->use_agtype;

        cypher_result_free(inner_result);
        return result->success ? 0 : -1;
    }

    /*
     * Case 2: Outer MATCH + CALL (with or without post-CALL RETURN)
     * For example: MATCH (a) CALL { WITH a SET a.x = 1 }
     * For example: MATCH (a) CALL { WITH a MATCH (b) RETURN b } RETURN a, b
     */

    /* Check if there are pre-CALL MATCH clauses */
    bool has_outer_match = false;
    for (int i = 0; i < call_pos; i++) {
        if (query->clauses->items[i]->type == AST_NODE_MATCH) {
            has_outer_match = true;
            break;
        }
    }

    if (!has_outer_match) {
        /* No outer MATCH: execute the inner query directly. This handles
         * `CALL { ... } RETURN ...` (no outer context) */
        CYPHER_DEBUG("CALL without outer MATCH — executing inner directly");
        cypher_result *inner_result = cypher_executor_execute_ast(executor, inner_ast);
        if (!inner_result || !inner_result->success) {
            const char *err = (inner_result && inner_result->error_message) ?
                              inner_result->error_message : "Failed to execute CALL subquery";
            set_result_error(result, err);
            if (inner_result) cypher_result_free(inner_result);
            return -1;
        }
        result->success = true;
        result->nodes_created += inner_result->nodes_created;
        result->nodes_deleted += inner_result->nodes_deleted;
        result->relationships_created += inner_result->relationships_created;
        result->relationships_deleted += inner_result->relationships_deleted;
        result->properties_set += inner_result->properties_set;
        cypher_result_free(inner_result);
        return 0;
    }

    /*
     * Has an outer MATCH: transform the pre-CALL clauses to get the outer rows,
     * then execute the inner subquery per row.
     */
    CYPHER_DEBUG("CALL with outer MATCH at position %d", call_pos);

    /* Build a temporary query from pre-CALL clauses to get outer row data */
    cypher_transform_context *ctx = cypher_transform_create_context_ex(executor->db, false);
    if (!ctx) {
        set_result_error(result, "Failed to create transform context for outer query");
        return -1;
    }

    /* Transform pre-CALL MATCH clauses */
    for (int i = 0; i < call_pos; i++) {
        ast_node *clause = query->clauses->items[i];
        if (clause->type == AST_NODE_MATCH) {
            if (transform_match_clause(ctx, (cypher_match*)clause) < 0) {
                set_result_error(result, ctx->error_message ?
                                ctx->error_message : "Failed to transform outer MATCH");
                cypher_transform_free_context(ctx);
                return -1;
            }
        }
    }

    if (finalize_sql_generation(ctx) < 0) {
        set_result_error(result, "Failed to finalize outer query SQL");
        cypher_transform_free_context(ctx);
        return -1;
    }

    /* Replace SELECT * with SELECT of node variable IDs */
    char *select_pos = strstr(ctx->sql_buffer, "SELECT *");
    if (select_pos) {
        char *after_star = select_pos + strlen("SELECT *");
        char *rest = strdup(after_star);
        ctx->sql_size = select_pos + strlen("SELECT ") - ctx->sql_buffer;
        ctx->sql_buffer[ctx->sql_size] = '\0';

        bool first = true;
        int var_count = transform_var_count(ctx->var_ctx);
        for (int vi = 0; vi < var_count; vi++) {
            transform_var *var = transform_var_at(ctx->var_ctx, vi);
            if (var && (var->kind == VAR_KIND_NODE || var->kind == VAR_KIND_EDGE)) {
                if (!first) append_sql(ctx, ", ");
                append_sql(ctx, "%s.id AS \"%s%s\"", var->table_alias, var->name,
                           var->kind == VAR_KIND_EDGE ? "_eid" : "_id");
                first = false;
            }
        }
        if (first) {
            /* No node/edge variables: select 1 as a placeholder */
            append_sql(ctx, "1");
        }
        append_sql(ctx, " %s", rest);
        free(rest);
    }

    prepend_cte_to_sql(ctx);

    CYPHER_DEBUG("CALL outer query SQL: %s", ctx->sql_buffer);

    /* Prepare and execute outer query */
    sqlite3_stmt *outer_stmt;
    int rc = gql_prepare(executor->db, ctx->sql_buffer, -1, &outer_stmt, NULL);
    if (rc != SQLITE_OK) {
        set_result_error(result, "Failed to prepare outer query for CALL subquery");
        cypher_transform_free_context(ctx);
        return -1;
    }

    if (executor->params_json) {
        bind_params_from_json(outer_stmt, executor->params_json);
    }

    /* Iterate outer rows and execute inner subquery per row */
    int total_inner_rows = 0;
    result->success = true;

    /* Get the inner query and find its clauses */
    cypher_query *inner_query = NULL;
    if (inner_ast->type == AST_NODE_QUERY || inner_ast->type == AST_NODE_SINGLE_QUERY) {
        inner_query = (cypher_query*)inner_ast;
    }

    /* Check for inner RETURN clause and post-CALL RETURN to enable result accumulation */
    cypher_return *inner_return_clause = NULL;
    bool has_post_call_return = false;
    if (inner_query && inner_query->clauses) {
        for (int ci = 0; ci < inner_query->clauses->count; ci++) {
            if (inner_query->clauses->items[ci]->type == AST_NODE_RETURN) {
                inner_return_clause = (cypher_return*)inner_query->clauses->items[ci];
                break;
            }
        }
    }
    for (int i = call_pos + 1; i < query->clauses->count; i++) {
        if (query->clauses->items[i]->type == AST_NODE_RETURN) {
            has_post_call_return = true;
            break;
        }
    }

    /* Accumulator for combined outer+inner results */
    bool accumulating = (inner_return_clause != NULL && has_post_call_return);
    int accum_capacity = 16;
    int accum_count = 0;
    char ***accum_rows = accumulating ? calloc(accum_capacity, sizeof(char**)) : NULL;
    /* GQLITE-T-0373: per-cell SQLite types alongside accum_rows, so exported
     * numeric/boolean aliases keep their JSON type instead of rendering as
     * text. */
    int **accum_types = accumulating ? calloc(accum_capacity, sizeof(int*)) : NULL;
    int accum_col_count = 0;
    char **accum_col_names = NULL;

    /* T-0316 (E7): hoist the inner MATCH transform out of the loop over outer
     * rows. The inner MATCH AST is the same on every outer row, and its
     * transform produces id_sql that does not depend on the outer row. Compute
     * the id_sql string per AST_NODE_MATCH clause now. The inner loop only
     * prepares and steps it per row. */
    char **inner_match_sql = NULL;
    int inner_match_count = 0;
    if (inner_query && inner_query->clauses) {
        inner_match_sql = calloc(inner_query->clauses->count, sizeof(char*));
        if (inner_match_sql) {
            for (int ci = 0; ci < inner_query->clauses->count; ci++) {
                ast_node *c = inner_query->clauses->items[ci];
                if (!c || c->type != AST_NODE_MATCH) continue;
                cypher_match *im = (cypher_match*)c;
                cypher_transform_context *mctx = cypher_transform_create_context_ex(executor->db, false);
                if (!mctx) continue;
                if (transform_match_clause(mctx, im) == 0) {
                    sql_builder *sb = mctx->unified_builder;
                    int vcount = transform_var_count(mctx->var_ctx);
                    const char *from_s = sql_builder_get_from(sb);
                    const char *joins_s = sql_builder_get_joins(sb);
                    const char *where_s = sql_builder_get_where(sb);

                    char buf[4096]; size_t p = 0;
                    p += snprintf(buf + p, sizeof(buf) - p, "SELECT ");
                    bool first = true;
                    for (int vi = 0; vi < vcount; vi++) {
                        transform_var *tv = transform_var_at(mctx->var_ctx, vi);
                        if (tv && (tv->kind == VAR_KIND_NODE || tv->kind == VAR_KIND_EDGE)) {
                            if (!first) p += snprintf(buf + p, sizeof(buf) - p, ", ");
                            p += snprintf(buf + p, sizeof(buf) - p,
                                          "%s.id AS \"%s%s\"", tv->table_alias, tv->name,
                                          tv->kind == VAR_KIND_EDGE ? "_eid" : "_id");
                            first = false;
                        }
                    }
                    if (!first) {
                        if (from_s && from_s[0])
                            p += snprintf(buf + p, sizeof(buf) - p, " FROM %s", from_s);
                        if (joins_s && joins_s[0])
                            p += snprintf(buf + p, sizeof(buf) - p, " %s", joins_s);
                        if (where_s && where_s[0])
                            p += snprintf(buf + p, sizeof(buf) - p, " WHERE %s", where_s);
                        inner_match_sql[ci] = strdup(buf);
                        inner_match_count++;
                    }
                }
                cypher_transform_free_context(mctx);
            }
        }
    }

    while (sqlite3_step(outer_stmt) == SQLITE_ROW) {
        CYPHER_DEBUG("CALL: processing outer row");

        /* Build variable map from outer row columns (format: varname_id) */
        variable_map *var_map = create_variable_map();
        if (!var_map) {
            set_result_error(result, "Failed to create variable map for CALL");
            sqlite3_finalize(outer_stmt);
            cypher_transform_free_context(ctx);
            return -1;
        }

        int col_count = sqlite3_column_count(outer_stmt);
        for (int c = 0; c < col_count; c++) {
            const char *col_name = sqlite3_column_name(outer_stmt, c);
            if (col_name && sqlite3_column_type(outer_stmt, c) == SQLITE_INTEGER) {
                bind_exported_column(var_map, col_name, sqlite3_column_int(outer_stmt, c));
            }
        }

        /* Build a scoped variable map: only include variables listed in the
         * leading WITH clause (scope isolation per openCypher spec).
         * If there is no leading WITH, no outer variables are accessible. */
        variable_map *scoped_map = create_variable_map();
        if (!scoped_map) {
            free_variable_map(var_map);
            set_result_error(result, "Failed to create scoped variable map");
            sqlite3_finalize(outer_stmt);
            cypher_transform_free_context(ctx);
            return -1;
        }

        if (inner_query && inner_query->clauses && inner_query->clauses->count > 0 &&
            inner_query->clauses->items[0]->type == AST_NODE_WITH) {
            cypher_with *with = (cypher_with*)inner_query->clauses->items[0];
            /* WITH * imports every outer variable: it imported none, and
             * the outputs were not defined (GQLITE-T-0487). */
            if (with->pass_all) {
                for (int si = 0; si < var_map->count; si++) {
                    variable_mapping *m = &var_map->mappings[si];
                    if (m->type == VAR_MAP_TYPE_NODE) set_variable_node_id(scoped_map, m->variable, m->entity_id);
                    else set_variable_edge_id(scoped_map, m->variable, m->entity_id);
                }
            }
            if (with->items) {
                for (int wi = 0; wi < with->items->count; wi++) {
                    cypher_return_item *item = (cypher_return_item*)with->items->items[wi];
                    /* Simple identifier import: WITH a */
                    if (item->expr && item->expr->type == AST_NODE_IDENTIFIER) {
                        const char *name = ((cypher_identifier*)item->expr)->name;
                        const char *alias = item->alias ? item->alias : name;
                        if (is_variable_edge(var_map, name)) {
                            /* GQLITE-T-0373: edges were dropped here, so
                             * `CALL { WITH l RETURN l.w ... }` lost `l`. */
                            int edge_id = get_variable_edge_id(var_map, name);
                            set_variable_edge_id(scoped_map, alias, edge_id);
                            CYPHER_DEBUG("CALL WITH: imported '%s' as '%s' = edge %d",
                                         name, alias, edge_id);
                        } else {
                            int node_id = get_variable_node_id(var_map, name);
                            if (node_id >= 0) {
                                set_variable_node_id(scoped_map, alias, node_id);
                                CYPHER_DEBUG("CALL WITH: imported '%s' as '%s' = node %d",
                                             name, alias, node_id);
                            }
                        }
                    }
                    /* WITH expressions (for example, WITH a.name AS n) are not
                     * node IDs. They would need value-level binding, which is a
                     * future enhancement. For now, property expressions are
                     * skipped with a debug note. */
                    else if (item->expr) {
                        CYPHER_DEBUG("CALL WITH: skipping non-identifier expression (type %s)",
                                     ast_node_type_name(item->expr->type));
                    }
                }
            }
        }

        /* Execute inner subquery clauses with scoped variable bindings.
         * Skip the leading WITH clause (already processed above). */
        if (inner_query && inner_query->clauses) {
            for (int ci = 0; ci < inner_query->clauses->count; ci++) {
                ast_node *inner_clause = inner_query->clauses->items[ci];

                if (inner_clause->type == AST_NODE_WITH) {
                    /* Already processed above for scope building */
                    continue;
                }

                if (inner_clause->type == AST_NODE_SET) {
                    rc = execute_set_operations(executor, (cypher_set*)inner_clause,
                                                scoped_map, result);
                    if (rc < 0) {
                        free_variable_map(scoped_map);
                        free_variable_map(var_map);
                        sqlite3_finalize(outer_stmt);
                        cypher_transform_free_context(ctx);
                        return -1;
                    }
                } else if (inner_clause->type == AST_NODE_MERGE) {
                    rc = execute_merge_clause(executor, (cypher_merge*)inner_clause, result, scoped_map, NULL);
                    if (rc < 0) {
                        free_variable_map(scoped_map);
                        free_variable_map(var_map);
                        sqlite3_finalize(outer_stmt);
                        cypher_transform_free_context(ctx);
                        return -1;
                    }
                } else if (inner_clause->type == AST_NODE_CREATE) {
                    rc = execute_create_clause(executor, (cypher_create*)inner_clause, result);
                    if (rc < 0) {
                        free_variable_map(scoped_map);
                        free_variable_map(var_map);
                        sqlite3_finalize(outer_stmt);
                        cypher_transform_free_context(ctx);
                        return -1;
                    }
                } else if (inner_clause->type == AST_NODE_MATCH) {
                    /* T-0316: use the inner MATCH SQL that was built before the
                     * outer loop (before: per-row create match_ctx +
                     * transform_match_clause + build id_sql). The MATCH AST is
                     * the same across outer rows, and id_sql does not depend on
                     * the outer row. Prepare and step it per row to get the
                     * current matched IDs. A per-row SET/CREATE may have
                     * changed the DB state, so the prepared plan must be fresh. */
                    const char *id_sql = (inner_match_sql && ci < inner_query->clauses->count) ? inner_match_sql[ci] : NULL;
                    if (id_sql) {
                        CYPHER_DEBUG("CALL inner MATCH SQL (hoisted): %s", id_sql);
                        sqlite3_stmt *match_stmt;
                        if (gql_prepare(executor->db, id_sql, -1, &match_stmt, NULL) == SQLITE_OK) {
                                if (executor->params_json) {
                                    bind_params_from_json(match_stmt, executor->params_json);
                                }
                                while (sqlite3_step(match_stmt) == SQLITE_ROW) {
                                    int mcols = sqlite3_column_count(match_stmt);
                                    for (int mc = 0; mc < mcols; mc++) {
                                        const char *cname = sqlite3_column_name(match_stmt, mc);
                                        if (cname && sqlite3_column_type(match_stmt, mc) == SQLITE_INTEGER) {
                                            bind_exported_column(scoped_map, cname, sqlite3_column_int(match_stmt, mc));
                                        }
                                    }
                                    /* Execute all post-MATCH clauses for this row */
                                    for (int cj = ci + 1; cj < inner_query->clauses->count; cj++) {
                                        ast_node *post_clause = inner_query->clauses->items[cj];
                                        if (post_clause->type == AST_NODE_SET) {
                                            rc = execute_set_operations(executor, (cypher_set*)post_clause,
                                                                       scoped_map, result);
                                        } else if (post_clause->type == AST_NODE_MERGE) {
                                            rc = execute_merge_clause(executor, (cypher_merge*)post_clause, result, scoped_map, NULL);
                                        } else if (post_clause->type == AST_NODE_CREATE) {
                                            rc = execute_create_clause(executor, (cypher_create*)post_clause, result);
                                        }
                                        if (rc < 0) break;
                                    }
                                    if (rc < 0) break;
                                }
                                sqlite3_finalize(match_stmt);
                            }
                    }
                    /* All post-MATCH clauses handled inside the while loop */
                    break;
                } else if (inner_clause->type == AST_NODE_RETURN) {
                    /* RETURN in the inner query: handled after the loop, in the
                     * post-CALL return path */
                    continue;
                } else {
                    CYPHER_DEBUG("CALL: skipping unsupported inner clause type %s",
                                ast_node_type_name(inner_clause->type));
                }
            }
        } else if (inner_ast->type == AST_NODE_UNION) {
            /* The inner query is a UNION: execute each branch with scoped
             * bindings. Walk the UNION tree: left may be another UNION or a
             * query, right is always a single query. */
            ast_node *union_branches[32]; /* max 32 branches */
            int branch_count = 0;

            /* Flatten UNION tree into branch array */
            ast_node *cur = inner_ast;
            while (cur && cur->type == AST_NODE_UNION && branch_count < 31) {
                cypher_union *u = (cypher_union*)cur;
                union_branches[branch_count++] = u->right;
                cur = u->left;
            }
            if (cur && branch_count < 32) {
                union_branches[branch_count++] = cur;
            }

            /* Execute branches in reverse order (left-to-right) */
            for (int bi = branch_count - 1; bi >= 0; bi--) {
                ast_node *branch = union_branches[bi];
                if (branch->type == AST_NODE_QUERY || branch->type == AST_NODE_SINGLE_QUERY) {
                    cypher_query *bq = (cypher_query*)branch;
                    /* Build scoped map for this branch's WITH */
                    variable_map *branch_scope = create_variable_map();
                    if (branch_scope && bq->clauses && bq->clauses->count > 0 &&
                        bq->clauses->items[0]->type == AST_NODE_WITH) {
                        cypher_with *with = (cypher_with*)bq->clauses->items[0];
                        if (with->items) {
                            for (int wi = 0; wi < with->items->count; wi++) {
                                cypher_return_item *item = (cypher_return_item*)with->items->items[wi];
                                if (item->expr && item->expr->type == AST_NODE_IDENTIFIER) {
                                    const char *name = ((cypher_identifier*)item->expr)->name;
                                    int node_id = get_variable_node_id(var_map, name);
                                    if (node_id >= 0) {
                                        const char *alias = item->alias ? item->alias : name;
                                        set_variable_node_id(branch_scope, alias, node_id);
                                    }
                                }
                            }
                        }
                    }

                    /* Execute branch clauses (skip WITH) */
                    for (int ci = 0; ci < bq->clauses->count; ci++) {
                        ast_node *bc = bq->clauses->items[ci];
                        if (bc->type == AST_NODE_WITH) continue;
                        if (bc->type == AST_NODE_SET) {
                            execute_set_operations(executor, (cypher_set*)bc, branch_scope, result);
                        } else if (bc->type == AST_NODE_MERGE) {
                            execute_merge_clause(executor, (cypher_merge*)bc, result, NULL, NULL);
                        } else if (bc->type == AST_NODE_CREATE) {
                            execute_create_clause(executor, (cypher_create*)bc, result);
                        }
                    }
                    free_variable_map(branch_scope);
                }
            }
        } else {
            /* Unknown inner type: try direct dispatch */
            cypher_result *inner_result = cypher_executor_execute_ast(executor, inner_ast);
            if (inner_result) {
                result->nodes_created += inner_result->nodes_created;
                result->properties_set += inner_result->properties_set;
                total_inner_rows += inner_result->row_count;
                cypher_result_free(inner_result);
            }
        }

        /* Execute inner RETURN and accumulate results if needed */
        if (accumulating && inner_return_clause && inner_return_clause->items) {
            cypher_return *post_ret = NULL;
            for (int i = call_pos + 1; i < query->clauses->count; i++) {
                if (query->clauses->items[i]->type == AST_NODE_RETURN) {
                    post_ret = (cypher_return*)query->clauses->items[i];
                    break;
                }
            }

            if (post_ret && post_ret->items) {
                /* Evaluate inner RETURN items by building a single SQL query
                 * that resolves all expressions against the scoped variables. */
                sqlite3_str *inner_str = sqlite3_str_new(executor->db);
                sqlite3_str_appendall(inner_str, "SELECT ");

                cypher_transform_context *ret_ctx = cypher_transform_create_context_ex(executor->db, false);
                if (ret_ctx) {
                    /* Register scoped_map variables with unique aliases */
                    for (int si = 0; si < scoped_map->count; si++) {
                        variable_mapping *m = &scoped_map->mappings[si];
                        char var_alias[64];
                        snprintf(var_alias, sizeof(var_alias), "_cv_%d", si);
                        if (m->type == VAR_MAP_TYPE_NODE) {
                            transform_var_register_node(ret_ctx->var_ctx, m->variable, var_alias, NULL);
                        } else {
                            transform_var_register_edge(ret_ctx->var_ctx, m->variable, var_alias, NULL);
                        }
                        transform_var_set_bound(ret_ctx->var_ctx, m->variable, true);
                    }

                    /* Build the SELECT expressions for the inner RETURN items,
                     * then one hidden tag column per item. Text carries no
                     * subtype, and a boolean comparison is 1/0. So the outputs
                     * came back as "true", 1 or a re-read JSON string
                     * (GQLITE-T-0482, GQLITE-A-0007). */
                    bool inner_ok = true;
                    sqlite3_str *tag_str = sqlite3_str_new(executor->db);
                    for (int ri = 0; ri < inner_return_clause->items->count; ri++) {
                        cypher_return_item *ret_item = (cypher_return_item*)inner_return_clause->items->items[ri];
                        if (ri > 0) sqlite3_str_appendf(inner_str, ", ");

                        /* GQLITE-T-0374: capture into a heap buffer.
                         * ctx->sql_buffer used to point at a 2 KiB stack array.
                         * For an expression with longer SQL (size() emits a
                         * long CASE), append_sql did a realloc/overrun of a
                         * stack pointer and the process aborted. */
                        char *expr_sql = cypher_transform_capture_expression(ret_ctx, ret_item->expr);
                        if (expr_sql && expr_sql[0]) {
                            const char *col_name = ret_item->alias ? ret_item->alias : expr_sql;
                            sqlite3_str_appendf(inner_str, "%s AS \"%w\"",
                                             expr_sql, col_name);
                            char *tag = cypher_expr_tag_sql(ret_ctx, ret_item->expr, expr_sql);
                            sqlite3_str_appendf(tag_str, ", %s AS \"__gqlt_%d\"", tag ? tag : "NULL", ri);
                            free(tag);
                        } else {
                            inner_ok = false;
                        }
                        free(expr_sql);
                    }
                    {
                        char *tags = sqlite3_str_finish(tag_str);
                        if (tags) sqlite3_str_appendall(inner_str, tags);
                        sqlite3_free(tags);
                    }

                    /* Build FROM/WHERE to pin variables to exact entity IDs.
                     * GQLITE-T-0373: one FROM ... CROSS JOIN chain and a
                     * trailing WHERE. The old form emitted WHERE before the
                     * second JOIN, a syntax error whenever two or more
                     * variables were imported (`WITH a, l`). */
                    if (inner_ok && scoped_map->count > 0) {
                        sqlite3_str *from_s = sqlite3_str_new(executor->db);
                        sqlite3_str *where_s = sqlite3_str_new(executor->db);
                        for (int si = 0; si < scoped_map->count; si++) {
                            variable_mapping *m = &scoped_map->mappings[si];
                            char var_alias[64];
                            snprintf(var_alias, sizeof(var_alias), "_cv_%d", si);
                            const char *table = m->type == VAR_MAP_TYPE_NODE ? "nodes" : "edges";
                            sqlite3_str_appendf(from_s, "%s%s AS %s",
                                                sqlite3_str_length(from_s) ? " CROSS JOIN " : " FROM ",
                                                table, var_alias);
                            sqlite3_str_appendf(where_s, "%s%s.id = %d",
                                                sqlite3_str_length(where_s) ? " AND " : " WHERE ",
                                                var_alias, m->entity_id);
                        }
                        char *from_sql = sqlite3_str_finish(from_s);
                        char *where_sql = sqlite3_str_finish(where_s);
                        if (from_sql) sqlite3_str_appendall(inner_str, from_sql);
                        if (where_sql) sqlite3_str_appendall(inner_str, where_sql);
                        sqlite3_free(from_sql);
                        sqlite3_free(where_sql);
                    }

                    cypher_transform_free_context(ret_ctx);
                    char *inner_sql = sqlite3_str_finish(inner_str);
                    if (!inner_sql) inner_ok = false;

                    /* Store the inner RETURN pairs of name and value */
                    int inner_col_count = 0;
                    char **inner_col_names_local = NULL;
                    char **inner_col_values = NULL;
                    int *inner_col_types = NULL;

                    if (inner_ok) {
                        CYPHER_DEBUG("CALL inner RETURN SQL: %s", inner_sql);
                        sqlite3_stmt *inner_stmt;
                        if (gql_prepare(executor->db, inner_sql, -1, &inner_stmt, NULL) == SQLITE_OK) {
                            if (executor->params_json) {
                                bind_params_from_json(inner_stmt, executor->params_json);
                            }
                            if (sqlite3_step(inner_stmt) == SQLITE_ROW) {
                                int inner_total = sqlite3_column_count(inner_stmt);
                                inner_col_count = inner_return_clause->items->count;
                                if (inner_col_count > inner_total) inner_col_count = inner_total;
                                inner_col_values = calloc(inner_col_count, sizeof(char*));
                                inner_col_names_local = calloc(inner_col_count, sizeof(char*));
                                inner_col_types = calloc(inner_col_count, sizeof(int));
                                for (int ic = 0; ic < inner_col_count; ic++) {
                                    const char *cn = sqlite3_column_name(inner_stmt, ic);
                                    if (inner_col_types) inner_col_types[ic] = gql_result_cell_type(inner_stmt, ic, inner_col_count);
                                    const char *cv = (const char*)sqlite3_column_text(inner_stmt, ic);
                                    inner_col_names_local[ic] = cn ? strdup(cn) : strdup("");
                                    inner_col_values[ic] = cv ? strdup(cv) : NULL;
                                }
                            }
                            sqlite3_finalize(inner_stmt);
                        }
                    }
                    sqlite3_free(inner_sql);

                    /* Build combined row for post-CALL RETURN */
                    if (inner_col_values) {
                        int total_cols = post_ret->items->count;

                        if (accum_col_names == NULL) {
                            accum_col_count = total_cols;
                            accum_col_names = calloc(total_cols, sizeof(char*));
                            for (int pi = 0; pi < total_cols; pi++) {
                                cypher_return_item *item = (cypher_return_item*)post_ret->items->items[pi];
                                if (item->alias) {
                                    accum_col_names[pi] = strdup(item->alias);
                                } else if (item->expr->type == AST_NODE_IDENTIFIER) {
                                    accum_col_names[pi] = strdup(((cypher_identifier*)item->expr)->name);
                                } else if (item->expr->type == AST_NODE_PROPERTY) {
                                    cypher_property *p = (cypher_property*)item->expr;
                                    cypher_identifier *base = (cypher_identifier*)p->expr;
                                    char col_buf[256];
                                    snprintf(col_buf, sizeof(col_buf), "%s.%s", base->name, p->property_name);
                                    accum_col_names[pi] = strdup(col_buf);
                                } else {
                                    accum_col_names[pi] = strdup("?column?");
                                }
                            }
                        }

                        char **row = calloc(total_cols, sizeof(char*));
                        int *row_types = calloc(total_cols, sizeof(int));
                        for (int pi = 0; pi < total_cols; pi++) {
                            cypher_return_item *item = (cypher_return_item*)post_ret->items->items[pi];
                            bool resolved = false;

                            /* Check inner RETURN columns first */
                            if (item->expr->type == AST_NODE_IDENTIFIER) {
                                const char *ref = ((cypher_identifier*)item->expr)->name;
                                for (int ic = 0; ic < inner_col_count; ic++) {
                                    if (inner_col_names_local[ic] && strcmp(inner_col_names_local[ic], ref) == 0) {
                                        row[pi] = inner_col_values[ic] ? strdup(inner_col_values[ic]) : NULL;
                                        if (row_types && inner_col_types) row_types[pi] = inner_col_types[ic];
                                        resolved = true;
                                        break;
                                    }
                                }
                            }

                            /* Evaluate outer expressions via SQL */
                            if (!resolved) {
                                cypher_transform_context *eval_ctx = cypher_transform_create_context_ex(executor->db, false);
                                if (eval_ctx) {
                                    for (int si = 0; si < var_map->count; si++) {
                                        variable_mapping *m = &var_map->mappings[si];
                                        char va[64];
                                        snprintf(va, sizeof(va), "_ov_%d", si);
                                        if (m->type == VAR_MAP_TYPE_NODE)
                                            transform_var_register_node(eval_ctx->var_ctx, m->variable, va, NULL);
                                        else
                                            transform_var_register_edge(eval_ctx->var_ctx, m->variable, va, NULL);
                                        transform_var_set_bound(eval_ctx->var_ctx, m->variable, true);
                                    }
                                    /* T-0301: the inner RETURN's exported
                                     * aliases are visible to post-CALL
                                     * expressions as columns of the one-row
                                     * derived table `_ci` built below. */
                                    for (int ic = 0; ic < inner_col_count; ic++) {
                                        const char *cn = inner_col_names_local[ic];
                                        if (!cn || transform_var_lookup(eval_ctx->var_ctx, cn)) continue;
                                        char src[320];
                                        snprintf(src, sizeof(src), "_ci.\"%s\"", cn);
                                        transform_var_register_projected(eval_ctx->var_ctx, cn, src);
                                        transform_var_set_bound(eval_ctx->var_ctx, cn, true);
                                    }

                                    sqlite3_str *eval_str = sqlite3_str_new(executor->db);
                                    sqlite3_str_appendall(eval_str, "SELECT ");

                                    char *sb = eval_ctx->sql_buffer;
                                    int ss = eval_ctx->sql_size;
                                    int sc = eval_ctx->sql_capacity;
                                    /* Heap scratch: append_sql may realloc it */
                                    char *tb = calloc(1, 1024);
                                    eval_ctx->sql_buffer = tb;
                                    eval_ctx->sql_size = 0;
                                    eval_ctx->sql_capacity = tb ? 1024 : 0;

                                    if (tb && transform_expression(eval_ctx, item->expr) == 0 && eval_ctx->sql_size > 0) {
                                        sqlite3_str_appendall(eval_str, eval_ctx->sql_buffer);
                                        char *ev_sql = strdup(eval_ctx->sql_buffer);
                                        free(eval_ctx->sql_buffer);
                                        eval_ctx->sql_buffer = sb;
                                        eval_ctx->sql_size = ss;
                                        eval_ctx->sql_capacity = sc;
                                        /* The tag column: a comparison is 1/0 without it
                                         * (GQLITE-T-0482). */
                                        char *ev_tag = ev_sql ? cypher_expr_tag_sql(eval_ctx, item->expr, ev_sql) : NULL;
                                        sqlite3_str_appendf(eval_str, ", %s", ev_tag ? ev_tag : "NULL");
                                        free(ev_tag);
                                        free(ev_sql);

                                        /* T-0301: every source goes in one FROM ... CROSS
                                         * JOIN chain and every id constraint in a
                                         * trailing WHERE. The previous form emitted WHERE
                                         * before JOIN, a syntax error whenever the outer
                                         * scope held more than one variable (every
                                         * expression came back NULL). The exported inner
                                         * RETURN columns are in the chain as `_ci`. */
                                        sqlite3_str *from_str = sqlite3_str_new(executor->db);
                                        sqlite3_str *where_str = sqlite3_str_new(executor->db);
                                        for (int si = 0; si < var_map->count; si++) {
                                            variable_mapping *m = &var_map->mappings[si];
                                            char va[64];
                                            snprintf(va, sizeof(va), "_ov_%d", si);
                                            const char *tbl = m->type == VAR_MAP_TYPE_NODE ? "nodes" : "edges";
                                            sqlite3_str_appendf(from_str, "%s%s AS %s",
                                                                sqlite3_str_length(from_str) ? " CROSS JOIN " : " FROM ",
                                                                tbl, va);
                                            sqlite3_str_appendf(where_str, "%s%s.id = %d",
                                                                sqlite3_str_length(where_str) ? " AND " : " WHERE ",
                                                                va, m->entity_id);
                                        }
                                        if (inner_col_count > 0) {
                                            sqlite3_str_appendall(from_str,
                                                sqlite3_str_length(from_str) ? " CROSS JOIN (SELECT " : " FROM (SELECT ");
                                            for (int ic = 0; ic < inner_col_count; ic++) {
                                                const char *cv = inner_col_values[ic];
                                                const char *cn = inner_col_names_local[ic];
                                                if (ic > 0) sqlite3_str_appendall(from_str, ", ");
                                                if (!cv) sqlite3_str_appendall(from_str, "NULL");
                                                else if (call_value_is_numeric(cv)) sqlite3_str_appendall(from_str, cv);
                                                else sqlite3_str_appendf(from_str, "%Q", cv);
                                                if (cn) sqlite3_str_appendf(from_str, " AS \"%w\"", cn);
                                                else sqlite3_str_appendf(from_str, " AS \"_ci_%d\"", ic);
                                            }
                                            sqlite3_str_appendall(from_str, ") AS _ci");
                                        }
                                        char *from_sql = sqlite3_str_finish(from_str);
                                        char *where_sql = sqlite3_str_finish(where_str);
                                        if (from_sql) sqlite3_str_appendall(eval_str, from_sql);
                                        if (where_sql) sqlite3_str_appendall(eval_str, where_sql);
                                        sqlite3_free(from_sql);
                                        sqlite3_free(where_sql);

                                        char *eval_sql = sqlite3_str_finish(eval_str);
                                        sqlite3_stmt *ev;
                                        if (eval_sql && gql_prepare(executor->db, eval_sql, -1, &ev, NULL) == SQLITE_OK) {
                                            if (executor->params_json) {
                                                bind_params_from_json(ev, executor->params_json);
                                            }
                                            if (sqlite3_step(ev) == SQLITE_ROW) {
                                                const char *val = (const char*)sqlite3_column_text(ev, 0);
                                                row[pi] = val ? strdup(val) : NULL;
                                                /* with its boolean / JSON subtype (GQLITE-T-0482) */
                                                if (row_types) row_types[pi] = gql_result_cell_type(ev, 0, 1);
                                            }
                                            sqlite3_finalize(ev);
                                        }
                                        sqlite3_free(eval_sql);
                                    } else {
                                        sqlite3_free(sqlite3_str_finish(eval_str));
                                        free(eval_ctx->sql_buffer);
                                        eval_ctx->sql_buffer = sb;
                                        eval_ctx->sql_size = ss;
                                        eval_ctx->sql_capacity = sc;
                                    }
                                    cypher_transform_free_context(eval_ctx);
                                }
                            }
                        }

                        if (accum_count >= accum_capacity) {
                            accum_capacity *= 2;
                            accum_rows = realloc(accum_rows, accum_capacity * sizeof(char**));
                            accum_types = realloc(accum_types, accum_capacity * sizeof(int*));
                        }
                        accum_rows[accum_count] = row;
                        if (accum_types) accum_types[accum_count] = row_types; else free(row_types);
                        accum_count++;

                        for (int ic = 0; ic < inner_col_count; ic++) {
                            free(inner_col_names_local[ic]);
                            free(inner_col_values[ic]);
                        }
                        free(inner_col_names_local);
                        free(inner_col_values);
                        free(inner_col_types);
                    }
                }
            }
        }

        free_variable_map(scoped_map);
        free_variable_map(var_map);
    }

    sqlite3_finalize(outer_stmt);
    cypher_transform_free_context(ctx);

    /* T-0316: free the hoisted inner MATCH SQL cache. */
    if (inner_match_sql) {
        if (inner_query && inner_query->clauses) {
            for (int ci = 0; ci < inner_query->clauses->count; ci++) {
                free(inner_match_sql[ci]);
            }
        }
        free(inner_match_sql);
    }

    CYPHER_DEBUG("CALL subquery complete: %d inner rows processed", total_inner_rows);

    /* Handle post-CALL RETURN clause if present */
    cypher_return *post_return = NULL;
    for (int i = call_pos + 1; i < query->clauses->count; i++) {
        if (query->clauses->items[i]->type == AST_NODE_RETURN) {
            post_return = (cypher_return*)query->clauses->items[i];
            break;
        }
    }

    /* If we accumulated inner+outer results, use them directly */
    if (accumulating && accum_count > 0 && accum_col_names) {
        result->column_count = accum_col_count;
        result->column_names = accum_col_names;
        result->row_count = accum_count;
        result->data = accum_rows;
        result->data_types = accum_types;
        result->success = true;
        return 0;
    }

    /* The outer rows reached no inner row: the result has no rows. The
     * fallback below re-runs the query without the CALL, where its outputs
     * are not defined: "`x` is not defined" over no rows (GQLITE-T-0487). */
    if (accumulating && accum_count == 0 && post_return) {
        free(accum_rows);
        free(accum_types);
        if (accum_col_names) {
            for (int i = 0; i < accum_col_count; i++) free(accum_col_names[i]);
            free(accum_col_names);
        }
        int nc = post_return->items ? post_return->items->count : 0;
        result->column_names = nc ? calloc((size_t)nc, sizeof(char *)) : NULL;
        result->column_count = result->column_names ? nc : 0;
        for (int pi = 0; pi < result->column_count; pi++) {
            cypher_return_item *item = (cypher_return_item *)post_return->items->items[pi];
            const char *name = item->alias ? item->alias
                : item->expr->type == AST_NODE_IDENTIFIER ? ((cypher_identifier *)item->expr)->name
                : "?column?";
            result->column_names[pi] = strdup(name);
        }
        result->row_count = 0;
        result->success = true;
        return 0;
    }

    /* Clean up accumulator if unused */
    if (accum_rows) {
        for (int i = 0; i < accum_count; i++) {
            if (accum_rows[i]) {
                for (int j = 0; j < accum_col_count; j++) free(accum_rows[i][j]);
                free(accum_rows[i]);
            }
        }
        free(accum_rows);
    }
    if (accum_types) {
        for (int i = 0; i < accum_count; i++) free(accum_types[i]);
        free(accum_types);
    }
    if (accum_col_names) {
        for (int i = 0; i < accum_col_count; i++) free(accum_col_names[i]);
        free(accum_col_names);
    }

    if (post_return) {
        /* Post-CALL RETURN: re-execute the outer query through the generic
         * transform pipeline, which can handle MATCH+RETURN. The CALL side
         * effects have already been applied above. Build a temporary query
         * without CALL. */
        ast_list *outer_clauses = ast_list_create();
        for (int i = 0; i < call_pos; i++) {
            ast_list_append(outer_clauses, query->clauses->items[i]);
        }
        for (int i = call_pos + 1; i < query->clauses->count; i++) {
            ast_list_append(outer_clauses, query->clauses->items[i]);
        }

        /* Temporarily swap clause list */
        ast_list *original_clauses = query->clauses;
        query->clauses = outer_clauses;

        int ret_rc = handle_generic_transform(executor, query, result, flags);

        /* Restore the original clause list and free the temporary one. Do not
         * free its items, because they are borrowed. */
        query->clauses = original_clauses;
        free(outer_clauses->items);
        free(outer_clauses);

        return ret_rc;
    }

    return 0;
}
