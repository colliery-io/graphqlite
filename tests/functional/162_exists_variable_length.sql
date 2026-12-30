-- ========================================================================
-- Test 162: a variable-length pattern in WHERE and EXISTS { } (GQLITE-T-0566)
-- ========================================================================
-- PURPOSE: The pattern predicate gives the answer of MATCH:
--          - a walk can visit a node again, but not a relationship
--          - an undirected walk can come back to its start
--          - the WHERE of EXISTS { pattern WHERE ... } is applied
--          - the start can be the variable of a list comprehension
--          - a label on a node of the outer scope is valid in the body
--          "Is there a path" must also not enumerate the paths of a graph
--          with cycles: that did not end.
-- NOTE:    Assertions are hard: _assert has CHECK (ok = 1), so under
--          `sqlite3 -bail` any failed expectation aborts the run.
-- ========================================================================

.load ./build/graphqlite

SELECT '=== Test 162: variable-length pattern in EXISTS ===' as test_section;

CREATE TEMP TABLE _assert(name TEXT, ok INTEGER CHECK (ok = 1));

-- 0 -> 1 -> 2 -> 0 (a cycle), 2 -> 3, and 4 <-> 5 on their own
SELECT cypher('CREATE (a:A162 {i: 0}), (b:B162 {i: 1}), (c:B162 {i: 2, k: 1}), (d:A162 {i: 3}), (e:C162 {i: 4}), (f:C162 {i: 5}), (a)-[:R162]->(b), (b)-[:R162]->(c), (c)-[:R162]->(a), (c)-[:R162]->(d), (e)-[:R162]->(f)') as setup;

-- The walk visits a node again
INSERT INTO _assert SELECT 'four hops from 2 to 3 pass 2 two times',
    json(cypher('MATCH (a {i: 2}), (b {i: 3}) RETURN EXISTS { (a)-[:R162*4]->(b) } AS x')) = json('[{"x":true}]');
INSERT INTO _assert SELECT 'the same in WHERE',
    json(cypher('MATCH (a {i: 2}), (b {i: 3}) WHERE (a)-[:R162*4]->(b) RETURN count(*) AS n')) = json('[{"n":1}]');
INSERT INTO _assert SELECT 'five hops need a relationship two times',
    json(cypher('MATCH (a {i: 0}), (b {i: 2}) WHERE (a)-[:R162*5]->(b) RETURN count(*) AS n')) = json('[{"n":0}]');
INSERT INTO _assert SELECT 'three hops, each start',
    json(cypher('MATCH (a) WHERE (a)-[:R162*3]->() RETURN a.i AS i ORDER BY i')) = json('[{"i":0},{"i":1},{"i":2}]');
INSERT INTO _assert SELECT 'a cycle back to the start',
    json(cypher('MATCH (a) WHERE (a)-[:R162*]->(a) RETURN a.i AS i ORDER BY i')) = json('[{"i":0},{"i":1},{"i":2}]');

-- Undirected
INSERT INTO _assert SELECT 'an undirected walk back to the start needs a cycle',
    json(cypher('MATCH (a) WHERE (a)-[:R162*]-(a) RETURN a.i AS i ORDER BY i')) = json('[{"i":0},{"i":1},{"i":2}]');
INSERT INTO _assert SELECT 'one relationship is not a walk there and back',
    json(cypher('MATCH (e:C162) WHERE (e)-[:R162*2]-(e) RETURN count(e) AS n')) = json('[{"n":0}]');
INSERT INTO _assert SELECT 'undirected reachability',
    json(cypher('MATCH (d {i: 3}), (b) WHERE (d)-[:R162*]-(b) RETURN b.i AS i ORDER BY i')) = json('[{"i":0},{"i":1},{"i":2}]');

-- Ranges
INSERT INTO _assert SELECT 'zero hops reach the start',
    json(cypher('MATCH (d {i: 3}), (b) WHERE (d)-[:R162*0..]->(b) RETURN b.i AS i')) = json('[{"i":3}]');
INSERT INTO _assert SELECT 'a maximum',
    json(cypher('MATCH (a {i: 0}), (b) WHERE (a)-[:R162*1..2]->(b) RETURN b.i AS i ORDER BY i')) = json('[{"i":1},{"i":2}]');
INSERT INTO _assert SELECT 'NOT, against the arrow',
    json(cypher('MATCH (a) WHERE NOT (a)<-[:R162*]-() RETURN a.i AS i ORDER BY i')) = json('[{"i":4}]');

-- Only the right end is bound
INSERT INTO _assert SELECT 'the bound end is on the right',
    json(cypher('MATCH (a) WHERE (:B162)-[:R162*2]->(a) RETURN a.i AS i ORDER BY i')) = json('[{"i":0},{"i":1},{"i":3}]');
INSERT INTO _assert SELECT 'no end is bound',
    json(cypher('MATCH (d {i: 3}) RETURN EXISTS { (:C162)-[:R162*2]->() } AS a, EXISTS { (:B162)-[:R162*2]->() } AS b')) = json('[{"a":false,"b":true}]');

-- The inner WHERE, and the variable of a list comprehension
INSERT INTO _assert SELECT 'the inner WHERE is applied',
    json(cypher('MATCH (a) WHERE EXISTS { (a)-[:R162*2]->(x) WHERE x.k = 1 } RETURN a.i AS i')) = json('[{"i":0}]');
INSERT INTO _assert SELECT 'from the variable of a list comprehension',
    json(cypher('MATCH (n) WITH n ORDER BY n.i WITH collect(n) AS l RETURN [x IN l WHERE (x)-[:R162*3]->() | x.i] AS i')) = json('[{"i":[0,1,2]}]');
INSERT INTO _assert SELECT 'after WITH',
    json(cypher('MATCH (a) WITH a WHERE (a)-[:R162*3]->() RETURN count(a) AS n')) = json('[{"n":3}]');

-- EXISTS { MATCH } with a label on a node of the outer scope
INSERT INTO _assert SELECT 'a label on a bound node in the body',
    json(cypher('MATCH (a {i: 0}), (b) WHERE EXISTS { MATCH (a)-[:R162*]->(b:B162) } RETURN b.i AS i ORDER BY i')) = json('[{"i":1},{"i":2}]');

-- 60 nodes with 4 relationships each, and a node that nothing reaches. The
-- number of paths is too large to list: this ends only if nodes are visited
-- one time.
SELECT cypher('UNWIND range(0, 59) AS i CREATE (:P162 {i: i})') as dense_nodes;
SELECT cypher('MATCH (a:P162), (b:P162) WHERE b.i IN [(a.i + 1) % 60, (a.i * 7 + 3) % 60, (a.i * 11 + 5) % 60, (a.i * 13 + 8) % 60] CREATE (a)-[:Q162]->(b)') as dense_edges;
SELECT cypher('CREATE (:Z162)') as alone;
INSERT INTO _assert SELECT 'no path in a graph with many cycles',
    json(cypher('MATCH (a:P162), (z:Z162) WHERE (a)-[:Q162*]->(z) OR (a)-[:Q162*]-(z) OR (a)-[:Q162*1..30]->(z) RETURN count(a) AS n')) = json('[{"n":0}]');
INSERT INTO _assert SELECT 'the walk starts at the bound node, not at each relationship',
    cypher('EXPLAIN MATCH (a), (b) WHERE (a)-[:R162*2]->(b) RETURN count(*)') LIKE '%WHERE e.source_id = \_gql\_default\_alias\_0.id%' ESCAPE '\';

SELECT 'PASS: ' || count(*) || ' assertions' FROM _assert;
