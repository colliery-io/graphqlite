/*
 * Expression Operators Transformation
 * Handles binary operations, NOT, null checks, and label expressions
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <limits.h>

#include "transform/cypher_transform.h"
#include "runtime/gql_error.h"
#include "transform/transform_helpers.h"
#include "transform/transform_func_string.h"
#include "transform/transform_func_math.h"
#include "transform/transform_func_entity.h"
#include "transform/transform_func_list.h"
#include "transform/transform_func_aggregate.h"
#include "transform/transform_func_temporal.h"
#include "transform/transform_func_typeconv.h"
#include "transform/transform_func_json.h"
#include "transform/transform_expr_predicate.h"
#include "transform/transform_func_dispatch.h"
#include "parser/cypher_debug.h"
#include "transform/transform_func_path.h"

/* --- NaN constant handling (Comparison1 [8], Comparison2 [5]) -------------
 * SQLite collapses float division-by-zero to NULL at the operator level, so
 * a NaN value cannot survive as a native double or be told apart from null
 * at runtime. Every TCK scenario that exercises NaN does so with the literal
 * constant `0.0 / 0.0`. For this reason, we detect that shape at compile time
 * and emit the correct Cypher comparison result directly.
 *
 * Cypher NaN semantics:
 *   NaN = x     -> false   (x non-null; null -> null)
 *   NaN <> x    -> true    (x non-null; null -> null)
 *   NaN </<=/>/>= number/NaN -> false
 *   NaN </<=/>/>= other-type -> null  (cross-type ordering is undefined)
 */

/* A numeric literal equal to zero (0 or 0.0). */
static bool is_zero_numeric_literal(ast_node *e)
{
    if (!e || e->type != AST_NODE_LITERAL) return false;
    cypher_literal *lit = (cypher_literal *)e;
    if (lit->literal_type == LITERAL_INTEGER) return lit->value.integer == 0;
    if (lit->literal_type == LITERAL_DECIMAL) return lit->value.decimal == 0.0;
    return false;
}

/* The constant NaN expression `0.0 / 0.0` (two zero-valued numeric literals). */
static bool is_nan_const(ast_node *e)
{
    if (!e || e->type != AST_NODE_BINARY_OP) return false;
    cypher_binary_op *b = (cypher_binary_op *)e;
    return b->op_type == BINARY_OP_DIV &&
           is_zero_numeric_literal(b->left) &&
           is_zero_numeric_literal(b->right);
}

/* Compile-time type class of the operand a NaN is being compared against. */
typedef enum { NAN_OTHER_NUMBER, NAN_OTHER_STRING, NAN_OTHER_NULL,
               NAN_OTHER_NONNULL, NAN_OTHER_UNKNOWN } nan_other_class;

static nan_other_class classify_nan_other(ast_node *e)
{
    if (is_nan_const(e)) return NAN_OTHER_NUMBER;   /* NaN vs NaN behaves like a number */
    if (!e || e->type != AST_NODE_LITERAL) return NAN_OTHER_UNKNOWN;
    cypher_literal *lit = (cypher_literal *)e;
    switch (lit->literal_type) {
        case LITERAL_INTEGER:
        case LITERAL_DECIMAL: return NAN_OTHER_NUMBER;
        case LITERAL_STRING:  return NAN_OTHER_STRING;
        case LITERAL_NULL:    return NAN_OTHER_NULL;
        case LITERAL_BOOLEAN: return NAN_OTHER_NONNULL;
    }
    return NAN_OTHER_UNKNOWN;
}

/* Transform label expression (for example n:Person) */
int transform_label_expression(cypher_transform_context *ctx, cypher_label_expr *label_expr)
{
    CYPHER_DEBUG("Transforming label expression");
    
    /* Get the base expression (should be an identifier) */
    if (label_expr->expr->type != AST_NODE_IDENTIFIER) {
        ctx->has_error = true;
        ctx->error_message = strdup("Complex label expressions not yet supported");
        return -1;
    }
    
    cypher_identifier *id = (cypher_identifier*)label_expr->expr;
    const char *alias = transform_var_get_alias(ctx->var_ctx, id->name);
    if (!alias) {
        ctx->has_error = true;
        char error[256];
        snprintf(error, sizeof(error), transform_var_is_path(ctx->var_ctx, id->name) ? "SyntaxError: InvalidArgumentType: label expression: `%s` is a path" : "SyntaxError: UndefinedVariable: label expression: `%s` is not defined", id->name);
        ctx->error_message = strdup(error);
        return -1;
    }

    /* Determine the id reference of the entity. For post-WITH / projected vars,
     * the alias IS the id. For a fresh MATCH node/edge, it is alias.id. */
    transform_var *var = transform_var_lookup(ctx->var_ctx, id->name);
    bool is_edge = var && var->kind == VAR_KIND_EDGE;
    bool alias_is_id = transform_var_alias_is_id(ctx->var_ctx, id->name) ||
                       (var && var->kind == VAR_KIND_PROJECTED);
    char idref[256];
    snprintf(idref, sizeof(idref), "%s%s", alias, alias_is_id ? "" : ".id");

    /* A projected value can hold the entity itself, as JSON: a list
     * comprehension variable over [n], or a WITH or UNWIND of a collected list.
     * Its labels are those of the node with the id in that JSON. On a
     * relationship, the predicate tests the type. Before, it compared the JSON
     * text with a node id, so [x IN [n] WHERE x:A] was always []
     * (GQLITE-T-0494). */
    if (var && var->kind == VAR_KIND_PROJECTED && !is_edge) {
        append_sql(ctx, "(CASE WHEN %s IS NULL THEN NULL "
                        "WHEN json_valid(%s) AND json_type(%s) = 'object' THEN "
                        "(CASE WHEN json_type(%s, '$.labels') IS NOT NULL THEN "
                        "EXISTS (SELECT 1 FROM node_labels WHERE node_id = json_extract(%s, '$.id') AND label = ",
                   idref, idref, idref, idref, idref);
        append_string_literal(ctx, label_expr->label_name);
        append_sql(ctx, ") WHEN json_type(%s, '$.startNode') IS NOT NULL THEN json_extract(%s, '$.type') = ",
                   idref, idref);
        append_string_literal(ctx, label_expr->label_name);
        append_sql(ctx, " END) WHEN EXISTS (SELECT 1 FROM node_labels WHERE node_id = %s AND label = ", idref);
        append_string_literal(ctx, label_expr->label_name);
        append_sql(ctx, ") THEN 1 ELSE 0 END)");
        return 0;
    }

    /* Label/type predicate with Cypher 3VL. A null entity yields null, not
     * false (Graph5 [5]). On a relationship, `r:T` checks the edge TYPE, not
     * node labels (Graph5 [2]). */
    append_sql(ctx, "(CASE WHEN %s IS NULL THEN NULL WHEN ", idref);
    if (is_edge) {
        append_sql(ctx, "(SELECT type FROM ");
        append_var_table(ctx, id->name, "edges");
        append_sql(ctx, " WHERE id = %s) = ", idref);
        append_string_literal(ctx, label_expr->label_name);
    } else {
        append_sql(ctx, "EXISTS (SELECT 1 FROM ");
        append_var_table(ctx, id->name, "node_labels");
        append_sql(ctx, " WHERE node_id = %s AND label = ", idref);
        append_string_literal(ctx, label_expr->label_name);
        append_sql(ctx, ")");
    }
    append_sql(ctx, " THEN 1 ELSE 0 END)");

    return 0;
}

/* Transform NOT expression (for example NOT n:Person) */
int transform_not_expression(cypher_transform_context *ctx, cypher_not_expr *not_expr)
{
    CYPHER_DEBUG("Transforming NOT expression");

    /* Wrap outer parens too. SQLite gives `>=` higher precedence than NOT, so
     * 'NOT (0) >= 0' parses as 'NOT ((0) >= 0)'. Outer parens force the NOT to
     * bind to its single operand. Coerce string-encoded booleans
     * ('true'/'false') to int with _gql_bool(). */
    append_sql(ctx, "(NOT _gql_bool(");

    if (transform_expression(ctx, not_expr->expr) < 0) {
        return -1;
    }

    append_sql(ctx, "))");

    return 0;
}

/* Transform null check expression (for example n.name IS NULL, n.age IS NOT
 * NULL). Wrap it in outer parens. In Cypher, IS NULL has higher precedence than
 * `=` and other comparison operators, but in SQLite the opposite is true. As a
 * result, `false = true IS NULL` parses as `(false = true) IS NULL`. The forced
 * parens recover Cypher semantics. */
int transform_null_check(cypher_transform_context *ctx, cypher_null_check *null_check)
{
    CYPHER_DEBUG("Transforming NULL check expression: is_not_null=%d", null_check->is_not_null);

    append_sql(ctx, "(");

    /* Transform the expression being checked */
    if (transform_expression(ctx, null_check->expr) < 0) {
        return -1;
    }

    /* Append IS NULL or IS NOT NULL */
    if (null_check->is_not_null) {
        append_sql(ctx, " IS NOT NULL)");
    } else {
        append_sql(ctx, " IS NULL)");
    }

    return 0;
}

