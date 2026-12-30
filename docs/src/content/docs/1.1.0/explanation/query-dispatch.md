---
title: Query Dispatch
slug: 1.1.0/explanation/query-dispatch
---

When GraphQLite receives a Cypher query, the executor does not generate SQL immediately. First it finds the type of the query, for example MATCH+RETURN, CREATE or MATCH+SET. Then it routes the query to a handler for that specific combination of clauses. This routing mechanism is the query dispatch system.

## The Pattern Registry

The dispatch system maintains a static table of `query_pattern` entries. Each entry describes:

* A **name** (used in EXPLAIN output and debug logs).
* A bitmask of **required** clauses that must all be present.
* A bitmask of **forbidden** clauses that must all be absent.
* A **handler** function pointer.
* A **priority** integer used to break ties when multiple patterns match.

The full pattern table, ordered from highest to lowest priority:

| Priority | Pattern Name | Required | Forbidden |
|---|---|---|---|
| 105 | `UNWIND+CREATE+RETURN` | UNWIND, CREATE, RETURN | MATCH, MERGE |
| 105 | `UNWIND+MERGE+RETURN` | UNWIND, MERGE, RETURN | MATCH, CREATE |
| 100 | `UNWIND+CREATE` | UNWIND, CREATE | RETURN, MATCH |
| 100 | `UNWIND+MERGE` | UNWIND, MERGE | RETURN, MATCH |
| 100 | `WITH+MATCH+RETURN` | WITH, MATCH, RETURN | MERGE |
| 100 | `MATCH+CREATE+RETURN` | MATCH, CREATE, RETURN | — |
| 96 | `ROWWISE_WRITE (MERGE+DELETE)` | MERGE, DELETE | CALL, FOREACH, UNION, LOAD_CSV |
| 96 | `ROWWISE_WRITE (MERGE+UNWIND)` | MERGE, UNWIND | CALL, FOREACH, UNION, LOAD_CSV |
| 95 | `ROWWISE_WRITE (WITH+CREATE)` | WITH, CREATE | MATCH, UNWIND, MERGE, CALL, FOREACH, UNION, LOAD_CSV |
| 95 | `ROWWISE_WRITE (MATCH+WITH+MERGE)` | MATCH, WITH, MERGE | CALL, FOREACH, UNION, LOAD_CSV |
| 90 | `MATCH+SET` | MATCH, SET | WITH, MERGE, CREATE |
| 90 | `MATCH+DELETE` | MATCH, DELETE | — |
| 90 | `MATCH+REMOVE` | MATCH, REMOVE | — |
| 90 | `MATCH+CREATE` | MATCH, CREATE | RETURN |
| 90 | `CALL` | CALL | — |
| 80 | `OPTIONAL_MATCH+RETURN` | MATCH, OPTIONAL, RETURN | CREATE, SET, DELETE, MERGE |
| 80 | `MULTI_MATCH+RETURN` | MATCH, MULTI_MATCH, RETURN | CREATE, SET, DELETE, MERGE |
| 70 | `MATCH+RETURN` | MATCH, RETURN | OPTIONAL, MULTI_MATCH, CREATE, SET, DELETE, MERGE, UNWIND |
| 60 | `UNWIND+RETURN` | UNWIND, RETURN | CREATE |
| 55 | `CREATE+RETURN` | CREATE, RETURN | MATCH, UNWIND |
| 55 | `MERGE+RETURN` | MERGE, RETURN | MATCH, UNWIND, WITH |
| 50 | `CREATE` | CREATE | MATCH, UNWIND, RETURN |
| 50 | `MERGE` | MERGE | MATCH |
| 50 | `SET` | SET | MATCH |
| 50 | `FOREACH` | FOREACH | — |
| 40 | `MATCH` | MATCH | RETURN, CREATE, SET, DELETE, MERGE, REMOVE |
| 10 | `RETURN` | RETURN | MATCH, UNWIND, WITH |
| 0 | `GENERIC` | — | — |

Before it uses the table, the dispatch function finds two query types by their first clause: a procedure `CALL` and `LOAD CSV`. Each one has its own handler. Then it tests the query for the shapes that the row pipeline runs. Examples are:

