---
title: Performance Characteristics
---

Three factors set GraphQLite's performance:

- the overhead of the Cypher-to-SQL translation pipeline
- the cost of the EAV schema, whose queries have many joins
- the behaviour of the in-memory CSR cache for graph algorithms

A knowledge of these factors helps you decide how to load data, how to structure queries, and when to use the bulk APIs.

## Benchmark Reference Numbers

These numbers were measured on an Apple M1 Max with a release build, SQLite 3.47.1 and an in-memory database, on 2026-12-29. Other programs ran at the same time, so an idle machine can be faster. The graph is random: uniform edges, 5 per node on average, one label and one integer property. Each query time is the median of 3 to 5 runs on a warm database. PageRank, connected components and Louvain are the median of 3 runs on the small graph and 1 run on the large graph.

| Operation | 100K nodes, 500K edges | 1M nodes, 5M edges |
|---|---|---|
| 1 hop from a node found by property | 0.02 ms | 0.04 ms |
| 1 hop to a node found by property | 0.03 ms | 0.03 ms |
| 2 hops | 0.06 ms | 0.05 ms |
| `[:R*1..3]`, about 100 to 200 walks | 1.3 ms | 0.7 ms |
| `[:R*1..5]`, about 3,000 to 5,000 walks | 37 ms | 23 ms |
| `gql_load_graph()` | 0.31 s | 5.7 s |
| PageRank, 20 iterations, graph loaded | 0.07 s | 0.78 s |
| Connected components, graph loaded | 0.04 s | 0.44 s |
| Louvain, graph loaded | 1.3 s | 24 s |
| Peak memory of the process, database included | 133 MB | 750 MB |

To run the benchmarks yourself:

```bash
angreal build extension --release
GRAPHQLITE_EXTENSION_PATH=build/graphqlite.dylib \
    python tests/performance/python/bench_reference.py --nodes 1000000 --edges 5000000
```

When a property or an earlier clause gives one end of the pattern, the cost of a traversal follows the number of walks it finds, not the size of the graph. A graph with hubs (nodes with thousands of relationships) finds many more walks than this random one.

## Where a Match Starts

SQLite joins the parts of a pattern in the order that GraphQLite writes them, so the start of the pattern matters:

- A pattern starts at its left end. When only the right end has a property to look up, or is bound by an earlier clause, it starts there: `(a:P)-[:R]->(b:P {i: 500})` and `(b:P {i: 500})<-[:R]-(a:P)` take the same time.
- A named path, a named variable-length relationship and an `OPTIONAL MATCH` always start at the left end. Write the selective node first.
- When the selective node is in the middle of a pattern, split the pattern at that node: `MATCH (m:P {i: 500}) MATCH (a)-[:R]->(m) MATCH (m)-[:R]->(b)`. Separate `MATCH` clauses can use the same relationship twice, for example a self-loop on `m`.
- An index answers `=`, `<`, `<=`, `>` and `>=` with a literal, and `=` with a parameter, in conditions joined by `AND`.

## The CSR Graph Cache

Graph algorithms (PageRank, Dijkstra, Betweenness Centrality, Louvain, and so on) cannot run efficiently against the EAV tables. To find a node's neighbours, SQLite needs a B-tree lookup on `edges.source_id`, and iterative algorithms such as PageRank traverse the full graph hundreds of times. At 1M nodes that is hundreds of millions of B-tree lookups.

The CSR (Compressed Sparse Row) representation removes this cost. After `SELECT gql_load_graph()`, GraphQLite:

1. Reads all rows from `nodes` to build the node ID array.
2. Builds a hash table mapping node IDs to CSR array indices.
3. Reads all rows from `edges` twice. The first read counts the out-edges per node (to compute row pointer offsets). The second read fills the column index arrays.
4. Builds a parallel in-edges structure for algorithms that need reverse traversal.

The result is two arrays, `row_ptr` and `col_idx`. `row_ptr[i]` is the offset in `col_idx` where the neighbours of node `i` begin, and `row_ptr[i+1] - row_ptr[i]` is its degree. Neighbour access is O(1): `col_idx[row_ptr[i] .. row_ptr[i+1]]`.

### When to Load

Loading is optional: without a loaded graph, each algorithm call loads the graph for itself and frees it after. If you run more than one algorithm, load the graph once.

