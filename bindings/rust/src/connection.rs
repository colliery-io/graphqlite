//! GraphQLite connection wrapper.

use crate::query_builder::CypherQuery;
use crate::{CypherResult, Error, Result, Row, ValidationResult};

use std::path::Path;
#[cfg(not(feature = "bundled-extension"))]
use std::path::PathBuf;

/// A GraphQLite database connection.
///
/// Wraps a SQLite connection that has the GraphQLite extension loaded, and
/// provides Cypher queries.
pub struct Connection {
    conn: rusqlite::Connection,
}

impl Connection {
    /// Open a database at the given path.
    ///
    /// # Arguments
    ///
    /// * `path` - Path to database file, or ":memory:" for in-memory database
    ///
    /// # Example
    ///
    /// ```no_run
    /// use graphqlite::Connection;
    ///
    /// let conn = Connection::open(":memory:")?;
    /// # Ok::<(), graphqlite::Error>(())
    /// ```
    pub fn open<P: AsRef<Path>>(path: P) -> Result<Self> {
        let conn = rusqlite::Connection::open(path)?;
        Self::from_rusqlite(conn)
    }

    /// Open an in-memory database.
    ///
    /// # Example
    ///
    /// ```no_run
    /// use graphqlite::Connection;
    ///
    /// let conn = Connection::open_in_memory()?;
    /// # Ok::<(), graphqlite::Error>(())
    /// ```
    pub fn open_in_memory() -> Result<Self> {
        let conn = rusqlite::Connection::open_in_memory()?;
        Self::from_rusqlite(conn)
    }

    /// Create a GraphQLite connection from an existing rusqlite Connection.
    ///
    /// # Example
    ///
    /// ```no_run
    /// use graphqlite::Connection;
    /// use rusqlite;
    ///
    /// let sqlite_conn = rusqlite::Connection::open_in_memory()?;
    /// let conn = Connection::from_rusqlite(sqlite_conn)?;
    /// # Ok::<(), graphqlite::Error>(())
    /// ```
    #[cfg(feature = "bundled-extension")]
    pub fn from_rusqlite(conn: rusqlite::Connection) -> Result<Self> {
        // Load the bundled extension (extracts from embedded binary)
        crate::platform::load_bundled_extension(&conn)?;
        Ok(Connection { conn })
    }

    /// Create a GraphQLite connection from an existing rusqlite Connection.
    #[cfg(not(feature = "bundled-extension"))]
    pub fn from_rusqlite(conn: rusqlite::Connection) -> Result<Self> {
        let extension_path = find_extension()?;
        load_extension(&conn, &extension_path)?;
        Ok(Connection { conn })
    }

    /// Create a connection with a custom extension path.
    ///
    /// # Arguments
    ///
    /// * `path` - Path to database file
    /// * `extension_path` - Path to the GraphQLite extension (.dylib, .so, or .dll)
    ///
    /// Note: This method is only available when the `bundled-extension` feature is disabled.
    #[cfg(not(feature = "bundled-extension"))]
    pub fn open_with_extension<P: AsRef<Path>, E: AsRef<std::path::Path>>(
        path: P,
        extension_path: E,
    ) -> Result<Self> {
        let conn = rusqlite::Connection::open(path)?;
        load_extension(&conn, extension_path.as_ref())?;
        Ok(Connection { conn })
    }

    /// Execute a Cypher query.
    ///
    /// # Arguments
    ///
    /// * `query` - Cypher query string
    ///
    /// # Returns
    ///
    /// A `CypherResult` containing the query results.
    ///
    /// # Example
    ///
    /// ```no_run
    /// use graphqlite::Connection;
    ///
    /// let conn = Connection::open_in_memory()?;
    /// conn.cypher("CREATE (n:Person {name: 'Alice'})")?;
    /// let results = conn.cypher("MATCH (n:Person) RETURN n.name")?;
    /// # Ok::<(), graphqlite::Error>(())
    /// ```
    pub fn cypher(&self, query: &str) -> Result<CypherResult> {
        let result: Option<String> = self
            .conn
            .query_row("SELECT cypher(?1)", [query], |row| row.get(0))
            .map_err(map_query_error)?;

        match result {
            Some(json_str) => {
                // Check for error response (legacy prefix or structured JSON)
                if json_str.starts_with("Error") || json_str.starts_with("{\"error\"") {
                    return Err(parse_structured_error(&json_str));
                }
                CypherResult::from_json(&json_str)
            }
            None => Ok(CypherResult::empty()),
        }
    }

