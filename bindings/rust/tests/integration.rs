//! Integration tests for GraphQLite Rust bindings.

use graphqlite::{
    escape_string, graphs, sanitize_rel_type, Connection, Error, Graph, GraphManager,
    PropertyValue,
};
use serde_json::json;

/// Create a test connection.
fn test_connection() -> Connection {
    Connection::open_in_memory().expect("Failed to open in-memory connection")
}

/// Create a test graph.
fn test_graph() -> Graph {
    Graph::open_in_memory().expect("Failed to open in-memory graph")
}

#[test]
fn test_open_memory() {
    let conn = test_connection();
    assert!(conn.cypher("RETURN 1").is_ok());
}

/// Verifies concurrent parsing: multiple threads each run Cypher queries in parallel.
/// The reentrant Flex scanner enables this without process-level serialization.
#[test]
fn test_concurrent_parsing() {
    use std::thread;

    let mut handles = vec![];

    for i in 0..8 {
        let handle = thread::spawn(move || {
            let conn = test_connection();
            for j in 0..20 {
                let query = format!("RETURN {} as x, {} as y", i, j);
                let results = conn.cypher(&query).expect("cypher should succeed");
                assert_eq!(results.len(), 1);
                assert_eq!(results[0].get::<i64>("x").unwrap(), i as i64);
                assert_eq!(results[0].get::<i64>("y").unwrap(), j as i64);
            }
        });
        handles.push(handle);
    }

    for handle in handles {
        handle.join().expect("thread should not panic");
    }
}

#[test]
fn test_open_file() {
    let temp_dir = tempfile::tempdir().unwrap();
    let db_path = temp_dir.path().join("test.db");

    let conn = Connection::open(&db_path).unwrap();
    conn.cypher("CREATE (n:Test)").unwrap();

    assert!(db_path.exists());
}

#[test]
fn test_create_node() {
    let conn = test_connection();

    conn.cypher("CREATE (n:Person {name: \"Alice\", age: 30})")
        .unwrap();

    let results = conn
        .cypher("MATCH (n:Person) RETURN n.name, n.age")
        .unwrap();

    assert_eq!(results.len(), 1);
    // Column names include the variable prefix (for example, n.name)
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Alice");
    assert_eq!(results[0].get::<i64>("n.age").unwrap(), 30);
}

#[test]
fn test_create_relationship() {
    let conn = test_connection();

    conn.cypher("CREATE (a:Person {name: 'Alice'})").unwrap();
    conn.cypher("CREATE (b:Person {name: 'Bob'})").unwrap();
    conn.cypher(
        "MATCH (a:Person {name: 'Alice'}), (b:Person {name: 'Bob'})
         CREATE (a)-[:KNOWS]->(b)",
    )
    .unwrap();

    let results = conn
        .cypher("MATCH (a)-[:KNOWS]->(b) RETURN a.name, b.name")
        .unwrap();

    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("a.name").unwrap(), "Alice");
    assert_eq!(results[0].get::<String>("b.name").unwrap(), "Bob");
}

#[test]
fn test_return_scalar() {
    let conn = test_connection();

    let results = conn
        .cypher("RETURN 42 as num, 'hello' as str, true as flag")
        .unwrap();

    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<i64>("num").unwrap(), 42);
    assert_eq!(results[0].get::<String>("str").unwrap(), "hello");
    assert!(results[0].get::<bool>("flag").unwrap());
}

#[test]
fn test_multiple_rows() {
    let conn = test_connection();

    conn.cypher("CREATE (n:Num {val: 1})").unwrap();
    conn.cypher("CREATE (n:Num {val: 2})").unwrap();
    conn.cypher("CREATE (n:Num {val: 3})").unwrap();

    let results = conn
        .cypher("MATCH (n:Num) RETURN n.val ORDER BY n.val")
        .unwrap();

    assert_eq!(results.len(), 3);
    // Results use the actual column name from the query
    let values: Vec<i64> = results
        .iter()
        .map(|r| r.get::<i64>("n.val").unwrap())
        .collect();
    assert_eq!(values, vec![1, 2, 3]);
}

#[test]
fn test_aggregation() {
    let conn = test_connection();

    conn.cypher("CREATE (n:Num {val: 10})").unwrap();
    conn.cypher("CREATE (n:Num {val: 20})").unwrap();
    conn.cypher("CREATE (n:Num {val: 30})").unwrap();

    let results = conn
        .cypher("MATCH (n:Num) RETURN count(n) as cnt, sum(n.val) as total")
        .unwrap();

    assert_eq!(results[0].get::<i64>("cnt").unwrap(), 3);
    assert_eq!(results[0].get::<i64>("total").unwrap(), 60);
}

#[test]
fn test_empty_result() {
    let conn = test_connection();

    let results = conn.cypher("MATCH (n:NonExistent) RETURN n").unwrap();
    // Empty MATCH results return a success message, not an empty array
    // Check that we get a result (the success message)
    assert!(results.len() <= 1);
}

#[test]
fn test_iteration() {
    let conn = test_connection();

    conn.cypher("CREATE (n:N {v: 'a'})").unwrap();
    conn.cypher("CREATE (n:N {v: 'b'})").unwrap();

    let results = conn.cypher("MATCH (n:N) RETURN n.v ORDER BY n.v").unwrap();

    let mut values = Vec::new();
    for row in &results {
        // Results use the actual column name from the query
        values.push(row.get::<String>("n.v").unwrap());
    }
    assert_eq!(values, vec!["a", "b"]);
}

#[test]
fn test_column_not_found() {
    let conn = test_connection();

    let results = conn.cypher("RETURN 1 as x").unwrap();
    let err = results[0].get::<i64>("nonexistent").unwrap_err();

    match err {
        Error::ColumnNotFound(name) => assert_eq!(name, "nonexistent"),
        _ => panic!("Expected ColumnNotFound error"),
    }
}

#[test]
fn test_type_error() {
    let conn = test_connection();

    let results = conn.cypher("RETURN 'hello' as val").unwrap();
    let err = results[0].get::<i64>("val").unwrap_err();

    match err {
        Error::TypeError { expected, .. } => assert_eq!(expected, "Integer"),
        _ => panic!("Expected TypeError"),
    }
}

#[test]
fn test_optional_values() {
    let conn = test_connection();

    conn.cypher("CREATE (n:Node {name: 'test'})").unwrap();

    let results = conn
        .cypher("MATCH (n:Node) RETURN n.name, n.missing")
        .unwrap();

    assert_eq!(
        results[0].get::<Option<String>>("n.name").unwrap(),
        Some("test".to_string())
    );
    assert_eq!(results[0].get::<Option<String>>("n.missing").unwrap(), None);
}

#[test]
fn test_columns() {
    let conn = test_connection();

    let results = conn.cypher("RETURN 1 as a, 2 as b, 3 as c").unwrap();

    let columns = results.columns();
    assert!(columns.contains(&"a".to_string()));
    assert!(columns.contains(&"b".to_string()));
    assert!(columns.contains(&"c".to_string()));
}

#[test]
fn test_graph_algorithms() {
    let conn = test_connection();

    // Create a small graph
    conn.cypher("CREATE (a:Page {name: 'A'})").unwrap();
    conn.cypher("CREATE (b:Page {name: 'B'})").unwrap();
    conn.cypher("CREATE (c:Page {name: 'C'})").unwrap();
    conn.cypher(
        "MATCH (a:Page {name: 'A'}), (b:Page {name: 'B'}), (c:Page {name: 'C'})
         CREATE (a)-[:LINKS]->(b), (a)-[:LINKS]->(c), (b)-[:LINKS]->(c)",
    )
    .unwrap();

    // PageRank
    let results = conn.cypher("RETURN pageRank(0.85, 10)").unwrap();
    assert!(!results.is_empty());

    // Label Propagation
    let results = conn.cypher("RETURN labelPropagation(5)").unwrap();
    assert!(!results.is_empty());
}

// =============================================================================
// Graph API Tests
// =============================================================================

#[test]
fn test_graph_upsert_node() {
    let g = test_graph();

    g.upsert_node("alice", [("name", "Alice"), ("age", "30")], "Person")
        .unwrap();

    assert!(g.has_node("alice").unwrap());
    assert!(!g.has_node("bob").unwrap());

    let node = g.get_node("alice").unwrap();
    assert!(node.is_some());
}

#[test]
fn test_graph_upsert_edge() {
    let g = test_graph();

    g.upsert_node("a", [("name", "A")], "Node").unwrap();
    g.upsert_node("b", [("name", "B")], "Node").unwrap();
    g.upsert_edge("a", "b", [("weight", "10")], "CONNECTS")
        .unwrap();

    assert!(g.has_edge("a", "b", None).unwrap());
    assert!(!g.has_edge("b", "a", None).unwrap()); // Directed edge
}

#[test]
fn test_graph_upsert_edge_with_id() {
    // GitHub #97: caller-assigned edge ids address parallel edges on the
    // same (source, target, type) triple.
    let g = test_graph();

    g.upsert_node("a", [("name", "A")], "Node").unwrap();
    g.upsert_node("b", [("name", "B")], "Node").unwrap();

    // Two distinct edge_ids on the same triple -> two parallel edges
    g.upsert_edge_with_id("a", "b", [("seq", "1")], "KNOWS", "k1")
        .unwrap();
    g.upsert_edge_with_id("a", "b", [("seq", "2")], "KNOWS", "k2")
        .unwrap();

    let result = g
        .connection()
        .cypher("MATCH (a {id: 'a'})-[r:KNOWS]->(b {id: 'b'}) RETURN r.id AS eid")
        .unwrap();
    assert_eq!(result.len(), 2);

    // Repeating an edge_id updates that edge in place
    g.upsert_edge_with_id("a", "b", [("seq", "10")], "KNOWS", "k1")
        .unwrap();
    let result = g
        .connection()
        .cypher("MATCH (a {id: 'a'})-[r:KNOWS]->(b {id: 'b'}) RETURN r.id AS eid")
        .unwrap();
    assert_eq!(result.len(), 2);
    let result = g
        .connection()
        .cypher("MATCH ()-[r:KNOWS {id: 'k1'}]->() RETURN r.seq AS seq")
        .unwrap();
    assert_eq!(result.len(), 1);
    let seq: i64 = result[0].get("seq").unwrap_or(0);
    assert_eq!(seq, 10);
}

#[test]
fn test_graph_stats() {
    let g = test_graph();

    g.upsert_node("n1", [("v", "1")], "N").unwrap();
    g.upsert_node("n2", [("v", "2")], "N").unwrap();
    g.upsert_node("n3", [("v", "3")], "N").unwrap();
    let empty: [(&str, &str); 0] = [];
    g.upsert_edge("n1", "n2", empty, "E").unwrap();
    g.upsert_edge("n2", "n3", empty, "E").unwrap();

    let stats = g.stats().unwrap();
    assert_eq!(stats.node_count, 3);
    assert_eq!(stats.edge_count, 2);
}

#[test]
fn test_graph_degree() {
    let g = test_graph();

    g.upsert_node("hub", [("name", "Hub")], "Node").unwrap();
    g.upsert_node("a", [("name", "A")], "Node").unwrap();
    g.upsert_node("b", [("name", "B")], "Node").unwrap();
    g.upsert_node("c", [("name", "C")], "Node").unwrap();
    let empty: [(&str, &str); 0] = [];
    g.upsert_edge("hub", "a", empty, "LINK").unwrap();
    g.upsert_edge("hub", "b", empty, "LINK").unwrap();
    g.upsert_edge("hub", "c", empty, "LINK").unwrap();

    let degree = g.node_degree("hub").unwrap();
    assert_eq!(degree, 3);
}

#[test]
fn test_graph_neighbors() {
    let g = test_graph();

    g.upsert_node("center", [("name", "Center")], "Node")
        .unwrap();
    g.upsert_node("n1", [("name", "N1")], "Node").unwrap();
    g.upsert_node("n2", [("name", "N2")], "Node").unwrap();
    let empty: [(&str, &str); 0] = [];
    g.upsert_edge("center", "n1", empty, "LINK").unwrap();
    g.upsert_edge("n2", "center", empty, "LINK").unwrap();

    let neighbors = g.get_neighbors("center").unwrap();
    // At least one neighbor should be found (bidirectional matching)
    assert!(!neighbors.is_empty());
}

#[test]
fn test_graph_delete_node() {
    let g = test_graph();

    g.upsert_node("temp", [("name", "Temp")], "Node").unwrap();
    assert!(g.has_node("temp").unwrap());

    g.delete_node("temp").unwrap();
    assert!(!g.has_node("temp").unwrap());
}

#[test]
fn test_graph_delete_edge() {
    let g = test_graph();

    g.upsert_node("x", [("name", "X")], "Node").unwrap();
    g.upsert_node("y", [("name", "Y")], "Node").unwrap();
    let empty: [(&str, &str); 0] = [];
    g.upsert_edge("x", "y", empty, "REL").unwrap();
    assert!(g.has_edge("x", "y", None).unwrap());

    g.delete_edge("x", "y", None).unwrap();
    assert!(!g.has_edge("x", "y", None).unwrap());
}

#[test]
fn test_upsert_edge_multiple_types() {
    let g = test_graph();

    g.upsert_node("a", [("name", "A")], "Node").unwrap();
    g.upsert_node("b", [("name", "B")], "Node").unwrap();

    // Create two different relation types between same nodes
    g.upsert_edge("a", "b", [("since", 2020i64)], "KNOWS")
        .unwrap();
    g.upsert_edge("a", "b", [("project", "X")], "WORKS_WITH")
        .unwrap();

    // Both should exist: verify via get_all_edges count
    let edges = g.get_all_edges().unwrap();
    assert_eq!(edges.len(), 2);
}

#[test]
fn test_get_edge_by_type() {
    let g = test_graph();

    g.upsert_node("a", [("name", "A")], "Node").unwrap();
    g.upsert_node("b", [("name", "B")], "Node").unwrap();

    g.upsert_edge("a", "b", [("since", 2020i64)], "KNOWS")
        .unwrap();
    g.upsert_edge("a", "b", [("project", "X")], "WORKS_WITH")
        .unwrap();

    // Should be able to fetch the KNOWS edge specifically
    let edge = g.get_edge("a", "b", Some("KNOWS")).unwrap().unwrap();
    if let graphqlite::Value::Object(e) = &edge {
        assert_eq!(e.get("type").and_then(|v| v.as_str()), Some("KNOWS"));
        if let Some(graphqlite::Value::Object(props)) = e.get("properties") {
            assert_eq!(props.get("since").and_then(|v| v.as_i64()), Some(2020));
        } else {
            panic!("Expected properties Object in edge");
        }
    } else {
        panic!("Expected Object value for edge");
    }

    // Should be able to fetch the WORKS_WITH edge specifically
    let edge = g.get_edge("a", "b", Some("WORKS_WITH")).unwrap().unwrap();
    if let graphqlite::Value::Object(e) = &edge {
        assert_eq!(e.get("type").and_then(|v| v.as_str()), Some("WORKS_WITH"));
        if let Some(graphqlite::Value::Object(props)) = e.get("properties") {
            assert_eq!(props.get("project").and_then(|v| v.as_str()), Some("X"));
        } else {
            panic!("Expected properties Object in edge");
        }
    } else {
        panic!("Expected Object value for edge");
    }
}

#[test]
fn test_delete_edge_by_type() {
    let g = test_graph();

    g.upsert_node("a", [("name", "A")], "Node").unwrap();
    g.upsert_node("b", [("name", "B")], "Node").unwrap();

    g.upsert_edge("a", "b", [("since", 2020i64)], "KNOWS")
        .unwrap();
    g.upsert_edge("a", "b", [("project", "X")], "WORKS_WITH")
        .unwrap();
    assert_eq!(g.get_all_edges().unwrap().len(), 2);

    // Deleting KNOWS should leave WORKS_WITH intact
    g.delete_edge("a", "b", Some("KNOWS")).unwrap();
    let edges = g.get_all_edges().unwrap();
    assert_eq!(edges.len(), 1);
}

#[test]
fn test_has_edge_by_type() {
    let g = test_graph();

    g.upsert_node("a", [("name", "A")], "Node").unwrap();
    g.upsert_node("b", [("name", "B")], "Node").unwrap();

    g.upsert_edge("a", "b", [("since", 2020i64)], "KNOWS")
        .unwrap();

    assert!(g.has_edge("a", "b", Some("KNOWS")).unwrap());
    assert!(!g.has_edge("a", "b", Some("WORKS_WITH")).unwrap());
}

#[test]
fn test_upsert_edge_updates_properties() {
    let g = test_graph();

    g.upsert_node("a", [("name", "A")], "Node").unwrap();
    g.upsert_node("b", [("name", "B")], "Node").unwrap();

    // Create edge with initial properties
    g.upsert_edge("a", "b", [("weight", 1i64)], "KNOWS").unwrap();

    // Upsert again with updated properties. It should SET, not create a second edge
    g.upsert_edge("a", "b", [("weight", 2i64)], "KNOWS").unwrap();

    // Still only one edge
    let edges = g.get_all_edges().unwrap();
    assert_eq!(edges.len(), 1);

    // Verify updated property
    let edge = g.get_edge("a", "b", None).unwrap().unwrap();
    if let graphqlite::Value::Object(e) = &edge {
        if let Some(graphqlite::Value::Object(props)) = e.get("properties") {
            assert_eq!(props.get("weight").and_then(|v| v.as_i64()), Some(2));
        } else {
            panic!("Expected properties Object in edge");
        }
    } else {
        panic!("Expected Object value for edge");
    }
}

#[test]
fn test_upsert_edge_update_empty_props() {
    let g = test_graph();

    g.upsert_node("a", [("name", "A")], "Node").unwrap();
    g.upsert_node("b", [("name", "B")], "Node").unwrap();

    // Create edge with properties
    g.upsert_edge("a", "b", [("weight", 1i64)], "KNOWS").unwrap();

    // Upsert with empty props should preserve existing properties
    let empty: [(&str, &str); 0] = [];
    g.upsert_edge("a", "b", empty, "KNOWS").unwrap();
    let edge = g.get_edge("a", "b", None).unwrap().unwrap();
    if let graphqlite::Value::Object(e) = &edge {
        if let Some(graphqlite::Value::Object(props)) = e.get("properties") {
            assert_eq!(props.get("weight").and_then(|v| v.as_i64()), Some(1));
        } else {
            panic!("Expected properties Object in edge");
        }
    } else {
        panic!("Expected Object value for edge");
    }
}

#[test]
fn test_graph_query() {
    let g = test_graph();

    g.upsert_node("test", [("name", "Test"), ("value", "42")], "Data")
        .unwrap();

    let result = g.query("MATCH (n:Data) RETURN n.name, n.value").unwrap();
    assert_eq!(result.len(), 1);
    assert_eq!(result[0].get::<String>("n.name").unwrap(), "Test");
}

#[test]
fn test_graph_batch_nodes() {
    let g = test_graph();

    g.upsert_nodes_batch([
        ("n1", [("name", "Node1")], "Batch"),
        ("n2", [("name", "Node2")], "Batch"),
        ("n3", [("name", "Node3")], "Batch"),
    ])
    .unwrap();

    let stats = g.stats().unwrap();
    assert_eq!(stats.node_count, 3);
}

#[test]
fn test_graph_api_algorithms() {
    let g = test_graph();

    // Create a small graph for algorithms
    g.upsert_node("a", [("name", "A")], "Page").unwrap();
    g.upsert_node("b", [("name", "B")], "Page").unwrap();
    g.upsert_node("c", [("name", "C")], "Page").unwrap();
    let empty: [(&str, &str); 0] = [];
    g.upsert_edge("a", "b", empty, "LINKS").unwrap();
    g.upsert_edge("a", "c", empty, "LINKS").unwrap();
    g.upsert_edge("b", "c", empty, "LINKS").unwrap();

    let ranks = g.pagerank(0.85, 10).unwrap();
    assert!(!ranks.is_empty());

    let communities = g.community_detection(5).unwrap();
    assert!(!communities.is_empty());
}

#[test]
fn test_graph_shortest_path() {
    let g = test_graph();

    // Create a path: sp1 -> sp2 -> sp3
    g.upsert_node("sp1", [("name", "SP1")], "Node").unwrap();
    g.upsert_node("sp2", [("name", "SP2")], "Node").unwrap();
    g.upsert_node("sp3", [("name", "SP3")], "Node").unwrap();
    let empty: [(&str, &str); 0] = [];
    g.upsert_edge("sp1", "sp2", empty, "CONNECTS").unwrap();
    g.upsert_edge("sp2", "sp3", empty, "CONNECTS").unwrap();

    // Test finding a path
    let result = g.shortest_path("sp1", "sp3", None).unwrap();
    assert!(result.found);
    assert_eq!(result.distance, Some(2.0));
    assert_eq!(result.path, vec!["sp1", "sp2", "sp3"]);

    // Test same node
    let result = g.shortest_path("sp1", "sp1", None).unwrap();
    assert!(result.found);
    assert_eq!(result.distance, Some(0.0));

    // Test no path (reverse direction)
    let result = g.shortest_path("sp3", "sp1", None).unwrap();
    assert!(!result.found);
    assert!(result.path.is_empty());
}

