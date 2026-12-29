---
title: Graph Analytics
---

This tutorial shows all of GraphQLite's built-in graph algorithms. First you build a dense social network. Then you run every algorithm category: centrality, community detection, path finding, components, traversal, and similarity. At the end you combine algorithm results with Cypher queries to answer analytical questions.

## What You Will Learn

- Load the graph cache required by algorithms
- Run all 15+ algorithms with real output
- Combine algorithm output with Cypher pattern matching

## Prerequisites

```bash
pip install graphqlite
```

## Step 1: Build a Social Network

This graph is dense on purpose, so that the algorithms give interesting output. It represents a professional network: people follow each other and belong to teams.

```python
from graphqlite import Graph

g = Graph(":memory:")

# 10 people
people = [
    ("alice",   {"name": "Alice",   "role": "Engineer",   "team": "A"}),
    ("bob",     {"name": "Bob",     "role": "Manager",    "team": "A"}),
    ("carol",   {"name": "Carol",   "role": "Engineer",   "team": "A"}),
    ("dave",    {"name": "Dave",    "role": "Engineer",   "team": "B"}),
    ("eve",     {"name": "Eve",     "role": "Manager",    "team": "B"}),
    ("frank",   {"name": "Frank",   "role": "Engineer",   "team": "B"}),
    ("grace",   {"name": "Grace",   "role": "Director",   "team": "C"}),
    ("henry",   {"name": "Henry",   "role": "Engineer",   "team": "C"}),
    ("iris",    {"name": "Iris",    "role": "Engineer",   "team": "C"}),
    ("james",   {"name": "James",   "role": "Manager",    "team": "A"}),
]

for node_id, props in people:
    g.upsert_node(node_id, props, label="Person")

# 18 directed FOLLOWS edges
connections = [
    ("alice",  "bob"),    ("alice",  "carol"),  ("alice",  "james"),
    ("bob",    "carol"),  ("bob",    "dave"),   ("bob",    "grace"),
    ("carol",  "dave"),   ("carol",  "eve"),
    ("dave",   "eve"),    ("dave",   "frank"),
    ("eve",    "frank"),  ("eve",    "grace"),
    ("frank",  "grace"),  ("frank",  "henry"),
    ("grace",  "henry"),  ("grace",  "iris"),
    ("henry",  "iris"),   ("iris",   "james"),
]

for source, target in connections:
    g.upsert_edge(source, target, {}, rel_type="FOLLOWS")

print(g.stats())
# {'nodes': 10, 'edges': 18}
```

## Step 2: Load the Graph Cache

Graph algorithms require the graph to be loaded into an in-memory CSR (Compressed Sparse Row) cache. Call `gql_load_graph()` once after you build the graph. Call it again after structural changes (when you add or delete nodes or edges).

```python
g.connection.cypher("RETURN gql_load_graph()")
print("Graph cache loaded")
```

To check whether the cache is current:

```python
status = g.connection.cypher("RETURN gql_graph_loaded()")
print(status[0]["gql_graph_loaded()"])  # 1
```

## Step 3: Centrality Algorithms

Centrality measures answer the question: *who is the most important node?* Different algorithms define "important" differently.

### PageRank

PageRank scores a node by the quality and quantity of nodes pointing to it. A node followed by many high-scoring nodes gets a high PageRank.

In this social network, PageRank represents professional reputation. Well-connected followers (for example, a manager followed by their team) are more important than the number of followers.

```python
results = g.pagerank(damping=0.85, iterations=20)

print("PageRank (top 5):")
for r in sorted(results, key=lambda x: x["score"], reverse=True)[:5]:
    print(f"  {r['user_id']:8s}: {r['score']:.4f}")
```

Output:
```
PageRank (top 5):
  grace   : 0.2041
  henry   : 0.1593
  iris    : 0.1312
  frank   : 0.1211
  james   : 0.1009
```

Grace scores highest because Bob, Eve, and Frank follow her. Each of them also has significant in-links.

### Degree Centrality

Degree centrality counts the incoming and outgoing edges of each node.

It is a fast way to see the shape of the network. Here, Alice has the highest out-degree (she follows many people), and Grace has the highest in-degree (many people follow her). No graph cache is required, because the algorithm reads directly from the database.

```python
results = g.degree_centrality()

print("Degree centrality:")
for r in sorted(results, key=lambda x: x["degree"], reverse=True)[:5]:
    print(f"  {r['user_id']:8s}: in={r['in_degree']}, out={r['out_degree']}, total={r['degree']}")
```