    /// Validate a Cypher query without executing it.
    ///
    /// Runs the scanner, the grammar and the extension's compile-time
    /// semantic checks, and reports the outcome as data. These are the same
    /// checks that `cypher()` runs before transform. The graph is never read
    /// or written, so a `CREATE` validates without creating anything.
    ///
    /// Syntax failures carry `PARSE_ERROR` with a 1-based line and column.
    /// Static semantic failures such as `RETURN NOT 1` carry
    /// `VALIDATION_ERROR`. This method does not detect errors that occur only
    /// during transform or execution, for example an unknown variable.
    ///
    /// # Example
    ///
    /// ```no_run
    /// use graphqlite::Connection;
    ///
    /// let conn = Connection::open_in_memory()?;
    /// let v = conn.validate("MATCH (n:Person RETURN n.name")?;
    /// assert!(!v.valid);
    /// let d = v.diagnostic.unwrap();
    /// assert_eq!(d.code, "PARSE_ERROR");
    /// assert_eq!((d.line, d.column), (Some(1), Some(17)));
    /// # Ok::<(), graphqlite::Error>(())
    /// ```
    /// Report what this build of the extension supports.
    ///
    /// Wraps the SQL function `cypher_capabilities()`. Use it to detect
    /// features at run time instead of comparing version strings.
    ///
    /// ```no_run
    /// # let conn = graphqlite::Connection::open_in_memory()?;
    /// let caps = conn.capabilities()?;
    /// if caps.supports("existential_subquery_full") { /* use EXISTS { MATCH ... } */ }
    /// # Ok::<(), graphqlite::Error>(())
    /// ```
    pub fn capabilities(&self) -> Result<crate::Capabilities> {
        let json: String = self
            .conn
            .query_row("SELECT cypher_capabilities()", [], |row| row.get(0))?;
        Ok(crate::Capabilities::from_json(&json)?)
    }

    pub fn validate(&self, query: &str) -> Result<ValidationResult> {
        let json: String = self
            .conn
            .query_row("SELECT cypher_validate(?1)", [query], |row| row.get(0))?;
        Ok(ValidationResult::from_json(&json)?)
    }

    /// Execute a Cypher query with named parameters.
    ///
    /// Parameters are passed as a JSON object and bound inside the extension.
    /// This prevents injection, and no manual escaping is needed.
    ///
    /// # Arguments
    ///
    /// * `query` - Cypher query string with `$param` placeholders
    /// * `params` - Parameter values as a `serde_json::Value` (must be an object)
    ///
    /// # Example
    ///
    /// ```no_run
    /// use graphqlite::Connection;
    /// use serde_json::json;
    ///
    /// let conn = Connection::open_in_memory()?;
    /// conn.cypher("CREATE (n:Person {name: 'Alice', age: 30})")?;
    /// let results = conn.cypher_with_params(
    ///     "MATCH (n:Person) WHERE n.name = $name RETURN n.name, n.age",
    ///     &json!({"name": "Alice"})
    /// )?;
    /// # Ok::<(), graphqlite::Error>(())
    /// ```
    #[deprecated(since = "0.4.0", note = "Use cypher_builder() instead")]
    pub fn cypher_with_params(
        &self,
        query: &str,
        params: &serde_json::Value,
    ) -> Result<CypherResult> {
        self.execute_cypher_with_params(query, params)
    }