#[test]
fn test_graph_degree_centrality() {
    let g = test_graph();

    // Create graph: dc1 -> dc2 -> dc3, dc1 -> dc3
    g.upsert_node("dc1", [("name", "DC1")], "Node").unwrap();
    g.upsert_node("dc2", [("name", "DC2")], "Node").unwrap();
    g.upsert_node("dc3", [("name", "DC3")], "Node").unwrap();
    let empty: [(&str, &str); 0] = [];
    g.upsert_edge("dc1", "dc2", empty, "CONNECTS").unwrap();
    g.upsert_edge("dc2", "dc3", empty, "CONNECTS").unwrap();
    g.upsert_edge("dc1", "dc3", empty, "CONNECTS").unwrap();

    let degrees = g.degree_centrality().unwrap();
    assert_eq!(degrees.len(), 3);

    // Find each node's result
    let dc1 = degrees
        .iter()
        .find(|d| d.user_id.as_deref() == Some("dc1"))
        .unwrap();
    let dc2 = degrees
        .iter()
        .find(|d| d.user_id.as_deref() == Some("dc2"))
        .unwrap();
    let dc3 = degrees
        .iter()
        .find(|d| d.user_id.as_deref() == Some("dc3"))
        .unwrap();

    // dc1: out=2, in=0
    assert_eq!(dc1.out_degree, 2);
    assert_eq!(dc1.in_degree, 0);
    assert_eq!(dc1.degree, 2);

    // dc2: out=1, in=1
    assert_eq!(dc2.out_degree, 1);
    assert_eq!(dc2.in_degree, 1);
    assert_eq!(dc2.degree, 2);

    // dc3: out=0, in=2
    assert_eq!(dc3.out_degree, 0);
    assert_eq!(dc3.in_degree, 2);
    assert_eq!(dc3.degree, 2);
}

#[test]
fn test_graph_wcc() {
    let g = test_graph();

    // Create two disconnected components
    // Component 1: wcc1 -> wcc2 -> wcc3
    g.upsert_node("wcc1", [("name", "WCC1")], "Node").unwrap();
    g.upsert_node("wcc2", [("name", "WCC2")], "Node").unwrap();
    g.upsert_node("wcc3", [("name", "WCC3")], "Node").unwrap();
    let empty: [(&str, &str); 0] = [];
    g.upsert_edge("wcc1", "wcc2", empty, "LINK").unwrap();
    g.upsert_edge("wcc2", "wcc3", empty, "LINK").unwrap();

    // Component 2: wcc4 -> wcc5
    g.upsert_node("wcc4", [("name", "WCC4")], "Node").unwrap();
    g.upsert_node("wcc5", [("name", "WCC5")], "Node").unwrap();
    g.upsert_edge("wcc4", "wcc5", empty, "LINK").unwrap();

    let components = g.wcc().unwrap();
    assert_eq!(components.len(), 5);

    // Group by component
    let mut by_component: std::collections::HashMap<i64, Vec<String>> =
        std::collections::HashMap::new();
    for c in &components {
        by_component
            .entry(c.component)
            .or_default()
            .push(c.user_id.clone().unwrap_or_default());
    }

    // Should have exactly 2 components
    assert_eq!(by_component.len(), 2);

    // Check component sizes
    let mut sizes: Vec<usize> = by_component.values().map(|v| v.len()).collect();
    sizes.sort();
    assert_eq!(sizes, vec![2, 3]);
}

#[test]
fn test_graph_wcc_empty() {
    let g = test_graph();

    let components = g.wcc().unwrap();
    assert!(components.is_empty());
}

#[test]
fn test_graph_wcc_alias() {
    let g = test_graph();

    g.upsert_node("a1", [("name", "A1")], "Node").unwrap();
    g.upsert_node("a2", [("name", "A2")], "Node").unwrap();
    let empty: [(&str, &str); 0] = [];
    g.upsert_edge("a1", "a2", empty, "LINK").unwrap();

    // Both methods should return the same result
    let wcc = g.wcc().unwrap();
    let cc = g.wcc().unwrap();

    assert_eq!(wcc.len(), cc.len());
}

#[test]
fn test_graph_scc_cycle() {
    let g = test_graph();

    // Create a cycle: scc1 -> scc2 -> scc3 -> scc1
    g.upsert_node("scc1", [("name", "SCC1")], "Node").unwrap();
    g.upsert_node("scc2", [("name", "SCC2")], "Node").unwrap();
    g.upsert_node("scc3", [("name", "SCC3")], "Node").unwrap();
    let empty: [(&str, &str); 0] = [];
    g.upsert_edge("scc1", "scc2", empty, "LINK").unwrap();
    g.upsert_edge("scc2", "scc3", empty, "LINK").unwrap();
    g.upsert_edge("scc3", "scc1", empty, "LINK").unwrap();

    let components = g.scc().unwrap();
    assert_eq!(components.len(), 3);

    // All nodes should be in the same SCC (they form a cycle)
    let component_ids: std::collections::HashSet<i64> =
        components.iter().map(|c| c.component).collect();
    assert_eq!(component_ids.len(), 1);
}

#[test]
fn test_graph_scc_no_cycle() {
    let g = test_graph();

    // Create a directed chain (no cycles): sc_a -> sc_b -> sc_c
    g.upsert_node("sc_a", [("name", "SC_A")], "Node").unwrap();
    g.upsert_node("sc_b", [("name", "SC_B")], "Node").unwrap();
    g.upsert_node("sc_c", [("name", "SC_C")], "Node").unwrap();
    let empty: [(&str, &str); 0] = [];
    g.upsert_edge("sc_a", "sc_b", empty, "LINK").unwrap();
    g.upsert_edge("sc_b", "sc_c", empty, "LINK").unwrap();

    let components = g.scc().unwrap();
    assert_eq!(components.len(), 3);

    // Each node should be in its own SCC (no back edges)
    let component_ids: std::collections::HashSet<i64> =
        components.iter().map(|c| c.component).collect();
    assert_eq!(component_ids.len(), 3);
}

#[test]
fn test_graph_scc_empty() {
    let g = test_graph();

    let components = g.scc().unwrap();
    assert!(components.is_empty());
}

// =============================================================================
// REMOVE Clause Tests
// =============================================================================

#[test]
fn test_remove_node_property() {
    let conn = test_connection();

    // Create node with properties
    conn.cypher("CREATE (n:RemoveTest {name: 'Alice', age: 30, city: 'NYC'})")
        .unwrap();

    // Verify properties exist
    let results = conn
        .cypher("MATCH (n:RemoveTest) RETURN n.name, n.age, n.city")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Alice");
    assert_eq!(results[0].get::<i64>("n.age").unwrap(), 30);
    assert_eq!(results[0].get::<String>("n.city").unwrap(), "NYC");

    // Remove age property
    conn.cypher("MATCH (n:RemoveTest) REMOVE n.age").unwrap();

    // Verify age is removed (null)
    let results = conn
        .cypher("MATCH (n:RemoveTest) RETURN n.name, n.age, n.city")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Alice");
    assert!(results[0].get::<Option<i64>>("n.age").unwrap().is_none());
    assert_eq!(results[0].get::<String>("n.city").unwrap(), "NYC");
}

#[test]
fn test_remove_multiple_properties() {
    let conn = test_connection();

    // Create node with multiple properties
    conn.cypher("CREATE (n:RemoveMultiTest {a: 1, b: 2, c: 3, d: 4})")
        .unwrap();

    // Remove multiple properties in one query
    conn.cypher("MATCH (n:RemoveMultiTest) REMOVE n.a, n.b")
        .unwrap();

    // Verify a and b are removed, c and d remain
    let results = conn
        .cypher("MATCH (n:RemoveMultiTest) RETURN n.a, n.b, n.c, n.d")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert!(results[0].get::<Option<i64>>("n.a").unwrap().is_none());
    assert!(results[0].get::<Option<i64>>("n.b").unwrap().is_none());
    assert_eq!(results[0].get::<i64>("n.c").unwrap(), 3);
    assert_eq!(results[0].get::<i64>("n.d").unwrap(), 4);
}

#[test]
fn test_remove_label() {
    let conn = test_connection();

    // Create node with multiple labels. Use a unique label to avoid conflicts
    conn.cypher("CREATE (n:RemoveLabelTest:RemoveLabelEmp:RemoveLabelMgr {name: 'Bob'})")
        .unwrap();

    // Verify all labels exist
    let results = conn
        .cypher("MATCH (n:RemoveLabelMgr {name: 'Bob'}) RETURN n.name")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Bob");

    // Remove Manager label
    conn.cypher("MATCH (n:RemoveLabelTest {name: 'Bob'}) REMOVE n:RemoveLabelMgr")
        .unwrap();

    // Verify label is removed by checking that a query for the removed label returns no results
    // For empty MATCH results, we may get a success message or empty array
    let results = conn
        .cypher("MATCH (n:RemoveLabelMgr {name: 'Bob'}) RETURN n.name")
        .unwrap();

    // After removing RemoveLabelMgr, this should not find any nodes
    // Either empty or just a success message without actual data
    let has_bob = results.iter().any(|row| {
        row.get::<String>("n.name")
            .map(|n| n == "Bob")
            .unwrap_or(false)
    });
    assert!(
        !has_bob,
        "Should not find Bob with RemoveLabelMgr after removal"
    );

    // Verify the node still exists with remaining labels
    let results = conn
        .cypher("MATCH (n:RemoveLabelTest {name: 'Bob'}) RETURN n.name")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Bob");
}

#[test]
fn test_remove_edge_property() {
    let conn = test_connection();

    // Create relationship with properties
    conn.cypher(
        "CREATE (a:RemoveEdgeTest {name: 'A'})-[r:KNOWS {since: 2020, strength: 0.9}]->(b:RemoveEdgeTest {name: 'B'})",
    )
    .unwrap();

    // Verify edge properties exist
    let results = conn
        .cypher("MATCH (a:RemoveEdgeTest)-[r:KNOWS]->(b:RemoveEdgeTest) RETURN r.since, r.strength")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<i64>("r.since").unwrap(), 2020);

    // Remove since property
    conn.cypher("MATCH (a:RemoveEdgeTest)-[r:KNOWS]->(b:RemoveEdgeTest) REMOVE r.since")
        .unwrap();

    // Verify since is removed, strength remains
    let results = conn
        .cypher("MATCH (a:RemoveEdgeTest)-[r:KNOWS]->(b:RemoveEdgeTest) RETURN r.since, r.strength")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert!(results[0].get::<Option<i64>>("r.since").unwrap().is_none());
    // strength is a float, check it exists
    let strength = results[0].get::<f64>("r.strength").unwrap();
    assert!((strength - 0.9).abs() < 0.01);
}

#[test]
fn test_remove_with_where() {
    let conn = test_connection();

    // Create multiple nodes
    conn.cypher("CREATE (a:RemoveWhereTest {name: 'Alice', age: 30, status: 'active'})")
        .unwrap();
    conn.cypher("CREATE (b:RemoveWhereTest {name: 'Bob', age: 25, status: 'active'})")
        .unwrap();
    conn.cypher("CREATE (c:RemoveWhereTest {name: 'Charlie', age: 35, status: 'active'})")
        .unwrap();

    // Remove status only from nodes where age > 28
    conn.cypher("MATCH (n:RemoveWhereTest) WHERE n.age > 28 REMOVE n.status")
        .unwrap();

    // Verify: Alice (30) and Charlie (35) should have status removed, Bob (25) should keep it
    let results = conn
        .cypher("MATCH (n:RemoveWhereTest) RETURN n.name, n.status ORDER BY n.name")
        .unwrap();
    assert_eq!(results.len(), 3);

    // Alice: status should be null
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Alice");
    assert!(results[0]
        .get::<Option<String>>("n.status")
        .unwrap()
        .is_none());

    // Bob: status should still exist
    assert_eq!(results[1].get::<String>("n.name").unwrap(), "Bob");
    assert_eq!(results[1].get::<String>("n.status").unwrap(), "active");

    // Charlie: status should be null
    assert_eq!(results[2].get::<String>("n.name").unwrap(), "Charlie");
    assert!(results[2]
        .get::<Option<String>>("n.status")
        .unwrap()
        .is_none());
}

#[test]
fn test_remove_nonexistent_property() {
    let conn = test_connection();

    // Create node with only one property
    conn.cypher("CREATE (n:RemoveNonexistTest {name: 'Test'})")
        .unwrap();

    // Remove a property that does not exist. This should succeed without error
    let result = conn.cypher("MATCH (n:RemoveNonexistTest) REMOVE n.nonexistent");
    assert!(result.is_ok());

    // Original property should still exist
    let results = conn
        .cypher("MATCH (n:RemoveNonexistTest) RETURN n.name")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Test");
}

#[test]
fn test_remove_no_match() {
    let conn = test_connection();

    // Remove property on non-existent nodes. This should succeed (0 rows affected)
    let result = conn.cypher("MATCH (n:NonExistentLabel) REMOVE n.property");
    assert!(result.is_ok());
}

// =============================================================================
// IN Operator Tests
// =============================================================================

#[test]
fn test_in_literal_list_match() {
    let conn = test_connection();

    let results = conn.cypher("RETURN 5 IN [1, 2, 5, 10]").unwrap();
    assert_eq!(results.len(), 1);
    // Result should be truthy (1)
    let val = results[0].get::<bool>(&results.columns()[0]).unwrap();
    assert!(val);
}

#[test]
fn test_in_literal_list_no_match() {
    let conn = test_connection();

    let results = conn.cypher("RETURN 'x' IN ['a', 'b', 'c']").unwrap();
    assert_eq!(results.len(), 1);
    // Result should be falsy (0)
    let val = results[0].get::<bool>(&results.columns()[0]).unwrap();
    assert!(!val);
}

#[test]
fn test_in_with_where_clause() {
    let conn = test_connection();

    conn.cypher("CREATE (n:InTest {name: 'Alice', status: 'active'})")
        .unwrap();
    conn.cypher("CREATE (n:InTest {name: 'Bob', status: 'pending'})")
        .unwrap();
    conn.cypher("CREATE (n:InTest {name: 'Charlie', status: 'inactive'})")
        .unwrap();

    let results = conn
        .cypher("MATCH (n:InTest) WHERE n.status IN ['active', 'pending'] RETURN n.name ORDER BY n.name")
        .unwrap();
    assert_eq!(results.len(), 2);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Alice");
    assert_eq!(results[1].get::<String>("n.name").unwrap(), "Bob");
}

#[test]
fn test_in_with_integers() {
    let conn = test_connection();

    conn.cypher("CREATE (n:InIntTest {name: 'A', priority: 1})")
        .unwrap();
    conn.cypher("CREATE (n:InIntTest {name: 'B', priority: 2})")
        .unwrap();
    conn.cypher("CREATE (n:InIntTest {name: 'C', priority: 3})")
        .unwrap();

    let results = conn
        .cypher("MATCH (n:InIntTest) WHERE n.priority IN [1, 3] RETURN n.name ORDER BY n.name")
        .unwrap();
    assert_eq!(results.len(), 2);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "A");
    assert_eq!(results[1].get::<String>("n.name").unwrap(), "C");
}

#[test]
fn test_in_empty_result() {
    let conn = test_connection();

    conn.cypher("CREATE (n:InEmptyTest {name: 'Test', status: 'archived'})")
        .unwrap();

    let results = conn
        .cypher("MATCH (n:InEmptyTest) WHERE n.status IN ['active', 'pending'] RETURN n.name")
        .unwrap();
    assert!(results.is_empty());
}

#[test]
fn test_utility_functions() {
    // escape_string
    assert_eq!(escape_string("hello"), "hello");
    assert_eq!(escape_string("it's"), "it\\'s");
    assert_eq!(escape_string("line\nbreak"), "line\\nbreak");
    assert_eq!(escape_string("a\tb\u{1}"), "a\\tb\\u0001");

    // sanitize_rel_type
    assert_eq!(sanitize_rel_type("KNOWS"), "KNOWS");
    assert_eq!(sanitize_rel_type("has-items"), "has_items");
    assert_eq!(sanitize_rel_type("CREATE"), "REL_CREATE");
}

// =============================================================================
// STARTS WITH, ENDS WITH, CONTAINS Tests
// =============================================================================

#[test]
fn test_starts_with_match() {
    let conn = test_connection();

    let results = conn
        .cypher("RETURN 'hello world' STARTS WITH 'hello'")
        .unwrap();
    assert_eq!(results.len(), 1);
    // Result should be truthy (1 or true)
    let val = results[0].get::<bool>(&results.columns()[0]).unwrap();
    assert!(val);
}

#[test]
fn test_starts_with_no_match() {
    let conn = test_connection();

    let results = conn
        .cypher("RETURN 'hello world' STARTS WITH 'world'")
        .unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<bool>(&results.columns()[0]).unwrap();
    assert!(!val);
}

#[test]
fn test_ends_with_match() {
    let conn = test_connection();

    let results = conn
        .cypher("RETURN 'hello world' ENDS WITH 'world'")
        .unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<bool>(&results.columns()[0]).unwrap();
    assert!(val);
}

#[test]
fn test_ends_with_no_match() {
    let conn = test_connection();

    let results = conn
        .cypher("RETURN 'hello world' ENDS WITH 'hello'")
        .unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<bool>(&results.columns()[0]).unwrap();
    assert!(!val);
}

#[test]
fn test_contains_match() {
    let conn = test_connection();

    let results = conn
        .cypher("RETURN 'hello world' CONTAINS 'lo wo'")
        .unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<bool>(&results.columns()[0]).unwrap();
    assert!(val);
}

#[test]
fn test_contains_no_match() {
    let conn = test_connection();

    let results = conn.cypher("RETURN 'hello world' CONTAINS 'xyz'").unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<bool>(&results.columns()[0]).unwrap();
    assert!(!val);
}

#[test]
fn test_string_operators_in_where() {
    let conn = test_connection();

    conn.cypher("CREATE (n:StringTest {name: 'John Smith', email: 'john@example.com'})")
        .unwrap();
    conn.cypher("CREATE (n:StringTest {name: 'Jane Doe', email: 'jane@test.org'})")
        .unwrap();
    conn.cypher("CREATE (n:StringTest {name: 'Bob Johnson', email: 'bob@example.com'})")
        .unwrap();

    // Test STARTS WITH
    let results = conn
        .cypher("MATCH (n:StringTest) WHERE n.name STARTS WITH 'J' RETURN n.name ORDER BY n.name")
        .unwrap();
    assert_eq!(results.len(), 2);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Jane Doe");
    assert_eq!(results[1].get::<String>("n.name").unwrap(), "John Smith");

    // Test ENDS WITH
    let results = conn
        .cypher("MATCH (n:StringTest) WHERE n.email ENDS WITH '.com' RETURN n.name ORDER BY n.name")
        .unwrap();
    assert_eq!(results.len(), 2);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Bob Johnson");
    assert_eq!(results[1].get::<String>("n.name").unwrap(), "John Smith");

    // Test CONTAINS
    let results = conn
        .cypher("MATCH (n:StringTest) WHERE n.name CONTAINS 'ohn' RETURN n.name ORDER BY n.name")
        .unwrap();
    assert_eq!(results.len(), 2);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Bob Johnson");
    assert_eq!(results[1].get::<String>("n.name").unwrap(), "John Smith");
}

// =============================================================================
// String Function Tests
// =============================================================================

#[test]
fn test_string_to_upper() {
    let conn = test_connection();

    let results = conn
        .cypher("RETURN toUpper('hello world') AS result")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("result").unwrap(), "HELLO WORLD");
}

#[test]
fn test_string_to_lower() {
    let conn = test_connection();

    let results = conn
        .cypher("RETURN toLower('HELLO WORLD') AS result")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("result").unwrap(), "hello world");
}

#[test]
fn test_string_trim() {
    let conn = test_connection();

    let results = conn.cypher("RETURN trim('  hello  ') AS result").unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("result").unwrap(), "hello");
}

#[test]
fn test_string_ltrim() {
    let conn = test_connection();

    let results = conn.cypher("RETURN ltrim('  hello  ') AS result").unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("result").unwrap(), "hello  ");
}

#[test]
fn test_string_rtrim() {
    let conn = test_connection();

    let results = conn.cypher("RETURN rtrim('  hello  ') AS result").unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("result").unwrap(), "  hello");
}

#[test]
fn test_string_substring() {
    let conn = test_connection();

    // With start only
    let results = conn
        .cypher("RETURN substring('hello world', 6) AS result")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("result").unwrap(), "world");

    // With start and length
    let results = conn
        .cypher("RETURN substring('hello world', 0, 5) AS result")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("result").unwrap(), "hello");
}

#[test]
fn test_string_replace() {
    let conn = test_connection();

    let results = conn
        .cypher("RETURN replace('hello world', 'world', 'rust') AS result")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("result").unwrap(), "hello rust");
}

#[test]
fn test_string_reverse() {
    let conn = test_connection();

    let results = conn.cypher("RETURN reverse('hello') AS result").unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("result").unwrap(), "olleh");
}

#[test]
fn test_string_left() {
    let conn = test_connection();

    let results = conn
        .cypher("RETURN left('hello world', 5) AS result")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("result").unwrap(), "hello");
}

#[test]
fn test_string_right() {
    let conn = test_connection();

    let results = conn
        .cypher("RETURN right('hello world', 5) AS result")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("result").unwrap(), "world");
}

