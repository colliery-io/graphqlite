-- ========================================================================
-- Test 160: a MATCH starts at the end of the pattern that is pinned
--           (GQLITE-T-0559, GQLITE-T-0560)
-- ========================================================================
-- PURPOSE: A pattern whose right end alone has a lookup is matched from
--          that end, and a walk starts at the nodes its lookups give. The
--          plan must use the lookup and the answers must not change.
-- NOTE:    Assertions are hard: _assert has CHECK (ok = 1), so under
--          `sqlite3 -bail` any failed expectation aborts the run.
-- ========================================================================

.load ./build/graphqlite

SELECT '=== Test 160: pattern start end ===' as test_section;

CREATE TEMP TABLE _assert(name TEXT, ok INTEGER CHECK (ok = 1));

SELECT cypher('CREATE (a:A160 {i: 1, s: "x"})-[:N160 {w: 1}]->(b:A160:X160 {i: 2, s: "y"})-[:N160 {w: 2}]->(c:B160 {i: 3})-[:N160 {w: 3}]->(d:A160 {i: 4.0, l: [1, 2]}), (a)-[:M160]->(c), (d)-[:N160 {w: 4}]->(d)') as setup;

-- The answers, from each end
INSERT INTO _assert SELECT 'right end pinned by a property',
    json(cypher('MATCH (a:A160)-[r:N160]->(b {i: 3}) RETURN a.i AS a, r.w AS w, b.i AS b'))
    = json('[{"a":2,"w":2,"b":3}]');
INSERT INTO _assert SELECT 'right end pinned, incoming',
    json(cypher('MATCH (a)<-[r:N160]-(b {i: 1}) RETURN a.i AS a, b.i AS b'))
    = json('[{"a":2,"b":1}]');
INSERT INTO _assert SELECT 'right end pinned, undirected',
    json(cypher('MATCH (a)-[:N160]-(b {i: 2}) RETURN a.i AS a ORDER BY a'))
    = json('[{"a":1},{"a":3}]');
INSERT INTO _assert SELECT 'right end pinned by the WHERE',
    json(cypher('MATCH (a:A160)-[r]->(b) WHERE b.i = 3 RETURN a.i AS a, type(r) AS t ORDER BY a'))
    = json('[{"a":1,"t":"M160"},{"a":2,"t":"N160"}]');
INSERT INTO _assert SELECT 'two hops, types in order',
    json(cypher('MATCH (a)-[r:N160]->(m)-[q:N160]->(b {i: 3}) RETURN a.i AS a, r.w AS r, m.i AS m, q.w AS q'))
    = json('[{"a":1,"r":1,"m":2,"q":2}]');
INSERT INTO _assert SELECT 'right end bound by an earlier MATCH',
    json(cypher('MATCH (b {i: 3}) MATCH (a:A160)-->(b) RETURN a.i AS a ORDER BY a'))
    = json('[{"a":1},{"a":2}]');
INSERT INTO _assert SELECT 'right end carried by a WITH',
    json(cypher('MATCH (b {i: 3}) WITH b MATCH (a:A160)-->(b) RETURN a.i AS a ORDER BY a'))
    = json('[{"a":1},{"a":2}]');
INSERT INTO _assert SELECT 'named path keeps its order',
    json(cypher('MATCH p = (a)-[:N160]->(b {i: 2}) RETURN [n IN nodes(p) | n.i] AS n'))
    = json('[{"n":[1,2]}]');
INSERT INTO _assert SELECT 'named walk keeps its order',
    json(cypher('MATCH (a:A160 {s: "x"})-[r:N160*2..2]->(b {i: 3}) RETURN [x IN r | x.w] AS w'))
    = json('[{"w":[1,2]}]');
INSERT INTO _assert SELECT 'named walk, right end pinned, keeps its order',
    json(cypher('MATCH (a)-[r:N160*2..2]->(b {i: 3}) RETURN [x IN r | x.w] AS w'))
    = json('[{"w":[1,2]}]');
INSERT INTO _assert SELECT 'startNode and endNode do not change',
    json(cypher('MATCH (a)-[r:N160]->(b {i: 2}) RETURN startNode(r).i AS s, endNode(r).i AS e'))
    = json('[{"s":1,"e":2}]');
INSERT INTO _assert SELECT 'self-loop',
    json(cypher('MATCH (a:A160)-[r:N160]->(b) WHERE b.i = 4 RETURN a.i = b.i AS loop, r.w AS w ORDER BY w'))
    = json('[{"loop":true,"w":4}]');
INSERT INTO _assert SELECT 'walk to a pinned end',
    json(cypher('MATCH (a)-[:N160*1..3]->(b {i: 3}) RETURN a.i AS a ORDER BY a'))
    = json('[{"a":1},{"a":2}]');
INSERT INTO _assert SELECT 'write after a turned pattern',
    json(cypher('MATCH (a)-[:M160]->(b {i: 3}) SET a.seen = b.i RETURN a.i AS a, a.seen AS s'))
    = json('[{"a":1,"s":3}]');

-- A walk whose start the WHERE pins
INSERT INTO _assert SELECT 'walk, start in the WHERE',
    json(cypher('MATCH (a:A160)-[:N160*1..2]->(b) WHERE a.i = 1 RETURN b.i AS b ORDER BY b'))
    = json('[{"b":2},{"b":3}]');