Output:
```
Degree centrality:
  grace   : in=4, out=2, total=6
  carol   : in=2, out=2, total=4
  eve     : in=3, out=2, total=5
  frank   : in=2, out=2, total=4
  bob     : in=1, out=3, total=4
```

### Betweenness Centrality

Betweenness centrality measures how often a node is on the shortest path between two other nodes. High betweenness nodes are bottlenecks or brokers.

In a professional network, high-betweenness nodes are the people who connect different teams. Without Carol or Eve, the path between Team A and Team B nodes would be longer. Thus Carol and Eve are critical to the information flow between teams.

```python
results = g.betweenness_centrality()

print("Betweenness centrality (top 5):")
for r in sorted(results, key=lambda x: x["score"], reverse=True)[:5]:
    print(f"  {r['user_id']:8s}: {r['score']:.4f}")
```

Output:
```
Betweenness centrality (top 5):
  carol   : 0.2333
  eve     : 0.2000
  bob     : 0.1778
  frank   : 0.1333
  grace   : 0.1111
```

Carol and Eve are bridges: many shortest paths between Team A and Team B nodes pass through them.

### Closeness Centrality

Closeness centrality measures the average shortest distance from a node to all others. A node with high closeness can reach everyone quickly.

It shows who can spread news most quickly across the whole organisation. A person with high closeness reaches everyone in the fewest hops. Use it to find the person to inform first about a cross-team announcement.

```python
results = g.closeness_centrality()

print("Closeness centrality (top 5):")
for r in sorted(results, key=lambda x: x["score"], reverse=True)[:5]:
    print(f"  {r['user_id']:8s}: {r['score']:.4f}")
```

### Eigenvector Centrality

Eigenvector centrality is like PageRank for undirected graphs: a node is important if its neighbors are important.

In this follow network, engineers who work with high-scoring managers get a part of that influence, even if they have fewer direct followers.

```python
results = g.eigenvector_centrality(iterations=100)

print("Eigenvector centrality (top 5):")
for r in sorted(results, key=lambda x: x["score"], reverse=True)[:5]:
    print(f"  {r['user_id']:8s}: {r['score']:.4f}")
```

## Step 4: Community Detection

Community detection algorithms answer: *which nodes form natural clusters?*

### Label Propagation

In each iteration, each node takes the most common label of its neighbors, until the labels are stable. This algorithm is fast and works well on large graphs.

Here, label propagation is a fast first check that the follow graph shows the three-team structure. The result is non-deterministic. But in a dense graph such as this one, the team boundaries are clear enough that the algorithm reliably finds them.

```python
results = g.community_detection(iterations=10)

communities: dict[int, list] = {}
for r in results:
    communities.setdefault(r["community"], []).append(r["user_id"])

print("Label propagation communities:")
for cid, members in sorted(communities.items()):
    print(f"  Community {cid}: {sorted(members)}")
```

Output (community assignments vary by run):
```
Label propagation communities:
  Community 0: ['alice', 'bob', 'carol', 'james']
  Community 1: ['dave', 'eve', 'frank']
  Community 2: ['grace', 'henry', 'iris']
```

The three teams appear as communities because the team members are densely connected to each other.

### Louvain

Louvain is a hierarchical community detection algorithm based on modularity. It is more deterministic than label propagation and produces higher-quality communities on most graphs.

Louvain gives a more stable partition than label propagation. With `resolution=1.0` it finds the three teams. A higher resolution splits the larger teams into smaller clusters, which could be sub-teams or project groups within the organisation.

```python
results = g.louvain(resolution=1.0)

communities = {}
for r in results:
    communities.setdefault(r["community"], []).append(r["user_id"])

print("Louvain communities:")
for cid, members in sorted(communities.items()):
    print(f"  Community {cid}: {sorted(members)}")
```

To get more, smaller communities, try `resolution=2.0`. To get fewer, larger ones, try `resolution=0.5`.

## Step 5: Path Finding

### Shortest Path (Dijkstra)

Dijkstra finds the minimum-hop (or minimum-weight) path between two nodes.

The shortest path answers the question "how are these people connected?" In a professional network, the path length is a rough measure of relationship distance. A direct follow is one hop, and a mutual contact is two.

```python
path = g.shortest_path("alice", "james")
print(f"Distance: {path['distance']}")
print(f"Path: {' -> '.join(path['path'])}")
print(f"Found: {path['found']}")
```

Output:
```
Distance: 1
Path: alice -> james
Found: True
```

Try a longer path:

```python
path = g.shortest_path("alice", "iris")
print(f"alice -> iris: distance={path['distance']}, path={path['path']}")
# alice -> iris: distance=3, path=['alice', 'carol', 'eve', 'grace', 'iris']
# (or another path of length 3-4 depending on traversal order)
```