A Cypher write on the same connection marks the loaded graph as stale, and the next algorithm call rebuilds it. After a write that does not go through `cypher()` (raw SQL, or another connection), call `gql_reload_graph()`.

For instructions about when and how to call `gql_load_graph()`, `gql_reload_graph()`, and `gql_unload_graph()`, see [Using Graph Algorithms](../../how-to/graph-algorithms/).

### Memory Implications

For a graph with N nodes and E edges, the CSR graph holds:

- Three arrays per edge (outgoing neighbour, incoming neighbour, edge id): 12E bytes
- Two offset arrays, the node ids and two arrays of pointers to the user ids: 28N bytes
- Hash tables from node id and user id to array index
- The user ids themselves, as text

For 1M nodes and 5M edges the edge arrays are 60 MB and the node arrays 28 MB, before the hash tables and the id text.

If memory is limited, call `gql_unload_graph()` after algorithm runs to free the CSR heap allocation. The trade-off is that the next algorithm call must do a full reload from the database tables. On 1M nodes and 5M edges the load took 5.7 s, so unload between algorithm calls only when memory is short.

## Property Key Cache

Every property read or write needs the integer `key_id` for the property name. The property key cache uses djb2 hashing over 1024 slots. The `cypher_schema_manager` holds the cache. There is one schema manager per executor, so there is one cache per connection.

A typical graph with 20–50 distinct property keys has a cache load factor well under 10%. A lookup has one of two results:

- **Cache hit**: GraphQLite hashes the key string, indexes into the slot array, compares the stored string, and returns the `key_id`. It runs no SQL.
- **Cache miss**: The hash lookup fails. GraphQLite issues `SELECT id FROM property_keys WHERE key = ?` (covered by `idx_property_keys_key`) and stores the result in the cache for future lookups.

Cache misses occur only for property keys that this connection has not used yet. After the first query that uses a given key, all subsequent accesses to that key on the same connection are cache hits.

The cache has no eviction policy. It only grows, but it has at most 1024 slots before collisions occur. If a graph has more than a few hundred distinct property key names, hash collisions can start. Collisions do not cause incorrect results, because a miss uses SQL. But they do degrade performance toward one SQL lookup per property access.

## Bulk Insert

The most important performance optimisation for users is to bypass the Cypher pipeline for bulk data loading.

Issuing `SELECT cypher('CREATE (:Person {name: "Alice", age: 30})')` for each node in a large graph is slow because each call:

1. Parses the Cypher string (Bison GLR parse).
2. Transforms the AST to SQL insert statements.
3. Executes three or more SQL statements (insert nodes, insert label, insert properties).
4. Formats the result.

The Python `insert_nodes_bulk()` and `insert_edges_bulk()` methods skip steps 1 and 2 entirely and batch all of step 3 inside a single `BEGIN IMMEDIATE` transaction:

```python
id_map = g.insert_nodes_bulk([
    ("alice", {"name": "Alice", "age": 30}, "Person"),
    ("bob",   {"name": "Bob",   "age": 25}, "Person"),
])
g.insert_edges_bulk([
    ("alice", "bob", {"since": 2020}, "KNOWS"),
], id_map)
```

The transaction spreads the cost of page writes across thousands of rows. With the `id_map` dictionary, no `SELECT node_id FROM node_props_text WHERE value = ?` lookup per edge source and target is necessary.

These numbers were measured with 20,000 nodes of three properties and 20,000 relationships of one property, against one parameterised `CREATE` per call:

| | Bulk | `CREATE` | Ratio |
|---|---|---|---|
| Nodes, in memory | 58,000/s | 12,000/s | 5x |
| Relationships, in memory | 96,000/s | 3,400/s | 28x |
| Nodes, on disk | 54,000/s | 1,100/s | 51x |
| Relationships, on disk | 82,000/s | 900/s | 89x |

On disk, each `CREATE` outside a transaction is its own commit. Put many of them in one transaction to remove most of that cost.

The Rust binding offers the equivalent `Graph::insert_nodes_bulk()` method with the same semantics.

## Index Utilisation

SQLite's query planner makes decisions based on index statistics. For GraphQLite's EAV schema, the most important index patterns are:

