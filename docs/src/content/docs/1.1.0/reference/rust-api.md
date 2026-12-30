---
title: Rust API Reference
slug: 1.1.0/reference/rust-api
---

Crate: `graphqlite`

***

## `Connection`

`Connection` is a low-level connection type. It wraps `rusqlite::Connection` and adds Cypher support.

### Constructors

```rust
Connection::open<P: AsRef<Path>>(path: P) -> Result<Connection>
Connection::open_in_memory() -> Result<Connection>
Connection::from_rusqlite(conn: rusqlite::Connection) -> Result<Connection>
Connection::open_with_extension<P: AsRef<Path>, E: AsRef<Path>>(path: P, extension_path: E) -> Result<Connection>
```

| Method | Description |
|--------|-------------|
| `open` | Open or create a database at `path` |
| `open_in_memory` | Open an in-memory database |
| `from_rusqlite` | Wrap an existing `rusqlite::Connection` and load the extension into it |
| `open_with_extension` | Open a database and load the extension from an explicit path. Only available when the `bundled-extension` feature is off |

### Methods

#### `Connection::cypher`

```rust
fn cypher(&self, query: &str) -> Result<CypherResult>
```

Execute a Cypher query with no parameters.

#### `Connection::cypher_with_params`

> **Deprecated since 0.4.0.** Use `cypher_builder()` instead.

```rust
fn cypher_with_params(&self, query: &str, params: &serde_json::Value) -> Result<CypherResult>
```

Execute a Cypher query with parameters. `params` must be a JSON object. Its keys correspond to `$name` placeholders.

#### `Connection::cypher_rows_each`

```rust
fn cypher_rows_each<F>(&self, query: &str, params: Option<&serde_json::Value>, f: F) -> Result<()>
where
    F: FnMut(&Row) -> Result<()>
```

Stream a Cypher query's rows through the `cypher_rows` virtual table. `f`
receives each `Row` as SQLite steps the result, so peak memory is one row. If
`f` returns an error, the scan stops and the method returns that error. A write
query without `RETURN` yields one row of modification counts.

```rust
conn.cypher_rows_each("MATCH (n:Person) RETURN n.name AS name", None, |row| {
    let name: String = row.get("name")?;
    println!("{name}");
    Ok(())
})?;
```

#### `Connection::validate`

```rust
fn validate(&self, query: &str) -> Result<ValidationResult>
```

Validate a Cypher query without executing it. The query goes through the
scanner, the grammar and the same compile-time semantic pass that `cypher()`
runs before transform. This method never reads or writes the graph, so when you
validate a `CREATE`, it creates nothing. It does not detect errors that occur
only during transform or execution (an unknown variable, for example).

The outcome is data, not an `Err`: `ValidationResult { valid, diagnostic }`.
`diagnostic` is a `Diagnostic { code, message, line, column }`. The `code` is one
of these:

* `PARSE_ERROR`: a scanner or grammar error. `line` and `column` are the 1-based
  location of the token that caused the error.
* `VALIDATION_ERROR`: a static semantic violation such as `RETURN NOT 1`. It has
  no location.

```rust
let v = conn.validate("MATCH (n:Person RETURN n.name")?;
if let Some(d) = v.diagnostic {
    println!("{}", d); // PARSE_ERROR at 1:17: Line 1, Col 17: syntax error, unexpected RETURN, expecting ')'
}
```

#### `Connection::capabilities`

```rust
fn capabilities(&self) -> Result<Capabilities>
```

Return what this build of the extension supports. See `cypher_capabilities()` in the [SQL Interface Reference](../sql-interface/).

#### `Connection::cypher_builder`

```rust
fn cypher_builder<'a>(&'a self, query: &'a str) -> CypherQuery<'a>
```

Return a `CypherQuery` builder. Use it to add parameters before execution.

#### `Connection::execute`

```rust
fn execute(&self, sql: &str) -> Result<usize>
```

Execute raw SQL. Returns the number of rows changed.

#### `Connection::sqlite_connection`

