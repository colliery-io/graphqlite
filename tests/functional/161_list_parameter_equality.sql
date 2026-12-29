-- ========================================================================
-- Test 161: a stored list or map against a list or map parameter
--           (GQLITE-T-0562)
-- ========================================================================
-- PURPOSE: `n.l = $l` compared JSON text, so the spacing of the caller's
--          JSON decided the answer. It compares the elements.
-- NOTE:    Assertions are hard: _assert has CHECK (ok = 1), so under
--          `sqlite3 -bail` any failed expectation aborts the run.
-- ========================================================================

.load ./build/graphqlite

SELECT '=== Test 161: list parameter equality ===' as test_section;

CREATE TEMP TABLE _assert(name TEXT, ok INTEGER CHECK (ok = 1));

SELECT cypher('CREATE (a:L161 {k: 1, l: [1, 2], s: ["a b", "c"], m: {x: 1, y: [2]}, t: "[1, 2]"})-[:E161 {l: [5, 6]}]->(b:L161 {k: 2, l: [3], t: "z"}), (:L161 {k: 3})') as setup;

INSERT INTO _assert SELECT 'equal, spaces: ' || p,
    json(cypher('MATCH (a:L161) WHERE a.l = $l RETURN a.k AS k', p)) = json('[{"k":1}]')
FROM (SELECT '{"l": [1, 2]}' AS p UNION ALL SELECT '{"l":[1,2]}' UNION ALL SELECT '{"l": [ 1 , 2 ]}');
INSERT INTO _assert SELECT 'parameter on the left',
    json(cypher('MATCH (a:L161) WHERE $l = a.l RETURN a.k AS k', '{"l": [1, 2]}')) = json('[{"k":1}]');
INSERT INTO _assert SELECT 'not equal; no list gives null',
    json(cypher('MATCH (a:L161) WHERE a.l <> $l RETURN a.k AS k', '{"l": [1, 2]}')) = json('[{"k":2}]');
INSERT INTO _assert SELECT 'strings with spaces',
    json(cypher('MATCH (a:L161) WHERE a.s = $l RETURN a.k AS k', '{"l": ["a b", "c"]}')) = json('[{"k":1}]');
INSERT INTO _assert SELECT 'order of the elements',
    json(cypher('MATCH (a:L161) WHERE a.l = $l RETURN a.k AS k', '{"l": [2, 1]}')) = json('[]');
INSERT INTO _assert SELECT 'map, keys in another order',
    json(cypher('MATCH (a:L161) WHERE a.m = $m RETURN a.k AS k', '{"m": {"y": [2], "x": 1}}')) = json('[{"k":1}]');
INSERT INTO _assert SELECT 'value in RETURN',
    json(cypher('MATCH (a:L161) RETURN a.l = $l AS e, a.l <> $l AS n ORDER BY a.k', '{"l": [1, 2]}'))
    = json('[{"e":true,"n":false},{"e":false,"n":true},{"e":null,"n":null}]');
INSERT INTO _assert SELECT 'a list is not a string or a number',
    json(cypher('MATCH (a:L161 {k: 1}) RETURN a.t = $l AS t, a.k = $l AS k, a.k <> $l AS nk', '{"l": [1, 2]}'))
    = json('[{"t":false,"k":false,"nk":true}]');
INSERT INTO _assert SELECT 'a string parameter is not a list',
    json(cypher('MATCH (a:L161 {k: 1}) RETURN a.t = $s AS t', '{"s": "[1, 2]"}')) = json('[{"t":true}]');
INSERT INTO _assert SELECT 'value carried by a WITH',
    json(cypher('MATCH (a:L161) WITH a.k AS k, a.l AS x WHERE x = $l RETURN k', '{"l": [1, 2]}')) = json('[{"k":1}]');
INSERT INTO _assert SELECT 'value carried by two WITHs',
    json(cypher('MATCH (a:L161) WITH a.k AS k, a.l AS x WITH k, x WHERE x = $l RETURN k', '{"l": [1, 2]}')) = json('[{"k":1}]');
