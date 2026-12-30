---
title: Getting Started with Python
slug: 1.1.0/tutorials/getting-started
---

In this tutorial you install GraphQLite and build a small social network graph. You learn how to create nodes and relationships, query the graph with Cypher, and explore it with built-in API methods. You also learn how to run a graph algorithm and save your work to a file.

## What You Will Learn

* Install GraphQLite for Python
* Create nodes and relationships with the `Graph` class
* Inspect graph statistics and explore connections
* Run Cypher queries with parameters
* Compute PageRank to find influential nodes
* Save the graph to a file and reopen it

## Prerequisites

* Python 3.12 or later
* `pip` package manager

## Step 1: Install GraphQLite

```bash
pip install graphqlite
```

Make sure that the installation works:

```python
import graphqlite
print(graphqlite.__version__)
```

## Step 2: Create an In-Memory Graph

```python
from graphqlite import Graph

# ':memory:' creates a temporary in-memory database
g = Graph(":memory:")
print(g.stats())
# {'node_count': 0, 'edge_count': 0}
```

The `Graph` class is the high-level API. It manages the SQLite connection, loads the extension, and initialises the schema for you.

## Step 3: Add Person Nodes

Add three people. Each node has a unique string ID, a dictionary of properties, and an optional label.

```python
g.upsert_node("alice", {"name": "Alice", "age": 30, "city": "London"},  label="Person")
g.upsert_node("bob",   {"name": "Bob",   "age": 25, "city": "Paris"},   label="Person")
g.upsert_node("carol", {"name": "Carol", "age": 35, "city": "London"},  label="Person")

print(g.stats())
# {'node_count': 3, 'edge_count': 0}
```

`upsert_node` creates the node if the ID is new, or updates its properties if it already exists (merge semantics). You can safely call it more than once.

Make sure that the node was stored:

```python
node = g.get_node("alice")
print(node)
# {'id': 1, 'labels': ['Person'], 'properties': {'id': 'alice', 'name': 'Alice', 'age': 30, 'city': 'London'}}
```

The outer `id` is the integer ID that GraphQLite gives to the node. Your string ID is the `id` property.

## Step 4: Add KNOWS Relationships

Connect the people:

```python
g.upsert_edge("alice", "bob",   {"since": 2020, "strength": "close"}, rel_type="KNOWS")
g.upsert_edge("alice", "carol", {"since": 2018, "strength": "close"}, rel_type="KNOWS")
g.upsert_edge("bob",   "carol", {"since": 2021, "strength": "casual"}, rel_type="KNOWS")

print(g.stats())
# {'node_count': 3, 'edge_count': 3}
```

Relationships are directed. `alice -> bob` is not the same as `bob -> alice`.

## Step 5: Inspect the Graph

Use built-in methods to explore the graph without Cypher:

```python
# Check if specific connections exist
print(g.has_edge("alice", "bob"))    # True
print(g.has_edge("bob",   "alice"))  # False (directed)

# Get Alice's neighbors (both directions)
neighbors = g.get_neighbors("alice")
print([n["properties"]["id"] for n in neighbors])
# ['bob', 'carol']

# Get degree (total connected edges, both directions)
print(g.node_degree("alice"))  # 2
print(g.node_degree("carol"))  # 2  (two in, none out)
```

List all nodes filtered by label:

```python
people = g.get_all_nodes(label="Person")
for p in people:
    print(p["properties"]["id"], p["properties"]["name"])
# alice Alice
# bob Bob
# carol Carol
```

## Step 6: Query with Cypher

The `query()` method runs a Cypher string and returns a list of dictionaries. Use it for queries without user-supplied data:

```python
results = g.query("""
    MATCH (a:Person)-[:KNOWS]->(b:Person)
    RETURN a.name AS from, b.name AS to, a.city AS city
    ORDER BY a.name
""")

for row in results:
    print(f"{row['from']} ({row['city']}) knows {row['to']}")
# Alice (London) knows Bob
# Alice (London) knows Carol
# Bob (Paris) knows Carol
```

## Step 7: Parameterized Queries

