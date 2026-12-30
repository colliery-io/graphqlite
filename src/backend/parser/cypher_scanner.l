%{
/*
 * Cypher Lexical Scanner for GraphQLite
 * Based on OpenCypher specification and AGE scanner
 * Reentrant: no global state. This enables concurrent parsing from multiple threads.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <limits.h>
#include <stdbool.h>

#include "parser/cypher_scanner.h"
#include "parser/cypher_keywords.h"
#include "parser/cypher_tokens.h"

/* Forward declarations. They take state (yyextra) for reentrant operation */
static void prepare_token(CypherScannerState *state, CypherTokenType type, const char *text);
static void prepare_string_token(CypherScannerState *state, CypherTokenType type, const char *text, const char *value);
static void prepare_integer_token(CypherScannerState *state, const char *text);
static void prepare_decimal_token(CypherScannerState *state, const char *text);
static void scanner_error(CypherScannerState *state, const char *message, int token_len);
static char* unescape_string(const char *escaped_str, int length);
#include "gql_thread_local.h"
extern GQL_THREAD_LOCAL bool g_invalid_unicode_in_string;

/* Update location tracking. yyextra is CypherScannerState* in reentrant mode */
#define YY_USER_ACTION \
    yyextra->current_column += yyleng;

/* Token preparation macros. yyextra is the scanner state */
#define RETURN_TOKEN(type) do { \
    prepare_token(yyextra, type, yytext); \
    return (int)type; \
} while(0)

#define RETURN_STRING_TOKEN(type, value) do { \
    prepare_string_token(yyextra, type, yytext, value); \
    return (int)type; \
} while(0)

%}

%option 8bit
%option never-interactive
%option noyywrap
%option nounistd
%option warn
%option nodefault

/* Reentrant: no global state. This enables concurrent parsing */
%option reentrant
%option extra-type="CypherScannerState *"

/* Remove unused functions to avoid warnings */
%option noinput
%option nounput

/* Exclusive start condition for block comments */
%x BLOCK_COMMENT

/* Define character classes */
digit       [0-9]
hexdigit    [0-9A-Fa-f]
letter      [A-Za-z_]
alnum       [A-Za-z0-9_]

/* Whitespace: a basic set for now */
whitespace  [ \t\r\n]+

/* Numbers */
integer     {digit}+
hexint      0[xX]{hexdigit}+
octint      0[oO][0-7]+
decimal     {digit}+\.{digit}+([eE][+-]?{digit}+)?|\.{digit}+([eE][+-]?{digit}+)?|{digit}+[eE][+-]?{digit}+

/* Identifiers */
identifier  {letter}{alnum}*

/* String literals */
string      \"([^\"\\]|\\.)*\"
sstring     '([^'\\]|\\.)*'

/* Operators */
not_eq      (!=|<>)
lt_eq       <=
gt_eq       >=
dot_dot     \.\.
typecast    ::
plus_eq     \+=
regex_match =~

/* Single-line comments */
comment     "//"[^\n\r]*


/* Multi-character operators that need special handling */
/* Note: < and > are handled as individual chars for relationship arrows */
/* Note: `-` is handled as an individual char for bare relationship patterns (-->, <--, --) */
operator    [+*/%^=!&|~]+

%%

{whitespace}    {
                    /* Count newlines for line tracking. After the last
                     * newline the column is 1 plus the characters that
                     * follow it in this match. (They were dropped, so a
                     * token on an indented line had a wrong column.) */
                    for (int i = 0; i < (int)yyleng; i++) {
                        if (yytext[i] == '\n') {
                            yyextra->current_line++;
                            yyextra->current_column = 1 + ((int)yyleng - i - 1);
                        }
                    }
                    /* Skip whitespace and return the next token */
                    continue;
                }

{comment}       {
                    /* Skip line comments */
                    continue;
                }

"/*"            {
                    /* Start of block comment */
                    BEGIN(BLOCK_COMMENT);
                }

<BLOCK_COMMENT>"*/" {
                    /* End of block comment */
                    BEGIN(INITIAL);
                }

<BLOCK_COMMENT>\n {
                    /* Count newlines in block comments */
                    yyextra->current_line++;
                    yyextra->current_column = 1;
                }

<BLOCK_COMMENT>.  {
                    /* Consume any character in block comment */
                }