```rust
fn sqlite_connection(&self) -> &rusqlite::Connection
```

Borrow the underlying `rusqlite::Connection`.

***

## `CypherQuery`

`Connection::cypher_builder` returns this builder.

```rust
cypher_query
    .param("name", "Alice")
    .param("age", 30)
    .run() -> Result<CypherResult>
```

***

## `CypherResult`

`CypherResult` represents the rows that a Cypher query returns.

### Methods

| Method | Signature | Description |
|--------|-----------|-------------|
| `len` | `fn len(&self) -> usize` | Number of rows |
| `is_empty` | `fn is_empty(&self) -> bool` | True if zero rows |
| `columns` | `fn columns(&self) -> &[String]` | Ordered column names |
| `get` | `fn get(&self, index: usize) -> Option<&Row>` | Row at `index`, or `None` |
| Index | `result[i]` | Returns `&Row` at index `i` |
| Iterate | `for row in &result` | Iterates `&Row` |

***

## `Row`

A single result row.

### `Row::get`

```rust
fn get<T>(&self, column: &str) -> Result<T>
```

Get a column value by name. `T` is one of the types in the table.

**Supported types for `T`**

| Rust type | Cypher type |
|-----------|-------------|
| `String` | String. Null becomes an empty string |
| `i64`, `i32` | Integer |
| `f64` | Float or Integer |
| `bool` | Boolean, or the integers 0 and 1 |
| `Option<T>` | The type `T`, or null |

For all other combinations, `get` returns `Error::TypeError`. For a node, a relationship, a path, a list or a map, use `Row::get_value`, which returns `Option<&Value>`.

**Example**

```rust
let name: String = row.get("n.name")?;
let age: Option<i64> = row.get("n.age")?;
```

***

## `Graph`

`Graph` is a high-level graph API that corresponds to the Python `Graph`.

### Constructors

```rust
Graph::open<P: AsRef<Path>>(path: P) -> Result<Graph>
Graph::open_in_memory() -> Result<Graph>
Graph::from_connection(conn: Connection) -> Graph
```

### Node Operations

```rust
fn upsert_node<I, K, V>(&self, node_id: &str, props: I, label: &str) -> Result<()>
fn get_node(&self, node_id: &str) -> Result<Option<Value>>
fn has_node(&self, node_id: &str) -> Result<bool>
fn delete_node(&self, node_id: &str) -> Result<()>
fn get_all_nodes(&self, label: Option<&str>) -> Result<Vec<Value>>
```

`props` is a collection of `(key, value)` pairs: `I: IntoIterator<Item = (K, V)>`, `K: AsRef<str>`, `V: Into<PropertyValue>`. `Value` is `graphqlite::Value`.

### Edge Operations

```rust
fn upsert_edge<I, K, V>(&self, source_id: &str, target_id: &str, props: I, rel_type: &str) -> Result<()>
fn upsert_edge_with_id<I, K, V>(&self, /* as upsert_edge, plus edge_id: &str */) -> Result<()>
fn get_edge(&self, src: &str, dst: &str, rel_type: Option<&str>) -> Result<Option<Value>>
fn has_edge(&self, src: &str, dst: &str, rel_type: Option<&str>) -> Result<bool>
fn delete_edge(&self, src: &str, dst: &str, rel_type: Option<&str>) -> Result<()>
fn get_all_edges(&self) -> Result<CypherResult>
```

### Query

```rust
fn query(&self, cypher: &str) -> Result<CypherResult>
fn query_params(&self, cypher: &str, params: &[(&str, &serde_json::Value)]) -> Result<CypherResult>
fn query_builder<'a>(&'a self, cypher: &'a str) -> CypherQuery<'a>
fn validate(&self, cypher: &str) -> Result<ValidationResult>   // see Connection::validate
fn stats(&self) -> Result<GraphStats>
fn node_degree(&self, id: &str) -> Result<i64>
fn get_neighbors(&self, id: &str) -> Result<Vec<Value>>
fn get_node_edges(&self, id: &str) -> Result<CypherResult>
fn get_edges_from(&self, id: &str) -> Result<CypherResult>
fn get_edges_to(&self, id: &str) -> Result<CypherResult>
fn get_edges_by_type(&self, id: &str, rel_type: &str) -> Result<CypherResult>
```

