---
title: Storage Model
slug: 1.1.0/explanation/storage-model
---

GraphQLite stores property graphs in SQLite using an Entity-Attribute-Value (EAV) schema. This document explains the reasons for that design, the structure of the tables, and the trade-offs in practice.

## Why EAV?

A property graph has two requirements that do not fit standard relational design:

1. **Schema flexibility.** Different nodes can have completely different properties. A `Person` node might have `name`, `age`, and `email`. A `Document` node might have `title`, `content`, and `created_at`. You cannot know the full set of property names at schema creation time.

2. **Type heterogeneity.** A property named `score` might be an integer on one node and a float on another. Cypher does not enforce types on property keys.

Three storage strategies are common:

| Strategy | Approach | Problem |
|---|---|---|
| Fixed schema | One table per node type | Requires a schema migration for every new property, and is hard to query across types |
| JSON blob | Single `properties TEXT` column | No index support on property values, so comparisons require full-table scans |
| EAV | Separate row per property | Flexible schema, indexable values, but more joins per query |

GraphQLite uses EAV. This trades query complexity (more JOIN operations per Cypher query) for schema flexibility and efficient indexed lookups on property values.

## Table Structure

### Core Tables

**`nodes`** is intentionally minimal:

```sql
CREATE TABLE nodes (
  id INTEGER PRIMARY KEY AUTOINCREMENT
);
```

A node is only an identity. All semantic content is in the label and property tables. This keeps the core table compact, and the autoincrement sequence is a reliable surrogate key.

**`edges`** carries connectivity and type:

```sql
CREATE TABLE edges (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  source_id INTEGER NOT NULL REFERENCES nodes(id) ON DELETE CASCADE,
  target_id INTEGER NOT NULL REFERENCES nodes(id) ON DELETE CASCADE,
  type TEXT NOT NULL
);
```

The relationship type (`KNOWS`, `FOLLOWS`, `WORKS_AT`, and so on) is stored inline because it is always present and is the primary filter in a graph traversal. In Cypher, `DETACH DELETE` removes a node and all its incident edges. In SQL, the `ON DELETE CASCADE` constraints do the same, but only after you run `PRAGMA foreign_keys = ON;` on the connection. The extension does not enable this setting.

**`node_labels`** is a many-to-many table between nodes and labels:

```sql
CREATE TABLE node_labels (
  node_id INTEGER NOT NULL REFERENCES nodes(id) ON DELETE CASCADE,
  label TEXT NOT NULL,
  PRIMARY KEY (node_id, label)
);
```

A node can have multiple labels (for example, `Person` and `Employee`). The composite primary key prevents duplicate labels. It also finds the labels of a node. To find the nodes that have a label, GraphQLite uses the index `idx_node_labels_label`.

**`property_keys`** is a normalisation table:

```sql
CREATE TABLE property_keys (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  key TEXT UNIQUE NOT NULL
);
```

GraphQLite does not store the property key string (for example, `"name"`) in every property row. It stores an integer `key_id` and looks up the string once. This reduces storage for graphs in which many nodes share the same property names. It also makes the property key cache possible (see below).

### Property Tables

There are ten property tables in total: five for nodes and five for edges. They follow the same pattern:

```sql
-- Node properties, integer values
CREATE TABLE node_props_int (
  node_id INTEGER NOT NULL REFERENCES nodes(id) ON DELETE CASCADE,
  key_id  INTEGER NOT NULL REFERENCES property_keys(id),
  value   INTEGER NOT NULL,
  PRIMARY KEY (node_id, key_id)
);

-- Node properties, text values
CREATE TABLE node_props_text (
  node_id INTEGER NOT NULL REFERENCES nodes(id) ON DELETE CASCADE,
  key_id  INTEGER NOT NULL REFERENCES property_keys(id),
  value   TEXT NOT NULL,
  PRIMARY KEY (node_id, key_id)
);

-- node_props_real, node_props_bool, node_props_json follow the same shape
-- edge_props_int, edge_props_text, edge_props_real, edge_props_bool, edge_props_json likewise
```

Booleans are stored as `INTEGER CHECK (value IN (0, 1))` because SQLite has no native boolean type. JSON values are stored as `TEXT CHECK (json_valid(value))`. The constraint ensures that the stored bytes are parseable JSON.

## Why Separate Tables per Type?

The type-per-table design can seem verbose. Why not use a single `node_props` table with a `type` discriminator column?

**Efficient indexes.** SQLite's B-tree indexes work best when a column contains values of a single type. An index on `node_props_int(key_id, value, node_id)` allows the query planner to use a range scan when evaluating `a.age > 30`. If integers and strings were mixed in one column, comparisons would degrade to text comparisons. This would change the semantics with no warning.

