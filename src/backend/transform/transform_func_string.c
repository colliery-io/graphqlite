/*
 * transform_func_string.c
 *    String function transformations for Cypher queries
 *
 * This file contains transformations for string manipulation functions:
 * - toUpper, toLower, trim, ltrim, rtrim, length, size, reverse
 * - substring
 * - replace
 * - split
 * - left, right
 * - startsWith, endsWith, contains
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "transform/cypher_transform.h"
#include "transform/transform_func_string.h"
#include "parser/cypher_ast.h"
#include "parser/cypher_debug.h"

/* Transform basic string functions (single argument, direct SQL mapping) */
int transform_string_function(cypher_transform_context *ctx, cypher_function_call *func_call)
{
    CYPHER_DEBUG("Transforming string function: %s", func_call->function_name);

    /* These functions require exactly one argument */
    if (!func_call->args || func_call->args->count != 1 || func_call->args->items[0] == NULL) {
        ctx->has_error = true;
        char error[256];
        snprintf(error, sizeof(error), "%s() function requires exactly one argument", func_call->function_name);
        ctx->error_message = strdup(error);
        return -1;
    }

    /* Map Cypher function names to SQLite function names */
    const char *sql_func = NULL;
    if (strcasecmp(func_call->function_name, "toUpper") == 0) {
        sql_func = "UPPER";
    } else if (strcasecmp(func_call->function_name, "toLower") == 0) {
        sql_func = "LOWER";
    } else if (strcasecmp(func_call->function_name, "trim") == 0 ||
               strcasecmp(func_call->function_name, "btrim") == 0) {
        sql_func = "TRIM";
    } else if (strcasecmp(func_call->function_name, "ltrim") == 0) {
        sql_func = "LTRIM";
    } else if (strcasecmp(func_call->function_name, "rtrim") == 0) {
        sql_func = "RTRIM";
    } else if (strcasecmp(func_call->function_name, "length") == 0 ||
               strcasecmp(func_call->function_name, "char_length") == 0 ||
               strcasecmp(func_call->function_name, "character_length") == 0) {
        sql_func = "LENGTH";
    } else if (strcasecmp(func_call->function_name, "size") == 0) {
        /* size() works on both strings and lists.
         * For lists (json arrays), use json_array_length.
         * For strings, use LENGTH.
         * Reject paths and pattern predicates at compile time (TCK
         * list/[5][6]). */
        if (func_call->args && func_call->args->count > 0) {
            ast_node *arg = func_call->args->items[0];
            if (arg->type == AST_NODE_IDENTIFIER) {
                cypher_identifier *id = (cypher_identifier*)arg;
                if (id->name && transform_var_is_path(ctx->var_ctx, id->name)) {
                    ctx->has_error = true;
                    ctx->error_message = strdup(
                        "SyntaxError: InvalidArgumentType: size() does not accept paths — use length() instead");
                    return -1;
                }
            } else if (arg->type == AST_NODE_PATH) {
                ctx->has_error = true;
                ctx->error_message = strdup(
                    "SyntaxError: UnexpectedSyntax: size() does not accept pattern predicates");
                return -1;
            } else if (arg->type == AST_NODE_EXISTS_EXPR) {
                /* size((a)-->()) was a path-count in pre-Cypher 9, and the spec
                 * removed it. The pattern parses as EXISTS_EXPR in expr
                 * position. Reject it as SyntaxError. */
                ctx->has_error = true;
                ctx->error_message = strdup(
                    "SyntaxError: UnexpectedSyntax: size() does not accept pattern predicates");
                return -1;
            }
        }
        bool use_json_array_length = false;
        if (func_call->args && func_call->args->count > 0) {
            ast_node *arg = func_call->args->items[0];
            if (arg->type == AST_NODE_LIST ||
                /* A comprehension is a list or null. The CASE below holds the
                 * argument four times and nests it deeper: it overflowed the
                 * parser stack of SQLite before 3.46 (GQLITE-T-0564). */
                arg->type == AST_NODE_LIST_COMPREHENSION ||
                arg->type == AST_NODE_PATTERN_COMPREHENSION) {
                use_json_array_length = true;
            } else if (arg->type == AST_NODE_FUNCTION_CALL) {
                /* Check if the function returns a list (JSON array) */
                cypher_function_call *inner = (cypher_function_call*)arg;
                if (inner->function_name &&
                    (strcasecmp(inner->function_name, "labels") == 0 ||
                     strcasecmp(inner->function_name, "keys") == 0 ||
                     strcasecmp(inner->function_name, "nodes") == 0 ||
                     strcasecmp(inner->function_name, "relationships") == 0 ||
                     strcasecmp(inner->function_name, "collect") == 0 ||
                     strcasecmp(inner->function_name, "range") == 0 ||
                     strcasecmp(inner->function_name, "tail") == 0 ||
                     strcasecmp(inner->function_name, "split") == 0 ||
                     strcasecmp(inner->function_name, "json_keys") == 0)) {
                    use_json_array_length = true;
                }
            }
        }
        if (use_json_array_length) {
            append_sql(ctx, "json_array_length(");
            if (transform_expression(ctx, func_call->args->items[0]) < 0) {
                return -1;
            }
            append_sql(ctx, ")");
            return 0;
        }
        /* The type is unknown statically, so emit a polymorphic CASE. A JSON
         * array uses json_array_length. Anything else uses LENGTH (treats
         * string-shaped values by character count). Guard with a json_valid +
         * json_type check, so that scalar JSON ('1', '"text"') falls through to
         * LENGTH. */
        append_sql(ctx, "(CASE WHEN json_valid(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, ") AND json_type(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, ") = 'array' THEN json_array_length(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, ") ELSE LENGTH(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, ") END)");
        return 0;
    } else if (strcasecmp(func_call->function_name, "reverse") == 0) {
        sql_func = "_gql_reverse";
    } else {
        ctx->has_error = true;
        char error[256];
        snprintf(error, sizeof(error), "Unknown string function: %s", func_call->function_name);
        ctx->error_message = strdup(error);
        return -1;
    }

    bool is_trim = strcmp(sql_func, "TRIM") == 0 || strcmp(sql_func, "LTRIM") == 0 ||
                   strcmp(sql_func, "RTRIM") == 0;
    append_sql(ctx, is_trim ? "%s(_gql_string_arg(" : "%s(", sql_func);
    if (transform_expression(ctx, func_call->args->items[0]) < 0) {
        return -1;
    }
    if (is_trim) {
        append_sql(ctx, ", ");
        append_string_literal(ctx, func_call->function_name);
        append_sql(ctx, ")");
    }
    if (is_trim) {
        /* Whitespace as Java's Character.isWhitespace, as in Neo4j: the Unicode
         * space and line separators other than the no-break spaces, and the
         * ASCII controls (GQLITE-T-0519). Before, only ' ' was trimmed. */
        append_sql(ctx, ", char(9, 10, 11, 12, 13, 28, 29, 30, 31, 32, 5760, 8192, 8193, 8194, "
                        "8195, 8196, 8197, 8198, 8200, 8201, 8202, 8232, 8233, 8287, 12288)");
    }
    append_sql(ctx, ")");

    return 0;
}