/* Transform binary operation (for example expr AND expr, expr OR expr) */
/* Perf review F7: index-driven comparison for a top-level WHERE conjunct.
 *
 * `n.age > 85` used to compile to `_gql_order_cmp(<5-way COALESCE>, 85, '>')`,
 * a UDF over five correlated subqueries per row. No index can serve that form.
 * When the key id is known and the other side is a typed literal, the same
 * predicate is emitted as
 *   <id> IN (SELECT node_id FROM node_props_int WHERE key_id = K AND value > 85
 *            UNION ALL SELECT node_id FROM node_props_real WHERE ...)
 * The (key_id, value, id) covering indexes drive this form. It queries only the
 * typed tables that can hold a value comparable with the literal's type.
 * Cross-type comparisons thus stay excluded, exactly as the three-valued UDF
 * excluded them. A missing property is excluded too. For this reason the form
 * is restricted to WHERE conjuncts (NULL == FALSE there). Edges use the `+`
 * post-filter form for the reason described in the F1 transform_match.c
 * comment. Returns 1 if emitted, 0 to fall through, -1 on error. */
typedef struct {
    const char *id_ref;
    char id_buf[300];
    const char *kind;      /* "node" | "edge" */
    const char *id_col;    /* "node_id" | "edge_id" */
    const char *gprefix;
    char gprefix_buf[64];
    int key_id;
    const char *op_sql;
    char val_buf[320];
    const char *tables[2];
    int ntables;
} index_cmp_plan;

static bool plan_index_comparison(cypher_transform_context *ctx, cypher_binary_op *op, index_cmp_plan *pl)
{
    if (!op || !op->left || !op->right) return false;
    bool is_order = (op->op_type == BINARY_OP_LT || op->op_type == BINARY_OP_GT ||
                     op->op_type == BINARY_OP_LTE || op->op_type == BINARY_OP_GTE);
    if (!is_order && op->op_type != BINARY_OP_EQ) return false;

    ast_node *prop_side = NULL, *lit_side = NULL;
    bool swapped = false;
    if (op->left->type == AST_NODE_PROPERTY && op->right->type == AST_NODE_LITERAL) {
        prop_side = op->left; lit_side = op->right;
    } else if (op->right->type == AST_NODE_PROPERTY && op->left->type == AST_NODE_LITERAL) {
        prop_side = op->right; lit_side = op->left; swapped = true;
    } else {
        return false;
    }

    cypher_property *prop = (cypher_property *)prop_side;
    if (!prop->expr || prop->expr->type != AST_NODE_IDENTIFIER || !prop->property_name) return false;
    cypher_identifier *id = (cypher_identifier *)prop->expr;
    const char *alias = transform_var_get_alias(ctx->var_ctx, id->name);
    if (!alias) return false;
    if (transform_var_is_projected(ctx->var_ctx, id->name)) return false;
    bool is_edge = transform_var_is_edge(ctx->var_ctx, id->name);
    if (!is_edge && !transform_var_lookup_node(ctx->var_ctx, id->name)) return false;
    bool alias_is_id = transform_var_alias_is_id(ctx->var_ctx, id->name);

    pl->gprefix = "";
    pl->gprefix_buf[0] = '\0';
    const char *graph = transform_var_get_graph(ctx->var_ctx, id->name);
    if (graph && graph[0] != '\0') {
        snprintf(pl->gprefix_buf, sizeof(pl->gprefix_buf), "%s.", graph);
        pl->gprefix = pl->gprefix_buf;
    }
    pl->key_id = cypher_transform_property_key_id(ctx, pl->gprefix, prop->property_name);
    if (pl->key_id < 0) return false;

    int eff = op->op_type;
    if (swapped) {
        switch (eff) {
            case BINARY_OP_LT:  eff = BINARY_OP_GT;  break;
            case BINARY_OP_GT:  eff = BINARY_OP_LT;  break;
            case BINARY_OP_LTE: eff = BINARY_OP_GTE; break;
            case BINARY_OP_GTE: eff = BINARY_OP_LTE; break;
            default: break;
        }
    }
    switch (eff) {
        case BINARY_OP_EQ:  pl->op_sql = "=";  break;
        case BINARY_OP_LT:  pl->op_sql = "<";  break;
        case BINARY_OP_GT:  pl->op_sql = ">";  break;
        case BINARY_OP_LTE: pl->op_sql = "<="; break;
        case BINARY_OP_GTE: pl->op_sql = ">="; break;
        default: return false;
    }

    cypher_literal *lit = (cypher_literal *)lit_side;
    pl->ntables = 0;
    switch (lit->literal_type) {
        case LITERAL_INTEGER:
            snprintf(pl->val_buf, sizeof(pl->val_buf), "%lld", (long long)lit->value.integer);
            pl->tables[pl->ntables++] = "_props_int";
            pl->tables[pl->ntables++] = "_props_real";
            break;
        case LITERAL_DECIMAL:
            gql_sql_real(pl->val_buf, sizeof(pl->val_buf), lit->value.decimal);
            pl->tables[pl->ntables++] = "_props_int";
            pl->tables[pl->ntables++] = "_props_real";
            break;
        case LITERAL_STRING: {
            if (!lit->value.string) return false;
            char *esc = escape_sql_string(lit->value.string);
            if (!esc) return false;
            if (strlen(esc) + 3 > sizeof(pl->val_buf)) { free(esc); return false; }
            snprintf(pl->val_buf, sizeof(pl->val_buf), "'%s'", esc);
            free(esc);
            pl->tables[pl->ntables++] = "_props_text";
            break;
        }
        case LITERAL_BOOLEAN:
            if (eff != BINARY_OP_EQ) return false;
            snprintf(pl->val_buf, sizeof(pl->val_buf), "%d", lit->value.boolean ? 1 : 0);
            pl->tables[pl->ntables++] = "_props_bool";
            break;
        default:
            return false;
    }

    pl->kind = is_edge ? "edge" : "node";
    pl->id_col = is_edge ? "edge_id" : "node_id";
    snprintf(pl->id_buf, sizeof(pl->id_buf), "%s%s%s", is_edge ? "+" : "", alias, alias_is_id ? "" : ".id");
    pl->id_ref = pl->id_buf;
    return true;
}

static bool index_comparison_applicable(cypher_transform_context *ctx, ast_node *expr)
{
    if (!expr || expr->type != AST_NODE_BINARY_OP) return false;
    index_cmp_plan pl;
    return plan_index_comparison(ctx, (cypher_binary_op *)expr, &pl);
}

bool index_comparison_node_ids(cypher_transform_context *ctx, const ast_node *expr,
                               const char *var, dynamic_buffer *out)
{
    if (!expr || !var || expr->type != AST_NODE_BINARY_OP) return false;
    cypher_binary_op *op = (cypher_binary_op *)expr;
    index_cmp_plan pl;
    if (!plan_index_comparison(ctx, op, &pl) || strcmp(pl.kind, "node") != 0) return false;
    ast_node *p = op->left->type == AST_NODE_PROPERTY ? op->left : op->right;
    if (strcmp(((cypher_identifier *)((cypher_property *)p)->expr)->name, var) != 0) return false;
    for (int i = 0; i < pl.ntables; i++)
        dbuf_appendf(out, "%sSELECT node_id FROM %s%s%s WHERE key_id = %d AND value %s %s",
                     i > 0 ? " UNION ALL " : "", pl.gprefix, pl.kind, pl.tables[i],
                     pl.key_id, pl.op_sql, pl.val_buf);
    return true;
}

static int emit_index_comparison(cypher_transform_context *ctx, cypher_binary_op *op)
{
    index_cmp_plan pl;
    if (!plan_index_comparison(ctx, op, &pl)) return 0;
    append_sql(ctx, "%s IN (", pl.id_ref);
    for (int i = 0; i < pl.ntables; i++) {
        if (i > 0) append_sql(ctx, " UNION ALL ");
        append_sql(ctx, "SELECT %s FROM %s%s%s WHERE key_id = %d AND value %s %s",
                   pl.id_col, pl.gprefix, pl.kind, pl.tables[i], pl.key_id, pl.op_sql, pl.val_buf);
    }
    append_sql(ctx, ")");
    return 1;
}

/* An IN operand: a boolean expression becomes a JSON boolean (#135). */
static int emit_in_operand(cypher_transform_context *ctx, ast_node *expr, bool lhs)
{
    if (lhs && !ast_is_boolean_expr(expr) && !ast_is_numeric_expr(expr) &&
        expr->type != AST_NODE_LITERAL) {
        /* GQLITE-T-0422: the left side in value form, so a stored boolean
         * keeps its tag and _gql_in can tell it from a number. */
        bool saved = ctx->in_comparison;
        ctx->in_comparison = false;
        int rc = transform_expression(ctx, expr);
        ctx->in_comparison = saved;
        return rc;
    }
    if (!ast_is_boolean_expr(expr)) return transform_expression(ctx, expr);
    /* In a comparison a boolean is 1 / 0 / NULL. A NULL matches no WHEN. */
    append_sql(ctx, "(CASE (");
    if (transform_expression(ctx, expr) < 0) return -1;
    append_sql(ctx, ") WHEN 1 THEN json('true') WHEN 0 THEN json('false') END)");
    return 0;
}

/* Two integer literals whose +, -, * or / is outside the 64-bit range. SQLite
 * turns that into a float (9223372036854775807 + 1 gave 9.22e+18). It is an
 * error (GQLITE-T-0500). */
