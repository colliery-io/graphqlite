/* Compile-time argument-type validation pass.
 *
 * Catches openCypher's compile-time SyntaxError/TypeError class of errors
 * that the grammar accepts but the spec rejects. Examples are `RETURN NOT 1`
 * and `RETURN 'a' AND true`.
 *
 * Run AFTER the AST is built and BEFORE transform/SQL generation. If the
 * query contains a static type violation, returns -1 and sets
 * `*error_message` to a freshly-allocated diagnostic the caller owns
 * (must free with `free`). Returns 0 if the AST passes all checks.
 */

#ifndef GRAPHQLITE_TRANSFORM_VALIDATE_H
#define GRAPHQLITE_TRANSFORM_VALIDATE_H

#include "parser/cypher_ast.h"

int transform_validate_query(cypher_query *query, char **error_message);

/* Validate a UNION tree: column-name agreement across branches, and no
 * mixing of UNION with UNION ALL. */
int transform_validate_union(cypher_union *u, char **error_message);
/* Put the RETURN items of each later UNION branch in the column order of the
 * first branch, when the names are the same in another order. */
void cypher_union_align_columns(ast_node *root);

#endif
