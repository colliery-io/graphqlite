---
title: Graph Algorithms Reference
slug: 1.1.0/reference/algorithms
---

GraphQLite provides 18 built-in graph algorithms. You can call them through Cypher functions, the Python `Graph` API, and the Rust `Graph` API.

> To choose an algorithm for your use case, see [Using Graph Algorithms](../../how-to/graph-algorithms/).

In Cypher, you can call an algorithm in two forms. The comment under each signature shows the keys of the result objects. `node_id` is the internal ID of the node. `user_id` is the `id` property of the node, and it is null for a node that has no `id` property. In Cypher, `node_id` is an integer. Python and Rust return it as a string.

**`CALL` form.** The query gives one row for each result object. `YIELD` selects the keys, and `AS` can rename them. `YIELD ... WHERE` filters the rows. Other clauses can follow:

```cypher
CALL pageRank() YIELD user_id, score
RETURN user_id, score ORDER BY score DESC LIMIT 10
```

```cypher
CALL pageRank() YIELD node_id, score
MATCH (n) WHERE id(n) = node_id
SET n.rank = score
```

Without `YIELD`, the query gives every key. A key that the algorithm does not give is an error. `dijkstra` and `astar` give one row. A `CALL` of a name that is not an algorithm gives `ProcedureError: ProcedureNotFound`. The `CALL` must be the first clause of the query.

**Function form.** Use the algorithm as a function in a `RETURN` clause with no other clause. The query gives one row. The value is a JSON array of result objects, or one JSON object for `dijkstra` and `astar`. The column is `column_0`, or the alias of `RETURN pageRank() AS pr`. To get one row for each result in SQL, use `json_each`:

```sql
SELECT json_extract(value, '$.user_id') AS user_id,
       json_extract(value, '$.score') AS score
FROM json_each(cypher('RETURN pageRank(0.85, 20)'), '$[0].column_0');
```

***

## PageRank

**Cypher**

```cypher
RETURN pageRank([damping, iterations])
// [{node_id, user_id, score}, ...]
```

**Python**

```python
graph.pagerank(damping=0.85, iterations=20)
```

**Rust**

```rust
graph.pagerank(damping: f64, iterations: i32) -> Result<Vec<PageRankResult>>
```

**Parameters**

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `damping` | Float | `0.85` | Damping factor |
| `iterations` | Integer | `20` | Number of power iterations |

**Return shape**

Python: `list[dict]` with keys `node_id`, `user_id`, `score`

Rust: `Vec<PageRankResult>` — fields: `node_id: String`, `user_id: Option<String>`, `score: f64`

**Complexity**: O(iterations × (V + E))

**Example**

```python
results = graph.pagerank(damping=0.85, iterations=30)
for r in sorted(results, key=lambda x: x['score'], reverse=True)[:5]:
    print(r['user_id'], r['score'])
```

***

## Degree Centrality

**Cypher**

```cypher
RETURN degreeCentrality()
// [{node_id, user_id, in_degree, out_degree, degree}, ...]
```

**Python**

```python
graph.degree_centrality()
```

**Rust**

```rust
graph.degree_centrality() -> Result<Vec<DegreeCentralityResult>>
```

**Parameters**: none

**Return shape**

Python: `list[dict]` with keys `node_id`, `user_id`, `in_degree`, `out_degree`, `degree`

Rust: `Vec<DegreeCentralityResult>` — fields: `node_id: String`, `user_id: Option<String>`, `in_degree: i64`, `out_degree: i64`, `degree: i64`

**Complexity**: O(V + E)

**Example**

```python
for r in graph.degree_centrality():
    print(r['user_id'], 'in:', r['in_degree'], 'out:', r['out_degree'])
```

***

## Betweenness Centrality

**Cypher**

```cypher
RETURN betweennessCentrality()
// [{node_id, user_id, score}, ...]
```

**Python**

```python
graph.betweenness_centrality()
```

**Rust**

```rust
graph.betweenness_centrality() -> Result<Vec<BetweennessCentralityResult>>
```

