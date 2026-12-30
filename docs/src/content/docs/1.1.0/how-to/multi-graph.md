---
title: Working with Multiple Graphs
slug: 1.1.0/how-to/multi-graph
---

GraphQLite can manage and query multiple graph databases. This is useful for:

* **Separation of concerns**: Keep different data domains in separate graphs.
* **Access control**: Different graphs can have different file-level permissions.
* **Performance**: Smaller, focused graphs are faster to query and analyze.
* **Cross-domain queries**: Join relationships that span different datasets.

## Python: GraphManager

The `GraphManager` class manages multiple graph databases, which are separate SQLite files in a directory. The `graphs()` factory function returns a `GraphManager`.

### Creating and Opening Graphs

```python
from graphqlite import graphs

with graphs("./data") as gm:
    # Create new graphs (raises FileExistsError if already exists)
    social = gm.create("social")
    products = gm.create("products")

    # Populate them
    social.upsert_node("alice", {"name": "Alice", "age": 30, "user_id": "u1"}, "Person")
    social.upsert_node("bob", {"name": "Bob", "age": 25, "user_id": "u2"}, "Person")
    social.upsert_edge("alice", "bob", {"since": 2020}, "KNOWS")

    products.upsert_node("phone", {"name": "iPhone 15", "price": 999}, "Product")
    products.upsert_node("laptop", {"name": "MacBook Pro", "price": 1999}, "Product")

    print(gm.list())       # ['products', 'social']
    print(len(gm))         # 2
    print("social" in gm)  # True
```

When the `with` block exits, all connections close automatically.

### Opening Existing Graphs

```python
from graphqlite import graphs

with graphs("./data") as gm:
    # Open an existing graph (raises FileNotFoundError if missing)
    social = gm.open("social")

    # Open, creating if it doesn't exist
    cache = gm.open_or_create("cache")

    for row in social.query("MATCH (n:Person) RETURN n.name ORDER BY n.name"):
        print(row["n.name"])
```

### Listing and Dropping Graphs

```python
from graphqlite import graphs

with graphs("./data") as gm:
    # List all graph names in the directory
    for name in gm.list():
        g = gm.open(name)
        print(f"{name}: {g.stats()}")

    # Delete a graph and its database file permanently
    gm.drop("cache")
```

`drop()` deletes the `.db` file on disk. You cannot undo this.

## Cross-Graph Queries

GraphQLite can query across multiple graphs in a single Cypher statement using the `FROM` clause.

### The FROM Clause

Attach one or more graphs and refer to them by name in `MATCH` patterns:

```python
from graphqlite import graphs

with graphs("./data") as gm:
    social = gm.open_or_create("social")
    social.upsert_node("alice", {"name": "Alice", "user_id": "u1"}, "Person")

    purchases = gm.open_or_create("purchases")
    purchases.upsert_node("order1", {"user_id": "u1", "total": 99.99, "item": "Phone"}, "Order")

    # GraphManager commits open graphs before running cross-graph queries
    result = gm.query(
        """
        MATCH (p:Person) FROM social
        WHERE p.user_id = 'u1'
        RETURN p.name, graph(p) AS source
        """,
        graphs=["social"]
    )

    for row in result:
        print(f"{row['p.name']} is from graph: {row['source']}")
```

The `graphs` parameter tells `gm.query()` which databases to attach before it runs the query.

### The graph() Function

`graph(node)` returns the name of the graph that the node comes from. In multi-graph queries, use it to identify the source of each result. This example and the next ones use an open manager:

```python
gm = graphs("./data")

result = gm.query(
    """
    MATCH (n) FROM social
    RETURN n.name, graph(n) AS source_graph
    """,
    graphs=["social"]
)

for row in result:
    print(f"{row['n.name']} lives in {row['source_graph']}")
```

### Copy Values to the Main Graph

To write values from an attached graph to the main graph, read them in a `WITH` clause first:

```cypher
MATCH (n:Person) FROM social
WITH n.name AS name
CREATE (:Contact {name: name})
```

A write clause cannot read a property of `n` directly. It fails with a `MultiGraphError`.

### Cross-Graph Queries with Parameters

Pass parameters to cross-graph queries in the same way as to single-graph queries:

```python
result = gm.query(
    "MATCH (n:Person {user_id: $uid}) FROM social RETURN n.name",
    graphs=["social"],
    params={"uid": "u1"}
)
```

### Raw SQL Cross-Graph Queries

For low-level access, `query_sql()` attaches the named graphs and runs raw SQL. Put the graph name before the table names of the attached graph:

```python
# Count nodes in the social graph
result = gm.query_sql(
    "SELECT COUNT(*) AS node_count FROM social.nodes",
    graphs=["social"]
)
print(f"Social graph has {result[0][0]} nodes")

# Join across graphs with raw SQL
result = gm.query_sql(
    """
    SELECT s.value AS user_id, COUNT(*) AS order_count
    FROM social.node_props_text AS s
    JOIN social.property_keys AS sk ON sk.id = s.key_id AND sk.key = 'user_id'
    JOIN purchases.node_props_text AS p ON p.value = s.value
    JOIN purchases.property_keys AS pk ON pk.id = p.key_id AND pk.key = 'user_id'
    GROUP BY s.value
    """,
    graphs=["social", "purchases"]
)
```

