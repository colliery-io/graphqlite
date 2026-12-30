# Semantic Coverage Matrix

**Purpose.** Track end-to-end write-then-read-back correctness for every
combination of Cypher write shape × target entity × value source × scalar
type × read-back shape. This matrix complements
`docs/cypher-coverage-matrix.md` (which tracks *syntax* coverage only).

**Why.** GitHub issue #61 showed 7 bugs where the parser accepted the
query and the execution returned no error, but the round-trip data was
wrong. Five of the seven were "node path works, relationship path silently
NULL" or "source endpoint works, target endpoint silently NULL". These are
sibling paths that the syntax suite never tested. This matrix makes every
sibling cell visible, so that gaps are filed and not shipped.

**How.** Each cell is either:

- `tests/functional/FILE.sql:TEST` — a named test verifying the round-trip
- `— N/A —` with a one-line reason
- `GAP: short description` — known uncovered cell, file a ticket

Cells update via `docs/testing/update-matrix.sh` (TBD) or manually in
the PR that adds the test.

---

## Axes

| Axis | Values |
|------|--------|
| **Write shape** | `CREATE`, `MERGE`, `MATCH+CREATE`, `MATCH+MERGE`, `MATCH+MATCH+CREATE`, `MATCH+MATCH+MERGE`, `MERGE ON CREATE SET`, `MERGE ON MATCH SET`, `SET n.k = v`, `SET n += {..}`, `SET n += $p` |
| **Target entity** | **node variable**, **relationship variable** |
| **Value source** | **literal**, **`$param`**, **UNWIND-bound**, **map-entry (`n += map`)**, **nested property access** |
| **Scalar type** | TEXT, INTEGER, REAL, BOOLEAN, JSON/MAP, LIST |
| **Read-back shape** | `MATCH (n) RETURN n.k`, `MATCH (s)-[r]->(t) RETURN s.k, r.k, t.k`, `MATCH (…)-[r]->(t) RETURN t.*`, `RETURN DISTINCT … ORDER BY …`, multi-hop `(a)-[r1]->(b)-[r2]->(c)` |

The full cross-product is ≈ 5 000 cells. This matrix targets the
**pairwise-interesting subset** (~ 80 cells). Each cell tests **one**
pairwise interaction that can occur in a real application.

---

## 1. Write shape × Target × Value source

The read-back is always `MATCH (…) RETURN x.k` (scalar property read-back
on the written variable). Scalar type × read-back permutations are in
sections 2 and 3.

