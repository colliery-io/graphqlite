
# GraphQLite

<p align="center">
    <img src="docs/assets/logo.png" alt="GraphQLite" width="256">
</p>

An SQLite extension that adds graph database capabilities using the Cypher query language.

Store and query graph data directly in SQLite. You keep a single-file embedded database that needs no configuration, and you use Cypher to model relationships.

## Installation

```bash
brew install graphqlite       # the SQLite extension, macOS/Linux
pip install graphqlite        # Python 3.12+
cargo add graphqlite          # Rust
```

GraphQLite needs SQLite 3.45 or later in the program that loads it.

For the SQLite shell or another language, you can also download the extension file:

```bash
# macOS arm64. The file name must stay graphqlite.dylib (or .so, .dll).
curl -L -o graphqlite.dylib https://github.com/colliery-io/graphqlite/releases/latest/download/graphqlite-macos-arm64.dylib
```

```sql
-- in sqlite3
.load ./graphqlite
SELECT cypher('RETURN 1 + 1 AS result');
```

The `sqlite3` shell that comes with macOS cannot load extensions. Use the one from `brew install sqlite`.
[Other platforms and Homebrew paths](https://colliery-io.github.io/graphqlite/how-to/installation/#extension-file-for-the-sqlite-shell-and-other-languages)

## Quick Start

```python
from graphqlite import Graph

g = Graph(":memory:")
g.upsert_node("alice", {"name": "Alice", "age": 30}, label="Person")
g.upsert_node("bob", {"name": "Bob", "age": 25}, label="Person")
g.upsert_edge("alice", "bob", {"since": 2020}, rel_type="KNOWS")

# Query with Cypher
results = g.query("MATCH (a:Person)-[:KNOWS]->(b) RETURN a.name, b.name")

# Friends of friends, up to 3 hops
g.query("MATCH (a:Person {name: $name})-[:KNOWS*1..3]->(b) RETURN DISTINCT b.name", {"name": "Alice"})

# Built-in graph algorithms
g.pagerank()
g.louvain()
g.dijkstra("alice", "bob")
```

A Cypher result joins to your ordinary tables in SQL:

```sql
CREATE TABLE accounts(name TEXT, plan TEXT);
INSERT INTO accounts VALUES ('Bob', 'pro');

SELECT a.name, a.plan
FROM json_each(cypher('MATCH (:Person {name: "Alice"})-[:KNOWS]->(b) RETURN b.name AS name')) AS r
JOIN accounts AS a ON a.name = r.value ->> 'name';
```

## Features

- **Cypher queries** — MATCH, CREATE, MERGE, SET, DELETE, WITH, UNWIND, RETURN
- **Graph algorithms** — PageRank, Louvain, Dijkstra, BFS/DFS, connected components, and more
- **Zero configuration** — Works with any SQLite database, no server required
- **Multiple bindings** — Python, Rust, and raw SQL interfaces

## How it works, and when not to use it

Cypher is parsed, compiled to SQL and run by SQLite. Nodes, edges and typed
properties are ordinary indexed tables in your database file. Variable-length
patterns become recursive CTEs. `EXPLAIN MATCH ...` shows the SQL. Graph
algorithms run in C on an in-memory copy of the graph's structure.

It fits graphs that live inside an application: up to a few million edges, next
to relational data, with no server. Use something else when:

- **The graph is large or traversal is the whole workload.** Each hop is an
  index lookup, not a pointer. A dedicated graph engine is faster on deep
  traversals of tens of millions of edges.
- **You need algorithms on a graph that does not fit in memory.**
- **Many processes write at the same time.** SQLite allows one writer.
- **You scan and aggregate many properties of many nodes.** Each property is a
  row of its own, so a columnar database is a better fit.

Measured numbers are in
[Performance Characteristics](https://colliery-io.github.io/graphqlite/explanation/performance/).

## openCypher Conformance

GraphQLite passes all 3,880 scenarios of the
[openCypher Technology Compatibility Kit (TCK)](https://github.com/opencypher/openCypher).
CI runs the TCK on each change. To run it yourself, use `angreal test tck`. The TCK
does not cover everything that Neo4j accepts: see what is
[not supported](https://colliery-io.github.io/graphqlite/reference/cypher/).

## Documentation

**[Full Documentation](https://colliery-io.github.io/graphqlite/)**: tutorials, how-to guides, and API reference

## Examples

```bash
# SQL tutorials (they load build/graphqlite, so build it first)
make extension RELEASE=1
sqlite3 < examples/sql/01_getting_started.sql

# GraphRAG with HotpotQA dataset
cd examples/llm-graphrag
uv sync && uv run python ingest.py
uv run python rag.py "Were Scott Derrickson and Ed Wood of the same nationality?"
```

## License

[MIT](LICENSE)
