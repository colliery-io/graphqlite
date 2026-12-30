---
title: Using the gqlite CLI
slug: 1.1.0/how-to/cli
---

`gqlite` is an interactive Cypher shell that queries GraphQLite databases from the command line. It supports interactive mode, multi-line statements, dot commands, and script execution.

## Building

Build the CLI from source:

```bash
make graphqlite
```

For a release build with optimizations:

```bash
make graphqlite RELEASE=1
```

The build writes the binary to `build/gqlite`.

See [Building from Source](../building-from-source/) for prerequisites.

## Command Line Options

```
Usage: build/gqlite [OPTIONS] [DATABASE_FILE]
```

| Option | Description |
|--------|-------------|
| `-h`, `--help` | Show help message and exit |
| `-v`, `--verbose` | Print each statement before it runs |
| `-i`, `--init` | Initialize a fresh database (overwrites existing) |
| `DATABASE_FILE` | Path to the SQLite database file (default: `graphqlite.db`) |

### Examples

```bash
# Open the default database (graphqlite.db in the current directory)
./build/gqlite

# Open a specific file
./build/gqlite social.db

# Initialize a fresh database, discarding any existing content
./build/gqlite -i social.db

# Verbose mode, prints each statement before it runs
./build/gqlite -v social.db
```

## Interactive Mode

To enter interactive mode, start `gqlite` with no input piped to stdin:

```
Opened database: graphqlite.db
GraphQLite executor initialized
GraphQLite Interactive Shell
Type .help for help, .quit to exit
Queries must end with semicolon (;)

graphqlite>
```

In interactive mode the shell also prints each statement before it runs, on a line that starts with `Executing:`. The examples on this page omit that line.

### Statement Termination

End each Cypher statement with a semicolon (`;`). `gqlite` buffers input across multiple lines until a line ends with a `;`.

```
graphqlite> CREATE (a:Person {name: "Alice", age: 30});
Query executed successfully
  Nodes created: 1
  Properties set: 2

graphqlite> MATCH (n:Person) RETURN n.name, n.age;
n.name         n.age
------------------------------
Alice          30
```

### Multi-Line Statements

To continue a statement on the next line, press Enter. The `...>` prompt shows that the statement continues:

```
graphqlite> MATCH (a:Person {name: "Alice"}), (b:Person {name: "Bob"})
       ...>   CREATE (a)-[:KNOWS {since: 2021}]->(b);
Query executed successfully
  Relationships created: 1
  Properties set: 1
```

### Dot Commands

Dot commands control the shell itself. They do not end with a semicolon.

| Command | Description |
|---------|-------------|
| `.help` | Show all available commands |
| `.schema` | Display the full database schema |
| `.tables` | List all tables in the database |
| `.stats` | Show graph statistics (nodes, edges, label assignments, property keys, edge types) |
| `.quit` | Exit the shell |
| `.exit` | Alias for `.quit` |

#### Example: .stats

```
graphqlite> .stats

Database Statistics:
===================
  Nodes          : 3
  Edges          : 2
  Node Labels    : 3
  Property Keys  : 3
  Edge Types      : KNOWS
```

`Node Labels` counts each label on each node, not the different label names. Three nodes with the label `Person` give 3.

#### Example: .schema

```
graphqlite> .schema

Database Schema:
================
...
Table: nodes
CREATE TABLE nodes (  id INTEGER PRIMARY KEY AUTOINCREMENT);

Table: property_keys
CREATE TABLE property_keys (  id INTEGER PRIMARY KEY AUTOINCREMENT,  key TEXT UNIQUE NOT NULL);
...
```

## Script Mode

To run a script non-interactively, pipe a file or inline text to `gqlite`:

```bash
# Execute a script file
./build/gqlite social.db < setup.cypher

# Inline heredoc
./build/gqlite social.db <<'EOF'
CREATE (alice:Person {name: "Alice", age: 30});
CREATE (bob:Person {name: "Bob", age: 25});
MATCH (a:Person {name: "Alice"}), (b:Person {name: "Bob"})
  CREATE (a)-[:KNOWS {since: 2020}]->(b);
MATCH (a:Person)-[:KNOWS]->(b:Person) RETURN a.name, b.name;
EOF

# Inline echo
echo 'MATCH (n) RETURN n.name;' | ./build/gqlite social.db
```

