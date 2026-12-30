---
title: Using Graph Algorithms
slug: 1.1.0/how-to/graph-algorithms
---

GraphQLite includes 18 built-in graph algorithms for centrality, community detection, path finding, connectivity, traversal, and similarity. All algorithms run inside the SQLite process. No external graph engine is required.

## Setup

All examples in this guide use the same sample graph:

```python
from graphqlite import Graph

g = Graph(":memory:")

# Nodes
for name, role in [
    ("alice", "engineer"), ("bob", "manager"), ("carol", "engineer"),
    ("dave", "analyst"), ("eve", "engineer"), ("frank", "manager"),
]:
    g.upsert_node(name, {"name": name.capitalize(), "role": role}, "Person")

# Edges
for src, dst, weight in [
    ("alice", "bob", 1), ("alice", "carol", 2), ("bob", "dave", 1),
    ("carol", "dave", 3), ("dave", "eve", 1), ("eve", "frank", 2),
    ("frank", "alice", 4), ("bob", "eve", 1),
]:
    g.upsert_edge(src, dst, {"weight": weight}, "KNOWS")
```

Most algorithms return two IDs for each node:

* `user_id` — the `id` property of the node, for example `"alice"`. It is null if the node has no `id` property.
* `node_id` — the internal ID that GraphQLite gives to the node. SQL returns an integer. Python and Rust return it as a string, for example `"1"`.

## Graph Cache Management

Before you run more than one algorithm on a large graph, load the graph into the in-memory cache. The algorithms then do not read the graph structure from the database at each call. The cache is optional.

### Python

```python
# Load into cache
g.load_graph()

# Check whether the cache is populated
print(g.graph_loaded())  # True

# Run algorithms — all use the cached graph
pr = g.pagerank()
cc = g.community_detection()

# Reload the cache after changes that do not go through Cypher, such as a bulk insert
g.insert_nodes_bulk([("grace", {"name": "Grace"}, "Person")])
g.reload_graph()

# Free memory when done
g.unload_graph()
print(g.graph_loaded())  # False
```

### SQL

```sql
-- Load cache
SELECT gql_load_graph();

-- Check status
SELECT gql_graph_loaded();  -- {"loaded":true,"nodes":7,"edges":8}

-- Reload after changes that do not go through cypher() on this connection
SELECT gql_reload_graph();

-- Unload
SELECT gql_unload_graph();
```

> After a Cypher write on the same connection, the next algorithm call loads the graph again by itself. For all other writes, call `reload_graph()`.

***

## Centrality Algorithms

Centrality algorithms measure the relative importance of nodes in the graph.

### PageRank

PageRank gives each node a score based on the number and quality of its incoming edges. Nodes linked from nodes with high scores receive higher scores.

**When to use:** To rank nodes by overall influence or authority (web pages, citations, recommendation networks).

**Python:**

```python
results = g.pagerank(damping=0.85, iterations=20)
# [{"node_id": "5", "user_id": "eve", "score": 0.2068...}, ...]

top5 = sorted(results, key=lambda r: r["score"], reverse=True)[:5]
for r in top5:
    print(f"{r['user_id']}: {r['score']:.4f}")
```

**Rust:**

```rust
let results = g.pagerank(0.85, 20)?;
for r in &results {
    println!("{}: {:.4}", r.user_id.as_deref().unwrap_or("?"), r.score);
}
```

**SQL:**

```sql
SELECT
    json_extract(value, '$.user_id') AS node,
    json_extract(value, '$.score')   AS score
FROM json_each(cypher('RETURN pageRank(0.85, 20)'), '$[0].column_0')
ORDER BY score DESC
LIMIT 5;
```

**Parameters:** `damping` (default 0.85), `iterations` (default 20).

***

### Degree Centrality

Degree centrality counts the in-degree, out-degree, and total degree of every node.

**When to use:** To identify hubs and leaf nodes quickly, or as a baseline for other analyses.

**Python:**

```python
results = g.degree_centrality()
# [{"node_id": "1", "user_id": "alice", "in_degree": 1, "out_degree": 2, "degree": 3}, ...]

# Find the highest out-degree node
hub = max(results, key=lambda r: r["out_degree"])
print(f"Top hub: {hub['user_id']} with {hub['out_degree']} outgoing edges")
```

**Rust:**

```rust
let results = g.degree_centrality()?;
for r in &results {
    println!("{}: in={}, out={}, total={}", r.user_id.as_deref().unwrap_or("?"), r.in_degree, r.out_degree, r.degree);
}
```

**SQL:**