/* Transform substring function: substring(str, start) or substring(str, start, length) */
int transform_substring_function(cypher_transform_context *ctx, cypher_function_call *func_call)
{
    CYPHER_DEBUG("Transforming substring function");

    /* substring requires 2 or 3 arguments */
    if (!func_call->args || (func_call->args->count != 2 && func_call->args->count != 3)) {
        ctx->has_error = true;
        ctx->error_message = strdup("substring() requires 2 or 3 arguments: substring(string, start) or substring(string, start, length)");
        return -1;
    }

    /* SQLite SUBSTR is 1-based and Cypher substring is 0-based, so add 1 to
     * start */
    append_sql(ctx, "SUBSTR(");
    if (transform_expression(ctx, func_call->args->items[0]) < 0) {
        return -1;
    }
    append_sql(ctx, ", (");
    if (transform_expression(ctx, func_call->args->items[1]) < 0) {
        return -1;
    }
    append_sql(ctx, ") + 1");  /* Convert 0-based to 1-based */

    if (func_call->args->count == 3) {
        append_sql(ctx, ", ");
        if (transform_expression(ctx, func_call->args->items[2]) < 0) {
            return -1;
        }
    }

    append_sql(ctx, ")");
    return 0;
}

/* Transform replace function: replace(str, search, replacement) */
int transform_replace_function(cypher_transform_context *ctx, cypher_function_call *func_call)
{
    CYPHER_DEBUG("Transforming replace function");

    if (!func_call->args || func_call->args->count != 3) {
        ctx->has_error = true;
        ctx->error_message = strdup("replace() requires 3 arguments: replace(string, search, replacement)");
        return -1;
    }

    append_sql(ctx, "REPLACE(");
    if (transform_expression(ctx, func_call->args->items[0]) < 0) {
        return -1;
    }
    append_sql(ctx, ", ");
    if (transform_expression(ctx, func_call->args->items[1]) < 0) {
        return -1;
    }
    append_sql(ctx, ", ");
    if (transform_expression(ctx, func_call->args->items[2]) < 0) {
        return -1;
    }
    append_sql(ctx, ")");

    return 0;
}

