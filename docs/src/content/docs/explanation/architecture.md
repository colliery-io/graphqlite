---
title: Architecture Overview
---

GraphQLite is a transpiler that adds a Cypher query language interface to SQLite. It parses Cypher, translates it to SQL, and executes the SQL against a set of tables that represent a property graph. A knowledge of this pipeline helps you understand query behaviour, error messages, and performance.

## Why a Transpiler, Not a Custom Engine

The most important architectural decision in GraphQLite is what it does not contain: a dedicated graph storage engine or query runtime.

A dedicated graph engine must implement disk layout, buffer management, query optimisation, transaction handling, concurrency control, and crash recovery. SQLite already provides all of these. It provides them correctly across a wide range of platforms, with a 35-year track record of reliability.

The transpiler approach means:

- **SQLite provides durability and atomicity.** Every write goes through SQLite's WAL and journalling code.
- **Concurrent access inherits SQLite's guarantees.** Multiple processes (not just threads) can safely read and write the same database file at the same time. SQLite's locking serialises the writes with no corruption or lost updates. The default rollback-journal mode allows one writer at a time, and readers are blocked during writes. [WAL mode](https://www.sqlite.org/wal.html) (`PRAGMA journal_mode=WAL`) lets readers continue while a writer is active, and typically improves write throughput. GraphQLite adds no locking of its own. You get the concurrency that SQLite supports in your configuration.
- **Standard tooling works.** The underlying tables are plain SQLite tables. You can inspect them with the SQLite CLI, use SQLite backup APIs, and attach the database to other tools.
- **A proven optimiser handles query execution.** The generated SQL benefits from SQLite's query planner, covering indexes, and prepared statement caching.

This approach has two costs: translation overhead on every query, and the mismatch between graph patterns and relational joins. Both are manageable. The translation is fast (typically under 1ms for simple queries). The join structure is predictable when you understand the EAV schema.

## The Query Pipeline

A Cypher query passes through four stages before it returns results:

```
Cypher string
      │
      ▼
┌─────────────────────────────────┐
│  1. PARSER                      │
│  cypher_gram.y + cypher_scanner.l│
│  ──────────────────────────────  │
│  Cypher string → AST nodes      │
└──────────────┬──────────────────┘
               │ ast_node tree
               ▼
┌─────────────────────────────────┐
│  2. TRANSFORMER                 │
│  transform_match.c, etc.        │
│  ──────────────────────────────  │
│  AST → SQL string               │
└──────────────┬──────────────────┘
               │ SQL string
               ▼
┌─────────────────────────────────┐
│  3. EXECUTOR                    │
│  cypher_executor.c              │
│  ──────────────────────────────  │
│  sqlite3_prepare + step         │
└──────────────┬──────────────────┘
               │ raw SQLite rows
               ▼
┌─────────────────────────────────┐
│  4. RESULT FORMATTER            │
│  executor_result.c, agtype.c    │
│  ──────────────────────────────  │
│  rows → JSON text returned      │
│  by the cypher() SQL function   │
└─────────────────────────────────┘
```

### Stage 1: The Parser

The parser is a Bison GLR grammar (`cypher_gram.y`) with a Flex scanner (`cypher_scanner.l`). It produces a typed AST of `ast_node` structs. These include `cypher_query`, `cypher_match`, `cypher_create`, `cypher_return`, `cypher_node_pattern`, and `cypher_rel_pattern`. They also include expression types such as `cypher_binary_op`, `cypher_property`, `cypher_identifier`, and `cypher_literal_*`.

**Why GLR?** Cypher has syntactic ambiguities that a standard LALR(1) parser cannot resolve. The most visible example is `(n)`, which is valid both as a parenthesised expression and as a node pattern. GLR allows the parser to follow both interpretations in parallel, and to resolve the ambiguity when more context is available. The grammar currently declares `%expect 4` shift/reduce conflicts and `%expect-rr 3` reduce/reduce conflicts. These conflicts are known, documented, and intentional.

Identifiers can be regular alphanumeric names or backtick-quoted names (`BQIDENT`), which the scanner strips to their bare text. The `END_P` keyword is also permitted as an identifier through the grammar's `identifier` rule, which allows queries such as `MATCH (n) RETURN n.end`.

This stage handles error recovery. When parsing fails, `parse_cypher_query_ext()` returns a `cypher_parse_result` with an `error_message` that contains position information. The `cypher()` SQL function returns this message as a SQLite error.

### Stage 2: The Transformer

The transformer walks the AST and emits SQL strings. It is not a general-purpose SQL generator. It knows the exact schema of GraphQLite's EAV tables and generates SQL only for those tables.

Key files and responsibilities:

| File | Responsibility |
|---|---|
| `cypher_transform.c` | Entry point, creates the transform context |
| `transform_match.c` | MATCH patterns to SQL FROM/JOIN/WHERE |
| `transform_return.c` | RETURN items to SQL SELECT list |
| `transform_expr_ops.c` | Expression operators and property access |
| `transform_create.c` | CREATE to INSERT INTO nodes/edges/properties |
| `transform_set.c` | SET to UPDATE on property tables |
| `transform_delete.c` | DELETE to DELETE FROM |
| `transform_variables.c` | Variable-to-alias tracking across clauses |
| `sql_builder.c` | Dynamic string buffer for SQL construction |
| `transform_func_*.c` | Function dispatch (string, math, path, and so on) |

The transform context (`cypher_transform_context`) holds:

- the SQL buffer under construction
- a variable context (`var_ctx`) that maps Cypher variable names to SQL table aliases
- flags such as `in_comparison`, which change how property access is generated

**Concrete translation example.** Consider:

```cypher
MATCH (a:Person)-[:KNOWS]->(b)
WHERE a.name = 'Alice'
RETURN b.name
```

The transformer produces SQL roughly equivalent to:

```sql
SELECT
  (SELECT COALESCE(
    (SELECT npt.value FROM node_props_text npt
     JOIN property_keys pk ON npt.key_id = pk.id
     WHERE npt.node_id = n2.id AND pk.key = 'name'),
    (SELECT CAST(npi.value AS TEXT) FROM node_props_int npi
     JOIN property_keys pk ON npi.key_id = pk.id
     WHERE npi.node_id = n2.id AND pk.key = 'name'),
    ...
  )) AS "b.name"
FROM nodes n1
JOIN node_labels nl1 ON nl1.node_id = n1.id AND nl1.label = 'Person'
JOIN edges e1 ON e1.source_id = n1.id AND e1.type = 'KNOWS'
JOIN nodes n2 ON n2.id = e1.target_id
WHERE (SELECT COALESCE(
    (SELECT npt.value FROM node_props_text npt
     JOIN property_keys pk ON npt.key_id = pk.id
     WHERE npt.node_id = n1.id AND pk.key = 'name'),
    ...
  )) = 'Alice'
```

Each property access becomes a correlated subquery across all five typed property tables (`node_props_text`, `node_props_int`, `node_props_real`, `node_props_bool`, `node_props_json`). The subquery uses `COALESCE` to return the value from the table that holds it. In comparison contexts (WHERE clauses) the native types are preserved. In RETURN contexts everything is cast to text.

**Nested property access.** In an expression such as `n.metadata.city`, `metadata` is stored as a JSON blob. The transformer generates `json_extract(n_metadata_subquery, '$.city')` and builds the extraction path recursively.

### Stage 3: The Executor

The executor orchestrates the full pipeline and manages the SQLite connection state. Its entry point is `cypher_executor_execute()`, which:

1. Calls `parse_cypher_query_ext()` to get the AST.
2. Calls `cypher_executor_execute_ast()` to dispatch on AST type.
3. For `AST_NODE_QUERY` and `AST_NODE_SINGLE_QUERY`, delegates to `dispatch_query_pattern()`.
4. `dispatch_query_pattern()` analyses the clause combination in the query (MATCH, RETURN, CREATE, SET, DELETE, and so on). It selects the best-matching handler from the pattern registry.
5. The selected handler calls the appropriate transformer functions to produce SQL. Then it calls `sqlite3_prepare_v2()` and `sqlite3_step()` to execute the SQL.
6. UNION queries bypass the pattern dispatcher and go directly through the transform layer, which handles them as a special `AST_NODE_UNION` case.

**EXPLAIN mode.** If the query starts with `EXPLAIN`, the executor runs the transformer but does not execute the SQL. Instead it returns a text result that contains the matched pattern name, the clause flags, and the generated SQL string. Use it to debug unexpected behaviour.

### Stage 4: Result Formatting

`executor_result.c` and `agtype.c` format raw SQLite column values into JSON. The `cypher()` SQL function always returns a JSON array of row objects:

```json
[{"b.name": "Bob"}, {"b.name": "Carol"}]
```

Some queries return nodes and relationships as entities instead of scalar properties. The AGE-compatible `agtype` system serialises these graph objects with type annotations. Modification queries without a RETURN clause return a plain-text statistics string.

## Extension Architecture

GraphQLite loads into SQLite as a shared library extension. The entry point `sqlite3_graphqlite_init()` registers several SQL functions on the current database connection.

### Per-Connection Caching

The most important structural detail is the `connection_cache`:

```c
typedef struct {
    sqlite3 *db;
    cypher_executor *executor;
    csr_graph *cached_graph;
} connection_cache;
```

This struct is allocated once per database connection and registered through the user-data pointer of `sqlite3_create_function`. It holds:

- A `cypher_executor` instance, which holds the schema manager and the property key cache. Executors are expensive to create (schema initialisation, prepared statement allocation). Therefore, the first call to `cypher()` creates the executor, and all subsequent calls on the same connection reuse it.
- A `csr_graph` pointer for the in-memory graph needed by algorithm functions. This is `NULL` until the user explicitly calls `gql_load_graph()`.

When the database connection closes, SQLite calls the destructor registered with the function. The destructor frees the executor and any cached graph.

### Registered SQL Functions

The extension registers:

| Function | Purpose |
|---|---|
| `cypher(query)` | Execute a Cypher query, return JSON |
| `cypher(query, params_json)` | Execute with parameters |
| `graphqlite_test()` | Health check |
| `gql_load_graph()` | Build CSR from current tables, cache it |
| `gql_unload_graph()` | Free cached CSR graph |
| `gql_reload_graph()` | Invalidate and rebuild CSR cache |

Schema initialisation (`CREATE TABLE IF NOT EXISTS ...`) happens inside `cypher_executor_create()`, which is called on the first `cypher()` invocation. Extension loading takes approximately 5ms to complete this step.

## Language Bindings

The Python and Rust bindings wrap the `cypher()` SQL function. They do not link directly against GraphQLite's C API.

**Python.** `Connection._load_extension()` calls `sqlite3.Connection.load_extension()` with the path to `graphqlite.dylib` (or `.so`/`.dll`). After loading, every `connection.cypher(query, params)` call issues `SELECT cypher(?, ?)` against the underlying `sqlite3.Connection`. The JSON result is parsed and returned as a `CypherResult` object (a list of dicts). Thus Python adds one round-trip through `sqlite3_exec`, but it has no C-level coupling other than the SQLite extension API.

**Rust.** The Rust binding uses `rusqlite` and also loads the extension with `Connection::load_extension()`. Cypher queries are executed as `SELECT cypher(?)` statements. Higher-level helpers in `src/` (graph operations, algorithm wrappers) build Cypher strings and parse the JSON results. The `Graph` struct maintains an open `rusqlite::Connection` with the extension already loaded.

## Graph Algorithm Integration

Graph algorithms (PageRank, Betweenness Centrality, Dijkstra, Louvain, and so on) operate on the CSR graph cache, not directly on the EAV tables. The integration path is:

1. The user can call `SELECT gql_load_graph()`. This reads all rows from `nodes` and `edges`, builds a CSR (Compressed Sparse Row) representation in heap memory, and stores it in `connection_cache.cached_graph`.
2. Each subsequent `cypher()` call syncs the `cached_graph` pointer into the current executor: `executor->cached_graph = cache->cached_graph`.
3. When the query dispatcher processes a RETURN-only query and finds a function name such as `pageRank()` or `dijkstra()`, it dispatches to the graph algorithm subsystem instead of the normal SQL path.
4. The algorithm reads the CSR structure, runs its computation in C, and returns results as a JSON array. The normal result formatter formats and returns this array.

The CSR provides O(1) access to a node's neighbours (through the `row_ptr` and `col_idx` arrays). This is critical for iterative algorithms that traverse the graph many times. The EAV tables do not have this property. To follow an edge in SQL, SQLite needs at least one B-tree lookup on `edges.source_id`.

If `gql_load_graph()` has not been called, each algorithm call loads the graph for itself and frees it after. A Cypher write on the same connection marks a loaded graph as stale, and the next algorithm call rebuilds it. After a write that does not go through `cypher()` (raw SQL, or another connection), call `gql_reload_graph()`.