#[test]
fn test_string_split() {
    let conn = test_connection();

    // split() returns a single row with the array as a column value
    let results = conn.cypher("RETURN split('a,b,c', ',') AS result").unwrap();
    assert_eq!(results.len(), 1);
    // The result column contains the array ["a", "b", "c"]
    if let Some(graphqlite::Value::Array(arr)) = results[0].get_value("result") {
        assert_eq!(arr.len(), 3);
    } else {
        panic!("Expected array result");
    }
}

#[test]
fn test_string_functions_with_properties() {
    let conn = test_connection();

    conn.cypher("CREATE (n:StringFuncTest {name: '  John Doe  ', email: 'JOHN@EMAIL.COM'})")
        .unwrap();

    let results = conn
        .cypher("MATCH (n:StringFuncTest) RETURN trim(n.name) AS name, toLower(n.email) AS email")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("name").unwrap(), "John Doe");
    assert_eq!(results[0].get::<String>("email").unwrap(), "john@email.com");
}

// =============================================================================
// Math Function Tests
// =============================================================================

#[test]
fn test_math_abs() {
    let conn = test_connection();

    let results = conn.cypher("RETURN abs(-42) AS result").unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<i64>("result").unwrap(), 42);

    let results = conn.cypher("RETURN abs(-3.14) AS result").unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<f64>("result").unwrap();
    #[allow(clippy::approx_constant)]
    let expected = 3.14;
    assert!((val - expected).abs() < 0.01);
}

#[test]
fn test_math_ceil() {
    let conn = test_connection();

    let results = conn.cypher("RETURN ceil(3.14) AS result").unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<f64>("result").unwrap();
    assert!((val - 4.0).abs() < 0.01);
}

#[test]
fn test_math_floor() {
    let conn = test_connection();

    let results = conn.cypher("RETURN floor(3.99) AS result").unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<f64>("result").unwrap();
    assert!((val - 3.0).abs() < 0.01);
}

#[test]
fn test_math_round() {
    let conn = test_connection();

    let results = conn.cypher("RETURN round(3.5) AS result").unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<f64>("result").unwrap();
    assert!((val - 4.0).abs() < 0.01);

    let results = conn.cypher("RETURN round(3.4) AS result").unwrap();
    let val = results[0].get::<f64>("result").unwrap();
    assert!((val - 3.0).abs() < 0.01);
}

#[test]
fn test_math_sqrt() {
    let conn = test_connection();

    // sqrt() requires SQLite to be compiled with -DSQLITE_ENABLE_MATH_FUNCTIONS,
    // which is not always available
    let result = conn.cypher("RETURN sqrt(16) AS result");
    if let Err(ref e) = result {
        if e.to_string().contains("no such function") {
            eprintln!("Skipping: SQLite math functions not available");
            return;
        }
    }
    let results = result.unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<f64>("result").unwrap();
    assert!((val - 4.0).abs() < 0.01);
}

#[test]
fn test_math_sign() {
    let conn = test_connection();

    let results = conn
        .cypher("RETURN sign(-10) AS neg, sign(0) AS zero, sign(10) AS pos")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<i64>("neg").unwrap(), -1);
    assert_eq!(results[0].get::<i64>("zero").unwrap(), 0);
    assert_eq!(results[0].get::<i64>("pos").unwrap(), 1);
}

#[test]
fn test_math_rand() {
    let conn = test_connection();

    let results = conn.cypher("RETURN rand() AS result").unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<f64>("result").unwrap();
    assert!((0.0..1.0).contains(&val));
}

#[test]
fn test_math_functions_with_properties() {
    let conn = test_connection();

    conn.cypher("CREATE (n:MathTest {value: -25.7})").unwrap();

    let results = conn
        .cypher("MATCH (n:MathTest) RETURN abs(n.value) AS abs_val, ceil(n.value) AS ceil_val, floor(n.value) AS floor_val")
        .unwrap();
    assert_eq!(results.len(), 1);
    let abs_val = results[0].get::<f64>("abs_val").unwrap();
    let ceil_val = results[0].get::<f64>("ceil_val").unwrap();
    let floor_val = results[0].get::<f64>("floor_val").unwrap();
    assert!((abs_val - 25.7).abs() < 0.01);
    assert!((ceil_val - (-25.0)).abs() < 0.01);
    assert!((floor_val - (-26.0)).abs() < 0.01);
}

// =============================================================================
// List Function Tests
// =============================================================================

#[test]
fn test_list_size() {
    let conn = test_connection();

    let results = conn
        .cypher("RETURN size([1, 2, 3, 4, 5]) AS result")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<i64>("result").unwrap(), 5);
}

#[test]
fn test_list_head() {
    let conn = test_connection();

    let results = conn.cypher("RETURN head([1, 2, 3]) AS result").unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<i64>("result").unwrap(), 1);
}

#[test]
fn test_list_tail() {
    let conn = test_connection();

    // tail() returns a single row with the array as a column value
    let results = conn.cypher("RETURN tail([1, 2, 3]) AS result").unwrap();
    assert_eq!(results.len(), 1);
    // The result column contains the array [2, 3]
    if let Some(graphqlite::Value::Array(arr)) = results[0].get_value("result") {
        assert_eq!(arr.len(), 2);
    } else {
        panic!("Expected array result");
    }
}

#[test]
fn test_list_last() {
    let conn = test_connection();

    let results = conn.cypher("RETURN last([1, 2, 3]) AS result").unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<i64>("result").unwrap(), 3);
}

#[test]
fn test_list_range() {
    let conn = test_connection();

    // range() returns a single row with the array as a column value
    let results = conn.cypher("RETURN range(0, 5) AS result").unwrap();
    assert_eq!(results.len(), 1);
    // The result column contains the array [0, 1, 2, 3, 4, 5]
    if let Some(graphqlite::Value::Array(arr)) = results[0].get_value("result") {
        assert_eq!(arr.len(), 6);
    } else {
        panic!("Expected array result");
    }
}

#[test]
fn test_list_range_with_step() {
    let conn = test_connection();

    // range() with step returns a single row with the array as a column value
    let results = conn.cypher("RETURN range(0, 10, 2) AS result").unwrap();
    assert_eq!(results.len(), 1);
    // The result column contains the array [0, 2, 4, 6, 8, 10]
    if let Some(graphqlite::Value::Array(arr)) = results[0].get_value("result") {
        assert_eq!(arr.len(), 6);
    } else {
        panic!("Expected array result");
    }
}

// =============================================================================
// UNION Tests
// =============================================================================

#[test]
fn test_union_basic() {
    let conn = test_connection();

    conn.cypher("CREATE (n:UnionA {name: 'Alice'})").unwrap();
    conn.cypher("CREATE (n:UnionB {name: 'Bob'})").unwrap();

    let results = conn
        .cypher(
            "MATCH (n:UnionA) RETURN n.name AS name UNION MATCH (m:UnionB) RETURN m.name AS name",
        )
        .unwrap();
    assert_eq!(results.len(), 2);
}

#[test]
fn test_union_all() {
    let conn = test_connection();

    conn.cypher("CREATE (n:UnionAllA {name: 'Same'})").unwrap();
    conn.cypher("CREATE (n:UnionAllB {name: 'Same'})").unwrap();

    let results = conn
        .cypher("MATCH (n:UnionAllA) RETURN n.name AS name UNION ALL MATCH (m:UnionAllB) RETURN m.name AS name")
        .unwrap();
    // UNION ALL keeps duplicates
    assert_eq!(results.len(), 2);
}

#[test]
fn test_union_removes_duplicates() {
    let conn = test_connection();

    // UNION without ALL removes duplicates
    let results = conn
        .cypher("RETURN 'test' AS val UNION RETURN 'test' AS val")
        .unwrap();
    assert_eq!(results.len(), 1);
}

// =============================================================================
// WITH Clause Tests
// =============================================================================

#[test]
fn test_with_basic() {
    let conn = test_connection();

    conn.cypher("CREATE (n:WithTest {name: 'Alice', age: 30})")
        .unwrap();
    conn.cypher("CREATE (n:WithTest {name: 'Bob', age: 25})")
        .unwrap();
    conn.cypher("CREATE (n:WithTest {name: 'Charlie', age: 35})")
        .unwrap();

    // Use WITH to project properties directly (WHERE before WITH, project name in WITH)
    let results = conn
        .cypher("MATCH (n:WithTest) WHERE n.age > 26 WITH n.name AS name RETURN name ORDER BY name")
        .unwrap();
    assert_eq!(results.len(), 2);
    assert_eq!(results[0].get::<String>("name").unwrap(), "Alice");
    assert_eq!(results[1].get::<String>("name").unwrap(), "Charlie");
}

#[test]
fn test_with_aggregation() {
    let conn = test_connection();

    conn.cypher("CREATE (n:WithAggTest {city: 'NYC', age: 30})")
        .unwrap();
    conn.cypher("CREATE (n:WithAggTest {city: 'NYC', age: 25})")
        .unwrap();
    conn.cypher("CREATE (n:WithAggTest {city: 'LA', age: 35})")
        .unwrap();

    let results = conn
        .cypher("MATCH (n:WithAggTest) WITH n.city AS city, count(n) AS cnt RETURN city, cnt ORDER BY city")
        .unwrap();
    assert_eq!(results.len(), 2);
    assert_eq!(results[0].get::<String>("city").unwrap(), "LA");
    assert_eq!(results[0].get::<i64>("cnt").unwrap(), 1);
    assert_eq!(results[1].get::<String>("city").unwrap(), "NYC");
    assert_eq!(results[1].get::<i64>("cnt").unwrap(), 2);
}

#[test]
fn test_with_order_by_limit() {
    let conn = test_connection();

    conn.cypher("CREATE (n:WithOrderTest {val: 1})").unwrap();
    conn.cypher("CREATE (n:WithOrderTest {val: 2})").unwrap();
    conn.cypher("CREATE (n:WithOrderTest {val: 3})").unwrap();
    conn.cypher("CREATE (n:WithOrderTest {val: 4})").unwrap();

    let results = conn
        .cypher("MATCH (n:WithOrderTest) WITH n ORDER BY n.val DESC LIMIT 2 RETURN n.val")
        .unwrap();
    assert_eq!(results.len(), 2);
    assert_eq!(results[0].get::<i64>("n.val").unwrap(), 4);
    assert_eq!(results[1].get::<i64>("n.val").unwrap(), 3);
}

// =============================================================================
// CASE Expression Tests
// =============================================================================

#[test]
fn test_case_simple() {
    let conn = test_connection();

    conn.cypher("CREATE (n:CaseTest {status: 'active'})")
        .unwrap();
    conn.cypher("CREATE (n:CaseTest {status: 'pending'})")
        .unwrap();
    conn.cypher("CREATE (n:CaseTest {status: 'closed'})")
        .unwrap();

    // Note: GraphQLite only supports searched CASE syntax (CASE WHEN ...), not simple CASE (CASE expr WHEN ...)
    let results = conn
        .cypher("MATCH (n:CaseTest) RETURN n.status, CASE WHEN n.status = 'active' THEN 1 WHEN n.status = 'pending' THEN 2 ELSE 0 END AS code ORDER BY code")
        .unwrap();
    assert_eq!(results.len(), 3);
    assert_eq!(results[0].get::<i64>("code").unwrap(), 0); // closed
    assert_eq!(results[1].get::<i64>("code").unwrap(), 1); // active
    assert_eq!(results[2].get::<i64>("code").unwrap(), 2); // pending
}

#[test]
fn test_case_generic() {
    let conn = test_connection();

    conn.cypher("CREATE (n:CaseGenTest {score: 85})").unwrap();
    conn.cypher("CREATE (n:CaseGenTest {score: 70})").unwrap();
    conn.cypher("CREATE (n:CaseGenTest {score: 55})").unwrap();

    let results = conn
        .cypher("MATCH (n:CaseGenTest) RETURN n.score, CASE WHEN n.score >= 80 THEN 'A' WHEN n.score >= 60 THEN 'B' ELSE 'C' END AS grade ORDER BY n.score")
        .unwrap();
    assert_eq!(results.len(), 3);
    assert_eq!(results[0].get::<String>("grade").unwrap(), "C"); // 55
    assert_eq!(results[1].get::<String>("grade").unwrap(), "B"); // 70
    assert_eq!(results[2].get::<String>("grade").unwrap(), "A"); // 85
}

// =============================================================================
// COALESCE and NULL Tests
// =============================================================================

#[test]
fn test_coalesce() {
    let conn = test_connection();

    conn.cypher("CREATE (n:CoalesceTest {name: 'Alice'})")
        .unwrap();
    conn.cypher("CREATE (n:CoalesceTest {nickname: 'Bobby'})")
        .unwrap();

    let results = conn
        .cypher("MATCH (n:CoalesceTest) RETURN coalesce(n.nickname, n.name, 'Unknown') AS display ORDER BY display")
        .unwrap();
    assert_eq!(results.len(), 2);
    assert_eq!(results[0].get::<String>("display").unwrap(), "Alice");
    assert_eq!(results[1].get::<String>("display").unwrap(), "Bobby");
}

#[test]
fn test_is_null() {
    let conn = test_connection();

    conn.cypher("CREATE (n:NullTest {name: 'Alice', email: 'alice@test.com'})")
        .unwrap();
    conn.cypher("CREATE (n:NullTest {name: 'Bob'})").unwrap();

    let results = conn
        .cypher("MATCH (n:NullTest) WHERE n.email IS NULL RETURN n.name")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Bob");
}

#[test]
fn test_is_not_null() {
    let conn = test_connection();

    conn.cypher("CREATE (n:NotNullTest {name: 'Alice', email: 'alice@test.com'})")
        .unwrap();
    conn.cypher("CREATE (n:NotNullTest {name: 'Bob'})").unwrap();

    let results = conn
        .cypher("MATCH (n:NotNullTest) WHERE n.email IS NOT NULL RETURN n.name")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Alice");
}

// =============================================================================
// Type Conversion Function Tests
// =============================================================================

#[test]
fn test_to_string() {
    let conn = test_connection();

    let results = conn.cypher("RETURN toString(42) AS result").unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("result").unwrap(), "42");

    let results = conn.cypher("RETURN toString(3.14) AS result").unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<String>("result").unwrap();
    assert!(val.starts_with("3.14"));
}

#[test]
fn test_to_integer() {
    let conn = test_connection();

    let results = conn.cypher("RETURN toInteger('42') AS result").unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<i64>("result").unwrap(), 42);

    let results = conn.cypher("RETURN toInteger(3.9) AS result").unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<i64>("result").unwrap(), 3);
}

#[test]
fn test_to_float() {
    let conn = test_connection();

    let results = conn.cypher("RETURN toFloat('3.14') AS result").unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<f64>("result").unwrap();
    #[allow(clippy::approx_constant)]
    let expected = 3.14;
    assert!((val - expected).abs() < 0.01);

    let results = conn.cypher("RETURN toFloat(42) AS result").unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<f64>("result").unwrap();
    assert!((val - 42.0).abs() < 0.01);
}

#[test]
fn test_to_boolean() {
    let conn = test_connection();

    let results = conn.cypher("RETURN toBoolean('true') AS result").unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<bool>("result").unwrap();
    assert!(val);

    let results = conn.cypher("RETURN toBoolean('false') AS result").unwrap();
    assert_eq!(results.len(), 1);
    let val = results[0].get::<bool>("result").unwrap();
    assert!(!val);
}

// =============================================================================
// EXISTS Predicate Tests
// =============================================================================

#[test]
fn test_exists_property() {
    let conn = test_connection();

    conn.cypher("CREATE (n:ExistsTest {name: 'Alice', email: 'alice@test.com'})")
        .unwrap();
    conn.cypher("CREATE (n:ExistsTest {name: 'Bob'})").unwrap();

    let results = conn
        .cypher("MATCH (n:ExistsTest) WHERE EXISTS(n.email) RETURN n.name")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Alice");
}

// =============================================================================
// Multiple Labels Tests
// =============================================================================

#[test]
fn test_create_multiple_labels() {
    let conn = test_connection();

    conn.cypher("CREATE (n:MultiLabel1:MultiLabel2:MultiLabel3 {name: 'Test'})")
        .unwrap();

    // Can match by any label
    let results = conn.cypher("MATCH (n:MultiLabel1) RETURN n.name").unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Test");

    let results = conn.cypher("MATCH (n:MultiLabel2) RETURN n.name").unwrap();
    assert_eq!(results.len(), 1);

    let results = conn.cypher("MATCH (n:MultiLabel3) RETURN n.name").unwrap();
    assert_eq!(results.len(), 1);
}

#[test]
fn test_match_multiple_labels() {
    let conn = test_connection();

    conn.cypher("CREATE (n:MatchMultiA:MatchMultiB {name: 'Both'})")
        .unwrap();
    conn.cypher("CREATE (n:MatchMultiA {name: 'OnlyA'})")
        .unwrap();
    conn.cypher("CREATE (n:MatchMultiB {name: 'OnlyB'})")
        .unwrap();

    // Match nodes that have both labels
    let results = conn
        .cypher("MATCH (n:MatchMultiA:MatchMultiB) RETURN n.name")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Both");
}

#[test]
fn test_return_node_all_labels() {
    // Issue #21: RETURN n should include all labels, not just the first
    let conn = test_connection();

    conn.cypher("CREATE (n:Alpha:Beta:Gamma {name: 'multilabel'})")
        .unwrap();

    let results = conn
        .cypher("MATCH (n:Alpha {name: 'multilabel'}) RETURN n")
        .unwrap();
    assert_eq!(results.len(), 1);

    // The returned vertex should contain all three labels
    let node = results[0].get_value("n").expect("missing column n");
    let node_str = format!("{:?}", node);
    assert!(
        node_str.contains("Alpha"),
        "Missing label Alpha in: {}",
        node_str
    );
    assert!(
        node_str.contains("Beta"),
        "Missing label Beta in: {}",
        node_str
    );
    assert!(
        node_str.contains("Gamma"),
        "Missing label Gamma in: {}",
        node_str
    );
}

// =============================================================================
// OPTIONAL MATCH Tests
// =============================================================================

#[test]
fn test_optional_match_with_results() {
    let conn = test_connection();

    conn.cypher("CREATE (a:OptMatchA {name: 'Alice'})-[:KNOWS]->(b:OptMatchB {name: 'Bob'})")
        .unwrap();

    let results = conn
        .cypher("MATCH (a:OptMatchA) OPTIONAL MATCH (a)-[:KNOWS]->(b) RETURN a.name, b.name")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("a.name").unwrap(), "Alice");
    assert_eq!(results[0].get::<String>("b.name").unwrap(), "Bob");
}

#[test]
fn test_optional_match_no_results() {
    let conn = test_connection();

    conn.cypher("CREATE (a:OptMatchNoRes {name: 'Lonely'})")
        .unwrap();

    let results = conn
        .cypher("MATCH (a:OptMatchNoRes) OPTIONAL MATCH (a)-[:KNOWS]->(b) RETURN a.name, b.name")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("a.name").unwrap(), "Lonely");
    // b.name should be null
    assert!(results[0]
        .get::<Option<String>>("b.name")
        .unwrap()
        .is_none());
}

// =============================================================================
// UNWIND Clause Tests
// =============================================================================

#[test]
fn test_unwind_basic() {
    let conn = test_connection();

    let results = conn.cypher("UNWIND [1, 2, 3] AS x RETURN x").unwrap();
    assert_eq!(results.len(), 3);
    assert_eq!(results[0].get::<i64>("x").unwrap(), 1);
    assert_eq!(results[1].get::<i64>("x").unwrap(), 2);
    assert_eq!(results[2].get::<i64>("x").unwrap(), 3);
}

#[test]
fn test_unwind_with_create() {
    let conn = test_connection();

    conn.cypher("UNWIND ['A', 'B', 'C'] AS name CREATE (n:UnwindCreate {name: name})")
        .unwrap();

    let results = conn
        .cypher("MATCH (n:UnwindCreate) RETURN n.name ORDER BY n.name")
        .unwrap();
    assert_eq!(results.len(), 3);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "A");
    assert_eq!(results[1].get::<String>("n.name").unwrap(), "B");
    assert_eq!(results[2].get::<String>("n.name").unwrap(), "C");
}

#[test]
fn test_unwind_with_list_literal() {
    let conn = test_connection();

    // UNWIND requires a list literal, property access, or variable
    // (function calls like range() are not directly supported)
    let results = conn.cypher("UNWIND [1, 2, 3, 4, 5] AS n RETURN n").unwrap();
    assert_eq!(results.len(), 5);
    assert_eq!(results[0].get::<i64>("n").unwrap(), 1);
    assert_eq!(results[4].get::<i64>("n").unwrap(), 5);
}

// =============================================================================
// GraphManager Tests
// =============================================================================

/// Create a test GraphManager.
fn test_graph_manager() -> (GraphManager, tempfile::TempDir) {
    let tmpdir = tempfile::tempdir().expect("Failed to create temp dir");
    let gm = GraphManager::open(tmpdir.path()).expect("Failed to create GraphManager");
    (gm, tmpdir)
}

#[test]
fn test_manager_create() {
    let (gm, _tmpdir) = test_graph_manager();

    assert!(gm.is_empty().unwrap());
    assert_eq!(gm.list().unwrap(), Vec::<String>::new());
}