**Label filtering** (`MATCH (n:Person)`): Uses `idx_node_labels_label` which is `(label, node_id)`. The query `WHERE label = 'Person'` is a single B-tree range scan that returns all node IDs with that label. Most read queries start here.

**Property equality** (`WHERE n.age = 30`): The generated SQL contains a correlated subquery that filters `node_props_int` with `key_id = ? AND value = 30`. The covering index `idx_node_props_int_key_value` on `(key_id, value, node_id)` can answer this entirely from the index. It returns the `node_id` without a table heap read.

**Edge traversal** (`MATCH (a)-[:KNOWS]->(b)`): Uses `idx_edges_source` on `(source_id, type)` for outgoing traversal. The type filter is part of the index scan. Incoming traversal uses `idx_edges_target` on `(target_id, type)`.

**When indexes are not used**: For range predicates on JSON properties (for example, `WHERE n.metadata.city = 'London'`), SQLite must evaluate `json_extract()` for every row that passes the outer filter. SQLite cannot use a B-tree index to accelerate `json_extract()` comparisons without a generated column or expression index.

## SQLite-Specific Optimisations

**WAL mode.** For disk-backed databases with any level of concurrent access (even one writer, one reader), WAL mode allows readers to continue while a writer is active. This single setting has the largest effect on mixed read/write workloads of Cypher queries.

**Prepared statements.** The `cypher_executor` caches the executor per connection. Within each query execution, the generated SQL is prepared and executed. The prepared statement is finalised after each use, because the generated SQL changes with each Cypher query. Thus repeated identical queries pay the SQL planning cost each time. If you call the same parameterised Cypher query many times (for example, a lookup by ID), use the same query string with different parameter values. Do not construct slightly different Cypher strings. This allows SQLite's prepared statement cache to reuse the plan.

**Page cache.** SQLite's default page cache is 2MB (512 pages × 4KB). For graphs with many nodes, the EAV tables span many pages. A larger cache reduces I/O on repeated queries, but it increases the baseline memory use per connection.

**Synchronous mode.** A lower synchronous setting removes fsync calls and can roughly double write throughput for bulk loads. The trade-off is reduced durability: a crash during a write can leave the database in an inconsistent state. This setting is appropriate for analytics workloads on data that you can lose. Do not use it for production data unless you explicitly accept that risk.

For the specific PRAGMA values to use and when to apply each setting, see the [how-to guides](../../how-to/graph-algorithms/).

## Scaling Characteristics

**Under 10K nodes**: Performance is dominated by connection overhead and query parsing. The EAV join pattern is fast because the tables fit in the SQLite page cache. Simple MATCH+RETURN queries complete in under 1ms.

**10K–100K nodes**: Property lookup correlated subqueries become noticeable. Queries that return many rows with many properties per row can take 5–50ms. The covering indexes keep most lookups out of the table heap, but the number of subquery evaluations is large. Bulk insert becomes worthwhile at this scale.

**100K–1M nodes**: The EAV fan-out is the dominant cost. A full-graph scan (no label filter, no index pushdown) must visit every row in the relevant label and property tables. At this scale, always run graph algorithms through the CSR cache, not through Cypher queries that generate SQL.

**Above 1M nodes**: Memory usage for the CSR cache becomes significant (about 100 MB for 1M nodes, 5M edges). Disk-backed databases benefit strongly from WAL mode and a large page cache. Louvain on 1M nodes and 5M edges takes about 24 s on a single core. For workloads at this scale, consider these options:

- Batch the algorithm results.
- Compute centrality scores in advance and store them as properties.
- Partition the graph into sub-graphs.

## Memory Usage Guidelines

| Component | Approximate size |
|---|---|
| `cypher_executor` struct | ~1KB (plus schema manager) |
| Property key cache (1024 slots) | ~50KB empty, grows with distinct keys |
| CSR graph (N nodes, E edges) | (28N + 12E) bytes, plus hash tables and id text |
| SQL buffer per query | 1–50KB depending on query complexity |
| Result data | Proportional to row count × column count |

For a graph with 100K nodes and 500K edges, the arrays of the CSR cache use approximately 9 MB. The property key cache for a graph with 100 distinct property names uses approximately 100KB. The executor and schema manager overhead is negligible.
