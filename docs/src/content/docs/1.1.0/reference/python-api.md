---
title: Python API Reference
slug: 1.1.0/reference/python-api
---

## Module-level Functions

### `graphqlite.connect`

```python
graphqlite.connect(database=":memory:", extension_path=None, **kwargs) -> Connection
```

Open a new SQLite connection with GraphQLite loaded.

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `database` | str | `":memory:"` | SQLite database path or `":memory:"` |
| `extension_path` | str | None | `None` | Path to the `.dylib`/`.so`/`.dll` (auto-detected if `None`) |
| `**kwargs` | | | Passed to `sqlite3.connect()` |

Returns: `Connection`

***

### `graphqlite.wrap`

```python
graphqlite.wrap(conn: sqlite3.Connection, extension_path=None) -> Connection
```

Wrap an existing `sqlite3.Connection` with GraphQLite loaded into it.

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `conn` | `sqlite3.Connection` | required | An open SQLite connection |
| `extension_path` | str | None | `None` | Path to extension (auto-detected if `None`) |

Returns: `Connection`

***

### `graphqlite.load`

```python
graphqlite.load(conn, entry_point=None) -> None
```

Load the GraphQLite extension into `conn` without wrapping it. Use this function when you want to keep a plain `sqlite3.Connection`.

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `conn` | `sqlite3.Connection` | required | Connection to load into |
| `entry_point` | str | None | `None` | Extension entry point symbol (auto-detected if `None`) |

***

### `graphqlite.loadable_path`

```python
graphqlite.loadable_path() -> str
```

Return the filesystem path of the extension library, without the file suffix. You can pass it to `conn.load_extension()` manually.

***

## `Connection`

A thin wrapper around `sqlite3.Connection` that adds Cypher query support.

### `Connection.cypher`

```python
conn.cypher(query: str, params=None) -> CypherResult
```

Execute a Cypher query.

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `query` | str | required | Cypher query string |
| `params` | dict | None | `None` | Parameter map (GraphQLite substitutes the values for `$name` placeholders) |

Returns: `CypherResult`

Raises: `CypherError` (a subclass of `sqlite3.Error`) on parse, validation or execution failure. See [`CypherError`](#cyphererror).

**Example**

```python
result = conn.cypher("MATCH (n:Person) WHERE n.age > $min RETURN n.name", {"min": 25})
for row in result:
    print(row["n.name"])
```

***

### `Connection.iter_rows`

```python
conn.iter_rows(query: str, params=None) -> Iterator[dict]
```

Stream a Cypher query's rows through the `cypher_rows` virtual table (see
the SQL interface reference). The method yields one dict per row as SQLite steps
the result. The keys and value shapes are the same as those that
`Connection.cypher` produces. Thus peak memory is one row, and the consumer can
stop early. A write query without `RETURN` yields one dict of modification counts.

Raises: `CypherError` (a subclass of `sqlite3.Error`) on parse, validation or execution failure.

**Example**

```python
for row in conn.iter_rows("MATCH (n:Person) RETURN n.name AS name, n.age AS age"):
    print(row["name"], row["age"])
```

***

### `Connection.validate`

```python
conn.validate(query: str) -> ValidationResult
```

Validate a Cypher query without executing it. The query goes through the
scanner, the grammar and the same compile-time semantic pass that `cypher()`
runs before transform. This method never reads or writes the graph, so when you
validate a `CREATE`, it creates nothing. It does not detect errors that occur
only during transform or execution (an unknown variable, for example).

Returns: `ValidationResult`, truthy when the query is valid. When it is not
valid, `diagnostic` holds a `Diagnostic` with these fields:

* `code`: `PARSE_ERROR` for scanner and grammar failures, or `VALIDATION_ERROR`
  for static semantic violations such as `RETURN NOT 1`
* `message`
* `line` and `column`: for parse errors, the 1-based location of the token that
  caused the error (`None` otherwise)

**Example**

```python
v = conn.validate("MATCH (n:Person RETURN n.name")
if not v:
    d = v.diagnostic
    print(d.code, d.line, d.column, d.message)
    # PARSE_ERROR 1 17 Line 1, Col 17: syntax error, unexpected RETURN, expecting ')'
```

***

### `Connection.capabilities`

