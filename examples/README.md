
# GraphQLite Examples

Examples for learning GraphQLite.

## SQL Examples

Core tutorials using SQLite's CLI:

```bash
# Build the extension first
make extension

# Run any example
sqlite3 < examples/sql/01_getting_started.sql
```

| File | Description |
|------|-------------|
| `01_getting_started.sql` | Basic Cypher queries, creating nodes and relationships |
| `02_building_graphs.sql` | Using raw SQL INSERT for bulk graph loading |
| `03_querying_patterns.sql` | MATCH patterns, traversals, variable-length paths |
| `04_aggregations.sql` | count, min, max, collect, grouping |
| `05_graph_algorithms.sql` | PageRank and community detection |
| `06_sql_integration.sql` | Using algorithm results in SQL queries with json_each() |

## Python Example

[`llm-graphrag/`](llm-graphrag/) is a GraphRAG project with GraphQLite, sqlite-vec and a local LLM. Its README has the instructions.

For a knowledge graph in Python, see the [Building a Knowledge Graph](../docs/src/content/docs/tutorials/knowledge-graph.md) tutorial.
