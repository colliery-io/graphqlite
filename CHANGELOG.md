# Changelog

All notable changes to GraphQLite are documented here. Format loosely follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/); versions follow
[Semantic Versioning](https://semver.org/).

## [Unreleased]

## [1.1.0] — 2026-12-29

Faster lookups and walks, `WHERE` inside a pattern, and corrected answers.
Read "Changed" before you upgrade: some queries that ran before now fail or
give a different result. The openCypher TCK stays at 3880 / 3880. Neo4j's
acceptance features pass 684 of 821 scenarios.

Databases from earlier releases open and read the same
(`angreal test upgrade` checks 0.9.4 to 1.0.0).

### Added

- **`WHERE` inside a pattern:** `(n:Person WHERE n.age > 30)` and
  `(a)-[r WHERE r.w > 1]->(b)`, in `MATCH`, `EXISTS { }`, `COUNT { }`,
  pattern predicates and pattern comprehensions (GQLITE-T-0538).

- **`UNION` inside `COUNT { }` and `EXISTS { }`** (GQLITE-T-0537).
- **A relationship value as the relationship of a pattern:** `WITH
  last(relationships(p)) AS e MATCH (a)-[e]->(b)`, `UNWIND rels AS e MATCH
  (a)-[e]->(b)` bind the pattern to that relationship; they were a
  `VariableTypeConflict` (GQLITE-T-0552).
- **`datetime({epochMillis: …})` and `datetime({epochSeconds: … [,
  nanosecond: …]})`.** The keys were ignored: the result was 1 January of
  the current year (GQLITE-T-0552).

### Changed

Queries that Cypher refuses and GraphQLite ran now fail (GQLITE-T-0539):

- **`CALL { }` body:** a variable that the leading `WITH` did not import is
  `UndefinedVariable` when the query is checked (it failed only when the
  body ran). A map projection `n {.a}` in its `RETURN` has the name `n`.
  `RETURN` items need no alias, as before.
- **`trim()`, `ltrim()`, `rtrim()`, `btrim()` of a number** are a
  `TypeError` (the number was trimmed as its text). Use `toString()` first.
- **`isEmpty()` of a node, a relationship or a path** is an error (it gave
  `false`).
- **List operations over null are null** (GQLITE-T-0557): `[x IN null |
  x]` gave `[]`, and `any()` / `all()` / `none()` / `single()` over null
  gave the answer for an empty list. So `WHERE none(x IN n.missing WHERE
  …)` no longer keeps the row; use `coalesce(…, true)` for the old
  result.
- **`SKIP` / `LIMIT` that read the graph** (`LIMIT size(()-->())`, a
  `reduce()` over a variable) are `NonConstantExpression`.
- **A property value used as a node:** `WITH a.prop AS p MATCH (b)<--(p)` is
  `VariableTypeConflict` (it matched any node).
- **A pattern expression with a new variable** in `RETURN` is
  `UndefinedVariable` (it was `UnexpectedSyntax`).

- **`ORDER BY`, `SKIP` and `LIMIT` after the last branch of a `UNION`** apply
  to that branch, as in Cypher. They applied to the full result. To sort or
  limit the full result, use `CALL { … UNION … } RETURN … ORDER BY …`
  (GQLITE-T-0571).
- **A query that uses an attached graph and the main graph** fails with a
  `MultiGraphError` where it cannot give a correct answer: a write to the
  attached graph, a variable of one graph in a pattern of the other, and a
  property of an attached node in a write clause. Read the property in a
  `WITH` first (GQLITE-T-0568).

### Fixed

- **A second load of the extension on the same connection** made each later
  query fail with "Failed to create cypher executor". It now changes nothing,
  and a graph from `gql_load_graph()` stays loaded. The same error came when
  the application had its own SQL function `reverse()` (GQLITE-T-0573).
- **`MATCH … FROM graph` read some tables of the main graph**
  (GQLITE-T-0568). Labels, aggregates, `EXISTS { }`, paths and other
  expressions of an attached node used the data of the main graph for the
  same id. `SET`, `REMOVE` and `DELETE` changed the main graph.
- **Algorithms with long node ids** (GQLITE-T-0569): the result was cut, or
  was written past the end of a buffer.
- **A string, name or comment larger than 16 KB in a query** was written past
  the end of a buffer of the scanner, and could crash the process
  (GQLITE-T-0572).
- **SQL keywords as names** (GQLITE-T-0570): `RETURN n.v AS to`, `AS cast`,
  `AS into` and others were an SQL syntax error.
- **`ORDER BY`, `SKIP` or `LIMIT` in a branch of a `UNION` that is not the
  last** was an SQL error (GQLITE-T-0571).
- **Variable-length patterns in `WHERE` and `EXISTS { }`** (GQLITE-T-0566).
  `WHERE (a)-[:R*3]->(b)` missed a path that visits a node two times, and an
  undirected walk back to its start. `EXISTS { (a)-[:R*]->(b) WHERE … }`
  ignored its `WHERE`. A pattern that starts at the variable of a list
  comprehension, and `EXISTS { MATCH (a)-[:R*]->(b:Label) }` with `b` from
  the outer query, were errors. The walk now starts at the bound node.
  `(a)-[:R*]->(b)` visits each node one time, so it also ends on a graph with
  many cycles.
- **"parser stack overflow" on SQLite 3.45:** a path pattern inside a list
  comprehension, such as `[x IN nodes(p) | size([q = (x)-->() | q])]`, failed
  on SQLite before 3.46. The SQL for nodes, relationships and pattern
  comprehensions is less nested (GQLITE-T-0564).
- **`make test-functional` ran no file where `/bin/sh` is dash** (Ubuntu) and
  passed. It runs them, and fails when none ran (GQLITE-T-0563).
- **A pattern with its filter on the right end was slow** (GQLITE-T-0560):
  `MATCH (a:P)-[:R]->(b:P {i: 500})` read every `P` and its relationships.
  The match now starts at the end that has a property to look up, or that an
  earlier clause bound. Without an `ORDER BY`, rows can come in another order.
- **Lookups that start a query or a walk** (GQLITE-T-0559): `WHERE n.k = $p`
  uses the property index (only a literal did). A variable-length walk starts
  from the nodes that a `WHERE`, an earlier `MATCH` or a `WITH` gives, not
  from every node with the label.
- **A stored list or map against a parameter** (GQLITE-T-0562):
  `WHERE n.l = $l` compared JSON text, so `[1, 2]` as Python writes it did not
  equal the stored list. It compares the elements. `MATCH (n {l: $l})-[*]->(m)`
  found no start node.
- **Variable-length walks from a few start nodes were slow** (GQLITE-T-0558):
  `MATCH (a:P) WHERE a.i <= 50 MATCH (a)-[:NEXT*1..3]->(b)` on 3,000 nodes
  took 5.3 s and now takes 21 ms. Each step of the walk now looks up the
  next relationships by node (it read every relationship of the type per
  step), and the walk starts only at nodes that have the labels of its start
  node.
- **`OPTIONAL MATCH` gave extra null rows for a partial match:** a
  variable-length pattern with a label, a `WHERE` or a property on its end
  node (`OPTIONAL MATCH (a)-[:R*1..2]->(b:L)`) gave a null row for each
  walk that ended elsewhere, next to the real matches, and the labels of a
  new start node were not applied. Two hops with a label on the end and an
  anonymous middle node gave one null row for each first hop
  (GQLITE-T-0555).
- **A query that starts with `OPTIONAL MATCH` and an incoming
  relationship** (`OPTIONAL MATCH (a)<-[:R]-(b) …`) failed with "no such
  column" (GQLITE-T-0555).
- **`OPTIONAL MATCH` of a pattern that mixes a variable-length
  relationship with others** kept a partial match: `OPTIONAL MATCH
  (a)-[:R*]->(b)-[:S]->(c)` gave `b` with a null `c` when no `S`
  relationship followed. The pattern now matches as one unit
  (GQLITE-T-0556).
- **Inline properties in `OPTIONAL MATCH` were not applied:** `MATCH (a)
  OPTIONAL MATCH (a)-[:R]->(b {name: 'x'})` gave every neighbour of `a`,
  whatever its name. The same for a property map on the relationship
  (GQLITE-T-0554).
- **Two variable-length patterns in one query:** `MATCH (a)-[:R*]->(b)
  MATCH (a)-[:S*]->(c)` failed with "duplicate WITH table name:
  _varlen_path_1" (GQLITE-T-0554).
- **`WITH DISTINCT k, collect(x)` after a `CALL { }` or a write** was
  refused (GQLITE-T-0554).
- **`OPTIONAL MATCH` with a relationship bound by an earlier `MATCH`:**
  `MATCH (a)-[e]->(b) OPTIONAL MATCH (x)-[e]->(y)` gave every node as `x`;
  `OPTIONAL MATCH (b)-[e]->(z)` gave `z = b`. The new nodes are now the
  ends of the relationship, or null. An optional pattern whose variables
  are all bound keeps the row when it does not match (GQLITE-T-0552).
- **A pattern on the variable of a list comprehension, `reduce()` or a
  list predicate** (a node held as a value): a pattern predicate was always
  false (`[x IN nodes(p) WHERE (x)-->(:L)]` kept nothing, `any(x IN ns
  WHERE (x)-->())` was false); a pattern comprehension with a path
  variable and `COUNT { }` / `EXISTS { }` failed. A path variable inside a
  pattern comprehension with the name of an outer path replaced the outer
  path (GQLITE-T-0553).
- **`coalesce(x, false) = false` was false:** a boolean literal in
  `coalesce()` was the integer 0 or 1, which is not equal to a boolean. So
  `WHERE coalesce(n.deleted, false) = false` matched nothing
  (GQLITE-T-0540).
- **`MATCH (n:Label)` of a node that came out of a list or a map** had no
  rows: `UNWIND nodes AS n MATCH (n:Label)`, `WITH m.node AS n MATCH
  (n:Label)-->(x)` (GQLITE-T-0540).
- **Undirected pattern predicates:** `WHERE (a)--(b)` and `WHERE
  (a)-[r]-(b)` failed with "syntax is ambiguous". A pattern predicate with
  two relationships let one relationship match twice: `(a)--(b)--()` was
  true for a `b` with one relationship (GQLITE-T-0540).
- **`OPTIONAL MATCH` of variables that are all bound, with a `WHERE`**
  (`MATCH (a) OPTIONAL MATCH (a) WHERE …`): an SQL error after a `WITH`,
  and without one the `WHERE` filtered the rows of the clause before. It
  now changes nothing, as in Cypher (GQLITE-T-0540).
- **`COUNT { MATCH (p) RETURN * }`** with only outer variables did not
  come back; **`COUNT { (n) }` of a null `n`** was 1 (GQLITE-T-0540).
- **A `reduce()` or `any()` / `all()` / `none()` / `single()` variable with
  the name of an outer variable** broke that variable after the expression
  ("no such column") (GQLITE-T-0540).
- **`… UNION … RETURN *`:** the columns of `RETURN *` are matched by name
  (GQLITE-T-0540).
- **`exists(pattern)` as a value:** `RETURN n, exists((n)--()) AS b` was
  refused ("a path pattern is not a valid expression in RETURN")
  (GQLITE-T-0540).
- **`CALL { … UNION … }`:** a branch did not see the imported variables
  ("no such table: _gql_pipe_0", "no such column: p"), a write in a branch
  did not run for each row, and `ORDER BY … LIMIT` in a branch was an SQL
  error. Each branch runs as its own subquery (GQLITE-T-0537).
- **`UNION` matches columns by name:** `RETURN 1 AS x, 2 AS y UNION RETURN
  3 AS y, 2 AS x` gives x = 2, y = 3 for the second row (it was refused),
  and `RETURN 5 UNION ALL RETURN 5` is accepted (GQLITE-T-0537).
- **`EXPLAIN` of a query with `MERGE`** failed with "Unsupported clause
  type"; it gives the lookup SQL and what the `MERGE` does. `EXPLAIN` and
  `PROFILE` name the row pipeline (`ROW_PIPELINE`) when it runs the query
  (GQLITE-T-0541).
- **`FOREACH` next to `MERGE`:** `MATCH … FOREACH … WITH … MERGE` skipped
  the `FOREACH`; `MERGE … WITH … FOREACH` and a leading `FOREACH` before
  `MERGE … WITH` failed (GQLITE-T-0541).

## [1.0.0] — 2026-11-09

The first stable release. No new Cypher clauses since 0.12.0: this release
is about correct answers. A metamorphic query harness, sanitizer and fuzz
builds, a crash and an upgrade test, and Neo4j's acceptance features found
the bugs fixed below. The openCypher TCK stays at 3880 / 3880; Neo4j's core
acceptance files pass 575 of 799 scenarios, and most of the rest is
Neo4j-only syntax (GraphQLite follows openCypher).

### Upgrade notes

- **A write that loses the lock** fails with code `BUSY` (SQLite result
  `SQLITE_BUSY`) and a message to retry or start the write with
  `BEGIN IMMEDIATE`; it failed as "Failed to create node". Python:
  `CypherError.retryable`; Rust: `Error::is_busy()`.
- **Integer overflow is an error** (`9223372036854775807 + 1`); it gave a
  float, a wrapped value or null.
- **`range()` with a null argument is null** (it was `[]`).
- **Graph algorithms report the id as stored:** an integer `id` property is
  an integer `user_id` (it was null), a node without an id is `null` in every
  algorithm (some gave `""`), and an integer names a start or end node
  (`dijkstra(0, 1)`, `bfs(0)`).

- **Bulk import checks constraints:** `insert_nodes_bulk` / `insert_edges_bulk`
  (Python and Rust) now fail and roll back the batch when it breaks a
  constraint. The check is also available as the SQL function
  `gql_check_constraints()`.

- **Python 3.12 or later** is required for the Python bindings (was 3.8).
  CI tests 3.12 and 3.13.

- **Databases from earlier releases** open and read the same
  (`angreal test upgrade` checks 0.9.4, 0.10.0, 0.11.0 and 0.12.0). Two
  values those releases wrote differently read back as written: a property
  set to `Infinity` or `-Infinity` (for example `1.0 / 0.0`) was not stored
  up to 0.12.0, and 0.9.4 and 0.10.0 stored the property key `on` as `On`.

- **Times and datetimes print one form:** no zero seconds, no trailing
  zeros in a fraction, `Z` for a zero offset (`time('13:53:00+01:00')` is
  `13:53+01:00`, `localtime('10:30:00.500')` is `10:30:00.5`). A value built
  from a string, from a map, by arithmetic or by truncate now prints the same
  and compares equal. Values stored by earlier releases read back as they were
  written, so a stored `'10:30:00'` time is not equal to a new
  `localtime('10:30')`; rewrite such properties (`SET n.t = localtime(n.t)`)
  to compare them.

### Added

- `REMOVE (expr).prop`; `UNWIND` of any expression (a CASE, a list
  comprehension, a map), and of a value that is not a list (one row).
- `COUNT { MATCH (p) }`, `EXISTS { (p:L) }` and other subqueries that match
  only outer variables.
- `gql_check_storage()` and `gql_check_constraints()`: SQL functions that
  check the stored graph.
- Test harnesses as angreal tasks: `test metamorphic`, `test harness-coverage`,
  `test sanitize`, `test fuzz`, `test crash`, `test upgrade`,
  `test sqlite-matrix`, `test parity`, `test differential`,
  `test neo4j-acceptance`, `test algorithms`.

### Fixed

- Writes: `MATCH … CREATE … RETURN` created once per row; writes after two
  `MATCH` clauses, `SET n = map`, `MERGE` of computed values and of
  relationship patterns, `FOREACH … SET` of an expression (it stored the
  internal id for `x.id`), `SET n += $map` with null values, `DELETE` and
  `REMOVE` evaluated before the clause, and a write before `CALL { }`.
- Clause order: a `MATCH` or `CALL { }` after a write sees every row's writes
  (Cypher runs a clause for all rows before the next).
- `RETURN` after a write: `RETURN *`, `ORDER BY` / `LIMIT` after
  `UNWIND … CREATE` and `MERGE`, aggregates inside expressions
  (`count(*) + 1`, `size(collect(x))`), `collect()` of no rows, stDev and the
  percentiles.
- `OPTIONAL MATCH`: undirected and multi-hop patterns, anonymous
  relationships, a `WHERE` on outer variables.
- Subqueries: `CALL { }` in sequence, row order, paths imported into
  `CALL`; `EXISTS` / `COUNT { }` with outer variables and property maps.
- Types: booleans, strings that look like JSON, lists and maps inside lists,
  `max()` / `min()`, NaN and Infinity in every result, `x.id` of an entity
  value reads the property.
- Temporal values: components after `UNWIND`, of a call and of a stored
  value; one printed form; `timezone: 'Z'`; `localtime.truncate`; `ORDER BY`
  of times.
- Memory safety: a heap overflow in the result writer, a double free of a
  temporary SQL buffer, undefined behaviour in float-to-integer casts.

### Tests

- `tests/functional/` up to `147_temporal_canonical.sql`; `tests/metamorphic`,
  `tests/algorithms`, `tests/crash`, `tests/upgrade`, `tests/sqlite_matrix`,
  `tests/parity`, `tests/differential`, `tests/tck/neo4j`.

## [0.12.0] — 2026-10-17

New Cypher: `LOAD CSV`, `PROFILE`, `CALL algorithm() YIELD`, label
disjunction, map projection with `.*`, and `CREATE` / `DROP` / `SHOW` for
indexes and constraints. The openCypher TCK stays at 3880 / 3880.

### Upgrade notes

- **`cypher_capabilities()` flags:** `load_csv`, `profile`, `create_index`,
  `create_constraint`, `label_disjunction`, `map_projection_all_properties`
  and `call_procedures` are now `true`.
- **`CALL pageRank() YIELD node, score`** and the other graph algorithms run as
  procedures. Other procedure names still raise `ProcedureError:
  ProcedureNotFound`.
- **`RETURN pageRank() AS x`** names the column `x`.
- The first `CREATE INDEX` or `CREATE CONSTRAINT` adds the table
  `graphqlite_schema_objects` to the database.

### Added

- `LOAD CSV [WITH HEADERS] FROM 'file:///…' AS row [FIELDTERMINATOR c]` for
  local files: RFC 4180 quoting, a UTF-8 BOM, rows as maps or lists,
  `linenumber()` and `file()`.
- `PROFILE <query>` runs the query and returns one row: the pattern, the SQL,
  the SQLite query plan, the row count, the time and the write counts.
- `CALL <algorithm>(args) [YIELD * | YIELD a [AS b], ... [WHERE ...]]`.
- Label disjunction `(n:A|B)` in `MATCH` and `OPTIONAL MATCH`. `CREATE` and
  `MERGE` refuse it (`SyntaxError: InvalidLabelExpression`).
- Map projection: `n {.*}` (in any position), a map value as the base, the
  variable selector `n {x}`; a null base gives null.
- `CREATE` / `DROP` / `SHOW` `INDEX` and `CONSTRAINT`, in the current and the
  old (`ON … ASSERT`) forms. An index is a record only, because each property
  is indexed already. Node `IS UNIQUE` (one or more properties) and
  `IS NOT NULL` constraints are checked after each write query; a query that
  breaks one fails with `ConstraintValidationFailed` and keeps none of its
  writes. Relationship indexes and constraints are not supported.

### Fixed

- `OPTIONAL MATCH (p)<-[r:K]-(q)` joined the wrong ends of the relationship.
- Booleans in a map projection came back as `1` / `0`.
- Windows: an integer result above 2^31 that was typed from its text (a
  millisecond timestamp) was cut to 32 bits.

### Performance

- Parameter binding skips statements with no named parameters. A 50,000-row
  `LOAD CSV … CREATE` takes 3.4 s (it took 9 min before the change).

### Tests

- `tests/functional/61_*.sql` to `66_schema_indexes.sql`;
  `bindings/python/tests/test_schema_objects.py`.

## [0.11.0] — 2026-10-17

GitHub issues #134, #135 and #136, and the openCypher TCK at 3880 / 3880 with
a strict harness: it now checks error classes and details, side effects
(nodes, relationships, labels and properties written) and column names, which
it did not before. Several of the bugs it found lost or changed data.

### Upgrade notes

- **Error messages start with the openCypher class and detail**, for example
  `SyntaxError: UnexpectedSyntax: Line 1, Col 10: syntax error, ...` or
  `SyntaxError: UndefinedVariable: ...`. The `code` field is unchanged.
- **Column names of unaliased expressions are the expression as written:**
  `count(DISTINCT a)` (was `count(a)`), `n.x IS NULL` (was `column_0`),
  `abs(-1)` (was `abs(...)`), `labels(a)` after a write (was `?column?`).
- **A failed write query leaves no writes:** each write query runs in a
  savepoint (#134).
- **A boolean is not equal to a number:** `true = 1`, `true IN [1]` and a stored
  `n.flag = 1` are false.
- **Parameters match by type:** `MATCH (n {k: $x})` and `WHERE n.k = $x` with
  `$x = 1` no longer match a stored `true` or `'1'` (`1.0` still matches).
- **`CALL name(...)`** raises `ProcedureError: ProcedureNotFound` (GraphQLite
  has no procedures). The `call_procedures` capability now reports `false`.
- These are errors now: `UNWIND` to a variable that is already bound,
  `DELETE` of a value that is not a node, relationship or path, an aggregate in
  `WHERE` or inside another aggregate.

### Fixed

- **Data loss:** a property key made in a rolled-back transaction stayed in the
  key cache; later writes lost properties or stored them under another key
  (#134).
- **Data loss:** an inline property with an expression value (`{id: row.id}`,
  `{v: x + 1}`) did not filter, so a write after the `MATCH` changed every node.
- **Data loss:** `MATCH (a)-[r]->(b) DELETE r CREATE (b)-[:R]->(a)` deleted the
  relationships it had just created.
- `OPTIONAL MATCH` miss then `SET` wrote the property to a node that does not
  exist; `SET` / `REMOVE` on null now do nothing.
- A `SET`, `REMOVE` or `DELETE` before a `WITH` was dropped
  (`MATCH (n) REMOVE n.x WITH n ...`).
- `MERGE` after `WITH` lost its properties; `MERGE` after `MATCH` merged once,
  not once per row; `MERGE (a) MERGE (b) MERGE (a)-[:R]->(b)` made no
  relationship; `ON CREATE` / `ON MATCH SET` could not read `UNWIND` values.
- `UNWIND` or `WITH` before a write ran it once, not per row; only matched nodes
  change now, with values keeping their types (#136).
- `FOREACH` runs `MERGE`, `REMOVE`, `DELETE` and `SET`, sees outer variables,
  iterates `$param` lists and `nodes(p)` (#135).
- `DELETE` of a list element, a map value or a path; `MATCH () CREATE ()`;
  `CREATE (n) DELETE n` in one query.
- `collect(p)` returned id text, not paths; a stored string that looks like JSON
  (`'[1]'`) came back as a list after a write; `{true: 1}` did not parse.
- Variable-length paths: `length()`, `nodes()` and `relationships()`; a list of
  relationships bound by `WITH` in `[rs*]`.
- Named time zones (embedded IANA data, 1800–2100) with daylight saving.
- Expressions: precedence of `IN` / `IS` / `STARTS WITH`, comparison chains,
  `WITH` grouping, `DISTINCT` and `ORDER BY` with `SKIP` / `LIMIT`, and many
  more TCK cases (3826 → 3880).
- An aggregating `WITH` after a write.
- **Wrong rows written:** `MATCH (n {id: $id}) SET ...` changed nodes whose `id`
  had another type (`true`, `'1'` for `$id = 1`).
- `CALL { RETURN 1 AS x } RETURN x` returned write statistics, not a row; a
  `CALL { WITH y ... }` after `UNWIND` or `WITH` failed with "no such column".
- A comparison written as a property (`MERGE (:C {k: i % 2 = 0})`) was stored
  as `0` / `1`, not a boolean.

### Performance

- Writes that run row by row (a `MATCH`, `MERGE` or `SET` per row) reuse their
  prepared statements, and `UNWIND $rows MERGE ...` keeps its batch handler.
  On 5,000 rows against 0.10.0: `UNWIND MERGE ... ON CREATE SET` 259 → 254 ms;
  `UNWIND CREATE` unchanged. Shapes that 0.10.0 ran wrong, and that now run row
  by row, cost more than 0.10.0 but stay within about 2x of a batch write
  (`MATCH (n) SET ... WITH n RETURN count(n)` 33 ms).

### Tests

- The TCK harness is strict on error classes, side effects and column names
  (`tests/tck/README.md`).
- `tests/functional/55_*.sql` to `59_call_subquery_rows.sql`;
  `bindings/python/tests/test_write_speed.py` (statements of a row-by-row write
  do not grow with the row count; timing ratios);
  `bindings/python/tests/test_issues_134_136.py` and
  `test_inline_props_foreach_booleans.py`.

### CI

- A new push to a pull request cancels the older run of that branch.

## [0.10.0] — 2026-10-13

GitHub issue #128, and the bugs that three new tests found once they checked
types, rows that must not come back, and unusual names. Two of the bugs lost
data. The openCypher TCK now compares booleans, integers and floats by type
(it passed `1` for `true` before): 3826 / 3880 with the strict comparison.

### Upgrade notes

- **Values keep their type.** A string that looks like a number, a boolean or
  JSON (`'123'`, `'true'`, `'[1]'`) comes back as a string. Before, results were
  typed by their text. `RETURN true`, `toBoolean()`, `isEmpty()` and label
  predicates return booleans, not `1` / `0`. A float keeps its `.0` (`2.0`).
- **Column name of `count(*)`** without an alias is `count(*)`, not `count()`.
- **Rust:** `format_value("123")` gives the string literal `'123'` (it gave `123`).
- **Rust:** a string property (`("age", "30")`, `PropertyValue::from("30")`) is
  stored as text. Before, the Rust binding typed a string by its text, so
  `"123"` became an integer and `"true"` a boolean. Pass `30`, `1.5`, `true` or
  a `PropertyValue` variant for other types.
- **Data written by earlier versions:** a `SET` after `WITH` (for example
  `MATCH (n) SET n.x = n.x + 1 WITH n ...`) stored numbers and booleans as text.
  Those values now read back as strings. Run the `SET` again to store them with
  their type.

### Fixed

- **Data loss:** `MATCH (n:Item {id: 'a'}) DETACH DELETE n RETURN count(*)`
  deleted every `:Item` node, and `DELETE r ... RETURN` every relationship of
  the type, when the pattern had an inline property (#128 family).
- **Data loss:** `CREATE (:B {x: a.y})` copied no lists and cut text at 255
  characters.
- `SET` / `REMOVE` with `RETURN` returned rows the `MATCH` did not bind (#128).
  A query with both `SET` and `REMOVE` skipped the `REMOVE`.
- Text properties came back as numbers or booleans (#128); booleans from
  `UNWIND $param` came back as `0` / `1` (#128).
- Backtick names with spaces, dashes, dots, quotes or SQL keywords failed in
  aliases, and `` `a``b` `` failed everywhere (#128).
- `WITH 42 AS x CREATE (:V {p: x})` dropped the property, and `WITH ... WHERE`
  did not filter the `CREATE`.
- `MERGE` dropped list and map properties. A `MERGE` on an integer id above
  2^31 never matched, so each run made a duplicate.
- `SET n.p = n.list` stored nothing; `SET n.l = [n.x]` stored `[null]`;
  `SET n.b = n.x > 2` did not parse.
- `[n.p]`, `collect(n.p)` and `n {.p}` turned lists and booleans into strings.
- `UNWIND` of a list literal with an apostrophe in a string failed.
- `{k: 1}.k` was "not yet supported"; `isEmpty([])` was false; `toBoolean('TRUE')`
  was null; `[false] + true` appended `1`.
- **Data loss:** the Python and Rust bindings stored a newline, carriage return
  or tab in a string property as a space. They are escaped now.
- `MATCH (n {p: 3.14159265})` never matched (the value was cut to 6 decimals);
  `MATCH (n {s: "it's"})` failed with an SQL error; `MATCH (n {l: [3]})`
  ignored the list and matched every node.
- `MATCH (n) UNWIND n.list AS x` failed with "no such column", and a MATCH
  variable was not in scope after `UNWIND` unless passed through `WITH`.
- `r {.w}` on a relationship gave nulls.
- `toString(5)`, `left('[1]', 3)` and other string results that look like a
  number or JSON came back typed.
- Property keys with an apostrophe, a dot or a quote broke `UNWIND n.key`,
  nested map keys and aggregates; integer coordinates were ignored by `astar`.

### Tests

- `bindings/python/tests/test_type_round_trip.py`: each value type through each
  write path and each read path (723 cases).
- `bindings/python/tests/test_write_return_scope.py`: write + `RETURN` with
  rows that must not be returned or changed.
- `bindings/python/tests/test_backtick_identifiers.py`: unusual names in each
  slot.
- The TCK compares booleans, integers and floats by type
  (`GQL_TCK_LOOSE_TYPES=1` for the old comparison).

### Performance

- Results carry a type tag where SQLite drops the type (after `WITH` / `UNWIND`,
  and with `ORDER BY` / `DISTINCT` / grouping). Against 0.9.4 on 20K nodes:
  `RETURN` of properties +3%, `collect` +4%; `WITH` of properties +37%,
  `ORDER BY` on properties +28%, `UNWIND range()` +28%.

## [0.9.4] — 2026-10-12

Fixes for faults that CI found on Linux and Windows after 0.9.3 (GQLITE-T-0390).
Upgrade from 0.9.3 if you run on Linux. The openCypher TCK pass count is unchanged
(3823 / 3880) and now also holds on Linux.

### Fixed

- **Crash on Linux:** the row-wise write pipeline freed memory with the wrong
  allocator, which aborted with `free(): invalid pointer`, for example on
  `UNWIND [1, 2] AS i MATCH (n) CREATE (n)-[:S {i: i}]->(:M)`. Present since 0.9.2.
- **SQLite 3.45 and earlier** (for example Ubuntu 24.04):
  - Nested lists in slices and list comprehensions came back as strings
    (`[[6, 7]]` gave `["[6,7]"]`).
  - `EXISTS { MATCH (n)-->(m) WITH n, count(*) AS c ... }` failed with
    "no such column".
  - List and map literals nested 20 or more deep failed with
    "parser stack overflow".
- **Windows:** durations that span hundreds of millions of years gave malformed
  JSON (32-bit date arithmetic).

### Tests

- `tests/functional/54_v093_regressions.sql` covers the 0.9.3 fixes and these
  faults, and runs on the SQLite of each CI platform.

### Known issue

- On Windows CI, `SET n.x = timestamp()` stores a wrong value in the functional
  tests (GQLITE-T-0391). This is not new in 0.9.4.

## [0.9.3] — 2026-10-11

A correctness release: GitHub issues #122–#125, a heap overflow in DFS,
four graph algorithms that gave wrong results, and lost or mistyped
property values. A new test suite checks every graph algorithm against
NetworkX. The openCypher TCK pass count moves from **3822** to **3823** of
3880 (98.5%, zero regressions).

### Fixed

- **Dijkstra and A\* weights** (#122, GQLITE-T-0377): integer weights were
  read as 1, and parallel edges shared one weight. Weights now come from
  integer and float properties, matched to each edge by its id. A\* loaded
  weights but did not use them.
- **Bare boolean conditions** (#123, GQLITE-T-0378): `CASE WHEN p.active`,
  `WHERE p.active`, and `any(x IN list WHERE x)` read a true boolean
  property as false.
- **UNWIND values in CREATE and MERGE** (#124, GQLITE-T-0379):
  `UNWIND $rows AS row CREATE (:Item {id: row.id})` stored no properties.
  Literal lists of maps created no nodes, floats were cut to integers,
  booleans and nulls were skipped, and expressions such as `toString(i)` or
  `row.a * 2` were dropped. MERGE stored UNWIND values as text.
  **Upgrade note:** data written before by `UNWIND … MERGE` with numbers or
  booleans is stored as text; a MERGE after the upgrade matches typed
  values, so it does not match those old rows.
- **PageRank** (#125, GQLITE-T-0380): the rank of nodes without out-edges
  was lost, so scores summed to less than 1. `pageRank`, `topPageRank` and
  `personalizedPageRank` now give standard PageRank scores.
- **DFS heap overflow** (GQLITE-T-0381): DFS wrote past its stack buffer on
  graphs with more than two edges per node, which could crash the process.
- **Louvain** (GQLITE-T-0382): results could be worse than every node alone,
  and cliques were split. It is now multi-level Louvain with the standard
  modularity gain.
- **Label propagation** (GQLITE-T-0383): labels oscillated on stars and
  paths, which gave disconnected communities. Updates are asynchronous and
  every community is connected. `communityOf`, `communityMembers`,
  `communityCount` and `labelPropagation` outside a plain `RETURN` give the
  same communities.
- **Eigenvector centrality** (GQLITE-T-0384): the result depended on whether
  `iterations` was odd or even on periodic graphs.
- **Triangle count** (GQLITE-T-0385): a self-loop counted as a triangle.
- **Edge properties in expressions** (GQLITE-T-0386): `r.w + 1` gave `11`
  and `[r.w]` gave `["1"]`.
- **Booleans** (GQLITE-T-0387): `[x IN list]`, slices and `list[0]` gave
  `1`/`0` for `true`/`false`; `CREATE (:X {t: NOT false})` stored `1`.
- **UNWIND + MATCH + CREATE** (GQLITE-T-0388): properties that read the
  UNWIND variable were not stored.

### Documentation

- The algorithm reference showed `CALL algo() YIELD …`, which is not
  supported; it now shows `RETURN algo(…)` and the result keys (#125).
- SQL examples that read algorithm results with `json_each(cypher(…))`
  returned no rows; they now read `$[0].column_0`.

### Tests

- `bindings/python/tests/test_algorithms_oracle.py` checks every algorithm
  against NetworkX on special and seeded random graphs.
  `networkx` is added to the `dev` extra.
- `tests/tck/baseline.json` regenerated (3823 / 3880).

## [0.9.2] — 2026-10-06

A MERGE correctness release. The openCypher TCK pass count moves from
**3816** to **3822** of 3880 (98.5%, zero regressions) and every Merge
feature file is now green. Query results and the `cypher()` output format
are otherwise unchanged.

### Fixed

- **MERGE in row-wise write pipelines** (GQLITE-T-0371, +6 TCK — the Merge
  feature files are now fully green): `MATCH … DELETE … MERGE … RETURN` runs
  the deletes for every row before any MERGE (so MERGE cannot match deleted
  entities) and returns one row per input row; scalar `WITH` projections
  (`WITH foo.x AS x`, `split(str, ',') AS roles`) feed MERGE property maps,
  including expressions and list values; `WITH a AS x` rename chains across
  several MERGEs resolve; `CREATE … WITH … UNWIND … WITH … MERGE … RETURN
  count(*)` works. `UNWIND … UNWIND … CREATE` now creates the cartesian
  product (it created one row per first-list item with the second variable
  null).
- `tests/tck/baseline.json` regenerated (3822 / 3880).

## [0.9.1] — 2026-10-06

A correctness release: the openCypher TCK pass count moves from **3788** to
**3816** of 3880 (98.4%, zero regressions, nothing skipped any more), a
process crash is fixed, the last seven engine bugs behind `#[ignore]`d Rust
binding tests are closed, and two small surfaces are added
(`cypher_capabilities()` and the full `EXISTS { … }` subquery). Query
results and the `cypher()` output format are otherwise unchanged. Kairos
items are referenced as GQLITE-T-NNNN.

### Added

- **Full existential subquery** `EXISTS { MATCH … [WITH …] RETURN … }`
  (CIP2015-05-13-EXISTS level 3, T-0139, +5 TCK). The body is a read-only
  query correlated to the outer scope; nested `EXISTS { }` and pattern
  predicates inside the body work. Updating clauses in the body raise
  `SyntaxError: InvalidClauseComposition`.
- **`cypher_capabilities()`** (T-0100, GitHub #17): a versioned JSON
  document with the extension version, Cypher dialect, SQLite/JSON1
  availability and one boolean per feature flag, exposed as
  `Connection::capabilities()` (Rust, `Capabilities` struct) and
  `Connection.capabilities()` (Python, `Capabilities` dataclass). New
  single version source `src/include/graphqlite_version.h`.
- **Runtime errors required by openCypher**: reading a property of an
  entity deleted earlier in the statement raises
  `EntityNotFound: DeletedEntityAccess` (T-0253); `DELETE` without `DETACH`
  on a connected node raises `ConstraintVerificationFailed:
  DeleteConnectedNode` and the whole statement is verified before anything
  is written (T-0254). Four formerly skipped TCK scenarios now run.

### Fixed

- **MERGE** (T-0338, T-0371, +8 TCK): `MATCH … MERGE` runs the MERGE
  pattern once per matched row (`ON CREATE` / `ON MATCH` per row);
  `RETURN` after `CREATE`/`MERGE` evaluates aggregates, path variables
  (`MERGE p = … RETURN p`) and nested calls through an id-constrained
  re-match; a `MERGE` between `CREATE` and `RETURN` is no longer skipped;
  every `MERGE` clause of a `MERGE … RETURN` runs; the undirected
  `MATCH+MERGE … RETURN` re-match keeps inline node properties.
- **OPTIONAL MATCH** (T-0336, +2 TCK): a multi-relationship optional
  pattern with several unbound nodes is matched as one all-or-none chain
  ("ON clause references tables to its right" is gone); a bound
  relationship re-matched with two fresh endpoints keeps the anchor row.
- **WITH … WHERE** sees both the pre-WITH variables and the projected
  aliases (T-0324, +1 TCK).
- **List and pattern comprehensions over collected entities** (T-0370,
  +6 TCK): `[x IN collect(n) | x.prop]`, `nodes()`/`relationships()` on
  collected paths, pattern comprehensions inside list comprehensions, and
  `SET` after `WITH`/`UNWIND` over collected entities reads pre-write state.
- **Temporal**: durations with very large components no longer overflow
  `int64` (T-0369, +2 TCK); `datetime` rendering has no libc dependency
  (T-0301); `timestamp()` is built from integer epoch seconds plus
  milliseconds instead of a Julian-day float (T-0205, Windows CI runner).
- **`startNode(r)` / `endNode(r)`** return the node object (T-0181).
- **CALL subqueries**: inner `RETURN` aliases are exported to the outer
  scope, inner `MATCH` rows are all processed, several imported variables
  build valid SQL, edge variables survive the subquery (`l.w`, `type(l)`,
  `WITH l`), exported aliases keep their JSON type (T-0301, T-0373), and
  `size(<prop>)` in the inner `RETURN` no longer aborts the process
  (T-0374).
- `CREATE` edge property maps evaluate function calls and expressions
  (T-0301); `id()` of a variable carried through `WITH`/`UNWIND` works
  (T-0375).
- Rust bindings: all seven `#[ignore]`d integration tests are enabled again
  (T-0301).

### Changed

- Internal: aggregate property JOINs go through a typed `sql_builder`
  section and the `pending_prop_joins` context buffer is gone (T-0268,
  T-0269; generated SQL unchanged).
- `tests/tck/baseline.json` regenerated (3816 / 3880; it was stale at 3346).

## [0.9.0] — 2026-10-05

A diagnostics release closing GitHub issue #16 (Kairos GQLITE-T-0192, PR
#120). Query results, the `cypher()` result format and the openCypher TCK
pass count (3788) are unchanged. Error objects on every SQL surface gain a
location and a stage-accurate `code`, `cypher_validate()` becomes a real
pre-flight check that runs the compile-time semantic pass without executing,
and both bindings gain a `validate()` API. One behaviour change for the Rust
crate: extension query errors are now `Error::Cypher` on every entry point.

### Added

- **Structured diagnostics and non-executing validation** (GitHub #16,
  Kairos GQLITE-T-0192). `cypher_validate(query)` now runs the compile-time
  semantic pass as well as the parser, so a query the grammar accepts but
  openCypher rejects (`RETURN NOT 1`, UNION branches with different columns)
  is reported as `VALIDATION_ERROR` instead of `valid`; it never touches the
  graph. Its JSON gains a stable `code` key (`PARSE_ERROR` or
  `VALIDATION_ERROR`) and is now fully JSON-escaped.
- The `cypher()` and `cypher_rows()` error object gains `line` and `column`
  (1-based, parse errors only) next to the existing `error` and `code` keys,
  and `code` is now set by the stage that failed instead of being inferred
  from the message text: scanner errors (unterminated string, out-of-range
  integer literal) are `PARSE_ERROR` and compile-time semantic errors are
  `VALIDATION_ERROR`, where both used to be `EXECUTION_ERROR`.
- Rust: `Connection::validate` / `Graph::validate` returning
  `ValidationResult { valid, diagnostic: Option<Diagnostic> }`, with
  `Diagnostic { code, message, line, column }`.
- Python: `Connection.validate` / `Graph.validate` returning a
  `ValidationResult` dataclass, and `graphqlite.CypherError`, a subclass of
  `sqlite3.Error` raised by `cypher()` and `iter_rows()` that carries `code`,
  `line` and `column`. Existing `except sqlite3.Error` handlers keep working.

### Changed

- Rust: `Connection::cypher`, `cypher_with_params`, the query builder and
  `GraphManager::query` now return `Error::Cypher(message)` when the
  extension rejects a query, as `cypher_rows_each` already did. They used to
  return `Error::Sqlite` wrapping the raw JSON error text. Genuine SQLite
  failures still return `Error::Sqlite`.

### Fixed

- Scanner-stage parse errors reported column 0: the token bridge dropped the
  scanner's column, and the scanner recorded the position after the token
  rather than at its start. Both now report the 1-based column of the
  offending token, matching the grammar's syntax errors.
- Error messages are JSON-escaped instead of having double quotes replaced
  by single quotes and being truncated at 512 bytes.

## [0.8.0] — 2026-09-07

A performance release implementing all ten findings of the performance review
(Metis initiative GQLITE-I-0051, PR #119). Query results, TCK pass count and
the `cypher()` output format are unchanged; the release adds one SQL surface,
the `cypher_rows` table-valued function, and its binding wrappers. Headline
numbers (release builds, 10K–20K nodes): parameterised point lookups
7.75 ms → 0.07 ms, anchored variable-length paths 1.3 s → 0.35 ms, Louvain
1.5 s → 0.17 s, `RETURN n` over 20K nodes 409 ms → 89 ms, repeated point
queries 66 µs → 8 µs, `CREATE` 81 µs → 14.5 µs.

### Performance (performance review, Metis GQLITE-I-0051)

- **Parameterized inline property matches use the value indexes** (F1).
  `MATCH (n {id: $id})` compiled to four correlated `EXISTS` subqueries that
  SQLite planned as a full node scan; it now compiles to an `IN` semi-join
  over the typed property tables driven by the `(key_id, value, id)` covering
  indexes. Point lookups through `$param` go from ~8 ms to ~0.1 ms at 10K
  nodes, which is every binding convenience method (`get_node`, `has_node`,
  `upsert_node`, `get_neighbors`, ...). Edge inline parameter filters use the
  same shape as a post-filter (43 ms → 3 ms).
- **Variable-length paths are anchored at the bound start node** (F2). The
  recursive CTE used to seed a walk from every edge of the type and filter
  `start_id` afterwards; when the pattern's start node carries an inline
  property map (literal or parameter, one or more pairs) the base case is now
  restricted to those nodes. `(a {id: 'x'})-[:T*1..3]->(b)` at 10K nodes /
  50K edges: 1.2 s → 0.4 ms.
- **Louvain local-move pass is O(E) instead of O(n²)** (F3): 1.5 s → 0.17 s at
  10K nodes, 44.6 s → 0.84 s at 50K.
- **nodeSimilarity / knn no longer sort adjacency lists per pair** (F4), and
  all-pairs mode with `threshold > 0` enumerates candidates through shared
  neighbors instead of every pair, with a growable result list instead of an
  n²/2 preallocation. The node cap for that mode is raised from 5,000 to
  50,000; `threshold = 0` keeps the 5,000 cap because its output is O(n²).
  Ties in the similarity ordering now break on `(node1, node2)`.

- **One entity-JSON template, built from the typed tables** (F5). `RETURN n`
  used to scan all of `property_keys` per node and probe ten indexes per key,
  then parse the JSON back into an agtype tree and serialise it twice. The
  property object is now a UNION ALL over the five typed tables keyed by the
  entity id, defined once (`src/include/entity_json_sql.h`) instead of at
  fourteen sites, and the executor passes entity JSON through verbatim.
  20K nodes: `RETURN n` 409 ms → 89 ms, `RETURN r` 366 ms → 62 ms. Edge JSON
  now uses `startNode`/`endNode` keys everywhere (previously `startNodeId`
  in some SQL paths, normalised by the agtype round trip).
- **Property key ids are resolved at transform time** (F6). `n.age` filters
  each typed table on `key_id = N` instead of joining `property_keys` by
  name in every branch (falls back to the name join for keys that do not
  exist yet).
- **WHERE comparisons use the value indexes** (F7). A top-level WHERE
  conjunct of the form `n.prop <op> literal` (either order, `=`, `<`, `<=`,
  `>`, `>=`) compiles to `id IN (SELECT ... FROM typed_table WHERE key_id = N
  AND value <op> literal)` driven by the `(key_id, value, id)` indexes,
  instead of a UDF over five correlated subqueries per row. Three-valued
  semantics are preserved: the rewrite applies only where NULL and FALSE
  are equivalent (WHERE conjuncts, including AND chains, OPTIONAL MATCH and
  WITH ... WHERE), never under NOT, OR, CASE or in RETURN. 20K nodes:
  `WHERE n.age > 85` 10.6 ms → 1.7 ms, `WHERE n.name = 'x'` 6.9 ms → 0.08 ms.

- **Per-connection statement cache for read queries** (F8). Parsing,
  transforming and preparing a 1–2 KB statement was ~90% of a point query.
  The executor now keeps up to 64 pure read queries (MATCH … RETURN and the
  generic read pipeline, never writes, CALL or algorithms) keyed by exact
  Cypher text, with their AST, transform state and prepared statement, and
  re-executes them with fresh bindings. Cached statements are finalised from
  SQLite's `SQLITE_TRACE_CLOSE` callback so `sqlite3_close()` still succeeds;
  an application that installs its own `sqlite3_trace_v2` hook afterwards
  replaces that callback and should close with `sqlite3_close_v2()`. Set
  `GQL_STMT_CACHE=0` in the environment to disable. The executor also stops
  re-registering all 51 helper UDFs on every query. 20K nodes:
  `MATCH (n {id: $id}) RETURN n.name` 66 µs → 8 µs on a hit, 51 µs on a miss.

- **Write path keeps its statements prepared** (F9). The schema manager
  compiled ~26 statements per created node (`sqlite3_exec` for the node
  insert, and five cleanup deletes plus an insert per property). It now
  holds lazily prepared statements for node/edge/label/key inserts and the
  cleanup deletes, reset after every use and finalised through the same
  close hook as the statement cache; properties of an entity created by the
  same CREATE clause skip the cleanup deletes entirely. 10K-node graph,
  µs per operation: `CREATE (n:Person {4 props})` 81 → 14.5 (raw SQL 8.8),
  `MERGE` 66 → 29, `SET` 43 → 23, `UNWIND $rows CREATE` 5.6 → 2.4 per row.

- **O(1) endpoint lookup for graph algorithms.** `dijkstra`, `astar`, `bfs`,
  `dfs`, `knn` and the pair form of `nodeSimilarity` resolved user ids with a
  string scan of every node; the CSR graph now carries a hash from user id to
  index built at load.

- **`cypher_rows` table-valued interface** (F10, ADR GQLITE-A-0006).
  `SELECT ... FROM cypher_rows(query [, params])` exposes a Cypher result as
  SQL rows: `row` is the JSON object `cypher()` would emit for that row,
  `cols`/`ncols` describe the projection, and `c0`…`c31` carry the values
  with native SQLite types (integers, reals, booleans, text; entities, lists
  and maps as JSON text). SQLite steps the table one row at a time, so peak
  memory is one row instead of the whole JSON string, `LIMIT` stops the scan,
  and results compose with `WHERE`, joins and `json_each`. Write queries
  without RETURN yield one statistics row; errors carry the same structured
  message as `cypher()`. The table shares the connection's executor and
  statement cache with `cypher()`. Bindings: Python `Connection.iter_rows()`
  / `Graph.iter_query()` generators, Rust `Connection::cypher_rows_each()`.
  50K-node `MATCH (n) RETURN n` consumed from Python: peak RSS growth
  51 MB → 8 MB, first row in 165 ms instead of 198 ms; end-to-end time is
  unchanged because this phase still materialises the result in C before
  streaming it (stepping the statement inside the table is the follow-up).

- **Smaller items from the review.** The property-key cache chains entries
  on hash collision instead of evicting (two hot keys sharing one of the
  1,024 slots used to miss alternately). A CSR graph loaded with
  `gql_load_graph()` is rebuilt automatically before the next algorithm call
  when a write has run since, instead of serving stale topology. Transform
  and executor scratch buffers that were `static` are now thread-local, so
  connections on different threads no longer share them. Fixed-size SQL
  buffers (`char sql[2048…8192]`, silently truncating) in SET-with-function,
  MERGE lookups, CALL subquery evaluation, aggregation JOINs and entity
  refetch are built on the heap; the pattern-comprehension collect buffer
  and the CALL evaluation scratch were stack arrays handed to a growable
  buffer API, which could `realloc` a stack pointer for large projections
  such as `[(a)-->(b) | {x: b, y: b, z: b, w: b}]`. The per-row `strdup`
  copies in `build_query_results` are left alone: at three small
  allocations per row they were not measurable next to the items above.

### Fixed

- **Non-ASCII query parameters are no longer corrupted.** The parameter
  decoder handled `\n`, `\t`, `\r`, `\"` and `\\` but copied any other escape
  through literally, and `json.dumps()` spells every non-ASCII character as
  `\uXXXX` by default — so `{"name": "café"}` from the Python binding arrived
  as the eight-character string `cafu00e9`, matched nothing, and was stored
  that way by `CREATE`/`SET`. `\uXXXX` is now decoded to UTF-8, including
  surrogate pairs, along with `\b`, `\f` and `\/`. One decoder is shared by
  the three places that read parameter strings.
- **Control characters in stored strings survive a scalar read.** The agtype
  serializer replaced every control character below `\t`-range with a space,
  so a value written correctly came back altered — valid JSON, silently wrong
  data. They are now escaped as `\u00XX` (and `\b`/`\f` by name), matching
  what the entity path already emitted.
- **`ORDER BY` on a RETURN alias that shadows a column name.** `RETURN b.id
  AS id ORDER BY id` sorted by the internal node id rather than the projected
  value, because the ordering functions wrap the term and SQLite only
  substitutes an output alias for a *bare* ORDER BY term; with two patterns in
  scope the same query failed with "ambiguous column name". Such a term now
  renders the aliased expression itself. Aliases that cannot collide keep the
  cheap bare-alias reference.
- **Rust binding re-extracts the bundled extension when its content changes.**
  The extracted copy was reused whenever the file size matched, so a rebuilt
  library of identical size (any development build, or a patched release of
  the same version) kept loading the stale extract. It is now compared
  byte-for-byte.
- **`cypher()` emits valid JSON for strings containing control characters.**
  The text result path escaped only `"` and `\\`; newlines, tabs and other
  control characters (and therefore all `EXPLAIN` output) produced invalid
  JSON. They are now escaped as `\\n`, `\\t`, ... or `\\u00XX`.

### Tooling

- `tests/performance/python/` harness runs on macOS (no `/proc`; falls back
  to `ru_maxrss`) and picks the platform library name by default.

## [0.7.0] — 2026-09-05

A bindings-correctness release closing the GitHub issue batch #104–#116. Core
changes are limited to `nodeSimilarity` argument handling and the shape of the
`cypher()` return value for write queries. TCK pass count is unchanged at
3788 / 3876; 948/948 unit tests; Python 386 / Rust 302 binding tests.

### Breaking

- **`cypher()` returns a JSON object for write queries** (#116). A modification
  query without `RETURN` now yields
  `{"nodes_created":N,"relationships_created":N,"nodes_deleted":N,"relationships_deleted":N,"properties_set":N}`
  instead of the `"Query executed successfully - nodes created: N, ..."` string.
  The first byte distinguishes a statistics object (`{`) from a result set
  (`[`). Both bindings surface it as a single row keyed by those five fields.
  `DETACH DELETE` now reports the cascaded edge count in
  `relationships_deleted` (it was always 0).
- **Python `GraphManager.query(cypher, graphs, params=None)`** (#112): `graphs`
  is required and must be non-empty (`ValueError` otherwise). The documented
  "auto-detected from the query" behaviour never existed. Rust `query` /
  `query_sql` return `Error::InvalidArgument` on an empty slice.
- **Python `Graph(db_path, extension_path=None)`** (#113): the dead `namespace`
  parameter is gone from `Graph` and `graph()`; passing it raises `TypeError`.
  Callers passing `extension_path` positionally must update.
- **Python `Graph.get_node_edges()` returns dicts** (#114) with `source`,
  `target`, `r` keys, matching `get_edges_from` / `get_edges_to`, instead of
  `(source, target, props)` tuples.

### Fixed

- **Algorithm results always empty in the bindings** (#104, #105, #106):
  `astar`, `node_similarity`, `knn` (Python + Rust) and `bfs`, `dfs`, `apsp`
  (Rust) never unwrapped the core's `column_0` wrapper. The unwrap now lives in
  one place per binding (`extract_algo_array` / `extract_algo_object`;
  `algo_rows` / `algo_object`) and every algorithm goes through it.
- **`nodeSimilarity(threshold, topK)` ignored `threshold`** in the core (#107).
- **`node_similarity(top_k=N)` ignored `top_k`** unless `threshold` was also
  set, in both bindings (#108).
- **`upsert_node` let `node_data["id"]` hijack identity** (#109): a caller
  supplied `id` no longer overrides `node_id` on create or renames the node on
  update, in both bindings.
- **Identifiers are validated before interpolation** (#110): labels, property
  keys, and A* coordinate property names must match
  `^[A-Za-z_][A-Za-z0-9_]*$`. Python raises `ValueError`; Rust returns the new
  `Error::InvalidIdentifier`. `assert_identifier` / `is_identifier` are
  exported. Relationship types keep the existing `sanitize_rel_type` contract.
- **`GraphManager` accepted path traversal in graph names** (#111): names are
  validated with the same identifier rule and must resolve inside `base_path`.
  Python raises `ValueError`; Rust returns the new `Error::InvalidGraphName`.
- **Two divergent `sanitize_rel_type` implementations in Python** (#115):
  `BulkMixin._sanitize_rel_type` is removed; bulk inserts store the same
  relationship type as the Cypher path for reserved words and empty input.

### Docs

- `sql-interface.md` documents the statistics object; `python-api.md` and
  `rust-api.md` reflect the new `GraphManager.query` and `Graph` signatures.
## [0.6.1] — 2026-08-25

Patch release fixing three reported issues (#95, #96, #97). 947/947 unit
tests pass; functional tests clean (including the new hard-assertion
regression suite `tests/functional/39_issue_regression_tests.sql`);
openCypher TCK per-scenario diff shows zero regressions.

### Fixed

- **Relationship inline property filters with parameters** (#96) —
  `MATCH ()-[r:TYPE {prop: $param}]->()` silently skipped the parameter
  and matched *every* edge of the type, which was dangerous for `SET`/
  `DELETE` scoped by such a filter. Parameter values are now matched
  against the edge property tables exactly like literals. Node patterns
  and `WHERE` clauses were unaffected.
- **`RETURN` of a relationship created between MATCH-bound nodes** (#95) —
  `MATCH (x), (y) CREATE (x)-[r:T]->(y) RETURN r` raised
  `Unknown variable: r` *after* the `CREATE` had committed. The
  MATCH+CREATE+RETURN path now projects CREATE-introduced variables
  (bare `r`, `r.prop`, aggregates, `SKIP`/`LIMIT`) with one result row
  per matched row, for both comma-pattern and multi-`MATCH` shapes.
- **MERGE with parameter-valued inline properties** — the MERGE match
  phase ignored `$param` inline properties for both nodes and edges
  (matching any node of the label / any existing edge on the triple),
  and node creation dropped them entirely. All three paths now resolve
  parameters correctly.

### Added

- **Caller-assigned edge ids for `upsert_edge`** (#97) — Python
  `upsert_edge(..., edge_id=None)` and Rust `upsert_edge_with_id(...)`
  merge on an `id` relationship property instead of the
  `(source, target, rel_type)` triple, so parallel edges between the
  same two nodes with the same type are individually addressable and
  upsertable in place. Omitting the id keeps the existing
  merge-on-triple behavior.
- Documentation: concurrent multi-process access inherits SQLite's own
  locking/WAL guarantees — stated explicitly in the architecture page.

## [0.6.0] — 2026-06-03

A large openCypher conformance release. TCK pass rate moves from **91.5%**
(3549 executable scenarios) to **97.7%** (3788 / 3876), **+239 scenarios** with
zero regressions among previously-passing scenarios. 944/944 unit tests pass;
functional tests clean.

### Added — openCypher coverage

- **Pattern & path matching completeness** — variable-length path hydration,
  `relationships()` / `nodes()` on varlen and null paths, path-wide relationship
  uniqueness, multi-rel OPTIONAL MATCH with full-pattern (all-or-none) semantics,
  bidirectional bracketed relationship patterns, and four-label conjunctions in
  expression context.
- **Temporal** — closed the non-DST temporal cluster: duration arithmetic and
  ISO round-trip normalization (months not normalized across days; 1 month =
  30.436875 days), `duration.between`, component accessors, `date`/`time`/
  `datetime`/`localdatetime` construction and selection, named-zone handling, and
  UTC-instant ordering. Cross-type ordering now uses an orderability comparator
  with a NaN sentinel and an overflow-safe `(seconds, nanoseconds)` temporal
  comparison (far-future years no longer wrap int64 epoch-nanoseconds).
- **Quantifiers** — `all` / `any` / `none` / `single` over list pipelines now
  evaluate consistently; non-deterministic CTEs (`rand()`/`RANDOM()` in WITH
  projections) are emitted `AS MATERIALIZED` so a multiply-referenced list is
  evaluated once, fixing algebraic-identity scenarios.
- **WITH / ORDER BY / aggregation** — `ORDER BY` on a non-aggregating WITH now
  flows to a downstream aggregating WITH (`… ORDER BY x WITH collect(y)` collects
  in sorted order); computed (non-aggregate) WITH keys (e.g. `a.n % 3 AS m`) are
  now GROUP BY keys; `LIMIT`/`OFFSET` inline into the WITH CTE body.
- **Existential subqueries** — `EXISTS { pattern }` brace form.
- **Validation** — compile-time `SyntaxError` diagnostics (pattern expressions in
  `SET` RHS, relationship-uniqueness, label/type 3-valued-logic predicates, and
  more).

### Fixed

- Multi-row `MATCH … CREATE` / `MATCH … DELETE … CREATE` runs the write per
  matched row; inter-pattern variable references in `CREATE` (`{x: a.id}`)
  resolve against earlier patterns; `RETURN` is pre-captured before `DELETE`.
- `REMOVE` on a null/unbound variable is a no-op; `RETURN *` excludes synthetic
  anonymous aliases.
- General-expression projection in `CREATE … RETURN` and `SET` (list/JSON props).

### Notes

Remaining gaps (~2.3%) concentrate in DST-aware timezone arithmetic, nested
existential subqueries, multi-row MERGE binding, and boolean subtype preservation
(SQLite has no native boolean type). See
[`docs/testing/semantic-coverage-matrix.md`](docs/testing/semantic-coverage-matrix.md).
Windows extension tests (`test_*_timestamp*`) remain non-blocking pending an
MSYS2/MinGW `julianday('now')` regression (GQLITE-T-0205).

## [0.5.0] — 2026-05-22

Significant TCK conformance release plus the first-time Windows extension
loading fix. TCK pass rate moves from 88% → **91.5% executable** (3486 → 3549,
+63 scenarios). 944/944 unit tests pass; functional tests clean; no
regressions among previously-passing scenarios.

### Added — CALL test.* procedures (harness-side; GQLITE-T-0252)

OpenCypher TCK Call1-Call6 declare procedures via the gherkin step
`there exists a procedure name(args) :: (yields)`. Previously 54
scenarios were skipping with "unknown step". The TCK runner now:

- Parses procedure declarations into per-scenario `_ProcedureFixture`
  records (name, arg names + types, yield names, fixture rows).
- Intercepts plain `CALL <proc>(...)` queries against registered
  procedures and synthesizes a `QueryResult` from the fixture table.
- Supports YIELD AS, WITH AS, RETURN *, RETURN col rename chains.
- Supports implicit args from `state.parameters` when CALL is paren-less.
- Validates arg count and falls through to backend so expected
  `InvalidNumberOfArguments` errors surface.
- Detects duplicate YIELD destination names → falls through for the
  expected `VariableAlreadyBound` error.
- Recognizes `ParameterMissing` as an expected error class.
- Strips embedded no-yield CALL invocations (`MATCH (n) CALL test.doNothing()
  RETURN n`) so the surrounding query runs cleanly.

Reduces skipped scenarios 54 → 4; net +42 TCK.

### Added — OPTIONAL MATCH JOIN restructure (GQLITE-T-0320)

For OPTIONAL MATCH paths with one bound + one new endpoint, the new
endpoint is now deferred to the rel handler and emitted as a
`LEFT JOIN nodes AS X ON X.id = edge.<src|tgt>_id` (or `cte.start_id/
end_id` for varlen) **after** the edge LEFT JOIN. This correlates X
through the edge instead of the previous `LEFT JOIN nodes AS X ON 1=1`
(which returned all nodes), and resolves SQLite's "ON clause
references tables to its right" restriction for OPTIONAL+varlen.

Two enhancement layers:

- **EXISTS-based collapse** for no-rel-variable / no-named-path patterns:
  replaces the edge+node LEFT JOIN cascade with a single
  `LEFT JOIN nodes AS c ON EXISTS (... edges WHERE ... AND _e.<col> = c.id)`.
  Produces one row per outer × matching c, or one row with c=NULL.
- **Defer-pair WHERE rewrite** for rel-variable cases: records
  `(edge_alias, deferred_alias, endpoint_col)` tuples at rel emission;
  at WHERE-clause handling, rewrites the WHERE SQL (replacing
  `<deferred>.id` with `<edge>.<endpoint_col>`) and injects it into
  the edge JOIN's ON. Pushes WHERE filter pre-LEFT-JOIN so non-matching
  inner rows don't multiply outer rows.

All `near 'AND': syntax error` failures eliminated. Wins: Match7 [3],
Match7 [14], Match7 [19], MatchWhere6 [1]/[2]/[3], WithWhere1 [4].
Net +7 TCK.

### Fixed — transform_match SQL emission (GQLITE-T-0261)

- `generate_node_match` end-of-buffer alias detection: the duplicate-
  detection needle required trailing whitespace, but `sql_join` doesn't
  add it. Aliases at end-of-buffer slipped through, producing duplicate
  `CROSS JOIN nodes AS X` and `ambiguous column name` errors. Now also
  matches the alias at the end of the buffer.
- Varlen `target_already_added` check: the variable-length rel handler
  emitted `CROSS JOIN nodes AS X` unconditionally even when X was
  already in scope from a prior MATCH. Mirrors the existing check from
  the non-varlen path.
- OPTIONAL + varlen LEFT JOIN with ON-clause constraints: the
  start/end/depth constraints now go in the LEFT JOIN's ON instead of
  WHERE, so unmatched outer rows are preserved with null inner vars.

Wins: Match4 [6], Match5 [19]/[21]/[23], Match7 [13]/[20], Match9 [8].
Net +7 TCK.

### Fixed — Windows extension loading

`sqlite3_graphqlite_init` is now exported via `__declspec(dllexport)` on
Windows builds. Previously the symbol existed in `graphqlite.dll` but
wasn't in the export table, so `.load build/graphqlite` reported
"The specified procedure could not be found." This was the first error
hit by every Windows functional/integration test since project start.
With the fix, **the full Windows test suite (`full-windows-tests`) now
passes** for the first time.

### Fixed — smaller items

- `transform_with.c`: LIMIT/SKIP non-literal expressions (e.g.
  `LIMIT toInteger(ceil(1.7))` or `$param`) were `atoi`-ed to 0,
  producing `LIMIT 0` which dropped all rows. Now routes through
  `sql_limit_expr` to inline the expression verbatim. (+1 TCK,
  WithSkipLimit3 [2].)
- `cypher_gram.y`: backtick-quoted identifiers (`\`name\``) are now
  accepted as `RETURN expr AS \`alias\`` and `UNWIND expr AS \`alias\``.
  (+1 TCK, Call1 [4].)
- `transform_func_aggregate.c`: `count(r)` on a variable-length-bound
  rel variable now resolves to `alias.start_id` instead of the
  non-existent `alias.id` on the recursive-CTE alias. (+1 TCK,
  Match9 [5].)

### Internal

- New `cypher_transform_context.optional_defer_pairs` array tracks
  T-0320 defer pairs across the rel handler → WHERE handler boundary.
- New buffer-level helper inserts text into a specific LEFT JOIN's ON
  by finding `' AS <alias>'` and the next JOIN keyword.
- All-time TCK conformance: 3486 → 3549 (+63 vs. 0.4.4); 91.5% of
  executable scenarios pass. Skipped 54 → 4.

### Known gaps filed as follow-ups

- `GQLITE-T-0320` (active) — multi-rel OPTIONAL MATCH needs combined-
  EXISTS for full-pattern semantics; Match7 [8]/[9]/[12]/[27] family.
- `GQLITE-T-0205` — Windows `timestamp()` returns 0 in some MATCH+SET
  / MERGE paths.
- `GQLITE-I-0043` — `transform_expression` rewrite (parent of the
  S7-S19 sql_builder migration series).

## [0.4.4] — 2026-04-18

Patch release resolving every sub-bug in GitHub issue #61 ("Cypher-to-SQL
translation bugs") and landing structural improvements in the cross-clause
dispatch layer so future sibling-path regressions are caught by tests.

### Fixed — data loss and incorrect results

- **#61.1 / GQLITE-T-0185**: `UNWIND [{id:"b"}] AS item MATCH (n:L {k: item.id}) RETURN n` returned every matching-label row instead of the UNWIND-bound one. UNWIND's list handler now serializes nested maps as JSON literals; the MATCH inline-property filter resolves property-access RHSes (e.g. `item.id`) through `var_ctx` to `json_extract(alias, '$.field')`; and UNWIND+MATCH+RETURN now routes to the transform pipeline instead of the MATCH-only handler.
- **#61.2 / GQLITE-T-0186**: `CREATE (a)-[:REL {prop: $p}]->(b)` silently stored NULL for `$param` relationship properties. Added `AST_NODE_PARAMETER` handling in the rel-create property loop mirroring the node path.
- **#61.3 / GQLITE-T-0187**: `MERGE … ON CREATE SET r.k = $p` / `ON MATCH SET r.k = $p` silently stored NULL on relationship variables. Removed the `not yet implemented` stub; `execute_set_items` was already edge-aware and is now wired from the MERGE entry points. Triggers `ON CREATE` when the MERGE produced a new edge or a new target endpoint.
- **#61.4 / GQLITE-T-0188**: `CREATE (n) SET n += {map}` / `MERGE (n) SET n += {map}` silently dropped SET. The SET code path was correct; the dispatcher was discarding the write-clause var_map before SET ran. Fix in GQLITE-I-0036.
- **#61.5 / GQLITE-T-0189**: `MATCH (a) MATCH (b) MERGE (a)-[r]->(b) SET r.x = v` raised `Unbound variable in SET: r`. Same dispatcher gap as #61.4.
- **#61.6 / GQLITE-T-0190**: `MATCH (a) MATCH (b) CREATE (a)-[:R]->(b)` produced a phantom anonymous target node; subsequent `MATCH (s)-[r]->(t) RETURN t.name` returned NULL. `execute_match_create_query` now iterates every MATCH clause in the query and unions bindings before CREATE runs.
- **#61.7 / GQLITE-T-0191**: `MATCH (n:L {k1:v1, k2:v2, k3:v3})` returned empty because the transform reused a single `_prop_<alias>` join for all three properties, producing a contradictory WHERE (`value = 'v1' AND value = 'v2' AND value = 'v3'`). Multi-property inline filters now emit a per-property `EXISTS` subquery keyed by each pair's own `pk.key`.

### Added — dispatcher plumbing (GQLITE-I-0036)

- New `execute_merge_clause_with_varmap`, `execute_match_merge_query_with_varmap`, `execute_multi_match_create_query_with_varmap`, `execute_multi_match_create_query`, and `bind_match_clause_into_varmap` helpers in `executor_internal.h`. Enable write-clause handlers to expose their `variable_map` so trailing `SET` / subsequent clauses can use the bindings.
- Dispatcher (`query_dispatch.c`) now threads var_maps through `CREATE + SET`, `MERGE + SET`, `MATCH+MERGE + SET`, `MATCH+CREATE + SET`, and `MATCH+MATCH+SET`. Pattern table `MATCH+SET` now forbids `MERGE`/`CREATE`/`WITH` so compound write patterns route correctly.
- Multi-MATCH binding aggregation: every `AST_NODE_MATCH` in the query is resolved and bindings are unioned (last-wins on same-name rebind) before the write clause runs.

### Added — test infrastructure (GQLITE-I-0035)

- `docs/testing/semantic-coverage-matrix.md`: write × target × value-source × scalar-type × read-back matrix with coverage census (~45 covered, handful of intentional gaps). Complements the existing syntax-coverage matrix.
- `tests/functional/39_issue_regression_tests.sql`: ~25 new regression entries (`#61.1` through `#61.7`, `T-0194` through `T-0198`, `T-0201` through `T-0203`) locking in end-to-end behaviour.
- `scripts/check-coverage-matrix.sh` + `coverage-matrix-check` CI job: blocks PRs that modify `src/backend/transform/` or `src/backend/executor/` without updating tests or the matrix. Override via `skip-coverage-matrix` label.
- `.github/pull_request_template.md`: PR checklist referencing the matrix.

### Changed

- `MATCH+RETURN` dispatch pattern now forbids `CLAUSE_UNWIND`; `UNWIND+MATCH+RETURN` routes to the generic transform pipeline so UNWIND is actually evaluated.
- First property pair of `MATCH (n {k1:v1, ...})` is still baked into the FROM-side JOIN; subsequent pairs now emit per-property `EXISTS` subqueries.

### Internal

- All 7 issue #61 sub-bugs tracked as `GQLITE-T-0185..T-0191`; all closed.
- GQLITE-I-0035 (Semantic Coverage Matrix) completed.
- GQLITE-I-0036 (Cross-clause variable-map threading) completed.

### Known gaps filed as follow-ups

- `GQLITE-T-0183` — UNWIND `$param` in CREATE/MERGE/SET write paths (pre-existing; distinct from #61.1 which was the read path).
- `GQLITE-T-0100` — Capability metadata API (issue #17).
- `GQLITE-T-0192` — Structured parse diagnostics + `validate(query)` API (issue #16).
- `GQLITE-T-0181` / `T-0182` / `T-0184` — pre-existing bugs, out of scope this release.

## [0.4.3] — 2026-04-17

- Spec compliance: address 5 Cypher gaps (merged from fix/59-spec-compliance-gaps).
- Internal: CALL subquery parameter binding, return-code checks, dead-code removal.

## [0.4.2] and earlier

See git history (`git log v0.4.2..v0.4.3`).
