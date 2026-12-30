---
title: Installation
---

GraphQLite is a SQLite extension that adds Cypher graph query support. You can use it from Python, Rust, the command line, or any language that can load SQLite extensions.

## Python (Recommended)

Install from PyPI:

```bash
pip install graphqlite
```

GraphQLite needs Python 3.12 or later. The wheels hold pre-built binaries for:

- macOS (arm64)
- Linux (x86_64, aarch64)
- Windows (x86_64)

There is no wheel for an Intel Mac. Install the extension with Homebrew or
build it from source, then set `GRAPHQLITE_EXTENSION_PATH`.

### Optional Dependencies

The Leiden community detection algorithm requires `graspologic`:

```bash
pip install graphqlite[leiden]
```

Graph export to rustworkx requires `rustworkx`:

```bash
pip install graphqlite[rustworkx]
```

To install all optional dependencies:

```bash
pip install graphqlite[leiden,rustworkx]
```

## Rust

Add this to your `Cargo.toml`:

```toml
[dependencies]
graphqlite = "1"
```

The `bundled-extension` feature is enabled by default. It bundles the compiled extension into your binary, so no separate `.so`/`.dylib` file is needed at runtime:

```toml
[dependencies]
graphqlite = { version = "1", features = ["bundled-extension"] }
```

To use an external extension at runtime instead, disable the default features:

```toml
[dependencies]
graphqlite = { version = "1", default-features = false }
```

## Extension File for the SQLite Shell and Other Languages

### Homebrew

```bash
brew install graphqlite sqlite
```

Then load the extension in the shell from Homebrew:

```bash
"$(brew --prefix sqlite)/bin/sqlite3" graph.db \
  -cmd ".load $(brew --prefix graphqlite)/lib/sqlite/graphqlite"
```

### Download from GitHub

