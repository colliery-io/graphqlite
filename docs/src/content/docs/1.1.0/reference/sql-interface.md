---
title: SQL Interface Reference
slug: 1.1.0/reference/sql-interface
---

GraphQLite is a standard SQLite extension. When you load it, it registers SQL scalar functions and creates the graph schema in the current database.

***

## Loading the Extension

**SQLite shell**

```sql
.load build/graphqlite
SELECT graphqlite_test();
```

Give the path of the extension file without the `.dylib`, `.so` or `.dll` suffix.

**Python (manual)**

```python
import sqlite3
conn = sqlite3.connect(":memory:")
conn.enable_load_extension(True)
conn.load_extension("build/graphqlite")
```

**Python (via graphqlite)**

```python
import graphqlite
conn = graphqlite.connect(":memory:")
```

**Rust**

```rust
let conn = graphqlite::Connection::open_in_memory()?;
```

**Entry point symbol**: `sqlite3_graphqlite_init`

On initialization the extension:

1. Creates all schema tables (if not already present).
2. Creates all indexes.
3. Registers the SQL functions listed below.

***

## Registered SQL Functions

### `cypher(query [, params_json])`

```sql
SELECT cypher('MATCH (n:Person) RETURN n.name, n.age');
SELECT cypher('MATCH (n:Person) WHERE n.age > $min RETURN n.name', '{"min": 25}');
```

**Arguments**

| Argument | Type | Required | Description |
|----------|------|----------|-------------|
| `query` | TEXT | Yes | Cypher query string |
| `params_json` | TEXT (JSON) | No | JSON object whose keys map to `$name` placeholders |

**Returns**: TEXT, a JSON array of objects. Each object represents one result row. Keys are the column names from the `RETURN` clause. A query with no results returns `[]`.

**Result format**

```json
[
  {"n.name": "Alice", "n.age": 30},
  {"n.name": "Bob",   "n.age": 25}
]
```

For a single-column result the key is the expression text or alias from `RETURN`. For write queries with no `RETURN` clause, the result is a JSON **object** of modification counts:

```json
{"nodes_created": 2, "relationships_created": 1, "nodes_deleted": 0, "relationships_deleted": 0, "properties_set": 0}
```

The first byte distinguishes the two shapes: `[` is a result set, `{` is a statistics object (or an error object, which also has an `error` key). The empty array `[]` is only returned when a `RETURN` clause produced zero matching rows.

**Error handling**: on failure the function raises an SQLite error whose text is a JSON object:

```json
{"error": "Line 1, Col 17: syntax error, unexpected RETURN, expecting ')'", "code": "PARSE_ERROR", "line": 1, "column": 17}
```

| Key | Present | Meaning |
|-----|---------|---------|
| `error` | always | Human-readable reason. Grammar errors name the unexpected token and, if known, the expected one |
| `code` | always | `PARSE_ERROR` (scanner or grammar), `VALIDATION_ERROR` (compile-time semantic check such as `RETURN NOT 1` or a UNION column mismatch), `EXECUTION_ERROR` (transform or runtime), `NOT_IMPLEMENTED`, `MEMORY_ERROR`, `INTERNAL_ERROR`, `BUSY` (another connection holds the write lock). For `BUSY`, the SQLite result code is `SQLITE_BUSY` and you can retry the query (see Transaction Behavior) |
| `line`, `column` | parse errors | 1-based location of the offending token |

`{"error", "code"}` is the stable subset. `line` and `column` are only added when known. The message is JSON-escaped, so quotes and control characters in it are safe to decode. To get the same diagnostics without running the query, use `cypher_validate()`.

***

### `cypher_rows(query [, params_json])` (table-valued)

```sql
SELECT c0, c1 FROM cypher_rows('MATCH (n:Person) RETURN n.name, n.age') LIMIT 100;
SELECT row FROM cypher_rows('MATCH (n:Person) WHERE n.age > $min RETURN n', '{"min": 25}');
```

This is an eponymous virtual table that gives the results of the same query as
SQL rows. Use it for large results and for results that you want to page,
filter, or join in SQL. SQLite steps the table one row at a time. Thus peak
memory is one row, not the whole JSON string that `cypher()` builds, and
`LIMIT` stops the scan.

| Column | Type | Description |
|--------|------|-------------|
| `row` | TEXT (JSON) | The row as a JSON object keyed by `RETURN` column name. This is the same object that `cypher()` puts in its array |
| `cols` | TEXT (JSON) | Array of the `RETURN` column names |
| `ncols` | INTEGER | Number of `RETURN` columns |
| `c0` … `c31` | native | Positional values: integers, reals and booleans (0/1) keep their SQLite types, strings are TEXT, nodes/relationships/paths/lists/maps are JSON text |
| `query`, `params` | hidden | The function-call arguments |