**Parameters**: none

**Return shape**

Python: `list[dict]` with keys `node_id`, `user_id`, `score`

Rust: `Vec<BetweennessCentralityResult>` — fields: `node_id: String`, `user_id: Option<String>`, `score: f64`

**Complexity**: O(V × E)

**Example**

```python
results = graph.betweenness_centrality()
```

***

## Closeness Centrality

**Cypher**

```cypher
RETURN closenessCentrality()
// [{node_id, user_id, score}, ...]
```

**Python**

```python
graph.closeness_centrality()
```

**Rust**

```rust
graph.closeness_centrality() -> Result<Vec<ClosenessCentralityResult>>
```

**Parameters**: none

**Return shape**

Python: `list[dict]` with keys `node_id`, `user_id`, `score`

Rust: `Vec<ClosenessCentralityResult>` — fields: `node_id: String`, `user_id: Option<String>`, `score: f64`

**Complexity**: O(V × (V + E))

**Example**

```python
results = graph.closeness_centrality()
```

***

## Eigenvector Centrality

**Cypher**

```cypher
RETURN eigenvectorCentrality([iterations])
// [{node_id, user_id, score}, ...]
```

**Python**

```python
graph.eigenvector_centrality(iterations=100)
```

**Rust**

```rust
graph.eigenvector_centrality(iterations: i32) -> Result<Vec<EigenvectorCentralityResult>>
```

**Parameters**

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `iterations` | Integer | `100` | Power iteration count |

**Return shape**

Python: `list[dict]` with keys `node_id`, `user_id`, `score`

Rust: `Vec<EigenvectorCentralityResult>` — fields: `node_id: String`, `user_id: Option<String>`, `score: f64`

**Complexity**: O(iterations × E)

***

## Louvain Community Detection

**Cypher**

```cypher
RETURN louvain([resolution])
// [{node_id, user_id, community}, ...]
```

**Python**

```python
graph.louvain(resolution=1.0)
```

**Rust**

```rust
graph.louvain(resolution: f64) -> Result<Vec<CommunityResult>>
```

**Parameters**

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `resolution` | Float | `1.0` | Resolution parameter controlling community granularity |

**Return shape**

Python: `list[dict]` with keys `node_id`, `user_id`, `community`

Rust: `Vec<CommunityResult>` — fields: `node_id: String`, `user_id: Option<String>`, `community: i64`

**Example**

```python
communities = graph.louvain(resolution=0.5)
```

***

## Leiden Community Detection

**Python only**

```python
graph.leiden_communities(resolution=1.0, random_seed=None)
```

**Parameters**

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `resolution` | Float | `1.0` | Resolution parameter |
| `random_seed` | Integer | None | `None` | Seed for reproducibility |

**Return shape**: `list[dict]` with keys `node_id` (the `id` property of the node) and `community`. Nodes with no edges are not in the result.

***

## Label Propagation

**Cypher**

```cypher
RETURN labelPropagation([iterations])
// [{node_id, user_id, community}, ...]
```

**Python**

```python
graph.community_detection(iterations=10)
```

**Rust**

```rust
graph.community_detection(iterations: i32) -> Result<Vec<CommunityResult>>
```

**Parameters**

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `iterations` | Integer | `10` | Maximum iterations |

**Return shape**

Python: `list[dict]` with keys `node_id`, `user_id`, `community`

Rust: `Vec<CommunityResult>` — fields: `node_id: String`, `user_id: Option<String>`, `community: i64`

***

## Weakly Connected Components

**Cypher**

```cypher
RETURN weaklyConnectedComponents()
// [{node_id, user_id, component}, ...]
```

**Python**

```python
graph.weakly_connected_components()
```

**Rust**

```rust
graph.wcc() -> Result<Vec<ComponentResult>>
```

**Parameters**: none

**Return shape**

Python: `list[dict]` with keys `node_id`, `user_id`, `component`