INSERT INTO _assert SELECT 'WHERE on an alias of a WITH keeps the types',
    json(cypher('MATCH (a:L161 {k: 1}) WITH a.k = 1 AS b, a.l AS x, a.k AS k WHERE k = 1 AND b = true RETURN b, x, k'))
    = json('[{"b":true,"x":[1,2],"k":1}]');
INSERT INTO _assert SELECT 'relationship property',
    json(cypher('MATCH (a)-[r:E161]->(b) WHERE r.l = $l RETURN b.k AS k', '{"l": [5, 6]}')) = json('[{"k":2}]');
INSERT INTO _assert SELECT 'inline map',
    json(cypher('MATCH (a:L161 {l: $l}) RETURN a.k AS k', '{"l": [1, 2]}')) = json('[{"k":1}]');
INSERT INTO _assert SELECT 'inline map on the start of a walk',
    json(cypher('MATCH (a:L161 {l: $l})-[:E161*1..2]->(b) RETURN b.k AS k', '{"l": [1, 2]}')) = json('[{"k":2}]');
INSERT INTO _assert SELECT 'inline map on the start of a walk, no match',
    json(cypher('MATCH (a:L161 {l: $l})-[:E161*1..2]->(b) RETURN b.k AS k', '{"l": [9]}')) = json('[]');
INSERT INTO _assert SELECT 'WHERE on the start of a walk',
    json(cypher('MATCH (a:L161)-[:E161*1..2]->(b) WHERE a.l = $l RETURN b.k AS k', '{"l": [1, 2]}')) = json('[{"k":2}]');
INSERT INTO _assert SELECT 'null parameter',
    json(cypher('MATCH (a:L161) WHERE a.l = $l RETURN a.k AS k', '{"l": null}')) = json('[]');
INSERT INTO _assert SELECT 'scalar parameters as before',
    json(cypher('MATCH (a:L161) WHERE a.k = $k AND a.t = $t RETURN a.k AS k', '{"k": 2, "t": "z"}')) = json('[{"k":2}]');

INSERT INTO _assert SELECT 'number, boolean and string parameters keep their types: ' || p,
    json(cypher('MATCH (a:P161) WHERE a.v = $v RETURN a.k AS k ORDER BY k', p)) = json(want)
FROM (SELECT '{"v": 1}' AS p, '[{"k":1},{"k":2}]' AS want
      UNION ALL SELECT '{"v": 1.0}', '[{"k":1},{"k":2}]'
      UNION ALL SELECT '{"v": true}', '[{"k":3}]'
      UNION ALL SELECT '{"v": "1"}', '[{"k":4}]'
      UNION ALL SELECT '{"v": null}', '[]')
WHERE cypher('MERGE (:P161 {k: 1, v: 1}) MERGE (:P161 {k: 2, v: 1.0}) MERGE (:P161 {k: 3, v: true}) MERGE (:P161 {k: 4, v: "1"})') IS NOT NULL;
INSERT INTO _assert SELECT 'the lookup is only for an AND-ed condition: ' || q,
    json(cypher(q, '{"k": 1}')) = json(want)
FROM (SELECT 'MATCH (a:L161) WHERE a.k = $k OR a.k = 2 RETURN a.k AS k ORDER BY k' AS q, '[{"k":1},{"k":2}]' AS want
      UNION ALL SELECT 'MATCH (a:L161) WHERE NOT a.k = $k RETURN a.k AS k ORDER BY k', '[{"k":2},{"k":3}]'
      UNION ALL SELECT 'MATCH (a:L161 {k: 3}) OPTIONAL MATCH (b:L161) WHERE b.k = $k AND b.t = "none" RETURN a.k AS a, b.k AS b', '[{"a":3,"b":null}]'
      UNION ALL SELECT 'MATCH (a:L161) WITH a WHERE a.k = $k RETURN a.k AS k', '[{"k":1}]');

SELECT 'PASS: ' || count(*) || ' assertions' FROM _assert;