* a `MERGE` after a `MATCH` or a `WITH`
* more than one write clause with a `MERGE`
* a read after a write
* a `CALL { }` subquery with other clauses
* a `FOREACH` with other clauses
* an `UNWIND` that feeds a `MATCH` with a write

The row pipeline evaluates the read clauses once. Then it runs each row through the write clauses in order. `EXPLAIN` and `PROFILE` name this route `ROW_PIPELINE`.

The `GENERIC` pattern at priority 0 is the default. It has no required or forbidden clauses, so it matches any query. It uses the full transform pipeline, which handles complex multi-clause queries including WITH chains.

## How Pattern Matching Works

The dispatch function `dispatch_query_pattern()` follows three steps:

**Step 1: Analyse.** `analyze_query_clauses()` walks the clause list of the parsed query and sets bits in a `clause_flags` integer. Each clause type maps to one bit:

```
CLAUSE_MATCH       CLAUSE_RETURN      CLAUSE_CREATE
CLAUSE_MERGE       CLAUSE_SET         CLAUSE_DELETE
CLAUSE_REMOVE      CLAUSE_WITH        CLAUSE_UNWIND
CLAUSE_FOREACH     CLAUSE_LOAD_CSV    CLAUSE_EXPLAIN
CLAUSE_OPTIONAL    CLAUSE_MULTI_MATCH CLAUSE_UNION
CLAUSE_CALL
```

`CLAUSE_OPTIONAL` is set when any MATCH clause has `optional = true`. `CLAUSE_MULTI_MATCH` is set when more than one MATCH clause is present.

**Step 2: Find best match.** `find_matching_pattern()` iterates the pattern table and evaluates each entry against the flags:

```c
// Required clauses must all be present
if ((present & p->required) != p->required) continue;

// Forbidden clauses must all be absent
if (present & p->forbidden) continue;

// Higher priority wins
if (!best || p->priority > best->priority) best = p;
```

**Step 3: Dispatch.** The winning pattern's handler is called with the executor, query AST, result, and flags.

## Priority Ordering Rationale

The priorities reflect increasing specificity:

**Priority 100 and 105** entries are the most specific multi-clause combinations. A `WITH+MATCH+RETURN` query must use the generic transform pipeline, which knows how WITH passes variables into subsequent MATCH clauses. The high priority prevents a match with `MATCH+RETURN` (priority 70). That pattern uses a simpler, more direct execution path that does not handle WITH.

**Priority 95 and 96** entries send write queries with MERGE or WITH to the row pipeline.

**Priority 90** covers the common write patterns: MATCH followed by SET, DELETE, REMOVE, or CREATE. A MERGE after a MATCH goes to the row pipeline. Priority 90 also covers the CALL subquery. Each of these finds graph elements first (with MATCH) and then modifies them. The forbidden clauses on `MATCH+CREATE` (priority 90) exclude RETURN, because `MATCH+CREATE+RETURN` has its own handler at priority 100 with different result-formatting behaviour.

**Priority 80** handles OPTIONAL MATCH and multi-MATCH queries. These require the generic transform pipeline for correct LEFT JOIN generation. They are separate from `MATCH+RETURN` (priority 70) because the simpler MATCH+RETURN handler assumes a single, non-optional MATCH clause.

**Priority 70** is the path for the most common read query: `MATCH ... RETURN`. Its forbidden clause list is broad: it excludes OPTIONAL, MULTI_MATCH, and all write operations. Thus only simple single-MATCH queries reach this handler.

**Priority 50 and 55** cover standalone write operations. A bare `CREATE (n:Person)` or `MERGE` without a preceding MATCH is simpler than the MATCH+write variants. The handler can skip the join generation step.

**Priority 10** covers standalone RETURN, which is how you call graph algorithms: `RETURN pageRank()`. The forbidden list excludes MATCH and WITH, so that this pattern does not match a `MATCH ... RETURN` accidentally.

**Priority 0** is the GENERIC fallback. The full transform pipeline handles any query that reaches this point. It is the most capable but least optimised path.