```python
conn.capabilities() -> Capabilities
```

Return what this build of the extension supports. See `cypher_capabilities()` in the [SQL Interface Reference](../sql-interface/). `caps.supports(flag)` returns `True` when the feature `flag` is available.

***

### `Connection.execute`

```python
conn.execute(sql: str, parameters=()) -> sqlite3.Cursor
```

Execute raw SQL. Passes through to the underlying `sqlite3.Connection`.

***

### `Connection.commit`

```python
conn.commit() -> None
```

Commit the current transaction.

***

### `Connection.rollback`

```python
conn.rollback() -> None
```

Roll back the current transaction.

***

### `Connection.close`

```python
conn.close() -> None
```

Close the connection and release all resources.

***

### `Connection.sqlite_connection`

```python
conn.sqlite_connection -> sqlite3.Connection
```

The underlying `sqlite3.Connection` object.

***

## `CypherError`

```python
class CypherError(sqlite3.Error)
```

`Connection.cypher`, `Connection.iter_rows` and everything built on them raise
this error when the extension rejects a query. It is a subclass of
`sqlite3.Error`, so existing `except sqlite3.Error` handlers continue to work.
It adds the fields of the extension's structured error object:

| Attribute | Type | Description |
|-----------|------|-------------|
| `message` | str | Human-readable reason (also `str(err)`) |
| `code` | str | None | `PARSE_ERROR`, `VALIDATION_ERROR`, `EXECUTION_ERROR`, `NOT_IMPLEMENTED`, `MEMORY_ERROR`, `INTERNAL_ERROR` or `BUSY` |
| `line`, `column` | int | None | 1-based location of the offending token for parse errors |
| `retryable` | bool | `True` when `code` is `BUSY`: a different connection holds the write lock, and you can run the query again |

```python
try:
    conn.cypher("MATCH (n:Person RETURN n.name")
except graphqlite.CypherError as e:
    print(e.code, e.line, e.column)   # PARSE_ERROR 1 17
```

***

## `ValidationResult` and `Diagnostic`

`Connection.validate` and `Graph.validate` return these frozen dataclasses.

```python
@dataclass(frozen=True)
class Diagnostic:
    code: str
    message: str
    line: Optional[int] = None
    column: Optional[int] = None

@dataclass(frozen=True)
class ValidationResult:
    valid: bool
    diagnostic: Optional[Diagnostic] = None   # None when valid
```

`bool(result)` is `result.valid`. `str(diagnostic)` renders as
`PARSE_ERROR at 1:17: ...` or `VALIDATION_ERROR: ...`.

***

## `CypherResult`

`Connection.cypher()` returns this object. It represents the result set of a Cypher query.

### Properties

| Property | Type | Description |
|----------|------|-------------|
| `.columns` | `list[str]` | Ordered list of column names |

### Methods

| Method | Signature | Description |
|--------|-----------|-------------|
| `len` | `len(result) -> int` | Number of rows |
| `iter` | `for row in result` | Iterate rows as `dict` |
| `index` | `result[i]` | Access a row by 0-based index (returns `dict`) |
| `to_list` | `result.to_list() -> list[dict]` | Return all rows as a list of dicts |

**Example**

```python
result = conn.cypher("MATCH (n:Person) RETURN n.name, n.age")
print(result.columns)      # ['n.name', 'n.age']
print(len(result))         # row count
for row in result:
    print(row["n.name"])
rows = result.to_list()    # list of dicts
```

***

## `Graph`

`Graph` is a high-level graph API built on `Connection`. It manages a single named graph in a SQLite database.

### Constructor

```python
graphqlite.Graph(db_path=":memory:", extension_path=None)
graphqlite.graph(db_path=":memory:", extension_path=None) -> Graph
```

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `db_path` | str | `":memory:"` | SQLite database path |
| `extension_path` | str | None | `None` | Path to extension (auto-detected if `None`) |

***

### Node Operations

#### `Graph.upsert_node`

```python
graph.upsert_node(node_id: str, node_data: dict, label: str = "Entity") -> None
```

Insert or update a node. `node_id` is a user-defined string identifier. The method stores it as the `id` property of the node. `label` applies only when the method creates the node.

#### `Graph.get_node`

```python
graph.get_node(id: str) -> dict | None
```