A write query without `RETURN` gives one row. Its `row` is the statistics
object. Its `c0`…`c4` are `nodes_created`, `relationships_created`,
`nodes_deleted`, `relationships_deleted`, `properties_set`. Errors raise the
same structured `{"error": ..., "code": ...}` message that `cypher()` raises.

```sql
-- compose with the rest of SQL
SELECT p.c0 AS name, sum(value) AS total
FROM cypher_rows('MATCH (p:Person) RETURN p.name, p.scores') AS p, json_each(p.c1)
GROUP BY p.c0;
```

There are no positional columns after the 32nd. For wider projections, use
`row`. The table shares the connection's executor and statement cache with
`cypher()`.

***

### `cypher_validate(query)`

```sql
SELECT cypher_validate('MATCH (n:Person) RETURN n.name');
```

This function validates a Cypher query without executing it. The query goes
through the scanner, the grammar and the same compile-time semantic pass that
`cypher()` runs before transform. The function never reads or writes the graph,
so when you validate a `CREATE`, it creates nothing. It does not detect errors
that occur only during transform or execution (an unknown variable, for example).

**Returns**: TEXT, a JSON object:

```json
{"valid": true}
```

or, for a syntax error, the same keys that the `cypher()` error object has:

```json
{"valid": false, "error": "Line 1, Col 17: syntax error, unexpected RETURN, expecting ')'", "code": "PARSE_ERROR", "line": 1, "column": 17}
```

or, for a static semantic violation:

```json
{"valid": false, "error": "SyntaxError: InvalidArgumentType: Type mismatch: expected Boolean but was Integer", "code": "VALIDATION_ERROR"}
```

`line` and `column` are 1-based. They are present only when the parser can
locate the problem (scanner and grammar errors). Scanner-stage errors, such as
an unterminated string or an out-of-range integer literal, point at the start
of the token that caused the error.

***

### `regexp(pattern, string)`

```sql
SELECT regexp('^Al.*', 'Alice');   -- 1
SELECT regexp('^Al.*', 'Bob');     -- 0
```

This function does a POSIX extended regular expression (ERE) match. GraphQLite uses it internally for the `=~` operator. It returns `1` if `string` matches `pattern`, and `0` otherwise. The `(?i)` prefix enables case-insensitive matching.

**Arguments**

| Argument | Type | Description |
|----------|------|-------------|
| `pattern` | TEXT | POSIX extended regular expression (ERE) |
| `string` | TEXT | String to test |

**Returns**: INTEGER (`1` or `0`)

***

### `gql_load_graph()`

```sql
SELECT gql_load_graph();
```

This function loads the graph adjacency structure into an in-memory cache for the graph algorithms. The cache is optional. Without it, each algorithm call loads the graph and then frees it. Load the cache when you run more than one algorithm on the same connection.

This is an SQL function and not a Cypher function. Call it directly: `cypher('RETURN gql_load_graph()')` is an error.

**Returns**: TEXT, a JSON status object: `{"status": "loaded", "nodes": N, "edges": M}`. If the graph is already loaded, returns `{"status": "already_loaded", "nodes": N, "edges": M}` instead.

***

### `gql_unload_graph()`

```sql
SELECT gql_unload_graph();
```

This function releases the in-memory adjacency cache.

**Returns**: TEXT, a JSON status object: `{"status": "unloaded"}`. If no graph is loaded, returns `{"status": "not_loaded"}`.

***

### `gql_reload_graph()`

```sql
SELECT gql_reload_graph();
```

This function unloads and reloads the cache. Call it after a change that does not go through `cypher()` on this connection. Examples are direct SQL writes, the bulk insert methods of the bindings, and writes from a different connection.

**Returns**: TEXT, a JSON status object: `{"status": "reloaded", "previous_nodes": P, "previous_edges": Q, "nodes": N, "edges": M}`

***

### `gql_graph_loaded()`

```sql
SELECT gql_graph_loaded();
```

This function checks whether the adjacency cache is currently loaded.

**Returns**: TEXT, a JSON object: `{"loaded": true, "nodes": N, "edges": M}` if loaded, `{"loaded": false, "nodes": 0, "edges": 0}` if not.

***

### `graphqlite_test()`

```sql
SELECT graphqlite_test();
```

