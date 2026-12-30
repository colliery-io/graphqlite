---
title: Cypher Clauses
slug: 1.1.0/reference/cypher-clauses
---

## MATCH

**Syntax**

```
MATCH pattern [WHERE condition]
```

`MATCH` reads the nodes and relationships that match the given pattern, and binds variables to the matched entities. Multiple comma-separated patterns in one `MATCH` form a cross-product constrained by shared variables. A `WHERE` clause immediately after `MATCH` filters before subsequent clauses are joined.

A node or relationship pattern can hold its own `WHERE`. It has the same effect as that predicate in the `WHERE` of the clause. This form is also valid in `EXISTS { }`, `COUNT { }` and pattern comprehensions. It is not valid in `CREATE` or `MERGE`.

**Pattern forms**

| Pattern | Example |
|---------|---------|
| Node | `(n:Label)` |
| Relationship | `(a)-[r:TYPE]->(b)` |
| Undirected relationship | `(a)-[r:TYPE]-(b)` |
| Variable-length | `(a)-[*1..3]->(b)` |
| Named path | `p = (a)-[*]->(b)` |
| Multiple labels | `(n:Person:Employee)` |
| Property filter | `(n:Person {name: 'Alice'})` |
| Predicate in a pattern | `(n:Person WHERE n.age > 30)`, `(a)-[r WHERE r.since > 2020]->(b)` |

**Examples**

```cypher
MATCH (n:Person) RETURN n.name
```

```cypher
MATCH (a:Person)-[:KNOWS]->(b:Person)
WHERE a.name = 'Alice'
RETURN b.name
```

```cypher
MATCH p = (a)-[*1..3]->(b)
RETURN nodes(p)
```

***

## OPTIONAL MATCH

**Syntax**

```
OPTIONAL MATCH pattern [WHERE condition]
```

`OPTIONAL MATCH` is a left outer join. It keeps the rows from preceding clauses even when no match exists. Unmatched variables are bound to `null`.

**Example**

```cypher
MATCH (n:Person)
OPTIONAL MATCH (n)-[:HAS_PET]->(p:Pet)
RETURN n.name, p.name
```

***

## CREATE

**Syntax**

```
CREATE pattern
```

`CREATE` creates nodes, relationships, or both. Variables introduced in `CREATE` are available in subsequent clauses.

**Examples**

```cypher
CREATE (n:Person {name: 'Alice', age: 30})
```

```cypher
MATCH (a:Person {name: 'Alice'}), (b:Person {name: 'Bob'})
CREATE (a)-[:KNOWS {since: 2020}]->(b)
```

***

## MERGE

**Syntax**

```
MERGE pattern
[ON CREATE SET assignment [, assignment ...]]
[ON MATCH SET assignment [, assignment ...]]
```

`MERGE` matches the pattern, or creates it if no match exists. `ON CREATE SET` executes only on creation. `ON MATCH SET` executes only when the pattern already exists. Both subclauses are optional and independent.

**Examples**

```cypher
MERGE (n:Person {name: 'Alice'})
ON CREATE SET n.created = datetime()
ON MATCH SET n.updated = datetime()
```

```cypher
MERGE (a:Person {name: 'Bob'})-[:KNOWS]->(b:Person {name: 'Carol'})
```

***

## SET

**Syntax**

```
SET item [, item ...]
```

**Assignment forms**

| Form | Behavior |
|------|----------|
| `n.prop = expr` | Set or overwrite one property |
| `n = {map}` | Replace all properties with the map (unlisted properties are removed) |
| `n += {map}` | Merge the map into existing properties (unlisted properties are kept) |
| `n:Label` | Add a label to a node |

**Examples**

```cypher
MATCH (n:Person {name: 'Alice'}) SET n.age = 31
```

```cypher
MATCH (n:Person {name: 'Alice'}) SET n = {name: 'Alice', age: 31}
```

```cypher
MATCH (n:Person {name: 'Alice'}) SET n += {age: 31, city: 'NYC'}
```

```cypher
MATCH (n:Person {name: 'Alice'}) SET n:Employee
```

***

## REMOVE

**Syntax**

```
REMOVE item [, item ...]
```

**Item forms**

| Form | Behavior |
|------|----------|
| `n.prop` | Delete a property from a node or relationship |
| `n:Label` | Remove a label from a node |

**Examples**

```cypher
MATCH (n:Person {name: 'Alice'}) REMOVE n.age
```

```cypher
MATCH (n:Employee) REMOVE n:Employee
```

***

## DELETE

**Syntax**

```
DELETE expr [, expr ...]
```

`DELETE` deletes nodes or relationships. If you try to delete a node that still has relationships, the query raises an error. To delete the relationships too, use `DETACH DELETE`.

**Examples**

```cypher
MATCH (n:Temp) DELETE n
```

```cypher
MATCH (a)-[r:OLD]->(b) DELETE r
```

***

## DETACH DELETE

**Syntax**

```
DETACH DELETE expr [, expr ...]
```

