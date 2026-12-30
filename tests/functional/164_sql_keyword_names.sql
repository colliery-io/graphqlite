-- ========================================================================
-- Test 164: an alias that is an SQL keyword (GQLITE-T-0570)
-- ========================================================================
-- PURPOSE: A name that Cypher permits and SQL reserves is a valid alias. The
--          generated SQL did not quote some of them, and the query failed
--          with an SQL syntax error.
-- NOTE:    Assertions are hard: _assert has CHECK (ok = 1), so under
--          `sqlite3 -bail` any failed expectation aborts the run.
-- ========================================================================

.load ./build/graphqlite

SELECT '=== Test 164: SQL keywords as names ===' as test_section;

CREATE TEMP TABLE _assert(name TEXT, ok INTEGER CHECK (ok = 1));
CREATE TEMP TABLE _kw AS SELECT value AS k FROM json_each('["add",
  "autoincrement", "cast", "collate", "commit", "current_date",
  "current_time", "current_timestamp", "deferrable", "escape", "from",
  "group", "having", "into", "isnull", "join", "nothing", "notnull", "raise",
  "returning", "select", "table", "to", "transaction", "union", "using",
  "values"]');

SELECT cypher('CREATE (:K164 {v: 2}), (:K164 {v: 1})') as setup;

INSERT INTO _assert SELECT k || ' as an alias of RETURN',
    json(cypher('RETURN 1 AS `' || k || '`')) = json('[{"' || k || '":1}]') FROM _kw;
INSERT INTO _assert SELECT k || ' in ORDER BY',
    json(cypher('MATCH (n:K164) RETURN n.v AS `' || k || '` ORDER BY `' || k || '`')) = json('[{"' || k || '":1},{"' || k || '":2}]') FROM _kw;
INSERT INTO _assert SELECT k || ' through WITH',
    json(cypher('MATCH (n:K164) WITH n.v AS `' || k || '` WHERE `' || k || '` > 1 RETURN `' || k || '` + 1 AS x')) = json('[{"x":3}]') FROM _kw;
INSERT INTO _assert SELECT k || ' as a variable of UNWIND',
    json(cypher('UNWIND [1, 2] AS `' || k || '` RETURN sum(`' || k || '`) AS x')) = json('[{"x":3}]') FROM _kw;
INSERT INTO _assert SELECT 'to, cast and into need no backticks',
    json(cypher('MATCH (n:K164 {v: 1}) RETURN n.v AS to, n.v AS cast, n.v AS into')) = json('[{"to":1,"cast":1,"into":1}]');

SELECT 'PASS: ' || count(*) || ' assertions' FROM _assert;