```sql
SELECT
    json_extract(value, '$.user_id')    AS node,
    json_extract(value, '$.out_degree') AS out_degree
FROM json_each(cypher('RETURN degreeCentrality()'), '$[0].column_0')
ORDER BY out_degree DESC;
```

***

### Betweenness Centrality

Betweenness centrality measures how often a node appears on the shortest paths between other node pairs.

**When to use:** To identify bottlenecks, bridges, or brokers in a network (infrastructure nodes, information brokers).

**Python:**

```python
results = g.betweenness_centrality()
# [{"node_id": "1", "user_id": "alice", "score": 11.0}, ...]

for r in sorted(results, key=lambda r: r["score"], reverse=True):
    print(f"{r['user_id']}: {r['score']:.4f}")
```

**Rust:**

```rust
let results = g.betweenness_centrality()?;
for r in &results {
    println!("{}: {:.4}", r.user_id.as_deref().unwrap_or("?"), r.score);
}
```

**SQL:**

```sql
SELECT
    json_extract(value, '$.user_id') AS node,
    json_extract(value, '$.score')   AS score
FROM json_each(cypher('RETURN betweennessCentrality()'), '$[0].column_0')
ORDER BY score DESC;
```

> Betweenness is O(n \* m) and can be slow on graphs with hundreds of thousands of edges.

***

### Closeness Centrality

Closeness centrality measures how quickly a node can reach all other nodes (inverse of average shortest path length).

**When to use:** To find the nodes that can spread information fastest, or the nodes most central to communication.

**Python:**

```python
results = g.closeness_centrality()
# [{"node_id": "1", "user_id": "alice", "score": 0.666667}, ...]
```

**Rust:**

```rust
let results = g.closeness_centrality()?;
```

**SQL:**

```sql
SELECT
    json_extract(value, '$.user_id') AS node,
    json_extract(value, '$.score')   AS score
FROM json_each(cypher('RETURN closenessCentrality()'), '$[0].column_0')
ORDER BY score DESC;
```

***

### Eigenvector Centrality

Eigenvector centrality assigns scores iteratively. A node is important if it is connected to other important nodes.

**When to use:** To score influence in social networks, or to find pages linked from authoritative sources.

**Python:**

```python
results = g.eigenvector_centrality(iterations=100)
# [{"node_id": "5", "user_id": "eve", "score": 0.5683...}, ...]
```

**Rust:**

```rust
let results = g.eigenvector_centrality(100)?;
```

**SQL:**

```sql
SELECT
    json_extract(value, '$.user_id') AS node,
    json_extract(value, '$.score')   AS score
FROM json_each(cypher('RETURN eigenvectorCentrality(100)'), '$[0].column_0')
ORDER BY score DESC;
```

**Parameters:** `iterations` (default 100). The algorithm stops when the scores converge or when it reaches this number of iterations.

***

## Community Detection

Community detection partitions nodes into clusters based on edge density.

### Label Propagation (community_detection)

In each iteration, each node takes the label that is most common among its neighbors. This algorithm is fast and approximate.

**When to use:** To find communities quickly on large graphs, when exact modularity optimization is not required.

**Python:**

```python
results = g.community_detection(iterations=10)
# [{"node_id": "1", "user_id": "alice", "community": 0}, ...]

# Group nodes by community
from collections import defaultdict
communities = defaultdict(list)
for r in results:
    communities[r["community"]].append(r["user_id"])

for cid, members in communities.items():
    print(f"Community {cid}: {members}")
```

**Rust:**

```rust
let results = g.community_detection(10)?;
for r in &results {
    println!("{} -> community {}", r.user_id.as_deref().unwrap_or("?"), r.community);
}
```

**SQL:**

```sql
SELECT
    json_extract(value, '$.user_id')   AS node,
    json_extract(value, '$.community') AS community
FROM json_each(cypher('RETURN labelPropagation(10)'), '$[0].column_0')
ORDER BY community;
```

***

### Louvain

Louvain is a hierarchical community detection algorithm that optimizes modularity. It produces higher-quality communities than label propagation, but it needs more computation.

**When to use:** When community quality is more important than speed, on medium-sized graphs (under ~100 000 nodes).

**Python:**

```python
results = g.louvain(resolution=1.0)
# [{"node_id": "1", "user_id": "alice", "community": 0}, ...]

# Higher resolution = more, smaller communities
fine_grained = g.louvain(resolution=2.0)
```

**Rust:**

```rust
let results = g.louvain(1.0)?;
```

**SQL:**

```sql
SELECT
    json_extract(value, '$.user_id')   AS node,
    json_extract(value, '$.community') AS community
FROM json_each(cypher('RETURN louvain(1.0)'), '$[0].column_0')
ORDER BY community;
```

