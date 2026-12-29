"""Query operations mixin for Graph class."""

from typing import Iterator, Optional

from ..connection import ValidationResult
from ._base import BaseMixin


class QueriesMixin(BaseMixin):
    """Mixin providing graph query operations."""

    def node_degree(self, node_id: str) -> int:
        """
        Get the degree (number of connections) of a node.

        Counts both incoming and outgoing edges.

        Args:
            node_id: The node's id property value

        Returns:
            Number of edges connected to the node
        """
        result = self._conn.cypher(
            "MATCH (n {id: $id})-[r]-() "
            "RETURN count(r) AS degree",
            params={"id": node_id},
        )
        if len(result) == 0:
            return 0
        deg = result[0].get("degree", 0)
        return int(deg) if deg else 0

    def get_neighbors(self, node_id: str) -> list[dict]:
        """
        Get all neighboring nodes.

        Returns nodes connected by edges in either direction.

        Args:
            node_id: The node's id property value

        Returns:
            List of neighbor node dicts
        """
        result = self._conn.cypher(
            "MATCH (n {id: $id})-[]-(m) "
            "RETURN DISTINCT m",
            params={"id": node_id},
        )
        return [row.get("m") for row in result if row.get("m")]

    def get_node_edges(self, node_id: str) -> list[dict]:
        """
        Get all edges connected to a node (both directions).

        Args:
            node_id: The node's id property value

        Returns:
            List of dicts with 'source', 'target', 'r' keys. This is the same
            shape as ``get_edges_from`` / ``get_edges_to``. ``source`` is always
            the queried node and ``target`` the other endpoint.
        """
        result = self._conn.cypher(
            "MATCH (n {id: $id})-[r]-(m) "
            "RETURN n.id AS source, m.id AS target, r",
            params={"id": node_id},
        )
        return result.to_list()

    def get_edges_from(self, node_id: str) -> list[dict]:
        """
        Get all outgoing edges from a node.

        Args:
            node_id: The node's id property value

        Returns:
            List of dicts with 'source', 'target', 'r' keys
        """
        result = self._conn.cypher(
            "MATCH (a {id: $id})-[r]->(b) "
            "RETURN a.id AS source, b.id AS target, r",
            params={"id": node_id},
        )
        return result.to_list()

    def get_edges_to(self, node_id: str) -> list[dict]:
        """
        Get all incoming edges to a node.

        Args:
            node_id: The node's id property value

        Returns:
            List of dicts with 'source', 'target', 'r' keys
        """
        result = self._conn.cypher(
            "MATCH (a)-[r]->(b {id: $id}) "
            "RETURN a.id AS source, b.id AS target, r",
            params={"id": node_id},
        )
        return result.to_list()

    def get_edges_by_type(self, node_id: str, rel_type: str) -> list[dict]:
        """
        Get outgoing edges of a specific type from a node.

        Args:
            node_id: The node's id property value
            rel_type: The relationship type to filter by

        Returns:
            List of dicts with 'source', 'target', 'r' keys
        """
        from ..utils import sanitize_rel_type
        safe_type = sanitize_rel_type(rel_type)
        result = self._conn.cypher(
            f"MATCH (a {{id: $id}})-[r:{safe_type}]->(b) "
            f"RETURN a.id AS source, b.id AS target, r",
            params={"id": node_id},
        )
        return result.to_list()

    def stats(self) -> dict[str, int]:
        """
        Get graph statistics.

        Returns:
            Dict with 'nodes' and 'edges' counts
        """
        nodes = self._conn.cypher("MATCH (n) RETURN count(n) AS cnt")
        edges = self._conn.cypher("MATCH ()-[r]->() RETURN count(r) AS cnt")

        node_cnt = nodes[0].get("cnt", 0) if len(nodes) > 0 else 0
        edge_cnt = edges[0].get("cnt", 0) if len(edges) > 0 else 0

        return {
            "node_count": int(node_cnt) if node_cnt else 0,
            "edge_count": int(edge_cnt) if edge_cnt else 0,
        }

    def validate(self, cypher: str) -> ValidationResult:
        """
        Validate a Cypher query without executing it.

        See :meth:`graphqlite.Connection.validate`.
        """
        return self._conn.validate(cypher)

    def query(self, cypher: str, params: Optional[dict] = None) -> list[dict]:
        """
        Execute a raw Cypher query with optional parameters.

        Args:
            cypher: Cypher query string (may contain $param placeholders)
            params: Optional dictionary of parameter values

        Returns:
            List of result dictionaries
        """
        result = self._conn.cypher(cypher, params)
        return result.to_list()

    def iter_query(self, cypher: str, params: Optional[dict] = None) -> Iterator[dict]:
        """
        Stream a raw Cypher query's rows one dict at a time.

        Uses the ``cypher_rows`` virtual table, so large results are not
        materialised as one JSON string (see ``Connection.iter_rows``).
        """
        return self._conn.iter_rows(cypher, params)