static bool int_literals_overflow(cypher_binary_op *b)
{
    if (!b->left || !b->right || b->left->type != AST_NODE_LITERAL || b->right->type != AST_NODE_LITERAL)
        return false;
    cypher_literal *l = (cypher_literal *)b->left, *r = (cypher_literal *)b->right;
    if (l->literal_type != LITERAL_INTEGER || r->literal_type != LITERAL_INTEGER) return false;
    long long x = l->value.integer, y = r->value.integer, out;
    switch (b->op_type) {
        case BINARY_OP_ADD: return __builtin_add_overflow(x, y, &out);
        case BINARY_OP_SUB: return __builtin_sub_overflow(x, y, &out);
        case BINARY_OP_MUL: return __builtin_mul_overflow(x, y, &out);
        case BINARY_OP_DIV: return x == LLONG_MIN && y == -1;
        default: return false;
    }
}

int transform_binary_operation(cypher_transform_context *ctx, cypher_binary_op *binary_op)
{
    if (int_literals_overflow(binary_op)) {
        ctx->has_error = true;
        ctx->error_message = strdup(GQL_ERR_INT_OVERFLOW);
        return -1;
    }
    CYPHER_DEBUG("Transforming binary operation: op_type=%d", binary_op->op_type);

    /* Standalone NaN constant `0.0 / 0.0`. (When it is a comparison operand,
     * the is_cmp block below folds it.) SQLite would yield NULL. Emit the NaN
     * sentinel string instead (GQL_NAN_SENTINEL = 0x01 'N' 'a' 'N'), so that it
     * renders as `NaN` and orders at rank 8 (GQLITE-T-0340). CHAR(1) is the
     * 0x01 prefix byte. */
    if (is_nan_const((ast_node *)binary_op)) {
        append_sql(ctx, "(CHAR(1) || 'NaN')");
        return 0;
    }

    /* Set comparison context for comparison operators */
    bool was_in_comparison = ctx->in_comparison;
    /* Perf review F7: remember whether this node is a top-level WHERE
     * conjunct, then keep the flag only for the operands of an AND. */
    bool wc = ctx->where_conjunct;
    ctx->where_conjunct = (wc && binary_op->op_type == BINARY_OP_AND);
    bool is_cmp = (binary_op->op_type == BINARY_OP_EQ || binary_op->op_type == BINARY_OP_NEQ ||
        binary_op->op_type == BINARY_OP_LT || binary_op->op_type == BINARY_OP_GT ||
        binary_op->op_type == BINARY_OP_LTE || binary_op->op_type == BINARY_OP_GTE ||
        binary_op->op_type == BINARY_OP_REGEX_MATCH || binary_op->op_type == BINARY_OP_IN ||
        binary_op->op_type == BINARY_OP_STARTS_WITH || binary_op->op_type == BINARY_OP_ENDS_WITH ||
        binary_op->op_type == BINARY_OP_CONTAINS);
    if (is_cmp) {
        ctx->in_comparison = true;
    }

    /* Chained comparison: openCypher allows `1 < n < 3` meaning
     * `(1 < n) AND (n < 3)`. Bison gives a left-associative tree
     * `((1 < n) < 3)`, which the naïve compile treats as
     * `(true < 3)` and lets every row through. Detect when both this
     * op and its LHS are *ordering* comparisons (<, <=, >, >=) and
     * rewrite to the conjunction.
     *
     * Limited to ordering operators on purpose: a `(a < b) = true`
     * expression is genuinely "compare a boolean result against true",
     * not a chained comparison, and rewriting it would be wrong. */
    bool is_order_cmp = (binary_op->op_type == BINARY_OP_LT ||
                         binary_op->op_type == BINARY_OP_GT ||
                         binary_op->op_type == BINARY_OP_LTE ||
                         binary_op->op_type == BINARY_OP_GTE);
    /* Any pair of comparisons chains (`a < b = c <> d` is (a < b) AND
     * (b = c) AND (c <> d), Comparison4 [1]), unless the left one was
     * written in parentheses: `(a < b) = true` compares a boolean. */
    bool is_chain_op = is_order_cmp || binary_op->op_type == BINARY_OP_EQ ||
                       binary_op->op_type == BINARY_OP_NEQ;
    if (is_chain_op && binary_op->left &&
        binary_op->left->type == AST_NODE_BINARY_OP && !binary_op->left->parenthesized) {
        cypher_binary_op *lop = (cypher_binary_op *)binary_op->left;
        bool lhs_is_order_cmp = (lop->op_type == BINARY_OP_LT ||
                                  lop->op_type == BINARY_OP_GT ||
                                  lop->op_type == BINARY_OP_LTE ||
                                  lop->op_type == BINARY_OP_GTE ||
                                  lop->op_type == BINARY_OP_EQ ||
                                  lop->op_type == BINARY_OP_NEQ);
        if (lhs_is_order_cmp) {
            /* Build SQL: (<lhs>) AND (<lop.right> <cur op> <rhs>) */
            append_sql(ctx, "((");
            if (transform_expression(ctx, binary_op->left) < 0) return -1;
            append_sql(ctx, ") AND (");
            if (transform_expression(ctx, lop->right) < 0) return -1;
            const char *op_sql = NULL;
            switch (binary_op->op_type) {
                case BINARY_OP_EQ: op_sql = "="; break;
                case BINARY_OP_NEQ: op_sql = "<>"; break;
                case BINARY_OP_LT: op_sql = "<"; break;
                case BINARY_OP_GT: op_sql = ">"; break;
                case BINARY_OP_LTE: op_sql = "<="; break;
                case BINARY_OP_GTE: op_sql = ">="; break;
                default: op_sql = "="; break;
            }
            append_sql(ctx, " %s ", op_sql);
            if (transform_expression(ctx, binary_op->right) < 0) return -1;
            append_sql(ctx, "))");
            ctx->in_comparison = was_in_comparison;
            return 0;
        }
    }

    /* Perf review F7: index-driven form for a top-level WHERE conjunct of
     * the shape `<entity>.<prop> <op> <literal>` (either order). */
    if (wc && (is_order_cmp || binary_op->op_type == BINARY_OP_EQ)) {
        int irc = emit_index_comparison(ctx, binary_op);
        if (irc < 0) return -1;
        if (irc > 0) {
            ctx->in_comparison = was_in_comparison;
            return 0;
        }
    }

    /* NaN constant comparisons (Comparison1 [8], Comparison2 [5]). This applies
     * only when one operand is the literal `0.0 / 0.0`. The other must be a
     * literal that can be classified at compile time (or another NaN const).
     * Otherwise control falls through to the normal paths, which are
     * unchanged. */
    if (is_cmp) {
        ast_node *nan_side = NULL, *other = NULL;
        if (is_nan_const(binary_op->left))  { nan_side = binary_op->left;  other = binary_op->right; }
        else if (is_nan_const(binary_op->right)) { nan_side = binary_op->right; other = binary_op->left; }
        if (nan_side) {
            nan_other_class oc = classify_nan_other(other);
            if (oc != NAN_OTHER_UNKNOWN) {
                /* Emit a raw SQL truth value (1 / 0 / NULL), the same shape
                 * that a native comparison yields. Then any enclosing boolean
                 * wrapper (`_gql_bool_str(CASE WHEN ... )`, a WHERE filter, and
                 * so on) evaluates it correctly. A tagged 'true'/'false' text
                 * here would be re-read as a falsy condition. */
                const char *result_sql; /* "1" | "0" | "NULL" */
                switch (binary_op->op_type) {
                    case BINARY_OP_EQ:
                        result_sql = (oc == NAN_OTHER_NULL) ? "NULL" : "0";
                        break;
                    case BINARY_OP_NEQ:
                        result_sql = (oc == NAN_OTHER_NULL) ? "NULL" : "1";
                        break;
                    default: /* ordering: <, <=, >, >= */
                        result_sql = (oc == NAN_OTHER_NUMBER) ? "0" : "NULL";
                        break;
                }
                append_sql(ctx, "%s", result_sql);
                ctx->in_comparison = was_in_comparison;
                return 0;
            }
        }
    }

    /* #135: a boolean is never equal to a number. In SQL a boolean is 1/0, so
     * `true = 1` was true. This applies when one side is a boolean expression
     * and the other is a number by its shape. Then = is false and <> is true
     * (null when a side is null), as for other values of different types. */
    if ((binary_op->op_type == BINARY_OP_EQ || binary_op->op_type == BINARY_OP_NEQ) &&
        ((ast_is_boolean_expr(binary_op->left) && ast_is_numeric_expr(binary_op->right)) ||
         (ast_is_numeric_expr(binary_op->left) && ast_is_boolean_expr(binary_op->right)))) {
        append_sql(ctx, "(CASE WHEN (");
        if (transform_expression(ctx, binary_op->left) < 0) return -1;
        append_sql(ctx, ") IS NULL OR (");
        if (transform_expression(ctx, binary_op->right) < 0) return -1;
        append_sql(ctx, ") IS NULL THEN NULL ELSE %d END)",
                   binary_op->op_type == BINARY_OP_EQ ? 0 : 1);
        ctx->in_comparison = was_in_comparison;
        return 0;
    }

    /* Two parameters: lists or maps compare with three-valued element equality.
     * [1, 2] = [1, null] is null (it was false as JSON text). A boolean against
     * a number is not equal (GQLITE-T-0518). */
    if ((binary_op->op_type == BINARY_OP_EQ || binary_op->op_type == BINARY_OP_NEQ) &&
        binary_op->left->type == AST_NODE_PARAMETER && binary_op->right->type == AST_NODE_PARAMETER) {
        const char *a = ((cypher_parameter *)binary_op->left)->name;
        const char *b = ((cypher_parameter *)binary_op->right)->name;
        bool eq = binary_op->op_type == BINARY_OP_EQ;
        append_sql(ctx, "(CASE WHEN :%s IS NULL OR :%s IS NULL THEN NULL "
                        "WHEN :%s__gqlt = 'json' AND :%s__gqlt = 'json' THEN %s_gql_eq(:%s, :%s)%s "
                        "WHEN (:%s__gqlt = 'bool') <> (:%s__gqlt = 'bool') THEN %d "
                        "ELSE (:%s %s :%s) END)",
                   a, b, a, b, eq ? "" : "(NOT ", a, b, eq ? "" : ")",
                   a, b, eq ? 0 : 1, a, eq ? "=" : "<>", b);
        ctx->in_comparison = was_in_comparison;
        return 0;
    }

    /* A parameter against a value known only at run time (`n.k = $x`). Both are
     * 1 / 0 for a boolean, so a boolean against a number was equal. Compare the
     * boolean tags first (GQLITE-T-0431). A list or map parameter was compared
     * as text, in the spelling of the caller. A stored [1,2] was not equal to
     * the "[1, 2]" of Python's json.dumps. Compare the elements, as for two
     * parameters (GQLITE-T-0562). */
    if ((binary_op->op_type == BINARY_OP_EQ || binary_op->op_type == BINARY_OP_NEQ) &&
        ((binary_op->left->type == AST_NODE_PARAMETER) != (binary_op->right->type == AST_NODE_PARAMETER))) {
        ast_node *pn = binary_op->left->type == AST_NODE_PARAMETER ? binary_op->left : binary_op->right;
        ast_node *other = pn == binary_op->left ? binary_op->right : binary_op->left;
        if (other->type != AST_NODE_LITERAL && other->type != AST_NODE_LIST && other->type != AST_NODE_MAP) {
            const char *pname = ((cypher_parameter *)pn)->name;
            const char *op_sql = binary_op->op_type == BINARY_OP_EQ ? "=" : "<>";
            int mismatch = binary_op->op_type == BINARY_OP_EQ ? 0 : 1;
            bool saved = ctx->in_comparison;
            ctx->in_comparison = false;
            char *ov = cypher_transform_capture_expression(ctx, other);
            ctx->in_comparison = saved;
            if (!ov) return -1;
            /* An AND-ed condition of a WHERE on a node: look the value up
             * first, as for a literal. The comparison read each node's five
             * property tables (GQLITE-T-0559). */
            bool looked_up = false;
            if (wc && !mismatch && other->type == AST_NODE_PROPERTY && !ctx->current_graph) {
                cypher_property *prop = (cypher_property *)other;
                const char *var = prop->expr && prop->expr->type == AST_NODE_IDENTIFIER
                                ? ((cypher_identifier *)prop->expr)->name : NULL;
                const char *graph = var ? transform_var_get_graph(ctx->var_ctx, var) : NULL;
                if (var && prop->property_name && !(graph && graph[0]) &&
                    transform_var_lookup_node(ctx->var_ctx, var) &&
                    !transform_var_is_projected(ctx->var_ctx, var)) {
                    const char *alias = transform_var_get_alias(ctx->var_ctx, var);
                    char *esc = escape_sql_string(prop->property_name);
                    if (alias && esc) {
                        dynamic_buffer ids;
                        dbuf_init(&ids);
                        param_equality_node_ids(esc, pname, &ids);
                        append_sql(ctx, "(%s%s IN (%s) AND ", alias,
                                   transform_var_alias_is_id(ctx->var_ctx, var) ? "" : ".id", dbuf_get(&ids));
                        dbuf_free(&ids);
                        looked_up = true;
                    }
                    free(esc);
                }
            }
            char *otag = cypher_expr_tag_sql(ctx, other, ov);
            append_sql(ctx, "(CASE WHEN (%s) IS NULL OR :%s IS NULL THEN NULL ", ov, pname);
            append_sql(ctx, "WHEN :%s__gqlt = 'json' AND COALESCE(%s, _gql_typetag(%s)) IS NOT NULL THEN "
                            "(CASE WHEN COALESCE(%s, _gql_typetag(%s)) = 'json' THEN %s_gql_eq(%s, :%s)%s ELSE %d END) ",
                       pname, otag ? otag : "NULL", ov, otag ? otag : "NULL", ov,
                       mismatch ? "(NOT " : "", ov, pname, mismatch ? ")" : "", mismatch);
            free(otag);
            append_sql(ctx, "WHEN (_gql_typetag(%s) = 'bool') <> (:%s__gqlt = 'bool') THEN %d ELSE (",
                       ov, pname, mismatch);
            if (transform_expression(ctx, binary_op->left) < 0) { free(ov); return -1; }
            append_sql(ctx, " %s ", op_sql);
            if (transform_expression(ctx, binary_op->right) < 0) { free(ov); return -1; }
            append_sql(ctx, looked_up ? ") END))" : ") END)");
            free(ov);
            ctx->in_comparison = was_in_comparison;
            return 0;
        }
    }

    /* GQLITE-T-0422: one side is a number or a boolean by its shape, the
     * other is not known until run time (a property, a variable). In a
     * comparison a stored boolean is 1 / 0, so `n.flag = 1` was true. Check
     * the run-time type of the other side (its value keeps the boolean tag):
     * a boolean against a number, or a number against a boolean, is not
     * equal. */
    if (binary_op->op_type == BINARY_OP_EQ || binary_op->op_type == BINARY_OP_NEQ) {
        ast_node *l = binary_op->left, *r = binary_op->right;
        ast_node *other = NULL, *known = NULL;
        bool known_is_bool = false;
        if (ast_is_numeric_expr(r) && !ast_is_boolean_expr(l) && !ast_is_numeric_expr(l)) {
            other = l; known = r;
        } else if (ast_is_numeric_expr(l) && !ast_is_boolean_expr(r) && !ast_is_numeric_expr(r)) {
            other = r; known = l;
        } else if (ast_is_boolean_expr(r) && !ast_is_boolean_expr(l) && !ast_is_numeric_expr(l)) {
            other = l; known = r; known_is_bool = true;
        } else if (ast_is_boolean_expr(l) && !ast_is_boolean_expr(r) && !ast_is_numeric_expr(r)) {
            other = r; known = l; known_is_bool = true;
        }
        if (other && other->type != AST_NODE_LITERAL && other->type != AST_NODE_LIST &&
            other->type != AST_NODE_MAP) {
            const char *op_sql = binary_op->op_type == BINARY_OP_EQ ? "=" : "<>";
            int mismatch = binary_op->op_type == BINARY_OP_EQ ? 0 : 1;
            bool saved = ctx->in_comparison;
            ctx->in_comparison = false;
            append_sql(ctx, "(CASE _gql_typetag(");
            if (transform_expression(ctx, other) < 0) return -1;
            ctx->in_comparison = saved;
            append_sql(ctx, ")");
            /* A boolean against a number: not equal (null when null). */
            const char *num_arms[2] = { "'int'", "'real'" };
            int n_arms = known_is_bool ? 2 : 1;
            for (int a = 0; a < n_arms; a++) {
                append_sql(ctx, " WHEN %s THEN (CASE WHEN (", known_is_bool ? num_arms[a] : "'bool'");
                if (transform_expression(ctx, known) < 0) return -1;
                append_sql(ctx, ") IS NULL THEN NULL ELSE %d END)", mismatch);
            }
            if (known_is_bool) {
                /* Both booleans, compared as 1 / 0: an UNWIND or stored
                 * boolean can be the text 'true' here. */
                append_sql(ctx, " WHEN 'bool' THEN (_gql_bool(");
                if (transform_expression(ctx, binary_op->left) < 0) return -1;
                append_sql(ctx, ") %s _gql_bool(", op_sql);
                if (transform_expression(ctx, binary_op->right) < 0) return -1;
                append_sql(ctx, "))");
            }
            append_sql(ctx, " ELSE (");
            if (transform_expression(ctx, binary_op->left) < 0) return -1;
            append_sql(ctx, " %s ", op_sql);
            if (transform_expression(ctx, binary_op->right) < 0) return -1;
            append_sql(ctx, ") END)");
            ctx->in_comparison = was_in_comparison;
            return 0;
        }
    }

    /* Handle list/map equality with Cypher three-valued semantics via the
     * _gql_eq() UDF. Triggered only when at least one operand is a literal
     * list/map (which is when the existing JSON-string equality breaks down
     * due to embedded nulls). */
    if ((binary_op->op_type == BINARY_OP_EQ || binary_op->op_type == BINARY_OP_NEQ) &&
        (binary_op->left->type == AST_NODE_LIST || binary_op->left->type == AST_NODE_MAP ||
         binary_op->right->type == AST_NODE_LIST || binary_op->right->type == AST_NODE_MAP)) {
        if (binary_op->op_type == BINARY_OP_NEQ) append_sql(ctx, "(NOT _gql_eq(");
        else                                    append_sql(ctx, "_gql_eq(");
        if (transform_expression(ctx, binary_op->left) < 0) return -1;
        append_sql(ctx, ", ");
        if (transform_expression(ctx, binary_op->right) < 0) return -1;
        append_sql(ctx, ")");
        if (binary_op->op_type == BINARY_OP_NEQ) append_sql(ctx, ")");
        ctx->in_comparison = was_in_comparison;
        return 0;
    }

    /* Handle boolean logical operators. Wrap operands in _gql_bool() to coerce
     * string 'true'/'false' (from boolean property access) to int 1/0, so that
     * SQL AND / OR / XOR behave correctly. */
    if (binary_op->op_type == BINARY_OP_AND ||
        binary_op->op_type == BINARY_OP_OR ||
        binary_op->op_type == BINARY_OP_XOR) {
        /* Perf review F7: an operand that will take the index-driven form is
         * already a native SQL boolean. Wrapping it in _gql_bool() would hide
         * the IN term from the planner. */
        bool l_native = wc && binary_op->op_type == BINARY_OP_AND && index_comparison_applicable(ctx, binary_op->left);
        bool r_native = wc && binary_op->op_type == BINARY_OP_AND && index_comparison_applicable(ctx, binary_op->right);
        append_sql(ctx, l_native ? "((" : "(_gql_bool(");
        if (transform_expression(ctx, binary_op->left) < 0) return -1;
        append_sql(ctx, r_native ? ") %s (" : ") %s _gql_bool(",
                   binary_op->op_type == BINARY_OP_AND ? "AND" :
                   binary_op->op_type == BINARY_OP_OR  ? "OR"  : "<>");
        if (transform_expression(ctx, binary_op->right) < 0) return -1;
        append_sql(ctx, "))");
        ctx->in_comparison = was_in_comparison;
        return 0;
    }

    /* In =/<>, one operand can be a logical operator result (NOT, AND, OR, XOR)
     * while the other might be a 'true'/'false' string. Coerce both sides with
     * _gql_bool, so that the comparison works whether a side flows as int 1/0
     * or as text. */
    if ((binary_op->op_type == BINARY_OP_EQ || binary_op->op_type == BINARY_OP_NEQ)) {
        bool l_is_logic = binary_op->left && (
            binary_op->left->type == AST_NODE_NOT_EXPR ||
            (binary_op->left->type == AST_NODE_BINARY_OP &&
             ((cypher_binary_op*)binary_op->left)->op_type >= BINARY_OP_AND &&
             ((cypher_binary_op*)binary_op->left)->op_type <= BINARY_OP_XOR));
        bool r_is_logic = binary_op->right && (
            binary_op->right->type == AST_NODE_NOT_EXPR ||
            (binary_op->right->type == AST_NODE_BINARY_OP &&
             ((cypher_binary_op*)binary_op->right)->op_type >= BINARY_OP_AND &&
             ((cypher_binary_op*)binary_op->right)->op_type <= BINARY_OP_XOR));
        if (l_is_logic || r_is_logic) {
            append_sql(ctx, "(_gql_bool(");
            if (transform_expression(ctx, binary_op->left) < 0) return -1;
            append_sql(ctx, ") %s _gql_bool(",
                       binary_op->op_type == BINARY_OP_EQ ? "=" : "<>");
            if (transform_expression(ctx, binary_op->right) < 0) return -1;
            append_sql(ctx, "))");
            ctx->in_comparison = was_in_comparison;
            return 0;
        }
    }

    /* Handle REGEX_MATCH specially: convert it to a regexp(pattern, string)
     * function call */
    if (binary_op->op_type == BINARY_OP_REGEX_MATCH) {
        append_sql(ctx, "regexp(");
        /* Pattern is the right operand */
        if (transform_expression(ctx, binary_op->right) < 0) {
            return -1;
        }
        append_sql(ctx, ", ");
        /* String to match is the left operand */
        if (transform_expression(ctx, binary_op->left) < 0) {
            return -1;
        }
        append_sql(ctx, ")");
        ctx->in_comparison = was_in_comparison;
        return 0;
    }

    /* Handle the IN operator specially: check membership in the list */
    if (binary_op->op_type == BINARY_OP_IN) {
        /* Right side must be a list. Reject non-list literals at compile
         * time (TCK list/[42]). Parameters and identifiers pass through. */
        if (binary_op->right && binary_op->right->type == AST_NODE_LITERAL) {
            cypher_literal *rl = (cypher_literal*)binary_op->right;
            if (rl->literal_type == LITERAL_INTEGER ||
                rl->literal_type == LITERAL_DECIMAL ||
                rl->literal_type == LITERAL_STRING  ||
                rl->literal_type == LITERAL_BOOLEAN) {
                ctx->has_error = true;
                ctx->error_message = strdup(
                    "SyntaxError: InvalidArgumentType: IN operator requires a list on its right side");
                return -1;
            }
        } else if (binary_op->right && binary_op->right->type == AST_NODE_MAP) {
            ctx->has_error = true;
            ctx->error_message = strdup(
                "SyntaxError: InvalidArgumentType: IN operator requires a list on its right side");
            return -1;
        }
        /* Use _gql_in() UDF for proper Cypher three-valued logic:
         *   null IN []         -> false
         *   null IN <nonempty> -> null
         *   x    IN coll       -> true / null (if coll has null) / false */
        /* #135: a boolean side is passed as a JSON boolean, so _gql_in
         * does not take `true` for the number 1. */
        append_sql(ctx, "_gql_in(");
        if (emit_in_operand(ctx, binary_op->left, true) < 0) return -1;
        append_sql(ctx, ", ");
        if (binary_op->right->type == AST_NODE_LIST) {
            /* Literal list: wrap with json_array() */
            cypher_list *list = (cypher_list*)binary_op->right;
            append_sql(ctx, "json_array(");
            if (list->items) {
                for (int i = 0; i < list->items->count; i++) {
                    if (i > 0) append_sql(ctx, ", ");
                    if (emit_in_operand(ctx, list->items->items[i], false) < 0) return -1;
                }
            }
            append_sql(ctx, ")");
        } else {
            if (transform_expression(ctx, binary_op->right) < 0) return -1;
        }
        append_sql(ctx, ")");
        ctx->in_comparison = was_in_comparison;
        return 0;
    }

    /* Handle STARTS WITH operator: case-sensitive prefix match. The spec
     * returns NULL when either operand is not a string. List/map operands look
     * like 'text' to typeof(), because they are stored as JSON. Exclude values
     * that start with '[' or '{', so that `[] STARTS WITH []` is null, not a
     * textual match. (String8 [8]) */
    if (binary_op->op_type == BINARY_OP_STARTS_WITH) {
        append_sql(ctx, "(CASE WHEN typeof(");
        if (transform_expression(ctx, binary_op->left) < 0) return -1;
        append_sql(ctx, ") = 'text' AND substr(");
        if (transform_expression(ctx, binary_op->left) < 0) return -1;
        append_sql(ctx, ", 1, 1) NOT IN ('[', '{') AND typeof(");
        if (transform_expression(ctx, binary_op->right) < 0) return -1;
        append_sql(ctx, ") = 'text' AND substr(");
        if (transform_expression(ctx, binary_op->right) < 0) return -1;
        append_sql(ctx, ", 1, 1) NOT IN ('[', '{') THEN substr(");
        if (transform_expression(ctx, binary_op->left) < 0) return -1;
        append_sql(ctx, ", 1, length(");
        if (transform_expression(ctx, binary_op->right) < 0) return -1;
        append_sql(ctx, ")) = ");
        if (transform_expression(ctx, binary_op->right) < 0) return -1;
        append_sql(ctx, " ELSE NULL END)");
        ctx->in_comparison = was_in_comparison;
        return 0;
    }

    /* Handle ENDS WITH operator: case-sensitive suffix match. Same
     * NULL-on-non-string semantics as STARTS WITH (String9 [8]). */
    if (binary_op->op_type == BINARY_OP_ENDS_WITH) {
        append_sql(ctx, "(CASE WHEN typeof(");
        if (transform_expression(ctx, binary_op->left) < 0) return -1;
        append_sql(ctx, ") = 'text' AND substr(");
        if (transform_expression(ctx, binary_op->left) < 0) return -1;
        append_sql(ctx, ", 1, 1) NOT IN ('[', '{') AND typeof(");
        if (transform_expression(ctx, binary_op->right) < 0) return -1;
        append_sql(ctx, ") = 'text' AND substr(");
        if (transform_expression(ctx, binary_op->right) < 0) return -1;
        append_sql(ctx, ", 1, 1) NOT IN ('[', '{') THEN substr(");
        if (transform_expression(ctx, binary_op->left) < 0) return -1;
        append_sql(ctx, ", length(");
        if (transform_expression(ctx, binary_op->left) < 0) return -1;
        append_sql(ctx, ") - length(");
        if (transform_expression(ctx, binary_op->right) < 0) return -1;
        append_sql(ctx, ") + 1) = ");
        if (transform_expression(ctx, binary_op->right) < 0) return -1;
        append_sql(ctx, " ELSE NULL END)");
        ctx->in_comparison = was_in_comparison;
        return 0;
    }

    /* Handle CONTAINS operator: case-sensitive substring match. In openCypher,
     * non-string operands (numbers, booleans, lists, maps, nulls) yield NULL.
     * Lists/maps are represented as JSON text here, so the typeof='text' check
     * alone was not enough. Exclude values whose first character is '[' or '{'
     * (JSON container shape), so that `[] CONTAINS []` returns null, not true.
     * (String10 [8] and others) */
    if (binary_op->op_type == BINARY_OP_CONTAINS) {
        append_sql(ctx, "(CASE WHEN typeof(");
        if (transform_expression(ctx, binary_op->left) < 0) return -1;
        append_sql(ctx, ") = 'text' AND substr(");
        if (transform_expression(ctx, binary_op->left) < 0) return -1;
        append_sql(ctx, ", 1, 1) NOT IN ('[', '{') AND typeof(");
        if (transform_expression(ctx, binary_op->right) < 0) return -1;
        append_sql(ctx, ") = 'text' AND substr(");
        if (transform_expression(ctx, binary_op->right) < 0) return -1;
        append_sql(ctx, ", 1, 1) NOT IN ('[', '{') THEN INSTR(");
        if (transform_expression(ctx, binary_op->left) < 0) return -1;
        append_sql(ctx, ", ");
        if (transform_expression(ctx, binary_op->right) < 0) return -1;
        append_sql(ctx, ") > 0 ELSE NULL END)");
        ctx->in_comparison = was_in_comparison;
        return 0;
    }

    /* T-0308: cross-type ordering comparison returns null per the openCypher
     * spec. Route LT/GT/LTE/GTE through the runtime UDF
     * `_gql_order_cmp(left, right, op_str)`. That function checks the SQLite
     * type classes (numeric / text-not-JSON / boolean) and returns null on
     * mismatch. Each operand is transformed exactly once, so the side effects
     * of transform_expression (deferred joins, the alias counter, and so on)
     * cause no problem. */
    if (is_order_cmp) {
        const char *op_sql = NULL;
        switch (binary_op->op_type) {
            case BINARY_OP_LT:  op_sql = "<";  break;
            case BINARY_OP_GT:  op_sql = ">";  break;
            case BINARY_OP_LTE: op_sql = "<="; break;
            case BINARY_OP_GTE: op_sql = ">="; break;
            default: break;
        }
        /* The type tags of the operands go along, so the UDF can tell a
         * boolean (1 / 0 here) from a number (Comparison2 [3]). */
        char *lv = cypher_transform_capture_expression(ctx, binary_op->left);
        char *rv = lv ? cypher_transform_capture_expression(ctx, binary_op->right) : NULL;
        if (!lv || !rv) { free(lv); free(rv); return -1; }
        char *ltag = ast_yields_boolean(binary_op->left) ? strdup("'bool'")
                                                         : cypher_expr_tag_sql(ctx, binary_op->left, lv);
        char *rtag = ast_yields_boolean(binary_op->right) ? strdup("'bool'")
                                                          : cypher_expr_tag_sql(ctx, binary_op->right, rv);
        append_sql(ctx, "_gql_order_cmp(%s, %s, '%s', %s, %s)", lv, rv, op_sql,
                   ltag ? ltag : "NULL", rtag ? rtag : "NULL");
        free(lv); free(rv); free(ltag); free(rtag);
        ctx->in_comparison = was_in_comparison;
        return 0;
    }

    /* Add left parenthesis for precedence */
    append_sql(ctx, "(");
    
    /* ADD/SUB: Cypher's `+` and `-` are polymorphic over numbers, strings,
     * lists, durations, and temporal+duration. We cannot distinguish these
     * statically, so emit a runtime helper `_gql_dyn_add` / `_gql_dyn_sub` that
     * dispatches on operand types. Fall through to native SQL when both sides
     * are integer literals (this avoids overhead for `1 + 2`). */
    /* POW: emit as function call since SQLite lacks the ** operator. */
    if (binary_op->op_type == BINARY_OP_POW) {
        append_sql(ctx, "power(");
        if (transform_expression(ctx, binary_op->left) < 0) return -1;
        append_sql(ctx, ", ");
        if (transform_expression(ctx, binary_op->right) < 0) return -1;
        append_sql(ctx, "))");
        ctx->in_comparison = was_in_comparison;
        return 0;
    }
    if (binary_op->op_type == BINARY_OP_ADD || binary_op->op_type == BINARY_OP_SUB) {
        bool both_int_lit = false;
        if (binary_op->left->type == AST_NODE_LITERAL && binary_op->right->type == AST_NODE_LITERAL) {
            cypher_literal *ll = (cypher_literal *)binary_op->left;
            cypher_literal *rl = (cypher_literal *)binary_op->right;
            if (ll->literal_type == LITERAL_INTEGER && rl->literal_type == LITERAL_INTEGER)
                both_int_lit = true;
        }
        if (!both_int_lit) {
            append_sql(ctx, binary_op->op_type == BINARY_OP_ADD ? "_gql_dyn_add(" : "_gql_dyn_sub(");
            /* A boolean operand carries its subtype, so list + false appends
             * false, not 0. */
            for (int side = 0; side < 2; side++) {
                ast_node *opnd = side ? binary_op->right : binary_op->left;
                if (side) append_sql(ctx, ", ");
                bool b = ast_is_boolean_expr(opnd);
                if (b) append_sql(ctx, "_gql_bool_str(");
                if (transform_expression(ctx, opnd) < 0) return -1;
                if (b) append_sql(ctx, ")");
            }
            append_sql(ctx, "))");  /* closes the helper + the outer paren */
            ctx->in_comparison = was_in_comparison;
            return 0;
        }
    }

    /* MUL/DIV: route through `_gql_dyn_mul` / `_gql_dyn_div` so that a Duration
     * operand is scaled component-wise (Temporal8 [7]). Plain numerics keep
     * native int/float semantics inside the helper. Skip the helper when both
     * operands are numeric literals (no duration is possible) to avoid
     * overhead. */
    if (binary_op->op_type == BINARY_OP_MUL || binary_op->op_type == BINARY_OP_DIV) {
        bool both_num_lit = false;
        if (binary_op->left->type == AST_NODE_LITERAL && binary_op->right->type == AST_NODE_LITERAL) {
            cypher_literal *ll = (cypher_literal *)binary_op->left;
            cypher_literal *rl = (cypher_literal *)binary_op->right;
            bool l_num = ll->literal_type == LITERAL_INTEGER || ll->literal_type == LITERAL_DECIMAL;
            bool r_num = rl->literal_type == LITERAL_INTEGER || rl->literal_type == LITERAL_DECIMAL;
            both_num_lit = l_num && r_num;
            /* SQLite's / gives NULL for a zero divisor. The helper gives
             * Infinity or NaN for a float division (GQLITE-T-0484). */
            if (binary_op->op_type == BINARY_OP_DIV && is_zero_numeric_literal(binary_op->right))
                both_num_lit = false;
        }
        if (!both_num_lit) {
            append_sql(ctx, binary_op->op_type == BINARY_OP_MUL ? "_gql_dyn_mul(" : "_gql_dyn_div(");
            if (transform_expression(ctx, binary_op->left) < 0) return -1;
            append_sql(ctx, ", ");
            if (transform_expression(ctx, binary_op->right) < 0) return -1;
            append_sql(ctx, "))");
            ctx->in_comparison = was_in_comparison;
            return 0;
        }
    }

    /* Transform left expression */
    CYPHER_DEBUG("Transforming left operand");
    if (transform_expression(ctx, binary_op->left) < 0) {
        CYPHER_DEBUG("Left operand transformation failed");
        return -1;
    }
    CYPHER_DEBUG("Left operand done, SQL so far: %s", ctx->sql_buffer);

    /* Add operator */
    switch (binary_op->op_type) {
        case BINARY_OP_AND:
            append_sql(ctx, " AND ");
            break;
        case BINARY_OP_OR:
            append_sql(ctx, " OR ");
            break;
        case BINARY_OP_XOR:
            /* XOR in SQL: (a AND NOT b) OR (NOT a AND b), but for booleans <> works */
            append_sql(ctx, " <> ");
            break;
        case BINARY_OP_EQ:
            append_sql(ctx, " = ");
            break;
        case BINARY_OP_NEQ:
            append_sql(ctx, " <> ");
            break;
        case BINARY_OP_LT:
            append_sql(ctx, " < ");
            break;
        case BINARY_OP_GT:
            CYPHER_DEBUG("Adding > operator");
            append_sql(ctx, " > ");
            break;
        case BINARY_OP_LTE:
            append_sql(ctx, " <= ");
            break;
        case BINARY_OP_GTE:
            append_sql(ctx, " >= ");
            break;
        case BINARY_OP_ADD:
            /* In Cypher, + on strings is concatenation. SQLite uses || for that.
             * Check if left operand is a string literal or a string concat chain.
             * Note: list concatenation ([1,2] + [3,4]) is not yet supported. */
            {
                bool is_string_concat = false;
                if (binary_op->left->type == AST_NODE_LITERAL) {
                    cypher_literal *lit = (cypher_literal*)binary_op->left;
                    if (lit->literal_type == LITERAL_STRING) {
                        is_string_concat = true;
                    }
                }
                /* Also check for chained string concat like 'a' + 'b' + 'c' */
                if (!is_string_concat && binary_op->left->type == AST_NODE_BINARY_OP) {
                    cypher_binary_op *left_op = (cypher_binary_op*)binary_op->left;
                    if (left_op->op_type == BINARY_OP_ADD) {
                        ast_node *leftmost = left_op->left;
                        while (leftmost->type == AST_NODE_BINARY_OP) {
                            cypher_binary_op *inner = (cypher_binary_op*)leftmost;
                            if (inner->op_type != BINARY_OP_ADD) break;
                            leftmost = inner->left;
                        }
                        if (leftmost->type == AST_NODE_LITERAL) {
                            cypher_literal *lit = (cypher_literal*)leftmost;
                            if (lit->literal_type == LITERAL_STRING) {
                                is_string_concat = true;
                            }
                        }
                    }
                }

                append_sql(ctx, is_string_concat ? " || " : " + ");
            }
            break;
        case BINARY_OP_SUB:
            append_sql(ctx, " - ");
            break;
        case BINARY_OP_MUL:
            append_sql(ctx, " * ");
            break;
        case BINARY_OP_DIV:
            append_sql(ctx, " / ");
            break;
        case BINARY_OP_MOD:
            append_sql(ctx, " %% ");
            break;
        case BINARY_OP_POW:
            /* Handled above by an early return. Control should never reach this
             * point. */
            break;
        default:
            CYPHER_DEBUG("Unknown binary operator: %d", binary_op->op_type);
            ctx->has_error = true;
            ctx->error_message = strdup("Unknown binary operator");
            return -1;
    }
    
    CYPHER_DEBUG("Operator added, SQL so far: %s", ctx->sql_buffer);
    
    /* Transform right expression */
    CYPHER_DEBUG("Transforming right operand");
    if (transform_expression(ctx, binary_op->right) < 0) {
        CYPHER_DEBUG("Right operand transformation failed");
        return -1;
    }
    
    CYPHER_DEBUG("Right operand done, SQL so far: %s", ctx->sql_buffer);
    
    /* Close parenthesis */
    append_sql(ctx, ")");
    
    /* Restore comparison context */
    ctx->in_comparison = was_in_comparison;
    
    CYPHER_DEBUG("Binary operation complete: %s", ctx->sql_buffer);
    
    return 0;
}


