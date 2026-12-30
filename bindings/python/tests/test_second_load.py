"""A second load of the extension on one connection changes nothing.

It freed the executor in use, and each later query failed with "Failed to
create cypher executor" (GQLITE-T-0573).
"""

import json
import sqlite3

import pytest

from test_graph import get_extension_path


def cypher(conn, query):
    return json.loads(conn.execute("SELECT cypher(?)", (query,)).fetchone()[0])


@pytest.fixture
def path():
    p = get_extension_path()
    if p is None:
        pytest.skip("extension not built")
    return str(p).rsplit(".", 1)[0]


@pytest.fixture
def conn():
    c = sqlite3.connect(":memory:")
    c.enable_load_extension(True)
    yield c
    c.close()


def test_query_after_each_load(conn, path):
    for n in range(1, 5):
        conn.load_extension(path)
        conn.execute("SELECT cypher('CREATE (:P)')").fetchone()
        assert cypher(conn, "MATCH (n) RETURN count(n) AS c") == [{"c": n}]


def test_load_inside_a_statement(conn, path):
    conn.load_extension(path)
    conn.execute("SELECT cypher('CREATE (:P)')").fetchone()
    conn.execute("SELECT load_extension(?)", (path,)).fetchall()
    assert cypher(conn, "MATCH (n) RETURN count(n) AS c") == [{"c": 1}]


def test_load_with_an_open_cursor(conn, path):
    conn.load_extension(path)
    conn.execute("SELECT cypher('UNWIND range(1, 5) AS i CREATE (:P)')").fetchone()
    cur = conn.execute("SELECT * FROM cypher_rows('MATCH (n) RETURN id(n) AS i')")
    cur.fetchone()
    conn.load_extension(path)
    assert len(cur.fetchall()) == 4
    assert cypher(conn, "MATCH (n) RETURN count(n) AS c") == [{"c": 5}]


@pytest.mark.parametrize("before", [True, False])
def test_application_has_its_own_reverse(conn, path, before):
    if not before:
        conn.load_extension(path)
    conn.create_function("reverse", 1, lambda s: "mine")
    if before:
        conn.load_extension(path)
    assert cypher(conn, "RETURN reverse('ab') AS r") == [{"r": "ba"}]
    assert conn.execute("SELECT reverse('ab')").fetchone() == ("mine",)