### Bulk and Batch Operations

```rust
fn insert_nodes_bulk(&self, nodes) -> Result<HashMap<String, i64>>
fn insert_edges_bulk(&self, edges, id_map: &HashMap<String, i64>) -> Result<usize>
fn insert_graph_bulk(&self, nodes, edges) -> Result<BulkInsertResult>
fn resolve_node_ids(&self, external_ids) -> Result<HashMap<String, i64>>
fn upsert_nodes_batch(&self, nodes) -> Result<()>
fn upsert_edges_batch(&self, edges) -> Result<()>
```

`nodes` gives `(id, props, label)` tuples. `edges` gives `(source, target, props, rel_type)` tuples. For examples, see [Bulk Import](../../how-to/bulk-import/).

### Graph Cache

```rust
fn load_graph(&self) -> Result<CacheStatus>
fn unload_graph(&self) -> Result<CacheStatus>
fn reload_graph(&self) -> Result<CacheStatus>
fn graph_loaded(&self) -> Result<bool>
```

### Graph Algorithms

Each method returns typed result structs. `shortest_path` and `astar` return one struct. All other methods return a `Vec`. See [Graph Algorithms](../algorithms/) for parameter defaults.

| Method | Signature | Returns |
|--------|-----------|---------|
| PageRank | `fn pagerank(&self, damping: f64, iterations: i32) -> Result<Vec<PageRankResult>>` | `PageRankResult` |
| Degree centrality | `fn degree_centrality(&self) -> Result<Vec<DegreeCentralityResult>>` | `DegreeCentralityResult` |
| Betweenness | `fn betweenness_centrality(&self) -> Result<Vec<BetweennessCentralityResult>>` | `BetweennessCentralityResult` |
| Closeness | `fn closeness_centrality(&self) -> Result<Vec<ClosenessCentralityResult>>` | `ClosenessCentralityResult` |
| Eigenvector | `fn eigenvector_centrality(&self, iterations: i32) -> Result<Vec<EigenvectorCentralityResult>>` | `EigenvectorCentralityResult` |
| Community (label prop) | `fn community_detection(&self, iterations: i32) -> Result<Vec<CommunityResult>>` | `CommunityResult` |
| Louvain | `fn louvain(&self, resolution: f64) -> Result<Vec<CommunityResult>>` | `CommunityResult` |
| WCC | `fn wcc(&self) -> Result<Vec<ComponentResult>>` | `ComponentResult` |
| SCC | `fn scc(&self) -> Result<Vec<ComponentResult>>` | `ComponentResult` |
| Shortest path | `fn shortest_path(&self, source: &str, target: &str, weight_property: Option<&str>) -> Result<ShortestPathResult>` | `ShortestPathResult` |
| A\* | `fn astar(&self, source: &str, target: &str, lat_prop: Option<&str>, lon_prop: Option<&str>) -> Result<AStarResult>` | `AStarResult` |
| APSP | `fn apsp(&self) -> Result<Vec<ApspResult>>` | `ApspResult` |
| BFS | `fn bfs(&self, start: &str, max_depth: Option<i32>) -> Result<Vec<TraversalResult>>` | `TraversalResult` |
| DFS | `fn dfs(&self, start: &str, max_depth: Option<i32>) -> Result<Vec<TraversalResult>>` | `TraversalResult` |
| Node similarity | `fn node_similarity(&self, node1_id: Option<&str>, node2_id: Option<&str>, threshold: f64, top_k: i32) -> Result<Vec<NodeSimilarityResult>>` | `NodeSimilarityResult` |
| KNN | `fn knn(&self, node_id: &str, k: i32) -> Result<Vec<KnnResult>>` | `KnnResult` |
| Triangle count | `fn triangle_count(&self) -> Result<Vec<TriangleCountResult>>` | `TriangleCountResult` |

***

