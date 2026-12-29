/*
 * transform_helpers.c
 *    Shared helper functions for Cypher transformations
 *
 * This module consolidates common utility functions that were previously
 * duplicated across multiple transform_*.c files.
 */

#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <math.h>
#include <stdbool.h>

#include "transform/transform_helpers.h"
#include "parser/cypher_ast.h"

/* Render a Cypher name as a SQL identifier. A plain name
 * ([A-Za-z_][A-Za-z0-9_]*) that is not a reserved keyword stays raw. Any other
 * name is double-quoted, with `"` doubled, so backtick names like `node id` or
 * `a.b` work as column names (GQLITE-T-0396). Returns the buffer passed in. */
const char *sql_ident(char *buf, size_t buflen, const char *name)
{
    static const char *kw[] = {
        "values", "order", "group", "by", "limit", "offset", "where",
        "select", "from", "join", "on", "as", "and", "or",
        "not", "in", "is", "null", "true", "false", "between", "like",
        "case", "when", "then", "else", "end", "union", "intersect",
        "except", "all", "any", "some", "exists", "table", "view",
        "create", "drop", "alter", "insert", "update", "delete",
        "having", "with", "distinct", "default", "primary", "key",
        "foreign", "references", "check", "constraint", "index",
        "add", "autoincrement", "cast", "collate", "commit",
        "deferrable", "escape", "into", "isnull", "nothing", "notnull",
        "raise", "returning", "set", "to", "transaction", "unique", "using",
        /* Raw, these three are the clock and not the column. */
        "current_date", "current_time", "current_timestamp",
        NULL
    };
    if (!buf || buflen == 0) return buf;
    if (!name) name = "";
    bool plain = (name[0] != '\0') &&
                 !(name[0] >= '0' && name[0] <= '9');
    for (const char *p = name; plain && *p; p++) {
        char c = *p;
        plain = (c == '_') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9');
    }
    if (plain) {
        size_t nlen = strlen(name);
        for (int i = 0; kw[i]; i++) {
            size_t klen = strlen(kw[i]);
            if (nlen != klen) continue;
            bool match = true;
            for (size_t j = 0; j < klen; j++) {
                char a = name[j];
                if (a >= 'A' && a <= 'Z') a += 32;
                if (a != kw[i][j]) { match = false; break; }
            }
            if (match) { plain = false; break; }
        }
    }
    if (plain) {
        snprintf(buf, buflen, "%s", name);
        return buf;
    }
    /* Quoted: leave room for the closing quote and the terminator. */
    size_t o = 0;
    if (buflen < 3) { buf[0] = '\0'; return buf; }
    buf[o++] = '"';
    for (const char *p = name; *p; p++) {
        size_t need = (*p == '"') ? 2 : 1;
        if (o + need + 2 > buflen) break;
        if (*p == '"') buf[o++] = '"';
        buf[o++] = *p;
    }
    buf[o++] = '"';
    buf[o] = '\0';
    return buf;
}

/* The column part of an SQL reference `<table>.<column>`, as SQL. A quoted
 * column ("a.b", "q""q") is found by its quotes, not by the last dot. Returns a
 * pointer into `ref`, or `ref` itself when it has no table part. */
const char *sql_ref_column(const char *ref)
{
    if (!ref) return ref;
    size_t len = strlen(ref);
    if (len >= 2 && ref[len - 1] == '"') {
        /* Walk back to the opening quote. "" inside is an escaped quote. */
        size_t i = len - 1;
        while (i > 0) {
            i--;
            if (ref[i] != '"') continue;
            if (i > 0 && ref[i - 1] == '"') { i--; continue; }
            return ref + i;
        }
        return ref;
    }
    const char *dot = strrchr(ref, '.');
    return dot ? dot + 1 : ref;
}

/*
 * Extract label string from a label AST node.
 * Label nodes are typically LITERAL nodes containing the label name.
 * Returns NULL if the node type is not recognized.
 */
const char *get_label_string(ast_node *label_node)
{
    if (!label_node || label_node->type != AST_NODE_LITERAL) {
        return NULL;
    }

    cypher_literal *lit = (cypher_literal *)label_node;
    if (lit->literal_type != LITERAL_STRING) {
        return NULL;
    }

    return lit->value.string;
}