{not_eq}        { RETURN_TOKEN(CYPHER_TOKEN_NOT_EQ); }
{lt_eq}         { RETURN_TOKEN(CYPHER_TOKEN_LT_EQ); }
{gt_eq}         { RETURN_TOKEN(CYPHER_TOKEN_GT_EQ); }
{dot_dot}       { RETURN_TOKEN(CYPHER_TOKEN_DOT_DOT); }
{typecast}      { RETURN_TOKEN(CYPHER_TOKEN_TYPECAST); }
{plus_eq}       { RETURN_TOKEN(CYPHER_TOKEN_PLUS_EQ); }
{regex_match}   { RETURN_TOKEN(CYPHER_TOKEN_REGEX_MATCH); }

{hexint}        { prepare_integer_token(yyextra, yytext); return CYPHER_TOKEN_INTEGER; }
{octint}        { prepare_integer_token(yyextra, yytext); return CYPHER_TOKEN_INTEGER; }
{integer}       { prepare_integer_token(yyextra, yytext); return CYPHER_TOKEN_INTEGER; }
{decimal}       { prepare_decimal_token(yyextra, yytext); return CYPHER_TOKEN_DECIMAL; }
{decimal}[fFdD] {
    /* A float with a type suffix, as Neo4j takes it: 1.0f, 2.5d
     * (GQLITE-T-0518). strtod stops at the suffix. */
    prepare_decimal_token(yyextra, yytext);
    return CYPHER_TOKEN_DECIMAL;
}
{digit}+\./[^.] {
    /* '5.' as a decimal when NOT immediately followed by another dot
     * (flex trailing context: `/[^.]`). Prevents '1..2' from tokenizing
     * as DECIMAL('1.') + DECIMAL('.2'). The non-dot trailing char is
     * already excluded from yyleng under flex's trailing-context rule. */
    prepare_decimal_token(yyextra, yytext);
    return CYPHER_TOKEN_DECIMAL;
}
{digit}{alnum}*/[ \t]*":"[^:] {
    /* A map key that starts with a digit (`{1B2c: 1}`, Literals8 [19]) is
     * unexpected syntax, not a number. */
    char msg[160];
    snprintf(msg, sizeof(msg), "SyntaxError: UnexpectedSyntax: '%.100s' cannot start a map key", yytext);
    scanner_error(yyextra, msg, yyleng);
    prepare_token(yyextra, CYPHER_TOKEN_EOF, "");
    return CYPHER_TOKEN_EOF;
}
{digit}{alnum}+ {
    /* A number run into letters (`123abc`, `0x`, `0x1j`): longer than any
     * valid number literal at this position, so flex picks it only then. */
    char msg[160];
    snprintf(msg, sizeof(msg), "SyntaxError: InvalidNumberLiteral: '%.100s' is not a number", yytext);
    scanner_error(yyextra, msg, yyleng);
    prepare_token(yyextra, CYPHER_TOKEN_EOF, "");
    return CYPHER_TOKEN_EOF;
}

{string}        {
                    /* Remove quotes and handle escapes */
                    int len = yyleng - 2; /* Remove quotes */
                    char *unescaped = unescape_string(yytext + 1, len);
                    if (!unescaped) {
                        scanner_error(yyextra, "Out of memory processing string literal", yyleng);
                        return CYPHER_TOKEN_EOF;
                    }
                    if (g_invalid_unicode_in_string) {
                        scanner_error(yyextra,
                            "SyntaxError: InvalidUnicodeLiteral: invalid \\u escape in string literal",
                            yyleng);
                    }
                    
                    prepare_string_token(yyextra, CYPHER_TOKEN_STRING, yytext, unescaped);
                    free(unescaped);
                    return CYPHER_TOKEN_STRING;
                }

{sstring}       {
                    /* Same as double-quoted strings with escape processing */
                    int len = yyleng - 2;
                    char *unescaped = unescape_string(yytext + 1, len);
                    if (!unescaped) {
                        scanner_error(yyextra, "Out of memory processing string literal", yyleng);
                        return CYPHER_TOKEN_EOF;
                    }
                    if (g_invalid_unicode_in_string) {
                        scanner_error(yyextra,
                            "SyntaxError: InvalidUnicodeLiteral: invalid \\u escape in string literal",
                            yyleng);
                    }
                    
                    prepare_string_token(yyextra, CYPHER_TOKEN_STRING, yytext, unescaped);
                    free(unescaped);
                    return CYPHER_TOKEN_STRING;
                }

