/*
 * transform_func_math.c
 *    Math function transformations for Cypher queries
 *
 * This file contains transformations for mathematical functions:
 * - abs, ceil, floor, sign, sqrt, log, log10, exp
 * - sin, cos, tan, asin, acos, atan
 * - round (with optional precision)
 * - rand, pi, e (no-argument functions)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "transform/cypher_transform.h"
#include "transform/transform_func_math.h"
#include "parser/cypher_ast.h"
#include "parser/cypher_debug.h"

static int transform_math_function_inner(cypher_transform_context *ctx, cypher_function_call *func_call);

/* Transform single-argument math functions. A NaN argument gives NaN
 * (abs(0/0.0) was 0.0: the NaN sentinel text read as a number,
 * GQLITE-T-0518). */
int transform_math_function(cypher_transform_context *ctx, cypher_function_call *func_call)
{
    const char *fn = func_call->function_name ? func_call->function_name : "";
    ast_node *arg = (func_call->args && func_call->args->count == 1) ? func_call->args->items[0] : NULL;
    if (strcasecmp(fn, "isNaN") == 0) {
        /* isNaN of a value that is not a number is a type error at compile
         * time (Neo4j NaNAcceptance) */
        if (arg && (arg->type == AST_NODE_LIST || arg->type == AST_NODE_MAP ||
                    (arg->type == AST_NODE_LITERAL &&
                     (((cypher_literal *)arg)->literal_type == LITERAL_STRING ||
                      ((cypher_literal *)arg)->literal_type == LITERAL_BOOLEAN)))) {
            ctx->has_error = true;
            ctx->error_message = strdup("SyntaxError: InvalidArgumentType: isNaN() expects a number");
            return -1;
        }
        return transform_math_function_inner(ctx, func_call);
    }
    if (!arg || strcasecmp(fn, "sign") == 0) return transform_math_function_inner(ctx, func_call);
    char *xs = cypher_transform_capture_expression(ctx, arg);
    if (!xs) return transform_math_function_inner(ctx, func_call);
    append_sql(ctx, "(CASE WHEN (%s) = (CHAR(1) || 'NaN') THEN (CHAR(1) || 'NaN') ELSE ", xs);
    free(xs);
    if (transform_math_function_inner(ctx, func_call) < 0) return -1;
    append_sql(ctx, " END)");
    return 0;
}

static int transform_math_function_inner(cypher_transform_context *ctx, cypher_function_call *func_call)
{
    CYPHER_DEBUG("Transforming math function: %s", func_call->function_name);

    if (!func_call->args || func_call->args->count != 1 || func_call->args->items[0] == NULL) {
        ctx->has_error = true;
        char error[256];
        snprintf(error, sizeof(error), "%s() function requires exactly one argument", func_call->function_name);
        ctx->error_message = strdup(error);
        return -1;
    }

    /* Map Cypher function names to SQLite function names */
    /* Note: SQLite has ABS, but for trig functions we need to compute them */
    const char *func_name = func_call->function_name;

    if (strcasecmp(func_name, "abs") == 0) {
        /* SQLite's ABS preserves the type, so no cast is needed */
        append_sql(ctx, "ABS(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, ")");
        return 0;
    } else if (strcasecmp(func_name, "ceil") == 0) {
        /* SQLite does not have CEIL. Use CASE to handle positive/negative. */
        append_sql(ctx, "(CASE WHEN CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) = CAST(CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) AS INTEGER) THEN CAST(CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) AS INTEGER) WHEN CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) > 0 THEN CAST(CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) AS INTEGER) + 1 ELSE CAST(CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) AS INTEGER) END)");
        return 0;
    } else if (strcasecmp(func_name, "floor") == 0) {
        /* SQLite does not have FLOOR. Use CASE to handle positive/negative. */
        append_sql(ctx, "(CASE WHEN CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) = CAST(CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) AS INTEGER) THEN CAST(CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) AS INTEGER) WHEN CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) >= 0 THEN CAST(CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) AS INTEGER) ELSE CAST(CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) AS INTEGER) - 1 END)");
        return 0;
    } else if (strcasecmp(func_name, "sign") == 0) {
        /* SIGN(x) = CASE WHEN x > 0 THEN 1 WHEN x < 0 THEN -1 ELSE 0 END */
        append_sql(ctx, "(CASE WHEN CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) > 0 THEN 1 WHEN CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) < 0 THEN -1 ELSE 0 END)");
        return 0;
    } else if (strcasecmp(func_name, "sqrt") == 0) {
        append_sql(ctx, "SQRT(CAST(");
    } else if (strcasecmp(func_name, "log") == 0) {
        append_sql(ctx, "LN(CAST(");
    } else if (strcasecmp(func_name, "log10") == 0) {
        append_sql(ctx, "LOG10(CAST(");
    } else if (strcasecmp(func_name, "exp") == 0) {
        append_sql(ctx, "EXP(CAST(");
    } else if (strcasecmp(func_name, "sin") == 0) {
        append_sql(ctx, "SIN(CAST(");
    } else if (strcasecmp(func_name, "cos") == 0) {
        append_sql(ctx, "COS(CAST(");
    } else if (strcasecmp(func_name, "tan") == 0) {
        append_sql(ctx, "TAN(CAST(");
    } else if (strcasecmp(func_name, "asin") == 0) {
        append_sql(ctx, "ASIN(CAST(");
    } else if (strcasecmp(func_name, "acos") == 0) {
        append_sql(ctx, "ACOS(CAST(");
    } else if (strcasecmp(func_name, "atan") == 0) {
        append_sql(ctx, "ATAN(CAST(");
    } else if (strcasecmp(func_name, "cot") == 0) {
        /* cot(x) = 1.0 / tan(x) */
        append_sql(ctx, "(1.0 / TAN(CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL)))");
        return 0;
    } else if (strcasecmp(func_name, "degrees") == 0) {
        /* degrees(x) = x * 180.0 / pi */
        append_sql(ctx, "(CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) * 180.0 / 3.141592653589793)");
        return 0;
    } else if (strcasecmp(func_name, "radians") == 0) {
        /* radians(x) = x * pi / 180.0 */
        append_sql(ctx, "(CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL) * 3.141592653589793 / 180.0)");
        return 0;
    } else if (strcasecmp(func_name, "haversin") == 0) {
        /* haversin(x) = (1 - cos(x)) / 2 */
        append_sql(ctx, "((1.0 - COS(CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL))) / 2.0)");
        return 0;
    } else if (strcasecmp(func_name, "sinh") == 0) {
        append_sql(ctx, "SINH(CAST(");
    } else if (strcasecmp(func_name, "cosh") == 0) {
        append_sql(ctx, "COSH(CAST(");
    } else if (strcasecmp(func_name, "tanh") == 0) {
        append_sql(ctx, "TANH(CAST(");
    } else if (strcasecmp(func_name, "coth") == 0) {
        /* coth(x) = 1.0 / tanh(x) */
        append_sql(ctx, "(1.0 / TANH(CAST(");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, " AS REAL)))");
        return 0;
    } else if (strcasecmp(func_name, "isNaN") == 0 || strcasecmp(func_name, "isnan") == 0) {
        /* isNaN: a NaN is carried as the NaN sentinel text (SQLite turns a
         * float NaN into NULL), so test for that text. Null stays null, and a
         * boolean result is true/false (GQLITE-T-0484). */
        append_sql(ctx, "(CASE WHEN (");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, ") IS NULL THEN NULL WHEN (");
        if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
        append_sql(ctx, ") = (CHAR(1) || 'NaN') THEN 1 ELSE 0 END)");
        return 0;
    } else {
        ctx->has_error = true;
        char error[256];
        snprintf(error, sizeof(error), "Unknown math function: %s", func_name);
        ctx->error_message = strdup(error);
        return -1;
    }

    if (transform_expression(ctx, func_call->args->items[0]) < 0) {
        return -1;
    }
    append_sql(ctx, " AS REAL))");

    return 0;
}

