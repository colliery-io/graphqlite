-- ========================================================================
-- Test 165: ORDER BY, SKIP and LIMIT in a UNION (GQLITE-T-0571)
-- ========================================================================
-- PURPOSE: ORDER BY, SKIP and LIMIT belong to the branch that they end. In
--          the first branch they were an SQL error. After the last branch
--          they applied to the full result. CALL { ... UNION ... } is the
--          form that sorts the full result.
-- NOTE:    Assertions are hard: _assert has CHECK (ok = 1), so under
--          `sqlite3 -bail` any failed expectation aborts the run.
-- ========================================================================

.load ./build/graphqlite

SELECT '=== Test 165: ORDER BY and LIMIT in a UNION ===' as test_section;

CREATE TEMP TABLE _assert(name TEXT, ok INTEGER CHECK (ok = 1));

SELECT cypher('UNWIND [2, 3, 1] AS i CREATE (:A165 {i: i}), (:B165 {i: i * 10})') as setup;

INSERT INTO _assert SELECT 'in the first branch',
    json(cypher('MATCH (a:A165) RETURN a.i AS n ORDER BY n LIMIT 2 UNION ALL RETURN 9 AS n')) = json('[{"n":1},{"n":2},{"n":9}]');
INSERT INTO _assert SELECT 'in the last branch',
    json(cypher('RETURN 9 AS n UNION ALL MATCH (a:A165) RETURN a.i AS n ORDER BY n DESC LIMIT 1')) = json('[{"n":9},{"n":3}]');
INSERT INTO _assert SELECT 'in the two branches',
    json(cypher('MATCH (a:A165) RETURN a.i AS n ORDER BY n SKIP 1 UNION ALL MATCH (b:B165) RETURN b.i AS n ORDER BY n DESC SKIP 1 LIMIT 1')) = json('[{"n":2},{"n":3},{"n":20}]');
INSERT INTO _assert SELECT 'UNION removes duplicates after LIMIT',
    (SELECT json_group_array(n) FROM (SELECT json_extract(value, '$.n') AS n FROM json_each(cypher('MATCH (a:A165) RETURN a.i AS n ORDER BY n LIMIT 1 UNION MATCH (a:A165) RETURN a.i AS n ORDER BY n LIMIT 2')) ORDER BY 1)) = '[1,2]';
INSERT INTO _assert SELECT 'three branches',
    json(cypher('MATCH (a:A165) RETURN a.i AS n ORDER BY n LIMIT 1 UNION ALL MATCH (b:B165) RETURN b.i AS n ORDER BY n LIMIT 1 UNION ALL RETURN 7 AS n LIMIT 1')) = json('[{"n":1},{"n":10},{"n":7}]');
INSERT INTO _assert SELECT 'nodes',
    json_extract(cypher('MATCH (a:A165) RETURN a AS n ORDER BY a.i DESC LIMIT 1 UNION ALL MATCH (b:B165) RETURN b AS n ORDER BY b.i LIMIT 1'), '$[0].n.properties.i', '$[1].n.properties.i') = '[3,10]';
INSERT INTO _assert SELECT 'CALL sorts the full result',
    json(cypher('CALL { MATCH (a:A165) RETURN a.i AS n UNION MATCH (b:B165) RETURN b.i AS n } RETURN n ORDER BY n DESC LIMIT 4')) = json('[{"n":30},{"n":20},{"n":10},{"n":3}]');

SELECT 'PASS: ' || count(*) || ' assertions' FROM _assert;