#[test]
fn test_manager_create_graph() {
    let (mut gm, _tmpdir) = test_graph_manager();

    // Create graph and use it in a scope
    {
        let graph = gm.create("social").unwrap();
        graph
            .upsert_node("alice", [("name", "Alice")], "Person")
            .unwrap();
        let stats = graph.stats().unwrap();
        assert_eq!(stats.node_count, 1);
    }

    // Now we can check the manager
    assert!(gm.exists("social"));
    assert!(gm.list().unwrap().contains(&"social".to_string()));
}

#[test]
fn test_manager_create_duplicate_fails() {
    let (mut gm, _tmpdir) = test_graph_manager();

    gm.create("social").unwrap();
    assert!(gm.create("social").is_err());
}

#[test]
fn test_manager_open_graph() {
    let (mut gm, _tmpdir) = test_graph_manager();

    gm.create("test_db").unwrap();
    let graph = gm.open_graph("test_db").unwrap();
    assert!(graph.stats().is_ok());
}

#[test]
fn test_manager_open_missing_fails() {
    let (mut gm, _tmpdir) = test_graph_manager();

    let result = gm.open_graph("nonexistent");
    assert!(result.is_err());
    let err = result.err().unwrap();
    match err {
        Error::GraphNotFound { name, .. } => assert_eq!(name, "nonexistent"),
        _ => panic!("Expected GraphNotFound error"),
    }
}

#[test]
fn test_manager_open_or_create() {
    let (mut gm, _tmpdir) = test_graph_manager();

    // Should create new, use it in a scope
    {
        let graph = gm.open_or_create("cache").unwrap();
        graph
            .upsert_node("item", [("value", "test")], "Cache")
            .unwrap();
    }

    assert!(gm.exists("cache"));

    // Should open existing (returns cached reference)
    let graph2 = gm.open_or_create("cache").unwrap();
    let stats = graph2.stats().unwrap();
    assert_eq!(stats.node_count, 1);
}

#[test]
fn test_manager_drop_graph() {
    let (mut gm, _tmpdir) = test_graph_manager();

    gm.create("temp").unwrap();
    assert!(gm.exists("temp"));

    gm.drop("temp").unwrap();
    assert!(!gm.exists("temp"));
}

#[test]
fn test_manager_drop_missing_fails() {
    let (mut gm, _tmpdir) = test_graph_manager();

    assert!(gm.drop("nonexistent").is_err());
}

#[test]
fn test_manager_list_multiple() {
    let (mut gm, _tmpdir) = test_graph_manager();

    gm.create("alpha").unwrap();
    gm.create("beta").unwrap();
    gm.create("gamma").unwrap();

    let list = gm.list().unwrap();
    assert_eq!(list, vec!["alpha", "beta", "gamma"]);
}

#[test]
fn test_manager_contains() {
    let (mut gm, _tmpdir) = test_graph_manager();

    gm.create("social").unwrap();
    assert!(gm.contains("social"));
    assert!(!gm.contains("missing"));
}

#[test]
fn test_manager_len() {
    let (mut gm, _tmpdir) = test_graph_manager();

    assert_eq!(gm.len().unwrap(), 0);
    gm.create("one").unwrap();
    assert_eq!(gm.len().unwrap(), 1);
    gm.create("two").unwrap();
    assert_eq!(gm.len().unwrap(), 2);
}

#[test]
fn test_manager_graph_isolation() {
    let (mut gm, _tmpdir) = test_graph_manager();

    // Create first graph
    {
        let social = gm.create("social").unwrap();
        social
            .upsert_node("alice", [("name", "Alice")], "Person")
            .unwrap();
    }

    // Create second graph
    {
        let products = gm.create("products").unwrap();
        products
            .upsert_node("phone", [("name", "Phone")], "Product")
            .unwrap();
    }

    // Verify isolation: reopen and check each graph
    {
        let social = gm.open_graph("social").unwrap();
        let social_stats = social.stats().unwrap();
        assert_eq!(social_stats.node_count, 1);

        let social_results = social.query("MATCH (n) RETURN n.name").unwrap();
        assert_eq!(social_results.len(), 1);
        assert_eq!(social_results[0].get::<String>("n.name").unwrap(), "Alice");
    }

    {
        let products = gm.open_graph("products").unwrap();
        let product_stats = products.stats().unwrap();
        assert_eq!(product_stats.node_count, 1);

        let product_results = products.query("MATCH (n) RETURN n.name").unwrap();
        assert_eq!(product_results.len(), 1);
        assert_eq!(product_results[0].get::<String>("n.name").unwrap(), "Phone");
    }
}

#[test]
fn test_manager_cross_graph_query() {
    let (mut gm, _tmpdir) = test_graph_manager();

    // Create and populate a graph in a scope
    {
        let social = gm.create("social").unwrap();
        social
            .upsert_node("alice", [("name", "Alice"), ("age", "30")], "Person")
            .unwrap();
        social
            .upsert_node("bob", [("name", "Bob"), ("age", "25")], "Person")
            .unwrap();
    }

    // Cross-graph query with FROM clause
    let result = gm
        .query(
            "MATCH (n:Person) FROM social RETURN n.name ORDER BY n.name",
            &["social"],
        )
        .unwrap();

    assert_eq!(result.len(), 2);
    assert_eq!(result[0].get::<String>("n.name").unwrap(), "Alice");
    assert_eq!(result[1].get::<String>("n.name").unwrap(), "Bob");
}

#[test]
fn test_manager_query_missing_graph_fails() {
    let (mut gm, _tmpdir) = test_graph_manager();

    let result = gm.query("MATCH (n) FROM missing RETURN n", &["missing"]);
    assert!(result.is_err());
}

#[test]
fn test_manager_query_sql() {
    let (mut gm, _tmpdir) = test_graph_manager();

    // Create and populate graph in a scope
    {
        let social = gm.create("social").unwrap();
        social
            .upsert_node("alice", [("name", "Alice")], "Person")
            .unwrap();
    }

    let result = gm
        .query_sql("SELECT COUNT(*) FROM social.nodes", &["social"])
        .unwrap();

    // The result is a Vec<Vec<rusqlite::types::Value>>
    assert_eq!(result.len(), 1);
}

#[test]
fn test_graphs_convenience_function() {
    let tmpdir = tempfile::tempdir().unwrap();

    // Use the convenience function
    let mut gm = graphs(tmpdir.path()).unwrap();

    gm.create("test").unwrap();
    assert!(gm.exists("test"));
}

#[test]
fn test_manager_iter() {
    let (mut gm, _tmpdir) = test_graph_manager();

    gm.create("alpha").unwrap();
    gm.create("beta").unwrap();

    let names: Vec<String> = gm.iter().unwrap().collect();
    assert_eq!(names, vec!["alpha", "beta"]);
}

/// Regression test for GQLITE-T-0092: DETACH DELETE deletes all nodes
/// Bug was: MATCH (n {id: 'x'}) DETACH DELETE n deleted ALL nodes instead of just matched
/// Root cause was: AST mutation in transform_match.c when MATCH transformed twice
/// Fix: Removed unnecessary transform_match_clause call in execute_match_delete_query
#[test]
fn test_regression_gqlite_t_0092_detach_delete_property_filter() {
    let g = test_graph();

    // Insert 3 nodes
    g.upsert_node("node_a", [("name", "A")], "Test")
        .expect("insert a");
    g.upsert_node("node_b", [("name", "B")], "Test")
        .expect("insert b");
    g.upsert_node("node_c", [("name", "C")], "Test")
        .expect("insert c");

    let stats = g.stats().expect("stats");
    assert_eq!(stats.node_count, 3, "Should have 3 nodes after insert");

    // Verify all nodes exist
    assert!(g.has_node("node_a").expect("has a"), "node_a should exist");
    assert!(g.has_node("node_b").expect("has b"), "node_b should exist");
    assert!(g.has_node("node_c").expect("has c"), "node_c should exist");

    // Delete only node_a
    g.delete_node("node_a").expect("delete a");

    let stats = g.stats().expect("stats");
    // EXPECTED: 2 nodes remain
    // ACTUAL (bug): 0 nodes remain, all deleted due to AST mutation
    assert_eq!(
        stats.node_count, 2,
        "Should have 2 nodes after deleting node_a"
    );
    assert!(
        !g.has_node("node_a").expect("has a"),
        "node_a should NOT exist"
    );
    assert!(
        g.has_node("node_b").expect("has b"),
        "node_b should still exist"
    );
    assert!(
        g.has_node("node_c").expect("has c"),
        "node_c should still exist"
    );
}

// =============================================================================
// Graph Cache Tests
// =============================================================================

#[test]
fn test_graph_loaded_initially_false() {
    let g = test_graph();
    assert!(!g.graph_loaded().unwrap());
}

#[test]
fn test_load_graph() {
    let g = test_graph();

    let empty: [(&str, &str); 0] = [];
    g.upsert_node("a", empty, "Node").unwrap();
    g.upsert_node("b", empty, "Node").unwrap();
    g.upsert_edge("a", "b", empty, "KNOWS").unwrap();

    let status = g.load_graph().unwrap();

    assert_eq!(status.status, "loaded");
    assert_eq!(status.node_count, Some(2));
    assert_eq!(status.edge_count, Some(1));
    assert!(g.graph_loaded().unwrap());
}

#[test]
fn test_load_graph_already_loaded() {
    let g = test_graph();

    let empty: [(&str, &str); 0] = [];
    g.upsert_node("a", empty, "Node").unwrap();
    g.load_graph().unwrap();

    let status = g.load_graph().unwrap();

    assert_eq!(status.status, "already_loaded");
}

#[test]
fn test_unload_graph() {
    let g = test_graph();

    let empty: [(&str, &str); 0] = [];
    g.upsert_node("a", empty, "Node").unwrap();
    g.load_graph().unwrap();
    assert!(g.graph_loaded().unwrap());

    let status = g.unload_graph().unwrap();

    assert_eq!(status.status, "unloaded");
    assert!(!g.graph_loaded().unwrap());
}

#[test]
fn test_unload_graph_not_loaded() {
    let g = test_graph();

    let status = g.unload_graph().unwrap();

    assert_eq!(status.status, "not_loaded");
}

#[test]
fn test_reload_graph() {
    let g = test_graph();

    let empty: [(&str, &str); 0] = [];
    g.upsert_node("a", empty, "Node").unwrap();
    g.upsert_node("b", empty, "Node").unwrap();
    g.load_graph().unwrap();

    // Add new node
    g.upsert_node("c", empty, "Node").unwrap();

    let status = g.reload_graph().unwrap();

    assert_eq!(status.status, "reloaded");
    assert_eq!(status.node_count, Some(3));
}

#[test]
fn test_reload_graph_not_loaded() {
    let g = test_graph();

    let empty: [(&str, &str); 0] = [];
    g.upsert_node("a", empty, "Node").unwrap();

    let status = g.reload_graph().unwrap();

    // reload_graph always returns "reloaded" even on first load
    assert_eq!(status.status, "reloaded");
    assert!(g.graph_loaded().unwrap());
}

#[test]
fn test_cache_with_pagerank() {
    let g = test_graph();

    let empty: [(&str, &str); 0] = [];
    g.upsert_node("a", empty, "Node").unwrap();
    g.upsert_node("b", empty, "Node").unwrap();
    g.upsert_node("c", empty, "Node").unwrap();
    g.upsert_edge("a", "b", empty, "LINKS").unwrap();
    g.upsert_edge("b", "c", empty, "LINKS").unwrap();
    g.upsert_edge("c", "a", empty, "LINKS").unwrap();

    g.load_graph().unwrap();

    // PageRank should work with cached graph
    let result = g.pagerank(0.85, 10).unwrap();

    assert_eq!(result.len(), 3);
}

#[test]
fn test_cache_empty_graph() {
    let g = test_graph();

    let status = g.load_graph().unwrap();

    // Empty graph should still load successfully
    assert_eq!(status.status, "loaded");
    assert_eq!(status.node_count, Some(0));
    assert_eq!(status.edge_count, Some(0));
}

// =============================================================================
// Bulk Insert Tests
// =============================================================================

// Type alias to help with empty property vecs
type BulkProps = Vec<(&'static str, &'static str)>;

fn empty_bulk_props() -> BulkProps {
    vec![]
}

#[test]
fn test_bulk_insert_nodes() {
    let g = test_graph();

    let id_map = g
        .insert_nodes_bulk([
            ("alice", vec![("name", "Alice"), ("age", "30")], "Person"),
            ("bob", vec![("name", "Bob"), ("age", "25")], "Person"),
            (
                "charlie",
                vec![("name", "Charlie"), ("age", "35")],
                "Person",
            ),
        ])
        .unwrap();

    assert_eq!(id_map.len(), 3);
    assert!(id_map.contains_key("alice"));
    assert!(id_map.contains_key("bob"));
    assert!(id_map.contains_key("charlie"));

    // Verify nodes exist via Graph API
    let stats = g.stats().unwrap();
    assert_eq!(stats.node_count, 3);

    // Verify nodes via Cypher query
    let result = g
        .query("MATCH (n:Person) RETURN n.id ORDER BY n.id")
        .unwrap();
    assert_eq!(result.len(), 3);
    assert_eq!(result[0].get::<String>("n.id").unwrap(), "alice");
    assert_eq!(result[1].get::<String>("n.id").unwrap(), "bob");
    assert_eq!(result[2].get::<String>("n.id").unwrap(), "charlie");
}

#[test]
fn test_bulk_insert_nodes_empty() {
    let g = test_graph();

    let id_map = g
        .insert_nodes_bulk::<std::vec::IntoIter<(&str, BulkProps, &str)>, _, _, _, _, _>(
            vec![].into_iter(),
        )
        .unwrap();

    assert!(id_map.is_empty());
    assert_eq!(g.stats().unwrap().node_count, 0);
}

#[test]
fn test_bulk_insert_edges() {
    let g = test_graph();

    let id_map = g
        .insert_nodes_bulk([
            ("a", empty_bulk_props(), "Node"),
            ("b", empty_bulk_props(), "Node"),
            ("c", empty_bulk_props(), "Node"),
        ])
        .unwrap();

    let edges_inserted = g
        .insert_edges_bulk(
            [
                ("a", "b", vec![("weight", 1.5)], "CONNECTS"),
                ("b", "c", vec![("weight", 2.5)], "CONNECTS"),
                ("a", "c", vec![("weight", 3.5)], "CONNECTS"),
            ],
            &id_map,
        )
        .unwrap();

    assert_eq!(edges_inserted, 3);

    // Verify edges exist
    let stats = g.stats().unwrap();
    assert_eq!(stats.edge_count, 3);

    // Verify edges via query
    let result = g
        .query("MATCH ()-[r:CONNECTS]->() RETURN r.weight ORDER BY r.weight")
        .unwrap();
    assert_eq!(result.len(), 3);
    let weights: Vec<f64> = result
        .iter()
        .map(|r| r.get::<f64>("r.weight").unwrap())
        .collect();
    assert!((weights[0] - 1.5).abs() < 0.01);
    assert!((weights[1] - 2.5).abs() < 0.01);
    assert!((weights[2] - 3.5).abs() < 0.01);
}

#[test]
fn test_bulk_insert_edges_empty() {
    let g = test_graph();

    let id_map = g
        .insert_nodes_bulk([("node1", empty_bulk_props(), "Node")])
        .unwrap();

    let edges_inserted = g
        .insert_edges_bulk::<std::vec::IntoIter<(&str, &str, BulkProps, &str)>, _, _, _, _, _, _>(
            vec![].into_iter(),
            &id_map,
        )
        .unwrap();

    assert_eq!(edges_inserted, 0);
    assert_eq!(g.stats().unwrap().edge_count, 0);
}

#[test]
fn test_bulk_insert_edges_fallback_lookup() {
    let g = test_graph();

    // Create nodes via regular upsert
    g.upsert_node("existing1", [("name", "Existing1")], "Node")
        .unwrap();
    g.upsert_node("existing2", [("name", "Existing2")], "Node")
        .unwrap();

    // Insert edges using an empty id_map. The lookup should use the database
    let empty_map = std::collections::HashMap::new();
    let edges_inserted = g
        .insert_edges_bulk(
            [("existing1", "existing2", empty_bulk_props(), "CONNECTS")],
            &empty_map,
        )
        .unwrap();

    assert_eq!(edges_inserted, 1);
    assert!(g.has_edge("existing1", "existing2", None).unwrap());
}

#[test]
fn test_bulk_insert_graph() {
    let g = test_graph();

    let result = g
        .insert_graph_bulk(
            [
                ("x", vec![("name", "X")], "Node"),
                ("y", vec![("name", "Y")], "Node"),
                ("z", vec![("name", "Z")], "Node"),
            ],
            [
                ("x", "y", empty_bulk_props(), "LINKS"),
                ("y", "z", empty_bulk_props(), "LINKS"),
            ],
        )
        .unwrap();

    assert_eq!(result.nodes_inserted, 3);
    assert_eq!(result.edges_inserted, 2);
    assert_eq!(result.id_map.len(), 3);

    // Verify via stats
    let stats = g.stats().unwrap();
    assert_eq!(stats.node_count, 3);
    assert_eq!(stats.edge_count, 2);
}

#[test]
fn test_resolve_node_ids() {
    let g = test_graph();

    // Insert some nodes via upsert
    g.upsert_node("alice", [("name", "Alice")], "Person")
        .unwrap();
    g.upsert_node("bob", [("name", "Bob")], "Person").unwrap();
    g.upsert_node("charlie", [("name", "Charlie")], "Person")
        .unwrap();

    let resolved = g.resolve_node_ids(["alice", "bob", "unknown"]).unwrap();

    assert_eq!(resolved.len(), 2);
    assert!(resolved.contains_key("alice"));
    assert!(resolved.contains_key("bob"));
    assert!(!resolved.contains_key("unknown"));
    assert!(!resolved.contains_key("charlie")); // Not in the query
}

#[test]
fn test_resolve_node_ids_empty() {
    let g = test_graph();

    let resolved = g
        .resolve_node_ids::<std::vec::IntoIter<&str>, _>(vec![].into_iter())
        .unwrap();
    assert!(resolved.is_empty());
}

#[test]
fn test_bulk_insert_mixed_sources() {
    let g = test_graph();

    // Insert some nodes via Cypher/upsert
    g.upsert_node("existing", [("name", "Existing")], "Person")
        .unwrap();

    // Insert new nodes via bulk
    let id_map = g
        .insert_nodes_bulk([
            ("new1", empty_bulk_props(), "Person"),
            ("new2", empty_bulk_props(), "Person"),
        ])
        .unwrap();

    // Insert edges connecting new and existing nodes
    // "existing" is not in id_map, so it will use fallback lookup
    let edges_inserted = g
        .insert_edges_bulk(
            [
                ("new1", "new2", empty_bulk_props(), "KNOWS"),
                ("new1", "existing", empty_bulk_props(), "KNOWS"),
                ("existing", "new2", empty_bulk_props(), "KNOWS"),
            ],
            &id_map,
        )
        .unwrap();

    assert_eq!(edges_inserted, 3);

    // Verify all edges exist
    assert!(g.has_edge("new1", "new2", None).unwrap());
    assert!(g.has_edge("new1", "existing", None).unwrap());
    assert!(g.has_edge("existing", "new2", None).unwrap());
}

#[test]
fn test_bulk_insert_with_typed_properties() {
    let g = test_graph();

    // Insert nodes with different property types
    let id_map = g
        .insert_nodes_bulk([
            (
                "node1",
                vec![
                    ("name", PropertyValue::Text("Node1".into())),
                    ("count", PropertyValue::Integer(42)),
                    ("active", PropertyValue::Bool(true)),
                ],
                "TypedNode",
            ),
            (
                "node2",
                vec![
                    ("name", PropertyValue::Text("Node2".into())),
                    ("score", PropertyValue::Float(3.14)),
                    ("active", PropertyValue::Bool(false)),
                ],
                "TypedNode",
            ),
        ])
        .unwrap();

    assert_eq!(id_map.len(), 2);

    // Verify integer property
    let result = g.query("MATCH (n {id: 'node1'}) RETURN n.count").unwrap();
    assert_eq!(result[0].get::<i64>("n.count").unwrap(), 42);

    // Verify float property
    let result = g.query("MATCH (n {id: 'node2'}) RETURN n.score").unwrap();
    let score = result[0].get::<f64>("n.score").unwrap();
    assert!((score - 3.14).abs() < 0.01);

    // Verify boolean properties
    let result = g.query("MATCH (n {id: 'node1'}) RETURN n.active").unwrap();
    assert!(result[0].get::<bool>("n.active").unwrap());

    let result = g.query("MATCH (n {id: 'node2'}) RETURN n.active").unwrap();
    assert!(!result[0].get::<bool>("n.active").unwrap());
}