Rust: `Vec<ComponentResult>` — fields: `node_id: String`, `user_id: Option<String>`, `component: i64`

**Complexity**: O(V + E)

***

## Strongly Connected Components

**Cypher**

```cypher
RETURN stronglyConnectedComponents()
// [{node_id, user_id, component}, ...]
```

**Python**

```python
graph.strongly_connected_components()
```

**Rust**

```rust
graph.scc() -> Result<Vec<ComponentResult>>
```

**Parameters**: none

**Return shape**

Python: `list[dict]` with keys `node_id`, `user_id`, `component`

Rust: `Vec<ComponentResult>` — fields: `node_id: String`, `user_id: Option<String>`, `component: i64`

**Complexity**: O(V + E) (Tarjan or Kosaraju)

***

## Shortest Path

**Cypher (path function)**

```cypher
MATCH p = shortestPath((a)-[*]->(b))
RETURN p
```

**Cypher (Dijkstra)**

```cypher
RETURN dijkstra(source, target[, weight_property])
// {path, distance, found}
```

**Python**

```python
graph.shortest_path(source, target, weight_property=None)
```

**Rust**

```rust
graph.shortest_path(source: &str, target: &str, weight_property: Option<&str>) -> Result<ShortestPathResult>
```

**Parameters**

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `source` | String | required | `id` property of the source node |
| `target` | String | required | `id` property of the target node |
| `weight_property` | String | None | `None` | Edge property to use as weight (if `None`, each edge has a weight of 1) |

**Return shape**

Python: `dict` with keys `path` (list of `id` properties), `distance` (number, or `None` if there is no path), `found` (bool)

Rust: `ShortestPathResult` — fields: `path: Vec<String>`, `distance: Option<f64>`, `found: bool`

**Example**

```python
result = graph.shortest_path('alice', 'bob', weight_property='cost')
if result['found']:
    print(result['path'], result['distance'])
```

***

## A\* (A-Star)

**Cypher**

```cypher
RETURN astar(source, target[, lat_prop, lon_prop])
// {path, distance, found, nodes_explored}
```

**Python**

```python
graph.astar(source, target, lat_prop=None, lon_prop=None)
```

**Rust**

```rust
graph.astar(source: &str, target: &str, lat_prop: Option<&str>, lon_prop: Option<&str>) -> Result<AStarResult>
```

**Parameters**

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `source` | String | required | `id` property of the source node |
| `target` | String | required | `id` property of the target node |
| `lat_prop` | String | None | `None` | Node property for latitude |
| `lon_prop` | String | None | `None` | Node property for longitude |

**Return shape**

Python: `dict` with keys `path`, `distance`, `found`, `nodes_explored`

Rust: `AStarResult` — fields: `path: Vec<String>`, `distance: Option<f64>`, `found: bool`, `nodes_explored: i64`

***

## All-Pairs Shortest Path

**Cypher**

```cypher
RETURN apsp()
// [{source, target, distance}, ...]
```

**Python**

```python
graph.all_pairs_shortest_path()
```

**Rust**

```rust
graph.apsp() -> Result<Vec<ApspResult>>
```

**Parameters**: none

**Return shape**

Python: `list[dict]` with keys `source`, `target`, `distance`

Rust: `Vec<ApspResult>` — fields: `source: String`, `target: String`, `distance: f64`

**Complexity**: O(V³) time and O(V²) space (Floyd-Warshall)

***

## BFS (Breadth-First Search)

**Cypher**

```cypher
RETURN bfs(start[, max_depth])
// [{node_id, user_id, depth, order}, ...]
```

**Python**

```python
graph.bfs(start, max_depth=-1)
```

**Rust**

```rust
graph.bfs(start: &str, max_depth: Option<i32>) -> Result<Vec<TraversalResult>>
```

**Parameters**

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `start` | String | required | `id` property of the start node |
| `max_depth` | Integer | `-1` | Maximum depth (`-1` means unlimited, `None` in Rust) |

**Return shape**

Python: `list[dict]` with keys `user_id`, `depth`, `order`

