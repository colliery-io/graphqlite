# GraphQLite Python FAQ

Common issues and solutions when using GraphQLite Python bindings.

## Cypher Query Issues

### Q: How do I store text that contains newlines, tabs, quotes or backslashes?

Pass the text as a parameter. GraphQLite stores each character unchanged, so you do not escape or replace anything:

```python
from graphqlite import connect

db = connect("graph.db")
text = "It's line 1\nLine 2\twith a tab"
db.cypher("CREATE (n:Note {text: $text})", {"text": text})
```

If you must put the text in the query string, use `escape_string()`. It escapes quotes, backslashes and control characters:

```python
from graphqlite import escape_string

db.cypher(f"CREATE (n:Note {{text: '{escape_string(text)}'}})")
```

## Extension Loading

### Q: Extension not found error

**Symptom**: `FileNotFoundError: GraphQLite extension not found`

**Solutions**:

1. Build the extension first: `make extension RELEASE=1`
2. Set the path explicitly:
   ```python
   db = connect("graph.db", extension_path="/path/to/graphqlite.dylib")
   ```
3. Set environment variable:
   ```bash
   export GRAPHQLITE_EXTENSION_PATH=/path/to/graphqlite.dylib
   ```

### Q: Using with other SQLite extensions (sqlite-vec, etc.)

GraphQLite works alongside other SQLite extensions. Load GraphQLite first, then other extensions. `graphqlite.load()` disables extension loading when it finishes, so enable it again before you load the next extension:

```python
import graphqlite
import sqlite_vec

# Method 1: Use graphqlite.connect(), then load other extensions
db = graphqlite.connect("graph.db")
sqlite_vec.load(db._conn)  # Access underlying sqlite3.Connection

# Method 2: Use graphqlite.load() on existing connection
import sqlite3
conn = sqlite3.connect("graph.db")
graphqlite.load(conn)
conn.enable_load_extension(True)
sqlite_vec.load(conn)
conn.enable_load_extension(False)
```

## In-Memory Databases

### Q: Data disappears when using `:memory:`

Each in-memory database belongs to one connection. If you load multiple extensions, make sure that they all use the same connection object. A new connection does not see the data of another one.

```python
# Correct: single connection, multiple extensions
conn = sqlite3.connect(":memory:")
graphqlite.load(conn)
conn.enable_load_extension(True)
sqlite_vec.load(conn)
conn.enable_load_extension(False)
# Both extensions share the same in-memory database

# Wrong: separate connections don't share data
conn1 = sqlite3.connect(":memory:")
conn2 = sqlite3.connect(":memory:")
# conn1 and conn2 are completely separate databases
```
