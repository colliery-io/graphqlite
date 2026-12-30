/*
 * graph_scope.h
 *    Which database a query reads: main, or a graph named by MATCH ... FROM
 */

#ifndef GRAPH_SCOPE_H
#define GRAPH_SCOPE_H

#include <stdbool.h>
#include <stddef.h>

#include "graphqlite_sqlite.h"
#include "parser/cypher_ast.h"

/* Find the graphs of a query (a cypher_query or a cypher_union).
 *
 * When every clause reads one attached graph and none writes, `*graph` is its
 * name (borrowed from the AST): run the query inside gql_scope_enter(). When
 * the query uses more than one graph, or writes, `*graph` is NULL, and each
 * use of a variable that would read or write the wrong database is an error.
 * Returns 0, or -1 with a new string in `*error_message`. */
int gql_scope_analyze(ast_node *ast, const char **graph, char **error_message);

/* Point the graph tables of all SQL that this thread prepares with
 * gql_prepare() at an attached database. NULL is main. Returns the scope
 * before the call. Give it back to gql_scope_enter() at the end. */
const char *gql_scope_enter(const char *graph);
const char *gql_scope_current(void);

/* The SQL with its unqualified graph tables qualified for the current scope.
 * Free it with free(). NULL when no scope is active or there is no memory. */
char *gql_scope_sql(const char *sql);

/* sqlite3_prepare_v2() in the current scope. SQL that reads graph tables for
 * a query must use it. Writes, the schema and the algorithm cache use main. */
int gql_prepare(sqlite3 *db, const char *sql, int nbyte, sqlite3_stmt **stmt, const char **tail);

#endif /* GRAPH_SCOPE_H */
