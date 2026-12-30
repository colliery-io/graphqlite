---
title: Bulk Importing Data
slug: 1.1.0/how-to/bulk-import
---

Use the bulk import API to load large datasets into a GraphQLite graph. It is about 50 to 90 times faster on disk (5 to 28 times in memory) than one Cypher `CREATE` per call. This guide shows when to use it, how it works, and a complete example.

## When to Use Bulk Import

| Scenario | Recommended approach |
|----------|----------------------|
| Interactive graph building, \<1 000 nodes | `upsert_node` / `upsert_edge` or Cypher `CREATE` |
| Importing CSV / JSON datasets, >1 000 nodes | `insert_graph_bulk` or `insert_nodes_bulk` + `insert_edges_bulk` |
| Incremental updates to an existing graph | `upsert_nodes_batch` / `upsert_edges_batch` |
| Connecting new edges to existing nodes | `insert_edges_bulk` with `resolve_node_ids` |

The bulk API bypasses the Cypher parser and writes directly to the graph tables. Each call to `insert_nodes_bulk` or `insert_edges_bulk` is one transaction. This removes the per-query overhead.

Constraints (`CREATE CONSTRAINT`) still apply. Before it commits, each bulk call checks them with `gql_check_constraints()`. A violation raises `CypherError` (Python) or `Error::Cypher` (Rust), and the whole batch is rolled back.

## Python Bulk API

### insert_nodes_bulk

This method inserts a list of nodes in a single transaction. It returns an `id_map` dictionary that maps each external node ID to its internal SQLite rowid.

```python
from graphqlite import Graph

g = Graph("company.db")

nodes = [
    ("emp_1",  {"name": "Alice", "role": "engineer", "age": 30}, "Employee"),
    ("emp_2",  {"name": "Bob",   "role": "manager",  "age": 40}, "Employee"),
    ("emp_3",  {"name": "Carol", "role": "engineer", "age": 28}, "Employee"),
    ("dept_1", {"name": "Engineering", "budget": 500000},         "Department"),
    ("dept_2", {"name": "Product",     "budget": 300000},         "Department"),
]

id_map = g.insert_nodes_bulk(nodes)
# id_map = {"emp_1": 1, "emp_2": 2, "emp_3": 3, "dept_1": 4, "dept_2": 5}
print(f"Inserted {len(id_map)} nodes")
```

Each entry in the `nodes` list is a tuple of `(external_id, properties, label)`:

| Position | Type | Description |
|----------|------|-------------|
| 0 | `str` | External identifier (any string) |
| 1 | `dict` | Dictionary of property key-value pairs |
| 2 | `str` | Node label |

### insert_edges_bulk

Insert the nodes first, then insert the edges. This method uses the `id_map` from `insert_nodes_bulk` to resolve external IDs to internal rowids:

```python
edges = [
    ("emp_1", "dept_1", {"since": 2020}, "WORKS_IN"),
    ("emp_2", "dept_1", {"since": 2018}, "WORKS_IN"),
    ("emp_3", "dept_2", {"since": 2022}, "WORKS_IN"),
    ("emp_2", "emp_1",  {},              "MANAGES"),
    ("emp_2", "emp_3",  {},              "MANAGES"),
]

g.insert_edges_bulk(edges, id_map)
print(f"Inserted {len(edges)} edges")
```

Each entry in the `edges` list is a tuple of `(source_id, target_id, properties, rel_type)`:

| Position | Type | Description |
|----------|------|-------------|
| 0 | `str` | External ID of the source node |
| 1 | `str` | External ID of the target node |
| 2 | `dict` | Dictionary of property key-value pairs (may be empty `{}`) |
| 3 | `str` | Relationship type |

### insert_graph_bulk

This method inserts nodes and edges together in a single call. Internally it calls `insert_nodes_bulk` and then `insert_edges_bulk`, so it uses two transactions. The example uses a new graph:

```python
g = Graph(":memory:")

nodes = [
    ("a", {"name": "Alice", "age": 30}, "Person"),
    ("b", {"name": "Bob",   "age": 25}, "Person"),
    ("c", {"name": "Carol", "age": 35}, "Person"),
]

edges = [
    ("a", "b", {"since": 2019}, "KNOWS"),
    ("b", "c", {"since": 2021}, "KNOWS"),
]

result = g.insert_graph_bulk(nodes, edges)
print(f"Inserted {result.nodes_inserted} nodes, {result.edges_inserted} edges")
print(result.id_map)  # {"a": 1, "b": 2, "c": 3}
```

## The id_map Pattern

The `id_map` connects your external IDs (strings such as `"emp_1"`) to the internal SQLite rowids that GraphQLite uses to resolve edges.

* `insert_nodes_bulk` returns `{"emp_1": 1, "emp_2": 2, ...}`.
* `insert_edges_bulk` uses this map to look up source and target rowids before it writes.
* The external ID is also stored as the `id` property of each node, so Cypher queries can refer to it: `MATCH (n {id: 'emp_1'})`.

If an external ID in an edge list is not in `id_map`, `insert_edges_bulk` looks it up in the database. If no node has that ID, the call raises a `ValueError` and inserts no edges.

## Connecting New Edges to Existing Nodes

If you import edges that refer to nodes already in the database (from a previous import), use `resolve_node_ids`. It builds the id_map and does not insert the nodes again:

```python
g = Graph("company.db")

existing_ids = ["emp_1", "emp_2", "emp_3"]
id_map = g.resolve_node_ids(existing_ids)
# id_map = {"emp_1": 1, "emp_2": 2, "emp_3": 3}

# Now add new edges referencing those existing nodes
new_edges = [
    ("emp_1", "emp_3", {"project": "Phoenix"}, "COLLABORATES"),
]
g.insert_edges_bulk(new_edges, id_map)
```

Use this pattern when you import nodes in one batch and edges in a separate batch, or when you add new relationships to an existing graph.

## Batch Upsert

For incremental updates, use the batch upsert methods. They add or update nodes and edges that may already exist. They use Cypher MERGE semantics (update if exists, create if not). They are slower than bulk insert, but they handle conflicts correctly.

> **Non-atomicity warning:** Batch upsert methods call `upsert_node`/`upsert_edge` in a loop. If an operation fails, the earlier operations stay completed. For atomic batch inserts, use the bulk insert methods instead. You can also put the call in an explicit transaction: run `BEGIN` on `g.connection.sqlite_connection` before the call, and `commit()` or `rollback()` after it.

```python
# Upsert multiple nodes
nodes_to_update = [
    ("emp_1", {"name": "Alice", "role": "senior engineer", "age": 31}, "Employee"),
    ("emp_4", {"name": "Dave",  "role": "analyst",         "age": 27}, "Employee"),
]
g.upsert_nodes_batch(nodes_to_update)

# Upsert multiple edges
edges_to_update = [
    ("emp_4", "dept_1", {"since": 2023}, "WORKS_IN"),
]
g.upsert_edges_batch(edges_to_update)
```

Each tuple in `upsert_nodes_batch` is `(node_id, properties, label)`. Each tuple in `upsert_edges_batch` is `(source_id, target_id, properties, rel_type)`.

## Performance