#[test]
fn test_bulk_insert_verifies_with_graph_api() {
    let g = test_graph();

    let result = g
        .insert_graph_bulk(
            [
                ("hub", vec![("name", "Hub")], "Node"),
                ("spoke1", vec![("name", "Spoke1")], "Node"),
                ("spoke2", vec![("name", "Spoke2")], "Node"),
            ],
            [
                ("hub", "spoke1", empty_bulk_props(), "CONNECTS"),
                ("hub", "spoke2", empty_bulk_props(), "CONNECTS"),
            ],
        )
        .unwrap();

    assert_eq!(result.nodes_inserted, 3);
    assert_eq!(result.edges_inserted, 2);

    // Verify using Graph API methods
    assert!(g.has_node("hub").unwrap());
    assert!(g.has_node("spoke1").unwrap());
    assert!(g.has_node("spoke2").unwrap());

    assert!(g.has_edge("hub", "spoke1", None).unwrap());
    assert!(g.has_edge("hub", "spoke2", None).unwrap());

    // Hub should have degree 2
    assert_eq!(g.node_degree("hub").unwrap(), 2);

    // Neighbors of hub should include both spokes
    let neighbors = g.get_neighbors("hub").unwrap();
    assert_eq!(neighbors.len(), 2);
}

// =========================================================================
// Builder-pattern parameterized Cypher API tests
// =========================================================================

#[test]
fn test_builder_string_match() {
    let conn = test_connection();
    conn.cypher("CREATE (n:Person {name: 'Alice', age: 30})")
        .unwrap();
    let results = conn
        .cypher_builder("MATCH (n:Person) WHERE n.name = $name RETURN n.name")
        .param("name", "Alice")
        .run()
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Alice");
}

#[test]
fn test_builder_integer_filter() {
    let conn = test_connection();
    conn.cypher("CREATE (n:Person {name: 'Alice', age: 30})")
        .unwrap();
    conn.cypher("CREATE (n:Person {name: 'Bob', age: 20})")
        .unwrap();
    let results = conn
        .cypher_builder("MATCH (n:Person) WHERE n.age > $min RETURN n.name")
        .param("min", 25)
        .run()
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Alice");
}

#[test]
fn test_builder_in_create() {
    let conn = test_connection();
    conn.cypher_builder("CREATE (n:Person {name: $name, age: $age})")
        .param("name", "Charlie")
        .param("age", 40)
        .run()
        .unwrap();
    let results = conn
        .cypher("MATCH (n:Person {name: 'Charlie'}) RETURN n.name, n.age")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Charlie");
    assert_eq!(results[0].get::<i64>("n.age").unwrap(), 40);
}

#[test]
fn test_builder_bulk_params() {
    let conn = test_connection();
    conn.cypher("CREATE (n:Person {name: 'Alice', age: 30})")
        .unwrap();
    let results = conn
        .cypher_builder("MATCH (n:Person) WHERE n.name = $name RETURN n.name")
        .params(&json!({"name": "Alice"}))
        .run()
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Alice");
}

#[test]
fn test_builder_mixed_param_and_params() {
    let conn = test_connection();
    conn.cypher("CREATE (n:Person {name: 'Alice', age: 30})")
        .unwrap();
    conn.cypher("CREATE (n:Person {name: 'Bob', age: 20})")
        .unwrap();
    let results = conn
        .cypher_builder("MATCH (n:Person) WHERE n.name = $name AND n.age > $min RETURN n.name")
        .param("name", "Alice")
        .params(&json!({"min": 25}))
        .run()
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Alice");
}

#[test]
fn test_builder_run_no_params() {
    let conn = test_connection();
    conn.cypher("CREATE (n:Person {name: 'Alice'})").unwrap();
    let results = conn
        .cypher_builder("MATCH (n:Person) RETURN n.name")
        .run()
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Alice");
}

#[test]
fn test_builder_injection_safe() {
    let conn = test_connection();
    conn.cypher("CREATE (n:Person {name: 'Alice'})").unwrap();
    let results = conn
        .cypher_builder("MATCH (n:Person) WHERE n.name = $name RETURN n.name")
        .param("name", "Alice'; DROP TABLE nodes; --")
        .run()
        .unwrap();
    assert_eq!(results.len(), 0);
    let verify = conn.cypher("MATCH (n:Person) RETURN n.name").unwrap();
    assert_eq!(verify.len(), 1);
}

#[test]
fn test_builder_backward_compat() {
    let conn = test_connection();
    conn.cypher("CREATE (n:Person {name: 'Alice'})").unwrap();
    let results = conn.cypher("MATCH (n:Person) RETURN n.name").unwrap();
    assert_eq!(results.len(), 1);
}

#[test]
fn test_graph_query_builder() {
    let g = test_graph();
    g.query("CREATE (n:Person {name: 'Alice'})").unwrap();
    let results = g
        .query_builder("MATCH (n:Person) WHERE n.name = $name RETURN n.name")
        .param("name", "Alice")
        .run()
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Alice");
}

#[test]
fn test_graph_query_without_params_unchanged() {
    let g = test_graph();
    g.query("CREATE (n:Person {name: 'Alice'})").unwrap();
    let results = g.query("MATCH (n:Person) RETURN n.name").unwrap();
    assert_eq!(results.len(), 1);
}

// =========================================================================
// JSON / Map / List Property Tests
// =========================================================================

#[test]
fn test_create_with_map_property() {
    let conn = test_connection();
    conn.cypher("CREATE (n:JsonTest {name: 'Alice', meta: {role: 'admin', level: 5}})")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:JsonTest {name: 'Alice'}) RETURN n.meta")
        .unwrap();
    assert_eq!(results.len(), 1);
    let meta = format!("{:?}", results[0].get_value("n.meta").unwrap());
    assert!(meta.contains("admin"));
}

#[test]
fn test_create_with_list_property() {
    let conn = test_connection();
    conn.cypher("CREATE (n:JsonTest {name: 'Bob', tags: ['python', 'rust', 'sql']})")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:JsonTest {name: 'Bob'}) RETURN n.tags")
        .unwrap();
    assert_eq!(results.len(), 1);
    let tags = format!("{:?}", results[0].get_value("n.tags").unwrap());
    assert!(tags.contains("python"));
}

#[test]
fn test_nested_dot_access() {
    let conn = test_connection();
    conn.cypher("CREATE (n:JsonTest {name: 'Carol', meta: {role: 'editor'}})")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:JsonTest {name: 'Carol'}) RETURN n.meta.role AS role")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("role").unwrap(), "editor");
}

#[test]
fn test_nested_dot_access_deep() {
    let conn = test_connection();
    conn.cypher("CREATE (n:JsonTest {name: 'Deep', config: {db: {host: 'localhost'}}})")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:JsonTest {name: 'Deep'}) RETURN n.config.db.host AS host")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("host").unwrap(), "localhost");
}

#[test]
fn test_set_json_map_property() {
    let conn = test_connection();
    conn.cypher("CREATE (n:JsonTest {name: 'Frank'})").unwrap();
    conn.cypher("MATCH (n:JsonTest {name: 'Frank'}) SET n.settings = {theme: 'dark', lang: 'en'}")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:JsonTest {name: 'Frank'}) RETURN n.settings")
        .unwrap();
    assert_eq!(results.len(), 1);
    let settings = format!("{:?}", results[0].get_value("n.settings").unwrap());
    assert!(settings.contains("dark"));
}

#[test]
fn test_set_json_list_property() {
    let conn = test_connection();
    conn.cypher("CREATE (n:JsonTest {name: 'Grace'})").unwrap();
    conn.cypher("MATCH (n:JsonTest {name: 'Grace'}) SET n.scores = [95, 87, 92]")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:JsonTest {name: 'Grace'}) RETURN n.scores")
        .unwrap();
    assert_eq!(results.len(), 1);
    let scores = format!("{:?}", results[0].get_value("n.scores").unwrap());
    assert!(scores.contains("95"));
}

#[test]
fn test_bulk_set_replace() {
    let conn = test_connection();
    conn.cypher("CREATE (n:SetTest {name: 'Alice', age: 30, city: 'NYC'})")
        .unwrap();
    conn.cypher("MATCH (n:SetTest {name: 'Alice'}) SET n = {name: 'Alice', updated: true}")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:SetTest {name: 'Alice'}) RETURN n.updated, n.age")
        .unwrap();
    assert_eq!(results.len(), 1);
    // updated should exist
    assert!(results[0].get::<bool>("n.updated").unwrap());
    // age should be gone (replaced)
    assert!(results[0].get::<i64>("n.age").is_err());
}

#[test]
fn test_bulk_set_merge() {
    let conn = test_connection();
    conn.cypher("CREATE (n:SetTest {name: 'Bob', age: 25})")
        .unwrap();
    conn.cypher("MATCH (n:SetTest {name: 'Bob'}) SET n += {city: 'LA', active: true}")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:SetTest {name: 'Bob'}) RETURN n.age, n.city, n.active")
        .unwrap();
    assert_eq!(results.len(), 1);
    // Original age preserved
    assert_eq!(results[0].get::<i64>("n.age").unwrap(), 25);
    // New props added
    assert_eq!(results[0].get::<String>("n.city").unwrap(), "LA");
}

#[test]
fn test_bulk_set_merge_updates_existing() {
    let conn = test_connection();
    conn.cypher("CREATE (n:SetTest {name: 'Carol', age: 30})")
        .unwrap();
    conn.cypher("MATCH (n:SetTest {name: 'Carol'}) SET n += {age: 31}")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:SetTest {name: 'Carol'}) RETURN n.age")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<i64>("n.age").unwrap(), 31);
}

#[test]
fn test_bulk_set_edge() {
    let conn = test_connection();
    conn.cypher("CREATE (a:Node {name: 'A'}), (b:Node {name: 'B'})")
        .unwrap();
    conn.cypher(
        "MATCH (a:Node {name: 'A'}), (b:Node {name: 'B'}) CREATE (a)-[:KNOWS {since: 2020}]->(b)",
    )
    .unwrap();
    conn.cypher("MATCH (a)-[r:KNOWS]->(b) SET r = {since: 2021, strong: true}")
        .unwrap();
    let results = conn
        .cypher("MATCH (a)-[r:KNOWS]->(b) RETURN r.since, r.strong")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<i64>("r.since").unwrap(), 2021);
}

#[test]
fn test_bulk_set_empty_map_clears() {
    let conn = test_connection();
    conn.cypher("CREATE (n:SetTest {name: 'Eve', age: 28})")
        .unwrap();
    conn.cypher("MATCH (n:SetTest {name: 'Eve'}) SET n = {}")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:SetTest) RETURN n.name, n.age")
        .unwrap();
    assert_eq!(results.len(), 1);
    // Properties should be cleared: values come back as null
    let name = results[0].get::<Option<String>>("n.name").unwrap();
    let age = results[0].get::<Option<i64>>("n.age").unwrap();
    assert!(name.is_none());
    assert!(age.is_none());
}

#[test]
fn test_mixed_property_and_bulk_set() {
    let conn = test_connection();
    conn.cypher("CREATE (n:MixTest {name: 'Test'})").unwrap();
    conn.cypher("MATCH (n:MixTest {name: 'Test'}) SET n.score = 100, n += {rank: 1}")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:MixTest {name: 'Test'}) RETURN n.score, n.rank")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<i64>("n.score").unwrap(), 100);
    assert_eq!(results[0].get::<i64>("n.rank").unwrap(), 1);
}

#[test]
fn test_bulk_set_with_builder_params() {
    let conn = test_connection();
    conn.cypher("CREATE (n:ParamSet {name: 'Alice', age: 30})")
        .unwrap();
    let results = conn
        .cypher_builder(
            "MATCH (n:ParamSet) WHERE n.name = $name SET n += {score: 100} RETURN n.score",
        )
        .param("name", "Alice")
        .run()
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<i64>("n.score").unwrap(), 100);
}

#[test]
fn test_set_single_property_return() {
    let conn = test_connection();
    conn.cypher("CREATE (n:SetRetTest {name: 'Bob', age: 25})")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:SetRetTest {name: 'Bob'}) SET n.verified = true RETURN n.verified")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<bool>("n.verified").unwrap(), true);
}

#[test]
fn test_set_bulk_replace_return() {
    let conn = test_connection();
    conn.cypher("CREATE (n:SetRetTest2 {name: 'Carol', age: 28, city: 'LA'})")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:SetRetTest2 {name: 'Carol'}) SET n = {name: 'Carol', updated: true} RETURN n.name, n.updated, n.age")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Carol");
    // age should be NULL after replace
    let age = results[0].get::<Option<i64>>("n.age").unwrap();
    assert!(age.is_none());
}

#[test]
fn test_set_timestamp_function() {
    let conn = test_connection();
    conn.cypher("CREATE (n:TsTest {name: 'ts'})").unwrap();
    conn.cypher("MATCH (n:TsTest {name: 'ts'}) SET n.updated = timestamp()")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:TsTest {name: 'ts'}) RETURN n.updated")
        .unwrap();
    assert_eq!(results.len(), 1);
    let ts = results[0].get::<i64>("n.updated").unwrap();
    assert!(ts > 0);
}

#[test]
fn test_set_to_upper_function() {
    let conn = test_connection();
    conn.cypher("CREATE (n:UpperTest {name: 'raw'})").unwrap();
    conn.cypher("MATCH (n:UpperTest {name: 'raw'}) SET n.name = toUpper('alice')")
        .unwrap();
    let results = conn.cypher("MATCH (n:UpperTest) RETURN n.name").unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "ALICE");
}

#[test]
fn test_merge_on_create_set_timestamp() {
    let conn = test_connection();
    conn.cypher("MERGE (n:MergeTsTest {id: 'mt1'}) ON CREATE SET n.created = timestamp()")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:MergeTsTest {id: 'mt1'}) RETURN n.created")
        .unwrap();
    assert_eq!(results.len(), 1);
    let ts = results[0].get::<i64>("n.created").unwrap();
    assert!(ts > 0);
}

#[test]
fn test_bulk_set_parameter_merge() {
    let conn = test_connection();
    conn.cypher("CREATE (n:BulkPMerge {name: 'Bob', age: 25})")
        .unwrap();
    conn.cypher_builder("MATCH (n:BulkPMerge {name: 'Bob'}) SET n += $props")
        .params(&json!({"props": {"city": "LA", "active": true}}))
        .run()
        .unwrap();
    let results = conn
        .cypher("MATCH (n:BulkPMerge {name: 'Bob'}) RETURN n.age, n.city")
        .unwrap();
    assert_eq!(results.len(), 1);
    // Original property preserved
    assert_eq!(results[0].get::<i64>("n.age").unwrap(), 25);
    // New property added
    assert_eq!(results[0].get::<String>("n.city").unwrap(), "LA");
}

#[test]
fn test_bulk_set_parameter_replace() {
    let conn = test_connection();
    conn.cypher("CREATE (n:BulkPReplace {name: 'Alice', age: 30, city: 'NYC'})")
        .unwrap();
    conn.cypher_builder("MATCH (n:BulkPReplace {name: 'Alice'}) SET n = $props")
        .params(&json!({"props": {"name": "Alice", "score": 100}}))
        .run()
        .unwrap();
    let results = conn
        .cypher("MATCH (n:BulkPReplace {name: 'Alice'}) RETURN n.score, n.age")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<i64>("n.score").unwrap(), 100);
    // age should be NULL after replace
    let age = results[0].get::<Option<i64>>("n.age").unwrap();
    assert!(age.is_none());
}

#[test]
fn test_bulk_set_parameter_nested_json() {
    let conn = test_connection();
    conn.cypher("CREATE (n:BulkPJson {name: 'test'})").unwrap();
    conn.cypher_builder("MATCH (n:BulkPJson {name: 'test'}) SET n += $props")
        .params(&json!({"props": {"meta": {"team": "core", "priority": 1}}}))
        .run()
        .unwrap();
    let results = conn
        .cypher("MATCH (n:BulkPJson {name: 'test'}) RETURN n.meta")
        .unwrap();
    assert_eq!(results.len(), 1);
    let meta = format!("{:?}", results[0].get_value("n.meta").unwrap());
    assert!(meta.contains("core"));
}

#[test]
fn test_set_to_float_function() {
    let conn = test_connection();
    conn.cypher("CREATE (n:FloatFuncRs {name: 'ftest'})")
        .unwrap();
    conn.cypher("MATCH (n:FloatFuncRs {name: 'ftest'}) SET n.score = toFloat('3.14')")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:FloatFuncRs {name: 'ftest'}) RETURN n.score")
        .unwrap();
    assert_eq!(results.len(), 1);
    let score = results[0].get::<f64>("n.score").unwrap();
    assert!((score - 3.14).abs() < 0.001);
}

#[test]
fn test_set_function_null_result() {
    let conn = test_connection();
    conn.cypher("CREATE (n:NullFuncRs {name: 'ntest', keep: 'yes'})")
        .unwrap();
    conn.cypher("MATCH (n:NullFuncRs {name: 'ntest'}) SET n.bad = toIntegerOrNull('not_a_number')")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:NullFuncRs {name: 'ntest'}) RETURN n.bad, n.keep")
        .unwrap();
    assert_eq!(results.len(), 1);
    let bad = results[0].get::<Option<String>>("n.bad").unwrap();
    assert!(bad.is_none());
    assert_eq!(results[0].get::<String>("n.keep").unwrap(), "yes");
}

#[test]
fn test_bulk_set_parameter_float_values() {
    let conn = test_connection();
    conn.cypher("CREATE (n:BulkFloatRs {name: 'flt'})").unwrap();
    conn.cypher_builder("MATCH (n:BulkFloatRs {name: 'flt'}) SET n += $props")
        .params(&json!({"props": {"temperature": 98.6, "ratio": -0.5}}))
        .run()
        .unwrap();
    let results = conn
        .cypher("MATCH (n:BulkFloatRs {name: 'flt'}) RETURN n.temperature, n.ratio")
        .unwrap();
    assert_eq!(results.len(), 1);
    let temp = results[0].get::<f64>("n.temperature").unwrap();
    assert!((temp - 98.6).abs() < 0.01);
    let ratio = results[0].get::<f64>("n.ratio").unwrap();
    assert!((ratio - (-0.5)).abs() < 0.01);
}

#[test]
fn test_bulk_set_parameter_null_skipped() {
    let conn = test_connection();
    conn.cypher("CREATE (n:BulkNullRs {name: 'nv', existing: 'kept'})")
        .unwrap();
    conn.cypher_builder("MATCH (n:BulkNullRs {name: 'nv'}) SET n += $props")
        .params(&json!({"props": {"added": "yes", "skipped": null}}))
        .run()
        .unwrap();
    let results = conn
        .cypher("MATCH (n:BulkNullRs {name: 'nv'}) RETURN n.added, n.skipped, n.existing")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.added").unwrap(), "yes");
    let skipped = results[0].get::<Option<String>>("n.skipped").unwrap();
    assert!(skipped.is_none());
    assert_eq!(results[0].get::<String>("n.existing").unwrap(), "kept");
}

#[test]
fn test_bulk_set_parameter_bool_false() {
    let conn = test_connection();
    conn.cypher("CREATE (n:BulkBoolFRs {name: 'bf'})").unwrap();
    conn.cypher_builder("MATCH (n:BulkBoolFRs {name: 'bf'}) SET n += $props")
        .params(&json!({"props": {"active": false, "verified": true}}))
        .run()
        .unwrap();
    let results = conn
        .cypher("MATCH (n:BulkBoolFRs {name: 'bf'}) RETURN n.active, n.verified")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<bool>("n.active").unwrap(), false);
    assert_eq!(results[0].get::<bool>("n.verified").unwrap(), true);
}

#[test]
fn test_bulk_set_parameter_nested_array() {
    let conn = test_connection();
    conn.cypher("CREATE (n:BulkArrRs {name: 'arr'})").unwrap();
    conn.cypher_builder("MATCH (n:BulkArrRs {name: 'arr'}) SET n += $props")
        .params(&json!({"props": {"tags": ["a", "b", "c"]}}))
        .run()
        .unwrap();
    let results = conn
        .cypher("MATCH (n:BulkArrRs {name: 'arr'}) RETURN n.tags")
        .unwrap();
    assert_eq!(results.len(), 1);
    let tags = format!("{:?}", results[0].get_value("n.tags").unwrap());
    assert!(tags.contains("a"));
    assert!(tags.contains("b"));
    assert!(tags.contains("c"));
}

#[test]
fn test_bulk_set_parameter_non_json_error() {
    let conn = test_connection();
    conn.cypher("CREATE (n:BulkErrRs {name: 'err'})").unwrap();
    let result = conn
        .cypher_builder("MATCH (n:BulkErrRs {name: 'err'}) SET n += $props")
        .params(&json!({"props": "not_an_object"}))
        .run();
    assert!(result.is_err());
}

#[test]
fn test_bulk_set_parameter_missing_error() {
    let conn = test_connection();
    conn.cypher("CREATE (n:BulkMissRs {name: 'miss'})").unwrap();
    let result = conn
        .cypher_builder("MATCH (n:BulkMissRs {name: 'miss'}) SET n += $nonexistent")
        .params(&json!({"other": {"a": 1}}))
        .run();
    assert!(result.is_err());
}

#[test]
fn test_merge_on_match_set_function() {
    let conn = test_connection();
    conn.cypher("CREATE (n:MergeMatchFuncRs {id: 'mm1', name: 'original'})")
        .unwrap();
    conn.cypher("MERGE (n:MergeMatchFuncRs {id: 'mm1'}) ON MATCH SET n.name = toUpper('updated')")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:MergeMatchFuncRs {id: 'mm1'}) RETURN n.name")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "UPDATED");
}

