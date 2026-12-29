"""CREATE / DROP / SHOW INDEX and CONSTRAINT (GQLITE-T-0008).

A constraint holds after each write query: a query that breaks it fails
and leaves no write.
"""

import pytest

import graphqlite
from graphqlite import connect

from test_connection import get_extension_path


@pytest.fixture
def conn():
    c = connect(":memory:", extension_path=get_extension_path())
    yield c
    c.close()


def count(conn, label):
    return conn.cypher(f"MATCH (n:{label}) RETURN count(n) AS c")[0]["c"]


def test_unique_violation_rolls_back(conn):
    conn.cypher("CREATE CONSTRAINT FOR (p:Person) REQUIRE p.id IS UNIQUE")
    conn.cypher("CREATE (:Person {id: 1})")
    with pytest.raises(graphqlite.CypherError) as ei:
        conn.cypher("CREATE (:Other), (:Person {id: 1.0})")
    assert "ConstraintValidationFailed" in str(ei.value)
    assert count(conn, "Person") == 1
    assert count(conn, "Other") == 0


def test_unique_violation_by_set(conn):
    conn.cypher("CREATE CONSTRAINT FOR (p:Person) REQUIRE p.id IS UNIQUE")
    conn.cypher("CREATE (:Person {id: 1}), (:Person {id: 2})")
    with pytest.raises(graphqlite.CypherError):
        conn.cypher("MATCH (p:Person {id: 2}) SET p.id = 1")
    ids = conn.cypher("MATCH (p:Person) RETURN p.id AS id ORDER BY id")
    assert [r["id"] for r in ids] == [1, 2]


def test_not_null(conn):
    conn.cypher("CREATE CONSTRAINT FOR (p:Person) REQUIRE p.name IS NOT NULL")
    conn.cypher("CREATE (:Person {name: 'Robin'})")
    with pytest.raises(graphqlite.CypherError):
        conn.cypher("CREATE (:Person)")
    with pytest.raises(graphqlite.CypherError):
        conn.cypher("MATCH (p:Person) REMOVE p.name")
    assert count(conn, "Person") == 1


def test_constraint_refused_on_existing_violation(conn):
    conn.cypher("CREATE (:Person {id: 1}), (:Person {id: 1})")
    with pytest.raises(graphqlite.CypherError):
        conn.cypher("CREATE CONSTRAINT FOR (p:Person) REQUIRE p.id IS UNIQUE")
    assert len(conn.cypher("SHOW CONSTRAINTS")) == 0


def test_equivalent_and_if_exists(conn):
    conn.cypher("CREATE INDEX FOR (p:Person) ON (p.name)")
    with pytest.raises(graphqlite.CypherError) as ei:
        conn.cypher("CREATE INDEX FOR (p:Person) ON (p.name)")
    assert "EquivalentSchemaRuleAlreadyExists" in str(ei.value)
    conn.cypher("CREATE INDEX IF NOT EXISTS FOR (p:Person) ON (p.name)")
    with pytest.raises(graphqlite.CypherError):
        conn.cypher("DROP INDEX missing")
    conn.cypher("DROP INDEX missing IF EXISTS")


def test_relationship_index_unsupported(conn):
    with pytest.raises(graphqlite.CypherError) as ei:
        conn.cypher("CREATE INDEX FOR ()-[r:KNOWS]-() ON (r.since)")
    assert "UnsupportedFeature" in str(ei.value)


def test_unique_tells_large_integers_apart(conn):
    """GQLITE-T-0441: the key read numbers as REAL, so ints above 2^53
    that differ collided. A whole-number float is still the same int."""
    conn.cypher("CREATE CONSTRAINT FOR (p:Big) REQUIRE p.id IS UNIQUE")
    conn.cypher("CREATE (:Big {id: 9007199254740992}), (:Big {id: 9007199254740993})")
    assert count(conn, "Big") == 2
    with pytest.raises(graphqlite.CypherError):
        conn.cypher("CREATE (:Big {id: 9007199254740992.0})")
    assert count(conn, "Big") == 2


def test_failed_store_is_an_error(tmp_path):
    """GQLITE-T-0441: on a read-only database CREATE / DROP CONSTRAINT said
    it was done, but the constraint was not stored."""
    path = tmp_path / "ro.db"
    c = connect(str(path), extension_path=get_extension_path())
    c.cypher("CREATE CONSTRAINT a FOR (p:Q) REQUIRE p.id IS UNIQUE")
    c.close()
    ro = connect(f"file:{path}?mode=ro", extension_path=get_extension_path(), uri=True)
    try:
        with pytest.raises(graphqlite.CypherError) as ei:
            ro.cypher("CREATE CONSTRAINT b FOR (p:P) REQUIRE p.id IS UNIQUE")
        assert "Failed to store" in str(ei.value)
        with pytest.raises(graphqlite.CypherError) as ei:
            ro.cypher("DROP CONSTRAINT a")
        assert "Failed to drop" in str(ei.value)
    finally:
        ro.close()


def test_a_check_that_cannot_run_fails_the_write(conn):
    """GQLITE-T-0445: a constraint check that failed to prepare passed, and
    the duplicate was written."""
    conn.cypher("CREATE CONSTRAINT FOR (p:P) REQUIRE p.id IS UNIQUE")
    conn.cypher("CREATE (:P {id: 1})")
    conn._conn.execute("ALTER TABLE node_props_real RENAME TO node_props_real_gone")
    with pytest.raises(graphqlite.CypherError) as ei:
        conn.cypher("CREATE (:P {id: 1})")
    assert "could not check constraint" in str(ei.value)
    conn._conn.execute("ALTER TABLE node_props_real_gone RENAME TO node_props_real")
    assert count(conn, "P") == 1