Use `query_sql()` for analytics that Cypher does not provide, such as aggregations across multiple graph schemas at once.

### Important: Commit Before Cross-Graph Queries

In Python, `GraphManager.query()` commits all open graph connections before it runs. `query_sql()` does not. If you have an open transaction on a graph connection, commit it before you call `query_sql()`:

```python
social = gm.open("social")
social.connection.commit()
result = gm.query_sql("SELECT COUNT(*) FROM social.nodes", graphs=["social"])
```

## Rust: GraphManager

The Rust API is very similar to the Python API.

```rust
use graphqlite::graphs;

fn main() -> graphqlite::Result<()> {
    let mut gm = graphs("./data")?;

    // Create graphs
    {
        let social = gm.create("social")?;
        social.query("CREATE (n:Person {name: 'Alice', user_id: 'u1'})")?;
        social.query("CREATE (n:Person {name: 'Bob', user_id: 'u2'})")?;
        social.query(
            "MATCH (a:Person {name: 'Alice'}), (b:Person {name: 'Bob'}) \
             CREATE (a)-[:KNOWS {since: 2020}]->(b)"
        )?;
    }

    {
        let products = gm.create("products")?;
        products.query("CREATE (n:Product {name: 'Phone', sku: 'p1', price: 999})")?;
    }

    // List all graphs
    for name in gm.list()? {
        println!("Graph: {}", name);
    }

    // Open an existing graph
    let social = gm.open_graph("social")?;
    let stats = social.stats()?;
    println!("Social: {} nodes, {} edges", stats.node_count, stats.edge_count);

    // Cross-graph query using FROM clause
    let result = gm.query(
        "MATCH (n:Person) FROM social RETURN n.name AS name ORDER BY n.name",
        &["social"],
    )?;

    for row in &result {
        println!("Person: {}", row.get::<String>("name")?);
    }

    // Raw SQL cross-graph query
    let counts = gm.query_sql(
        "SELECT COUNT(*) FROM social.nodes",
        &["social"],
    )?;

    // Open or create (idempotent)
    let _cache = gm.open_or_create("cache")?;

    // Drop a graph
    gm.drop("products")?;

    // Error handling for missing graphs
    match gm.open_graph("nonexistent") {
        Err(graphqlite::Error::GraphNotFound { name, available }) => {
            println!("'{}' not found. Available: {:?}", name, available);
        }
        _ => {}
    }

    Ok(())
}
```

### Rust GraphManager Methods

| Method | Description |
|--------|-------------|
| `gm.create("name")` | Create a new graph (error if it already exists) |
| `gm.open_graph("name")` | Open an existing graph (error if missing) |
| `gm.open_or_create("name")` | Open the graph, or create it if missing |
| `gm.list()?` | Returns `Vec<String>` of graph names |
| `gm.exists("name")` | Returns `bool` |
| `gm.drop("name")?` | Delete graph and its file |
| `gm.query(cypher, graphs)?` | Cross-graph Cypher query |
| `gm.query_sql(sql, graphs)?` | Cross-graph raw SQL query |

## Using ATTACH Directly

For complete control, attach databases manually with SQLite's `ATTACH` command:

```python
import sqlite3
import graphqlite

# Build each graph
conn1 = sqlite3.connect("social.db")
graphqlite.load(conn1)
conn1.execute("SELECT cypher('CREATE (n:Person {name: \"Alice\"})')")
conn1.commit()
conn1.close()

conn2 = sqlite3.connect("products.db")
graphqlite.load(conn2)
conn2.execute("SELECT cypher('CREATE (n:Product {name: \"Phone\"})')")
conn2.commit()
conn2.close()

# Query across both
coordinator = sqlite3.connect(":memory:")
graphqlite.load(coordinator)
coordinator.execute("ATTACH DATABASE 'social.db' AS social")
coordinator.execute("ATTACH DATABASE 'products.db' AS products")

result = coordinator.execute(
    "SELECT cypher('MATCH (n:Person) FROM social RETURN n.name')"
).fetchall()
print(result)
```

## Best Practices

1. **Use the context manager.** `with graphs(...) as gm:` makes sure that all connections are closed and any pending transactions are flushed.

2. **Commit before cross-graph queries.** In Python, `GraphManager.query()` does this for you. For `query_sql()`, for Rust and for manual connections, commit first.

3. **Use valid SQL identifiers for graph names.** Graph names become SQLite database aliases (`ATTACH ... AS name`). Use lowercase letters, digits, and underscores only. Do not use hyphens or spaces.

4. **Keep graphs focused.** Design each graph for a single domain or service boundary. Cross-graph queries are read-only for the attached graphs.

5. **Use the same extension version.** Query all attached graphs with the same version of the GraphQLite extension, to avoid schema incompatibilities.

## Limitations

* Attached graphs are read-only. A query that writes to a node or relationship of an attached graph fails with a `MultiGraphError`.
* A pattern cannot join nodes of two graphs. A variable from one graph cannot appear in a `MATCH` pattern of a different graph. Compare property values in `WHERE` instead.
* Some uses need a query that reads one graph only. For example, `shortestPath()` on an attached graph fails with a `MultiGraphError` when the query also uses the main graph.
* The `FROM` clause is only supported inside `MATCH` patterns.
* SQLite supports a maximum of approximately 10 simultaneously attached databases.
* Graph names must be valid SQL identifiers (alphanumeric and underscores).