/* Transform split function: split(str, delimiter) -> returns JSON array */
int transform_split_function(cypher_transform_context *ctx, cypher_function_call *func_call)
{
    CYPHER_DEBUG("Transforming split function");

    if (!func_call->args || func_call->args->count != 2) {
        ctx->has_error = true;
        ctx->error_message = strdup("split() requires 2 arguments: split(string, delimiter)");
        return -1;
    }

    /* Use json_each with recursive splitting via instr */
    /* For simplicity, use a subquery that splits into JSON array */
    append_sql(ctx, "json((SELECT json_group_array(value) FROM (WITH RECURSIVE split_cte(remaining, value) AS (");
    append_sql(ctx, "SELECT ");
    if (transform_expression(ctx, func_call->args->items[0]) < 0) {
        return -1;
    }
    append_sql(ctx, " || ");
    if (transform_expression(ctx, func_call->args->items[1]) < 0) {
        return -1;
    }
    append_sql(ctx, ", '' UNION ALL SELECT SUBSTR(remaining, INSTR(remaining, ");
    if (transform_expression(ctx, func_call->args->items[1]) < 0) {
        return -1;
    }
    append_sql(ctx, ") + LENGTH(");
    if (transform_expression(ctx, func_call->args->items[1]) < 0) {
        return -1;
    }
    append_sql(ctx, ")), SUBSTR(remaining, 1, INSTR(remaining, ");
    if (transform_expression(ctx, func_call->args->items[1]) < 0) {
        return -1;
    }
    append_sql(ctx, ") - 1) FROM split_cte WHERE remaining != ''");
    append_sql(ctx, ") SELECT value FROM split_cte WHERE value != '')))");

    return 0;
}

/* Transform left/right functions: left(str, n) or right(str, n) */
int transform_leftright_function(cypher_transform_context *ctx, cypher_function_call *func_call)
{
    CYPHER_DEBUG("Transforming left/right function: %s", func_call->function_name);

    if (!func_call->args || func_call->args->count != 2) {
        ctx->has_error = true;
        char error[256];
        snprintf(error, sizeof(error), "%s() requires 2 arguments: %s(string, length)",
                func_call->function_name, func_call->function_name);
        ctx->error_message = strdup(error);
        return -1;
    }

    if (strcasecmp(func_call->function_name, "left") == 0) {
        /* LEFT(str, n) = SUBSTR(str, 1, n) */
        append_sql(ctx, "SUBSTR(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) {
            return -1;
        }
        append_sql(ctx, ", 1, ");
        if (transform_expression(ctx, func_call->args->items[1]) < 0) {
            return -1;
        }
        append_sql(ctx, ")");
    } else {
        /* RIGHT(str, n) = SUBSTR(str, -n) */
        append_sql(ctx, "SUBSTR(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) {
            return -1;
        }
        append_sql(ctx, ", -(");
        if (transform_expression(ctx, func_call->args->items[1]) < 0) {
            return -1;
        }
        append_sql(ctx, "))");
    }

    return 0;
}

/* Transform pattern matching functions: startsWith, endsWith, contains */
int transform_pattern_match_function(cypher_transform_context *ctx, cypher_function_call *func_call)
{
    CYPHER_DEBUG("Transforming pattern match function: %s", func_call->function_name);

    if (!func_call->args || func_call->args->count != 2) {
        ctx->has_error = true;
        char error[256];
        snprintf(error, sizeof(error), "%s() requires 2 arguments: %s(string, pattern)",
                func_call->function_name, func_call->function_name);
        ctx->error_message = strdup(error);
        return -1;
    }

    append_sql(ctx, "(");

    if (strcasecmp(func_call->function_name, "startsWith") == 0) {
        /* startsWith(str, prefix) -> str LIKE prefix || '%' */
        if (transform_expression(ctx, func_call->args->items[0]) < 0) {
            return -1;
        }
        append_sql(ctx, " LIKE ");
        if (transform_expression(ctx, func_call->args->items[1]) < 0) {
            return -1;
        }
        append_sql(ctx, " || '%%'");
    } else if (strcasecmp(func_call->function_name, "endsWith") == 0) {
        /* endsWith(str, suffix) -> str LIKE '%' || suffix */
        if (transform_expression(ctx, func_call->args->items[0]) < 0) {
            return -1;
        }
        append_sql(ctx, " LIKE '%%' || ");
        if (transform_expression(ctx, func_call->args->items[1]) < 0) {
            return -1;
        }
    } else if (strcasecmp(func_call->function_name, "contains") == 0) {
        /* contains(str, substr) -> INSTR(str, substr) > 0 */
        append_sql(ctx, "INSTR(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) {
            return -1;
        }
        append_sql(ctx, ", ");
        if (transform_expression(ctx, func_call->args->items[1]) < 0) {
            return -1;
        }
        append_sql(ctx, ") > 0");
    }

    append_sql(ctx, ")");
    return 0;
}
