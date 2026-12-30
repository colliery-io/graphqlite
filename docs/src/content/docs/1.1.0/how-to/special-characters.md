---
title: Handling Special Characters
slug: 1.1.0/how-to/special-characters
---

Certain characters in property values or identifiers need special treatment in Cypher queries. This guide covers the three main categories: property values, relationship types, and property names. It gives the correct procedure for each one.

## Property Values

### The Problem

If you interpolate property values directly into a Cypher string, quotes and backslashes can break parsing. They can also change the meaning of the query:

```python
# The single quote in "It's" ends the string literal
g.query("CREATE (n:Note {text: 'It's a lovely day'})")  # CypherError: syntax error
```

These characters need special handling in a string literal:

| Character | Risk |
|-----------|------|
| `'` single quote | Ends a literal that starts with `'` |
| `"` double quote | Ends a literal that starts with `"` |
| `\` backslash | Starts an escape sequence |

Newlines, carriage returns and tabs are permitted in a string literal. GraphQLite stores them unchanged.

### Solution 1: Parameterized Queries (Recommended)

Parameters bypass the Cypher string parser entirely. You pass the value as JSON outside the query text, so no escaping is required:

```python
from graphqlite import connect

conn = connect(":memory:")

# Single quotes, newlines, backslashes — all handled automatically
conn.cypher(
    "CREATE (n:Note {title: $title, content: $content})",
    {
        "title": "Alice's Report",
        "content": "Line 1\nLine 2\nBackslash: \\ done.",
    }
)

# Retrieve and verify
results = conn.cypher(
    "MATCH (n:Note {title: $title}) RETURN n.content",
    {"title": "Alice's Report"}
)
print(results[0]["n.content"])
# Line 1
# Line 2
# Backslash: \ done.
```

See [Parameterized Queries](../parameterized-queries/) for the full guide.

### Solution 2: The Graph API

The high-level `Graph` API handles escaping internally for `upsert_node` and `upsert_edge`. Pass raw Python strings. No escaping is needed:

```python
from graphqlite import Graph

g = Graph(":memory:")

g.upsert_node("note1", {
    "title": "Alice's Report",
    "content": "Line 1\nLine 2\nBackslash: \\",
    "author": 'Bob said "hello"',
}, label="Note")

node = g.get_node("note1")
print(node["properties"]["content"])  # Line 1\nLine 2\nBackslash: \
```

### Solution 3: escape_string() for Manual Queries

If you must build a Cypher string manually, use the `escape_string()` utility from the graphqlite package:

```python
from graphqlite import Graph, escape_string

g = Graph(":memory:")

raw_text = "Alice's note:\nLine 1\nLine 2"
safe_text = escape_string(raw_text)  # Escapes quotes, newlines, backslashes

g.query(f"CREATE (n:Note {{content: '{safe_text}'}})")
```

`escape_string()` applies these transformations:

* `\` → `\\`
* `'` → `\'`
* `"` → `\"`
* newline → `\n`, carriage return → `\r`, tab → `\t`
* each other control character → `\u` and four hexadecimal digits

GraphQLite decodes the escape sequences when it parses the query, so the stored value is the same as the original value.

## Relationship Types

Relationship type names must be valid identifiers. The `sanitize_rel_type()` utility converts arbitrary strings into safe type names:

```python
from graphqlite import sanitize_rel_type

print(sanitize_rel_type("has-friend"))   # has_friend
print(sanitize_rel_type("works with"))  # works_with
print(sanitize_rel_type("type/1"))      # type_1
print(sanitize_rel_type("CREATE"))      # REL_CREATE
```

The function:

* Replaces each character that is not a letter, a digit, or an underscore with an underscore
* Adds the prefix `REL_` if the name starts with a digit or is a reserved word
* Does not change the case

`upsert_edge()` and the bulk insert methods call this function for you. If you put a relationship type from user input or external data in a Cypher string, always call it:

```python
from graphqlite import Graph, sanitize_rel_type

g = Graph(":memory:")

user_provided_type = "works-with"
safe_type = sanitize_rel_type(user_provided_type)  # works_with

g.query(f"CREATE (:Person {{id: 'alice'}})-[:{safe_type}]->(:Person {{id: 'bob'}})")
```

## Property Names and Identifiers

### Backtick Quoting

If a property name, a label or a relationship type contains a space, a hyphen or a different special character, quote it with backticks:

```python
g.connection.cypher("CREATE (n:Item {`item-code`: 'XYZ-001', `display name`: 'Widget'})")
g.connection.cypher("MATCH (n:Item) RETURN n.`item-code` AS code")
```

A keyword such as `type`, `end` or `order` needs no quotes as a property name or a label. `n.type` and `n.order` work.

### Using CYPHER_RESERVED

The `CYPHER_RESERVED` set contains the reserved Cypher keywords. Check it before you use a string as a variable name:

```python
from graphqlite import CYPHER_RESERVED

def safe_variable(name: str) -> str:
    if name.upper() in CYPHER_RESERVED:
        return f"{name}_"
    return name

print(safe_variable("order"))   # order_
print(safe_variable("person"))  # person
```

## Common Pitfalls

### Symptom: SyntaxError on CREATE

**Cause:** Unescaped single quotes in the value.

```python
# Broken
g.query("CREATE (n:Quote {text: 'It's a test'})")   # SyntaxError

# Fixed: use parameters
g.connection.cypher("CREATE (n:Quote {text: $text})", {"text": "It's a test"})

# Or: escape manually (less preferred)
g.query("CREATE (n:Quote {text: 'It\\'s a test'})")
```

### Symptom: Relationship type with hyphens not found

**Cause:** Hyphens are not valid in unquoted Cypher identifiers. `CREATE (a)-[:has-friend]->(b)` is a syntax error at the hyphen.

**Fix:** Quote the type name with backticks, use underscores, or sanitize the type name:

```python
from graphqlite import sanitize_rel_type

# Broken
g.query("CREATE (a:Person {name: 'A'})-[:has-friend]->(b:Person {name: 'B'})")

# Fixed: quote the type with backticks
g.query("CREATE (a:Person {name: 'A'})-[:`has-friend`]->(b:Person {name: 'B'})")

# Fixed: use a sanitized type
rel_type = sanitize_rel_type("has-friend")  # has_friend
g.query(f"CREATE (a:Person {{name: 'A'}})-[:{rel_type}]->(b:Person {{name: 'B'}})")
```

## Best Practices

1. **Always use parameterized queries for user-supplied data.** This is the only safe approach for arbitrary values.
2. **Use the Graph API (`upsert_node`, `upsert_edge`) for CRUD operations.** It handles escaping automatically.
3. **Call `sanitize_rel_type()` for dynamic relationship types.** Sanitize any type name that comes from external input.
4. **Backtick-quote names that contain special characters.** This applies to property names, labels and relationship types that contain a space or a hyphen.
5. **Validate and strip control characters at ingestion time.** Do this if your data sources may contain nulls or other non-printable characters.
