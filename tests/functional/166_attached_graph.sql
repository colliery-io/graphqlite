-- ========================================================================
-- Test 166: a graph in an attached database (GQLITE-T-0568)
-- ========================================================================
-- PURPOSE: MATCH ... FROM graph gives the answer that the same query gives
--          when the attached file is opened directly. Labels, properties of
--          null, aggregates, paths and EXISTS read the tables of the main
--          graph before, and a SET or DELETE changed the main graph.
--          A query that uses the two graphs gives the correct answer or a
--          MultiGraphError. An attached graph is read-only.
-- NOTE:    Assertions are hard: _assert has CHECK (ok = 1), so under
--          `sqlite3 -bail` any failed expectation aborts the run.
-- ========================================================================

SELECT '=== Test 166: attached graph ===' as test_section;

.shell rm -f test_attached_166.db
.open test_attached_166.db
.load ./build/graphqlite
SELECT cypher('CREATE (:Pad), (:Pad), (a:Person {name: "Alice", age: 30}), (b:Person:Admin {name: "Bob", age: 40, score: 1.5}), (c:Person {name: "Carol"}), (a)-[:KNOWS {since: 2020}]->(b), (b)-[:KNOWS {since: 2021}]->(c)') as attached_setup;

CREATE TABLE q166(q TEXT, r TEXT);
INSERT INTO q166(q) VALUES
  ('MATCH (n:Person)@ RETURN n ORDER BY n.name'),
  ('MATCH (n)@ RETURN labels(n) AS l, count(*) AS c ORDER BY c DESC, l'),
  ('MATCH (n:Person)@ RETURN n.name AS n, n.age AS a, n.score AS s ORDER BY n'),
  ('MATCH (n:Person)@ RETURN sum(n.age) AS s, avg(n.age) AS a, min(n.age) AS i, max(n.name) AS m, count(n.score) AS c'),
  ('MATCH (n:Person)@ WHERE n:Admin RETURN n.name AS n'),
  ('MATCH (n:Person)@ WHERE n.age > 35 OR n.age IS NULL RETURN n.name AS n ORDER BY n'),
  ('MATCH (n:Person)@ WHERE (n)-[:KNOWS]->() RETURN n.name AS n ORDER BY n'),
  ('MATCH (n:Person)@ WHERE EXISTS { MATCH (n)-[:KNOWS]->(m) WHERE m.age = 40 } RETURN n.name AS n'),
  ('MATCH (n:Person)@ RETURN n.name AS n, COUNT { (n)-[:KNOWS]-() } AS c ORDER BY n'),
  ('MATCH (n:Person)@ RETURN n.name AS n, [(n)-[:KNOWS]->(m) | m.name] AS l ORDER BY n'),
  ('MATCH (a)-[r:KNOWS]->(b)@ RETURN a.name AS a, r, type(r) AS t, r.since AS s, b.name AS b ORDER BY s'),
  ('MATCH p = (a:Person {name: "Alice"})-[:KNOWS*1..2]->(b)@ RETURN p, length(p) AS l ORDER BY l'),
  ('MATCH (n:Person)@ RETURN properties(n) AS p, keys(n) AS k ORDER BY n.name'),
  ('MATCH (n:Person)@ WITH n ORDER BY n.name LIMIT 2 RETURN collect(n.name) AS l'),
  ('MATCH (a:Person)@ OPTIONAL MATCH (a)-[:KNOWS]->(b)@ RETURN a.name AS a, b.name AS b ORDER BY a');
UPDATE q166 SET r = cypher(replace(q, '@', ''));

.open :memory:
.load ./build/graphqlite
CREATE TEMP TABLE _assert(name TEXT, ok INTEGER CHECK (ok = 1));
-- The same ids have different labels, properties and types in this graph
SELECT cypher('CREATE (d:Dog {name: "Rex", age: 3}), (e:Dog {name: "Fido", age: 5}), (f:Person {name: "Mallory", age: 99}), (g:Cat {name: "Tom"}), (h:Cat {name: "Kit", age: 1}), (d)-[:CHASES {since: 1}]->(g), (g)-[:CHASES {since: 2}]->(e)') as main_setup;
ATTACH DATABASE 'test_attached_166.db' AS social;

