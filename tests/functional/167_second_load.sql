-- ========================================================================
-- Test 167: a second load of the extension (GQLITE-T-0573)
-- ========================================================================
-- PURPOSE: To load the extension again on the same connection changes
--          nothing. It freed the executor, and each later query failed.
-- NOTE:    Assertions are hard: _assert has CHECK (ok = 1), so under
--          `sqlite3 -bail` any failed expectation aborts the run.
-- ========================================================================

.load ./build/graphqlite

SELECT '=== Test 167: second load ===' as test_section;

CREATE TEMP TABLE _assert(name TEXT, ok INTEGER CHECK (ok = 1));

SELECT cypher('CREATE (:A167 {s: "ab"})-[:K]->(:A167 {s: "cd"})') as setup;
SELECT gql_load_graph() as loaded;

.load ./build/graphqlite
.load ./build/graphqlite

INSERT INTO _assert SELECT 'a query',
    json(cypher('MATCH (n:A167) RETURN n.s AS s ORDER BY s')) = json('[{"s":"ab"},{"s":"cd"}]');
INSERT INTO _assert SELECT 'the loaded graph is still loaded',
    json_extract(gql_graph_loaded(), '$.loaded') = 1;
INSERT INTO _assert SELECT 'an algorithm',
    json_array_length(cypher('RETURN wcc() AS r'), '$[0].r') = 2;
INSERT INTO _assert SELECT 'cypher_rows',
    count(*) = 2 FROM cypher_rows('MATCH (n:A167) RETURN n');
INSERT INTO _assert SELECT 'reverse() of a string and a list',
    json(cypher('MATCH (n:A167 {s: "ab"}) RETURN reverse(n.s) AS s, reverse([1, 2]) AS l')) = json('[{"s":"ba","l":[2,1]}]');
SELECT cypher('MATCH (n:A167 {s: "ab"}) SET n.s = "xy"') as written;
INSERT INTO _assert SELECT 'a write',
    json(cypher('MATCH (n:A167 {s: "xy"}) RETURN count(n) AS c')) = json('[{"c":1}]');

SELECT 'PASS: ' || count(*) || ' assertions' FROM _assert;