    /// Internal: execute a parameterized Cypher query.
    pub(crate) fn execute_cypher_with_params(
        &self,
        query: &str,
        params: &serde_json::Value,
    ) -> Result<CypherResult> {
        let params_json = serde_json::to_string(params)
            .map_err(|e| Error::Cypher(format!("Failed to serialize params: {}", e)))?;
        let result: Option<String> = self
            .conn
            .query_row(
                "SELECT cypher(?1, ?2)",
                rusqlite::params![query, params_json],
                |row| row.get(0),
            )
            .map_err(map_query_error)?;

        match result {
            Some(json_str) => {
                if json_str.starts_with("Error") || json_str.starts_with("{\"error\"") {
                    return Err(parse_structured_error(&json_str));
                }
                CypherResult::from_json(&json_str)
            }
            None => Ok(CypherResult::empty()),
        }
    }

    /// Stream a Cypher query's rows through the `cypher_rows` virtual table.
    ///
    /// [`cypher`](Self::cypher) receives the whole result as one JSON string.
    /// This method gives each [`Row`] to `f` as SQLite steps the table, so
    /// peak memory is one row. The callback can stop early by returning an
    /// error. `params` is an optional JSON object bound to `$name`
    /// placeholders. A write query without RETURN yields one row of
    /// modification counts.
    ///
    /// # Example
    ///
    /// ```no_run
    /// use graphqlite::Connection;
    ///
    /// let conn = Connection::open_in_memory()?;
    /// conn.cypher("CREATE (n:Person {name: 'Alice'})")?;
    /// conn.cypher_rows_each("MATCH (n:Person) RETURN n.name AS name", None, |row| {
    ///     let name: String = row.get("name")?;
    ///     println!("{name}");
    ///     Ok(())
    /// })?;
    /// # Ok::<(), graphqlite::Error>(())
    /// ```
    pub fn cypher_rows_each<F>(
        &self,
        query: &str,
        params: Option<&serde_json::Value>,
        mut f: F,
    ) -> Result<()>
    where
        F: FnMut(&Row) -> Result<()>,
    {
        let params_json = match params {
            Some(p) => Some(
                serde_json::to_string(p)
                    .map_err(|e| Error::Cypher(format!("Failed to serialize params: {}", e)))?,
            ),
            None => None,
        };
        let mut stmt = self
            .conn
            .prepare_cached("SELECT row FROM cypher_rows(?1, ?2)")?;
        let mut rows = stmt.query(rusqlite::params![query, params_json])?;
        loop {
            let row = match rows.next() {
                Ok(Some(r)) => r,
                Ok(None) => break,
                Err(e) => return Err(map_query_error(e)),
            };
            let json_str: String = row.get(0)?;
            let obj = match crate::result::parse_result_json(&json_str) {
                Ok(serde_json::Value::Object(obj)) => obj,
                Ok(_) => {
                    return Err(Error::Cypher(
                        "cypher_rows produced a non-object row".into(),
                    ))
                }
                Err(e) => return Err(Error::Cypher(format!("Failed to parse row JSON: {}", e))),
            };
            f(&Row::from_json_object(obj))?;
        }
        Ok(())
    }

    /// Create a builder for a parameterized Cypher query.
    ///
    /// # Example
    ///
    /// ```no_run
    /// use graphqlite::Connection;
    ///
    /// let conn = Connection::open_in_memory()?;
    /// conn.cypher("CREATE (n:Person {name: 'Alice', age: 30})")?;
    /// let results = conn.cypher_builder("MATCH (n:Person) WHERE n.name = $name RETURN n")
    ///     .param("name", "Alice")
    ///     .run()?;
    /// # Ok::<(), graphqlite::Error>(())
    /// ```
    pub fn cypher_builder<'a>(&'a self, query: &'a str) -> CypherQuery<'a> {
        CypherQuery::new(self, query)
    }

    /// Execute raw SQL.
    ///
    /// Useful for queries that do not use Cypher, for example to check the
    /// schema or to use algorithm results with `json_each()`.
    pub fn execute(&self, sql: &str) -> Result<usize> {
        Ok(self.conn.execute(sql, [])?)
    }

    /// Access the underlying rusqlite connection.
    pub fn sqlite_connection(&self) -> &rusqlite::Connection {
        &self.conn
    }
}