/*
 * Check if a node pattern has any labels defined.
 * Returns true if the node has a non-empty labels list.
 */
bool has_labels(cypher_node_pattern *node)
{
    return node && node->labels && node->labels->count > 0;
}

/* An expression whose value is a boolean, by its shape (comparison, logic,
 * predicate, boolean literal). Its SQL value is 1/0 with no subtype, so
 * CREATE and SET use this to store it as a boolean (GQLITE-T-0387,
 * GQLITE-T-0406). */
bool ast_is_boolean_expr(const ast_node *expr)
{
    if (!expr) return false;
    switch (expr->type) {
        case AST_NODE_NOT_EXPR:
        case AST_NODE_NULL_CHECK:
        case AST_NODE_LABEL_EXPR:
        case AST_NODE_EXISTS_EXPR:
        case AST_NODE_LIST_PREDICATE:
            return true;
        case AST_NODE_LITERAL:
            return ((const cypher_literal *)expr)->literal_type == LITERAL_BOOLEAN;
        case AST_NODE_FUNCTION_CALL: {
            const char *fn = ((const cypher_function_call *)expr)->function_name;
            return fn && (strcasecmp(fn, "toBoolean") == 0 || strcasecmp(fn, "toBooleanOrNull") == 0 ||
                          strcasecmp(fn, "isEmpty") == 0 || strcasecmp(fn, "exists") == 0 ||
                          strcasecmp(fn, "isNaN") == 0);
        }
        case AST_NODE_BINARY_OP:
            switch (((const cypher_binary_op *)expr)->op_type) {
                case BINARY_OP_AND: case BINARY_OP_OR: case BINARY_OP_XOR:
                case BINARY_OP_EQ: case BINARY_OP_NEQ:
                case BINARY_OP_LT: case BINARY_OP_GT: case BINARY_OP_LTE: case BINARY_OP_GTE:
                case BINARY_OP_REGEX_MATCH: case BINARY_OP_IN:
                case BINARY_OP_STARTS_WITH: case BINARY_OP_ENDS_WITH: case BINARY_OP_CONTAINS:
                    return true;
                default:
                    return false;
            }
        default:
            return false;
    }
}

/* An expression whose value is a number, by its shape: a number literal,
 * or arithmetic on such expressions (#135). */
bool ast_is_numeric_expr(const ast_node *expr)
{
    if (!expr) return false;
    if (expr->type == AST_NODE_LITERAL) {
        int t = ((const cypher_literal *)expr)->literal_type;
        return t == LITERAL_INTEGER || t == LITERAL_DECIMAL;
    }
    if (expr->type == AST_NODE_BINARY_OP) {
        const cypher_binary_op *b = (const cypher_binary_op *)expr;
        switch (b->op_type) {
            case BINARY_OP_ADD: case BINARY_OP_SUB: case BINARY_OP_MUL:
            case BINARY_OP_DIV: case BINARY_OP_MOD: case BINARY_OP_POW:
                return ast_is_numeric_expr(b->left) && ast_is_numeric_expr(b->right);
            default:
                return false;
        }
    }
    return false;
}

/* Two expressions written the same way: identifiers, properties, literals,
 * parameters, binary operators and function calls (name, DISTINCT,
 * arguments). Any other node type compares unequal. */