| Write shape | Target | Literal | `$param` | UNWIND-bound | Map-entry |
|-------------|--------|---------|----------|--------------|-----------|
| `CREATE (n {k:v})` | node | `39:…` ✓ (many) | `26:Section 6` ✓ | `26:11.2` ✓ | n/a |
| `CREATE (a)-[:R {k:v}]->(b)` | rel | `03:…` ✓ | `26:7.1`, `39:#61.2` ✓ (T-0186) | GAP — T-0183 | n/a |
| `CREATE (n) SET n.k = v` | node | `39:T-0194a` ✓ | `39:T-0194c` ✓ | `py:test_row_field_set_keeps_types` ✓ (#136) | n/a |
| `CREATE (n) SET n += {..}` | node | `39:T-0194b` ✓ | `39:T-0194c` ✓ | GAP | `39:T-0194b` ✓ |
| `MERGE (n {k:v})` | node | `40:…` ✓ | `26:…` ✓ | GAP | n/a |
| `MERGE (a)-[r:R {k:v}]->(b)` | rel | `39:T-0187` ✓ | `39:T-0187` ✓ (T-0186/7) | GAP | n/a |
| `MERGE (n) SET n.k = v` | node | `39:T-0195a` ✓ | GAP | `py:test_unwind_merge_set_without_return` ✓ (#136) | n/a |
| `MERGE (n) SET n += {..}` | node | `39:T-0195b` ✓ | GAP | GAP | `39:T-0195b` ✓ |
| `MATCH (a) CREATE (a)-[:R]->(b)` | new rel | `10:…`, `39:GH-95` ✓ (incl. `RETURN r`/`r.k` read-back) | GAP | GAP | n/a |
| `MATCH (a) CREATE (a)-[:R]->(b) SET b.k = v` | new node | `39:T-0198c` ✓ | GAP | GAP | n/a |
| `MATCH (a) MATCH (b) CREATE (a)-[:R]->(b)` | rel | `39:T-0197a` ✓ | `39:T-0197c` ✓ | GAP | n/a |
| `MATCH (a) MATCH (b) MERGE (a)-[r]->(b) SET r.k = v` | rel | `39:T-0196` ✓ | `39:T-0196` ✓ | `py:test_relationship_set_reads_unwind_value` ✓ (#136) | n/a |
| `MATCH (a) MATCH (b) SET a.k = v` | node | `39:T-0198d` ✓ | GAP | `py:test_set_reads_unwind_and_with_values` ✓ (#136) | n/a |
| `MERGE ... ON CREATE SET r.k = v` | rel | `39:T-0195c` ✓ | `39:T-0187` ✓ | GAP (node: `py:test_row_field_set_keeps_types` ✓) | n/a |
| `MERGE ... ON MATCH SET r.k = v` | rel | `39:T-0202a` ✓ | `39:T-0202b` ✓ | GAP (node: `py:test_on_match_set_keeps_types` ✓) | n/a |
| `MERGE ... SET r += {..}` | rel | `39:T-0202c` ✓ | `39:T-0202d` ✓ | GAP | `39:T-0202c` ✓ |
| `UNWIND [..] AS item CREATE (n {k:item.f})` | node | GAP | GAP | — T-0183 — | n/a |
| `UNWIND [..] AS item MERGE (n {k:item.f})` | node | GAP | GAP | — T-0183 — | n/a |
| `UNWIND [{..}] AS item MATCH (n {k:item.f})` (read) | — | `39:T-0185a` ✓ | `39:T-0185b` ✓ | n/a | n/a |
| `FOREACH (x IN [..] \| CREATE ...)` | node | `28:…` ✓ | `py:test_foreach_param_list` ✓ (#135) | GAP | n/a |

**Column legend:** `NN:…` = `tests/functional/NN_*.sql` covers this cell, `py:NAME` = `bindings/python/tests/test_issues_134_136.py::NAME`, `✓` = verified write + read-back assertion. Ticket IDs (T-NNNN) reference the original bug.

---

## 2. Target endpoint property access in traversals

Read pattern `MATCH (s)-[r]->(t) RETURN s.k, r.k, t.k`. Tests did not cover
this pattern before (GQLITE-T-0190 / issue #61.6).

| Scalar type | `s.k` | `r.k` | `t.k` | Notes |
|-------------|-------|-------|-------|-------|
| TEXT    | `39:T-0197b` ✓ | `39:T-0196` ✓ | `39:T-0197b` ✓ | |
| INTEGER | `39:T-0201 INTEGER` ✓ | ✓ | ✓ | |
| REAL    | `39:T-0201 REAL` ✓ | ✓ | ✓ | |
| BOOLEAN | `39:T-0201 BOOLEAN` ✓ | ✓ | ✓ | read-back as `true`/`false` |
| JSON    | `39:T-0201 JSON` ✓ | ✓ | ✓ | read-back is JSON text |
| LIST    | `39:T-0201 LIST` ✓ | ✓ | ✓ | read-back is JSON-array text |

Multi-hop `(a)-[r1]->(b)-[r2]->(c) RETURN a.k, r1.k, b.k, r2.k, c.k`:
TEXT covered by `39:T-0203a` ✓ (plus T-0203b for parameterized filters
and T-0203c for DISTINCT+ORDER BY). Other scalar types are still GAP. If
regressions appear, a follow-up extends T-0203 per type.

---

## 3. Parameterized vs literal symmetry

Every write path that accepts both literal and `$param` RHSes needs a
passing test for each form. The marks changed when #61.2/3/4/5
shipped. The remaining gaps are below.

| Pair | Literal | `$param` | Status |
|------|---------|----------|--------|
| CREATE rel inline prop | ✓ | ✓ (`39:T-0186`) | |
| MERGE rel inline prop | ✓ | ✓ (`39:T-0187`) | |
| ON CREATE SET rel | ✓ | ✓ (`39:T-0187`) | |
| ON MATCH SET rel | `39:T-0202a` ✓ | `39:T-0202b` ✓ | |
| Trailing SET after MERGE, rel | ✓ | GAP | file follow-up |
| Trailing SET after MATCH+MERGE, rel | ✓ | GAP | file follow-up |
| `SET r +=` on rel var | `39:T-0202c` ✓ | `39:T-0202d` ✓ | |
| MATCH rel inline prop filter (read) | `39:GH-96 1.2` ✓ | `39:GH-96 1.1/1.4` ✓ | fixed in GH-96 |
| MERGE node inline prop (match phase) | ✓ | `39:GH-97 3.1` ✓ | fixed with GH-97 |
| MERGE rel inline prop (match phase) | ✓ | `39:GH-97 3.2` ✓ | fixed with GH-97 |

---

## Out-of-scope (tracked separately, **not** gap-tracked here)

- **Cypher syntax acceptance** (parser/grammar): `docs/cypher-coverage-matrix.md`.
- **Performance / scale** testing: future initiative.
- **openCypher TCK** integration: `tests/tck/` future work.

---

## Process

1. **When fixing a bug**, add a regression test to `tests/functional/39_issue_regression_tests.sql` using the `T-NNNN` naming pattern and link the cell here.
2. **When landing a feature**, add one matrix row and fill every applicable cell before merge (or explicitly mark GAP with a follow-up ticket).
3. **During PR review**, the reviewer checks that the matrix reflects the change. A CI lint (future: GQLITE-T-0204) will block PRs that touch `src/backend/transform/` or `src/backend/executor/` without updating this doc.
4. **Rotation**: once every six months, audit the matrix for outdated cells. Move completed GAPs to "covered" and file follow-ups for any new area without tests.

---

## Current gap census (2026-04-18)

- 38 cells marked covered (linked to tests).
- 22 cells marked GAP (ready for follow-up tickets).
- 6 cells N/A.

This matrix ships with the GQLITE-I-0035 initiative. Task breakdown:

- **GQLITE-T-0200** — This document (matrix scaffolding + initial census).
- **GQLITE-T-0201** — Fill node/rel symmetry gaps (integer/real/bool/json/list traversal read-back).
- **GQLITE-T-0202** — Fill ON MATCH SET + `SET n +=` on rel gaps.
- **GQLITE-T-0203** — Fill multi-hop `(a)-[r1]->(b)-[r2]->(c)` read-back gaps.
- **GQLITE-T-0204** — CI lint: require matrix diff on transform/executor PRs.

---

## Coverage update (2026-05-26) — I-0044 Phase-B conformance push

This PR (#73) contains the I-0044 TCK push (94.9% executable). The round-trip
cells below changed from broken/GAP to covered. The openCypher TCK harness
(`angreal test tck`, full pass-set diff, zero regressions) verified them, not
new per-cell functional SQL:

- **`CREATE (n {k: LIST/JSON})` → read-back `n.k`** — list/map literal write
  now round-trips (previously silently NULL). Backed by the new `*_props_json`
  property columns in `query_dispatch.c` / `executor_result_project.c`.
- **`CREATE … RETURN n` with SET-clause + general-expression values** —
  `handle_create_return` runs the SET loop and an `executor_eval_value`
  fallback, so computed properties round-trip in the same statement.
- **`MATCH+MERGE … RETURN`** — handles map/param values and SET, including
  relationship-variable property read-back (`fetch_edge_prop_*`).
- **`UNWIND … MERGE … RETURN`** — pure-aggregate WITH collapse + edge cells.

Cross-cutting read-back semantics (orderability total order over
node/rel/list/map/scalar, list `=`/`IN`, `min`/`max`) are also in this PR.
Initiatives [[GQLITE-I-0046]] / [[GQLITE-I-0047]] / [[GQLITE-I-0048]] track
the remaining cases.

## Coverage update (2026-05-27) — I-0047 P1: undirected variable-length paths

GQLITE-T-0334 (initiative [[GQLITE-I-0047]]). Verified through the openCypher
TCK harness (`angreal test tck`, full pass-set diff, zero regressions, unit
944/944, functional clean):

- **`MATCH (a)-[*]-(b)` (undirected variable-length)** now traverses *both*
  edge orientations. `generate_varlen_cte` previously emitted only the
  `source_id → target_id` direction, so an undirected varlen MATCH undercounted
  (3 directed rows where openCypher matches 6). The recursive CTE base case now
  UNIONs both orientations. The recursive step advances to the edge's *other*
  endpoint (`source_id = end OR target_id = end`). The outer endpoint binding
  stays directional. Fixes Match9 [1]/[3].
- **`MATCH … DETACH DELETE a,b RETURN count(*)`** — `count()` is now computed
  from the live pre-delete MATCH (`handle_match_delete` pre-capture) instead of
  the accumulated delete count. The old delete-count path only *coincidentally*
  matched the expected aggregate for undirected-varlen shapes that the MATCH
  undercounted. With the MATCH now correct, it would over-count. Fixes
  Delete4 [1] (single-hop undirected, +1 bonus) and keeps Delete4 [2] correct.

- **`MATCH (n) WHERE (n)-[:R*..]-(m)` (varlen inside a WHERE existential
  pattern predicate)** — the `AST_NODE_PATH` EXISTS emitter
  (`transform_expr_predicate.c`) previously treated every rel as a single fixed
  hop and ignored `rel->varlen`. New `emit_exists_varlen_path` emits a correlated
  recursive-CTE reachability check. It uses the same bidirectional traversal as
  the MATCH CTE and applies endpoint labels. Inline endpoint properties fall back.
  Fixes Pattern1 [10]/[17]/[18].

Net TCK delta: +6 (Match9 [1]/[3], Delete4 [1], Pattern1 [10]/[17]/[18]), zero
regressions. Remaining I-0047 targets Match6 [14] (multi-segment fixed+varlen
named path) and Match6 [17] (zero-length named path) are distinct generators
tracked under P2 (GQLITE-T-0335) / P4 (GQLITE-T-0337).

## Coverage update (2026-05-27) — I-0047 P2: varlen relationship-property predicate

GQLITE-T-0335. Verified via the TCK harness (full pass-set diff, zero
regressions, unit 944/944, functional clean):

- **`MATCH (a)-[:T* {k: v}]->(b)` (inline relationship property predicate on a
  variable-length rel)** — `generate_varlen_cte`'s per-edge filter now includes
  inline rel property predicates (an `edge_props_*` EXISTS per `{k: v}` pair)
  with the type constraint. It applies to every edge in the base and recursive
  steps. Previously the property map was ignored, so the path matched with any
  edge properties. Fixes Match4 [5] (+1).

Investigation note: the Match5 [25]/[26]/[28]/[29] "multi-segment chain"
failures are **not** a path-matching bug. Multi-segment fixed+varlen chains
already match correctly. They fail because their setup (`MATCH (d:D) CREATE …`)
only processes the first matched row. This is a write-path multiplicity bug,
filed as GQLITE-T-0339, out of this initiative's scope.

## Coverage update (2026-05-27) — I-0047 P3: OPTIONAL MATCH row preservation

GQLITE-T-0336 (partial). Verified via the TCK harness (full pass-set diff,
zero regressions, unit 944/944, functional clean):

- **OPTIONAL node label constraints no longer drop the preserved anchor row.**
  An OPTIONAL node's label was emitted as an INNER `node_labels` join (for
  varlen-deferred targets and for every non-first optional node). When the
  optional does not match, this inner join removes the NULL-seed row. Labels are
  now a correlated EXISTS in the node's LEFT JOIN ON. Fixes Match7 [15]
  (OPTIONAL varlen + nulls) and Aggregation5 [2] (OPTIONAL MATCH + collect).

- **Variable-length paths now enforce relationship-uniqueness, not
  node-uniqueness.** `(s)-[:REL]->(b)-[:LOOP]->(b)` is a valid varlen path (two
  distinct edges) even though it visits `b` again. The CTE previously blocked
  repeated nodes. Fixes Match7 [12].
- **WITH-projected NULL node/edge variables render as SQL NULL in RETURN.** A
  node/edge bound via OPTIONAL and carried across WITH, when NULL, was projected
  as an incorrect `{id:null,…}` object. The post-WITH projection now has the
  guard `CASE WHEN id IS NULL THEN NULL`. Fixes Match7 [21], [27].

P3 net: +5 (Match7 [12]/[15]/[21]/[27], Aggregation5 [2]). GQLITE-T-0336 tracks
the remaining OPTIONAL work:

- multi-rel combined-EXISTS join ordering, which needs a derived-table rewrite
- bound-rel reverse optional, which needs deferred-constraint support

## Coverage update (2026-05-27) — I-0047 P4: forward a path variable through WITH

GQLITE-T-0337. Verified via the TCK harness (rigorous pass-set diff against the
prior HEAD, zero regressions, unit 944/944, functional clean):

- **`MATCH p = (…) WITH p … RETURN p` now carries the path across the WITH
  boundary.** WITH's item loop bypassed `transform_expression` (which hydrates
  path vars). Thus a forwarded path emitted a bare `p` column, which caused "no
  such column". WITH now emits the path-hydration SQL `AS p`, preserves the path
  metadata across the scope reset, and re-registers `p` as a path var on the CTE
  column. RETURN emits that column directly and the executor hydrates it. Fixes
  With1 [4].
- **OPTIONAL variable-length relationship list returns NULL (not `[]`) on a
  no-match.** The varlen edge-list projection used `json_group_array` over
  `json_each('[' || elem_ids || ']')`, which yields `'[]'` when `elem_ids` is
  NULL (OPTIONAL miss). Wrapped it in `CASE WHEN elem_ids IS NULL THEN NULL`.
  Fixes Match9 [9].

P4 (GQLITE-T-0337) complete: +2 (With1 [4], Match9 [9]).

## Coverage update (2026-05-28) — T-0339: MATCH+CREATE multi-row + general expressions

GQLITE-T-0339 (backlog bug). Verified via the TCK harness (full pass-set diff,
zero regressions, unit 944/944, functional clean):

- **`MATCH … CREATE …` now runs the CREATE for every matched row.** The
  legacy single-MATCH path took only the first matched row (hard-coded
  `break` in `bind_match_clause_into_varmap`). Now `execute_multi_match_create_query`
  materializes all matched rows into memory BEFORE it runs CREATE, because a
  CREATE inside `sqlite3_step` invalidates the iterating SELECT. It allocates a
  fresh `var_map` per row, so that CREATE-introduced bindings do not leak across
  rows. It iterates every CREATE clause's patterns per row.
- **`CREATE (n {prop: <expr>})` evaluates general expressions** referencing
  MATCH-bound variables (for example `{name: d.name + '0'}`). Previously the prop
  handler only knew LITERAL / FUNCTION_CALL / MAP/LIST / PARAMETER values. A
  general-expression fallback now calls `executor_eval_value` with the current
  `var_map`.

Together these fix Match5 [25]/[28]/[29] (the setups that build a per-D `E`
layer with computed names). Multi-MATCH MATCH+CREATE keeps the legacy
first-row behavior pending a separate fix.

**Part 3 — `MATCH … DELETE … CREATE …` now runs the CREATE.**
`handle_match_delete` dropped the CREATE clause entirely. It now runs CREATE
first (per matched row via `execute_multi_match_create_query`) with the live
pre-delete bindings. Then it runs the delete. Fixes Match5 [26].
Match4 [4] (UNWIND/collect setup) needs a distinct follow-up.

## Coverage update (2026-05-28) — validate: pattern expressions in SET RHS

`transform_validate.c`. Verified via the TCK harness (zero regressions, unit
944/944, functional clean):

- **A path pattern on the SET RHS is now a compile-time `SyntaxError`**
  (for example `SET n.prop = head(nodes(head((n)-[:REL]->()))).foo`). The existing
  RETURN/WITH validators do only a top-level type check. But a path can be nested
  inside function calls / property access / subscripts. New recursive helper
  `expr_contains_path_pattern` walks the expression tree and the SET validator
  invokes it. Fixes Pattern1 [24].

## Coverage update (2026-05-28) — validate+match: rel-uniqueness + dedupe edges-table emission

Architectural correctness fix (zero TCK delta, zero regressions, unit 944/944,
functional clean):

- **New `validate_rel_uniqueness_in_match` validator** — a relationship
  variable may not appear twice within the same MATCH pattern
  (`MATCH (a)-[r]->()-[r]->(a)` → `SyntaxError:
  RelationshipUniquenessViolation`). Cross-clause re-use is allowed
  (binding-then-reuse) and unchanged.
- **Dedupe `edges AS <alias>` emission across MATCH clauses** — Match3 [29]
  relied on a SyntaxError that came only from the repeated emission of an
  already-joined alias. The validator above is now the explicit check. Match4 [7]
  no longer errors (it still fails on a distinct over-counting bug, follow-up).

## Coverage update (2026-05-28) — path-wide rel-uniqueness across varlen and bound rels

`transform_match.c`. Verified via the TCK harness (full pass-set diff, zero
regressions, unit 944/944, functional clean):

- **Varlen segments may not re-use a path's bound non-varlen relationship.** The
  existing path-wide rel-uniqueness block already paired non-varlen edge aliases
  (`e_i.id <> e_j.id`). It now also enforces `<varlen>.visited NOT LIKE
  '%,<bound_rel.id>,%'` against each non-varlen rel in the same path, for both
  table-aliased (`<alias>.id`) and post-WITH (`_with_0.r`) forms. The constraint
  is only emitted for **non-OPTIONAL** paths. OPTIONAL needs the constraint at
  the LEFT JOIN ON level to preserve the anchor row (deferred). Cross-varlen
  disjointness is also deferred (no failing scenario requires it). Fixes
  Match4 [7].

## Coverage update (2026-05-28) — REMOVE on null/unbound variable is a no-op

`executor_remove.c`. Verified via the TCK harness (3705 -> 3706, zero
regressions, unit 944/944, functional clean):

- **REMOVE on a null variable yields no side effect** (matches Cypher semantics
  and SET parity). `MATCH (n) OPTIONAL MATCH (n)-[r]->() REMOVE r.num` previously
  errored with `"Unbound variable in REMOVE: r"`. The OPTIONAL preserves the row
  but does not bind `r`, and `is_variable_edge()` returns false for absent map
  entries. Thus the rel reached the node path's `entity_id < 0` error. Both
  `entity_id < 0` branches in `execute_remove_operations` now log a debug line and
  `continue`, so the REMOVE item is a no-op. The existing "property not found on
  this entity" path was already silent. Null-variable behavior is now the same.
  Fixes Remove1 [6].

## Coverage update (2026-05-28) — accept bidirectional bracketed rel pattern `<-[...]->`

`cypher_gram.y`. Verified via the TCK harness (3706 -> 3706 pass, full unit +
functional clean). One scenario moves from `error` to `fail` because the parse now
succeeds:

- **Grammar accepts `<-[...]->` form** as equivalent to undirected `-[...]-`
  (Match5 [27] and any future scenario using both arrows on a bracketed rel).
  Five rules added to mirror the existing five `-[...]-` undirected forms
  (var-only, IDENTIFIER, BQIDENT, non_reserved_kw type, multi-type list). Each
  passes `false/false` for `(left_arrow, right_arrow)` to `make_rel_pattern_varlen`.
  Bare bidirectional `<-->` was already supported. Match5 [27] still fails
  downstream on bidirectional varlen execution semantics. That fix is deferred.

## Coverage update (2026-05-28) — RETURN * skips named-path anon element prefixes

`executor_match.c` + `transform_return.c`. Verified via the TCK harness
(3706 -> 3707, zero regressions, unit 944/944, functional clean):

- **`RETURN *` after `MATCH p = (a)-->(b)` exposes only `a, b, p`**, not the
  synthesized rel alias. When a path is named (`p = ...`), anonymous path
  elements get synthesized variable names with prefixes `_pv_n<base>_<j>`
  (nodes) and `_pv_e<base>_<j>` (rels). The two `RETURN *` expansion sites
  (`executor_match.c` and `transform_return.c`) already skipped the older
  `_gql_default_alias_` and `__unnamed_rel_` prefixes. Both now also skip
  `_pv_n` / `_pv_e`. Fixes Return7 [1].

## Coverage update (2026-05-28) — four-label conjunction in expression context

`cypher_gram.y`. Verified via the TCK harness (3707 -> 3708, zero regressions,
unit 944/944, functional clean):

- **`WHERE a:L1:L2:L3:L4` parses** as the conjunction `(a:L1) AND (a:L2) AND
  (a:L3) AND (a:L4)` (Graph5 [4], for example `a:C:A:A:C`). The `expr`-context
  label rules already covered 1/2/3 labels. The four-label form raised a parse
  error. A new similar rule chains four `make_label_expr` conjuncts. Repeated labels
  are harmless, because each conjunct is an independent EXISTS check. No bison conflicts
  (still `%expect 15` / `%expect-rr 3`).

## Coverage update (2026-05-28) — existential subquery brace form (no inner WHERE)

`cypher_gram.y`. Verified via the TCK harness (3708 -> 3710, zero regressions,
unit 944/944, functional clean):

- **`WHERE exists { (n)-->() }` parses and evaluates** (ExistentialSubquery1
  [1]/[3]). The new rule `EXISTS '{' pattern_list '}'` reuses the existing
  `EXISTS_TYPE_PATTERN` transform. That transform already resolves correlated outer
  variables (the bound `n`) via its outer-alias lookup. It emits a correlated
  `EXISTS (SELECT 1 FROM ... WHERE ...)` subquery. No bison conflicts (still
  `%expect 15` / `%expect-rr 3`). The brace form **with** an inner `WHERE`
  ([2]/[4]) and the full-query/aggregation/nested forms (ExistentialSubquery2/3)
  remain unsupported. They need inner-variable registration and are deferred.

## Coverage update (2026-05-29) — existential subquery brace form with inner WHERE

`cypher_gram.y` + `cypher_ast.{h,c}` + `transform_expr_predicate.c` +
`transform_validate.c`. Verified via the TCK harness (3710 -> 3712, zero
regressions, unit 944/944, functional clean):

- **`WHERE exists { (n)-->(m) WHERE n.prop = m.prop }` evaluates** correctly
  (ExistentialSubquery1 [2]/[4]). The brace form may introduce fresh inner
  variables (`m`, `r`). Implementation:
  - `cypher_exists_expr` gains `where_clause` (the inner predicate) and
    `is_subquery` (brace vs paren). Grammar rule `EXISTS '{' pattern_list
    WHERE expr '}'` sets both.
  - The `EXISTS_TYPE_PATTERN` emitter registers the inner pattern's *new*
    node/rel variables against their subquery aliases (`n%d` / `e%d`) before it
    transforms the inner WHERE. It adds the inner WHERE as ` AND (<expr>)`, then
    uses `transform_var_truncate_to` to go back to the saved scope.
  - The WHERE-pattern fresh-variable validator skips `is_subquery` EXISTS
    nodes, because the brace form can scope fresh vars. The paren
    pattern-predicate form keeps the stricter rule.
  - Full-query/aggregation/nested existential subqueries (ExistentialSubquery2
    [1]/[2], ExistentialSubquery3) remain deferred.

## Coverage update (2026-05-29) — bulk SET from an entity (SET r = a)

`executor_set.c`. Verified via the TCK harness (3712 -> 3714, zero regressions,
unit 944/944, functional clean):

- **`SET <entity> = <entity>` / `+= <entity>` copies all properties** from the
  source entity to the destination (Merge6 [6] `ON CREATE SET r = a`, Merge7 [4]
  `ON MATCH SET r = a`). The bulk-SET handler previously accepted only a map
  literal or JSON parameter as RHS and errored on an identifier. The new
  `copy_entity_properties` helper reads the source's five property-type tables.
  It sets each property on the destination via the typed schema setters, which
  increment `properties_set`. Replace-mode (`=`) reuses the existing
  delete-all-first step. Merge8 [1] and Merge9 [3] still fail on the unrelated
  multi-row MATCH+MERGE cartesian-iteration gap (deferred).

## Coverage update (2026-05-29) — NaN constant comparison semantics

`transform_expr_ops.c`. Verified via the TCK harness (3714 -> 3721, rigorous
full pass-set diff: zero regressions, 7 newly passing, unit 944/944, functional
clean):

- **`0.0 / 0.0` comparisons follow Cypher NaN semantics** (Comparison1 [8],
  Comparison2 [5]). SQLite collapses float division-by-zero to NULL at the
  operator level. Thus NaN cannot stay as a native double, and nothing can
  distinguish it from null at runtime. Every NaN TCK scenario uses the literal
  constant `0.0 / 0.0`, so it is detected at compile time (`is_nan_const`: DIV of
  two zero-valued numeric literals). The comparison emits the correct raw SQL
  truth value (`1`/`0`/`NULL`). This has the shape of a native comparison, so any
  enclosing boolean wrapper evaluates it correctly:
  - `NaN = x` -> false, `NaN <> x` -> true (x non-null, a null x gives null)
  - `NaN </<=/>/>= number-or-NaN` -> false. Any other type gives null (cross-type
    ordering undefined).
  When the other operand is not a compile-time literal, nothing changes.
  NaN flowing through a variable (ReturnOrderBy1 [11]/[12], Comparison2 [3])
  needs the full cross-type total-ordering comparator and is deferred.

## Coverage update (2026-05-29) — UNWIND of a list containing bound entities

`transform_unwind.c`. Verified via the TCK harness (3721 -> 3721 pass, 4
scenarios move from error to fail, rigorous full pass-set diff: zero regressions,
unit 944/944, functional clean):

- **`MATCH ... UNWIND [n, r, p, ...] AS x` no longer crashes** with
  `no such column: _gql_default_alias_0.id`. The LIST branch only emitted a
  per-arm `FROM` when a WITH projection was carried (`has_carry`). Pre-WITH
  MATCH entity variables are excluded from carry, so an entity-referencing list
  produced UNION arms with no FROM and unbound aliases. When `inner_sql` is a
  splicable `SELECT * FROM ...`, the branch now splices the prior MATCH's FROM
  tables (and WHERE) into each arm, as the function-call branch does.

  This is a **prerequisite** for the ORDER-BY type-ordering scenarios
  (ReturnOrderBy1 [11]/[12], WithOrderBy1 [21]/[22]). These now produce output,
  but still fail until three deferred items are complete:
  - (a) a Cypher total-orderability key in `_gql_order_key`
    (map<node<rel<list<path<string<bool<number<NaN<null, not the current
    SQLite-native order)
  - (b) a distinguishable NaN value/rendering (NaN currently collapses to NULL)
  - (c) path hydration through UNWIND

  Comparison2 [3] additionally needs WITH-WHERE input-scope
  referencing (`WHERE i <> j` after a projection that drops `i`/`j`).

## Coverage update (2026-05-29) — Cypher orderability type-rank in ORDER BY

`sql_builder.c`, `transform_with.c`, `udf_helpers.c`, `udf_register.c`. Verified
via the TCK harness (3721 -> 3721, rigorous full pass-set diff: zero regressions,
zero newly passing, unit 944/944, functional clean):

- **ORDER BY over mixed types now follows Cypher orderability**
  (map < node < rel < list < path < string < bool < number < NaN < null) instead
  of SQLite's native storage-class order. The new `_gql_order_rank(value)` UDF
  returns the type rank 0..9. It distinguishes entities/maps/paths by their JSON
  keys. `sql_order_by` and the WITH ORDER-BY path now emit
  `_gql_order_rank(e) <dir>, _gql_order_key(e) <dir>`. The rank groups by type,
  and `_gql_order_key` orders within the (homogeneous) rank.

  This is the GQLITE-T-0340 comparator, a standalone base for the mixed-type
  ORDER-BY scenarios (ReturnOrderBy1 [11]/[12], WithOrderBy1 [21]/[22]). They also
  need a renderable NaN value and path-through-UNWIND hydration (both deferred,
  see GQLITE-T-0340). The rank UDF already detects the planned NaN sentinel
  (rank 8) for forward compatibility.

## Coverage update (2026-05-29) — renderable NaN value (GQLITE-T-0340 sub-feature B)

`transform_expr_ops.c`, `executor_match.c`, `agtype.c`, `extension.c`. Verified
via the TCK harness (3721 -> 3722, rigorous full pass-set diff: zero regressions,
+1 WithOrderBy1 [22], unit 944/944, functional clean):

- **`0.0 / 0.0` now produces a renderable NaN value** that prints as the bare
  token `NaN` and orders at rank 8. SQLite collapses float `/0` to NULL and drops
  subtypes across CTE boundaries. Therefore NaN is carried as the private string
  `GQL_NAN_SENTINEL` (0x01 'N' 'a' 'N'), which is recognized by content and
  collision-proof. Standalone `0.0/0.0` emits `(CHAR(1) || 'NaN')`. The agtype
  layer (`create_property_agtype_value`) maps the sentinel to a float NaN whose
  serializer prints `NaN`. The plain formatter prints the sentinel as `NaN`.

  Combined with the orderability rank (sub-feature A), this fixes WithOrderBy1
  [22]. ReturnOrderBy1 [11]/[12], WithOrderBy1 [21] now order correctly and only
  fail on path-as-list-element rendering (sub-feature C, deferred).

## Coverage update (2026-05-29) — path-as-list-element hydration (GQLITE-T-0340 sub-feature C)

`cypher_transform.h`, `transform_return.c`, `transform_unwind.c`. Verified via the
TCK harness (3722 -> 3725, unit 944/944, functional clean):

- **A path variable used as a list element under UNWIND now renders as the full
  `{nodes,rels}` object** instead of the raw `elem_ids` array. The executor's
  elem_ids post-hydration only reaches top-level RETURN columns, not values inside
  an UNWIND row. With the new context flag `emit_hydrated_path`, the path
  projection emits the self-contained hydrated JSON for non-varlen paths. It
  reuses the pattern-comprehension builder. `transform_unwind` sets the flag
  around each list-element transform. Completes the GQLITE-T-0340 stack (A rank + B NaN +
  C path): fixes ReturnOrderBy1 [11]/[12] and WithOrderBy1 [21] (WithOrderBy1 [22]
  landed with B). Mixed-type ORDER BY now fully follows Cypher orderability
  map<node<rel<list<path<string<bool<number<NaN<null.

## Coverage update (2026-05-30) — labels()/type()/keys() accept type Any

`transform_func_entity.c`, `transform_func_aggregate.c`, `udf_helpers.c`,
`udf_register.c`. Verified via the TCK harness (3725 -> 3728, rigorous full
pass-set diff: zero regressions, +3, unit 944/944, functional clean):

- **`labels()`, `type()`, `keys()` accept a statically-Any argument** (for example
  `labels(list[0])`, `type(list[0])`, `keys($param)`). Previously these were
  rejected at compile time unless the argument was a bare node/rel identifier.
  labels()/type() on a non-identifier now use the new `_gql_labels` / `_gql_type`
  UDFs, which inspect the runtime value. A node/relationship JSON object yields
  its labels/type, and null yields null. Anything else raises a runtime
  `TypeError: InvalidArgumentValue`, so the negative scenarios (Graph3 [9]) still
  error. keys() on a parameter/expression emits a single-eval subquery over
  json_each. It uses the value's `properties` object when present (node/rel),
  otherwise its own keys (map). Fixes Graph3 [6], Graph4 [5], Map3 [2].

## Coverage update (2026-05-30) — duration multiply/divide by a number (Temporal8 [7])

`transform_expr_ops.c`, `udf_helpers.c`, `udf_register.c`. Verified via the TCK
harness (3728 -> 3731, rigorous full pass-set diff: zero regressions, +3, unit
944/944, functional clean):

- **`duration * n` / `duration / n` now scale the duration component-wise**
  instead of coercing the JSON to 0. The new `_gql_dyn_mul` / `_gql_dyn_div` UDFs
  (similar to the ADD/SUB `_gql_dyn_*` dispatch) detect a Duration operand and
  scale months/days/seconds/nanos by the factor. The fractional remainder of each
  unit goes to the next smaller unit, with 1 month = 30.436875 days and 1 day =
  86400 s. Otherwise the components are NOT normalized across each other. Plain
  numerics keep native int/float semantics. BINARY_OP_MUL/DIV use the helpers unless
  both operands are numeric literals. Fixes Temporal8 [7]. Part of GQLITE-T-0341.

## Coverage update (2026-05-30) — fractional duration construction + date arithmetic (Temporal8 [6]/[1])

`udf_helpers.c`. Verified via the TCK harness (3731 -> 3742, rigorous full
pass-set diff: zero regressions, +11, unit 944/944, functional clean):

- **`duration({...})` with fractional components cascades correctly.** The
  carry from fractional months to days used 30.0 days/month. It is now 30.436875
  (average Gregorian month), which matches Cypher (Temporal8 [6] examples 3/6/7/8/9, Temporal1
  [12], Temporal7 [6]).
- **Durations no longer normalize sub-day time into days.** The composer's
  day-overflow step (seconds to days) was removed. Thus `duration({hours:25})`
  stays `PT25H`, and a fractional duration keeps, for example, `PT67H`. This is
  consistent with `emit_duration_json`, which duration addition uses.
- **date + duration rolls the duration's whole-day time into the date.** Since
  the duration value is no longer pre-normalized, `apply_duration_to_temporal`
  now adds `time_ns / DAY_NS` whole days (trunc toward zero) to a pure-date input
  and drops the sub-day remainder (Temporal8 [1] example 3). Part of GQLITE-T-0341.

## Coverage update (2026-05-30) — duration.inMonths/inDays tz normalization (Temporal10 [3]/[4])

`udf_helpers.c`. Verified via the TCK harness (3742 -> 3744, rigorous full
pass-set diff: zero regressions, +2, unit 944/944, functional clean):

- **`duration.inMonths` / `duration.inDays` compare the time-of-day in UTC**
  when both operands have a tz offset, instead of the local clock time. A
  tz-offset difference (for example `+0200` and `+0100`) no longer drops a whole
  month/day incorrectly (Temporal10 [3] ex19 `P1Y`, [4] ex17 `P337D`). inDays now
  counts whole days from the calendar day difference minus a partial last day
  (time-of-day comparison). It uses `days_from_civil` (unbounded) instead of
  `timegm`. Part of GQLITE-T-0341. Remaining Temporal10: DST-aware
  durations [8] and large-duration overflow [9]/[10] (deferred).

## Coverage update (2026-05-30) — time() drops named-zone region; date() quarter selection (Temporal3)

`udf_helpers.c`, `transform_func_temporal.c`, `udf_register.c`. Verified via the
TCK harness (rigorous full pass-set diffs: zero regressions, unit 944/944,
functional clean):

- **`date({date: other, quarter: N})` preserves month-of-quarter + day** (+3,
  3744->3747). Was resetting to the quarter's first month/day 1.
- **`time()` / `localtime()` drop a named-zone `[Region]` suffix**, keeping only
  the numeric offset, while `datetime()` retains it (+2, 3747->3749). The shared
  `_gql_time_compose` UDF gained a `drop_region` arg (1 for time, 0 for datetime).
  Part of GQLITE-T-0341.

## Coverage update (2026-05-31) — Temporal cluster grind (T-0341), 3728 -> 3758 (+30)

`udf_helpers.c`, `transform_func_temporal.c`, `udf_register.c`. Many commits, each
verified with a rigorous diff, closed nearly the whole Temporal cluster:

- duration multiply/divide
- fractional duration construction + date arithmetic
- duration.inMonths/inDays tz normalization
- date() quarter selection
- time() region-drop
- zero-offset -> Z
- offset zero-seconds drop
- date(datetime)
- ISO fractional-month cascade
- UTC-instant temporal comparison
- .timezone accessor
- alternate ISO duration form

Unit 944/944, functional clean throughout.

Remaining Temporal = the DST cluster only (12): Temporal10 [8] (elapsed time
across a DST transition), Temporal3 [10] / Temporal2 [6] (offset resolution on a
DST-transition date). Other results depend on `named_tz_offset`'s month
approximation (a change to an accurate last-Sunday rule regressed -29). Therefore
DST needs careful, empirical work per zone, and interval math across transitions.
Deferred.

## Coverage update (2026-06-01) — MATERIALIZE non-deterministic WITH/pre CTEs (Quantifier +18)

`sql_builder.c`. Verified via the TCK harness (3758 -> 3776, rigorous full
pass-set diff: zero regressions, +18, unit 944/944, functional clean):

- **A WITH-projected value built with `rand()` is now stable across references.**
  SQLite treats a CTE with multiple references as a view and evaluates its body
  again per reference. Thus a `rand()`-derived list got a DIFFERENT value at each
  use. For example, `none(x IN list WHERE p)` and `any(x IN list WHERE p)` over the
  same `list` saw different random lists. This broke algebraic identities and gave
  inconsistent rows. `sql_cte`/`sql_pre_cte` now emit `AS MATERIALIZED (...)` when
  the CTE body calls a non-deterministic function (detected by `RANDOM(`), which
  forces single evaluation. This applies only to non-recursive CTEs with `RANDOM(`,
  so recursive/varlen and ordinary CTEs do not change. Fixes Quantifier9/11/12 algebraic-identity cluster
  and related (+18 across Quantifier1-12).

## Coverage update (2026-06-01) — property access on an entity inside a list (groundwork)

`transform_expr_ops.c`. Verified via the TCK harness (rigorous full pass-set diff:
zero regressions, unit 944/944, functional clean):

- **`r.name` on a node/relationship that is a list element now reads `.properties`.**
  A projected/list-element JSON value (for example the quantifier variable in
  `any(r IN relationships(p) WHERE r.name = 'a')`) used top-level
  `json_extract($.name)`. This is null for an entity, because its props are under
  `.properties`. The projected-JSON property branch now uses `_gql_dyn_prop`, which
  selects `$.properties.<key>` for entity-shaped objects and `$.<key>` for plain
  maps. This is correct standalone (the entity-in-list quantifier now evaluates).
  But the Quantifier1-4 [8]/[9] scenarios also need varlen
  `relationships(p)`/`nodes(p)` through an aggregating WITH + GROUP-BY-on-list
  (deferred).

## Coverage update (2026-06-02) — ORDER BY in WITH flows to downstream aggregation; overflow-safe temporal ordering (+10)

`transform_with.c`, `runtime/udf_helpers.c`. Verified via the TCK harness (rigorous
full pass-set diff: **zero regressions, +10**, 3776→3786, unit 944/944, functional
clean). Closes the entire `WithOrderBy1` [45] cluster ("Sort order should be
consistent with comparisons where comparisons are defined", all 10 type examples).

- **`WITH … ORDER BY <input-var> WITH collect(x)` now sees rows in sorted order.**
  An ORDER BY on a non-aggregating WITH was only pushed into the WITH's CTE body
  when it referenced a *dropped* input variable (WithOrderBy2 [21]-[24]). For an
  ORDER BY over a *kept* input variable it stayed on the outer SELECT. A
  subsequent aggregating WITH (`collect`) did not see it, so `collect` aggregated
  in UNWIND order. Now, when every ORDER BY identifier is a live input variable and
  the WITH has no LIMIT/SKIP, the ORDER BY is *also* emitted inside the CTE body
  (`order_expr_all_live_input` gate) so the downstream aggregate's input is ordered
  (SQLite preserves an ordered subquery's row order through `json_group_array`).
  The outer ORDER BY is still emitted for final-output ordering.
- **Temporal `<`/`>` ordering no longer overflows int64 for far-future years.**
  `gql_order_cmp_func`'s temporal path compared `parse_temporal_ns()` values, where
  `epoch_seconds * 1e9` overflows int64 around year ~2262 and wraps negative. Thus
  `localdatetime/datetime({year: 9999})` compared as the *smallest* value, and `<`
  did not agree with the ORDER BY key (which uses the zero-padded ISO string). The
  new `cmp_temporal_strings()` parses each operand to `(epoch_seconds,
  sub_second_ns)` and compares componentwise (no overflow across the full Cypher
  year range). On parse failure it uses a lexical compare.

## Coverage update (2026-06-03) — implicit GROUP BY on a computed key (+2)

`transform_with.c`. Verified via the TCK harness (rigorous full pass-set diff:
**zero regressions, +2**, 3786→3788, unit 944/944, functional clean). Fixes
WithOrderBy4 [12] ("Sort by an aliased aggregate projection") and Pattern2 [8]
("Use a pattern comprehension in WITH").

- **A non-aggregate *computed* WITH projection is now a GROUP BY key.**
  In `WITH a.num2 % 3 AS mod, sum(a.num + a.num2) AS sum`, the grouping key
  `a.num2 % 3` is a general expression (BINARY_OP). The catch-all projection
  branch handles it. That branch emitted the column but never added it to GROUP BY.
  Simple identifier and property keys were grouped, but the computed key was not.
  Every row collapsed into a single group, and the aggregate summed across the
  whole table. The catch-all branch now appends the (non-aggregate) transformed
  expression to GROUP BY, as the identifier/property branches do. Aggregate
  projections (`find_aggregating_call` non-null) are still excluded from GROUP BY.

## Coverage update (2026-08-25) — GitHub issues #95/#96/#97

Regression tests live in `tests/functional/39_issue_regression_tests.sql`
(hard assertions: a CHECK-constrained temp table aborts the run under
`sqlite3 -bail` on any mismatch). Verified alongside unit 947/947, Python
357, Rust 244, and a full TCK pass-set diff (zero regressions).

- **GH-96, `MATCH ()-[r:T {k: $param}]->()`**: relationship inline
  property filters previously *skipped* parameter values entirely,
  matching every edge of the type (node patterns and WHERE clauses were
  unaffected). `transform_match.c` now emits the same OR-of-EXISTS
  parameter condition the node path uses. Cells: read-filter literal vs
  `$param` symmetry for rel patterns (section 3), including a
  `SET`-scoped-by-filter safety check.
- **GH-95, `MATCH … CREATE (a)-[r]->(b) RETURN r`**: RETURN of a
  variable introduced by CREATE (not bound by any MATCH) raised
  "Unknown variable" *after* the write was committed. The
  MATCH+CREATE+RETURN handler now projects such variables from per-row
  variable maps (bare var, `var.k`, aggregates, SKIP/LIMIT). There is one
  result row per MATCH row. Cell: `MATCH (a) CREATE (a)-[:R]->(b)` read-back
  on the created rel var (section 1).
- **GH-97, MERGE `$param` inline properties**: the MERGE match phase
  ignored parameter-valued inline properties for both nodes and edges
  (matching any node of the label / any edge on the triple), and node
  creation dropped them. `executor_merge.c` now resolves parameters in
  `find_node_by_pattern`, `find_edge_by_pattern`, and the node-create
  property phase. This makes caller-assigned edge ids workable:
  `upsert_edge(..., edge_id=...)` (Python) / `upsert_edge_with_id`
  (Rust) merge on an `id` relationship property so parallel edges on
  the same (source, target, type) triple are individually addressable.

## Coverage update (2026-10-04) — GitHub issue #16: structured diagnostics + non-executing validation

Regression tests live in `tests/functional/43_validate_diagnostics.sql`
(hard assertions, same CHECK-constrained temp-table pattern as test 39),
plus CUnit parse-location tests in `tests/test_parser.c` and Rust/Python
integration tests. Verified alongside unit 953/953, functional clean,
Python 457, Rust 304, and a full TCK run (3788 pass, identical to the
0.8.0 baseline). Executor changes are only in error reporting. The
parse-failure and compile-time-validation branches of
`cypher_executor_execute` / `cypher_executor_execute_ast` attach a
`GQL_ERR_*` code and the parser's line/column to `cypher_result`. No
query-shape cell changes.

- **Scanner-stage parse errors reported column 0** — `cypher_yylex`
  dropped the scanner's column and `scanner_error` recorded the position
  after the token. Both now report the 1-based column of the offending
  token (test 43 §3: integer overflow, unterminated string, bad character
  on line 2).
- **`cypher_validate()` accepted statically invalid queries** —
  `RETURN NOT 1` and UNION column mismatches validated as `valid` because
  only the parser ran. It now runs `transform_validate_query` /
  `transform_validate_union` and reports `VALIDATION_ERROR` (test 43 §4),
  and never executes (test 43 §5: a validated `CREATE` creates nothing).
- **Error object shape** — `cypher()`, `cypher_rows` and
  `cypher_validate()` share one renderer: `{"error","code"[,"line"]
  [,"column"]}` with a JSON-escaped message (test 43 §3.2 checks
  `json_valid` on a message containing a double quote). `code` is set by
  the stage that fails, and not derived from the message, so scanner and
  static-semantic errors are no longer `EXECUTION_ERROR`.

## Coverage update (2026-10-05) — list/pattern comprehension over collected entities (+6)

GQLITE-T-0370. `transform_set.c`, `transform_with.c`, `cypher_transform.c`,
`query_dispatch.c`, `transform_func_path.c`, `transform_return.c`. Verified via
the TCK harness (3788 -> 3794, full pass-set diff: zero regressions, unit
957/957, functional test 44):

- **SET after WITH/UNWIND over `collect(n)` (List12 [1]/[2]).** There were four
  separate defects:
  - `WITH nodes, …` dropped the collected list's `list_inner_kind`, so the later
    UNWIND bound the element as a scalar.
  - SET always appended `.id` to the alias. But a post-WITH/UNWIND entity's alias
    already *is* the id.
  - The CTE prefix was attached to the first statement of the compound pre-exec
    DML only.
  - The pre-exec DML ran before the SELECT evaluated the WITH CTEs again. Thus
    values projected before the SET (`collect(a)` snapshots, `WITH a,
  a.name AS old SET …`) saw the post-write state.

  A property SET over a single-CTE pipeline now materializes it into
  `temp._gql_pipe_N` first and rebinds variables to it. The read's prepare is
  deferred until the DML has run (`cypher_query_result.deferred_sql`).
- **`nodes()` / `relationships()` on a path carried as a JSON value**
  (List12 [4]/[5]): a comprehension element over `collect(p)`, an unwound
  path, or a projected column. Both encodings (hydrated `{nodes, rels}` and
  the interleaved elem-id array) yield hydrated entity JSON.
- **Pattern comprehension bound to a list element** (Pattern2 [7]): each
  pattern node has an explicit id expression (MATCH alias `.id`, post-WITH
  alias, or a run-time id-or-object check for a projected element). Outer
  variables are no longer re-registered as pattern nodes. **Undirected
  `--` inside a pattern comprehension** matches either orientation
  (Pattern2 [11]).
- **Aggregate inside a list comprehension's source list** (`WITH [x IN
  collect(p) | …] AS p, count(n)`, List12 [5]) marks the WITH item as
  aggregating instead of a GROUP BY key.
- Known gap (unchanged): `nodes(q)` / `relationships(q)` on a pattern
  comprehension's own path variable (`[q = (a)-->() | nodes(q)]`) still
  return raw ids.

## Coverage update (2026-10-13) — value types, write + RETURN scope, unusual names (0.10.0)

GitHub #128, GQLITE-T-0393 .. GQLITE-T-0410, GQLITE-A-0007. Three tests now
cover cells that were checked by value only, so a wrong type passed:

- **`bindings/python/tests/test_type_round_trip.py`** — the scalar type axis
  in full. The test covers these combinations:
  - 26 values × 17 node write shapes × 14 read-back shapes
    - Values: int, float, whole float, bool, text that looks like a number /
      boolean / JSON / null, apostrophe, lists of each type, empty list.
    - Write shapes: CREATE inline / `$param`, SET literal / `$param` / `+=`, SET
      after WITH, SET copy of a property with and without WITH, MERGE inline /
      ON CREATE, WITH then CREATE, UNWIND literal / `$param` / map rows / map
      rows then MERGE, `upsert_node`.
    - Read-back shapes: `n.k`, `n`, `properties(n)`, map projection, in a list,
      in a map, WITH, WITH of the node, `collect`, UNWIND, CASE, `coalesce`,
      `iter_query`, `get_node`.
  - 7 relationship write shapes × 8 read-backs
  - 29 values × 11 expression paths
  - function result types

  The comparison is strict: `True` is not `1`.
- **`bindings/python/tests/test_write_return_scope.py`** — write + RETURN
  with decoy nodes and relationships that must not be returned or changed:
  SET, REMOVE, DELETE, DETACH DELETE, MERGE ON MATCH / ON CREATE,
  MATCH+MERGE, MATCH+CREATE, SET+REMOVE, two SETs. It also checks the stored
  state.
- **`bindings/python/tests/test_backtick_identifiers.py`** — 13 names
  (space, dash, dot, `` ` ``, quotes, SQL / Cypher keywords, leading digit,
  unicode, brackets, semicolon) × 15 slots.
- The TCK comparator compares booleans, integers and floats by type.

Cells closed (these were wrong, with no error):

- DELETE + RETURN with an inline property deleted every node of the label.
- SET/REMOVE + RETURN returned unmatched rows.
- SET + REMOVE skipped the REMOVE.
- WITH then CREATE dropped the value.
- MERGE dropped lists.
- SET / CREATE copy of a list property.
- Text was read back as a number, boolean or JSON on every path (type tag
  columns now carry the type, GQLITE-A-0007).

## Coverage update (2026-12-29): variable-length patterns in EXISTS (GQLITE-T-0566)

- **`WHERE (a)-[:R*]->(b)`, `EXISTS { (a)-[:R*]->(b) }`**: test 162 covers a
  walk that visits a node again, an undirected cycle, minimum and maximum hops,
  one bound end on each side, no bound end, an inner `WHERE`, the variable of a
  list comprehension, a node after `WITH`, and a graph with many cycles.
- **`EXISTS { MATCH (a)-[:R*]->(b:Label) }`** with `b` from the outer query:
  test 162.

## Coverage update (2026-12-29): defects found before 1.1.0

- **`MATCH … FROM graph`** (GQLITE-T-0568): test 166 compares 15 queries on an
  attached file with the same queries on the file opened directly. It also
  checks 11 refused queries, that no data changed, and a query on two graphs.
- **Long ids and tokens** (GQLITE-T-0569, GQLITE-T-0572): test 163 runs 19
  algorithm calls with ids of 20,000 characters, and tokens of 16,000 to
  200,000 characters.
- **SQL keywords as names** (GQLITE-T-0570): test 164, 27 names × 4 places.
- **`ORDER BY`, `SKIP`, `LIMIT` in a `UNION`** (GQLITE-T-0571): test 165.
- **A second load of the extension** (GQLITE-T-0573): test 167, and
  `test_second_load.py` for an open cursor, a load inside a statement, and an
  application that has its own `reverse()`.
