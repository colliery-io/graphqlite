"""Graph class package.

This package provides the main Graph class composed from focused mixins:
- NodesMixin: Node CRUD operations
- EdgesMixin: Edge CRUD operations
- QueriesMixin: Graph query operations
- BatchMixin: Batch operations

The Graph class also incorporates algorithm mixins from the algorithms package.
"""

from pathlib import Path
from typing import Any, Optional, Union

from .._platform import find_extension
from ..connection import connect
from ..algorithms import (
    CentralityMixin,
    CommunityMixin,
    ComponentsMixin,
    ExportMixin,
    PathsMixin,
    SimilarityMixin,
    TraversalMixin,
)
from ._base import BaseMixin
from .batch import BatchMixin
from .bulk import BulkInsertResult, BulkMixin
from .edges import EdgesMixin
from .nodes import NodesMixin
from .queries import QueriesMixin


class Graph(
    NodesMixin,
    EdgesMixin,
    QueriesMixin,
    BatchMixin,
    BulkMixin,
    CentralityMixin,
    CommunityMixin,
    ComponentsMixin,
    PathsMixin,
    TraversalMixin,
    SimilarityMixin,
    ExportMixin,
):
    """
    High-level graph interface for GraphQLite.

    Provides an API for working with graphs, including:
    - Node and edge CRUD operations
    - Graph algorithms (PageRank, community detection, shortest paths, and so on)
    - Query operations

    Example:
        >>> from graphqlite import graph
        >>> g = graph(":memory:")
        >>> g.upsert_node("alice", {"name": "Alice", "age": 30}, "Person")
        >>> g.upsert_node("bob", {"name": "Bob", "age": 25}, "Person")
        >>> g.upsert_edge("alice", "bob", {"since": 2020}, "KNOWS")
        >>> g.pagerank()
    """

    def __init__(
        self,
        db_path: Union[str, Path] = ":memory:",
        extension_path: Optional[str] = None
    ):
        """
        Initialize a Graph instance.

        Args:
            db_path: Path to database file or ":memory:" for in-memory
            extension_path: Path to graphqlite extension (auto-detected if None)
        """
        ext_path = find_extension(extension_path)
        self._conn = connect(str(db_path), ext_path)

    @property
    def connection(self):
        """Return the underlying Connection object."""
        return self._conn

    def close(self) -> None:
        """Close the database connection."""
        self._conn.close()

    # Cache management methods for algorithm acceleration
    def load_graph(self) -> dict:
        """
        Load the graph into an in-memory CSR cache for fast algorithm execution.

        When the cache is loaded, graph algorithms do not read the graph
        structure from SQLite at each call. The cache persists until you
        unload it or close the connection.

        Returns:
            dict with 'status', 'node_count', and 'edge_count' keys

        Example:
            >>> g = graph(":memory:")
            >>> g.upsert_node("alice", {}, "Person")
            >>> g.upsert_node("bob", {}, "Person")
            >>> g.upsert_edge("alice", "bob", {}, "KNOWS")
            >>> g.load_graph()
            {'status': 'loaded', 'node_count': 2, 'edge_count': 1}
            >>> g.pagerank()  # Uses the cached graph
        """
        import json
        cursor = self._conn.execute("SELECT gql_load_graph()")
        row = cursor.fetchone()
        return self._remap_cache_status(json.loads(row[0]) if row else {})

    def unload_graph(self) -> dict:
        """
        Free the cached graph from memory.

        Call this after algorithm execution to reclaim memory, or when the
        graph has changed and you want to invalidate the cache.

        Returns:
            dict with 'status' key

        Example:
            >>> g.load_graph()
            >>> g.pagerank()
            >>> g.unload_graph()
            {'status': 'unloaded'}
        """
        import json
        cursor = self._conn.execute("SELECT gql_unload_graph()")
        row = cursor.fetchone()
        return json.loads(row[0]) if row else {}

    def reload_graph(self) -> dict:
        """
        Reload the graph cache with the latest data.

        Use this after a change that does not go through ``cypher()`` on this
        connection, for example a bulk insert, direct SQL, or a write from a
        different connection. After a Cypher write on this connection, the
        next algorithm call loads the graph again by itself.

        Returns:
            dict with 'status', 'previous_nodes', 'previous_edges',
            'node_count', and 'edge_count' keys

        Example:
            >>> g.load_graph()
            >>> g.insert_nodes_bulk([("charlie", {}, "Person")])
            >>> g.reload_graph()  # Refresh cache with new node
            {'status': 'reloaded', 'previous_nodes': 2, 'previous_edges': 1, 'node_count': 3, 'edge_count': 1}
        """
        import json
        cursor = self._conn.execute("SELECT gql_reload_graph()")
        row = cursor.fetchone()
        return self._remap_cache_status(json.loads(row[0]) if row else {})

    @staticmethod
    def _remap_cache_status(d: dict) -> dict:
        """Remap C extension keys 'nodes'/'edges' to 'node_count'/'edge_count'."""
        if "nodes" in d:
            d["node_count"] = d.pop("nodes")
        if "edges" in d:
            d["edge_count"] = d.pop("edges")
        return d

    def graph_loaded(self) -> bool:
        """
        Check if the graph cache is currently loaded.

        Returns:
            True if cached, False otherwise

        Example:
            >>> g.graph_loaded()
            False
            >>> g.load_graph()
            >>> g.graph_loaded()
            True
        """
        import json
        cursor = self._conn.execute("SELECT gql_graph_loaded()")
        row = cursor.fetchone()
        result = json.loads(row[0]) if row else {}
        return result.get("loaded", False)

    def __enter__(self):
        """Context manager entry."""
        return self

    def __exit__(self, exc_type, exc_val, exc_tb):
        """Context manager exit: close connection."""
        self.close()
        return False


def graph(
    db_path: Union[str, Path] = ":memory:",
    extension_path: Optional[str] = None
) -> Graph:
    """
    Create a new Graph instance.

    Factory function matching the style of graphqlite.connect().

    Args:
        db_path: Path to database file or ":memory:" for in-memory
        extension_path: Path to graphqlite extension (auto-detected if None)

    Returns:
        Graph instance

    Example:
        >>> g = graphqlite.graph(":memory:")
        >>> g.upsert_node("n1", {"name": "Test"})
    """
    return Graph(db_path, extension_path)


__all__ = ["BulkInsertResult", "Graph", "graph"]