**Parameters:** `resolution` (default 1.0). Increase it to find more communities. Decrease it to merge communities.

***

### Leiden Communities

Leiden is an improved variant of Louvain. It guarantees well-connected communities and avoids the resolution limit problem.

**When to use:** When Louvain produces communities that seem internally disconnected, or when you need community detection of publication quality.

**Requires:** `pip install graspologic` (or `pip install graphqlite[leiden]`).

**Python:**

```python
# Install: pip install graphqlite[leiden]
results = g.leiden_communities(resolution=1.0, random_seed=42)
# [{"node_id": "alice", "community": 0}, ...]
```

Leiden is available only in the Python `Graph` API. The Cypher `RETURN` interface and the Rust crate do not have it.

***

## Path Finding

### Shortest Path (Dijkstra)

Dijkstra finds the minimum-weight path between two nodes.

**When to use:** For navigation, network routing, or social distance ("degrees of separation").

**Python:**

```python
result = g.shortest_path("alice", "frank")
# {"path": ["alice", "bob", "eve", "frank"], "distance": 3, "found": True}

if result["found"]:
    print(f"Distance: {result['distance']}")
    print(f"Path: {' -> '.join(result['path'])}")
else:
    print("No path found")

# With weighted edges
result = g.shortest_path("alice", "frank", weight_property="weight")
```

**Rust:**

```rust
let result = g.shortest_path("alice", "frank", None)?;  // None = unweighted
if result.found {
    println!("Distance: {:?}", result.distance);
    println!("Path: {:?}", result.path);
}

// Weighted
let result = g.shortest_path("alice", "frank", Some("weight"))?;
```

**SQL:**

```sql
SELECT cypher('RETURN dijkstra(''alice'', ''frank'')');

-- Weighted
SELECT cypher('RETURN dijkstra(''alice'', ''frank'', ''weight'')');
```

***

### A\* Search

A\* finds the shortest path with a heuristic that guides the search. When node latitude/longitude properties are available, it uses haversine distance as the heuristic. This can greatly reduce the number of nodes explored.

**When to use:** For geographic routing, maps, and spatial graphs where coordinates are available.

**Python:**

```python
# With geographic coordinates (for a graph that has cities)
result = g.astar("city_a", "city_b", lat_prop="latitude", lon_prop="longitude")
print(f"Explored {result['nodes_explored']} nodes")

# Without coordinates, A* works as Dijkstra does
result = g.astar("alice", "frank")
# {"path": ["alice", "bob", "eve", "frank"], "distance": 3.0, "found": True, "nodes_explored": 6}
```

**Rust:**

```rust
let result = g.astar("city_a", "city_b", Some("latitude"), Some("longitude"))?;
println!("Explored {} nodes", result.nodes_explored);
```

**SQL:**

```sql
SELECT cypher('RETURN astar(''city_a'', ''city_b'', ''latitude'', ''longitude'')');
```

***

### All-Pairs Shortest Path

This algorithm uses Floyd-Warshall to compute the shortest distances between every pair of nodes.

**When to use:** To build distance matrices, to compute the graph diameter, or for small dense graphs.

**Python:**

```python
results = g.all_pairs_shortest_path()
# [{"source": "alice", "target": "bob", "distance": 1.0}, ...]

# Build a distance matrix
import numpy as np
nodes = list({r["source"] for r in results})
n = len(nodes)
idx = {name: i for i, name in enumerate(nodes)}
D = np.full((n, n), float("inf"))
for r in results:
    D[idx[r["source"]], idx[r["target"]]] = r["distance"]

print(f"Graph diameter: {D[D < float('inf')].max()}")
```

**Rust:**

```rust
let results = g.apsp()?;
for r in &results {
    println!("{} -> {}: {}", r.source, r.target, r.distance);
}
```

**SQL:**

```sql
SELECT
    json_extract(value, '$.source')   AS src,
    json_extract(value, '$.target')   AS tgt,
    json_extract(value, '$.distance') AS dist
FROM json_each(cypher('RETURN apsp()'), '$[0].column_0')
ORDER BY dist;
```

> All-pairs shortest path is O(n²) in space and O(n³) in time. Do not use it on graphs with more than a few thousand nodes.

***

## Connected Components

### Weakly Connected Components

This algorithm groups nodes that are reachable from each other when edge direction is ignored.

**When to use:** To find isolated subgraphs, to check overall graph connectivity, or to check data quality.

**Python:**