/* Transform round function: round(x) or round(x, precision) */
int transform_round_function(cypher_transform_context *ctx, cypher_function_call *func_call)
{
    CYPHER_DEBUG("Transforming round function");

    if (!func_call->args || func_call->args->count < 1 || func_call->args->count > 2) {
        ctx->has_error = true;
        ctx->error_message = strdup("round() requires 1 or 2 arguments: round(value) or round(value, precision)");
        return -1;
    }

    append_sql(ctx, "ROUND(CAST(");
    if (transform_expression(ctx, func_call->args->items[0]) < 0) {
        return -1;
    }
    append_sql(ctx, " AS REAL)");

    if (func_call->args->count == 2) {
        append_sql(ctx, ", ");
        if (transform_expression(ctx, func_call->args->items[1]) < 0) {
            return -1;
        }
    }

    append_sql(ctx, ")");
    return 0;
}

/* Transform atan2(y, x): two-argument arctangent */
int transform_atan2_function(cypher_transform_context *ctx, cypher_function_call *func_call)
{
    CYPHER_DEBUG("Transforming atan2 function");

    if (!func_call->args || func_call->args->count != 2) {
        ctx->has_error = true;
        ctx->error_message = strdup("atan2() requires exactly two arguments: atan2(y, x)");
        return -1;
    }

    append_sql(ctx, "ATAN2(CAST(");
    if (transform_expression(ctx, func_call->args->items[0]) < 0) return -1;
    append_sql(ctx, " AS REAL), CAST(");
    if (transform_expression(ctx, func_call->args->items[1]) < 0) return -1;
    append_sql(ctx, " AS REAL))");

    return 0;
}

/* Transform no-argument functions: rand, pi, e */
int transform_noarg_function(cypher_transform_context *ctx, cypher_function_call *func_call)
{
    CYPHER_DEBUG("Transforming no-arg function: %s", func_call->function_name);

    /* These functions should have 0 arguments */
    if (func_call->args && func_call->args->count > 0) {
        ctx->has_error = true;
        char error[256];
        snprintf(error, sizeof(error), "%s() takes no arguments", func_call->function_name);
        ctx->error_message = strdup(error);
        return -1;
    }

    if (strcasecmp(func_call->function_name, "rand") == 0 ||
        strcasecmp(func_call->function_name, "random") == 0) {
        /* SQLite random() returns int64, scale to [0,1) */
        append_sql(ctx, "(ABS(RANDOM()) / 9223372036854775807.0)");
    } else if (strcasecmp(func_call->function_name, "pi") == 0) {
        append_sql(ctx, "3.141592653589793");
    } else if (strcasecmp(func_call->function_name, "e") == 0) {
        append_sql(ctx, "2.718281828459045");
    } else {
        ctx->has_error = true;
        char error[256];
        snprintf(error, sizeof(error), "Unknown no-arg function: %s", func_call->function_name);
        ctx->error_message = strdup(error);
        return -1;
    }

    return 0;
}