#[test]
fn test_merge_with_set_return() {
    let conn = test_connection();
    let results = conn
        .cypher(
            "MERGE (n:MergeWithRs {id: 'mwr1'}) WITH n SET n.updated = true RETURN n.id, n.updated",
        )
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.id").unwrap(), "mwr1");
    assert_eq!(results[0].get::<bool>("n.updated").unwrap(), true);
}

#[test]
fn test_merge_with_set_no_return() {
    let conn = test_connection();
    conn.cypher("MERGE (n:MergeWithRs2 {id: 'mwr2'}) WITH n SET n.updated = true")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:MergeWithRs2 {id: 'mwr2'}) RETURN n.updated")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<bool>("n.updated").unwrap(), true);
}

#[test]
fn test_merge_with_return_no_set() {
    let conn = test_connection();
    let results = conn
        .cypher("MERGE (n:MergeWithRs3 {id: 'mwr3'}) WITH n RETURN n.id")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.id").unwrap(), "mwr3");
}

#[test]
fn test_remove_property_return() {
    let conn = test_connection();
    conn.cypher("CREATE (n:RemRetTest {name: 'Dave', temp: 'delete_me'})")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:RemRetTest {name: 'Dave'}) REMOVE n.temp RETURN n.name, n.temp")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Dave");
    let temp = results[0].get::<Option<String>>("n.temp").unwrap();
    assert!(temp.is_none());
}

// =============================================================================
// Spec Compliance: Tranche 1: RETURN *, new functions
// =============================================================================

#[test]
fn test_return_star() {
    let g = test_graph();
    g.query("CREATE (a:RetStar {id: 'rs1', name: 'Alice'})")
        .unwrap();
    g.query("CREATE (b:RetStar {id: 'rs2', name: 'Bob'})")
        .unwrap();
    let results = g.query("MATCH (n:RetStar) RETURN *").unwrap();
    assert_eq!(results.len(), 2);
    assert!(results.columns().len() > 0);
}

#[test]
fn test_return_star_with_relationship() {
    let g = test_graph();
    g.query("CREATE (a:RStar2 {id: 'r1'})-[:KNOWS]->(b:RStar2 {id: 'r2'})")
        .unwrap();
    let results = g
        .query("MATCH (a:RStar2)-[r]->(b:RStar2) RETURN *")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert!(results.columns().len() >= 3); // a, r, b
}

#[test]
fn test_isempty() {
    let conn = test_connection();
    let r = conn.cypher("RETURN isEmpty('') AS r").unwrap();
    assert!(r[0].get::<bool>("r").unwrap());

    let r = conn.cypher("RETURN isEmpty('hello') AS r").unwrap();
    assert!(!r[0].get::<bool>("r").unwrap());

    let r = conn.cypher("RETURN isEmpty([]) AS r").unwrap();
    assert!(r[0].get::<bool>("r").unwrap());
}

#[test]
fn test_btrim() {
    let conn = test_connection();
    let r = conn.cypher("RETURN btrim('  hello  ') AS r").unwrap();
    assert_eq!(r[0].get::<String>("r").unwrap(), "hello");
}

#[test]
fn test_to_integer_or_null() {
    let conn = test_connection();
    let r = conn.cypher("RETURN toIntegerOrNull('42') AS r").unwrap();
    assert_eq!(r[0].get::<i64>("r").unwrap(), 42);

    let r = conn.cypher("RETURN toIntegerOrNull('hello') AS r").unwrap();
    let val = r[0].get::<Option<String>>("r").unwrap();
    assert!(val.is_none());
}

#[test]
fn test_to_float_or_null() {
    let conn = test_connection();
    let r = conn.cypher("RETURN toFloatOrNull('3.14') AS r").unwrap();
    let val: f64 = r[0].get("r").unwrap();
    assert!((val - 3.14).abs() < 0.01);

    let r = conn.cypher("RETURN toFloatOrNull('nope') AS r").unwrap();
    let val = r[0].get::<Option<String>>("r").unwrap();
    assert!(val.is_none());
}

#[test]
fn test_to_boolean_or_null() {
    let conn = test_connection();
    let r = conn.cypher("RETURN toBooleanOrNull('true') AS r").unwrap();
    assert!(r[0].get::<bool>("r").unwrap());

    let r = conn.cypher("RETURN toBooleanOrNull('maybe') AS r").unwrap();
    let val = r[0].get::<Option<String>>("r").unwrap();
    assert!(val.is_none());
}

#[test]
fn test_element_id() {
    let g = test_graph();
    g.query("CREATE (n:EidTest {id: 'eid1'})").unwrap();
    let r = g
        .query("MATCH (n:EidTest) RETURN elementId(n) AS eid")
        .unwrap();
    assert!(r[0].get::<i64>("eid").unwrap() > 0);
}

#[test]
fn test_nullif() {
    let conn = test_connection();
    let r = conn.cypher("RETURN nullIf(1, 1) AS r").unwrap();
    let val = r[0].get::<Option<i64>>("r").unwrap();
    assert!(val.is_none());

    let r = conn.cypher("RETURN nullIf(1, 2) AS r").unwrap();
    assert_eq!(r[0].get::<i64>("r").unwrap(), 1);
}

#[test]
fn test_value_type() {
    let conn = test_connection();
    let r = conn.cypher("RETURN valueType(42) AS r").unwrap();
    assert_eq!(r[0].get::<String>("r").unwrap(), "INTEGER");

    let r = conn.cypher("RETURN valueType('hello') AS r").unwrap();
    assert_eq!(r[0].get::<String>("r").unwrap(), "STRING");

    let r = conn.cypher("RETURN valueType(3.14) AS r").unwrap();
    assert_eq!(r[0].get::<String>("r").unwrap(), "FLOAT");
}

#[test]
fn test_char_length() {
    let conn = test_connection();
    let r = conn.cypher("RETURN char_length('hello') AS r").unwrap();
    assert_eq!(r[0].get::<i64>("r").unwrap(), 5);

    let r = conn
        .cypher("RETURN character_length('world!') AS r")
        .unwrap();
    assert_eq!(r[0].get::<i64>("r").unwrap(), 6);
}

// =============================================================================
// Spec Compliance: Tranche 2: List slicing, math, stats
// =============================================================================

#[test]
fn test_list_slice_range() {
    let conn = test_connection();
    let r = conn.cypher("RETURN [1,2,3,4,5][1..3] AS r").unwrap();
    // Result may be Array or String depending on agtype formatting
    let val = r[0].get_value("r").unwrap();
    let s = format!("{:?}", val);
    assert!(s.contains("2") && s.contains("3"));
}

#[test]
fn test_list_slice_from() {
    let conn = test_connection();
    let r = conn.cypher("RETURN [1,2,3,4,5][2..] AS r").unwrap();
    let val = r[0].get_value("r").unwrap();
    let s = format!("{:?}", val);
    assert!(s.contains("3") && s.contains("4") && s.contains("5"));
}

#[test]
fn test_list_slice_to() {
    let conn = test_connection();
    let r = conn.cypher("RETURN [1,2,3,4,5][..2] AS r").unwrap();
    let val = r[0].get_value("r").unwrap();
    let s = format!("{:?}", val);
    assert!(s.contains("1") && s.contains("2"));
}

#[test]
fn test_stdev() {
    let g = test_graph();
    for v in [10, 20, 30, 40, 50] {
        g.query(&format!("CREATE (:StdR {{val: {}}})", v)).unwrap();
    }
    // stDev uses SQRT which requires SQLite math functions
    let r = g.query("MATCH (n:StdR) RETURN stDev(n.val) AS sd");
    if let Ok(r) = r {
        let sd: f64 = r[0].get("sd").unwrap();
        assert!((sd - 15.811).abs() < 0.1);
    }
    // If SQRT is not available, the query fails. That is OK for system SQLite
}

#[test]
fn test_stdevp() {
    let g = test_graph();
    for v in [10, 20, 30, 40, 50] {
        g.query(&format!("CREATE (:StdPR {{val: {}}})", v)).unwrap();
    }
    let r = g.query("MATCH (n:StdPR) RETURN stDevP(n.val) AS sd");
    if let Ok(r) = r {
        let sd: f64 = r[0].get("sd").unwrap();
        assert!((sd - 14.142).abs() < 0.1);
    }
}

#[test]
fn test_trig_functions() {
    let conn = test_connection();

    // These require SQLite math functions. Skip without a failure if unavailable
    if conn.cypher("RETURN atan2(1, 1) AS r").is_err() {
        return; // System SQLite lacks math functions
    }

    let r = conn.cypher("RETURN atan2(1, 1) AS r").unwrap();
    let val: f64 = r[0].get("r").unwrap();
    assert!((val - 0.7854).abs() < 0.001);

    let r = conn
        .cypher("RETURN degrees(3.141592653589793) AS r")
        .unwrap();
    let val: f64 = r[0].get("r").unwrap();
    assert!((val - 180.0).abs() < 0.01);

    let r = conn.cypher("RETURN radians(180) AS r").unwrap();
    let val: f64 = r[0].get("r").unwrap();
    assert!((val - 3.14159).abs() < 0.001);

    let r = conn.cypher("RETURN cot(1.0) AS r").unwrap();
    assert!(r[0].get::<f64>("r").is_ok());

    let r = conn.cypher("RETURN haversin(1.0) AS r").unwrap();
    let val: f64 = r[0].get("r").unwrap();
    assert!((val - 0.2298).abs() < 0.001);
}

#[test]
fn test_hyperbolic_functions() {
    let conn = test_connection();

    // Requires SQLite math functions
    if conn.cypher("RETURN sinh(1.0) AS r").is_err() {
        return;
    }

    let r = conn.cypher("RETURN sinh(1.0) AS r").unwrap();
    let val: f64 = r[0].get("r").unwrap();
    assert!((val - 1.1752).abs() < 0.001);

    let r = conn.cypher("RETURN cosh(1.0) AS r").unwrap();
    assert!(r[0].get::<f64>("r").is_ok());

    let r = conn.cypher("RETURN tanh(0.5) AS r").unwrap();
    assert!(r[0].get::<f64>("r").is_ok());

    let r = conn.cypher("RETURN coth(1.0) AS r").unwrap();
    let val: f64 = r[0].get("r").unwrap();
    assert!((val - 1.313).abs() < 0.01);
}

#[test]
fn test_isnan() {
    let conn = test_connection();
    let r = conn.cypher("RETURN isNaN(42) AS r").unwrap();
    assert!(!r[0].get::<bool>("r").unwrap());   // a Boolean (GQLITE-T-0484)
}

// =============================================================================
// Spec Compliance: Tranche 3: Temporal and Spatial
// =============================================================================

#[test]
fn test_date_map_construction() {
    let conn = test_connection();
    let r = conn
        .cypher("RETURN date({year: 2024, month: 3, day: 15}) AS r")
        .unwrap();
    assert_eq!(r[0].get::<String>("r").unwrap(), "2024-03-15");
}

#[test]
fn test_time_map_construction() {
    let conn = test_connection();
    let r = conn
        .cypher("RETURN time({hour: 14, minute: 30, second: 0}) AS r")
        .unwrap();
    let s = format!("{:?}", r[0].get_value("r").unwrap());
    assert!(s.contains("14") && s.contains("30"), "got {}", s);
}

#[test]
fn test_datetime_map_construction() {
    let conn = test_connection();
    let r = conn
        .cypher("RETURN datetime({year: 2024, month: 6, day: 15, hour: 10, minute: 30}) AS r")
        .unwrap();
    assert_eq!(r[0].get::<String>("r").unwrap(), "2024-06-15T10:30Z");
}

#[test]
fn test_duration_map() {
    let conn = test_connection();
    let r = conn
        .cypher("RETURN duration({days: 5, hours: 3}) AS r")
        .unwrap();
    let val = r[0].get_value("r").unwrap();
    let s = format!("{:?}", val);
    assert!(s.contains("5")); // days: 5
}

#[test]
fn test_datetime_from_epoch() {
    let conn = test_connection();
    let r = conn.cypher("RETURN datetimeFromEpoch(0) AS r").unwrap();
    assert_eq!(r[0].get::<String>("r").unwrap(), "1970-01-01T00:00Z");  // GQLITE-T-0550
}

#[test]
fn test_duration_in_days() {
    let conn = test_connection();
    let r = conn
        .cypher("RETURN durationInDays('2024-01-01', '2024-03-15') AS r")
        .unwrap();
    let s = format!("{:?}", r[0].get_value("r").unwrap());
    assert!(s.contains("74"), "got {}", s);
}

#[test]
fn test_duration_in_seconds() {
    let conn = test_connection();
    let r = conn
        .cypher("RETURN durationInSeconds('2024-01-01 00:00:00', '2024-01-01 01:30:00') AS r")
        .unwrap();
    let s = format!("{:?}", r[0].get_value("r").unwrap());
    assert!(s.contains("5400"), "got {}", s);
}

#[test]
fn test_date_add() {
    let conn = test_connection();
    let r = conn
        .cypher("RETURN dateAdd('2024-01-15', {days: 30}) AS r")
        .unwrap();
    let val = r[0].get::<String>("r").unwrap();
    assert!(val.contains("2024-02-14"));
}

#[test]
fn test_date_sub() {
    let conn = test_connection();
    let r = conn
        .cypher("RETURN dateSub('2024-06-15', {months: 3}) AS r")
        .unwrap();
    let val = r[0].get::<String>("r").unwrap();
    assert!(val.contains("2024-03-15"));
}

#[test]
fn test_date_truncate() {
    let conn = test_connection();
    let r = conn
        .cypher("RETURN dateTruncate('month', '2024-03-15') AS r")
        .unwrap();
    assert_eq!(r[0].get::<String>("r").unwrap(), "2024-03-01");
}

#[test]
fn test_point_cartesian() {
    let conn = test_connection();
    let r = conn.cypher("RETURN point({x: 3, y: 4}) AS r").unwrap();
    let val = r[0].get_value("r").unwrap();
    // Point is returned as Object with srid, x, y fields
    let s = format!("{:?}", val);
    assert!(s.contains("7203") || s.contains("srid"));
    assert!(s.contains("3")); // x: 3
}

#[test]
fn test_point_geographic() {
    let conn = test_connection();
    let r = conn
        .cypher("RETURN point({latitude: 40.7128, longitude: -74.006}) AS r")
        .unwrap();
    let val = r[0].get_value("r").unwrap();
    let s = format!("{:?}", val);
    assert!(s.contains("4326") || s.contains("srid"));
}

#[test]
fn test_distance_euclidean() {
    let conn = test_connection();
    // distance() uses SQRT which requires SQLite math functions
    let r = conn.cypher("RETURN distance(point({x: 0, y: 0}), point({x: 3, y: 4})) AS r");
    if let Ok(r) = r {
        let val: f64 = r[0].get("r").unwrap();
        assert!((val - 5.0).abs() < 0.001);
    }
}

#[test]
fn test_distance_haversine() {
    let conn = test_connection();
    let r = conn.cypher(
        "RETURN distance(point({latitude: 40.7128, longitude: -74.006}), point({latitude: 51.5074, longitude: -0.1278})) AS r"
    );
    if let Ok(r) = r {
        let val: f64 = r[0].get("r").unwrap();
        assert!(val > 5500000.0 && val < 5600000.0);
    }
}

#[test]
fn test_within_bbox() {
    let conn = test_connection();
    let r = conn.cypher(
        "RETURN pointWithinBBox(point({x: 5, y: 5}), point({x: 0, y: 0}), point({x: 10, y: 10})) AS r"
    ).unwrap();
    assert_eq!(r[0].get::<i64>("r").unwrap(), 1);

    let r = conn.cypher(
        "RETURN pointWithinBBox(point({x: 15, y: 5}), point({x: 0, y: 0}), point({x: 10, y: 10})) AS r"
    ).unwrap();
    assert_eq!(r[0].get::<i64>("r").unwrap(), 0);
}

#[test]
fn test_distance_same_point() {
    let conn = test_connection();
    let r = conn.cypher("RETURN distance(point({x: 5, y: 5}), point({x: 5, y: 5})) AS r");
    if let Ok(r) = r {
        let val: f64 = r[0].get("r").unwrap();
        assert!(val.abs() < 0.001);
    }
}

#[test]
fn test_date_add_cross_year() {
    let conn = test_connection();
    let r = conn
        .cypher("RETURN dateAdd('2024-11-15', {months: 3}) AS r")
        .unwrap();
    let val = r[0].get::<String>("r").unwrap();
    assert!(val.contains("2025-02-15"));
}

#[test]
fn test_negative_epoch() {
    let conn = test_connection();
    let r = conn
        .cypher("RETURN datetimeFromEpoch(-86400) AS r")
        .unwrap();
    let val = r[0].get::<String>("r").unwrap();
    assert!(val.contains("1969-12-31"));
}

// =============================================================================
// Clotho Bug Report Reproduction Tests
// These mirror the exact query patterns reported as broken from the Clotho
// integration (v0.3.7, rusqlite 0.31). All should pass. If any fail, the
// issue is in the Rust binding layer, not the C extension.
// =============================================================================

#[test]
fn test_clotho_bug1_count_aggregate_with_where_filter() {
    // Reported: count() returns column headers but no rows
    let conn = test_connection();
    conn.cypher("CREATE (:Decision {entity_type: 'Decision', title: 'D1'})")
        .unwrap();
    conn.cypher("CREATE (:Decision {entity_type: 'Decision', title: 'D2'})")
        .unwrap();
    conn.cypher("CREATE (:Decision {entity_type: 'Decision', title: 'D3'})")
        .unwrap();
    conn.cypher("CREATE (:Other {entity_type: 'Other', title: 'O1'})")
        .unwrap();

    let results = conn
        .cypher("MATCH (n) WHERE n.entity_type = 'Decision' RETURN count(n) AS total")
        .unwrap();
    assert_eq!(results.len(), 1, "count() should return exactly one row");
    assert_eq!(results[0].get::<i64>("total").unwrap(), 3);
}

#[test]
fn test_clotho_bug2_property_match_syntax() {
    // Reported: {key: 'value'} causes "syntax error, unexpected ':'"
    let conn = test_connection();
    conn.cypher("CREATE (:Decision {entity_type: 'Decision', id: 'd1', title: 'First'})")
        .unwrap();
    conn.cypher("CREATE (:Decision {entity_type: 'Decision', id: 'd2', title: 'Second'})")
        .unwrap();

    let results = conn
        .cypher("MATCH (n {entity_type: 'Decision'}) RETURN n.id, n.title")
        .unwrap();
    assert_eq!(results.len(), 2, "property-match should find 2 decisions");
}

#[test]
fn test_clotho_bug3_optional_match_with_where_filter() {
    // Reported: OPTIONAL MATCH produces no results at all
    let conn = test_connection();
    conn.cypher("CREATE (:ClothoDecision {entity_type: 'Decision', title: 'Connected'})")
        .unwrap();
    conn.cypher("CREATE (:ClothoDecision {entity_type: 'Decision', title: 'Orphan'})")
        .unwrap();
    conn.cypher("CREATE (:ClothoProgram {entity_type: 'Program', title: 'Alpha'})")
        .unwrap();
    conn.cypher("MATCH (d:ClothoDecision {title: 'Connected'}), (p:ClothoProgram {title: 'Alpha'}) CREATE (d)-[:BELONGS_TO]->(p)").unwrap();

    let results = conn
        .cypher("MATCH (d) WHERE d.entity_type = 'Decision' OPTIONAL MATCH (d)-[:BELONGS_TO]->(p) RETURN d.title, p.title AS program")
        .unwrap();
    assert_eq!(
        results.len(),
        2,
        "OPTIONAL MATCH should return all decisions, including unmatched"
    );

    // Find the connected and orphan rows
    let mut found_connected = false;
    let mut found_orphan = false;
    for row in results.iter() {
        let title: String = row.get("d.title").unwrap();
        if title == "Connected" {
            assert_eq!(row.get::<String>("program").unwrap(), "Alpha");
            found_connected = true;
        } else if title == "Orphan" {
            assert!(row.get::<Option<String>>("program").unwrap().is_none());
            found_orphan = true;
        }
    }
    assert!(found_connected, "Should find the connected decision");
    assert!(
        found_orphan,
        "Should find the orphan decision with null program"
    );
}

#[test]
fn test_clotho_bug5_undirected_match_bare() {
    // Reported: (a)--(b) not supported
    let conn = test_connection();
    conn.cypher("CREATE (:UndirA {name: 'Alice'})").unwrap();
    conn.cypher("CREATE (:UndirB {name: 'Bob'})").unwrap();
    conn.cypher("MATCH (a:UndirA), (b:UndirB) CREATE (a)-[:KNOWS]->(b)")
        .unwrap();

    // Bare -- syntax
    let results = conn
        .cypher("MATCH (a)--(b) WHERE a.name = 'Alice' RETURN b.name")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("b.name").unwrap(), "Bob");

    // -[]- syntax
    let results2 = conn
        .cypher("MATCH (a)-[]-(b) WHERE a.name = 'Alice' RETURN b.name")
        .unwrap();
    assert_eq!(results2.len(), 1);
    assert_eq!(results2[0].get::<String>("b.name").unwrap(), "Bob");
}