## The GENERIC Fallback

The GENERIC handler creates a transform context and passes the entire query AST to `cypher_transform_generate_sql()`. The transform layer processes clauses in sequence: MATCH generates JOINs, WITH generates a subquery boundary, and RETURN generates the SELECT list. This handles:

* WITH chains (`MATCH ... WITH ... MATCH ... RETURN`)
* OPTIONAL MATCH
* Multiple MATCH clauses
* UNWIND with complex logic
* Any combination not covered by a specific handler

The specific handlers at higher priorities are optimisations of GENERIC. They use shortcuts that are only valid for their specific clause combinations. If you add a new clause type or combination that GENERIC handles incorrectly, add a new specific pattern. Do not modify GENERIC.

## Multi-Clause Queries and WITH Chains

A query like:

```cypher
MATCH (a:Person)
WITH a, count(*) AS c
WHERE c > 2
MATCH (a)-[:KNOWS]->(b)
RETURN a.name, b.name
```

contains clauses: MATCH, WITH, MATCH, RETURN. `analyze_query_clauses()` sets `CLAUSE_MATCH | CLAUSE_WITH | CLAUSE_RETURN | CLAUSE_MULTI_MATCH`. The pattern `WITH+MATCH+RETURN` (priority 100) matches because MATCH, WITH, and RETURN are present and MERGE is not.

The GENERIC transform pipeline generates a subquery for the first MATCH+WITH block. Then it joins the second MATCH to the output of that subquery. The WITH clause is a boundary. Variables named in the WITH are projected and remain available to subsequent clauses. Variables that are not named are out of scope.

## UNION Queries

The pattern dispatch system does not handle UNION queries. When `cypher_executor_execute_ast()` receives an `AST_NODE_UNION` node, it passes the node directly to the transform layer and does not call `dispatch_query_pattern()`. For UNION, the transform layer generates `SELECT ... UNION ALL SELECT ...` (or `UNION` for UNION DISTINCT) SQL.

## Algorithm Detection

The `RETURN`-only pattern (priority 10) handles standalone RETURN clauses. The handler processes the RETURN items and looks for a function call with the name of a known graph algorithm (`pageRank`, `dijkstra`, `betweenness`, `louvain`, and so on). When it finds one, it dispatches to the graph algorithm subsystem and does not generate SQL.

The RETURN handler detects algorithms by name. If the function name is registered as a graph algorithm, the executor checks whether a CSR graph is loaded (`executor->cached_graph != NULL`) and calls the appropriate algorithm function. If no graph is loaded, the algorithm loads a temporary graph and frees it when it finishes.

Thus graph algorithm calls have the same syntax as scalar function calls:

```cypher
RETURN pageRank()
RETURN dijkstra('alice', 'bob')
RETURN betweennessCentrality()
```

Only the executor distinguishes them from SQL functions.

## Adding New Patterns

To add a new execution path for a clause combination that is not covered:

1. **Identify the clause combination.** Find which clauses must be present and which must be absent. Do not create ambiguity with existing patterns.

2. **Write the handler.** Handler functions have the signature:
   ```c
   static int handle_my_pattern(
       cypher_executor *executor,
       cypher_query *query,
       cypher_result *result,
       clause_flags flags
   );
   ```
   The handler must set `result->success`, or call `set_result_error()` on failure. It returns 0 on success and -1 on error.

3. **Add the pattern to the registry** in `query_dispatch.c`. Choose a priority that orders it correctly relative to the existing patterns. The dispatch function scans the full registry and selects the match with the highest priority. Thus the position in the array matters only for readability.

4. **Forward-declare the handler** in the declarations block at the top of `query_dispatch.c`.

5. **Test.** Use `EXPLAIN` to verify that the new pattern is selected for your target queries: `EXPLAIN MATCH (n) ... RETURN n` returns `Pattern: <matched_name>` in its output.

The `EXPLAIN` output also shows the clause flags string (for example, `MATCH|RETURN|MULTI_MATCH`). Use it to debug pattern selection problems.
