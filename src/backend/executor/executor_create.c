/*
 * CREATE Clause Execution
 * Handles CREATE clause and path pattern execution with variable tracking
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "executor/executor_internal.h"
#include "transform/transform_helpers.h"
#include "gql_thread_local.h"
#include "executor/cypher_executor.h"
#include "transform/cypher_transform.h"
#include "parser/cypher_debug.h"

/* Check if a list/map AST contains any function call (recursively). Used to
 * decide whether to fall back from pure AST-to-JSON serialization (which cannot
 * evaluate functions) to SQL-based evaluation. */
static bool ast_contains_function_call(ast_node *expr)
{
    if (!expr) return false;
    if (expr->type == AST_NODE_FUNCTION_CALL) return true;
    if (expr->type == AST_NODE_LIST) {
        cypher_list *l = (cypher_list*)expr;
        if (l->items) {
            for (int i = 0; i < l->items->count; i++) {
                if (ast_contains_function_call(l->items->items[i])) return true;
            }
        }
    }
    if (expr->type == AST_NODE_MAP) {
        cypher_map *m = (cypher_map*)expr;
        if (m->pairs) {
            for (int i = 0; i < m->pairs->count; i++) {
                cypher_map_pair *p = (cypher_map_pair*)m->pairs->items[i];
                if (ast_contains_function_call(p->value)) return true;
            }
        }
    }
    return false;
}

/* Does a list or map refer to anything but literals and function calls: a
 * variable, a property, a parameter, an operator? */
static bool ast_has_reference(ast_node *expr)
{
    if (!expr) return false;
    switch (expr->type) {
        case AST_NODE_LITERAL: return false;
        case AST_NODE_LIST: {
            cypher_list *l = (cypher_list*)expr;
            for (int i = 0; l->items && i < l->items->count; i++)
                if (ast_has_reference(l->items->items[i])) return true;
            return false;
        }
        case AST_NODE_MAP: {
            cypher_map *m = (cypher_map*)expr;
            for (int i = 0; m->pairs && i < m->pairs->count; i++)
                if (ast_has_reference(((cypher_map_pair*)m->pairs->items[i])->value)) return true;
            return false;
        }
        case AST_NODE_FUNCTION_CALL: {
            cypher_function_call *f = (cypher_function_call*)expr;
            for (int i = 0; f->args && i < f->args->count; i++)
                if (ast_has_reference(f->args->items[i])) return true;
            return false;
        }
        default: return true;
    }
}

static char* evaluate_expr_to_json(cypher_executor *executor, ast_node *expr);

/* The JSON of a list or map property value. One that refers to a variable
 * (a FOREACH or UNWIND value, an entity created earlier in the query) is
 * evaluated with them in scope: `FOREACH (i IN [1, 2] | CREATE ({k: [i, 1]}))`
 * stored [null, 1] (GQLITE-T-0526, found by the write-batching relation). */
static char *list_or_map_json(cypher_executor *executor, ast_node *value, variable_map *vm)
{
    if (ast_has_reference(value)) {
        variable_map *tmp = vm ? NULL : create_variable_map();
        property_type t = PROP_TYPE_TEXT;
        property_value pv;
        property_value_init(&pv);
        char *out = NULL;
        if (executor_eval_value(executor, value, vm ? vm : tmp, &t, &pv) == 0 &&
            (t == PROP_TYPE_JSON || t == PROP_TYPE_TEXT) && pv.as_str) {
            out = pv.as_str;
            pv.as_str = NULL;
        }
        property_value_free(&pv);
        if (tmp) free_variable_map(tmp);
        if (out) return out;
    }
    return ast_contains_function_call(value) ? evaluate_expr_to_json(executor, value)
                                             : serialize_ast_to_json(value);
}

/* Evaluate a list/map AST expression with the SQL transform pipeline. Returns a
 * JSON-text string that the caller must free. Used for list/map literals that
 * embed function calls (date(), datetime() and so on), which AST-only
 * serialization cannot evaluate. */
static char* evaluate_expr_to_json(cypher_executor *executor, ast_node *expr)
{
    cypher_transform_context *ctx = cypher_transform_create_context_ex(executor->db, false);
    if (!ctx) return NULL;

    append_sql(ctx, "SELECT ");
    if (transform_expression(ctx, expr) < 0) {
        cypher_transform_free_context(ctx);
        return NULL;
    }

    sqlite3_stmt *stmt;
    int rc = sqlite3_prepare_v2(executor->db, ctx->sql_buffer, -1, &stmt, NULL);
    cypher_transform_free_context(ctx);
    if (rc != SQLITE_OK) return NULL;

    char *result = NULL;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const char *val = (const char*)sqlite3_column_text(stmt, 0);
        if (val) result = strdup(val);
    }
    sqlite3_finalize(stmt);
    return result;
}