```python
results = g.weakly_connected_components()
# [{"node_id": "1", "user_id": "alice", "component": 0}, ...]

# Count components
components = {r["component"] for r in results}
print(f"Graph has {len(components)} weakly connected component(s)")

# Find isolated nodes (singletons)
from collections import Counter
counts = Counter(r["component"] for r in results)
singletons = [cid for cid, cnt in counts.items() if cnt == 1]
print(f"{len(singletons)} isolated node(s)")
```

**Rust:**

```rust
let results = g.wcc()?;
```

**SQL:**

```sql
SELECT
    json_extract(value, '$.component') AS component,
    COUNT(*) AS size
FROM json_each(cypher('RETURN wcc()'), '$[0].column_0')
GROUP BY component
ORDER BY size DESC;
```

***

### Strongly Connected Components

This algorithm groups nodes where every node can reach every other node along the edge direction.

**When to use:** To detect cycles, to find strongly coupled subsystems, or to analyze directed networks.

**Python:**

```python
results = g.strongly_connected_components()
# [{"node_id": "1", "user_id": "alice", "component": 0}, ...]

from collections import Counter
counts = Counter(r["component"] for r in results)
largest = max(counts, key=counts.get)
print(f"Largest SCC has {counts[largest]} nodes")
```

**Rust:**

```rust
let results = g.scc()?;
```

**SQL:**

```sql
SELECT
    json_extract(value, '$.component') AS component,
    COUNT(*) AS size
FROM json_each(cypher('RETURN scc()'), '$[0].column_0')
GROUP BY component
ORDER BY size DESC;
```

***

## Traversal

### Breadth-First Search (BFS)

BFS explores nodes level by level from a start node.

**When to use:** To find all nodes within N hops, to find shortest-hop paths, or to analyze social networks.

**Python:**

```python
results = g.bfs("alice", max_depth=2)
# [{"user_id": "alice", "depth": 0, "order": 0},
#  {"user_id": "bob",   "depth": 1, "order": 1},
#  {"user_id": "carol", "depth": 1, "order": 2}, ...]

# Print reachable nodes within 2 hops
for r in results:
    print(f"  {'  ' * r['depth']}{r['user_id']} (depth {r['depth']})")
```

**Rust:**

```rust
let results = g.bfs("alice", Some(2))?;
for r in &results {
    println!("depth {}: {}", r.depth, r.user_id);
}
```

**SQL:**

```sql
SELECT
    json_extract(value, '$.user_id') AS node,
    json_extract(value, '$.depth')   AS depth
FROM json_each(cypher('RETURN bfs(''alice'', 2)'), '$[0].column_0')
ORDER BY depth, json_extract(value, '$.order');
```

***

### Depth-First Search (DFS)

DFS explores each branch as deep as possible before it goes back.

**When to use:** To detect cycles, to explore topological ordering, or for tree-like structures.

**Python:**

```python
results = g.dfs("alice", max_depth=3)
# [{"user_id": "alice", "depth": 0, "order": 0}, ...]

for r in sorted(results, key=lambda r: r["order"]):
    indent = "  " * r["depth"]
    print(f"{indent}{r['user_id']}")
```

**Rust:**

```rust
let results = g.dfs("alice", None)?;  // None = unlimited depth
for r in &results {
    println!("order {}: {} (depth {})", r.order, r.user_id, r.depth);
}
```

**SQL:**

```sql
SELECT
    json_extract(value, '$.user_id') AS node,
    json_extract(value, '$.depth')   AS depth,
    json_extract(value, '$.order')   AS visit_order
FROM json_each(cypher('RETURN dfs(''alice'', 5)'), '$[0].column_0')
ORDER BY visit_order;
```

***

## Similarity

### Node Similarity (Jaccard)

This algorithm computes the Jaccard similarity between the neighborhoods of nodes: `|intersection| / |union|`.

**When to use:** For collaborative filtering, to find structurally similar entities, or for de-duplication.

**Python:**

```python
# All pairs above a threshold
results = g.node_similarity(threshold=0.3)
# [{"node1": "bob", "node2": "carol", "similarity": 0.5}, ...]

# Between two specific nodes
result = g.node_similarity(node1_id="alice", node2_id="bob")

# Top-10 most similar pairs
results = g.node_similarity(top_k=10)

for r in sorted(results, key=lambda r: r["similarity"], reverse=True):
    print(f"{r['node1']} <-> {r['node2']}: {r['similarity']:.3f}")
```

**Rust:**

```rust
// threshold=0.3, top_k=0 (all pairs)
let results = g.node_similarity(None, None, 0.3, 0)?;
for r in &results {
    println!("{} <-> {}: {:.3}", r.node1, r.node2, r.similarity);
}
```