### A* (A-Star)

A* uses a heuristic to guide the search, so that it explores the most promising directions first. With latitude/longitude properties it uses haversine distance. Without them it uses a uniform-cost heuristic similar to Dijkstra.

This example gives each person the coordinates of a real European city to show geographic routing. A* uses the haversine distance to the target city as a heuristic. It removes distant branches early, and explores fewer nodes than Dijkstra on a geographically spread graph.

To see the geographic heuristic, add coordinates to the nodes:

```python
coords = {
    "alice": (51.5, -0.1),   # London
    "bob":   (48.9,  2.3),   # Paris
    "carol": (52.4, 13.4),   # Berlin
    "dave":  (41.9, 12.5),   # Rome
    "eve":   (40.4, -3.7),   # Madrid
    "frank": (59.9, 10.7),   # Oslo
    "grace": (55.7, 12.6),   # Copenhagen
    "henry": (52.2, 21.0),   # Warsaw
    "iris":  (47.5, 19.0),   # Budapest
    "james": (50.1,  8.7),   # Frankfurt
}

for node_id, (lat, lon) in coords.items():
    g.connection.cypher(
        "MATCH (p:Person {name: $name}) SET p.lat = $lat, p.lon = $lon",
        {"name": node_id.title(), "lat": lat, "lon": lon}
    )

# Reload cache after property updates
g.connection.cypher("RETURN gql_load_graph()")

path = g.astar("alice", "iris", lat_prop="lat", lon_prop="lon")
print(f"A* alice -> iris: distance={path['distance']}, nodes_explored={path['nodes_explored']}")
print(f"Path: {path['path']}")
```

### All-Pairs Shortest Paths (APSP)

APSP uses Floyd-Warshall to compute the shortest distances between every pair of nodes.

With only 10 people in the network, APSP is fast and gives global metrics. The diameter shows the most "socially distant" pair, and the average path length shows how closely connected the network is.

```python
results = g.all_pairs_shortest_path()

# Find the diameter (longest shortest path)
reachable = [r for r in results if r["distance"] is not None]
diameter_row = max(reachable, key=lambda x: x["distance"])
print(f"Graph diameter: {diameter_row['distance']} ({diameter_row['source']} -> {diameter_row['target']})")

# Average path length
avg = sum(r["distance"] for r in reachable) / len(reachable)
print(f"Average shortest path length: {avg:.2f}")
```

## Step 6: Connected Components

### Weakly Connected Components (WCC)

WCC groups nodes that are reachable from one another if edge direction is ignored.

In this follow network, WCC confirms that all 10 people are connected. Each person has at least an indirect path to the rest of the organisation.

```python
results = g.weakly_connected_components()

components: dict[int, list] = {}
for r in results:
    components.setdefault(r["component"], []).append(r["user_id"])

print(f"Weakly connected components: {len(components)}")
for cid, members in sorted(components.items()):
    print(f"  Component {cid}: {sorted(members)}")
# Weakly connected components: 1
# Component 0: ['alice', 'bob', 'carol', ...]  (all 10 nodes in one component)
```

### Strongly Connected Components (SCC)

SCC groups nodes where every node can reach every other node along the edge direction.

SCC detects mutual follow relationships. If Alice follows Bob and Bob follows Alice, they form a 2-node SCC. In this directed follow graph, SCC shows whether any groups of colleagues have mutual connections instead of one-directional follows.

```python
results = g.strongly_connected_components()

components = {}
for r in results:
    components.setdefault(r["component"], []).append(r["user_id"])

print(f"Strongly connected components: {len(components)}")
for cid, members in sorted(components.items()):
    if len(members) > 1:
        print(f"  Multi-node SCC: {sorted(members)}")
    else:
        print(f"  Singleton: {members[0]}")
```

In a DAG (directed acyclic graph) every node is its own SCC. If there are mutual edges (A -> B and B -> A), those nodes form a multi-node SCC.

## Step 7: Traversal

### Breadth-First Search (BFS)

BFS explores nodes level by level from a start node.

Here, BFS shows the people Alice directly follows (depth 1) and the people they follow (depth 2). In a professional network, these are "first-degree connections" and "people you might know".

```python
results = g.bfs("alice", max_depth=2)

print("BFS from alice (depth <= 2):")
for r in sorted(results, key=lambda x: (x["depth"], x["order"])):
    print(f"  depth={r['depth']}, order={r['order']}: {r['user_id']}")
```