Return the node whose `id` property is `id`, or `None` if not found. The dict has these keys: `id` (the internal integer ID), `labels` (a list) and `properties` (a dict that includes your string `id`).

#### `Graph.has_node`

```python
graph.has_node(id: str) -> bool
```

Return `True` if a node with user ID `id` exists.

#### `Graph.delete_node`

```python
graph.delete_node(id: str) -> None
```

Delete the node and all its incident edges.

#### `Graph.get_all_nodes`

```python
graph.get_all_nodes(label: str = None) -> list[dict]
```

Return all nodes. If `label` is given, filter to that label only.

***

### Edge Operations

#### `Graph.upsert_edge`

```python
graph.upsert_edge(source_id: str, target_id: str, edge_data: dict, rel_type: str = "RELATED", edge_id: str = None) -> None
```

Insert or update an edge from `source_id` to `target_id` of type `rel_type`. The two nodes must exist. If you give `edge_id`, the method stores it as the `id` property of the edge and uses it to find the edge. Different values of `edge_id` make parallel edges.

**Note**: This method uses merge semantics. It keeps existing properties that are not in `edge_data`.

#### `Graph.get_edge`

```python
graph.get_edge(src: str, dst: str, rel_type: str = None) -> dict | None
```

Return the edge as a dict with the keys `id`, `type`, `startNode`, `endNode` and `properties`, or `None` if there is no edge. If `rel_type` is `None`, returns the first matching edge.

#### `Graph.has_edge`

```python
graph.has_edge(src: str, dst: str, rel_type: str = None) -> bool
```

Return `True` if an edge from `src` to `dst` (optionally of `rel_type`) exists.

#### `Graph.delete_edge`

```python
graph.delete_edge(src: str, dst: str, rel_type: str = None) -> None
```

Delete the matching edge(s).

#### `Graph.get_all_edges`

```python
graph.get_all_edges() -> list[dict]
```

Return all edges. Each row is a dict with `source`, `target`, and `r` keys.

***

### Query Methods

#### `Graph.node_degree`

```python
graph.node_degree(id: str) -> int
```

Total degree (in + out) of the node.

#### `Graph.get_neighbors`

```python
graph.get_neighbors(id: str) -> list[dict]
```

Return nodes connected to `id` in either direction (undirected, both incoming and outgoing edges).

#### `Graph.get_node_edges`

```python
graph.get_node_edges(id: str) -> list[dict]
```

Return all edges incident to `id` (in and out). Each row is a dict with `source`, `target`, and `r` keys, the same shape as `get_edges_from` / `get_edges_to`.

#### `Graph.get_edges_from`

```python
graph.get_edges_from(id: str) -> list[dict]
```

Return outgoing edges from `id`.

#### `Graph.get_edges_to`

```python
graph.get_edges_to(id: str) -> list[dict]
```

Return incoming edges to `id`.

#### `Graph.get_edges_by_type`

```python
graph.get_edges_by_type(id: str, rel_type: str) -> list[dict]
```

Return edges of a specific type incident to `id`.

#### `Graph.stats`

```python
graph.stats() -> dict
```

Return graph statistics. Keys: `node_count`, `edge_count`.

#### `Graph.query`

```python
graph.query(cypher: str, params: dict = None) -> list[dict]
```

Execute a Cypher query and return all rows as a list of dicts.

#### `Graph.validate`

```python
graph.validate(cypher: str) -> ValidationResult
```