\$[A-Za-z_][A-Za-z0-9_]* {
                    /* Named parameters: $name, $param1 */
                    prepare_string_token(yyextra, CYPHER_TOKEN_PARAMETER, yytext, yytext + 1);
                    return CYPHER_TOKEN_PARAMETER;
                }

\$[0-9]+        {
                    /* Numeric parameters: $0, $1, $2, ... */
                    prepare_string_token(yyextra, CYPHER_TOKEN_PARAMETER, yytext, yytext + 1);
                    return CYPHER_TOKEN_PARAMETER;
                }

\$\{[A-Za-z_][A-Za-z0-9_]*\} {
                    /* Braced parameters: ${name}, ${param1} */
                    /* Extract name without ${ and } */
                    int len = yyleng - 3; /* Remove ${ and } */
                    char *value = malloc(len + 1);
                    if (value) {
                        strncpy(value, yytext + 2, len);
                        value[len] = '\0';
                        prepare_string_token(yyextra, CYPHER_TOKEN_PARAMETER, yytext, value);
                        free(value);
                    }
                    return CYPHER_TOKEN_PARAMETER;
                }

`([^`]|``)*`    {
                    /* Backtick-quoted identifiers. `` inside is one
                     * backtick (GQLITE-T-0396). */
                    int len = yyleng - 2;
                    char *value = malloc(len + 1);
                    if (!value) {
                        scanner_error(yyextra, "Out of memory", yyleng);
                        return CYPHER_TOKEN_EOF;
                    }

                    int o = 0;
                    for (int i = 1; i <= len; i++) {
                        value[o++] = yytext[i];
                        if (yytext[i] == '`') i++;
                    }
                    value[o] = '\0';

                    prepare_string_token(yyextra, CYPHER_TOKEN_BQIDENT, yytext, value);
                    free(value);
                    return CYPHER_TOKEN_BQIDENT;
                }

{identifier}    {
                    /* Check if this is a reserved keyword */
                    const CypherKeywordToken *kw = cypher_keyword_lookup_full(yytext);
                    if (kw && kw->category == RESERVED_KEYWORD) {
                        /* Only reserved keywords are treated as keywords */
                        prepare_string_token(yyextra, CYPHER_TOKEN_KEYWORD, yytext, yytext);
                        yyextra->current_token.token_id = kw->token;
                        return CYPHER_TOKEN_KEYWORD;
                    } else {
                        /* Unreserved keywords and non-keywords are identifiers */
                        prepare_string_token(yyextra, CYPHER_TOKEN_IDENTIFIER, yytext, yytext);
                        return CYPHER_TOKEN_IDENTIFIER;
                    }
                }

{operator}      { prepare_string_token(yyextra, CYPHER_TOKEN_OPERATOR, yytext, yytext); return CYPHER_TOKEN_OPERATOR; }

:               { prepare_token(yyextra, CYPHER_TOKEN_CHAR, yytext); return CYPHER_TOKEN_CHAR; }
[(){}[\],;.<>\-]  { prepare_token(yyextra, CYPHER_TOKEN_CHAR, yytext); return CYPHER_TOKEN_CHAR; }

<<EOF>>         { prepare_token(yyextra, CYPHER_TOKEN_EOF, ""); return CYPHER_TOKEN_EOF; }

.               {
                    char msg[100];
                    unsigned char c0 = (unsigned char)yytext[0];
                    if (c0 >= 0x80)   /* a byte of a non-ASCII character: name the byte only */
                        snprintf(msg, sizeof(msg), "SyntaxError: InvalidUnicodeCharacter: unexpected character (byte 0x%02x)", c0);
                    else
                        snprintf(msg, sizeof(msg), "SyntaxError: UnexpectedSyntax: unexpected character '%c' (0x%02x)",
                                 yytext[0], c0);
                    scanner_error(yyextra, msg, yyleng);
                    prepare_token(yyextra, CYPHER_TOKEN_EOF, "");
                    return CYPHER_TOKEN_EOF;
                }

%%