INSERT INTO _assert SELECT 'same as direct: ' || q,
    cypher(replace(q, '@', ' FROM social')) = r FROM social.q166;
INSERT INTO _assert SELECT 'the main graph still answers for itself',
    json(cypher('MATCH (n:Person) RETURN n.name AS n')) = json('[{"n":"Mallory"}]');

-- The attached graph is read-only, and the two graphs do not share a node
CREATE TEMP TABLE _before AS
  SELECT (SELECT group_concat(node_id || label) FROM main.node_labels) AS ml,
         (SELECT group_concat(node_id || label) FROM social.node_labels) AS sl,
         (SELECT group_concat(node_id || value) FROM main.node_props_int) AS mi,
         (SELECT group_concat(node_id || value) FROM social.node_props_int) AS si,
         (SELECT group_concat(id || type) FROM main.edges) AS me,
         (SELECT group_concat(id || type) FROM social.edges) AS se;
CREATE TEMP TABLE _refused(q TEXT);
INSERT INTO _refused VALUES
  ('MATCH (n:Person) FROM social SET n.age = 1'),
  ('MATCH (n:Person) FROM social SET n:Admin'),
  ('MATCH (n:Person) FROM social REMOVE n.age'),
  ('MATCH (n:Person) FROM social DETACH DELETE n'),
  ('MATCH (a)-[r]->(b) FROM social DELETE r'),
  ('MATCH (n:Person) FROM social WITH n AS k SET k.age = 1'),
  ('MATCH (n:Person) FROM social WITH collect(n) AS l FOREACH (k IN l | SET k.age = 1)'),
  ('MATCH (n:Person) FROM social CREATE (n)-[:X]->(:Y)'),
  ('MATCH (d:Dog) MATCH (n:Person) FROM social MERGE (d)-[:K]->(n)'),
  ('MATCH (n:Person) FROM social CREATE (:Copy {name: n.name})'),
  ('MATCH (a) FROM social MATCH (a)-[r]->(b) RETURN b.name');
INSERT INTO _assert SELECT 'refused: ' || q, cypher_validate(q) LIKE '%MultiGraphError%' FROM _refused;
INSERT INTO _assert SELECT 'no data changed',
    ml = (SELECT group_concat(node_id || label) FROM main.node_labels)
    AND sl = (SELECT group_concat(node_id || label) FROM social.node_labels)
    AND mi = (SELECT group_concat(node_id || value) FROM main.node_props_int)
    AND si = (SELECT group_concat(node_id || value) FROM social.node_props_int)
    AND me = (SELECT group_concat(id || type) FROM main.edges)
    AND se = (SELECT group_concat(id || type) FROM social.edges) FROM _before;

-- The two graphs in one query
INSERT INTO _assert SELECT 'a property of each graph',
    json(cypher('MATCH (d:Dog {name: "Rex"}) MATCH (n:Person {name: "Bob"}) FROM social RETURN d.name AS d, n.name AS n, n.age AS a')) = json('[{"d":"Rex","n":"Bob","a":40}]');
SELECT cypher('MATCH (n:Person) FROM social WITH n.name AS nm, n.age AS ag CREATE (:Copy {name: nm, age: ag})') as copied;
INSERT INTO _assert SELECT 'WITH copies values to the main graph',
    json(cypher('MATCH (c:Copy) RETURN c.name AS n, c.age AS a ORDER BY n')) = json('[{"n":"Alice","a":30},{"n":"Bob","a":40},{"n":"Carol","a":null}]');

SELECT 'PASS: ' || count(*) || ' assertions' FROM _assert;
DETACH DATABASE social;
.shell rm -f test_attached_166.db