Validate a Cypher query without executing it. See [`Connection.validate`](#connectionvalidate).

***

### Graph Cache

#### `Graph.load_graph`

```python
graph.load_graph() -> dict
```

Load the graph into the in-memory adjacency cache for algorithm use. Returns a dict with the keys `status`, `node_count` and `edge_count`.

#### `Graph.unload_graph`

```python
graph.unload_graph() -> dict
```

Release the in-memory adjacency cache.

#### `Graph.reload_graph`

```python
graph.reload_graph() -> dict
```

Unload and reload the cache. Call this method after a bulk insert, direct SQL, or a write from a different connection. After a Cypher write on this connection, the next algorithm call loads the graph again by itself.

#### `Graph.graph_loaded`

```python
graph.graph_loaded() -> bool
```

Return `True` if the adjacency cache is currently loaded.

***

### Graph Algorithms

`shortest_path` and `astar` return one dict. All other algorithm methods return lists of dicts. See [Graph Algorithms](../algorithms/) for full parameter and return field documentation.

| Method | Signature |
|--------|-----------|
| PageRank | `graph.pagerank(damping=0.85, iterations=20)` |
| Degree centrality | `graph.degree_centrality()` |
| Betweenness centrality | `graph.betweenness_centrality()` |
| Closeness centrality | `graph.closeness_centrality()` |
| Eigenvector centrality | `graph.eigenvector_centrality(iterations=100)` |
| Label propagation | `graph.community_detection(iterations=10)` |
| Louvain | `graph.louvain(resolution=1.0)` |
| Leiden | `graph.leiden_communities(resolution=1.0, random_seed=None)` |
| Weakly connected components | `graph.weakly_connected_components()` |
| Strongly connected components | `graph.strongly_connected_components()` |
| Shortest path | `graph.shortest_path(source, target, weight_property=None)` |
| A\* | `graph.astar(source, target, lat_prop=None, lon_prop=None)` |
| All-pairs shortest path | `graph.all_pairs_shortest_path()` |
| BFS | `graph.bfs(start, max_depth=-1)` |
| DFS | `graph.dfs(start, max_depth=-1)` |
| Node similarity | `graph.node_similarity(node1_id=None, node2_id=None, threshold=0.0, top_k=0)` |
| KNN | `graph.knn(node_id, k=10)` |
| Triangle count | `graph.triangle_count()` |

### Method Aliases

`Graph` also has these aliases:

| Alias | Canonical Method |
|-------|-----------------|
| `dijkstra` | `shortest_path` |
| `a_star` | `astar` |
| `apsp` | `all_pairs_shortest_path` |
| `wcc`, `connected_components` | `weakly_connected_components` |
| `scc` | `strongly_connected_components` |
| `betweenness` | `betweenness_centrality` |
| `closeness` | `closeness_centrality` |
| `breadth_first_search` | `bfs` |
| `depth_first_search` | `dfs` |
| `triangles` | `triangle_count` |

***

### Bulk Operations

#### `Graph.insert_nodes_bulk`

```python
graph.insert_nodes_bulk(
    nodes: list[tuple[str, dict[str, Any], str]]
) -> dict[str, int]
```

Insert multiple nodes in a single transaction. This method bypasses Cypher. Each tuple is `(external_id, properties, label)`. Returns a dict mapping each external ID to its internal SQLite rowid.

```python
id_map = g.insert_nodes_bulk([
    ("alice", {"name": "Alice", "age": 30}, "Person"),
    ("bob",   {"name": "Bob",   "age": 25}, "Person"),
])
# id_map = {"alice": 1, "bob": 2}
```

#### `Graph.insert_edges_bulk`

```python
graph.insert_edges_bulk(
    edges: list[tuple[str, str, dict[str, Any], str]],
    id_map: dict[str, int] = None
) -> int
```

Insert multiple edges in a single transaction. Each tuple is `(source_id, target_id, properties, rel_type)`. The optional `id_map` (from `insert_nodes_bulk`) maps external IDs to internal rowids for fast resolution. Returns the number of edges inserted. If an ID is not in `id_map`, the method looks it up in the database. Raises `ValueError` if the node does not exist.

#### `Graph.insert_graph_bulk`

```python
graph.insert_graph_bulk(
    nodes: list[tuple[str, dict[str, Any], str]],
    edges: list[tuple[str, str, dict[str, Any], str]]
) -> BulkInsertResult
```

Insert nodes and edges together. Internally this method calls `insert_nodes_bulk` and then `insert_edges_bulk`. It returns a `BulkInsertResult` dataclass:

| Field | Type | Description |
|-------|------|-------------|
| `nodes_inserted` | `int` | Number of nodes inserted |
| `edges_inserted` | `int` | Number of edges inserted |
| `id_map` | `dict[str, int]` | Mapping from external IDs to internal rowids |

#### `Graph.resolve_node_ids`

```python
graph.resolve_node_ids(ids: list[str]) -> dict[str, int]
```

Look up internal rowids for existing nodes by their external IDs. Returns `{external_id: internal_rowid}`. Use this to build an `id_map` for `insert_edges_bulk` when you connect to nodes from a previous insert operation.

***

### Batch Operations

> **Non-atomicity warning:** Batch upsert methods call `upsert_node`/`upsert_edge` in a loop. If an operation fails, the earlier operations stay completed. For atomic batch inserts, use the bulk insert methods instead, or put the call in an explicit transaction.

#### `Graph.upsert_nodes_batch`

```python
graph.upsert_nodes_batch(
    nodes: list[tuple[str, dict[str, Any], str]]
) -> None
```

Upsert multiple nodes. Each tuple is `(node_id, properties, label)`. This method uses MERGE semantics (update if exists, create if not).

#### `Graph.upsert_edges_batch`

```python
graph.upsert_edges_batch(
    edges: list[tuple[str, str, dict[str, Any], str]]
) -> None
```

Upsert multiple edges. Each tuple is `(source_id, target_id, properties, rel_type)`. This method uses MERGE semantics.

***

### Export

#### `Graph.to_rustworkx`

```python
graph.to_rustworkx() -> tuple[PyDiGraph, dict[str, int]]
```

Export the graph to a `rustworkx.PyDiGraph`. The second value maps the `id` property of each node to its index in the `PyDiGraph`. Requires `rustworkx` to be installed.

***

## `GraphManager`

`GraphManager` manages multiple named graphs, which are separate SQLite files in a base directory.

### Constructor

```python
graphqlite.GraphManager(base_path: str, extension_path: str = None)
graphqlite.graphs(base_path: str, extension_path: str = None) -> GraphManager
```

| Parameter | Type | Description |
|-----------|------|-------------|
| `base_path` | str | Directory containing graph database files |
| `extension_path` | str | None | Path to extension (auto-detected if `None`) |

### Methods

| Method | Signature | Description |
|--------|-----------|-------------|
| `list` | `manager.list() -> list[str]` | Names of all graphs in `base_path` |
| `exists` | `manager.exists(name: str) -> bool` | True if a graph named `name` exists |
| `create` | `manager.create(name: str) -> Graph` | Create and return a new graph |
| `open` | `manager.open(name: str) -> Graph` | Open an existing graph (raises if not found) |
| `open_or_create` | `manager.open_or_create(name: str) -> Graph` | Open or create |
| `drop` | `manager.drop(name: str) -> None` | Delete the graph database file |
| `query` | `manager.query(cypher: str, graphs: list[str], params: dict = None) -> CypherResult` | Query across multiple graphs. `graphs` must list every graph named in a `FROM` clause (raises `ValueError` if empty) |
| `query_sql` | `manager.query_sql(sql: str, graphs: list[str], parameters: tuple = ()) -> list` | Raw SQL across multiple graphs |
| `close` | `manager.close() -> None` | Close all open connections |

### Dunder Methods

| Method | Description |
|--------|-------------|
| `__iter__` | Iterate over all graph names in `base_path` (same as `list()`) |
| `__contains__` | `name in manager`: True if a graph named `name` exists (same as `exists()`) |
| `__len__` | `len(manager)`: number of graphs in `base_path` |
| `__enter__` / `__exit__` | Context manager support (calls `close()` on exit) |

***

## Utilities

### `graphqlite.escape_string`

```python
graphqlite.escape_string(s: str) -> str
```

Escape a string for safe embedding in a Cypher query literal (backslashes, quotes and control characters).

### `graphqlite.sanitize_rel_type`

```python
graphqlite.sanitize_rel_type(type: str) -> str
```

Change a relationship type string to a safe identifier. Each character that is not a letter, a digit or an underscore becomes `_`. The case does not change. If the result starts with a digit or is a reserved word, it gets the prefix `REL_`.

### `graphqlite.utils.format_props`

```python
graphqlite.utils.format_props(props: dict, escape_fn=escape_string) -> str
```

Format a properties dict as a Cypher property string. For example, `{"name": "Alice", "age": 30}` becomes `name: 'Alice', age: 30`, without the braces. The function applies `escape_fn` to string values. The default is `escape_string`.

### `graphqlite.CYPHER_RESERVED`

```python
graphqlite.CYPHER_RESERVED -> set[str]
```

This is the set of all Cypher reserved keywords. `sanitize_rel_type()` uses it to find the names that need a prefix.