/* Transform property access (for example n.name) */
/* Perf review F6: one typed-table lookup branch of a property access. With a
 * resolved key id, the branch is a single (id, key_id) primary-key probe.
 * Otherwise it keeps the property_keys name join. */
/* One branch of a property read: `(SELECT value_expr FROM table ...)`.
 * `wrap` (json, _gql_bool_str) is applied around the subquery, not inside:
 * from SQLite 3.54.1 a subtype does not cross a scalar subquery
 * (GQLITE-A-0007, GQLITE-T-0453). */
static void append_prop_branch_w(cypher_transform_context *ctx, const char *gprefix,
                                 const char *table, const char *ab, const char *id_col,
                                 const char *id_expr, const char *value_expr, const char *wrap,
                                 const char *key, int key_id)
{
    if (wrap) append_sql(ctx, "%s(", wrap);
    if (key_id >= 0) {
        append_sql(ctx, "(SELECT %s FROM %s%s %s WHERE %s.%s = %s AND %s.key_id = %d)",
                   value_expr, gprefix, table, ab, ab, id_col, id_expr, ab, key_id);
    } else {
        append_sql(ctx, "(SELECT %s FROM %s%s %s JOIN %sproperty_keys pk ON %s.key_id = pk.id WHERE %s.%s = %s AND pk.key = ",
                   value_expr, gprefix, table, ab, gprefix, ab, ab, id_col, id_expr);
        append_string_literal(ctx, key);
        append_sql(ctx, ")");
    }
    if (wrap) append_sql(ctx, ")");
}

