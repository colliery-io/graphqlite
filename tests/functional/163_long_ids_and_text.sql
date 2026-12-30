-- ========================================================================
-- Test 163: long ids and long text (GQLITE-T-0569, GQLITE-T-0572)
-- ========================================================================
-- PURPOSE: - an algorithm gives complete JSON when a node id is long (the
--            result was cut, or it was written past a fixed buffer)
--          - a string, a name or a comment larger than 16 KB is one token
--            (the scanner wrote past its state buffer)
-- NOTE:    Assertions are hard: _assert has CHECK (ok = 1), so under
--          `sqlite3 -bail` any failed expectation aborts the run.
-- ========================================================================

.load ./build/graphqlite

SELECT '=== Test 163: long ids and long text ===' as test_section;

CREATE TEMP TABLE _assert(name TEXT, ok INTEGER CHECK (ok = 1));
CREATE TEMP TABLE _id(k TEXT, v TEXT);
INSERT INTO _id SELECT c.value, replace(hex(zeroblob(n.value / 2)), '0', c.value)
  FROM json_each('["a","b","c","d"]') c, json_each('[20000]') n;

-- a -> b -> c -> a, and c -> d -> b
SELECT length(cypher('CREATE (a:P163 {id: $a}), (b:P163 {id: $b}), (c:P163 {id: $c}), (d:P163 {id: $d}), (a)-[:K]->(b), (b)-[:K]->(c), (c)-[:K]->(a), (c)-[:K]->(d), (d)-[:K]->(b)',
    (SELECT json_group_object(k, v) FROM _id))) > 0 as setup;

-- Each algorithm returns valid JSON that has a complete id
CREATE TEMP TABLE _algo(call TEXT);
INSERT INTO _algo VALUES
  ('apsp()'), ('pageRank()'), ('topPageRank(4)'), ('degreeCentrality()'),
  ('betweennessCentrality()'), ('closenessCentrality()'),
  ('eigenvectorCentrality()'), ('labelPropagation()'), ('louvain(1.0)'),
  ('wcc()'), ('scc()'), ('triangleCount()'), ('nodeSimilarity(0.0, 0)'),
  ('nodeSimilarity("%a", "%b")'), ('knn("%a", 3)'), ('dijkstra("%a", "%d")'),
  ('astar("%a", "%d")'), ('bfs("%a")'), ('dfs("%a")');
CREATE TEMP TABLE _out AS SELECT call, cypher('RETURN ' ||
    replace(replace(replace(call, '%a', (SELECT v FROM _id WHERE k = 'a')),
                    '%b', (SELECT v FROM _id WHERE k = 'b')),
            '%d', (SELECT v FROM _id WHERE k = 'd')) || ' AS r') AS r FROM _algo;
INSERT INTO _assert SELECT call || ' is valid JSON', json_valid(r) FROM _out;
INSERT INTO _assert SELECT call || ' has a complete id',
    EXISTS (SELECT 1 FROM _id WHERE instr(r, '"' || v || '"') > 0
                                 OR instr(r, '\"' || v || '\"') > 0) FROM _out;
INSERT INTO _assert SELECT 'nineteen algorithms ran', count(*) = 19 FROM _out;

-- One token of more than 16 KB
INSERT INTO _assert SELECT 'a string literal of ' || n.value,
    json_extract(cypher('RETURN size("' || replace(hex(zeroblob(n.value)), '00', 'x') || '") AS n'), '$[0].n') = n.value
  FROM json_each('[16000, 16384, 16385, 40000, 200000]') n;
INSERT INTO _assert SELECT 'a comment of 100000 characters',
    json(cypher('RETURN 1 /*' || replace(hex(zeroblob(100000)), '00', 'x') || '*/ AS n')) = json('[{"n":1}]');
INSERT INTO _assert SELECT 'a name of 30000 characters',
    (SELECT count(*) FROM json_each(cypher('RETURN 1 AS ' || replace(hex(zeroblob(30000)), '00', 'x')), '$[0]') WHERE length(key) = 30000 AND value = 1) = 1;

SELECT 'PASS: ' || count(*) || ' assertions' FROM _assert;
