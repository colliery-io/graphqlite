# Contributing to GraphQLite

GraphQLite is a Cypher-on-SQLite engine shipped as a SQLite extension plus
Python and Rust bindings. This document covers how to build, test, and ship
changes.

## Build

All operational tasks go through [angreal](https://github.com/colliery-io/angreal).
Do not run `make`, `gcc`, or `pytest` directly. Angreal holds the project's
flags, dependency order, and platform handling.

```
angreal build extension   # SQLite extension (.dylib / .so / .dll)
angreal build app         # gqlite CLI
angreal build all         # both
```

Add `--release` for optimized builds.

After changing parser sources (`*.y` / `*.l`) or adding `ast_node_type`
enum values, run `angreal dev clean` before you rebuild. Incremental builds
can corrupt enum-tagged structs.

## Test taxonomy

| Suite | Command | Run when |
|---|---|---|
| Unit (CUnit, 926 tests) | `angreal test unit` | Touching parser, transform, executor, helpers |
| Functional (44 SQL files) | `angreal test functional` | SQL semantics / round-trip behavior |
| TCK (openCypher conformance) | `angreal test tck` | Anything in `src/backend/transform/` or `src/backend/executor/` |
| Rust binding | `angreal test rust` | Rust binding surface area |
| Python binding | `angreal test python` | Python binding surface area |
| CLI | `angreal test cli` | `gqlite` interactive entry point |
| Constraints (expected-fail) | `angreal test constraints` | Negative test corpus |
| Metamorphic (generated queries) | `angreal test metamorphic` | Transform or executor changes, or a search for wrong results |
| Sanitizers (ASan + UBSan) | `angreal test sanitize` | C code that builds strings, buffers or SQL, and before a release |
| Everything | `angreal test all` | Pre-release smoke |

Backend parity (extension, Rust and Python) is verified afterwards. Run the
backends independently, and correct each difference in its own ticket. Do not
make one backend wait for another in the same commit.

### Before push

```
angreal test unit && angreal test functional && angreal test tck
```

The TCK output JSON (`tests/tck/baseline.json`) is the reference for
conformance. If a scenario changes from pass to fail, or from fail to pass, the
change must be intentional. Name it in the commit body.

## Generated files

Parser/scanner output (`cypher_gram.tab.c`, `cypher_gram.tab.h`,
`cypher_scanner.c`) is regenerated into `build/parser/` by the Makefile.
**Do not commit generated artifacts.** `src/generated/` is gitignored.

When changing `src/backend/parser/cypher_gram.y` or `cypher_scanner.l`:

1. `angreal dev clean`
2. `angreal build extension`
3. Run the full pre-push suite. Grammar changes often change the TCK results.

## Source layout

```
src/
├── backend/
│   ├── parser/       # Bison GLR grammar + Flex scanner + AST
│   ├── transform/    # AST → SQL
│   ├── executor/     # SQL execution + result projection
│   └── runtime/      # Helper UDFs (post-I-0040)
├── include/          # Public headers
└── extension.c       # SQLite extension entry point
```

## Header ownership conventions

- Public headers live under `src/include/`.
- One header per `.c` file in `transform_func_*` and `executor_*` families.
- If the function name does not show who owns a pointer (caller-owned or
  borrowed), a comment in the declaration says it.
- Do not forward-declare symbols from another translation unit (`extern int
  foo(...);` in a `.c` file). Add a header or use the existing one.

## Commit hygiene

- One logical change per commit. Refactors and behavior changes do not
  share a commit.
- For TCK-affecting work, include the scenario delta in the commit message
  (for example `+8 / -0`).
- Do not bypass hooks (`--no-verify`) or signing without an explicit reason.

## Reporting issues

File issues at https://github.com/colliery-io/graphqlite/issues. Include:

- Reproducer (`sqlite3 :memory: <<EOF` block preferred for extension bugs)
- Expected and actual output
- `angreal --version` and platform