## `GraphManager`

`GraphManager` manages named graphs, which are SQLite files in a directory.

### Constructor

```rust
GraphManager::open<P: AsRef<Path>>(base_path: P) -> Result<GraphManager>
graphqlite::graphs<P: AsRef<Path>>(base_path: P) -> Result<GraphManager>
```

### Methods

```rust
fn list(&self) -> Result<Vec<String>>
fn exists(&self, name: &str) -> bool
fn create(&mut self, name: &str) -> Result<&Graph>
fn open_graph(&mut self, name: &str) -> Result<&Graph>
fn open_or_create(&mut self, name: &str) -> Result<&Graph>
fn get_mut(&mut self, name: &str) -> Option<&mut Graph>
fn drop(&mut self, name: &str) -> Result<()>
fn query(&mut self, cypher: &str, graph_names: &[&str]) -> Result<CypherResult>
fn query_sql(&mut self, sql: &str, graph_names: &[&str]) -> Result<Vec<Vec<rusqlite::types::Value>>>
fn len(&self) -> Result<usize>
fn is_empty(&self) -> Result<bool>
```

`graph_names` must list every graph referenced by a `FROM` clause (or by table prefix in `query_sql`). An empty slice returns `Error::InvalidArgument`. The connections close when the `GraphManager` goes out of scope. Graph names must be identifiers (`^[A-Za-z_][A-Za-z0-9_]*$`). Any other name returns `Error::InvalidGraphName`.

***

## Result Types

Unless noted, these are plain structs that derive `Debug`, `Clone`, `serde::Serialize`, `serde::Deserialize`.

### `ValidationResult` / `Diagnostic`

```rust
pub struct ValidationResult {
    pub valid: bool,
    pub diagnostic: Option<Diagnostic>,   // None when valid
}

pub struct Diagnostic {
    pub code: String,          // "PARSE_ERROR" | "VALIDATION_ERROR"
    pub message: String,
    pub line: Option<u32>,     // 1-based, parse errors only
    pub column: Option<u32>,   // 1-based, parse errors only
}
```

`Connection::validate` and `Graph::validate` return `ValidationResult`.
`Diagnostic` implements `Display` (`PARSE_ERROR at 1:17: ...`). These two structs
derive `Debug`, `Clone`, `PartialEq`, `Eq`, and not the serde traits.

### `PageRankResult`

```rust
pub struct PageRankResult {
    pub node_id: String,
    pub user_id: Option<String>,
    pub score: f64,
}
```

### `DegreeCentralityResult`

```rust
pub struct DegreeCentralityResult {
    pub node_id: String,
    pub user_id: Option<String>,
    pub in_degree: i64,
    pub out_degree: i64,
    pub degree: i64,
}
```

### `BetweennessCentralityResult`

```rust
pub struct BetweennessCentralityResult {
    pub node_id: String,
    pub user_id: Option<String>,
    pub score: f64,
}
```

### `ClosenessCentralityResult`

```rust
pub struct ClosenessCentralityResult {
    pub node_id: String,
    pub user_id: Option<String>,
    pub score: f64,
}
```

### `EigenvectorCentralityResult`

```rust
pub struct EigenvectorCentralityResult {
    pub node_id: String,
    pub user_id: Option<String>,
    pub score: f64,
}
```

### `CommunityResult`

```rust
pub struct CommunityResult {
    pub node_id: String,
    pub user_id: Option<String>,
    pub community: i64,
}
```

### `ComponentResult`

```rust
pub struct ComponentResult {
    pub node_id: String,
    pub user_id: Option<String>,
    pub component: i64,
}
```

### `ShortestPathResult`

```rust
pub struct ShortestPathResult {
    pub path: Vec<String>,
    pub distance: Option<f64>,
    pub found: bool,
}
```

### `AStarResult`

```rust
pub struct AStarResult {
    pub path: Vec<String>,
    pub distance: Option<f64>,
    pub found: bool,
    pub nodes_explored: i64,
}
```

### `ApspResult`