When any part of the query comes from user input, use parameterized queries. To get the underlying `Connection` object, use `g.connection`:

```python
# Find everyone in a specific city — city name comes from user input
city = "London"
results = g.connection.cypher(
    "MATCH (p:Person {city: $city}) RETURN p.name AS name, p.age AS age ORDER BY p.age",
    {"city": city}
)

for row in results:
    print(f"{row['name']}, age {row['age']}")
# Alice, age 30
# Carol, age 35
```

You pass parameters as a Python dictionary, and GraphQLite serialises them to JSON internally. This protects against injection and handles special characters correctly. For more detail, see the [parameterized queries guide](../../how-to/parameterized-queries/).

You can also use parameters in a multi-hop traversal:

```python
# Who does a given person know transitively (up to 2 hops)?
results = g.connection.cypher(
    """
    MATCH (start:Person {name: $name})-[:KNOWS*1..2]->(other:Person)
    RETURN DISTINCT other.name AS name
    """,
    {"name": "Alice"}
)

print([r["name"] for r in results])
# ['Bob', 'Carol']
```

## Step 8: Run PageRank

PageRank scores nodes by how many high-scoring nodes point to them. If you run more than one algorithm, load the graph into the algorithm cache first. The cache is optional: without it, each algorithm call loads the graph again.

```python
# Load the graph cache (optional)
g.load_graph()

results = g.pagerank(damping=0.85, iterations=20)

print("PageRank scores:")
for r in sorted(results, key=lambda x: x["score"], reverse=True):
    print(f"  {r['user_id']}: {r['score']:.4f}")
# PageRank scores:
#   carol: 0.5209
#   bob: 0.2816
#   alice: 0.1976
```

Carol scores highest because two people point to her. For all 15+ algorithms, see [Graph Analytics](../graph-analytics/).

## Step 9: Persist to a File

To make the graph persistent, use a file path instead of `:memory:`:

```python
# Save to a file
g_file = Graph("social.db")

g_file.upsert_node("alice", {"name": "Alice", "age": 30, "city": "London"}, label="Person")
g_file.upsert_node("bob",   {"name": "Bob",   "age": 25, "city": "Paris"},  label="Person")
g_file.upsert_node("carol", {"name": "Carol", "age": 35, "city": "London"}, label="Person")
g_file.upsert_edge("alice", "bob",   {"since": 2020}, rel_type="KNOWS")
g_file.upsert_edge("alice", "carol", {"since": 2018}, rel_type="KNOWS")
g_file.upsert_edge("bob",   "carol", {"since": 2021}, rel_type="KNOWS")

print(f"Saved: {g_file.stats()}")
# Saved: {'node_count': 3, 'edge_count': 3}
```

Reopen it later:

```python
g_reopen = Graph("social.db")
print(g_reopen.stats())
# {'node_count': 3, 'edge_count': 3}

node = g_reopen.get_node("alice")
print(node["properties"]["name"])
# Alice
```

The database is a standard SQLite file. You can inspect it with any SQLite tool.

## Summary

In this tutorial you:

1. Installed GraphQLite with `pip install graphqlite`
2. Created an in-memory graph with the `Graph` class
3. Added Person nodes with `upsert_node()`
4. Added KNOWS relationships with `upsert_edge()`
5. Explored the graph with `get_neighbors()`, `node_degree()`, and `stats()`
6. Queried with Cypher through `g.query()` and `g.connection.cypher()`
7. Used parameterized queries to handle user input safely
8. Ran PageRank with `g.pagerank()`
9. Persisted the graph to a `.db` file

## Next Steps

* [Building a Knowledge Graph](../knowledge-graph/) — A more complex domain with multiple node and relationship types
* [Graph Analytics](../graph-analytics/) — All 15+ algorithms with worked examples
* [Query Patterns (SQL)](../sql-patterns/) — Advanced Cypher patterns: UNWIND, WITH pipelines, CASE, UNION
* [Python API Reference](../../reference/python-api/) — Complete method documentation for `Graph`, `Connection`, and `GraphManager`
* [Parameterized Queries Guide](../../how-to/parameterized-queries/) — Best practices for safe query construction