Rust: `Vec<TraversalResult>` — fields: `user_id: String`, `depth: i64`, `order: i64`

***

## DFS (Depth-First Search)

**Cypher**

```cypher
RETURN dfs(start[, max_depth])
// [{node_id, user_id, depth, order}, ...]
```

**Python**

```python
graph.dfs(start, max_depth=-1)
```

**Rust**

```rust
graph.dfs(start: &str, max_depth: Option<i32>) -> Result<Vec<TraversalResult>>
```

**Parameters**

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `start` | String | required | `id` property of the start node |
| `max_depth` | Integer | `-1` | Maximum depth (`-1` means unlimited, `None` in Rust) |

**Return shape**: the same as BFS, `list[dict]` / `Vec<TraversalResult>` with `user_id`, `depth`, `order`

***

## Node Similarity

**Cypher**

```cypher
RETURN nodeSimilarity()                   // all pairs
RETURN nodeSimilarity(threshold[, top_k]) // pairs at or above threshold
RETURN nodeSimilarity(node1, node2)       // one pair
// [{node1, node2, similarity}, ...]
```

**Python**

```python
graph.node_similarity(node1_id=None, node2_id=None, threshold=0.0, top_k=0)
```

**Rust**

```rust
graph.node_similarity(node1_id: Option<&str>, node2_id: Option<&str>, threshold: f64, top_k: i32) -> Result<Vec<NodeSimilarityResult>>
```

**Parameters**

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `node1_id` | String | None | `None` | `id` property of the first node. Give the two IDs to get one pair |
| `node2_id` | String | None | `None` | `id` property of the second node |
| `threshold` | Float | `0.0` | Minimum similarity to include |
| `top_k` | Integer | `0` | Return at most `top_k` results (`0` means all) |

**Algorithm**: Jaccard similarity based on shared neighbors.

**Limits**: With `threshold > 0`, only pairs that share at least one neighbor
can qualify. The algorithm finds candidates through shared neighbors, and it
accepts graphs up to 50,000 nodes. With `threshold = 0`, every pair (including
similarity `0.0`) is part of the result, which is O(N²) by definition. Therefore
all-pairs mode has a limit of 5,000 nodes. For larger graphs, use a threshold,
`top_k`, or the specific-pair form.

**Return shape**

Python: `list[dict]` with keys `node1`, `node2`, `similarity`

Rust: `Vec<NodeSimilarityResult>` — fields: `node1: String`, `node2: String`, `similarity: f64`

***

## KNN (k-Nearest Neighbors)

**Cypher**

```cypher
RETURN knn(node, k)
// [{neighbor, similarity, rank}, ...]
```

**Python**

```python
graph.knn(node_id, k=10)
```

**Rust**

```rust
graph.knn(node_id: &str, k: i32) -> Result<Vec<KnnResult>>
```

**Parameters**

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `node_id` | String | required | `id` property of the source node |
| `k` | Integer | `10` | Number of neighbors to return |

**Return shape**

Python: `list[dict]` with keys `neighbor`, `similarity`, `rank`

Rust: `Vec<KnnResult>` — fields: `neighbor: String`, `similarity: f64`, `rank: i64`

***

## Triangle Count

**Cypher**

```cypher
RETURN triangleCount()
// [{node_id, user_id, triangles, clustering_coefficient}, ...]
```

**Python**

```python
graph.triangle_count()
```

**Rust**

```rust
graph.triangle_count() -> Result<Vec<TriangleCountResult>>
```

**Parameters**: none

**Return shape**

Python: `list[dict]` with keys `node_id`, `user_id`, `triangles`, `clustering_coefficient`

Rust: `Vec<TriangleCountResult>` — fields: `node_id: String`, `user_id: Option<String>`, `triangles: i64`, `clustering_coefficient: f64`

**Complexity**: O(V × degree²)

**Example**

```python
for r in graph.triangle_count():
    print(r['user_id'], r['triangles'], r['clustering_coefficient'])
```
