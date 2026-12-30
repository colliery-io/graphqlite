# GraphQLite Cypher Coverage Matrix

Cross-reference of the openCypher specification against GraphQLite's implementation.
Each entry says whether the Cypher parser accepts the syntax and the query runs.
For the user reference, see `docs/src/content/docs/reference/cypher.md`.

**Legend:** `[x]` = supported, `[ ]` = not supported, `[N/A]` = out of scope for embedded SQLite

---

## 1. Reading Clauses

- [x] `MATCH` -- pattern matching with nodes, relationships, properties, labels
- [x] `OPTIONAL MATCH` -- null-padded match for missing patterns
- [x] `WHERE` -- predicate filtering on MATCH and WITH

## 2. Writing Clauses

- [x] `CREATE` -- nodes and relationships with properties
- [x] `CREATE` with properties -- `CREATE (n:Label {key: value})`
- [x] `MERGE` -- upsert semantics
- [x] `MERGE ON CREATE SET` -- actions on creation
- [x] `MERGE ON MATCH SET` -- actions on match
- [x] `SET` property -- `SET n.prop = value`
- [x] `SET` label -- `SET n:Label`
- [x] `SET` from map -- `SET n = {map}` (replace) and `SET n += {map}` (merge)
- [x] `DELETE` -- node and relationship deletion
- [x] `DETACH DELETE` -- cascade delete
- [x] `REMOVE` property -- `REMOVE n.prop`
- [x] `REMOVE` label -- `REMOVE n:Label`
- [x] `FOREACH` -- iterate and execute updates

## 3. Sub-clauses / Projecting / Composition

- [x] `RETURN` -- result projection
- [x] `RETURN *` -- return all variables
- [x] `RETURN DISTINCT` -- deduplicate
- [x] `RETURN ... AS` -- aliases
- [x] `WITH` -- intermediate projection with scope transition
- [x] `WITH DISTINCT` -- deduplicate intermediates
- [x] `UNWIND` -- list expansion
- [x] `ORDER BY` -- ASC/DESC sorting
- [x] `SKIP` -- pagination offset
- [x] `LIMIT` -- result count limit
- [x] `UNION` -- deduplicated combination
- [x] `UNION ALL` -- all-rows combination
- [x] `CALL { subquery }` -- subquery evaluation
- [ ] `CALL { } IN TRANSACTIONS` -- batched transactional subquery
- [x] `CALL procedure YIELD` -- graph algorithms only
- [x] `LOAD CSV` -- local files
- [x] `LOAD CSV WITH HEADERS` -- each row is a map
- [ ] `FINISH` -- Cypher 25
- [ ] `USE` -- Cypher 25
- [ ] `LET` -- Cypher 25
- [ ] `NEXT` -- Cypher 25
- [x] `EXPLAIN` -- the generated SQL

## 4. Pattern Syntax

### 4.1 Node Patterns
- [x] `()` -- anonymous node
- [x] `(n)` -- bound variable
- [x] `(n:Label)` -- single label
- [x] `(n:Label1:Label2)` -- multiple labels (AND)
- [x] `(n:Label1|Label2)` -- label disjunction (OR)
- [ ] `(!Label)` -- label negation
- [x] `(n {prop: value})` -- inline properties
- [x] `(n:Label {prop: value})` -- label + properties

### 4.2 Relationship Patterns
- [x] `--` -- bare undirected
- [x] `-->` -- bare directed right
- [x] `<--` -- bare directed left
- [x] `-[r]-` -- undirected with variable
- [x] `-[r]->` -- directed right
- [x] `<-[r]-` -- directed left
- [x] `-[r:TYPE]-` -- typed relationship
- [x] `-[r:TYPE1|TYPE2]-` -- type disjunction
- [x] `-[r {prop: value}]-` -- relationship properties
- [x] `-[r:TYPE {prop: value}]->` -- typed with properties

### 4.3 Variable-Length Patterns
- [x] `-[*]->` -- any length
- [x] `-[*2]->` -- exact length
- [x] `-[*2..5]->` -- range
- [x] `-[*..5]->` -- max only
- [x] `-[*2..]->` -- min only
- [ ] Quantified path patterns (`{m,n}`, `+`, `*`) -- Cypher 25

### 4.4 Path Patterns
- [x] `p = (a)-[r]->(b)` -- path variable binding
- [x] `shortestPath((a)-[*]-(b))` -- single shortest
- [x] `allShortestPaths((a)-[*]-(b))` -- all shortest
- [ ] `SHORTEST k` -- Cypher 25
- [ ] `ANY` path -- Cypher 25

### 4.5 Match Modes
- [ ] `DIFFERENT RELATIONSHIPS`
- [ ] `REPEATABLE ELEMENTS`

## 5. Operators

### 5.1 Mathematical
- [x] `+` addition
- [x] `-` subtraction
- [x] `*` multiplication
- [x] `/` division
- [x] `%` modulo
- [x] `^` exponentiation (the result is a float)

### 5.2 Comparison
- [x] `=` equality
- [x] `<>` inequality (also `!=`)
- [x] `<` / `>` / `<=` / `>=`
- [x] `IS NULL`
- [x] `IS NOT NULL`