This is a smoke-test function. It returns a success string if the extension is loaded and works.

**Returns**: TEXT, `"GraphQLite extension loaded successfully!"`

***

## Query Patterns

**Read and iterate rows in Python**

```python
import json, sqlite3, graphqlite

conn = graphqlite.connect("graph.db")
raw = conn.execute("SELECT cypher('MATCH (n:Person) RETURN n.name, n.age')").fetchone()[0]
rows = json.loads(raw)
for row in rows:
    print(row["n.name"], row["n.age"])
```

**Parameterized query via SQL**

```sql
SELECT cypher(
  'MATCH (n:Person) WHERE n.age > $min RETURN n.name',
  json_object('min', 25)
);
```

**Write query**

```sql
SELECT cypher('CREATE (:Person {name: ''Alice'', age: 30})');
```

A string literal in Cypher can use single quotes or double quotes. In a SQL string, double each single quote: `''`. Double quotes need no change: `cypher('CREATE (:Person {name: "Alice"})')`.

***

## Transaction Behavior

* The `cypher()` function participates in the current SQLite transaction.
* Outside an explicit transaction, SQLite commits each write query (`CREATE`, `MERGE`, `SET`, `DELETE`, and so on) when it finishes. To commit more than one query together, put them between `BEGIN` and `COMMIT`.
* `gql_load_graph()` reads a snapshot at call time. A write through `cypher()` on the same connection makes the cache stale, and the next algorithm call loads the graph again. For all other writes, call `gql_reload_graph()`.

**Example**

```sql
BEGIN;
SELECT cypher('CREATE (:Person {name: ''Alice''})');
SELECT cypher('CREATE (:Person {name: ''Bob''})');
COMMIT;
```

### Several connections writing

SQLite allows one writer at a time. A `SELECT cypher('CREATE ...')` starts
as a read and becomes a write when it writes. In WAL mode, this upgrade fails
immediately if another connection has written since the read began. It does not
wait for the busy timeout. The query then fails with code `BUSY` (SQLite result
code `SQLITE_BUSY`) and writes nothing. Run it again.

To make writers wait for each other instead, take the write lock first:

```sql
BEGIN IMMEDIATE;   -- waits up to the busy timeout for the write lock
SELECT cypher('MERGE (:Person {name: ''Alice''})');
COMMIT;
```

For a busy error, `CypherError.retryable` is true in Python, and
`Error::is_busy()` is true in Rust.

***

## Direct Schema Access

The graph schema tables are ordinary SQLite tables. You can query them directly to inspect the graph or to integrate it with other data.

```sql
-- Count nodes by label
SELECT label, count(*) FROM node_labels GROUP BY label;

-- List all property keys
SELECT key FROM property_keys ORDER BY key;

-- Find all text properties for node 1
SELECT pk.key, np.value
FROM node_props_text np
JOIN property_keys pk ON pk.id = np.key_id
WHERE np.node_id = 1;
```

Direct writes to schema tables bypass Cypher validation and the property key cache. Prefer `cypher()` for mutations.

***

### `cypher_capabilities()`

```sql
SELECT cypher_capabilities();
SELECT json_extract(cypher_capabilities(), '$.features.existential_subquery_full');
```

This function returns what this build of the extension supports. A client can
thus detect features at run time and does not need to compare version strings
(GitHub #17). The function takes no arguments and never reads or writes the graph.

**Returns**: TEXT, a JSON object:

```json
{"schema_version": 1,
 "graphqlite_version": "1.1.0",
 "cypher_dialect": "openCypher 9",
 "sqlite": {"version": "3.54.1", "json1": true},
 "neo4j_compat": false,
 "features": {"bracket_property_access": true, "list_literals": true,
              "existential_subquery_full": true, "load_csv": true, "...": true}}
```

| Key | Meaning |
|---|---|
| `schema_version` | Changes only when a key of this object is added, renamed or removed. New entries inside `features` do not change it. |
| `graphqlite_version` | The extension version (`GRAPHQLITE_VERSION`). |
| `cypher_dialect` | The Cypher dialect the grammar follows. |
| `sqlite.version`, `sqlite.json1` | The SQLite library the extension is running in and whether its JSON functions are available. |
| `neo4j_compat` | Reserved for a Neo4j compatibility mode. It is currently always `false`. |
| `features` | One boolean per feature flag. Read a missing flag as `false`. |

The bindings give the same document through `Connection::capabilities()` (Rust,
a `Capabilities` struct) and `Connection.capabilities()` (Python, a
`Capabilities` dataclass).