### Script Format

Scripts use the same semicolon-terminated syntax as the interactive shell. Use `/* */` for comments:

```cypher
/* setup.cypher */
/* Create people */
CREATE (alice:Person {name: "Alice", age: 30, city: "London"});
CREATE (bob:Person {name: "Bob", age: 25, city: "Paris"});
CREATE (carol:Person {name: "Carol", age: 35, city: "Berlin"});

/* Create relationships */
MATCH (a:Person {name: "Alice"}), (b:Person {name: "Bob"})
  CREATE (a)-[:KNOWS {since: 2018}]->(b);

MATCH (b:Person {name: "Bob"}), (c:Person {name: "Carol"})
  CREATE (b)-[:KNOWS {since: 2021}]->(c);

/* Query friend-of-friend */
MATCH (a:Person {name: "Alice"})-[:KNOWS]->()-[:KNOWS]->(fof)
RETURN fof.name AS friend_of_friend;
```

## Worked Example: Build and Query a Graph

This session creates a small knowledge graph, queries it, and shows its statistics.

### Step 1: Initialize the Database

```bash
./build/gqlite -i company.db
```

```
Initializing database: company.db
Opened database: company.db
GraphQLite executor initialized
GraphQLite Interactive Shell
Type .help for help, .quit to exit
Queries must end with semicolon (;)

graphqlite>
```

### Step 2: Add People

```
graphqlite> CREATE (alice:Person {name: "Alice", title: "Engineer"});
Query executed successfully
  Nodes created: 1
  Properties set: 2

graphqlite> CREATE (bob:Person {name: "Bob", title: "Manager"});
Query executed successfully
  Nodes created: 1
  Properties set: 2

graphqlite> CREATE (carol:Person {name: "Carol", title: "Engineer"});
Query executed successfully
  Nodes created: 1
  Properties set: 2
```

### Step 3: Add a Project Node

```
graphqlite> CREATE (proj:Project {name: "GraphQLite", status: "active"});
Query executed successfully
  Nodes created: 1
  Properties set: 2
```

### Step 4: Create Relationships

```
graphqlite> MATCH (alice:Person {name: "Alice"}), (proj:Project {name: "GraphQLite"})
       ...>   CREATE (alice)-[:WORKS_ON {since: 2023}]->(proj);
Query executed successfully
  Relationships created: 1
  Properties set: 1

graphqlite> MATCH (carol:Person {name: "Carol"}), (proj:Project {name: "GraphQLite"})
       ...>   CREATE (carol)-[:WORKS_ON {since: 2024}]->(proj);
Query executed successfully
  Relationships created: 1
  Properties set: 1

graphqlite> MATCH (bob:Person {name: "Bob"}), (alice:Person {name: "Alice"})
       ...>   CREATE (bob)-[:MANAGES]->(alice);
Query executed successfully
  Relationships created: 1
```

### Step 5: Query the Graph

```
graphqlite> MATCH (mgr:Person)-[:MANAGES]->(eng:Person)-[:WORKS_ON]->(p:Project)
       ...>   RETURN mgr.name AS manager, eng.name AS engineer, p.name AS project;
manager        engineer       project
---------------------------------------------
Bob            Alice          GraphQLite
```

### Step 6: Check Statistics

```
graphqlite> .stats

Database Statistics:
===================
  Nodes          : 4
  Edges          : 3
  Node Labels    : 4
  Property Keys  : 4
  Edge Types      : MANAGES, WORKS_ON
graphqlite> .quit
Goodbye!
```

## Tips

* To debug the graph schema, use `.tables`. It shows all underlying SQLite tables.
* To see how long a query takes, start it with `PROFILE`. The `time_ms` column has the time.
* The GraphQLite engine is compiled into the CLI. The CLI does not load the extension file, and it does not read `GRAPHQLITE_EXTENSION_PATH`.
* For large imports, use [Bulk Import](../bulk-import/) from Python. Do not pipe thousands of `CREATE` statements through the CLI.