/* Helper function to execute a single path pattern with variable tracking */
int execute_path_pattern_with_variables(cypher_executor *executor, cypher_path *path,
                                             cypher_result *result, variable_map *var_map)
{
    if (!path || !path->elements) {
        return -1;
    }

    CYPHER_DEBUG("Executing path with %d elements", path->elements->count);

    int previous_node_id = -1;

    /* Process path elements: node, rel, node, rel, node, ... */
    for (int i = 0; i < path->elements->count; i++) {
        ast_node *element = path->elements->items[i];

        if (element->type == AST_NODE_NODE_PATTERN) {
            cypher_node_pattern *node_pattern = (cypher_node_pattern*)element;
            int node_id = -1;

            /* Check if this variable already exists */
            if (node_pattern->variable && var_map) {
                node_id = get_variable_node_id(var_map, node_pattern->variable);
                if (node_id >= 0) {
                    CYPHER_DEBUG("Reusing existing node %d for variable '%s'", node_id, node_pattern->variable);
                }
            }

            /* Create new node if not found */
            if (node_id < 0) {
                node_id = cypher_schema_create_node(executor->schema_mgr);
                if (node_id < 0) {
                    set_result_error(result, "Failed to create node");
                    return -1;
                }

                result->nodes_created++;
                CYPHER_DEBUG("Created new node %d", node_id);

                /* Store variable mapping if present */
                if (node_pattern->variable && var_map) {
                    set_variable_node_id(var_map, node_pattern->variable, node_id);
                    CYPHER_DEBUG("Mapped variable '%s' to node %d", node_pattern->variable, node_id);
                }

                /* Handle node labels and properties for new nodes (supports multiple labels) */
                if (has_labels(node_pattern)) {
                    for (int li = 0; li < node_pattern->labels->count; li++) {
                        const char *label = get_label_string(node_pattern->labels->items[li]);
                        if (label && cypher_schema_add_node_label(executor->schema_mgr, node_id, label) == 0) {
                            CYPHER_DEBUG("Added label '%s' to node %d", label, node_id);
                        }
                    }
                }

                /* Process node properties if present */
                if (node_pattern->properties && node_pattern->properties->type == AST_NODE_MAP) {
                    cypher_map *map = (cypher_map*)node_pattern->properties;
                    if (map->pairs) {
                        for (int j = 0; j < map->pairs->count; j++) {
                            cypher_map_pair *pair = (cypher_map_pair*)map->pairs->items[j];
                            if (pair->key && pair->value) {
                                /* Determine property type and value */
                                property_type prop_type = PROP_TYPE_TEXT;
                                const void *prop_value = NULL;

                                /* #124: `row.key` where row is an UNWIND/FOREACH map */
                                if (g_foreach_ctx && pair->value->type == AST_NODE_PROPERTY) {
                                    property_value fm_pv;
                                    property_value_init(&fm_pv);
                                    int fm = foreach_map_property(executor->db, g_foreach_ctx, pair->value, &prop_type, &fm_pv);
                                    if (fm != -1) {
                                        if (fm == 0 && cypher_schema_set_node_property_ex(executor->schema_mgr, node_id, pair->key, prop_type, property_value_ptr(prop_type, &fm_pv), true) == 0) {
                                            result->properties_set++;
                                        }
                                        property_value_free(&fm_pv);
                                        continue;
                                    }
                                }

                                if (pair->value->type == AST_NODE_LITERAL) {
                                    cypher_literal *lit = (cypher_literal*)pair->value;
                                    switch (lit->literal_type) {
                                        case LITERAL_STRING:
                                            prop_type = PROP_TYPE_TEXT;
                                            prop_value = lit->value.string;
                                            break;
                                        case LITERAL_INTEGER:
                                            prop_type = PROP_TYPE_INTEGER;
                                            prop_value = &lit->value.integer;
                                            break;
                                        case LITERAL_DECIMAL:
                                            prop_type = PROP_TYPE_REAL;
                                            prop_value = &lit->value.decimal;
                                            break;
                                        case LITERAL_BOOLEAN:
                                            prop_type = PROP_TYPE_BOOLEAN;
                                            prop_value = &lit->value.boolean;
                                            break;
                                        case LITERAL_NULL:
                                            /* Skip null properties for now */
                                            continue;
                                    }
                                } else if (pair->value->type == AST_NODE_MAP || pair->value->type == AST_NODE_LIST) {
                                    /* Map or list literal. If it embeds function
                                     * calls (for example [date(...), date(...)]),
                                     * evaluate it with SQL so temporals get their
                                     * string forms. Otherwise the pure AST-to-JSON
                                     * path handles literals. */
                                    char *json_str = list_or_map_json(executor, pair->value, var_map);
                                    if (json_str) {
                                        if (cypher_schema_set_node_property_ex(executor->schema_mgr, node_id, pair->key, PROP_TYPE_JSON, json_str, true) == 0) {
                                            result->properties_set++;
                                            CYPHER_DEBUG("Set JSON property '%s' on node %d", pair->key, node_id);
                                        }
                                        free(json_str);
                                    }
                                    continue;
                                } else if (pair->value->type == AST_NODE_PARAMETER && executor->params_json) {
                                    /* Handle parameter substitution */
                                    cypher_parameter *param = (cypher_parameter*)pair->value;
                                    property_value pv;
                                    property_value_init(&pv);
                                    static GQL_THREAD_LOCAL int64_t int_buf;
                                    static GQL_THREAD_LOCAL double real_buf;
                                    static GQL_THREAD_LOCAL int bool_buf;

                                    int rc = get_param_value(executor->params_json, param->name, &prop_type, &pv);
                                    if (rc == -2) {
                                        /* null parameter: skip */
                                        property_value_free(&pv);
                                        continue;
                                    } else if (rc == 0) {
                                        /* Set prop_value based on type returned */
                                        if (prop_type == PROP_TYPE_TEXT) {
                                            prop_value = pv.as_str;
                                        } else if (prop_type == PROP_TYPE_INTEGER) {
                                            int_buf = pv.as_int;
                                            prop_value = &int_buf;
                                        } else if (prop_type == PROP_TYPE_REAL) {
                                            real_buf = pv.as_real;
                                            prop_value = &real_buf;
                                        } else if (prop_type == PROP_TYPE_BOOLEAN) {
                                            bool_buf = pv.as_bool;
                                            prop_value = &bool_buf;
                                        } else if (prop_type == PROP_TYPE_JSON) {
                                            prop_value = pv.as_str;
                                        }
                                    } else {
                                        CYPHER_DEBUG("Parameter '%s' not found in params_json", param->name);
                                        property_value_free(&pv);
                                        continue;
                                    }
                                } else if (pair->value->type == AST_NODE_IDENTIFIER && g_foreach_ctx) {
                                    /* Check if this is a foreach variable reference */
                                    cypher_identifier *id = (cypher_identifier*)pair->value;
                                    foreach_binding *binding = get_foreach_binding(g_foreach_ctx, id->name);
                                    if (binding) {
                                        switch (binding->literal_type) {
                                            case LITERAL_STRING:
                                                prop_type = binding->is_json ? PROP_TYPE_JSON : PROP_TYPE_TEXT;
                                                prop_value = binding->value.string;
                                                break;
                                            case LITERAL_INTEGER:
                                                prop_type = PROP_TYPE_INTEGER;
                                                prop_value = &binding->value.integer;
                                                break;
                                            case LITERAL_DECIMAL:
                                                prop_type = PROP_TYPE_REAL;
                                                prop_value = &binding->value.decimal;
                                                break;
                                            case LITERAL_BOOLEAN:
                                                prop_type = PROP_TYPE_BOOLEAN;
                                                prop_value = &binding->value.boolean;
                                                break;
                                            default:
                                                continue;
                                        }
                                    }
                                } else if (pair->value->type == AST_NODE_PROPERTY &&
                                           ((cypher_property *)pair->value)->expr &&
                                           ((cypher_property *)pair->value)->expr->type == AST_NODE_IDENTIFIER) {
                                    /* A property of another base (`{x: 2}.x`) takes
                                     * the general evaluation below. It was dropped
                                     * here (GQLITE-T-0438).
                                     *
                                     * T-0322: a variable reference between patterns
                                     * in CREATE, for example
                                     * `CREATE (a:End {id: 0}), (:Begin {num: a.id})`.
                                     * An EARLIER pattern in this CREATE binds the
                                     * base variable. Look up its entity_id in
                                     * var_map, then fetch the requested property
                                     * value from the database. */
                                    cypher_property *prop_ref = (cypher_property *)pair->value;
                                    const char *base_var = NULL;
                                    if (prop_ref->expr &&
                                        prop_ref->expr->type == AST_NODE_IDENTIFIER) {
                                        base_var = ((cypher_identifier *)prop_ref->expr)->name;
                                    }
                                    if (base_var && prop_ref->property_name && var_map) {
                                        int base_node_id = get_variable_node_id(var_map, base_var);
                                        int base_edge_id = (base_node_id < 0)
                                                              ? get_variable_edge_id(var_map, base_var)
                                                              : -1;
                                        bool is_edge = (base_edge_id >= 0);
                                        int entity_id = is_edge ? base_edge_id : base_node_id;
                                        if (entity_id >= 0) {
                                            const char *id_col = is_edge ? "edge_id" : "node_id";
                                            /* GQLITE-T-0407: lists too (the JSON
                                             * tables were not probed). */
                                            const char *node_t[] = {"node_props_int",
                                                "node_props_real", "node_props_text",
                                                "node_props_bool", "node_props_json", NULL};
                                            const char *edge_t[] = {"edge_props_int",
                                                "edge_props_real", "edge_props_text",
                                                "edge_props_bool", "edge_props_json", NULL};
                                            const char **tables = is_edge ? edge_t : node_t;
                                            static GQL_THREAD_LOCAL int64_t int_buf;
                                            static GQL_THREAD_LOCAL double real_buf;
                                            static GQL_THREAD_LOCAL int bool_buf;
                                            /* Text of any length (a 256-byte buffer
                                             * cut longer strings). */
                                            static GQL_THREAD_LOCAL char *text_buf = NULL;
                                            bool found = false;
                                            for (int t = 0; tables[t] && !found; t++) {
                                                char sql[512];
                                                snprintf(sql, sizeof(sql),
                                                    "SELECT value FROM %s WHERE %s = %d AND "
                                                    "key_id = (SELECT id FROM property_keys WHERE key = ?)",
                                                    tables[t], id_col, entity_id);
                                                sqlite3_stmt *stmt;
                                                if (sqlite3_prepare_v2(executor->db, sql, -1, &stmt, NULL) == SQLITE_OK) {
                                                    sqlite3_bind_text(stmt, 1, prop_ref->property_name, -1, SQLITE_STATIC);
                                                    if (sqlite3_step(stmt) == SQLITE_ROW) {
                                                        int st = sqlite3_column_type(stmt, 0);
                                                        if (st == SQLITE_INTEGER) {
                                                            if (strstr(tables[t], "_bool")) {
                                                                bool_buf = sqlite3_column_int(stmt, 0);
                                                                prop_type = PROP_TYPE_BOOLEAN;
                                                                prop_value = &bool_buf;
                                                            } else {
                                                                int_buf = sqlite3_column_int64(stmt, 0);
                                                                prop_type = PROP_TYPE_INTEGER;
                                                                prop_value = &int_buf;
                                                            }
                                                            found = true;
                                                        } else if (st == SQLITE_FLOAT) {
                                                            real_buf = sqlite3_column_double(stmt, 0);
                                                            prop_type = PROP_TYPE_REAL;
                                                            prop_value = &real_buf;
                                                            found = true;
                                                        } else if (st == SQLITE_TEXT) {
                                                            const unsigned char *v = sqlite3_column_text(stmt, 0);
                                                            if (v) {
                                                                free(text_buf);
                                                                text_buf = strdup((const char *)v);
                                                                prop_type = strstr(tables[t], "_json")
                                                                            ? PROP_TYPE_JSON : PROP_TYPE_TEXT;
                                                                prop_value = text_buf;
                                                                found = text_buf != NULL;
                                                            }
                                                        }
                                                    }
                                                    sqlite3_finalize(stmt);
                                                }
                                            }
                                        }
                                    }
                                } else if (pair->value->type == AST_NODE_FUNCTION_CALL) {
                                    cypher_function_call *func = (cypher_function_call*)pair->value;
                                    property_value func_pv;
                                    property_value_init(&func_pv);
                                    int rc = var_map ? executor_eval_value(executor, (ast_node *)func, var_map, &prop_type, &func_pv)
                                                     : evaluate_function_call_via_sqlite(executor, func, &prop_type, &func_pv);
                                    /* toBoolean() and other boolean functions give 1/0 (GQLITE-T-0408). */
                                    if (rc == 0 && prop_type == PROP_TYPE_INTEGER && ast_is_boolean_expr((ast_node *)func) &&
                                        (func_pv.as_int == 0 || func_pv.as_int == 1)) {
                                        int b = (int)func_pv.as_int;
                                        prop_type = PROP_TYPE_BOOLEAN;
                                        func_pv.as_bool = b;
                                    }
                                    if (rc == -2) {
                                        property_value_free(&func_pv);
                                        continue;
                                    } else if (rc == 0) {
                                        static GQL_THREAD_LOCAL int64_t func_int_buf;
                                        static GQL_THREAD_LOCAL double func_real_buf;
                                        static GQL_THREAD_LOCAL int func_bool_buf;
                                        if (prop_type == PROP_TYPE_TEXT || prop_type == PROP_TYPE_JSON) {
                                            if (cypher_schema_set_node_property_ex(executor->schema_mgr, node_id, pair->key, prop_type, func_pv.as_str, true) == 0) {
                                                result->properties_set++;
                                            }
                                            property_value_free(&func_pv);
                                            continue;
                                        } else if (prop_type == PROP_TYPE_INTEGER) {
                                            func_int_buf = func_pv.as_int;
                                            prop_value = &func_int_buf;
                                        } else if (prop_type == PROP_TYPE_REAL) {
                                            func_real_buf = func_pv.as_real;
                                            prop_value = &func_real_buf;
                                        } else if (prop_type == PROP_TYPE_BOOLEAN) {
                                            func_bool_buf = func_pv.as_bool;
                                            prop_value = &func_bool_buf;
                                        }
                                    }
                                    property_value_free(&func_pv);
                                } else {
                                    /* GQLITE-T-0339 (part 2): general expression (for
                                     * example `d.name + '0'` where d is a MATCH-bound
                                     * node). Evaluate it with executor_eval_value and
                                     * the current var_map, so property access and
                                     * arithmetic/concatenation resolve. */
                                    property_value gen_pv;
                                    property_value_init(&gen_pv);
                                    int erc = executor_eval_value(executor, pair->value, var_map, &prop_type, &gen_pv);
                                    if (erc == 0) {
                                        static GQL_THREAD_LOCAL int64_t gen_int_buf;
                                        static GQL_THREAD_LOCAL double gen_real_buf;
                                        static GQL_THREAD_LOCAL int gen_bool_buf;
                                        if (prop_type == PROP_TYPE_TEXT || prop_type == PROP_TYPE_JSON) {
                                            if (cypher_schema_set_node_property_ex(executor->schema_mgr, node_id, pair->key, prop_type, gen_pv.as_str, true) == 0) {
                                                result->properties_set++;
                                            }
                                            property_value_free(&gen_pv);
                                            continue;
                                        } else if (prop_type == PROP_TYPE_INTEGER) {
                                            gen_int_buf = gen_pv.as_int;
                                            prop_value = &gen_int_buf;
                                        } else if (prop_type == PROP_TYPE_REAL) {
                                            gen_real_buf = gen_pv.as_real;
                                            prop_value = &gen_real_buf;
                                        } else if (prop_type == PROP_TYPE_BOOLEAN) {
                                            gen_bool_buf = gen_pv.as_bool;
                                            prop_value = &gen_bool_buf;
                                        }
                                    }
                                    property_value_free(&gen_pv);
                                }

                                if (prop_value) {
                                    if (cypher_schema_set_node_property_ex(executor->schema_mgr, node_id, pair->key, prop_type, prop_value, true) == 0) {
                                        result->properties_set++;
                                        CYPHER_DEBUG("Set property '%s' on node %d", pair->key, node_id);
                                    }
                                }
                            }
                        }
                    }
                }
            }

            previous_node_id = node_id;

        } else if (element->type == AST_NODE_REL_PATTERN) {
            /* Create a relationship: needs the next node */
            if (i + 1 >= path->elements->count) {
                set_result_error(result, "Incomplete relationship pattern");
                return -1;
            }

            ast_node *next_element = path->elements->items[i + 1];
            if (next_element->type != AST_NODE_NODE_PATTERN) {
                set_result_error(result, "Expected node after relationship");
                return -1;
            }

            /* Handle the target node (check for existing variable) */
            cypher_node_pattern *target_pattern = (cypher_node_pattern*)next_element;
            int target_node_id = -1;

            /* Check if target variable already exists */
            if (target_pattern->variable && var_map) {
                target_node_id = get_variable_node_id(var_map, target_pattern->variable);
                if (target_node_id >= 0) {
                    CYPHER_DEBUG("Reusing existing target node %d for variable '%s'", target_node_id, target_pattern->variable);
                }
            }

            /* Create target node if not found */
            if (target_node_id < 0) {
                target_node_id = cypher_schema_create_node(executor->schema_mgr);
                if (target_node_id < 0) {
                    set_result_error(result, "Failed to create target node");
                    return -1;
                }

                result->nodes_created++;
                CYPHER_DEBUG("Created new target node %d", target_node_id);

                /* Store target variable mapping if present */
                if (target_pattern->variable && var_map) {
                    set_variable_node_id(var_map, target_pattern->variable, target_node_id);
                    CYPHER_DEBUG("Mapped target variable '%s' to node %d", target_pattern->variable, target_node_id);
                }

                /* Handle target node labels and properties for new nodes
                 * (supports multiple labels) */
                if (has_labels(target_pattern)) {
                    for (int li = 0; li < target_pattern->labels->count; li++) {
                        const char *label = get_label_string(target_pattern->labels->items[li]);
                        if (label && cypher_schema_add_node_label(executor->schema_mgr, target_node_id, label) == 0) {
                            CYPHER_DEBUG("Added label '%s' to target node %d", label, target_node_id);
                        }
                    }
                }

                /* Process target node properties if present */
                if (target_pattern->properties && target_pattern->properties->type == AST_NODE_MAP) {
                    cypher_map *map = (cypher_map*)target_pattern->properties;
                    if (map->pairs) {
                        for (int j = 0; j < map->pairs->count; j++) {
                            cypher_map_pair *pair = (cypher_map_pair*)map->pairs->items[j];
                            if (pair->key && pair->value) {
                                /* Determine property type and value */
                                property_type prop_type = PROP_TYPE_TEXT;
                                const void *prop_value = NULL;

                                /* #124: `row.key` where row is an UNWIND/FOREACH map */
                                if (g_foreach_ctx && pair->value->type == AST_NODE_PROPERTY) {
                                    property_value fm_pv;
                                    property_value_init(&fm_pv);
                                    int fm = foreach_map_property(executor->db, g_foreach_ctx, pair->value, &prop_type, &fm_pv);
                                    if (fm != -1) {
                                        if (fm == 0 && cypher_schema_set_node_property_ex(executor->schema_mgr, target_node_id, pair->key, prop_type, property_value_ptr(prop_type, &fm_pv), true) == 0) {
                                            result->properties_set++;
                                        }
                                        property_value_free(&fm_pv);
                                        continue;
                                    }
                                }

                                if (pair->value->type == AST_NODE_LITERAL) {
                                    cypher_literal *lit = (cypher_literal*)pair->value;
                                    switch (lit->literal_type) {
                                        case LITERAL_STRING:
                                            prop_type = PROP_TYPE_TEXT;
                                            prop_value = lit->value.string;
                                            break;
                                        case LITERAL_INTEGER:
                                            prop_type = PROP_TYPE_INTEGER;
                                            prop_value = &lit->value.integer;
                                            break;
                                        case LITERAL_DECIMAL:
                                            prop_type = PROP_TYPE_REAL;
                                            prop_value = &lit->value.decimal;
                                            break;
                                        case LITERAL_BOOLEAN:
                                            prop_type = PROP_TYPE_BOOLEAN;
                                            prop_value = &lit->value.boolean;
                                            break;
                                        case LITERAL_NULL:
                                            /* Skip null properties for now */
                                            continue;
                                    }
                                } else if (pair->value->type == AST_NODE_MAP || pair->value->type == AST_NODE_LIST) {
                                    /* Map or list literal. If it embeds function
                                     * calls (for example [date(...), date(...)]),
                                     * evaluate it with SQL so temporals get their
                                     * string forms. Otherwise the pure AST-to-JSON
                                     * path handles literals. */
                                    char *json_str = list_or_map_json(executor, pair->value, var_map);
                                    if (json_str) {
                                        if (cypher_schema_set_node_property_ex(executor->schema_mgr, target_node_id, pair->key, PROP_TYPE_JSON, json_str, true) == 0) {
                                            result->properties_set++;
                                            CYPHER_DEBUG("Set JSON property '%s' on target node %d", pair->key, target_node_id);
                                        }
                                        free(json_str);
                                    }
                                    continue;
                                } else if (pair->value->type == AST_NODE_PARAMETER && executor->params_json) {
                                    /* Handle parameter substitution */
                                    cypher_parameter *param = (cypher_parameter*)pair->value;
                                    property_value pv2;
                                    property_value_init(&pv2);
                                    static GQL_THREAD_LOCAL int64_t int_buf2;
                                    static GQL_THREAD_LOCAL double real_buf2;
                                    static GQL_THREAD_LOCAL int bool_buf2;

                                    int rc = get_param_value(executor->params_json, param->name, &prop_type, &pv2);
                                    if (rc == -2) {
                                        property_value_free(&pv2);
                                        continue;
                                    } else if (rc == 0) {
                                        if (prop_type == PROP_TYPE_TEXT) {
                                            prop_value = pv2.as_str;
                                        } else if (prop_type == PROP_TYPE_INTEGER) {
                                            int_buf2 = pv2.as_int;
                                            prop_value = &int_buf2;
                                        } else if (prop_type == PROP_TYPE_REAL) {
                                            real_buf2 = pv2.as_real;
                                            prop_value = &real_buf2;
                                        } else if (prop_type == PROP_TYPE_BOOLEAN) {
                                            bool_buf2 = pv2.as_bool;
                                            prop_value = &bool_buf2;
                                        } else if (prop_type == PROP_TYPE_JSON) {
                                            prop_value = pv2.as_str;
                                        }
                                    } else {
                                        CYPHER_DEBUG("Parameter '%s' not found in params_json", param->name);
                                        property_value_free(&pv2);
                                        continue;
                                    }
                                } else if (pair->value->type == AST_NODE_FUNCTION_CALL) {
                                    cypher_function_call *func = (cypher_function_call*)pair->value;
                                    property_value func_pv2;
                                    property_value_init(&func_pv2);
                                    int rc = var_map ? executor_eval_value(executor, (ast_node *)func, var_map, &prop_type, &func_pv2)
                                                     : evaluate_function_call_via_sqlite(executor, func, &prop_type, &func_pv2);
                                    if (rc == -2) {
                                        property_value_free(&func_pv2);
                                        continue;
                                    } else if (rc == 0) {
                                        static GQL_THREAD_LOCAL int64_t func_int_buf2;
                                        static GQL_THREAD_LOCAL double func_real_buf2;
                                        static GQL_THREAD_LOCAL int func_bool_buf2;
                                        if (prop_type == PROP_TYPE_TEXT || prop_type == PROP_TYPE_JSON) {
                                            if (cypher_schema_set_node_property_ex(executor->schema_mgr, target_node_id, pair->key, prop_type, func_pv2.as_str, true) == 0) {
                                                result->properties_set++;
                                            }
                                            property_value_free(&func_pv2);
                                            continue;
                                        } else if (prop_type == PROP_TYPE_INTEGER) {
                                            func_int_buf2 = func_pv2.as_int;
                                            prop_value = &func_int_buf2;
                                        } else if (prop_type == PROP_TYPE_REAL) {
                                            func_real_buf2 = func_pv2.as_real;
                                            prop_value = &func_real_buf2;
                                        } else if (prop_type == PROP_TYPE_BOOLEAN) {
                                            func_bool_buf2 = func_pv2.as_bool;
                                            prop_value = &func_bool_buf2;
                                        }
                                    }
                                    property_value_free(&func_pv2);
                                } else {
                                    /* GQLITE-T-0339 (part 2): general expression that
                                     * references MATCH-bound variables (for example
                                     * `d.name + '0'`). */
                                    property_value gen_pv2;
                                    property_value_init(&gen_pv2);
                                    int erc = executor_eval_value(executor, pair->value, var_map, &prop_type, &gen_pv2);
                                    if (erc == 0) {
                                        static GQL_THREAD_LOCAL int64_t gen_int_buf2;
                                        static GQL_THREAD_LOCAL double gen_real_buf2;
                                        static GQL_THREAD_LOCAL int gen_bool_buf2;
                                        if (prop_type == PROP_TYPE_TEXT || prop_type == PROP_TYPE_JSON) {
                                            if (cypher_schema_set_node_property_ex(executor->schema_mgr, target_node_id, pair->key, prop_type, gen_pv2.as_str, true) == 0) {
                                                result->properties_set++;
                                            }
                                            property_value_free(&gen_pv2);
                                            continue;
                                        } else if (prop_type == PROP_TYPE_INTEGER) {
                                            gen_int_buf2 = gen_pv2.as_int;
                                            prop_value = &gen_int_buf2;
                                        } else if (prop_type == PROP_TYPE_REAL) {
                                            gen_real_buf2 = gen_pv2.as_real;
                                            prop_value = &gen_real_buf2;
                                        } else if (prop_type == PROP_TYPE_BOOLEAN) {
                                            gen_bool_buf2 = gen_pv2.as_bool;
                                            prop_value = &gen_bool_buf2;
                                        }
                                    }
                                    property_value_free(&gen_pv2);
                                }

                                if (prop_value) {
                                    if (cypher_schema_set_node_property_ex(executor->schema_mgr, target_node_id, pair->key, prop_type, prop_value, true) == 0) {
                                        result->properties_set++;
                                        CYPHER_DEBUG("Set property '%s' on target node %d", pair->key, target_node_id);
                                    }
                                }
                            }
                        }
                    }
                }
            }

            /* Create the relationship */
            cypher_rel_pattern *rel_pattern = (cypher_rel_pattern*)element;
            const char *rel_type = rel_pattern->type ? rel_pattern->type : "RELATED";

            int source_id, target_id;
            if (rel_pattern->left_arrow && !rel_pattern->right_arrow) {
                /* <-[:TYPE]- (reversed) */
                source_id = target_node_id;
                target_id = previous_node_id;
            } else {
                /* -[:TYPE]-> or -[:TYPE]- (forward or undirected, treat as forward) */
                source_id = previous_node_id;
                target_id = target_node_id;
            }

            int edge_id = cypher_schema_create_edge(executor->schema_mgr, source_id, target_id, rel_type);
            if (edge_id < 0) {
                set_result_error(result, "Failed to create relationship");
                return -1;
            }

            /* Register the relationship variable so CREATE+RETURN can
             * resolve `r.prop` against the edge tables. */
            if (rel_pattern->variable && var_map) {
                set_variable_edge_id(var_map, rel_pattern->variable, edge_id);
                CYPHER_DEBUG("Mapped variable '%s' to edge %d", rel_pattern->variable, edge_id);
            }

            /* Process relationship properties if present */
            if (rel_pattern->properties && rel_pattern->properties->type == AST_NODE_MAP) {
                cypher_map *map = (cypher_map*)rel_pattern->properties;
                if (map->pairs) {
                    for (int j = 0; j < map->pairs->count; j++) {
                        cypher_map_pair *pair = (cypher_map_pair*)map->pairs->items[j];
                        if (pair->key && pair->value) {
                            /* Determine property type and value */
                            property_type prop_type = PROP_TYPE_TEXT;
                            const void *prop_value = NULL;

                            /* #124: `row.key` where row is an UNWIND/FOREACH map */
                            if (g_foreach_ctx && pair->value->type == AST_NODE_PROPERTY) {
                                property_value fm_pv;
                                property_value_init(&fm_pv);
                                int fm = foreach_map_property(executor->db, g_foreach_ctx, pair->value, &prop_type, &fm_pv);
                                if (fm != -1) {
                                    if (fm == 0 && cypher_schema_set_edge_property(executor->schema_mgr, edge_id, pair->key, prop_type, property_value_ptr(prop_type, &fm_pv)) == 0) {
                                        result->properties_set++;
                                    }
                                    property_value_free(&fm_pv);
                                    continue;
                                }
                            }

                            if (pair->value->type == AST_NODE_MAP || pair->value->type == AST_NODE_LIST) {
                                /* Map or list literal: serialize to JSON and store as JSON type */
                                char *json_str = list_or_map_json(executor, pair->value, var_map);
                                if (json_str) {
                                    if (cypher_schema_set_edge_property(executor->schema_mgr, edge_id, pair->key, PROP_TYPE_JSON, json_str) == 0) {
                                        result->properties_set++;
                                        CYPHER_DEBUG("Set JSON edge property '%s' on edge %d", pair->key, edge_id);
                                    }
                                    free(json_str);
                                }
                            } else if (pair->value->type == AST_NODE_LITERAL) {
                                cypher_literal *lit = (cypher_literal*)pair->value;
                                switch (lit->literal_type) {
                                    case LITERAL_STRING:
                                        prop_type = PROP_TYPE_TEXT;
                                        prop_value = lit->value.string;
                                        break;
                                    case LITERAL_INTEGER:
                                        prop_type = PROP_TYPE_INTEGER;
                                        prop_value = &lit->value.integer;
                                        break;
                                    case LITERAL_DECIMAL:
                                        prop_type = PROP_TYPE_REAL;
                                        prop_value = &lit->value.decimal;
                                        break;
                                    case LITERAL_BOOLEAN:
                                        prop_type = PROP_TYPE_BOOLEAN;
                                        prop_value = &lit->value.boolean;
                                        break;
                                    default:
                                        continue; /* Skip unsupported types */
                                }
                            } else if (pair->value->type == AST_NODE_PARAMETER && executor->params_json) {
                                cypher_parameter *param = (cypher_parameter*)pair->value;
                                property_value pv;
                                property_value_init(&pv);
                                static GQL_THREAD_LOCAL int64_t rel_int_buf;
                                static GQL_THREAD_LOCAL double rel_real_buf;
                                static GQL_THREAD_LOCAL int rel_bool_buf;

                                int rc = get_param_value(executor->params_json, param->name, &prop_type, &pv);
                                if (rc == -2) {
                                    property_value_free(&pv);
                                    continue;
                                } else if (rc == 0) {
                                    if (prop_type == PROP_TYPE_TEXT) {
                                        prop_value = pv.as_str;
                                    } else if (prop_type == PROP_TYPE_INTEGER) {
                                        rel_int_buf = pv.as_int;
                                        prop_value = &rel_int_buf;
                                    } else if (prop_type == PROP_TYPE_REAL) {
                                        rel_real_buf = pv.as_real;
                                        prop_value = &rel_real_buf;
                                    } else if (prop_type == PROP_TYPE_BOOLEAN) {
                                        rel_bool_buf = pv.as_bool;
                                        prop_value = &rel_bool_buf;
                                    } else if (prop_type == PROP_TYPE_JSON) {
                                        prop_value = pv.as_str;
                                    }
                                } else {
                                    CYPHER_DEBUG("Parameter '%s' not found in params_json (rel)", param->name);
                                    property_value_free(&pv);
                                    continue;
                                }
                            } else if (pair->value->type == AST_NODE_FUNCTION_CALL) {
                                /* GQLITE-T-0301: function call in an edge
                                 * property map, for example
                                 * `CREATE ()-[:R {name: toUpper("x")}]->()`.
                                 * Mirrors the node-property path above. This
                                 * branch was missing, so the property was
                                 * silently dropped. */
                                cypher_function_call *func = (cypher_function_call*)pair->value;
                                property_value func_pv;
                                property_value_init(&func_pv);
                                static GQL_THREAD_LOCAL int64_t rel_func_int_buf;
                                static GQL_THREAD_LOCAL double rel_func_real_buf;
                                static GQL_THREAD_LOCAL int rel_func_bool_buf;
                                int rc = var_map ? executor_eval_value(executor, (ast_node *)func, var_map, &prop_type, &func_pv)
                                                     : evaluate_function_call_via_sqlite(executor, func, &prop_type, &func_pv);
                                /* toBoolean() and other boolean functions give 1/0 (GQLITE-T-0408). */
                                if (rc == 0 && prop_type == PROP_TYPE_INTEGER && ast_is_boolean_expr((ast_node *)func) &&
                                    (func_pv.as_int == 0 || func_pv.as_int == 1)) {
                                    int b = (int)func_pv.as_int;
                                    prop_type = PROP_TYPE_BOOLEAN;
                                    func_pv.as_bool = b;
                                }
                                if (rc == -2) {
                                    property_value_free(&func_pv);
                                    continue; /* NULL result: no property */
                                } else if (rc == 0) {
                                    if (prop_type == PROP_TYPE_TEXT || prop_type == PROP_TYPE_JSON) {
                                        if (cypher_schema_set_edge_property(executor->schema_mgr, edge_id, pair->key, prop_type, func_pv.as_str) == 0) {
                                            result->properties_set++;
                                            CYPHER_DEBUG("Set edge property: %s", pair->key);
                                        }
                                        property_value_free(&func_pv);
                                        continue;
                                    } else if (prop_type == PROP_TYPE_INTEGER) {
                                        rel_func_int_buf = func_pv.as_int;
                                        prop_value = &rel_func_int_buf;
                                    } else if (prop_type == PROP_TYPE_REAL) {
                                        rel_func_real_buf = func_pv.as_real;
                                        prop_value = &rel_func_real_buf;
                                    } else if (prop_type == PROP_TYPE_BOOLEAN) {
                                        rel_func_bool_buf = func_pv.as_bool;
                                        prop_value = &rel_func_bool_buf;
                                    }
                                }
                                property_value_free(&func_pv);
                            } else if (pair->value->type == AST_NODE_IDENTIFIER && g_foreach_ctx) {
                                /* foreach/UNWIND binding reference, for example
                                 * `UNWIND [1,2,3] AS x CREATE ()-[r {num: x}]->()`.
                                 * Mirrors the node-property path above. */
                                cypher_identifier *id = (cypher_identifier*)pair->value;
                                foreach_binding *binding = get_foreach_binding(g_foreach_ctx, id->name);
                                if (binding) {
                                    switch (binding->literal_type) {
                                        case LITERAL_STRING:
                                            prop_type = binding->is_json ? PROP_TYPE_JSON : PROP_TYPE_TEXT;
                                            prop_value = binding->value.string;
                                            break;
                                        case LITERAL_INTEGER:
                                            prop_type = PROP_TYPE_INTEGER;
                                            prop_value = &binding->value.integer;
                                            break;
                                        case LITERAL_DECIMAL:
                                            prop_type = PROP_TYPE_REAL;
                                            prop_value = &binding->value.decimal;
                                            break;
                                        case LITERAL_BOOLEAN:
                                            prop_type = PROP_TYPE_BOOLEAN;
                                            prop_value = &binding->value.boolean;
                                            break;
                                        default:
                                            continue;
                                    }
                                }
                            } else if (pair->value->type != AST_NODE_IDENTIFIER) {
                                /* GQLITE-T-0301: general expression in an edge
                                 * property map (for example `a.id + "!"` with `a`
                                 * MATCH-bound). Same fallback as the node path
                                 * (GQLITE-T-0339 part 2). */
                                property_value gen_pv;
                                property_value_init(&gen_pv);
                                static GQL_THREAD_LOCAL int64_t rel_gen_int_buf;
                                static GQL_THREAD_LOCAL double rel_gen_real_buf;
                                static GQL_THREAD_LOCAL int rel_gen_bool_buf;
                                int erc = executor_eval_value(executor, pair->value, var_map, &prop_type, &gen_pv);
                                if (erc == 0) {
                                    if (prop_type == PROP_TYPE_TEXT || prop_type == PROP_TYPE_JSON) {
                                        if (cypher_schema_set_edge_property(executor->schema_mgr, edge_id, pair->key, prop_type, gen_pv.as_str) == 0) {
                                            result->properties_set++;
                                            CYPHER_DEBUG("Set edge property: %s", pair->key);
                                        }
                                        property_value_free(&gen_pv);
                                        continue;
                                    } else if (prop_type == PROP_TYPE_INTEGER) {
                                        rel_gen_int_buf = gen_pv.as_int;
                                        prop_value = &rel_gen_int_buf;
                                    } else if (prop_type == PROP_TYPE_REAL) {
                                        rel_gen_real_buf = gen_pv.as_real;
                                        prop_value = &rel_gen_real_buf;
                                    } else if (prop_type == PROP_TYPE_BOOLEAN) {
                                        rel_gen_bool_buf = gen_pv.as_bool;
                                        prop_value = &rel_gen_bool_buf;
                                    }
                                }
                                property_value_free(&gen_pv);
                            }

                            if (prop_value) {
                                if (cypher_schema_set_edge_property(executor->schema_mgr, edge_id, pair->key, prop_type, prop_value) < 0) {
                                    set_result_error(result, "Failed to set edge property");
                                    return -1;
                                }
                                result->properties_set++;
                                CYPHER_DEBUG("Set edge property: %s", pair->key);
                            }
                        }
                    }
                }
            }

            result->relationships_created++;
            previous_node_id = target_node_id;

            CYPHER_DEBUG("Created relationship %d: %d -[:%s]-> %d",
                        edge_id, source_id, rel_type, target_id);

            /* Skip the next element since we already processed it */
            i++;
        }
    }

    return 0;
}

