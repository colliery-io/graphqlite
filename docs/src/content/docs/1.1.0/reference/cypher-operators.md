---
title: Cypher Operators
slug: 1.1.0/reference/cypher-operators
---

## Precedence

Operators are listed from highest to lowest precedence. Operators at the same level associate from left to right, unless the table says otherwise.

| Level | Operator(s) | Associativity |
|-------|-------------|---------------|
| 1 (highest) | `.` (property access), `[` (subscript/slice) | Left |
| 2 | Unary `-` (negation), unary `+` | Right |
| 3 | `^` | Left |
| 4 | `*`, `/`, `%` | Left |
| 5 | `+`, `-` | Left |
| 6 | `IN`, `IS NULL`, `IS NOT NULL`, `STARTS WITH`, `ENDS WITH`, `CONTAINS` | Left |
| 7 | `=`, `<>`, `<`, `>`, `<=`, `>=`, `=~` | Left |
| 8 | `NOT` | Right |
| 9 | `AND` | Left |
| 10 | `XOR` | Left |
| 11 (lowest) | `OR` | Left |

Use parentheses to override precedence.

***

## Arithmetic Operators

| Operator | Syntax | Description | Example | Result |
|----------|--------|-------------|---------|--------|
| Addition | `a + b` | Numeric addition or string concatenation | `2 + 3` | `5` |
| Subtraction | `a - b` | Numeric subtraction | `10 - 4` | `6` |
| Multiplication | `a * b` | Numeric multiplication | `3 * 4` | `12` |
| Division | `a / b` | Numeric division (two integers give an integer, truncated toward zero) | `7 / 2`, `7.0 / 2` | `3`, `3.5` |
| Modulo | `a % b` | Remainder | `10 % 3` | `1` |
| Power | `a ^ b` | `a` raised to the power `b` (always a float) | `2 ^ 3` | `8.0` |
| Unary negation | `-a` | Negate a number | `-n.age` | negated |

**Type behavior**

* `Integer + Integer` → Integer
* `Integer + Float` → Float
* `String + String` → String concatenation
* Any arithmetic with `null` → `null`
* Integer arithmetic whose result is outside the 64-bit range (`9223372036854775807 + 1`) is an error, `ArithmeticError: integer overflow`. It does not wrap or change to a float. The same rule applies to duration arithmetic.
* A float division by zero gives `Infinity`, `-Infinity` or `NaN` (`1 / 0.0`, `-1 / 0.0`, `0.0 / 0.0`). An integer division by zero (`1 / 0`) gives `null`.

**Infinity and NaN in results**

An infinite or NaN float is written as the bare token `Infinity`, `-Infinity` or `NaN`. This is the same in every result: a column, a list or map element, a node or relationship property, and after `WITH`, `UNWIND` or `CALL { }`. These tokens are not strict JSON. Python's `json.loads` reads them as floats, but a strict parser such as `serde_json` does not. `isNaN(x)` tests for NaN. `NaN = NaN` is `false`.

***

## Comparison Operators

| Operator | Syntax | Description |
|----------|--------|-------------|
| Equals | `a = b` | Value equality |
| Not equals | `a <> b` | Value inequality |
| Less than | `a < b` | |
| Greater than | `a > b` | |
| Less or equal | `a <= b` | |
| Greater or equal | `a >= b` | |

**Type behavior**

* Comparing `null` with any operator returns `null` (not `true` or `false`).
* `=` between a string and a number returns `false` (`'1' = 1`), and `<>` returns `true`. A boolean literal or comparison is not equal to a number: `true = 1` is `false`, and `true IN [1]` is `false`.
* `<`, `>`, `<=` and `>=` between incompatible types return `null`.
* Strings compare lexicographically.

**Examples**

```cypher
WHERE n.age >= 18
WHERE n.name <> 'Alice'
WHERE n.score = 100
```

***

## Boolean Operators

| Operator | Syntax | Description |
|----------|--------|-------------|
| AND | `a AND b` | `true` if both operands are `true` |
| OR | `a OR b` | `true` if at least one operand is `true` |
| NOT | `NOT a` | Logical negation |
| XOR | `a XOR b` | `true` if exactly one operand is `true` |

**Three-valued logic (null behavior)**

| a | b | a AND b | a OR b |
|---|---|---------|--------|
| true | null | null | true |
| false | null | false | null |
| null | null | null | null |

`NOT null` → `null`

**Examples**

```cypher
WHERE n.age > 18 AND n.active = true
WHERE n.role = 'admin' OR n.role = 'mod'
WHERE NOT n.deleted
WHERE (n.a = 1) XOR (n.b = 1)
```

***

## String Operators

| Operator | Syntax | Description | Example |
|----------|--------|-------------|---------|
| Starts with | `s STARTS WITH prefix` | Prefix match | `n.name STARTS WITH 'Al'` |
| Ends with | `s ENDS WITH suffix` | Suffix match | `n.email ENDS WITH '.com'` |
| Contains | `s CONTAINS sub` | Substring search | `n.bio CONTAINS 'engineer'` |
| Regex match | `s =~ pattern` | POSIX extended regex, full-string match | `n.name =~ 'Al.*'` |
| Concatenation | `s1 + s2` | Join two strings | `n.first + ' ' + n.last` |

All string operators are case-sensitive. `=~` uses POSIX extended regular expressions through the `regexp()` SQL function that the extension registers. For a match that ignores case, start the pattern with `(?i)`: `n.name =~ '(?i)al.*'`. Perl classes such as `\d` and lookahead are not available. Use a bracket expression such as `[0-9]`.

**Examples**

```cypher
WHERE n.name STARTS WITH 'A'
WHERE n.email ENDS WITH '.org'
WHERE n.bio CONTAINS 'graph'
WHERE n.code =~ '[A-Z]{3}[0-9]+'
```

***

## List Operators

| Operator | Syntax | Description | Example |
|----------|--------|-------------|---------|
| Membership | `x IN list` | `true` if `x` is an element of `list` | `n.role IN ['admin', 'mod']` |
| Concatenation | `list1 + list2` | Combine two lists | `[1,2] + [3,4]` → `[1,2,3,4]` |
| Index access | `list[index]` | Element at 0-based index (a negative index counts from the end) | `list[0]`, `list[-1]` |
| Slice | `list[start..end]` | Sublist from `start` (inclusive) to `end` (exclusive) | `list[1..3]` |

**Examples**

```cypher
WHERE n.status IN ['active', 'pending']
RETURN [1, 2] + [3, 4]       // [1, 2, 3, 4]
RETURN [10, 20, 30][1]       // 20
RETURN [10, 20, 30, 40][1..3] // [20, 30]
```

***

## Null Operators

| Operator | Syntax | Description |
|----------|--------|-------------|
| Is null | `expr IS NULL` | `true` if expression is `null` |
| Is not null | `expr IS NOT NULL` | `true` if expression is not `null` |

**Examples**

```cypher
WHERE n.email IS NOT NULL
WHERE n.deletedAt IS NULL
```

***

## Property Access Operators

| Operator | Syntax | Description |
|----------|--------|-------------|
| Dot notation | `entity.property` | Access a property by name |
| String subscript | `entity['property']` | Access a property by string key |
| Nested dot | `n.a.b` | Access nested JSON field (requires `a` to be a JSON-type property) |

String-key subscript (`n['key']`) is normalized at transform time to the same SQL as dot notation. Both forms are equivalent.

**Examples**

```cypher
RETURN n.name
RETURN n['name']
RETURN n.address.city     // requires address stored as JSON
```