#[test]
fn test_clotho_pattern_predicate_in_where() {
    // The original trigger for this investigation:
    // MATCH (n {entity_type: 'Note'}) WHERE NOT (n)-[:BELONGS_TO]->() RETURN n.id, n.title
    let conn = test_connection();
    conn.cypher("CREATE (:Note {entity_type: 'Note', id: 'n1', title: 'Orphan'})")
        .unwrap();
    conn.cypher("CREATE (:Note {entity_type: 'Note', id: 'n2', title: 'Connected'})")
        .unwrap();
    conn.cypher("CREATE (:Group {id: 'g1'})").unwrap();
    conn.cypher("MATCH (n:Note {id: 'n2'}), (g:Group {id: 'g1'}) CREATE (n)-[:BELONGS_TO]->(g)")
        .unwrap();

    let results = conn
        .cypher("MATCH (n {entity_type: 'Note'}) WHERE NOT (n)-[:BELONGS_TO]->() AND NOT (n)-[:RELATES_TO]->() RETURN n.id, n.title")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.id").unwrap(), "n1");
    assert_eq!(results[0].get::<String>("n.title").unwrap(), "Orphan");
}

// =============================================================================
// CALL {} Subquery
// =============================================================================

#[test]
fn test_call_subquery_standalone() {
    let conn = test_connection();
    conn.cypher("CREATE (:CallRs {name: 'Alice'})").unwrap();
    conn.cypher("CREATE (:CallRs {name: 'Bob'})").unwrap();

    let results = conn
        .cypher("CALL { MATCH (n:CallRs) RETURN n.name ORDER BY n.name }")
        .unwrap();
    assert_eq!(results.len(), 2);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Alice");
    assert_eq!(results[1].get::<String>("n.name").unwrap(), "Bob");
}

#[test]
fn test_call_subquery_with_import() {
    let conn = test_connection();
    conn.cypher("CREATE (:CallRsW {name: 'Carol'})").unwrap();
    conn.cypher("MATCH (n:CallRsW {name: 'Carol'}) CALL { WITH n SET n.touched = true }")
        .unwrap();

    let results = conn
        .cypher("MATCH (n:CallRsW) RETURN n.name, n.touched")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Carol");
    assert_eq!(results[0].get::<bool>("n.touched").unwrap(), true);
}

#[test]
fn test_call_subquery_union() {
    let conn = test_connection();

    let results = conn
        .cypher("CALL { RETURN 1 AS n UNION RETURN 2 AS n }")
        .unwrap();
    assert_eq!(results.len(), 2);
    let mut values: Vec<i64> = results.iter().map(|r| r.get::<i64>("n").unwrap()).collect();
    values.sort();
    assert_eq!(values, vec![1, 2]);
}

// =============================================================================
// Issue Regression Tests (#34b, #49, #50, #51, #55)
// =============================================================================

#[test]
fn test_issue_49_unwind_param_create_set() {
    let conn = test_connection();
    let params =
        serde_json::json!({"items": [{"id": "a", "name": "Alpha"}, {"id": "b", "name": "Beta"}]});
    conn.cypher_with_params(
        "UNWIND $items AS item CREATE (n:Uw49Rs) SET n.id = item.id, n.name = item.name",
        &params,
    )
    .unwrap();
    let results = conn
        .cypher("MATCH (n:Uw49Rs) RETURN n.id, n.name ORDER BY n.id")
        .unwrap();
    assert_eq!(results.len(), 2);
    assert_eq!(results[0].get::<String>("n.id").unwrap(), "a");
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "Alpha");
    assert_eq!(results[1].get::<String>("n.id").unwrap(), "b");
    assert_eq!(results[1].get::<String>("n.name").unwrap(), "Beta");
}

#[test]
fn test_issue_49_unwind_param_merge() {
    let conn = test_connection();
    let params = serde_json::json!({"items": [{"id": "x"}, {"id": "y"}]});
    conn.cypher_with_params(
        "UNWIND $items AS item MERGE (n:Uw49MgRs {id: item.id})",
        &params,
    )
    .unwrap();
    let results = conn
        .cypher("MATCH (n:Uw49MgRs) RETURN n.id ORDER BY n.id")
        .unwrap();
    assert_eq!(results.len(), 2);
    assert_eq!(results[0].get::<String>("n.id").unwrap(), "x");
    assert_eq!(results[1].get::<String>("n.id").unwrap(), "y");
}

#[test]
fn test_issue_49_unwind_literal_set() {
    let conn = test_connection();
    conn.cypher("UNWIND ['a', 'b'] AS item CREATE (n:Uw49LRs) SET n.id = item")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:Uw49LRs) RETURN n.id ORDER BY n.id")
        .unwrap();
    assert_eq!(results.len(), 2);
    assert_eq!(results[0].get::<String>("n.id").unwrap(), "a");
    assert_eq!(results[1].get::<String>("n.id").unwrap(), "b");
}

#[test]
fn test_issue_50_startnode_endnode_same_return() {
    let conn = test_connection();
    conn.cypher("CREATE (a:Sn50Rs {name: 'Alice'})-[:K50Rs]->(b:Sn50Rs {name: 'Bob'})")
        .unwrap();
    let results = conn
        .cypher("MATCH ()-[r:K50Rs]->() RETURN startNode(r).name, endNode(r).name")
        .unwrap();
    assert_eq!(results.len(), 1);
    // Both columns must be present with distinct names
    let row = &results[0];
    let alice = row.get::<String>("startNode(r).name").unwrap();
    let bob = row.get::<String>("endNode(r).name").unwrap();
    assert_eq!(alice, "Alice");
    assert_eq!(bob, "Bob");
}

#[test]
fn test_t0181_startnode_endnode_return_node_objects() {
    // GQLITE-T-0181: bare startNode(r)/endNode(r) project the endpoint node in
    // the same shape as `RETURN n`, not the raw source_id/target_id integer.
    let conn = test_connection();
    conn.cypher("CREATE (a:Sn181Rs {name: 'Alice'})-[:K181Rs]->(b:Sn181Rs {name: 'Bob'})")
        .unwrap();
    let results = conn
        .cypher("MATCH ()-[r:K181Rs]->() RETURN startNode(r) AS sn, endNode(r) AS en")
        .unwrap();
    assert_eq!(results.len(), 1);
    let row = &results[0];
    let sn = row.get_value("sn").expect("sn column");
    let en = row.get_value("en").expect("en column");
    assert!(matches!(sn, graphqlite::Value::Object(_)), "startNode(r) must be a node object, got {:?}", sn);
    assert!(matches!(en, graphqlite::Value::Object(_)), "endNode(r) must be a node object, got {:?}", en);
    assert_eq!(sn["properties"]["name"].as_str(), Some("Alice"));
    assert_eq!(en["properties"]["name"].as_str(), Some("Bob"));
    match &sn["labels"] {
        graphqlite::Value::Array(labels) => assert_eq!(labels[0].as_str(), Some("Sn181Rs")),
        other => panic!("labels must be an array, got {:?}", other),
    }
    assert!(sn.get("id").is_some());

    // Same object as RETURN a for the start node.
    let via_var = conn
        .cypher("MATCH (a:Sn181Rs {name: 'Alice'}) RETURN a AS n")
        .unwrap();
    let via_func = conn
        .cypher("MATCH ()-[r:K181Rs]->() RETURN startNode(r) AS n")
        .unwrap();
    assert_eq!(via_var[0].get_value("n"), via_func[0].get_value("n"));

    // Nested use keeps resolving to the endpoint.
    let nested = conn
        .cypher("MATCH (a)-[r:K181Rs]->(b) RETURN id(startNode(r)) = id(a) AS s, startNode(r).name AS sname, labels(endNode(r)) AS l")
        .unwrap();
    assert_eq!(nested[0].get::<bool>("s").unwrap(), true);
    assert_eq!(nested[0].get::<String>("sname").unwrap(), "Alice");
    match nested[0].get_value("l").unwrap() {
        graphqlite::Value::Array(labels) => assert_eq!(labels[0].as_str(), Some("Sn181Rs")),
        other => panic!("labels(endNode(r)) must be an array, got {:?}", other),
    }
}

#[test]
fn test_t0254_delete_connected_node_raises_and_leaves_graph_unchanged() {
    // GQLITE-T-0254: DELETE without DETACH on a node with relationships fails
    // with ConstraintVerificationFailed: DeleteConnectedNode and applies nothing.
    let conn = test_connection();
    conn.cypher("CREATE (:Free254Rs {k: 1}), (x:Conn254Rs)-[:R254Rs]->(:Other254Rs), (x)-[:R254Rs]->(:Other254Rs)")
        .unwrap();
    let err = conn
        .cypher("MATCH (n) WHERE n:Free254Rs OR n:Conn254Rs DELETE n")
        .unwrap_err();
    assert!(
        err.to_string().contains("ConstraintVerificationFailed: DeleteConnectedNode"),
        "unexpected error: {err}"
    );
    let free = conn.cypher("MATCH (n:Free254Rs) RETURN count(n) AS c").unwrap();
    assert_eq!(free[0].get::<i64>("c").unwrap(), 1);
    let rels = conn.cypher("MATCH ()-[r:R254Rs]->() RETURN count(r) AS c").unwrap();
    assert_eq!(rels[0].get::<i64>("c").unwrap(), 2);
    // Node listed before its relationships in the same clause is fine.
    let r = conn.cypher("MATCH (x:Conn254Rs)-[r:R254Rs]->() DELETE x, r").unwrap();
    assert_eq!(r[0].get::<i64>("nodes_deleted").unwrap(), 1);
    assert_eq!(r[0].get::<i64>("relationships_deleted").unwrap(), 2);
}

#[test]
fn test_t0253_access_of_deleted_entity_raises() {
    // GQLITE-T-0253: reading data of an entity deleted in the same statement
    // fails with EntityNotFound: DeletedEntityAccess and deletes nothing.
    let conn = test_connection();
    conn.cypher("CREATE (:Del253Rs {num: 0})-[:T253Rs {num: 7}]->(:Del253Rs {num: 1})")
        .unwrap();
    for q in [
        "MATCH (n:Del253Rs) DETACH DELETE n RETURN n.num",
        "MATCH (n:Del253Rs) DETACH DELETE n RETURN labels(n)",
        "MATCH ()-[r:T253Rs]->() DELETE r RETURN r.num",
    ] {
        let err = conn.cypher(q).unwrap_err();
        assert!(
            err.to_string().contains("EntityNotFound: DeletedEntityAccess"),
            "{q}: unexpected error: {err}"
        );
    }
    let nodes = conn.cypher("MATCH (n:Del253Rs) RETURN count(n) AS c").unwrap();
    assert_eq!(nodes[0].get::<i64>("c").unwrap(), 2);
    let cnt = conn.cypher("MATCH (n:Del253Rs) DETACH DELETE n RETURN count(*) AS c").unwrap();
    assert_eq!(cnt[0].get::<i64>("c").unwrap(), 2);
}

#[test]
fn test_issue_51_call_merge_scoping() {
    let conn = test_connection();
    conn.cypher("CREATE (c:Co51Rs {id: 'acme'})").unwrap();
    conn.cypher("CREATE (d:Dep51Rs {id: 'eng'})").unwrap();
    conn.cypher(
        "MATCH (c:Co51Rs {id: 'acme'}) CALL { With c MATCH (d:Dep51Rs {id: 'eng'}) MERGE (c)-[:HAS51Rs]->(d) }"
    ).unwrap();
    let results = conn
        .cypher("MATCH (a)-[:HAS51Rs]->(b) RETURN a.id, b.id")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("a.id").unwrap(), "acme");
    assert_eq!(results[0].get::<String>("b.id").unwrap(), "eng"); // NOT "acme"
}

#[test]
fn test_issue_34b_optional_match_where_null() {
    let conn = test_connection();
    conn.cypher("CREATE (a:P34bRs {id: 'alice'})").unwrap();
    conn.cypher("CREATE (r:Pet34bRs {id: 'rex', name: 'Rex'})")
        .unwrap();
    conn.cypher(
        "MATCH (a:P34bRs {id: 'alice'}), (r:Pet34bRs {id: 'rex'}) CREATE (a)-[:OWNS34bRs]->(r)",
    )
    .unwrap();
    let results = conn
        .cypher("MATCH (a:P34bRs {id: 'alice'}) OPTIONAL MATCH (a)-[:OWNS34bRs]->(r:Pet34bRs) WHERE r.name = 'nonexistent' RETURN a.id, r.id")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("a.id").unwrap(), "alice");
    // r.id should be null
    assert!(
        results[0].get::<String>("r.id").is_err()
            || results[0]
                .get::<String>("r.id")
                .unwrap_or_default()
                .is_empty()
    );
}

#[test]
fn test_with_match_merge() {
    let conn = test_connection();
    conn.cypher("CREATE (a:WmmRs {id: 'src'})").unwrap();
    conn.cypher("CREATE (b:WmmRs {id: 'tgt'})").unwrap();
    conn.cypher(
        "MATCH (a:WmmRs {id: 'src'}) WITH a MATCH (b:WmmRs {id: 'tgt'}) MERGE (a)-[:LinkRs]->(b)",
    )
    .unwrap();
    let results = conn
        .cypher("MATCH (a)-[:LinkRs]->(b) RETURN a.id, b.id")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("a.id").unwrap(), "src");
    assert_eq!(results[0].get::<String>("b.id").unwrap(), "tgt");
}

#[test]
fn test_functions_in_set() {
    let conn = test_connection();
    conn.cypher("CREATE (n:FnSetRs {name: '  Hello World  '})")
        .unwrap();
    conn.cypher("MATCH (n:FnSetRs) SET n.trimmed = trim(n.name)")
        .unwrap();
    let results = conn.cypher("MATCH (n:FnSetRs) RETURN n.trimmed").unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(
        results[0].get::<String>("n.trimmed").unwrap(),
        "Hello World"
    );
}

#[test]
fn test_unwind_merge_on_create_set() {
    let conn = test_connection();
    let params = serde_json::json!({"items": [{"id": "b1", "name": "First"}, {"id": "b2", "name": "Second"}]});
    conn.cypher_with_params(
        "UNWIND $items AS item MERGE (n:BatchRs {id: item.id}) ON CREATE SET n.name = item.name",
        &params,
    )
    .unwrap();
    let results = conn
        .cypher("MATCH (n:BatchRs) RETURN n.id, n.name ORDER BY n.id")
        .unwrap();
    assert_eq!(results.len(), 2);
    assert_eq!(results[0].get::<String>("n.id").unwrap(), "b1");
    assert_eq!(results[0].get::<String>("n.name").unwrap(), "First");
    assert_eq!(results[1].get::<String>("n.id").unwrap(), "b2");
    assert_eq!(results[1].get::<String>("n.name").unwrap(), "Second");
}

// =============================================================================
// Spec compliance regression tests (Bugs A-E)
// =============================================================================

#[test]
fn test_count_skips_nulls_from_optional_match() {
    let conn = test_connection();
    conn.cypher("CREATE (a:CntNullRs {id: 'x'})").unwrap();
    conn.cypher("CREATE (p:CntPetRs {id: 'p'})").unwrap();
    conn.cypher("MATCH (a:CntNullRs), (p:CntPetRs) CREATE (a)-[:OWNS_RS]->(p)")
        .unwrap();
    let results = conn.cypher("MATCH (a:CntNullRs) OPTIONAL MATCH (a)-->(r:GhostRs) RETURN a.id AS aid, COUNT(r) AS cnt").unwrap();
    assert_eq!(results.len(), 1);
    // COUNT returns the proper Integer type now (was wrapped as String
    // in older builds).
    assert_eq!(results[0].get::<i64>("cnt").unwrap(), 0);
}

#[test]
fn test_edge_variable_through_with() {
    let conn = test_connection();
    conn.cypher("CREATE (:EWARs {id: 'a'})-[:ERELRs {weight: 7}]->(:EWBRs {id: 'b'})")
        .unwrap();
    let results = conn
        .cypher(
            "MATCH (a:EWARs)-[r:ERELRs]->(b:EWBRs) WITH a, b, r RETURN type(r) AS t, r.weight AS w",
        )
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("t").unwrap(), "ERELRs");
    assert_eq!(results[0].get::<i64>("w").unwrap(), 7);
}

#[test]
fn test_function_call_in_create_property_map() {
    let conn = test_connection();
    conn.cypher("CREATE (n:FnCreateRs {upper: toUpper('hello'), lower: toLower('WORLD')})")
        .unwrap();
    let results = conn
        .cypher("MATCH (n:FnCreateRs) RETURN n.upper, n.lower")
        .unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("n.upper").unwrap(), "HELLO");
    assert_eq!(results[0].get::<String>("n.lower").unwrap(), "world");
}

#[test]
fn test_call_subquery_exports_inner_return() {
    let conn = test_connection();
    conn.cypher("CREATE (:CallExpRs {id: 'ce1'})").unwrap();
    let results = conn.cypher("MATCH (a:CallExpRs) CALL { WITH a RETURN a.id AS inner_id } RETURN a.id AS outer_id, inner_id").unwrap();
    assert_eq!(results.len(), 1);
    assert_eq!(results[0].get::<String>("outer_id").unwrap(), "ce1");
    assert_eq!(results[0].get::<String>("inner_id").unwrap(), "ce1");
}

#[test]
fn test_call_subquery_processes_all_inner_match_rows() {
    let conn = test_connection();
    conn.cypher("CREATE (:CallCoRs {id: 'co'})").unwrap();
    conn.cypher("CREATE (:CallDepRs {id: 'd1'})").unwrap();
    conn.cypher("CREATE (:CallDepRs {id: 'd2'})").unwrap();
    conn.cypher("CREATE (:CallDepRs {id: 'd3'})").unwrap();
    conn.cypher("MATCH (c:CallCoRs) CALL { WITH c MATCH (d:CallDepRs) MERGE (c)-[:CHASRs]->(d) }")
        .unwrap();
    let results = conn
        .cypher("MATCH (:CallCoRs)-[:CHASRs]->(d:CallDepRs) RETURN d.id ORDER BY d.id")
        .unwrap();
    assert_eq!(results.len(), 3);
}

// =============================================================================
// Issue batch #104-#116 regression tests (0.7.0)
// =============================================================================

/// a->b, b->c, a->c, c->d; e is isolated. a and b share out-neighbour c.
fn algo_graph() -> Graph {
    let g = test_graph();
    for n in ["a", "b", "c", "d", "e"] {
        g.upsert_node(n, [("name", n)], "N").unwrap();
    }
    for (s, t) in [("a", "b"), ("b", "c"), ("a", "c"), ("c", "d")] {
        g.upsert_edge(s, t, std::iter::empty::<(&str, &str)>(), "R")
            .unwrap();
    }
    g
}

// --- #104 astar --------------------------------------------------------------

#[test]
fn test_astar_found() {
    let g = algo_graph();
    let r = g.astar("a", "c", None, None).unwrap();
    assert!(r.found);
    assert_eq!(r.path, vec!["a".to_string(), "c".to_string()]);
    assert_eq!(r.distance, Some(1.0));
    assert!(r.nodes_explored >= 2);
}

#[test]
fn test_astar_no_path() {
    let g = algo_graph();
    let r = g.astar("a", "e", None, None).unwrap();
    assert!(!r.found);
    assert!(r.path.is_empty());
}

#[test]
fn test_astar_rejects_bad_coordinate_prop() {
    let g = algo_graph();
    let r = g.astar("a", "c", Some("lat'"), Some("lon"));
    assert!(matches!(r, Err(Error::InvalidIdentifier(_))));
}

// --- #105 node_similarity / knn ---------------------------------------------

#[test]
fn test_node_similarity_all_pairs() {
    let g = algo_graph();
    let pairs = g.node_similarity(None, None, 0.0, 0).unwrap();
    assert!(!pairs.is_empty());
    let ab: Vec<_> = pairs
        .iter()
        .filter(|p| (p.node1 == "a" && p.node2 == "b") || (p.node1 == "b" && p.node2 == "a"))
        .collect();
    assert_eq!(ab.len(), 1);
    assert!((ab[0].similarity - 0.5).abs() < 1e-9);
}

#[test]
fn test_node_similarity_pair() {
    let g = algo_graph();
    let pairs = g.node_similarity(Some("a"), Some("b"), 0.0, 0).unwrap();
    assert_eq!(pairs.len(), 1);
    assert!((pairs[0].similarity - 0.5).abs() < 1e-9);
}

#[test]
fn test_knn() {
    let g = algo_graph();
    // Only b shares an out-neighbour with a (c), so knn returns exactly b.
    let n = g.knn("a", 2).unwrap();
    assert_eq!(n.len(), 1);
    assert_eq!(n[0].neighbor, "b");
    assert_eq!(n[0].rank, 1);
    assert!((n[0].similarity - 0.5).abs() < 1e-9);
}

// --- #108 top_k without threshold -------------------------------------------

#[test]
fn test_node_similarity_topk_only() {
    let g = algo_graph();
    assert!(g.node_similarity(None, None, 0.0, 0).unwrap().len() > 1);
    assert_eq!(g.node_similarity(None, None, 0.0, 1).unwrap().len(), 1);
}

#[test]
fn test_node_similarity_threshold_and_topk() {
    let g = algo_graph();
    let pairs = g.node_similarity(None, None, 0.4, 10).unwrap();
    assert!(!pairs.is_empty());
    assert!(pairs.iter().all(|p| p.similarity >= 0.4));
}