**No type coercion surprises.** SQLite has flexible type affinity. If `42` were stored as text and later compared to the integer `42`, the query would need a careful `CAST`. With each type in a separate table, the affinity of the column is unambiguous.

**COALESCE fan-out.** The transformer generates a `COALESCE(...)` that tries each type table in sequence and returns the first non-null result. This works correctly because a given `(node_id, key_id)` pair can exist in at most one type table. A property cannot be an integer and a string at the same time.

## Property Type Inference

When Cypher writes a property, GraphQLite infers the type from the value:

| Value | Table |
|---|---|
| Integer literal (`42`) | `node_props_int` |
| Float literal (`3.14`) | `node_props_real` |
| `true` / `false` | `node_props_bool` |
| JSON object or array | `node_props_json` |
| Everything else | `node_props_text` |

Python's `bool` type is checked before `int` (because `bool` is a subclass of `int` in Python), so `True` goes to `_bool`, not to `_int`.

A computed value (`SET n.x = n.y + 1`, `SET n.b = n.y > 2`) goes to the table of its type at run time, not to `_text`.

## How a Value Keeps Its Type in Results

SQLite has no boolean or list type. In the SQL that GraphQLite generates, a boolean is the text `'true'` / `'false'`, and a list or map is JSON text. Each one is marked with an SQLite *subtype*. SQLite drops subtypes at a CTE boundary (`WITH`, `UNWIND`) and in its sorter (`ORDER BY`, `DISTINCT`, grouping). Two mechanisms make sure that the string `'true'` does not come back as a boolean, or `'[1]'` as a list:

* Each projected value of a `WITH` or `UNWIND` CTE has a type tag column next to it (`x__gqlt`: `'bool'`, `'json'` or `'text'`). A read of the variable puts the subtype back.
* `RETURN` adds a hidden tag column per item when a sorter or a CTE is in the way. The result reader applies it and drops the column.

Integers and floats keep their SQLite type everywhere and need no tag.

## Property Key Cache

Every property read or write needs the key's integer ID from `property_keys`. Without a cache, a simple `MATCH (n) RETURN n.name, n.age` would issue two `SELECT id FROM property_keys WHERE key = ?` queries per result row. This becomes expensive when a query returns thousands of rows.

The schema manager maintains a hash table of 1024 slots using the djb2 algorithm:

```c
static unsigned long hash_string(const char *str) {
    unsigned long hash = 5381;
    int c;
    while ((c = *str++)) {
        hash = ((hash << 5) + hash) + c;  // hash * 33 + c
    }
    return hash;
}
```

Each slot holds a `property_key_entry` with the string and its integer ID. On a cache hit, no SQL is issued. On a miss, the key is looked up (or inserted) and the result is stored in the cache.

1024 slots is enough to cover most graphs without collision chains. A graph with 50 distinct property keys has a load factor under 5%, so nearly every lookup resolves in O(1) without a collision. The cache is per-executor, and therefore per-connection. If there are multiple connections to the same database file, each one has its own independent cache.

## How Property Access Translates to SQL

Consider `RETURN a.age` where `a` is a node. The full translation has these steps:

1. **Parser** produces an `AST_NODE_PROPERTY` node with `expr = identifier("a")` and `property_name = "age"`.
2. **`transform_property_access()`** checks whether the context is a comparison (`WHERE a.age > 30`) or a projection (`RETURN a.age`). This is important for booleans and JSON values: a projection marks them, so that they keep their type in the result.
3. The transformer emits a `COALESCE(...)` of correlated subqueries, one for each of the five type tables:

```sql
COALESCE(
  (SELECT npt.value
   FROM node_props_text npt
   JOIN property_keys pk ON npt.key_id = pk.id
   WHERE npt.node_id = a.id AND pk.key = 'age'),
  (SELECT npi.value
   FROM node_props_int npi
   JOIN property_keys pk ON npi.key_id = pk.id
   WHERE npi.node_id = a.id AND pk.key = 'age'),
  (SELECT npr.value
   FROM node_props_real npr
   JOIN property_keys pk ON npr.key_id = pk.id
   WHERE npr.node_id = a.id AND pk.key = 'age'),
  _gql_bool_str((SELECT npb.value
   FROM node_props_bool npb
   JOIN property_keys pk ON npb.key_id = pk.id
   WHERE npb.node_id = a.id AND pk.key = 'age')),
  json((SELECT npj.value
   FROM node_props_json npj
   JOIN property_keys pk ON npj.key_id = pk.id
   WHERE npj.node_id = a.id AND pk.key = 'age'))
)
```