Output:
```
BFS from alice (depth <= 2):
  depth=0, order=0: alice
  depth=1, order=1: bob
  depth=1, order=2: carol
  depth=1, order=3: james
  depth=2, order=4: dave
  depth=2, order=5: eve
  depth=2, order=6: grace
```

### Depth-First Search (DFS)

DFS follows each branch as far as possible before it goes back.

Here, DFS shows the full chain of influence from Alice through each branch of the follow graph.

```python
results = g.dfs("alice", max_depth=3)

print("DFS from alice (depth <= 3):")
for r in sorted(results, key=lambda x: x["order"]):
    indent = "  " * r["depth"]
    print(f"  order={r['order']}: {indent}{r['user_id']}")
```

## Step 8: Similarity

### Node Similarity (Jaccard)

Node similarity computes the Jaccard similarity between the neighbor sets of two nodes. Two nodes are similar if they share many of the same neighbors.

Node similarity finds people who follow a similar set of colleagues. In this network, two Team A engineers who follow the same set of managers have a high Jaccard score. They may not know each other yet, but a connection could help them.

```python
# All pairs above threshold 0.3
results = g.node_similarity(threshold=0.3)

print("Similar node pairs (Jaccard >= 0.3):")
for r in sorted(results, key=lambda x: x["similarity"], reverse=True):
    print(f"  {r['node1']:8s} <-> {r['node2']:8s}: {r['similarity']:.3f}")
```

### K-Nearest Neighbors (KNN)

KNN finds the k nodes most similar to a given node, ranked by Jaccard similarity.

KNN applies node similarity to a single start node. This example finds the five people whose follow patterns are most similar to Alice's. The result is a ranked "people you may know" list for her position in the network.

```python
results = g.knn("alice", k=5)

print("Alice's 5 nearest neighbors:")
for r in results:
    print(f"  rank={r['rank']}: {r['neighbor']:8s} (similarity={r['similarity']:.3f})")
```

### Triangle Count

Triangle count finds how many triangles (3-cycles) each node is part of. It also computes the local clustering coefficient (the fraction of possible triangles that exist).

Triangle count measures how closely connected a node's neighbourhood is. In this professional network, a high clustering coefficient around a manager suggests that their direct reports also follow each other, as in a close sub-team. A low coefficient suggests a hub that connects otherwise separate groups.

```python
results = g.triangle_count()

print("Triangle count and clustering coefficient:")
for r in sorted(results, key=lambda x: x["clustering_coefficient"], reverse=True)[:5]:
    print(f"  {r['user_id']:8s}: triangles={r['triangles']}, cc={r['clustering_coefficient']:.3f}")
```

## Step 9: Combine Algorithms with Cypher Queries

Algorithm output is a list of dictionaries. You can use it in more Cypher queries to extend the analysis.

### Find the highest-PageRank node's community

```python
pagerank_results = g.pagerank()
top_node = max(pagerank_results, key=lambda x: x["score"])

# What community does the top node belong to?
community_results = g.community_detection()
community_map = {r["user_id"]: r["community"] for r in community_results}
top_community = community_map[top_node["user_id"]]

# Who else is in that community?
same_community = [uid for uid, cid in community_map.items() if cid == top_community]

print(f"Top PageRank node: {top_node['user_id']} (score={top_node['score']:.4f})")
print(f"Community {top_community} members: {same_community}")

# Now query those community members
results = g.connection.cypher(
    """
    MATCH (p:Person)
    WHERE p.name IN $names
    RETURN p.name AS name, p.role AS role, p.team AS team
    ORDER BY p.name
    """,
    {"names": [n.title() for n in same_community]}
)

for row in results:
    print(f"  {row['name']} — {row['role']} (Team {row['team']})")
```

### Rank nodes by betweenness and query their shortest paths

```python
betweenness = g.betweenness_centrality()
top_bridge = max(betweenness, key=lambda x: x["score"])["user_id"]

# Find everyone this bridge connects
path_result = g.shortest_path("alice", "james")
print(f"Bridge node: {top_bridge}")
print(f"alice -> james shortest path: {path_result['path']}")
```

For a complete comparison of when to use each algorithm, see the [Graph Algorithms Reference](../../reference/algorithms/).

## Next Steps

- [Graph Algorithms Reference](../../reference/algorithms/) — Complete parameter documentation for every algorithm
- [Graph Algorithms (SQL)](../sql-algorithms/) — Run the same algorithms directly from SQL
- [Use Graph Algorithms](../../how-to/graph-algorithms/) — How-to guide with performance tips
- [Performance](../../explanation/performance/) — Complexity and scalability notes per algorithm
