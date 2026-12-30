---
title: Database Schema Reference
slug: 1.1.0/reference/database-schema
---

GraphQLite uses an Entity-Attribute-Value (EAV) schema stored in plain SQLite tables. Extension initialization creates all tables with `CREATE TABLE IF NOT EXISTS`, so it is safe to run it multiple times.

***

## Core Tables

### `nodes`

Stores graph nodes. Each node has an auto-assigned integer primary key.

```sql
CREATE TABLE IF NOT EXISTS nodes (
  id INTEGER PRIMARY KEY AUTOINCREMENT
);
```

| Column | Type | Description |
|--------|------|-------------|
| `id` | INTEGER PK | Internal node identifier, auto-incremented |

User-facing node IDs (strings) are stored as text properties, and the higher-level API looks them up. All join operations use the internal `id`.

***

### `edges`

Stores directed graph edges.

```sql
CREATE TABLE IF NOT EXISTS edges (
  id        INTEGER PRIMARY KEY AUTOINCREMENT,
  source_id INTEGER NOT NULL REFERENCES nodes(id) ON DELETE CASCADE,
  target_id INTEGER NOT NULL REFERENCES nodes(id) ON DELETE CASCADE,
  type      TEXT NOT NULL
);
```

| Column | Type | Description |
|--------|------|-------------|
| `id` | INTEGER PK | Internal edge identifier |
| `source_id` | INTEGER FK → `nodes.id` | Source node, cascades on delete |
| `target_id` | INTEGER FK → `nodes.id` | Target node, cascades on delete |
| `type` | TEXT | Relationship type (for example `"KNOWS"`) |

***

### `node_labels`

This table maps nodes to their labels. A node may have multiple labels.

```sql
CREATE TABLE IF NOT EXISTS node_labels (
  node_id INTEGER NOT NULL REFERENCES nodes(id) ON DELETE CASCADE,
  label   TEXT NOT NULL,
  PRIMARY KEY (node_id, label)
);
```

| Column | Type | Description |
|--------|------|-------------|
| `node_id` | INTEGER FK → `nodes.id` | References `nodes.id`, cascades on delete |
| `label` | TEXT | Label string (for example `"Person"`) |

The composite primary key `(node_id, label)` enforces uniqueness.

***

### `property_keys`

This is a normalized lookup table for property key names. All node and edge property tables share it.

```sql
CREATE TABLE IF NOT EXISTS property_keys (
  id  INTEGER PRIMARY KEY AUTOINCREMENT,
  key TEXT UNIQUE NOT NULL
);
```

| Column | Type | Description |
|--------|------|-------------|
| `id` | INTEGER PK | Numeric key identifier |
| `key` | TEXT UNIQUE | Property name string (for example `"name"`, `"age"`) |

All property value tables reference `property_keys.id`. They do not store key strings directly. An in-memory hash-map cache (`property_key_cache`) avoids repeated lookups during query execution.

***

## Node Property Tables

There is one table per Cypher type. A property is stored in exactly one table. The value type at write time determines the table.

### `node_props_int`

```sql
CREATE TABLE IF NOT EXISTS node_props_int (
  node_id INTEGER NOT NULL REFERENCES nodes(id) ON DELETE CASCADE,
  key_id  INTEGER NOT NULL REFERENCES property_keys(id),
  value   INTEGER NOT NULL,
  PRIMARY KEY (node_id, key_id)
);
```

### `node_props_real`

```sql
CREATE TABLE IF NOT EXISTS node_props_real (
  node_id INTEGER NOT NULL REFERENCES nodes(id) ON DELETE CASCADE,
  key_id  INTEGER NOT NULL REFERENCES property_keys(id),
  value   REAL NOT NULL,
  PRIMARY KEY (node_id, key_id)
);
```

### `node_props_text`

```sql
CREATE TABLE IF NOT EXISTS node_props_text (
  node_id INTEGER NOT NULL REFERENCES nodes(id) ON DELETE CASCADE,
  key_id  INTEGER NOT NULL REFERENCES property_keys(id),
  value   TEXT NOT NULL,
  PRIMARY KEY (node_id, key_id)
);
```

### `node_props_bool`

```sql
CREATE TABLE IF NOT EXISTS node_props_bool (
  node_id INTEGER NOT NULL REFERENCES nodes(id) ON DELETE CASCADE,
  key_id  INTEGER NOT NULL REFERENCES property_keys(id),
  value   INTEGER NOT NULL CHECK (value IN (0, 1)),
  PRIMARY KEY (node_id, key_id)
);
```