### 5.3 Boolean
- [x] `AND`
- [x] `OR`
- [x] `XOR`
- [x] `NOT`

### 5.4 String
- [x] `STARTS WITH`
- [x] `ENDS WITH`
- [x] `CONTAINS`
- [x] `=~` regex match
- [ ] `IS NORMALIZED` -- Cypher 25

### 5.5 String Concatenation
- [x] `+` string concatenation (mapped to `||` in SQL)
- [ ] `||` Cypher 25 concatenation operator

### 5.6 List
- [x] `IN` list membership
- [x] `+` list concatenation
- [x] `[]` element access by index
- [x] `[start..end]` list slicing
- [x] `[start..]` / `[..end]` partial slicing

### 5.7 Property
- [x] `.` static property access (`n.name`)
- [x] `[]` dynamic property access (`n['name']`)
- [x] Nested property access (`n.a.b` via json_extract)

### 5.8 Label/Type
- [x] `:Label` in pattern
- [x] `:TYPE` relationship type in pattern
- [x] `n:Label` predicate in WHERE
- [ ] `IS ::` type predicate -- Cypher 25

### 5.9 Temporal
- [x] Duration arithmetic (`+`, `-`, `*`, `/` with durations)

### 5.10 Other
- [x] `DISTINCT`
- [x] `CASE WHEN THEN ELSE END` (simple and searched)

## 6. Expressions

### 6.1 CASE
- [x] Simple CASE: `CASE expr WHEN value THEN result`
- [x] Generic CASE: `CASE WHEN predicate THEN result`
- [ ] Extended CASE with `IS TYPED` -- Cypher 25

### 6.2 List Comprehensions
- [x] `[x IN list | expression]`
- [x] `[x IN list WHERE predicate]`
- [x] `[x IN list WHERE predicate | expression]`

### 6.3 Pattern Comprehensions
- [x] `[(n)-[:REL]->(m) | m.prop]`
- [x] `[(n)-[:REL]->(m) WHERE predicate | expression]`

### 6.4 Map Projections
- [x] `n {.prop1, .prop2}`
- [x] `n {.*}`
- [x] `n {.prop, key: value}`
- [x] `n {variable}` -- variable selector

### 6.5 Subquery Expressions
- [x] `EXISTS { (n)-[r]->(m) }` -- pattern existence (via EXISTS)
- [x] `COUNT { MATCH pattern }` -- count subquery (also `COUNT { pattern [WHERE ...] }`)
- [ ] `COLLECT { MATCH pattern RETURN expr }` -- collect subquery

### 6.6 Literals
- [x] Integer literals (decimal, hex `0x2A`)
- [x] Float literals (`3.14`)
- [x] String literals (single and double quoted)
- [x] Boolean: `true`, `false`
- [x] `null`
- [x] List literals: `[1, 2, 3]`
- [x] Map literals: `{key: 'value'}`
- [x] Octal integer literals (`0o52`)
- [x] Scientific notation (`6.022e23`)

### 6.7 Parameters
- [x] `$param` -- named parameters
- [ ] `$($expression)` -- dynamic parameters (Cypher 25)

## 7. Functions

### 7.1 Predicate Functions
- [x] `exists(expr)` -- property/pattern existence
- [x] `isEmpty(expr)`
- [x] `all(x IN list WHERE pred)`
- [x] `any(x IN list WHERE pred)`
- [x] `none(x IN list WHERE pred)`
- [x] `single(x IN list WHERE pred)`

### 7.2 Scalar Functions
- [x] `coalesce(expr, ...)`
- [x] `id(node_or_rel)`
- [x] `elementId(node_or_rel)`
- [x] `type(relationship)`
- [x] `labels(node)`
- [x] `keys(node_rel_or_map)`
- [x] `properties(node_or_rel)`
- [x] `startNode(relationship)`
- [x] `endNode(relationship)`
- [x] `size(list_or_string)`
- [x] `length(path)`
- [x] `head(list)`
- [x] `last(list)`
- [x] `timestamp()`
- [x] `randomUUID()`
- [x] `nullIf(expr, expr)`
- [x] `valueType(expr)`
- [x] `char_length(string)`

### 7.3 Type Conversion
- [x] `toInteger(expr)`
- [x] `toIntegerOrNull(expr)`
- [x] `toFloat(expr)`
- [x] `toFloatOrNull(expr)`
- [x] `toBoolean(expr)`
- [x] `toBooleanOrNull(expr)`
- [x] `toString(expr)`
- [x] `toStringOrNull(expr)`
- [ ] `toBooleanList(list)` / `toFloatList` / `toIntegerList` / `toStringList`

### 7.4 Aggregating Functions
- [x] `count(expr)` / `count(*)` / `count(DISTINCT expr)`
- [x] `sum(expr)`
- [x] `avg(expr)`
- [x] `min(expr)`
- [x] `max(expr)`
- [x] `collect(expr)` / `collect(DISTINCT expr)`
- [x] `stDev(expr)` / `stDevP(expr)`
- [x] `percentileCont(expr, pct)` / `percentileDisc(expr, pct)`