bool ast_expr_equal(const ast_node *a, const ast_node *b)
{
    if (a == b) return true;
    if (!a || !b || a->type != b->type) return false;
    switch (a->type) {
        case AST_NODE_IDENTIFIER:
            return strcmp(((const cypher_identifier *)a)->name, ((const cypher_identifier *)b)->name) == 0;
        case AST_NODE_PARAMETER: {
            const char *x = ((const cypher_parameter *)a)->name, *y = ((const cypher_parameter *)b)->name;
            return x && y && strcmp(x, y) == 0;
        }
        case AST_NODE_PROPERTY: {
            const cypher_property *x = (const cypher_property *)a, *y = (const cypher_property *)b;
            return x->property_name && y->property_name &&
                   strcmp(x->property_name, y->property_name) == 0 && ast_expr_equal(x->expr, y->expr);
        }
        case AST_NODE_LITERAL: {
            const cypher_literal *x = (const cypher_literal *)a, *y = (const cypher_literal *)b;
            if (x->literal_type != y->literal_type) return false;
            switch (x->literal_type) {
                case LITERAL_INTEGER: return x->value.integer == y->value.integer;
                case LITERAL_DECIMAL: return x->value.decimal == y->value.decimal;
                case LITERAL_BOOLEAN: return x->value.boolean == y->value.boolean;
                case LITERAL_STRING:  return x->value.string && y->value.string &&
                                             strcmp(x->value.string, y->value.string) == 0;
                default: return true;
            }
        }
        case AST_NODE_BINARY_OP: {
            const cypher_binary_op *x = (const cypher_binary_op *)a, *y = (const cypher_binary_op *)b;
            return x->op_type == y->op_type && ast_expr_equal(x->left, y->left) &&
                   ast_expr_equal(x->right, y->right);
        }
        case AST_NODE_FUNCTION_CALL: {
            const cypher_function_call *x = (const cypher_function_call *)a, *y = (const cypher_function_call *)b;
            if (!x->function_name || !y->function_name ||
                strcasecmp(x->function_name, y->function_name) != 0 || x->distinct != y->distinct)
                return false;
            int nx = x->args ? x->args->count : 0, ny = y->args ? y->args->count : 0;
            if (nx != ny) return false;
            for (int i = 0; i < nx; i++)
                if (!ast_expr_equal(x->args->items[i], y->args->items[i])) return false;
            return true;
        }
        default:
            return false;
    }
}

/* A double as SQL that every SQLite reads back as exactly that double
 * (GQLITE-T-0531). Decimal text is safe when its significand has at most 15
 * digits and its power of ten is at most 22. Then even a parser that computes
 * in double (SQLite before 3.53 on arm64) rounds once. Any other value is
 * written as its exact bits, _gql_f64(M, E) = M * 2^E. `1e-305` read back as
 * 9.999999999999999e-306 (TCK Literals5 [6] on SQLite 3.50). */
const char *gql_sql_real(char *buf, size_t buflen, double v)
{
    if (!buf || buflen == 0) return buf;
    if (isnan(v) || isinf(v) || v == 0.0) {
        snprintf(buf, buflen, v == 0.0 ? (signbit(v) ? "-0.0" : "0.0") : "%.17g", v);
        return buf;
    }
    char t[64];
    snprintf(t, sizeof(t), "%.15g", v);
    bool safe = strtod(t, NULL) == v;
    if (safe) {
        /* digits of the significand and its power of ten */
        int digits = 0, frac = 0, exp10 = 0;
        bool in_frac = false, leading = true;
        const char *p = t;
        if (*p == '-') p++;
        for (; *p && *p != 'e' && *p != 'E'; p++) {
            if (*p == '.') { in_frac = true; continue; }
            if (leading && *p == '0') { if (in_frac) frac++; continue; }
            leading = false;
            digits++;
            if (in_frac) frac++;
        }
        if (*p == 'e' || *p == 'E') exp10 = atoi(p + 1);
        /* trailing zeros of the integer digits do not count */
        int k = exp10 - frac;
        safe = digits <= 15 && k <= 22 && k >= -22;
    }
    if (safe) {
        snprintf(buf, buflen, "%s", t);
        if (!strpbrk(buf, ".eE") && strlen(buf) + 3 <= buflen) strcat(buf, ".0");
        return buf;
    }
    int e2 = 0;
    double m = frexp(v, &e2);
    long long mant = (long long)ldexp(m, 53);
    snprintf(buf, buflen, "_gql_f64(%lld, %d)", mant, e2 - 53);
    return buf;
}

/* Render a double as the shortest text that reads back as the same value. Keep
 * ".0" on a whole number, so that a float never reads back as an integer
 * (GQLITE-T-0403). "%g" kept 6 digits and dropped the ".0". */
const char *gql_format_double(char *buf, size_t buflen, double v)
{
    if (!buf || buflen == 0) return buf;
    if (isnan(v)) { snprintf(buf, buflen, "NaN"); return buf; }
    if (isinf(v)) { snprintf(buf, buflen, v > 0 ? "Infinity" : "-Infinity"); return buf; }
    snprintf(buf, buflen, "%.15g", v);
    if (strtod(buf, NULL) != v) snprintf(buf, buflen, "%.17g", v);
    if (!strpbrk(buf, ".eE") && strlen(buf) + 3 <= buflen) strcat(buf, ".0");
    return buf;
}