This table stores `0` (false) or `1` (true). The `CHECK` constraint enforces this.

### `node_props_json`

```sql
CREATE TABLE IF NOT EXISTS node_props_json (
  node_id INTEGER NOT NULL REFERENCES nodes(id) ON DELETE CASCADE,
  key_id  INTEGER NOT NULL REFERENCES property_keys(id),
  value   TEXT NOT NULL CHECK (json_valid(value)),
  PRIMARY KEY (node_id, key_id)
);
```

This table stores JSON objects and arrays as text. The `CHECK` constraint uses SQLite's `json_valid()` to enforce valid JSON.

***

## Edge Property Tables

These tables have the same structure as the node property tables, but with `edge_id` instead of `node_id`.

### `edge_props_int`

```sql
CREATE TABLE IF NOT EXISTS edge_props_int (
  edge_id INTEGER NOT NULL REFERENCES edges(id) ON DELETE CASCADE,
  key_id  INTEGER NOT NULL REFERENCES property_keys(id),
  value   INTEGER NOT NULL,
  PRIMARY KEY (edge_id, key_id)
);
```

### `edge_props_real`

```sql
CREATE TABLE IF NOT EXISTS edge_props_real (
  edge_id INTEGER NOT NULL REFERENCES edges(id) ON DELETE CASCADE,
  key_id  INTEGER NOT NULL REFERENCES property_keys(id),
  value   REAL NOT NULL,
  PRIMARY KEY (edge_id, key_id)
);
```

### `edge_props_text`

```sql
CREATE TABLE IF NOT EXISTS edge_props_text (
  edge_id INTEGER NOT NULL REFERENCES edges(id) ON DELETE CASCADE,
  key_id  INTEGER NOT NULL REFERENCES property_keys(id),
  value   TEXT NOT NULL,
  PRIMARY KEY (edge_id, key_id)
);
```

### `edge_props_bool`

```sql
CREATE TABLE IF NOT EXISTS edge_props_bool (
  edge_id INTEGER NOT NULL REFERENCES edges(id) ON DELETE CASCADE,
  key_id  INTEGER NOT NULL REFERENCES property_keys(id),
  value   INTEGER NOT NULL CHECK (value IN (0, 1)),
  PRIMARY KEY (edge_id, key_id)
);
```

### `edge_props_json`

```sql
CREATE TABLE IF NOT EXISTS edge_props_json (
  edge_id INTEGER NOT NULL REFERENCES edges(id) ON DELETE CASCADE,
  key_id  INTEGER NOT NULL REFERENCES property_keys(id),
  value   TEXT NOT NULL CHECK (json_valid(value)),
  PRIMARY KEY (edge_id, key_id)
);
```

***

## Schema Objects

### `graphqlite_schema_objects`

```sql
CREATE TABLE IF NOT EXISTS graphqlite_schema_objects (
  name       TEXT PRIMARY KEY,
  kind       TEXT NOT NULL,   -- index | constraint
  type       TEXT NOT NULL,   -- RANGE | UNIQUE | NOT_NULL
  label      TEXT NOT NULL,
  properties TEXT NOT NULL    -- JSON list of property names
);
```

The first `CREATE INDEX` or `CREATE CONSTRAINT` makes this table. It holds the indexes and constraints of the Cypher schema statements. An index row is a record only. A constraint row is checked after each write query.

***

## Indexes

All indexes use `CREATE INDEX IF NOT EXISTS`.

### Edge traversal indexes

```sql
CREATE INDEX IF NOT EXISTS idx_edges_source ON edges(source_id, type);
CREATE INDEX IF NOT EXISTS idx_edges_target ON edges(target_id, type);
CREATE INDEX IF NOT EXISTS idx_edges_type   ON edges(type);
```

* `idx_edges_source`: supports outgoing edge lookups and type-filtered traversals.
* `idx_edges_target`: supports incoming edge lookups and type-filtered traversals.
* `idx_edges_type`: supports edge type scans (for example `MATCH ()-[:TYPE]-()`).

### Label index

```sql
CREATE INDEX IF NOT EXISTS idx_node_labels_label ON node_labels(label, node_id);
```

This index supports label-filtered `MATCH` patterns (for example `MATCH (n:Person)`).