Each [release](https://github.com/colliery-io/graphqlite/releases) has one file for each platform. Download the file and give it the name `graphqlite`:

```bash
# macOS, Apple Silicon
curl -L -o graphqlite.dylib https://github.com/colliery-io/graphqlite/releases/latest/download/graphqlite-macos-arm64.dylib

# macOS, Intel
curl -L -o graphqlite.dylib https://github.com/colliery-io/graphqlite/releases/latest/download/graphqlite-macos-x86_64.dylib

# Linux, x86_64
curl -L -o graphqlite.so https://github.com/colliery-io/graphqlite/releases/latest/download/graphqlite-linux-x86_64.so

# Linux, aarch64
curl -L -o graphqlite.so https://github.com/colliery-io/graphqlite/releases/latest/download/graphqlite-linux-aarch64.so

# Windows, x86_64
curl.exe -L -o graphqlite.dll https://github.com/colliery-io/graphqlite/releases/latest/download/graphqlite-windows-x86_64.dll
```

Load the file without its suffix:

```sql
.load ./graphqlite
SELECT cypher('RETURN 1 + 1 AS result');
```

SQLite gets the name of the entry point from the file name. If you keep the name of the download, give the entry point too. Without it, the load fails with `symbol not found`:

```sql
.load ./graphqlite-macos-arm64 sqlite3_graphqlite_init
```

On macOS:

- The `sqlite3` shell that comes with macOS cannot load extensions. It answers `unknown command or invalid arguments: "load"`. Use the shell from `brew install sqlite`.
- macOS blocks a file that you download with a browser. Use `curl`, or run `xattr -d com.apple.quarantine graphqlite.dylib` before you load the file.

## From Source

A build from source produces the raw extension file, which you can load into any SQLite environment.

### Prerequisites

| Tool | Minimum Version | Purpose |
|------|----------------|---------|
| GCC or Clang | 9+ | C compiler |
| Bison | 3.0+ | Parser generator |
| Flex | 2.6+ | Lexer generator |
| SQLite development headers | 3.45+ | SQLite API |
| CUnit | 2.1+ | Unit tests (optional) |

GraphQLite needs **SQLite 3.45 or later** at run time, in the program that
loads it (the `sqlite3` shell, Python, your application). It uses
SQLite's JSON subtypes (`SQLITE_RESULT_SUBTYPE`, 3.45). With an older
SQLite, lists, maps and nodes inside lists come back wrong. `angreal test
sqlite-matrix` runs the tests on 3.45.1, 3.46.1, 3.50.4, 3.53.4 and the
newest release.

SQLite 3.45 has a fixed limit on how deeply SQL can nest. A query with
several list or pattern comprehensions inside each other can reach it and
fail with `parser stack overflow`. SQLite 3.46 and later have no such limit.

### macOS

```bash
brew install bison flex sqlite cunit
export PATH="$(brew --prefix bison)/bin:$PATH"
git clone https://github.com/colliery-io/graphqlite
cd graphqlite
make extension
```

Homebrew installs a newer Bison than the one shipped with macOS. The `PATH` export makes sure that the build system uses the correct version.

### Linux (Debian/Ubuntu)

```bash
sudo apt-get install build-essential bison flex libsqlite3-dev libcunit1-dev
git clone https://github.com/colliery-io/graphqlite
cd graphqlite
make extension
```

### Windows (MSYS2)

```bash
pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-sqlite3 bison flex make
git clone https://github.com/colliery-io/graphqlite
cd graphqlite
make extension
```

### Debug vs. Release Build

The default build includes debug symbols and assertions. For a release build:

```bash
make extension RELEASE=1
```

Release builds enable `-O2` optimization and strip assertions. Use them for production deployments.

### Output Files

After the build, the extension is in `build/`:

| Platform | File |
|----------|------|
| macOS | `build/graphqlite.dylib` |
| Linux | `build/graphqlite.so` |
| Windows | `build/graphqlite.dll` |

See [Building from Source](../building-from-source/) for the full list of build targets and how to run tests.

## Verifying Installation

### Python

```python
import graphqlite

# Check version
print(graphqlite.__version__)

# Quick smoke test
from graphqlite import Graph

g = Graph(":memory:")
g.upsert_node("alice", {"name": "Alice", "age": 30}, label="Person")
g.upsert_node("bob", {"name": "Bob", "age": 25}, label="Person")
g.upsert_edge("alice", "bob", {"since": 2020}, rel_type="KNOWS")

print(g.stats())          # {'node_count': 2, 'edge_count': 1}
print(g.query("MATCH (n:Person) RETURN n.name ORDER BY n.name"))
# [{'n.name': 'Alice'}, {'n.name': 'Bob'}]
```

### Rust

```rust
use graphqlite::Connection;

fn main() -> graphqlite::Result<()> {
    let conn = Connection::open_in_memory()?;
    conn.cypher("CREATE (n:Person {name: 'Alice'})")?;
    let rows = conn.cypher("MATCH (n:Person) RETURN n.name")?;
    for row in &rows {
        println!("{}", row.get::<String>("n.name")?);
    }
    Ok(())
}
```

### SQL (raw SQLite)

```sql
-- in sqlite3
.load /path/to/graphqlite
SELECT cypher('RETURN 1 + 1 AS result');
SELECT cypher('CREATE (n:Test {value: 42})');
SELECT cypher('MATCH (n:Test) RETURN n.value');
```

## Extension Path Configuration

When GraphQLite cannot find the extension automatically, specify the path explicitly.

### Environment Variable

Set `GRAPHQLITE_EXTENSION_PATH` before you run your application:

```bash
export GRAPHQLITE_EXTENSION_PATH=/path/to/build/graphqlite.dylib
python my_app.py
```

The Python package and the Rust crate read this variable. The Rust crate reads it only when it is built without the `bundled-extension` feature. The `gqlite` CLI does not need it, because the engine is compiled into the program.

### Python: Explicit Path

```python
from graphqlite import connect, Graph, GraphManager

# connect()
conn = connect("graph.db", extension_path="/path/to/graphqlite.dylib")

# Graph()
g = Graph("graph.db", extension_path="/path/to/graphqlite.dylib")

# GraphManager / graphs()
from graphqlite import graphs
with graphs("./data", extension_path="/path/to/graphqlite.dylib") as gm:
    social = gm.open_or_create("social")
```

### Finding the Bundled Path

The Python package contains a bundled extension. To get its path:

```python
import graphqlite

path = graphqlite.loadable_path()
print(path)  # for example /usr/local/lib/python3.12/site-packages/graphqlite/graphqlite
```

You can pass this path to other tools or languages that need to load the extension manually.

## Platform Notes

### macOS

- The extension is a Mach-O shared library with the `.dylib` suffix.
- If you see `Library not loaded` errors, make sure that you use Homebrew's SQLite and not the system SQLite:

  ```bash
  export DYLD_LIBRARY_PATH="$(brew --prefix sqlite)/lib:$DYLD_LIBRARY_PATH"
  ```

- Apple Silicon and Intel builds are separate. PyPI has a wheel for Apple Silicon only.

### Linux

- The extension is an ELF shared object with the `.so` suffix.
- Make sure that `libsqlite3` is installed at runtime (not only `libsqlite3-dev`).
- On musl-based systems (Alpine Linux), build from source.

### Windows

- The extension is a DLL with the `.dll` suffix.
- Load it with the full path: `.load C:/path/to/graphqlite`.
- MSYS2 or WSL are the supported build environments.

## Troubleshooting

### Extension not found (Python)

```
FileNotFoundError: GraphQLite extension not found
```

This error has two possible causes. The package was installed without wheels for your platform, or the environment variable points to the wrong file. To see where Python looks:

```python
import graphqlite
print(graphqlite.loadable_path())  # See where Python looks
```

Then set `GRAPHQLITE_EXTENSION_PATH`, or pass `extension_path` explicitly.

### Python sqlite3 extension support disabled

Some Python distributions compile `sqlite3` without extension loading support (for example, certain Docker images):

```
AttributeError: 'sqlite3.Connection' object has no attribute 'enable_load_extension'
```

Rebuild Python from source with `--enable-loadable-sqlite-extensions`, or use a distribution that includes it. Standard CPython builds from python.org support it.

### Version mismatch

If you see unexpected query errors after an upgrade, make sure that the Python package and the loaded extension have the same version:

```python
import graphqlite
print(graphqlite.__version__)   # Python package version
```

If you build from source for the Rust crate, run `make install-bundled` after `make extension`. This replaces the bundled binary in the source tree of the Rust crate.

### SQLite version too old

GraphQLite requires SQLite 3.45 or later. With an older version, lists, maps and nodes inside lists come back wrong. Check your SQLite version:

```python
import sqlite3
print(sqlite3.sqlite_version)  # Should be 3.45.0 or higher
```