/* Size the state buffer of flex for an input of `len` bytes. The rules with
 * trailing context make flex save one state for each character of a match, in
 * a buffer that it allocates for 16 KB and does not grow. A longer string,
 * comment or name wrote past its end (GQLITE-T-0572). Returns 0, or -1 with no
 * memory. */
int cypher_scanner_reserve_states(void *yyscanner, size_t len)
{
    struct yyguts_t *yyg = (struct yyguts_t *)yyscanner;
    yy_state_type *buf = yyalloc((len + 16) * sizeof(yy_state_type), yyscanner);
    if (!buf) return -1;
    yyfree(yyg->yy_state_buf, yyscanner);
    yyg->yy_state_buf = buf;
    return 0;
}

/* Helper functions. All take state for reentrant operation */

static void prepare_token(CypherScannerState *state, CypherTokenType type, const char *text)
{
    state->current_token.type = type;
    state->current_token.token_id = 0;
    state->current_token.line = state->current_line;
    state->current_token.column = state->current_column - (int)strlen(text);
    state->current_token.text = strdup(text ? text : "");
    
    /* Initialize value based on type */
    switch (type) {
        case CYPHER_TOKEN_CHAR:
            state->current_token.value.character = text[0];
            break;
        default:
            state->current_token.value.string = NULL;
            break;
    }
}

static void prepare_string_token(CypherScannerState *state, CypherTokenType type, const char *text, const char *value)
{
    prepare_token(state, type, text);
    state->current_token.value.string = strdup(value ? value : "");
}

static void prepare_integer_token(CypherScannerState *state, const char *text)
{
    prepare_token(state, CYPHER_TOKEN_INTEGER, text);

    /* Parse integer with proper base detection.
     * strtoll sets errno=ERANGE on overflow and clamps to LLONG_MIN/MAX.
     * Surface that as SyntaxError: IntegerOverflow. */
    errno = 0;
    long long parsed;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        parsed = strtoll(text, NULL, 16);
    } else if (text[0] == '0' && (text[1] == 'o' || text[1] == 'O')) {
        parsed = strtoll(text + 2, NULL, 8);
    } else if (text[0] == '0' && strlen(text) > 1) {
        parsed = strtoll(text, NULL, 8);
    } else {
        parsed = strtoll(text, NULL, 10);
    }
    if (errno == ERANGE) {
        /* Magnitude 2^63: INT64_MIN when a unary minus takes it. */
        errno = 0;
        unsigned long long mag;
        if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) mag = strtoull(text, NULL, 16);
        else if (text[0] == '0' && (text[1] == 'o' || text[1] == 'O')) mag = strtoull(text + 2, NULL, 8);
        else if (text[0] == '0' && strlen(text) > 1) mag = strtoull(text, NULL, 8);
        else mag = strtoull(text, NULL, 10);
        if (errno == 0 && mag == 9223372036854775808ULL) {
            state->int_min_pending++;
            state->int_min_line = state->current_line;
            state->int_min_column = state->current_column - (int)strlen(text);
            snprintf(state->int_min_text, sizeof(state->int_min_text), "%s", text);
            state->current_token.value.integer = LLONG_MIN;
            return;
        }
        errno = ERANGE;
    }
    if (errno == ERANGE) {
        char buf[160];
        snprintf(buf, sizeof(buf),
                 "SyntaxError: IntegerOverflow: integer literal '%s' is out of range",
                 text);
        scanner_error(state, buf, (int)strlen(text));
    }
    state->current_token.value.integer = parsed;
}

static void prepare_decimal_token(CypherScannerState *state, const char *text)
{
    prepare_token(state, CYPHER_TOKEN_DECIMAL, text);
    state->current_token.value.decimal = strtod(text, NULL);
    if (isinf(state->current_token.value.decimal)) {
        char buf[160];
        snprintf(buf, sizeof(buf),
                 "SyntaxError: FloatingPointOverflow: float literal '%.100s' is out of range", text);
        scanner_error(state, buf, (int)strlen(text));
    }
}

/* Record a scanner error at the start of the offending token. YY_USER_ACTION
 * has already advanced current_column past the token, so subtract its length
 * to report the same 1-based column Bison's syntax errors report (issue #16). */