/// Find the GraphQLite extension library.
#[cfg(not(feature = "bundled-extension"))]
fn find_extension() -> Result<PathBuf> {
    let ext_name = if cfg!(target_os = "macos") {
        "graphqlite.dylib"
    } else if cfg!(target_os = "windows") {
        "graphqlite.dll"
    } else {
        "graphqlite.so"
    };

    // Search paths in order of preference
    let search_paths: Vec<PathBuf> = vec![
        // Environment variable
        std::env::var("GRAPHQLITE_EXTENSION_PATH")
            .ok()
            .map(PathBuf::from)
            .unwrap_or_default(),
        // Current directory build
        PathBuf::from("build").join(ext_name),
        // Relative to crate root (for development)
        PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .parent()
            .unwrap_or(Path::new("."))
            .parent()
            .unwrap_or(Path::new("."))
            .join("build")
            .join(ext_name),
        // System paths
        PathBuf::from("/usr/local/lib").join(ext_name),
        PathBuf::from("/usr/lib").join(ext_name),
    ];

    for path in search_paths {
        if path.exists() {
            return Ok(path);
        }
    }

    Err(Error::ExtensionNotFound(format!(
        "Could not find {}. Build with 'make extension' or set GRAPHQLITE_EXTENSION_PATH",
        ext_name
    )))
}

/// Load the GraphQLite extension into a connection.
#[cfg(not(feature = "bundled-extension"))]
fn load_extension(conn: &rusqlite::Connection, path: &std::path::Path) -> Result<()> {
    // Remove the file extension for SQLite's load_extension
    let load_path = path.with_extension("");

    unsafe {
        conn.load_extension_enable()?;
        conn.load_extension(&load_path, None)?;
        conn.load_extension_disable()?;
    }

    // Verify the extension loaded
    let test: String = conn.query_row("SELECT graphqlite_test()", [], |row| row.get(0))?;
    if !test.to_lowercase().contains("successfully") {
        return Err(Error::ExtensionNotFound(
            "Extension loaded but verification failed".to_string(),
        ));
    }

    Ok(())
}

/// Map a rusqlite error raised while running Cypher to the crate's error.
///
/// The extension reports query failures through `sqlite3_result_error` with
/// the structured `{"error":"msg","code":"CODE",...}` object as the message.
/// Those become [`Error::Cypher`], which carries the `error` text. So
/// `cypher()`, `cypher_with_params()`, the query builder and
/// `cypher_rows_each()` all return the same variant. Anything else stays
/// [`Error::Sqlite`].
pub(crate) fn map_query_error(e: rusqlite::Error) -> Error {
    if let rusqlite::Error::SqliteFailure(_, Some(msg)) = &e {
        if msg.starts_with("{\"error\"") || msg.starts_with("Error") {
            return parse_structured_error(msg);
        }
    }
    Error::Sqlite(e)
}

/// Parse a structured JSON error from the extension into an Error.
/// Handles both structured `{"error":"msg","code":"CODE"}` and legacy `"Error: msg"` formats.
fn parse_structured_error(s: &str) -> Error {
    if let Ok(v) = serde_json::from_str::<serde_json::Value>(s) {
        if let Some(msg) = v.get("error").and_then(|e| e.as_str()) {
            return Error::Cypher(msg.to_string());
        }
    }
    Error::Cypher(s.to_string())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[cfg(not(feature = "bundled-extension"))]
    fn get_test_extension_path() -> Option<std::path::PathBuf> {
        let paths = [
            std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"))
                .parent()
                .unwrap()
                .parent()
                .unwrap()
                .join("build/graphqlite.dylib"),
            std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"))
                .parent()
                .unwrap()
                .parent()
                .unwrap()
                .join("build/graphqlite.so"),
        ];

        paths.into_iter().find(|p| p.exists())
    }

    #[test]
    #[cfg(not(feature = "bundled-extension"))]
    fn test_find_extension() {
        // This test may skip if the extension is not built
        if get_test_extension_path().is_none() {
            return;
        }
        assert!(find_extension().is_ok());
    }

    #[test]
    #[cfg(feature = "bundled-extension")]
    fn test_bundled_connection() {
        // Test that bundled extension works
        let conn = Connection::open_in_memory();
        assert!(conn.is_ok(), "Failed to open connection: {:?}", conn.err());
    }
}
