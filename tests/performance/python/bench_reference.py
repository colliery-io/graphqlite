"""The numbers of docs/explanation/performance: traversals and algorithms on
a random graph (uniform random edges, one label, one integer property).

    angreal build extension --release
    GRAPHQLITE_EXTENSION_PATH=build/graphqlite.dylib \
        python tests/performance/python/bench_reference.py --nodes 100000 --edges 500000

Each query runs --reps times on a warm in-memory database, and the median is
printed. The graph is written with SQL, so the load is not a measure of
CREATE.
"""
import argparse
import random
import resource
import sqlite3
import statistics
import sys
import time

import graphqlite

QUERIES = [
    ("1 hop, start pinned", "MATCH (a:P {i: $i})-[:R]->(b) RETURN count(*) AS c"),
    ("1 hop, end pinned", "MATCH (a:P)-[:R]->(b:P {i: $i}) RETURN count(*) AS c"),
    ("2 hops, start pinned", "MATCH (a:P {i: $i})-[:R]->()-[:R]->(b) RETURN count(*) AS c"),
    ("walk *1..3, start pinned", "MATCH (a:P {i: $i})-[:R*1..3]->(b) RETURN count(*) AS c"),
    ("walk *1..3, start pinned in WHERE", "MATCH (a:P)-[:R*1..3]->(b) WHERE a.i = $i RETURN count(*) AS c"),
    ("walk *1..5, start pinned", "MATCH (a:P {i: $i})-[:R*1..5]->(b) RETURN count(*) AS c"),
]
ALGORITHMS = [
    ("PageRank, 20 iterations", "RETURN pageRank(0.85, 20, 10)"),
    ("Connected components", "RETURN wcc()"),
    ("Louvain", "RETURN louvain(1.0)"),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--nodes", type=int, default=100_000)
    ap.add_argument("--edges", type=int, default=500_000)
    ap.add_argument("--reps", type=int, default=5)
    ap.add_argument("--algorithm-reps", type=int, default=1)
    a = ap.parse_args()

    db = sqlite3.connect(":memory:")
    graphqlite.load(db)
    rng = random.Random(1)
    n = a.nodes
    db.execute("INSERT OR IGNORE INTO property_keys(key) VALUES ('i')")
    key = db.execute("SELECT id FROM property_keys WHERE key = 'i'").fetchone()[0]
    ids = range(1, n + 1)
    db.executemany("INSERT INTO nodes(id) VALUES (?)", ((i,) for i in ids))
    db.executemany("INSERT INTO node_labels VALUES (?, 'P')", ((i,) for i in ids))
    db.executemany("INSERT INTO node_props_int VALUES (?, ?, ?)", ((i, key, i) for i in ids))
    db.executemany("INSERT INTO edges(source_id, target_id, type) VALUES (?, ?, 'R')",
                   ((rng.randint(1, n), rng.randint(1, n)) for _ in range(a.edges)))
    db.commit()
    print(f"graphqlite {graphqlite.__version__}, SQLite {sqlite3.sqlite_version}, "
          f"{n:,} nodes, {a.edges:,} edges")

    def timed(sql, args=(), reps=1):
        times = []
        for _ in range(reps):
            start = time.perf_counter()
            out = db.execute(sql, args).fetchone()[0]
            times.append(time.perf_counter() - start)
        return statistics.median(times) * 1000, out

    for name, q in QUERIES:
        ms, out = timed("SELECT cypher(?, ?)", (q, '{"i": 500}'), a.reps)
        print(f"{name:36} {ms:12.2f} ms  {out}", flush=True)
    ms, _ = timed("SELECT gql_load_graph()")
    print(f"{'gql_load_graph()':36} {ms:12.1f} ms", flush=True)
    for name, q in ALGORITHMS:
        ms, _ = timed("SELECT length(cypher(?))", (q,), a.algorithm_reps)
        print(f"{name:36} {ms:12.1f} ms", flush=True)
    rss = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    print(f"{'peak memory of the process':36} {rss / (1e6 if sys.platform == 'darwin' else 1e3):12.0f} MB")


if __name__ == "__main__":
    main()