static void scanner_error(CypherScannerState *state, const char *message, int token_len)
{
    if (state) {
        int column = state->current_column - token_len;
        state->has_error = true;
        state->last_error.line = state->current_line;
        state->last_error.column = column > 0 ? column : 1;
        
        /* Free previous error message if any */
        if (state->last_error.message) {
            free(state->last_error.message);
        }
        
        state->last_error.message = strdup(message);
    }
}

/* Function to get the current prepared token */
CypherToken cypher_scanner_get_current_token(const CypherScannerState *state)
{
    return state ? state->current_token : (CypherToken){0};
}

/* Process escape sequences in string literals */
/* Set by unescape_string to flag an InvalidUnicodeLiteral so the caller
 * can route a specific scanner_error. One per thread: two connections can
 * parse at the same time (a data race found by `make concurrency-tsan`,
 * GQLITE-T-0528). (Declared `extern` at top of file so the earlier callers
 * can read it.) */
GQL_THREAD_LOCAL bool g_invalid_unicode_in_string = false;

static char* unescape_string(const char *escaped_str, int length)
{
    g_invalid_unicode_in_string = false;
    char *result = malloc(length + 1); /* Worst case: no escapes */
    if (!result) {
        return NULL;
    }
    
    int i = 0, j = 0;
    while (i < length) {
        if (escaped_str[i] == '\\' && i + 1 < length) {
            char next = escaped_str[i + 1];
            switch (next) {
                case 't':
                    result[j++] = '\t';
                    i += 2;
                    break;
                case 'b':
                    result[j++] = '\b';
                    i += 2;
                    break;
                case 'n':
                    result[j++] = '\n';
                    i += 2;
                    break;
                case 'r':
                    result[j++] = '\r';
                    i += 2;
                    break;
                case 'f':
                    result[j++] = '\f';
                    i += 2;
                    break;
                case '\'':
                    result[j++] = '\'';
                    i += 2;
                    break;
                case '"':
                    result[j++] = '"';
                    i += 2;
                    break;
                case '\\':
                    result[j++] = '\\';
                    i += 2;
                    break;
                case 'u':
                    /* Unicode escape sequence \uxxxx */
                    if (i + 5 < length) {
                        char hex_chars[5];
                        bool valid_hex = true;
                        
                        /* Extract 4 hex digits */
                        for (int k = 0; k < 4; k++) {
                            char c = escaped_str[i + 2 + k];
                            if (!((c >= '0' && c <= '9') || 
                                  (c >= 'A' && c <= 'F') || 
                                  (c >= 'a' && c <= 'f'))) {
                                valid_hex = false;
                                break;
                            }
                            hex_chars[k] = c;
                        }
                        hex_chars[4] = '\0';
                        
                        if (valid_hex) {
                            /* Convert hex to unicode code point */
                            unsigned int codepoint = strtoul(hex_chars, NULL, 16);
                            
                            /* Convert to UTF-8 (simplified for basic ASCII range) */
                            if (codepoint <= 0x7F) {
                                /* ASCII range */
                                result[j++] = (char)codepoint;
                            } else if (codepoint <= 0x7FF) {
                                /* 2-byte UTF-8 */
                                result[j++] = (char)(0xC0 | (codepoint >> 6));
                                result[j++] = (char)(0x80 | (codepoint & 0x3F));
                            } else {
                                /* 3-byte UTF-8 for Basic Multilingual Plane */
                                result[j++] = (char)(0xE0 | (codepoint >> 12));
                                result[j++] = (char)(0x80 | ((codepoint >> 6) & 0x3F));
                                result[j++] = (char)(0x80 | (codepoint & 0x3F));
                            }
                            i += 6; /* Skip \uxxxx */
                        } else {
                            /* Invalid unicode escape: set the flag for the
                             * caller and fall through. Treat it as literal
                             * so that the token still has coherent state. */
                            g_invalid_unicode_in_string = true;
                            result[j++] = escaped_str[i++];
                        }
                    } else {
                        /* Incomplete unicode escape: set the flag and treat it as literal. */
                        g_invalid_unicode_in_string = true;
                        result[j++] = escaped_str[i++];
                    }
                    break;
                default:
                    /* Unknown escape sequence: treat it as literal */
                    result[j++] = escaped_str[i++];
                    break;
            }
        } else {
            /* Regular character */
            result[j++] = escaped_str[i++];
        }
    }
    
    result[j] = '\0';
    return result;
}