### Property key index

```sql
CREATE INDEX IF NOT EXISTS idx_property_keys_key ON property_keys(key);
```

This index makes property key lookups by name faster when the in-memory cache is empty.

### Node property indexes

```sql
CREATE INDEX IF NOT EXISTS idx_node_props_int_key_value  ON node_props_int(key_id, value, node_id);
CREATE INDEX IF NOT EXISTS idx_node_props_text_key_value ON node_props_text(key_id, value, node_id);
CREATE INDEX IF NOT EXISTS idx_node_props_real_key_value ON node_props_real(key_id, value, node_id);
CREATE INDEX IF NOT EXISTS idx_node_props_bool_key_value ON node_props_bool(key_id, value, node_id);
CREATE INDEX IF NOT EXISTS idx_node_props_json_key_value ON node_props_json(key_id, node_id);
```

These are covering indexes for `WHERE` predicates on node properties. The `(key_id, value, node_id)` order supports equality and range filters without a table scan.

The JSON index omits `value`, because JSON columns are not range-indexed. It indexes `(key_id, node_id)` for existence checks.

### Edge property indexes

```sql
CREATE INDEX IF NOT EXISTS idx_edge_props_int_key_value  ON edge_props_int(key_id, value, edge_id);
CREATE INDEX IF NOT EXISTS idx_edge_props_text_key_value ON edge_props_text(key_id, value, edge_id);
CREATE INDEX IF NOT EXISTS idx_edge_props_real_key_value ON edge_props_real(key_id, value, edge_id);
CREATE INDEX IF NOT EXISTS idx_edge_props_bool_key_value ON edge_props_bool(key_id, value, edge_id);
CREATE INDEX IF NOT EXISTS idx_edge_props_json_key_value ON edge_props_json(key_id, edge_id);
```

These indexes have the same structure as the node property indexes.

***

## Property Type Inference Rules

When a Cypher write operation stores a property value, GraphQLite infers the type from the value. The type determines which table receives the row.

| Condition | Table |
|-----------|-------|
| Value is a Cypher integer literal or Python `int` | `*_props_int` |
| Value is a Cypher float literal or Python `float` | `*_props_real` |
| Value is the Cypher literal `true` or `false`, or Python `bool` | `*_props_bool` |
| Value is a Cypher list or map, or a Python `list` or `dict` | `*_props_json` |
| All other values | `*_props_text` |

A property key may appear in only one type table per entity at a time. If you update a property with a value of a different type, GraphQLite removes the old row and inserts a row into the new table.

***

## Property Key Cache

The `property_key_cache` is an in-process hash map (djb2 hash, chained buckets) that caches `property_key.id` lookups by key string. It is created per connection during `cypher_executor_create()` and freed when the connection closes. The cache avoids a `SELECT id FROM property_keys WHERE key = ?` round-trip for each property access during query execution.

***

## Cascade Delete Behavior

All `REFERENCES nodes(id)` and `REFERENCES edges(id)` foreign keys include `ON DELETE CASCADE`. When SQLite enforces foreign keys, this has two effects:

* If you delete a row from `nodes`, SQLite automatically removes all rows in `node_labels`, `node_props_*`, and all `edges` that reference it.
* If you delete a row from `edges`, SQLite automatically removes all rows in `edge_props_*` that reference it.

SQLite does not enforce foreign keys by default, and the extension does not change this setting. Before you delete rows with SQL, run `PRAGMA foreign_keys = ON;` on the connection. Without it, the related rows stay in the tables. The `gqlite` CLI enables this setting for its own connection.

The Cypher `DELETE` and `DETACH DELETE` clauses do not need this setting. They remove the related rows themselves.

***

## Summary Table List

| Table | Rows represent |
|-------|---------------|
| `nodes` | Graph nodes |
| `edges` | Graph edges (directed) |
| `node_labels` | Node-to-label assignments |
| `property_keys` | Property name registry |
| `node_props_int` | Integer node properties |
| `node_props_real` | Float node properties |
| `node_props_text` | String node properties |
| `node_props_bool` | Boolean node properties |
| `node_props_json` | JSON object/array node properties |
| `edge_props_int` | Integer edge properties |
| `edge_props_real` | Float edge properties |
| `edge_props_text` | String edge properties |
| `edge_props_bool` | Boolean edge properties |
| `edge_props_json` | JSON object/array edge properties |