INSERT INTO _assert SELECT 'walk, start in the WHERE of an earlier MATCH',
    json(cypher('MATCH (a:A160) WHERE a.i = 1 MATCH (a)-[:N160*1..2]->(b) RETURN b.i AS b ORDER BY b'))
    = json('[{"b":2},{"b":3}]');
INSERT INTO _assert SELECT 'walk, an integer finds a stored float',
    json(cypher('MATCH (a)-[:N160*1..1]->(b) WHERE a.i = 4 RETURN count(*) AS c'))
    = json('[{"c":1}]');
INSERT INTO _assert SELECT 'walk, a range and a second condition',
    json(cypher('MATCH (a)-[:N160*1..1]->(b) WHERE a.i >= 2 AND a.s = "y" RETURN b.i AS b'))
    = json('[{"b":3}]');
INSERT INTO _assert SELECT 'walk, an OR does not pin the start',
    json(cypher('MATCH (a)-[:N160*1..1]->(b) WHERE a.i = 1 OR a.i = 2 RETURN b.i AS b ORDER BY b'))
    = json('[{"b":2},{"b":3}]');
INSERT INTO _assert SELECT 'walk, number parameter',
    json(cypher('MATCH (a:A160)-[:N160*1..2]->(b) WHERE a.i = $i RETURN b.i AS b ORDER BY b', '{"i": 1}'))
    = json('[{"b":2},{"b":3}]');
INSERT INTO _assert SELECT 'walk, parameter on the left',
    json(cypher('MATCH (a)-[:N160*1..1]->(b) WHERE $s = a.s RETURN b.i AS b', '{"s": "y"}'))
    = json('[{"b":3}]');
INSERT INTO _assert SELECT 'walk, null parameter',
    json(cypher('MATCH (a)-[:N160*1..1]->(b) WHERE a.i = $i RETURN count(*) AS c', '{"i": null}'))
    = json('[{"c":0}]');
INSERT INTO _assert SELECT 'a WHERE in a subquery does not pin the outer walk',
    json(cypher('MATCH (a:A160) WITH a, COUNT { MATCH (a) WHERE a.i = 1 RETURN a } AS n MATCH (a)-[:N160*1..1]->(b) RETURN sum(n) AS n, count(*) AS c'))
    = json('[{"n":1,"c":3}]');

INSERT INTO _assert SELECT 'walk, start carried by a WITH',
    json(cypher('MATCH (a:A160) WHERE a.i = 1 WITH a MATCH (a)-[:N160*1..2]->(b) RETURN b.i AS b ORDER BY b'))
    = json('[{"b":2},{"b":3}]');
INSERT INTO _assert SELECT 'walk, start carried by two WITHs and a LIMIT',
    json(cypher('MATCH (`my n`:A160) WITH `my n` ORDER BY `my n`.i LIMIT 1 WITH `my n` AS a, 1 AS one MATCH (a)-[:N160*1..2]->(b) RETURN b.i AS b ORDER BY b'))
    = json('[{"b":2},{"b":3}]');
INSERT INTO _assert SELECT 'walk, a WITH of an optional node that is null',
    json(cypher('MATCH (x:B160) OPTIONAL MATCH (x)-[:NONE]->(a) WITH x, a MATCH (a)-[:N160*1..2]->(b) RETURN count(*) AS c'))
    = json('[{"c":0}]');
INSERT INTO _assert SELECT 'walk in a subquery, start carried by a WITH outside',
    json(cypher('MATCH (a:A160) WITH a WHERE a.i < 3 RETURN a.i AS a, COUNT { (a)-[:N160*1..2]->(:B160) } AS c ORDER BY a'))
    = json('[{"a":1,"c":1},{"a":2,"c":1}]');

-- The plans. Each lookup must drive: no scan of a table and no read of all
-- nodes with a label.
CREATE TEMP TABLE _sql AS
SELECT 'walk, label and property' AS name,
       cypher('EXPLAIN MATCH (a:A160 {i: 1})-[:N160*1..3]->(b) RETURN count(*)') AS out
UNION ALL SELECT 'walk, label and WHERE',
       cypher('EXPLAIN MATCH (a:A160)-[:N160*1..3]->(b) WHERE a.i = 1 RETURN count(*)')
UNION ALL SELECT 'walk, WHERE of an earlier MATCH',
       cypher('EXPLAIN MATCH (a:A160) WHERE a.i = 1 MATCH (a)-[:N160*1..3]->(b) RETURN count(*)');
INSERT INTO _assert SELECT name || ': the label filters the lookup',
    instr(json_extract(out, '$[0].column_0'), 'INTERSECT') = 0
    AND instr(json_extract(out, '$[0].column_0'), 'e.source_id IN (SELECT _a.node_id FROM (SELECT') > 0
    AND instr(json_extract(out, '$[0].column_0'), '_l.node_id = _a.node_id') > 0
FROM _sql;
INSERT INTO _assert SELECT 'the turned pattern is the pattern written from the other end',
    cypher('EXPLAIN MATCH (a:A160)-[:N160]->(b:A160 {i: 2}) RETURN count(*)')
    = cypher('EXPLAIN MATCH (b:A160 {i: 2})<-[:N160]-(a:A160) RETURN count(*)');
INSERT INTO _assert SELECT 'a pattern with both ends pinned stays as written',
    cypher('EXPLAIN MATCH (a {i: 1})-[:N160]->(b {i: 2}) RETURN count(*)')
    <> cypher('EXPLAIN MATCH (b {i: 2})<-[:N160]-(a {i: 1}) RETURN count(*)');

SELECT 'PASS: ' || count(*) || ' assertions' FROM _assert;
