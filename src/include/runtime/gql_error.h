/*
 * runtime/gql_error.h
 *    Structured error response helper for SQLite UDFs. Returns
 *    JSON of the shape `{"error": "...", "code": "..."}` via
 *    sqlite3_result_error so callers can distinguish error classes
 *    programmatically.
 *
 *    Shared between src/extension.c and src/backend/runtime/udf_helpers.c
 *    (lifted from extension.c during I-0040 M6).
 */

#ifndef RUNTIME_GQL_ERROR_H
#define RUNTIME_GQL_ERROR_H

#include "graphqlite_sqlite.h"

#define GQL_ERR_VALIDATION    "VALIDATION_ERROR"
#define GQL_ERR_PARSE         "PARSE_ERROR"
#define GQL_ERR_EXECUTION     "EXECUTION_ERROR"
#define GQL_ERR_MEMORY        "MEMORY_ERROR"
#define GQL_ERR_INTERNAL      "INTERNAL_ERROR"
#define GQL_ERR_NOT_IMPL      "NOT_IMPLEMENTED"
/* Another connection holds the write lock. The query can be retried
 * (GQLITE-T-0533). The SQLite result code is SQLITE_BUSY. */
#define GQL_ERR_BUSY          "BUSY"

/* sqlite3_result_subtype value used to tag UDF results whose payload is a
 * Cypher boolean encoded as the text "true" / "false". The JSON result
 * formatter reads this subtype back via sqlite3_value_subtype() to emit
 * JSON booleans (unquoted) instead of strings. Without the tag a text
 * cell containing "true" cannot be distinguished from a user-supplied
 * string "true" and renders incorrectly. (I-0040 M13.) */
#define GQL_SUBTYPE_BOOLEAN   0x42

/* Sentinel value stored in cypher_result.data_types[row][col] for
 * boolean-tagged cells. Picked above the SQLite type-code range
 * (SQLITE_INTEGER=1 .. SQLITE_NULL=5) so existing readers ignore it. */
#define GQL_COL_TYPE_BOOLEAN  100

/* SQLite's JSON subtype ('J'), set by the json functions, and the matching
 * data_types sentinel for cells that carry it. */
#ifndef GQL_SUBTYPE_JSON
#define GQL_SUBTYPE_JSON      0x4A
#endif
#define GQL_COL_TYPE_JSON     101

/* A TEXT cell known to be a string (its tag said so): rendered quoted even
 * when it looks like JSON (GQLITE-A-0007). */
#define GQL_COL_TYPE_STRING   102

/* NaN sentinel. SQLite collapses float NaN to NULL and drops subtypes across
 * CTE boundaries. A runtime NaN value (for example, produced by `0.0/0.0`
 * inside an UNWIND list) is therefore carried as a private TEXT string
 * recognized by content. The leading control byte (0x01, SOH) makes collision
 * with a real Cypher string effectively impossible. The formatter renders it
 * as unquoted `NaN`. The orderability rank places it just after numbers
 * (rank 8). (GQLITE-T-0340.) */
#define GQL_NAN_SENTINEL  "\x01NaN"

/* An integer result outside the 64-bit range (GQLITE-T-0500). openCypher
 * integer arithmetic does not wrap or turn into a float. */
#define GQL_ERR_INT_OVERFLOW "ArithmeticError: integer overflow"

/* Result text with infinite and NaN floats written as the bare tokens
 * Infinity, -Infinity and NaN, the one form in every result (GQLITE-T-0484).
 * Outside JSON strings, it rewrites:
 *   - numbers out of the double range (9e999, SQLite's JSON form of Infinity)
 *   - the words inf / Inf / Infinity / NaN with or without ".0"
 *   - the NaN sentinel string
 * Returns a malloc'd string, or NULL when the text needs no change. */
char *gql_result_float_tokens(const char *text);

void graphqlite_result_error(sqlite3_context *context,
                             const char *message,
                             const char *code);

/* Same as graphqlite_result_error, with a 1-based source location. The JSON
 * gains "line" and "column" keys only when the respective value is > 0.
 * {"error","code"} therefore stays a stable subset for existing consumers
 * (issue #16). */
void graphqlite_result_error_at(sqlite3_context *context,
                                const char *message,
                                const char *code,
                                int line,
                                int column);

/* Render {"error":"...","code":"..."[,"line":N][,"column":M]} with the message
 * JSON-escaped. Returns an sqlite3_malloc'd string (free with sqlite3_free) or
 * NULL on allocation failure. Shared by cypher(), cypher_rows and
 * cypher_validate() so every surface agrees on the error shape. */
char *gql_error_json(const char *message, const char *code, int line, int column);

/* JSON-quote a string (surrounding quotes, escapes, control chars as \uXXXX).
 * Returns a malloc'd string (free with free) or NULL. */
char *gql_json_quote(const char *s);

#endif /* RUNTIME_GQL_ERROR_H */