/* Execute CREATE clause with full relationship support */
int execute_create_clause(cypher_executor *executor, cypher_create *create, cypher_result *result)
{
    if (!executor || !create || !result) {
        return -1;
    }

    if (!create->pattern) {
        set_result_error(result, "No pattern in CREATE clause");
        return -1;
    }

    CYPHER_DEBUG("Executing CREATE clause with %d patterns", create->pattern->count);

    /* Create variable map to track node variables across patterns */
    variable_map *var_map = create_variable_map();
    if (!var_map) {
        set_result_error(result, "Failed to create variable map");
        return -1;
    }

    /* Process each path pattern in the CREATE clause */
    for (int i = 0; i < create->pattern->count; i++) {
        ast_node *pattern = create->pattern->items[i];

        if (pattern->type == AST_NODE_PATH) {
            if (execute_path_pattern_with_variables(executor, (cypher_path*)pattern, result, var_map) < 0) {
                free_variable_map(var_map);
                return -1; /* Error already set */
            }
        } else {
            CYPHER_DEBUG("Unexpected pattern type in CREATE: %d", pattern->type);
        }
    }

    /* Clean up variable map */
    free_variable_map(var_map);

    return 0;
}

/* Execute CREATE clause, returning the variable map with created node IDs.
 * Caller is responsible for freeing the returned variable_map. */