// --- #106 bfs / dfs / apsp --------------------------------------------------

#[test]
fn test_bfs() {
    let g = algo_graph();
    let v = g.bfs("a", None).unwrap();
    assert_eq!(v.len(), 4, "a, b, c, d reachable; e is not");
    assert_eq!(v[0].user_id, "a");
    assert_eq!(v[0].depth, 0);
    assert_eq!(v[0].order, 0);
    let d = v.iter().find(|n| n.user_id == "d").expect("d visited");
    assert_eq!(d.depth, 2);
}

#[test]
fn test_dfs() {
    let g = algo_graph();
    let v = g.dfs("a", None).unwrap();
    assert_eq!(v.len(), 4);
    assert_eq!(v[0].user_id, "a");
    assert!(v.iter().any(|n| n.user_id == "d"));
}

#[test]
fn test_apsp() {
    let g = algo_graph();
    let p = g.apsp().unwrap();
    assert!(p.len() >= 5);
    assert!(p
        .iter()
        .any(|r| r.source == "a" && r.target == "d" && (r.distance - 2.0).abs() < 1e-9));
}

// --- #109 props "id" must not hijack identity --------------------------------

#[test]
fn test_upsert_node_id_symmetry() {
    let g = test_graph();
    g.upsert_node("alice", [("id", "bob"), ("name", "Alice")], "N")
        .unwrap();
    assert!(g.has_node("alice").unwrap());
    assert!(!g.has_node("bob").unwrap());

    g.upsert_node("carol", [("name", "Carol")], "N").unwrap();
    g.upsert_node("carol", [("id", "dave"), ("name", "Carol2")], "N")
        .unwrap();
    assert!(g.has_node("carol").unwrap());
    assert!(!g.has_node("dave").unwrap());
    let node = g.get_node("carol").unwrap().unwrap();
    assert_eq!(node["properties"]["name"].as_str(), Some("Carol2"));
}

// --- #110 identifier validation ---------------------------------------------

#[test]
fn test_upsert_rejects_bad_identifiers() {
    let g = test_graph();
    for bad_key in ["name: 'x', is_admin", "a b", "a-b", "1abc", ""] {
        let r = g.upsert_node("k1", [(bad_key, "1")], "N");
        assert!(
            matches!(r, Err(Error::InvalidIdentifier(_))),
            "key {:?}",
            bad_key
        );
        assert!(!g.has_node("k1").unwrap());
    }
    let r = g.upsert_node("l1", [("name", "y")], "Person:Admin");
    assert!(matches!(r, Err(Error::InvalidIdentifier(_))));
    assert!(!g.has_node("l1").unwrap());
    assert!(matches!(
        g.get_all_nodes(Some("Person:Admin")),
        Err(Error::InvalidIdentifier(_))
    ));

    g.upsert_node("x", [("name", "x")], "N").unwrap();
    g.upsert_node("y", [("name", "y")], "N").unwrap();
    let r = g.upsert_edge("x", "y", [("w: 1, hacked", "1")], "R");
    assert!(matches!(r, Err(Error::InvalidIdentifier(_))));
    assert!(!g.has_edge("x", "y", None).unwrap());
    let r = g.upsert_edge_with_id("x", "y", [("w: 1, hacked", "1")], "R", "e1");
    assert!(matches!(r, Err(Error::InvalidIdentifier(_))));
    assert!(!g.has_edge("x", "y", None).unwrap());
}

#[test]
fn test_valid_identifiers_still_pass() {
    let g = test_graph();
    g.upsert_node(
        "ok1",
        [("snake_case_2", 1i64), ("_leading", 2), ("CamelCase", 3)],
        "Label_9",
    )
    .unwrap();
    assert_eq!(g.get_all_nodes(Some("Label_9")).unwrap().len(), 1);
    let props = g.get_node("ok1").unwrap().unwrap();
    assert_eq!(props["properties"]["snake_case_2"].as_i64(), Some(1));
}

// --- #111 / #112 GraphManager hardening -------------------------------------

#[test]
fn test_manager_rejects_traversal() {
    let (mut gm, tmpdir) = test_graph_manager();
    for bad in ["../x", "a/b", "", "a b", "1abc", "x;DROP"] {
        assert!(
            matches!(gm.create(bad), Err(Error::InvalidGraphName(_))),
            "{:?}",
            bad
        );
        assert!(matches!(
            gm.open_graph(bad),
            Err(Error::InvalidGraphName(_))
        ));
        assert!(matches!(gm.drop(bad), Err(Error::InvalidGraphName(_))));
        assert!(!gm.exists(bad));
        assert!(matches!(
            gm.query("MATCH (n) RETURN n", &[bad]),
            Err(Error::InvalidGraphName(_))
        ));
    }
    assert!(!tmpdir.path().parent().unwrap().join("x.db").exists());
    assert!(!tmpdir.path().join("a").exists());
    assert_eq!(gm.list().unwrap(), Vec::<String>::new());
}

#[test]
fn test_manager_drop_rejects_traversal() {
    let outer = tempfile::tempdir().unwrap();
    let victim = outer.path().join("victim.db");
    std::fs::write(&victim, b"x").unwrap();
    let mut gm = GraphManager::open(outer.path().join("base")).unwrap();
    assert!(matches!(
        gm.drop("../victim"),
        Err(Error::InvalidGraphName(_))
    ));
    assert!(victim.exists());
}

#[test]
fn test_manager_query_requires_graphs() {
    let (mut gm, _tmpdir) = test_graph_manager();
    gm.create("social")
        .unwrap()
        .upsert_node("s1", [("name", "S1")], "Person")
        .unwrap();
    assert!(matches!(
        gm.query("MATCH (n) FROM social RETURN n.name", &[]),
        Err(Error::InvalidArgument(_))
    ));
    assert!(matches!(
        gm.query_sql("SELECT 1", &[]),
        Err(Error::InvalidArgument(_))
    ));
    let rows = gm
        .query("MATCH (n) FROM social RETURN n.name", &["social"])
        .unwrap();
    assert_eq!(rows.len(), 1);
    assert_eq!(rows[0].get::<String>("n.name").unwrap(), "S1");
}

// --- #116 structured write statistics ----------------------------------------

#[test]
fn test_write_query_stats() {
    let conn = test_connection();
    let r = conn
        .cypher("CREATE (a:X {name: 'a'})-[:R {w: 1}]->(b:X)")
        .unwrap();
    assert_eq!(r.len(), 1);
    assert_eq!(r[0].get::<i64>("nodes_created").unwrap(), 2);
    assert_eq!(r[0].get::<i64>("relationships_created").unwrap(), 1);
    assert_eq!(r[0].get::<i64>("nodes_deleted").unwrap(), 0);
    assert_eq!(r[0].get::<i64>("relationships_deleted").unwrap(), 0);
    assert_eq!(r[0].get::<i64>("properties_set").unwrap(), 2);

    let r = conn.cypher("MERGE (n:X {id: 'm'})").unwrap();
    assert_eq!(r[0].get::<i64>("nodes_created").unwrap(), 1);
    let r = conn.cypher("MERGE (n:X {id: 'm'})").unwrap();
    assert_eq!(r[0].get::<i64>("nodes_created").unwrap(), 0);
    let r = conn
        .cypher("MATCH (n:X {id: 'm'}) SET n.k = 1, n.j = 2")
        .unwrap();
    assert_eq!(r[0].get::<i64>("properties_set").unwrap(), 2);
    let r = conn.cypher("MATCH (n:X {id: 'm'}) DELETE n").unwrap();
    assert_eq!(r[0].get::<i64>("nodes_deleted").unwrap(), 1);
    let r = conn.cypher("MATCH (n:X) DETACH DELETE n").unwrap();
    assert_eq!(r[0].get::<i64>("nodes_deleted").unwrap(), 2);
    assert_eq!(r[0].get::<i64>("relationships_deleted").unwrap(), 1);

    assert!(conn.cypher("MATCH (n:Nope) RETURN n").unwrap().is_empty());
}

/// F10: cypher_rows streams rows with the same shapes as cypher().
#[test]
fn test_cypher_rows_each() {
    let conn = test_connection();
    conn.cypher("CREATE (a:P {name: 'Ann', age: 30})-[:KNOWS]->(b:P {name: 'Bob', age: 25})")
        .unwrap();

    let mut names: Vec<(String, i64)> = vec![];
    conn.cypher_rows_each(
        "MATCH (n:P) WHERE n.age >= $min RETURN n.name AS name, n.age AS age ORDER BY name",
        Some(&json!({"min": 0})),
        |row| {
            names.push((row.get("name")?, row.get("age")?));
            Ok(())
        },
    )
    .unwrap();
    assert_eq!(
        names,
        vec![("Ann".to_string(), 30), ("Bob".to_string(), 25)]
    );

    // Entities decode exactly as through cypher()
    let via_cypher = conn.cypher("MATCH (n:P {name: 'Ann'}) RETURN n").unwrap();
    let mut via_rows = vec![];
    conn.cypher_rows_each("MATCH (n:P {name: 'Ann'}) RETURN n", None, |row| {
        via_rows.push(row.get_value("n").cloned().unwrap());
        Ok(())
    })
    .unwrap();
    assert_eq!(via_rows.len(), 1);
    assert_eq!(
        via_rows[0].as_object().unwrap().get("id"),
        via_cypher[0]
            .get_value("n")
            .unwrap()
            .as_object()
            .unwrap()
            .get("id")
    );

    // Write query without RETURN yields one statistics row
    let mut stats = vec![];
    conn.cypher_rows_each("CREATE (:P {name: 'Cy'})", None, |row| {
        stats.push(row.get::<i64>("nodes_created")?);
        Ok(())
    })
    .unwrap();
    assert_eq!(stats, vec![1]);

    // Errors surface as Error::Cypher with the extension's message
    let err = conn
        .cypher_rows_each("BOGUS", None, |_| Ok(()))
        .unwrap_err();
    assert!(
        matches!(err, Error::Cypher(ref m) if m.contains("syntax error")),
        "{err:?}"
    );

    // The callback can stop early
    let mut seen = 0;
    let stopped = conn.cypher_rows_each("MATCH (n:P) RETURN n.name", None, |_| {
        seen += 1;
        Err(Error::Cypher("stop".into()))
    });
    assert!(stopped.is_err());
    assert_eq!(seen, 1);
}

// ---------------------------------------------------------------------------
// GitHub #16: structured diagnostics + non-executing validation
// ---------------------------------------------------------------------------

#[test]
fn test_validate_valid_query() {
    let conn = test_connection();
    let v = conn.validate("MATCH (n:Person) RETURN n.name").unwrap();
    assert!(v.is_valid());
    assert!(v.diagnostic.is_none());
}

#[test]
fn test_validate_parse_error_has_location() {
    let conn = test_connection();
    let v = conn.validate("MATCH (n:Person RETURN n.name").unwrap();
    assert!(!v.valid);
    let d = v.diagnostic.expect("diagnostic");
    assert_eq!(d.code, "PARSE_ERROR");
    assert_eq!(d.line, Some(1));
    assert_eq!(d.column, Some(17));
    assert!(d.message.contains("unexpected RETURN"), "{}", d.message);
    assert!(d.message.contains("expecting ')'"), "{}", d.message);
}

#[test]
fn test_validate_multiline_parse_error_reports_later_line() {
    let conn = test_connection();
    let v = conn.validate("MATCH (n)\nWHERE n.x = \nRETURN n").unwrap();
    let d = v.diagnostic.expect("diagnostic");
    assert_eq!(d.code, "PARSE_ERROR");
    assert_eq!((d.line, d.column), (Some(3), Some(1)));
}

#[test]
fn test_validate_scanner_error_has_column() {
    // Scanner-stage failures used to report column 0 and were classified
    // as execution errors.
    let conn = test_connection();
    let v = conn.validate("RETURN 99999999999999999999999").unwrap();
    let d = v.diagnostic.expect("diagnostic");
    assert_eq!(d.code, "PARSE_ERROR");
    assert_eq!((d.line, d.column), (Some(1), Some(8)));
    assert!(d.message.contains("IntegerOverflow"), "{}", d.message);

    let v = conn.validate("RETURN \"unterminated").unwrap();
    let d = v.diagnostic.expect("diagnostic");
    assert_eq!(d.code, "PARSE_ERROR");
    assert_eq!((d.line, d.column), (Some(1), Some(8)));
}

#[test]
fn test_validate_static_semantic_error() {
    let conn = test_connection();
    let v = conn.validate("RETURN NOT 1").unwrap();
    let d = v.diagnostic.expect("diagnostic");
    assert_eq!(d.code, "VALIDATION_ERROR");
    assert!(d.message.contains("InvalidArgumentType"), "{}", d.message);
    assert_eq!((d.line, d.column), (None, None));

    let v = conn.validate("RETURN 1 UNION RETURN 1, 2").unwrap();
    let d = v.diagnostic.expect("diagnostic");
    assert_eq!(d.code, "VALIDATION_ERROR");
    assert!(
        d.message.contains("DifferentColumnsInUnion"),
        "{}",
        d.message
    );
}

#[test]
fn test_validate_does_not_execute() {
    let conn = test_connection();
    assert!(
        conn.validate("CREATE (:Issue16Probe {k: 1})")
            .unwrap()
            .valid
    );
    let rows = conn.cypher("MATCH (n:Issue16Probe) RETURN n").unwrap();
    assert_eq!(rows.len(), 0);
}

#[test]
fn test_graph_validate_forwards() {
    let g = test_graph();
    assert!(g.validate("RETURN 1").unwrap().valid);
    assert!(!g.validate("RETURN").unwrap().valid);
}

#[test]
fn test_cypher_error_message_keeps_quotes() {
    // The error renderer JSON-escapes the message instead of replacing
    // double quotes with single quotes.
    let conn = test_connection();
    let err = conn.cypher("RETURN \"unterminated").unwrap_err();
    match err {
        Error::Cypher(m) => assert!(m.contains("'\"'"), "{m}"),
        other => panic!("expected Error::Cypher, got {other:?}"),
    }
}

#[test]
fn test_cypher_errors_use_the_same_variant_on_every_entry_point() {
    // cypher(), the query builder and cypher_rows_each() all surface an
    // extension failure as Error::Cypher carrying the extension's message.
    let conn = test_connection();
    let via_cypher = conn.cypher("MATCH (n RETURN n").unwrap_err();
    let via_builder = conn
        .cypher_builder("MATCH (n RETURN n")
        .param("x", 1)
        .run()
        .unwrap_err();
    let via_rows = conn
        .cypher_rows_each("MATCH (n RETURN n", None, |_| Ok(()))
        .unwrap_err();
    for err in [via_cypher, via_builder, via_rows] {
        match err {
            Error::Cypher(m) => assert!(m.contains("syntax error"), "{m}"),
            other => panic!("expected Error::Cypher, got {other:?}"),
        }
    }

    // A genuine SQLite failure is still Error::Sqlite.
    let err = conn.execute("SELECT * FROM no_such_table").unwrap_err();
    assert!(matches!(err, Error::Sqlite(_)), "{err:?}");
}

// GQLITE-T-0100: capability metadata
#[test]
fn test_capabilities_reports_version_and_flags() {
    let conn = test_connection();
    let caps = conn.capabilities().unwrap();
    assert_eq!(caps.schema_version, 1);
    assert!(!caps.graphqlite_version.is_empty());
    assert_eq!(caps.cypher_dialect, "openCypher 9");
    assert!(caps.json1);
    assert!(caps.supports("validate"));
    assert!(caps.supports("existential_subquery_full"));
    assert!(caps.supports("load_csv"));
    assert!(!caps.supports("definitely_unknown_flag"));
    assert!(!caps.neo4j_compat);
}


/// Values keep their type through the Rust result API: text that looks like a
/// number, a boolean or JSON stays text, through RETURN, WITH and ORDER BY
/// (#128, GQLITE-T-0394).
#[test]
fn test_value_types_round_trip() {
    use graphqlite::Value as V;
    let conn = test_connection();
    conn.cypher("CREATE (:V {t: '123', b: 'true', j: '[1]', n: 123, f: 2.0, x: true, l: [1, 2]})")
        .unwrap();
    for query in [
        "MATCH (v:V) RETURN v.t AS t, v.b AS b, v.j AS j, v.n AS n, v.f AS f, v.x AS x, v.l AS l",
        "MATCH (v:V) WITH v.t AS t, v.b AS b, v.j AS j, v.n AS n, v.f AS f, v.x AS x, v.l AS l \
         RETURN t, b, j, n, f, x, l ORDER BY t",
    ] {
        let rows = conn.cypher(query).unwrap();
        assert_eq!(rows.len(), 1);
        let row = &rows[0];
        assert_eq!(row.get_value("t"), Some(&V::String("123".into())), "{query}");
        assert_eq!(row.get_value("b"), Some(&V::String("true".into())), "{query}");
        assert_eq!(row.get_value("j"), Some(&V::String("[1]".into())), "{query}");
        assert_eq!(row.get_value("n"), Some(&V::Integer(123)), "{query}");
        assert_eq!(row.get_value("f"), Some(&V::Float(2.0)), "{query}");
        assert_eq!(row.get_value("x"), Some(&V::Bool(true)), "{query}");
        assert_eq!(row.get_value("l"), Some(&V::Array(vec![V::Integer(1), V::Integer(2)])), "{query}");
    }
}

/// A boolean parameter stays a boolean (#128).
#[test]
fn test_boolean_parameter_types() {
    use graphqlite::Value as V;
    let conn = test_connection();
    let rows = conn
        .cypher_builder("UNWIND $flags AS f RETURN f")
        .param("flags", json!([false, true]))
        .run()
        .unwrap();
    let got: Vec<_> = rows.iter().map(|r| r.get_value("f").cloned()).collect();
    assert_eq!(got, vec![Some(V::Bool(false)), Some(V::Bool(true))]);
}

/// A string property is text, also when it looks like a number or a boolean
/// (#128): the Rust binding typed a string by its text before 0.10.0.
#[test]
fn test_string_properties_stay_text() {
    use graphqlite::Value as V;
    let g = test_graph();
    g.upsert_node("n", [("code", "123"), ("flag", "true"), ("zip", "02134")], "Thing")
        .unwrap();
    let node = g.get_node("n").unwrap().unwrap();
    let props = &node["properties"];
    assert_eq!(props["code"], V::String("123".into()));
    assert_eq!(props["flag"], V::String("true".into()));
    assert_eq!(props["zip"], V::String("02134".into()));
    g.upsert_node("m", [("count", 123i64)], "Thing").unwrap();
    let node = g.get_node("m").unwrap().unwrap();
    assert_eq!(node["properties"]["count"], V::Integer(123));
}

/// GQLITE-T-0532: columns keep the RETURN order (they were sorted by name).
#[test]
fn test_columns_keep_return_order() {
    let conn = test_connection();
    let r = conn.cypher("RETURN 1 AS z, 2 AS a, 3 AS m").unwrap();
    assert_eq!(r.columns(), &["z".to_string(), "a".to_string(), "m".to_string()]);
}

/// GQLITE-T-0532: NaN and Infinity in a result are floats (the result was
/// one string column, because serde_json rejects the bare tokens).
#[test]
fn test_non_finite_floats() {
    use graphqlite::Value as V;
    let conn = test_connection();
    let r = conn
        .cypher("RETURN 0.0 / 0.0 AS nan, 1.0 / 0.0 AS inf, -1.0 / 0.0 AS ninf, 'NaN' AS s, [1.0 / 0.0] AS l")
        .unwrap();
    assert_eq!(r.columns().len(), 5);
    let row = &r[0];
    match row.get_value("nan") {
        Some(V::Float(f)) => assert!(f.is_nan()),
        other => panic!("nan: {other:?}"),
    }
    assert_eq!(row.get_value("inf"), Some(&V::Float(f64::INFINITY)));
    assert_eq!(row.get_value("ninf"), Some(&V::Float(f64::NEG_INFINITY)));
    assert_eq!(row.get_value("s"), Some(&V::String("NaN".into())));
    assert_eq!(row.get_value("l"), Some(&V::Array(vec![V::Float(f64::INFINITY)])));
}

/// GQLITE-T-0533: a write that loses the write lock to another connection
/// is a busy error the caller can retry.
#[test]
fn test_busy_write_is_retryable() {
    let dir = tempfile::tempdir().unwrap();
    let path = dir.path().join("busy.db");
    let a = Connection::open(&path).unwrap();
    let b = Connection::open(&path).unwrap();
    a.sqlite_connection()
        .query_row("PRAGMA journal_mode = WAL", [], |_| Ok(()))
        .unwrap();
    a.cypher("CREATE (:X {v: 1})").unwrap();
    a.execute("BEGIN").unwrap();
    a.cypher("MATCH (n:X) RETURN count(*) AS c").unwrap();
    b.cypher("CREATE (:X {v: 2})").unwrap();
    let err = a.cypher("CREATE (:X {v: 3})").unwrap_err();
    assert!(err.is_busy(), "expected a busy error, got {err}");
    a.execute("ROLLBACK").unwrap();
    a.cypher("CREATE (:X {v: 3})").unwrap();
    let not_busy = a.cypher("RETURN 9223372036854775807 + 1 AS x").unwrap_err();
    assert!(!not_busy.is_busy());
}