For measured rates of bulk insert and of one `CREATE` per call, see [Performance Characteristics](../../explanation/performance/#bulk-insert).

Bulk insert is fast for these reasons:

1. It writes all rows of a call in a single SQLite transaction.
2. It bypasses the Cypher parser entirely.
3. It uses the `id_map`, so it does not look up the source and target node of each edge.

## Complete Example: Importing a CSV

This example imports a CSV of employees and a CSV of manager relationships:

```python
import csv
from graphqlite import Graph

g = Graph("hr.db")

# --- Load employees.csv ---
# Columns: id, name, department, age, salary
nodes = []
dept_set = set()
with open("employees.csv") as f:
    for row in csv.DictReader(f):
        nodes.append((
            row["id"],
            {
                "name":       row["name"],
                "department": row["department"],
                "age":        int(row["age"]),
                "salary":     float(row["salary"]),
            },
            "Employee",
        ))
        dept_set.add(row["department"])

print(f"Loading {len(nodes)} employees ...")
id_map = g.insert_nodes_bulk(nodes)

# --- Load department nodes (deduplicated from employee data) ---
dept_nodes = [
    (f"dept_{d}", {"name": d}, "Department")
    for d in dept_set
]
dept_id_map = g.insert_nodes_bulk(dept_nodes)

# Combine id_maps for edge resolution
full_id_map = {**id_map, **dept_id_map}

# Add WORKS_IN edges from employees to departments
dept_edges = [
    (ext_id, f"dept_{props['department']}", {}, "WORKS_IN")
    for ext_id, props, _label in nodes
]
g.insert_edges_bulk(dept_edges, full_id_map)

# --- Load managers.csv ---
# Columns: employee_id, manager_id
edges = []
with open("managers.csv") as f:
    for row in csv.DictReader(f):
        edges.append((
            row["manager_id"],
            row["employee_id"],
            {},
            "MANAGES",
        ))

print(f"Loading {len(edges)} manager relationships ...")
g.insert_edges_bulk(edges, id_map)

print(g.stats())

# Query to verify
results = g.query("""
    MATCH (mgr:Employee)-[:MANAGES]->(emp:Employee)
    RETURN mgr.name AS manager, emp.name AS report
    ORDER BY mgr.name, emp.name
    LIMIT 10
""")
for row in results:
    print(f"  {row['manager']} manages {row['report']}")
```

## Rust Bulk Import

The Rust `Graph` API has the same bulk methods:

```rust
use graphqlite::{Graph, PropertyValue as P};

fn main() -> graphqlite::Result<()> {
    let g = Graph::open("company.db")?;

    // Bulk insert nodes. A string is stored as text; pass numbers as numbers.
    let nodes = vec![
        ("emp_1", vec![("name", P::from("Alice")), ("role", P::from("engineer")), ("age", P::from(30))], "Employee"),
        ("emp_2", vec![("name", P::from("Bob")),   ("role", P::from("manager")),  ("age", P::from(40))], "Employee"),
        ("emp_3", vec![("name", P::from("Carol")), ("role", P::from("engineer")), ("age", P::from(28))], "Employee"),
    ];
    let id_map = g.insert_nodes_bulk(nodes)?;

    // Bulk insert edges
    let edges = vec![
        ("emp_2", "emp_1", vec![("since", 2020)], "MANAGES"),
        ("emp_2", "emp_3", vec![("since", 2021)], "MANAGES"),
    ];
    g.insert_edges_bulk(edges, &id_map)?;

    let stats = g.stats()?;
    println!("Nodes: {}, Edges: {}", stats.node_count, stats.edge_count);

    // Verify
    let results = g.query("MATCH (m:Employee)-[:MANAGES]->(e:Employee) RETURN m.name, e.name")?;
    for row in &results {
        println!(
            "{} manages {}",
            row.get::<String>("m.name")?,
            row.get::<String>("e.name")?
        );
    }

    Ok(())
}
```

The Rust API also has `insert_graph_bulk`, `resolve_node_ids`, `upsert_nodes_batch` and `upsert_edges_batch`.

## Tips

* **Do not call bulk methods in an open transaction.** Each bulk call starts its own transaction. If a transaction is already open, the call fails with `cannot start a transaction within a transaction`.

* **Validate before you insert.** Before you call `insert_nodes_bulk`, make sure that all edge source/target IDs exist in your node list. A missing ID makes `insert_edges_bulk` fail and roll back its edges. The nodes from the earlier call stay in the database.

* **Reload the graph cache.** If you will run algorithms immediately after a bulk import, reload the cache first:

  ```python
  g.insert_graph_bulk(nodes, edges)
  g.reload_graph()
  results = g.pagerank()
  ```