4. **SQLite executes** these subqueries. The primary key of each property table is `(node_id, key_id)`, and `property_keys` has an index on `key`. Therefore the join between `property_keys` and the property table uses index lookups. SQLite evaluates the COALESCE branches lazily: when a branch returns a non-null value, SQLite skips the rest.

As a result, each type table that SQLite reads costs two index lookups, one for the key ID and one for the value. The text table comes first, so a text property needs one table. An integer property needs two tables, and a missing property needs all five.

## JSON and Nested Property Storage

Properties whose values are JSON objects or arrays are stored in `node_props_json` (or `edge_props_json`). The `CHECK (json_valid(value))` constraint on those tables ensures that only valid JSON is stored.

The transformer handles nested access, for example `n.metadata.city`. The base of a property access can itself be a property access (that is, the AST has `AST_NODE_PROPERTY` nested inside another `AST_NODE_PROPERTY`). In this case, `transform_property_access()` puts a helper function around the inner property read:

```sql
_gql_dyn_prop(
  COALESCE(...),   -- the read of 'metadata'
  'city'
)
```

SQLite reads `metadata` from `node_props_json` as a JSON text value, and the helper function then gets the nested value from it. Deeper nesting (`n.a.b.c`) produces nested calls.

String-keyed subscripts such as `n['metadata']` are normalised at transform time, so that they behave the same as `n.metadata`. The `AST_NODE_SUBSCRIPT` case in `transform_expression()` checks whether the key is a string literal. If it is, the transformer converts the subscript to a property access before it generates SQL.

## Index Strategy

GraphQLite creates the following indexes at schema initialisation time:

| Index | Columns | Purpose |
|---|---|---|
| `idx_edges_source` | `edges(source_id, type)` | Outgoing traversal with type filter |
| `idx_edges_target` | `edges(target_id, type)` | Incoming traversal with type filter |
| `idx_edges_type` | `edges(type)` | Full-graph type scans |
| `idx_node_labels_label` | `node_labels(label, node_id)` | Label-to-node lookup |
| `idx_property_keys_key` | `property_keys(key)` | Key name to ID lookup |
| `idx_node_props_int_key_value` | `node_props_int(key_id, value, node_id)` | Covered index for int property filters |
| `idx_node_props_text_key_value` | `node_props_text(key_id, value, node_id)` | Covered index for text property filters |
| `idx_node_props_real_key_value` | `node_props_real(key_id, value, node_id)` | Covered index for real property filters |
| `idx_node_props_bool_key_value` | `node_props_bool(key_id, value, node_id)` | Covered index for bool property filters |
| `idx_node_props_json_key_value` | `node_props_json(key_id, node_id)` | JSON key scans (value omitted because it is not comparable) |
| *(same pattern for edge_props\_\*)* | | |

The property indexes use a **covering index** pattern: `(key_id, value, node_id)`. When SQLite evaluates `WHERE a.age = 42`, it can do the entire lookup from the index and does not read the table heap. `key_id` selects the correct property, `value` satisfies the predicate, and `node_id` is the output that joins back to the nodes table.

The JSON index omits the value because JSON blobs are not comparable as a unit. GraphQLite reads individual JSON paths at query time.

## Trade-offs

**Read performance.** A simple `MATCH (n:Person) RETURN n.name` requires a label scan with `idx_node_labels_label` plus one correlated subquery per returned property per row. For small graphs (under 100K nodes), this is fast. As the result set grows, the correlated subqueries become the bottleneck. The optimizer cannot always convert them into a join, but covering indexes reduce this cost significantly.

**Write overhead.** Creating a single node with three properties requires:

* 1 insert into `nodes`
* 1 insert into `node_labels`
* Up to 3 inserts into `property_keys` (or cache hits)
* 3 inserts into the appropriate `node_props_*` tables

That is 7 or more inserts per node. For bulk loading, the Python and Rust bindings provide the `insert_nodes_bulk()` and `insert_edges_bulk()` methods. These bypass the Cypher parser and use direct SQL within a single `BEGIN IMMEDIATE` transaction. On disk this is about 50 to 90 times faster than one `CREATE` per call through `cypher()`. See [Performance Characteristics](../performance/).

**Schema flexibility.** New properties on existing nodes need no migration. You can add `email` to an existing `Person` node that has `name` and `age`, with no schema change. This is a significant advantage for data models that change.

**Query complexity.** The generated SQL is verbose, even for simple Cypher queries. This makes the `EXPLAIN` prefix useful: `EXPLAIN MATCH (a)-[:KNOWS]->(b) RETURN b.name` returns the generated SQL, so you can see exactly what SQLite will execute.