`DETACH DELETE` deletes a node and all its incident relationships in one operation.

**Example**

```cypher
MATCH (n:Person {name: 'Alice'}) DETACH DELETE n
```

***

## RETURN

**Syntax**

```
RETURN [DISTINCT] expr [AS alias] [, ...]
[ORDER BY expr [ASC|DESC] [, ...]]
[SKIP expr]
[LIMIT expr]
```

`RETURN` projects query results into the result set. `*` expands to all in-scope variables.

**Modifiers**

| Modifier | Description |
|----------|-------------|
| `DISTINCT` | Remove duplicate rows from output |
| `AS alias` | Assign a column name |
| `ORDER BY expr [ASC\|DESC]` | Sort (the default direction is `ASC`) |
| `SKIP n` | Skip the first `n` rows |
| `LIMIT n` | Return at most `n` rows |
| `*` | Return all variables in scope |

**Examples**

```cypher
MATCH (n:Person)
RETURN n.name AS name, n.age
ORDER BY n.age DESC
LIMIT 10
```

```cypher
MATCH (n:Person) RETURN DISTINCT n.city
```

```cypher
MATCH (n) RETURN *
```

***

## WITH

**Syntax**

```
WITH [DISTINCT] expr [AS alias] [, ...]
WITH * [, expr AS alias, ...]
[ORDER BY expr [ASC|DESC] [, ...]]
[SKIP expr]
[LIMIT expr]
[WHERE condition]
```

`WITH` passes intermediate results from one query part to the next. Variables not listed in `WITH` go out of scope. Aggregation in `WITH` collapses rows. `WHERE` after `WITH` filters the aggregated result.

`WITH *` keeps every variable in scope. `WITH *, a.v AS x` keeps them and adds `x`. After `CALL { }`, `WITH *, ...` is not supported. Name the variables instead.

**Examples**

```cypher
MATCH (n:Person)-[:KNOWS]->(m)
WITH n, count(m) AS friends
WHERE friends > 3
RETURN n.name, friends
```

```cypher
MATCH (n:Person)
WITH n ORDER BY n.age LIMIT 5
MATCH (n)-[:KNOWS]->(m)
RETURN n.name, m.name
```

***

## WHERE

**Syntax**

```
WHERE condition
```

`WHERE` filters rows. It appears after `MATCH`, `OPTIONAL MATCH`, or `WITH`. It supports all comparison operators, boolean operators, string predicates, `IS NULL`, `IS NOT NULL`, `IN`, and pattern predicates.

**Predicate forms**

| Predicate | Example |
|-----------|---------|
| Comparison | `n.age > 25` |
| String | `n.name STARTS WITH 'Al'` |
| Regex | `n.name =~ 'Al.*'` |
| Null check | `n.email IS NOT NULL` |
| List membership | `n.role IN ['admin', 'mod']` |
| Pattern existence | `(n)-[:KNOWS]->(m)` |
| Negated pattern | `NOT (n)-[:BLOCKED]->(m)` |
| exists\{} | `exists{(n)-[:KNOWS]->(m)}` |

**Examples**

```cypher
MATCH (n:Person)
WHERE n.age > 25 AND n.city = 'NYC'
RETURN n.name
```

```cypher
MATCH (n:Person)
WHERE (n)-[:KNOWS]->(:Person {name: 'Bob'})
RETURN n.name
```

***

## UNWIND

**Syntax**

```
UNWIND expr AS variable
```

`UNWIND` expands a list into one row per element. A `null` list produces zero rows. An empty list produces zero rows.

**Examples**

```cypher
UNWIND [1, 2, 3] AS x RETURN x
```

```cypher
MATCH (n:Person)
UNWIND labels(n) AS lbl
RETURN n.name, lbl
```

***

## FOREACH

**Syntax**

```
FOREACH (variable IN list | update_clause [update_clause ...])
```

`FOREACH` executes mutation clauses (`CREATE`, `MERGE`, `SET`, `REMOVE`, `DELETE`) for each element of a list. Variables introduced inside `FOREACH` are available only in the body. A `FOREACH` can contain a different `FOREACH`.

**Examples**

```cypher
FOREACH (name IN ['Alice', 'Bob', 'Carol'] |
  CREATE (:Person {name: name})
)
```

```cypher
MATCH p = (a:Person)-[:KNOWS*]->(b:Person)
FOREACH (n IN nodes(p) | SET n.visited = true)
```

***

## UNION / UNION ALL

**Syntax**

```
query
UNION [ALL]
query
```

`UNION` combines the results of two queries. Column names and count must match. `UNION` removes duplicate rows. `UNION ALL` keeps all rows, including duplicates.

**Example**

```cypher
MATCH (n:Person) RETURN n.name AS name
UNION
MATCH (n:Company) RETURN n.name AS name
```

`ORDER BY`, `SKIP`, and `LIMIT` belong to the query that they end, not to the full result. To sort or limit the full result, use a `CALL { }` subquery:

```cypher
CALL {
  MATCH (n:Person) RETURN n.name AS name
  UNION
  MATCH (n:Company) RETURN n.name AS name
}
RETURN name ORDER BY name LIMIT 10
```

***

## LOAD CSV

**Syntax**

```
LOAD CSV [WITH HEADERS] FROM 'file:///path/to/file.csv' AS row
[FIELDTERMINATOR char]
```

`LOAD CSV` reads a CSV file (RFC 4180 quoting). With `WITH HEADERS`, each row is a map keyed by the header names. Without it, each row is a list. All values are strings. To convert them, use `toInteger()`, `toFloat()`, or `toBoolean()`. `linenumber()` gives the line of the current row, and `file()` gives the path.

**File access.** `LOAD CSV` reads any file that the process can read. There is no import directory and no setting to disable it. If query text can come from someone else (for example, in an app that passes Cypher through), that person can read files such as `file:///etc/passwd`. Do not pass untrusted Cypher to `cypher()`, or check it for `LOAD CSV` first.

**Example**

```cypher
LOAD CSV WITH HEADERS FROM 'file:///data/people.csv' AS row
CREATE (:Person {name: row.name, age: toInteger(row.age)})
```

***

## CALL procedure

**Syntax**

```
CALL algorithm([args]) [YIELD * | YIELD column [AS alias], ... [WHERE expr]]
```

`CALL` runs a graph algorithm and gives one row for each result. For the algorithms and their columns, see [Graph algorithms](../algorithms/).

**Example**

```cypher
CALL pageRank() YIELD node_id, score
WHERE score > 0.1
RETURN node_id, score ORDER BY score DESC
```

***

## EXPLAIN / PROFILE

**Syntax**

```
EXPLAIN query
PROFILE query
```

`EXPLAIN` gives the route (`Pattern`), the clauses and the generated SQL, and does not run the query. For a query with `MERGE`, the SQL is the lookup that finds the pattern for each row. A `MERGE` line says what happens for a row with no match and for a row with a match.

`PROFILE` runs the query and gives one row with the columns `pattern`, `clauses`, `sql`, `plan` (the SQLite query plan), `rows`, `time_ms` and the write counters.

**Example**

```cypher
PROFILE MATCH (p:Person) WHERE p.age > 30 RETURN p.name
```

***

## CREATE / DROP / SHOW INDEX

**Syntax**

```
CREATE INDEX [name] [IF NOT EXISTS] FOR (n:Label) ON (n.prop, ...)
CREATE INDEX ON :Label(prop, ...)
DROP INDEX name [IF EXISTS]
SHOW [ALL | RANGE] INDEXES
```

GraphQLite already indexes each property, so an index is a record only. GraphQLite accepts the statements so that scripts from other databases run. Relationship indexes are not supported.

***

## CREATE / DROP / SHOW CONSTRAINT

**Syntax**

```
CREATE CONSTRAINT [name] [IF NOT EXISTS] FOR (n:Label) REQUIRE n.prop IS UNIQUE
CREATE CONSTRAINT [name] [IF NOT EXISTS] FOR (n:Label) REQUIRE (n.a, n.b) IS UNIQUE
CREATE CONSTRAINT [name] [IF NOT EXISTS] FOR (n:Label) REQUIRE n.prop IS NOT NULL
DROP CONSTRAINT name [IF EXISTS]
SHOW CONSTRAINTS
```

The old forms `ON (n:Label) ASSERT n.prop IS UNIQUE` and `ASSERT EXISTS (n.prop)` are also accepted. GraphQLite checks the constraints after each write query. A query that breaks a constraint fails with `ConstraintValidationFailed`, and none of its writes stay. A new constraint fails if the data in the graph breaks it. The integer `1` and the float `1.0` are the same value. The string `"1"` is a different value. Relationship constraints are not supported.

**Example**

```cypher
CREATE CONSTRAINT person_email FOR (p:Person) REQUIRE p.email IS UNIQUE
```

***

## FROM (Multi-graph)

**Syntax**

```
MATCH pattern FROM graph_name [WHERE ...]
```

`FROM` is a GraphQLite extension. It comes after the pattern and names an attached SQLite database, not a file path. Before the query, attach the database with SQL: `ATTACH DATABASE 'social.db' AS social;`. The attached database must have the GraphQLite schema.

`FROM` applies only to its own `MATCH`. For more examples, see [Working with Multiple Graphs](../../how-to/multi-graph/).

**Example**

```cypher
MATCH (n:Person) FROM social
WHERE n.age > 30
RETURN n.name
```

***

## Pattern Predicates in WHERE

A pattern used as a boolean expression inside `WHERE` evaluates to `true` if at least one match exists. It supports full pattern syntax, including property filters, relationship type filters, and variable-length paths.

```cypher
WHERE (a)-[:KNOWS]->(b)
WHERE NOT (a)-[:BLOCKED]->(b)
WHERE (a)-[:KNOWS*1..3]->(b)
WHERE exists{(a)-[:KNOWS]->(:Person {active: true})}
```

Pattern predicates can reference variables bound in preceding `MATCH` clauses.