**SQL:**

```sql
SELECT
    json_extract(value, '$.node1')      AS n1,
    json_extract(value, '$.node2')      AS n2,
    json_extract(value, '$.similarity') AS sim
FROM json_each(cypher('RETURN nodeSimilarity()'), '$[0].column_0')
WHERE json_extract(value, '$.similarity') > 0.3
ORDER BY sim DESC;
```

***

### K-Nearest Neighbors (KNN)

KNN finds the k nodes most similar to a given node, based on Jaccard neighborhood similarity.

**When to use:** For recommendation systems ("users like you also connected to...") and suggestion features.

**Python:**

```python
results = g.knn("bob", k=3)
# [{"neighbor": "carol", "similarity": 0.5, "rank": 1},
#  {"neighbor": "dave", "similarity": 0.5, "rank": 2}]

print("Nodes most similar to Bob:")
for r in results:
    print(f"  #{r['rank']}: {r['neighbor']} (similarity {r['similarity']:.3f})")
```

**Rust:**

```rust
let results = g.knn("bob", 3)?;
for r in &results {
    println!("#{}: {} ({:.3})", r.rank, r.neighbor, r.similarity);
}
```

**SQL:**

```sql
SELECT
    json_extract(value, '$.neighbor')   AS neighbor,
    json_extract(value, '$.similarity') AS similarity,
    json_extract(value, '$.rank')       AS rank
FROM json_each(cypher('RETURN knn(''bob'', 5)'), '$[0].column_0')
ORDER BY rank;
```

***

### Triangle Count

This algorithm counts the triangles that each node is part of, and computes the local clustering coefficient.

**When to use:** To measure graph density and cliquishness, or to analyze social network cohesion.

**Python:**

```python
results = g.triangle_count()
# [{"node_id": "1", "user_id": "alice", "triangles": 0, "clustering_coefficient": 0.0}, ...]

# Nodes with high clustering (tight local clusters)
high_cluster = [r for r in results if r["clustering_coefficient"] > 0.5]
total_triangles = sum(r["triangles"] for r in results) // 3  # each triangle counted 3 times
print(f"Total triangles in graph: {total_triangles}")
```

**Rust:**

```rust
let results = g.triangle_count()?;
for r in &results {
    println!("{}: {} triangles, clustering={:.3}",
        r.user_id.as_deref().unwrap_or("?"), r.triangles, r.clustering_coefficient);
}
```

**SQL:**

```sql
SELECT
    json_extract(value, '$.user_id')                AS node,
    json_extract(value, '$.triangles')              AS triangles,
    json_extract(value, '$.clustering_coefficient') AS clustering
FROM json_each(cypher('RETURN triangleCount()'), '$[0].column_0')
ORDER BY triangles DESC;
```

***

## Algorithm Selection Guide

| Goal | Recommended Algorithm |
|------|-----------------------|
| Rank nodes by influence | PageRank |
| Find hubs and leaf nodes | Degree Centrality |
| Find brokers / bridges | Betweenness Centrality |
| Find information spreaders | Closeness Centrality |
| Fast community discovery | Label Propagation |
| High-quality communities | Louvain or Leiden |
| Shortest path (unweighted) | Dijkstra / `shortest_path` |
| Shortest path (geographic) | A\* with lat/lon properties |
| Full distance matrix | APSP (small graphs only) |
| Check connectivity | Weakly Connected Components |
| Find cycles | Strongly Connected Components |
| Find N-hop neighbors | BFS |
| Explore deep paths | DFS |
| Similar-neighbor pairs | Node Similarity |
| "People you may know" | KNN |
| Measure clustering | Triangle Count |

## Performance Tips

1. **Load the cache first.** Call `g.load_graph()` before you run multiple algorithms. This fills an in-memory representation, so that each algorithm call does not read the database again.

2. **Reload after writes that do not go through Cypher.** After a bulk insert or direct SQL, call `g.reload_graph()` so that algorithms see the new data.

3. **Avoid APSP on large graphs.** `all_pairs_shortest_path()` is O(n³) in time and O(n²) in memory. For larger graphs, use `shortest_path()` for specific pairs.

4. **Use `max_depth` for BFS/DFS.** Without a depth limit, a traversal may visit the entire graph. If you only need local neighborhood information, always pass a `max_depth`.

5. **Betweenness scales as O(n \* m).** On graphs with millions of edges this can take minutes. For approximate betweenness, consider a sample of the source nodes.

6. **Leiden requires graspologic.** Install it with `pip install graphqlite[leiden]`. If graspologic is not installed, `leiden_communities()` raises an `ImportError`.