### 7.5 List Functions
- [x] `range(start, end [, step])`
- [x] `reverse(list)`
- [x] `tail(list)`
- [x] `head(list)`
- [x] `last(list)`
- [x] `size(list)`
- [x] `reduce(acc = init, x IN list | expr)`
- [x] `nodes(path)`
- [x] `relationships(path)`
- [x] `keys(map)`
- [x] `labels(node)`

### 7.6 Math -- Numeric
- [x] `abs(expr)`
- [x] `ceil(expr)`
- [x] `floor(expr)`
- [x] `round(expr)` / `round(expr, precision)`
- [ ] `round(expr, precision, mode)`
- [x] `sign(expr)`
- [x] `rand()`
- [x] `isNaN(expr)`

### 7.7 Math -- Logarithmic
- [x] `e()`
- [x] `exp(expr)`
- [x] `log(expr)`
- [x] `log10(expr)`
- [x] `sqrt(expr)`

### 7.8 Math -- Trigonometric
- [x] `pi()`
- [x] `sin()` / `cos()` / `tan()`
- [x] `asin()` / `acos()` / `atan()`
- [x] `atan2(y, x)`
- [x] `cot(expr)`
- [x] `sinh()` / `cosh()` / `tanh()` / `coth()`
- [x] `degrees(expr)` / `radians(expr)`
- [x] `haversin(expr)`

### 7.9 String Functions
- [x] `toUpper(string)` / `toLower(string)`
- [x] `trim()` / `ltrim()` / `rtrim()`
- [x] `btrim()`
- [x] `replace(string, search, replacement)`
- [x] `substring(string, start [, length])`
- [x] `left(string, n)` / `right(string, n)`
- [x] `split(string, delimiter)`
- [x] `reverse(string)`
- [x] `size(string)`
- [ ] `normalize(string)`

### 7.10 Temporal Functions
- [x] `date()` -- current date
- [x] `date({year, month, day})` -- construct
- [x] `date(string)` -- parse
- [x] `time()` -- current time
- [x] `datetime()` / `localdatetime()` -- current datetime
- [x] Temporal construction from maps
- [x] `duration()` -- duration type
- [x] Temporal truncation functions
- [x] Temporal arithmetic

### 7.11 Spatial Functions
- [x] `point()` -- Cartesian and WGS-84
- [x] `point.distance()` / `distance()`
- [x] `point.withinBBox()`

### 7.12 Path Functions
- [x] `length(path)`
- [x] `nodes(path)`
- [x] `relationships(path)`

### 7.13 JSON/Graph Extensions (GraphQLite-specific)
- [x] `json_get(json, path)` / `jsonGet()`
- [x] `json_keys(json)` / `jsonKeys()`
- [x] `json_type(json)` / `jsonType()`
- [x] `pageRank()` / `topPageRank()` / `personalizedPageRank()`
- [x] `labelPropagation()` / `communities()` / `communityOf()` / `communityMembers()` / `communityCount()`
- [x] `graph()` -- multi-graph reference

## 8. Data Types

### Supported Property Types
- [x] BOOLEAN (stored in `node_props_bool`)
- [x] INTEGER (stored in `node_props_int`)
- [x] FLOAT (stored in `node_props_real`)
- [x] STRING (stored in `node_props_text`)
- [x] JSON/MAP (stored in `node_props_json`)
- [x] LIST (stored as JSON in `node_props_json`)
- [x] DATE / TIME / DATETIME
- [x] DURATION
- [x] POINT (spatial)

### Structural Types
- [x] NODE (via `nodes` + `node_labels` + property tables)
- [x] RELATIONSHIP (via `edges` + property tables)
- [x] PATH (via ordered node/edge sequences)

## 9-12. Schema, Constraints, Procedures, Admin

- [x] Node indexes -- a record only, because each property is already indexed
- [ ] Relationship indexes
- [x] Node constraints -- `IS UNIQUE` and `IS NOT NULL`
- [ ] Relationship constraints
- [N/A] Procedures other than the graph algorithms
- [N/A] User/role management -- SQLite is single-user
- [N/A] Database management -- handled by SQLite file system
- [N/A] Transaction management -- SQLite handles internally

## 13. Query Modifiers

- [x] `EXPLAIN` -- the generated SQL
- [x] `PROFILE` -- the plan, rows and time
- [x] `//` line comments
- [x] `/* */` block comments
- [x] Backtick-quoted identifiers
- [x] Escaped Unicode `\uXXXX`
- [x] `AS` aliasing
- [x] `*` wildcard in RETURN/WITH
- [x] `FROM` graph selection (multi-graph)

---

## Remaining Gaps

- `CALL { } IN TRANSACTIONS`
- `COLLECT { }` subqueries
- `||` concatenation
- Label negation (`!Label`)
- `toBooleanList`, `toFloatList`, `toIntegerList` and `toStringList`
- `normalize()`, and `round()` with a rounding mode
- Relationship indexes and constraints
- Cypher 25 clauses, quantified path patterns and match modes