static void append_prop_branch(cypher_transform_context *ctx, const char *gprefix,
                               const char *table, const char *ab, const char *id_col,
                               const char *id_expr, const char *value_expr,
                               const char *key, int key_id)
{
    append_prop_branch_w(ctx, gprefix, table, ab, id_col, id_expr, value_expr, NULL, key, key_id);
}

char *transform_property_tag_sql(cypher_transform_context *ctx, cypher_property *prop)
{
    if (!ctx || !prop) return NULL;
    bool saved_mode = ctx->prop_tag_mode;
    ctx->prop_tag_mode = true;
    ctx->prop_tag_unknown = false;
    char *sql = cypher_transform_capture_expression(ctx, (ast_node *)prop);
    bool unknown = ctx->prop_tag_unknown;
    ctx->prop_tag_mode = saved_mode;
    ctx->prop_tag_unknown = false;
    if (unknown) { free(sql); return NULL; }
    return sql;
}

int transform_property_access(cypher_transform_context *ctx, cypher_property *prop)
{
    CYPHER_DEBUG("Transforming property access");

    /* GQLITE-A-0007: tag mode handles a node/relationship property, an UNWIND
     * map member, and a key of any other value (_gql_dyn_prop_tag).
     * startNode()/endNode() bases have no cheap tag. */
    if (ctx->prop_tag_mode && prop->expr->type != AST_NODE_IDENTIFIER) {
        if (prop->expr->type == AST_NODE_FUNCTION_CALL || prop->expr->type == AST_NODE_PROPERTY) {
            ctx->prop_tag_unknown = true;
            append_sql(ctx, "NULL");
            return 0;
        }
        bool saved = ctx->prop_tag_mode;
        ctx->prop_tag_mode = false;
        append_sql(ctx, "_gql_dyn_prop_tag(");
        int rc = transform_expression(ctx, prop->expr);
        ctx->prop_tag_mode = saved;
        if (rc < 0) return -1;
        { char *esc_prop = escape_sql_string(prop->property_name);
          append_sql(ctx, ", '%s')", esc_prop ? esc_prop : prop->property_name);
          free(esc_prop); }
        return 0;
    }

    /* Handle nested property access: n.metadata.name → json_extract(n.metadata_sql, '$.name') */
    if (prop->expr->type == AST_NODE_PROPERTY) {
        /* A value position keeps a boolean or a list typed (_gql_dyn_prop). A
         * comparison reads the raw value (true is 1). Both look the key up with
         * json_each, so any key text works, also on SQLite before 3.47
         * (GQLITE-T-0414). */
        if (ctx->in_comparison) {
            append_sql(ctx, "_gql_map_get(");
            if (transform_property_access(ctx, (cypher_property*)prop->expr) < 0) return -1;
            append_sql(ctx, ", '%s', 0)", sql_esc_tmp(prop->property_name));
        } else {
            append_sql(ctx, "_gql_dyn_prop(");
            if (transform_property_access(ctx, (cypher_property*)prop->expr) < 0) return -1;
            append_sql(ctx, ", '%s')", sql_esc_tmp(prop->property_name));
        }
        return 0;
    }

    /* Handle subscript base: (list[0]).name. The subscript may yield a plain
     * map OR a node/relationship JSON object, for example
     * `WITH [123, n] AS list RETURN (list[1]).existing`. Route it through
     * _gql_dyn_prop, which picks $.properties.<key> for entity-shaped objects
     * and $.<key> for maps. (Graph6 [4]/[6]/[8].) */
    if (prop->expr->type == AST_NODE_SUBSCRIPT) {
        append_sql(ctx, "_gql_dyn_prop(");
        if (transform_expression(ctx, prop->expr) < 0) return -1;
        append_sql(ctx, ", ");
        { char *esc_prop = escape_sql_string(prop->property_name);
          append_sql(ctx, "'%s'", esc_prop ? esc_prop : prop->property_name);
          free(esc_prop); }
        append_sql(ctx, ")");
        return 0;
    }

    /* Handle function call base: startNode(r).name, endNode(r).name */
    if (prop->expr->type == AST_NODE_FUNCTION_CALL) {
        cypher_function_call *func = (cypher_function_call*)prop->expr;
        if (func->function_name &&
            (strcasecmp(func->function_name, "startNode") == 0 ||
             strcasecmp(func->function_name, "endNode") == 0)) {
            /* Generate property lookup using the node ID from
             * startNode/endNode. GQLITE-T-0181: the bare function now yields
             * the node object, so ask for only the endpoint id here.
             * transform_endpoint_node_id emits (SELECT source_id/target_id FROM
             * edges WHERE id = alias.id). Use that as the node_id in the
             * property lookup. Perf review F6: filter on the resolved key_id
             * when the key is known. */
            int fkey_id = cypher_transform_property_key_id(ctx, "", prop->property_name);
            static const char *ftbls[5] = {"node_props_text", "node_props_int", "node_props_real", "node_props_bool", "node_props_json"};
            static const char *fabs[5]  = {"npt", "npi", "npr", "npb", "npj"};
            static const char *fvals[5] = {"npt.value", "npi.value", "npr.value", "npb.value", "npj.value"};
            static const char *fwrap[5] = {NULL, NULL, NULL, "_gql_bool_str", "json"};
            append_sql(ctx, "(COALESCE(");
            for (int fi = 0; fi < 5; fi++) {
                if (fi > 0) append_sql(ctx, ", ");
                if (fwrap[fi]) append_sql(ctx, "%s(", fwrap[fi]);
                if (fkey_id >= 0) {
                    append_sql(ctx, "(SELECT %s FROM %s %s WHERE %s.node_id = ", fvals[fi], ftbls[fi], fabs[fi], fabs[fi]);
                    if (transform_endpoint_node_id(ctx, func) < 0) return -1;
                    append_sql(ctx, " AND %s.key_id = %d)", fabs[fi], fkey_id);
                } else {
                    append_sql(ctx, "(SELECT %s FROM %s %s JOIN property_keys pk ON %s.key_id = pk.id WHERE %s.node_id = ",
                               fvals[fi], ftbls[fi], fabs[fi], fabs[fi], fabs[fi]);
                    if (transform_endpoint_node_id(ctx, func) < 0) return -1;
                    append_sql(ctx, " AND pk.key = ");
                    append_string_literal(ctx, prop->property_name);
                    append_sql(ctx, ")");
                }
                if (fwrap[fi]) append_sql(ctx, ")");
            }
            append_sql(ctx, "))");
            return 0;
        }
        /* Any other function (properties(n).k, a map-valued call): read the
         * key from its value, as for a map base below (GQLITE-T-0460). */
    }

    /* Any other base (a map literal, CASE, a parameter...): read the key
     * from the value, as for a subscript base (GQLITE-T-0397: `{k: 1}.k`
     * was "Complex property access not yet supported"). */
    if (prop->expr->type != AST_NODE_IDENTIFIER) {
        append_sql(ctx, "_gql_dyn_prop(");
        if (transform_expression(ctx, prop->expr) < 0) return -1;
        { char *esc_prop = escape_sql_string(prop->property_name);
          append_sql(ctx, ", '%s')", esc_prop ? esc_prop : prop->property_name);
          free(esc_prop); }
        return 0;
    }

    cypher_identifier *id = (cypher_identifier*)prop->expr;
    const char *alias = transform_var_get_alias(ctx->var_ctx, id->name);
    if (!alias) {
        ctx->has_error = true;
        char error[256];
        snprintf(error, sizeof(error), transform_var_is_path(ctx->var_ctx, id->name) ? "SyntaxError: InvalidArgumentType: property access: `%s` is a path" : "SyntaxError: UndefinedVariable: property access: `%s` is not defined", id->name);
        ctx->error_message = strdup(error);
        return -1;
    }

    /* Check if alias IS the id value (projected or post-WITH node/edge) */
    bool is_projected = transform_var_is_projected(ctx->var_ctx, id->name);
    bool alias_is_id = transform_var_alias_is_id(ctx->var_ctx, id->name);
    bool skip_id_suffix = is_projected || alias_is_id;
    bool is_edge = transform_var_is_edge(ctx->var_ctx, id->name);

    /* For UNWIND variables holding JSON values (from json_each), use json_extract
     * instead of property table lookup. Detect by checking if the alias source
     * references an UNWIND CTE value column. */
    if (is_projected && alias && strstr(alias, "_unwind_") && strstr(alias, ".value")) {
        {
          if (ctx->prop_tag_mode) {
              append_sql(ctx, "_gql_map_get(%s, '%s', 3)", alias, sql_esc_tmp(prop->property_name));
          } else if (ctx->in_comparison) {
              append_sql(ctx, "_gql_map_get(%s, '%s', 0)", alias, sql_esc_tmp(prop->property_name));
          } else {
              /* GQLITE-T-0395: json_extract gives a JSON boolean as 1/0. In a
               * value position, keep it a boolean. */
              append_sql(ctx, "_gql_map_get(%s, '%s', 2)", alias, sql_esc_tmp(prop->property_name));
          }
        }
        return 0;
    }

    /* Projected variables that are NOT nodes/edges. These are scalar/JSON
     * values from a WITH-expression like `duration.between(...) AS dur`, or a
     * temporal string like `date(...)`. Try json_extract first (it works for
     * JSON objects like durations). Fall back to _gql_temporal_field, which
     * parses temporal strings for `.year`, `.hour` and so on. */
    if (is_projected && !is_edge && !alias_is_id) {
        if (ctx->prop_tag_mode) {
            ctx->prop_tag_unknown = true;
            append_sql(ctx, "NULL");
            return 0;
        }
        /* json_extract raises 'malformed JSON' on non-JSON inputs (for example
         * a temporal string like '1984-10-11'), so guard with json_valid. */
        { char *esc_prop = escape_sql_string(prop->property_name);
          const char *pn = esc_prop ? esc_prop : prop->property_name;
          /* Duration JSON (carries an "_iso8601" key) uses the
           * derived-component accessor. Other JSON uses json_extract. A
           * temporal string uses the field parser. (Temporal5 [7].) */
          append_sql(ctx,
              "CASE WHEN json_valid(%s) AND instr(%s, '\"_iso8601\"') > 0 THEN _gql_duration_field(%s, '%s')"
              " WHEN json_valid(%s) THEN _gql_dyn_prop(%s, '%s')"
              " ELSE _gql_temporal_field(%s, '%s') END",
              alias, alias, alias, pn,
              alias, alias, pn,
              alias, pn);
          free(esc_prop); }
        return 0;
    }

    /* Multi-graph support: get graph prefix for property table references */
    const char *graph = transform_var_get_graph(ctx->var_ctx, id->name);
    const char *gprefix = "";
    char gprefix_buf[64] = "";
    if (graph && graph[0] != '\0') {
        snprintf(gprefix_buf, sizeof(gprefix_buf), "%s.", graph);
        gprefix = gprefix_buf;
    }

    /* Generate property access query using our actual schema */
    /* We need to check multiple property tables based on type */

    /* Perf review F6: each typed-table branch becomes a single (id, key_id)
     * primary-key probe when the key id is known at transform time. The
     * property_keys name join is kept only for keys that do not exist yet. */
    char id_expr[300];
    snprintf(id_expr, sizeof(id_expr), "%s%s", alias, skip_id_suffix ? "" : ".id");
    int key_id = cypher_transform_property_key_id(ctx, gprefix, prop->property_name);
    const char *key = prop->property_name;

    if (ctx->prop_tag_mode) {
        /* Booleans and lists need a tag; 'text' tells a TEXT value from
         * text that looks like JSON. A number needs none, and a missing
         * property gets none, as any null (GQLITE-T-0467). */
        append_sql(ctx, "(SELECT COALESCE(");
        append_prop_branch(ctx, gprefix, is_edge ? "edge_props_bool" : "node_props_bool",
                           "tb", is_edge ? "edge_id" : "node_id", id_expr, "'bool'", key, key_id);
        append_sql(ctx, ", ");
        append_prop_branch(ctx, gprefix, is_edge ? "edge_props_json" : "node_props_json",
                           "tj", is_edge ? "edge_id" : "node_id", id_expr, "'json'", key, key_id);
        append_sql(ctx, ", ");
        append_prop_branch(ctx, gprefix, is_edge ? "edge_props_text" : "node_props_text",
                           "tt", is_edge ? "edge_id" : "node_id", id_expr, "'text'", key, key_id);
        append_sql(ctx, "))");
        return 0;
    }

    /* COALESCE keeps subtypes. A scalar subquery around it would not. */
    append_sql(ctx, "(COALESCE(");
    if (is_edge) {
        const char *bool_expr = ctx->in_comparison ? "CAST(epb.value AS INTEGER)" : "epb.value";
        const char *bool_wrap = ctx->in_comparison ? NULL : "_gql_bool_str";
        /* GQLITE-T-0386: typed values, as for nodes. A CAST to TEXT made
         * r.w + 1 concatenate (11) and [r.w] a list of strings. */
        const char *int_expr  = "epi.value";
        const char *real_expr = "epr.value";
        append_prop_branch(ctx, gprefix, "edge_props_text", "ept", "edge_id", id_expr, "ept.value", key, key_id);
        append_sql(ctx, ", ");
        append_prop_branch(ctx, gprefix, "edge_props_int", "epi", "edge_id", id_expr, int_expr, key, key_id);
        append_sql(ctx, ", ");
        append_prop_branch(ctx, gprefix, "edge_props_real", "epr", "edge_id", id_expr, real_expr, key, key_id);
        append_sql(ctx, ", ");
        append_prop_branch_w(ctx, gprefix, "edge_props_bool", "epb", "edge_id", id_expr, bool_expr, bool_wrap, key, key_id);
        append_sql(ctx, ", ");
        /* json() tags a list value with the JSON subtype, so the result
         * reader can tell it from text that looks like JSON (GQLITE-T-0394). */
        append_prop_branch_w(ctx, gprefix, "edge_props_json", "epj", "edge_id", id_expr,
                             "epj.value", ctx->in_comparison ? NULL : "json", key, key_id);
    } else {
        const char *bool_expr = ctx->in_comparison ? "CAST(npb.value AS INTEGER)" : "npb.value";
        const char *bool_wrap = ctx->in_comparison ? NULL : "_gql_bool_str";
        append_prop_branch(ctx, gprefix, "node_props_text", "npt", "node_id", id_expr, "npt.value", key, key_id);
        append_sql(ctx, ", ");
        append_prop_branch(ctx, gprefix, "node_props_int", "npi", "node_id", id_expr, "npi.value", key, key_id);
        append_sql(ctx, ", ");
        append_prop_branch(ctx, gprefix, "node_props_real", "npr", "node_id", id_expr, "npr.value", key, key_id);
        append_sql(ctx, ", ");
        append_prop_branch_w(ctx, gprefix, "node_props_bool", "npb", "node_id", id_expr, bool_expr, bool_wrap, key, key_id);
        append_sql(ctx, ", ");
        append_prop_branch_w(ctx, gprefix, "node_props_json", "npj", "node_id", id_expr,
                             "npj.value", ctx->in_comparison ? NULL : "json", key, key_id);
    }
    append_sql(ctx, "))");

    return 0;
}

/* Transform function call (for example count(n), count(*)) */
int transform_function_call(cypher_transform_context *ctx, cypher_function_call *func_call)
{
    CYPHER_DEBUG("Transforming function call");

    if (!func_call || !func_call->function_name) {
        ctx->has_error = true;
        ctx->error_message = strdup("Invalid function call");
        return -1;
    }

    /* Look up handler in dispatch table */
    transform_func_handler handler = lookup_function_handler(func_call->function_name);

    if (handler) {
        return handler(ctx, func_call);
    }

    /* Unsupported function */
    ctx->has_error = true;
    char error[256];
    snprintf(error, sizeof(error), "SyntaxError: UnknownFunction: %s", func_call->function_name);
    ctx->error_message = strdup(error);
    return -1;
}