```rust
pub struct ApspResult {
    pub source: String,
    pub target: String,
    pub distance: f64,
}
```

### `TraversalResult`

```rust
pub struct TraversalResult {
    pub user_id: String,
    pub depth: i64,
    pub order: i64,
}
```

### `NodeSimilarityResult`

```rust
pub struct NodeSimilarityResult {
    pub node1: String,
    pub node2: String,
    pub similarity: f64,
}
```

### `KnnResult`

```rust
pub struct KnnResult {
    pub neighbor: String,
    pub similarity: f64,
    pub rank: i64,
}
```

### `TriangleCountResult`

```rust
pub struct TriangleCountResult {
    pub node_id: String,
    pub user_id: Option<String>,
    pub triangles: i64,
    pub clustering_coefficient: f64,
}
```

### `GraphStats`

```rust
pub struct GraphStats {
    pub node_count: i64,
    pub edge_count: i64,
}
```

### `CacheStatus`

```rust
pub struct CacheStatus {
    pub status: String,            // "loaded", "already_loaded", "reloaded", "unloaded" or "not_loaded"
    pub node_count: Option<i64>,
    pub edge_count: Option<i64>,
}
```

### `BulkInsertResult`

```rust
pub struct BulkInsertResult {
    pub nodes_inserted: usize,
    pub edges_inserted: usize,
    pub id_map: HashMap<String, i64>,
}
```

***

## `Error` Enum

```rust
pub enum Error {
    Sqlite(rusqlite::Error),
    Json(serde_json::Error),
    Cypher(String),
    ExtensionNotFound(String),
    TypeError { expected: &'static str, actual: String },
    ColumnNotFound(String),
    GraphExists(String),
    GraphNotFound { name: String, available: Vec<String> },
    Io(std::io::Error),
    InvalidIdentifier(String),
    InvalidGraphName(String),
    InvalidArgument(String),
}
```

| Variant | Cause |
|---------|-------|
| `Sqlite` | SQLite or rusqlite error |
| `Json` | JSON serialization/deserialization failure |
| `Cypher` | The extension rejected a query (parse, validation or execution). Raised by `cypher()`, the query builder, `cypher_rows_each()` and `GraphManager::query`. The string is the extension's `error` message |
| `ExtensionNotFound` | The binding could not find the extension library |
| `TypeError` | Type mismatch when reading a column value |
| `ColumnNotFound` | Column name not present in result |
| `GraphExists` | `GraphManager::create` found a graph with that name |
| `GraphNotFound` | `GraphManager` found no graph with that name. `available` lists the graphs that exist |
| `Io` | File system error |
| `InvalidIdentifier` | A label or a property key is not a plain identifier |
| `InvalidGraphName` | A graph name is not a plain identifier |
| `InvalidArgument` | An argument is not usable, for example an empty list of graphs |

`Error` implements `std::error::Error` and `std::fmt::Display`. `Error::is_busy()` returns `true` when a different connection held the write lock. You can then run the query again.

***

## Example

```rust
use graphqlite::{Connection, Graph};

fn main() -> graphqlite::Result<()> {
    let conn = Connection::open_in_memory()?;

    conn.cypher("CREATE (:Person {name: 'Alice', age: 30})")?;
    conn.cypher("CREATE (:Person {name: 'Bob', age: 25})")?;
    conn.cypher("MATCH (a:Person {name:'Alice'}), (b:Person {name:'Bob'}) CREATE (a)-[:KNOWS]->(b)")?;

    let result = conn.cypher("MATCH (n:Person) RETURN n.name, n.age ORDER BY n.age")?;
    for row in &result {
        let name: String = row.get("n.name")?;
        let age: i64 = row.get("n.age")?;
        println!("{} is {}", name, age);
    }

    let graph = Graph::open_in_memory()?;
    graph.upsert_node("alice", [("age", 30)], "Person")?;
    let scores = graph.pagerank(0.85, 20)?;
    for r in &scores {
        println!("{}: {:.4}", r.user_id.as_deref().unwrap_or("?"), r.score);
    }

    Ok(())
}
```