int execute_create_clause_with_varmap(cypher_executor *executor, cypher_create *create,
                                      cypher_result *result, variable_map **out_var_map)
{
    if (!executor || !create || !result || !out_var_map) {
        return -1;
    }

    if (!create->pattern) {
        set_result_error(result, "No pattern in CREATE clause");
        return -1;
    }

    CYPHER_DEBUG("Executing CREATE clause (with varmap) with %d patterns", create->pattern->count);

    /* Reuse an incoming map so consecutive CREATE clauses can share variable
     * bindings (`CREATE (a),(b) CREATE (a)-[:X]->(b)`). Caller passes NULL
     * for a fresh map, or a populated map to inherit bindings. */
    variable_map *var_map = *out_var_map ? *out_var_map : create_variable_map();
    if (!var_map) {
        set_result_error(result, "Failed to create variable map");
        return -1;
    }

    for (int i = 0; i < create->pattern->count; i++) {
        ast_node *pattern = create->pattern->items[i];
        if (pattern->type == AST_NODE_PATH) {
            if (execute_path_pattern_with_variables(executor, (cypher_path*)pattern, result, var_map) < 0) {
                /* The caller must free a map that it passed in. When this code
                 * freed it, the callers that fold it back got a use-after-free
                 * and a double free. */
                if (var_map != *out_var_map) free_variable_map(var_map);
                return -1;
            }
        }
    }

    *out_var_map = var_map;
    return 0;
}
