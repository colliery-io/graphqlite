#ifndef CYPHER_SCANNER_H
#define CYPHER_SCANNER_H

#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include "parser/cypher_tokens.h"

/* Forward declaration for scanner handle */
typedef void* cypher_scanner_t;

/* Token types that the scanner can produce */
typedef enum CypherTokenType {
    CYPHER_TOKEN_EOF = 0,          /* End of input */
    CYPHER_TOKEN_INTEGER,          /* 123, 0x1F, 077 */
    CYPHER_TOKEN_DECIMAL,          /* 123.45, 1.23E-4 */
    CYPHER_TOKEN_STRING,           /* "hello" or 'world' */
    CYPHER_TOKEN_IDENTIFIER,       /* variable_name */
    CYPHER_TOKEN_PARAMETER,        /* $param */
    CYPHER_TOKEN_BQIDENT,          /* `quoted identifier` */
    CYPHER_TOKEN_OPERATOR,         /* +, -, * and so on */
    CYPHER_TOKEN_CHAR,             /* Single character tokens such as ( and ) */
    
    /* Multi-character operators */
    CYPHER_TOKEN_NOT_EQ,           /* != or <> */
    CYPHER_TOKEN_LT_EQ,            /* <= */
    CYPHER_TOKEN_GT_EQ,            /* >= */
    CYPHER_TOKEN_DOT_DOT,          /* .. */
    CYPHER_TOKEN_TYPECAST,         /* :: */
    CYPHER_TOKEN_PLUS_EQ,          /* += */
    CYPHER_TOKEN_REGEX_MATCH,      /* =~ */

    /* Keywords. They will be mapped from our keyword system */
    CYPHER_TOKEN_KEYWORD           /* Any keyword from our keyword table */
} CypherTokenType;

/* Token value union */
typedef union CypherTokenValue {
    int64_t integer;               /* For integer tokens */
    double decimal;                /* For decimal tokens */
    char *string;                  /* For strings, identifiers, operators */
    char character;                /* For single character tokens */
} CypherTokenValue;

/* Complete token structure */
typedef struct CypherToken {
    CypherTokenType type;          /* Token type */
    CypherTokenValue value;        /* Token value */
    int token_id;                  /* Bison token ID (for keywords) */
    int line;                      /* Line number */
    int column;                    /* Column number */
    const char *text;              /* Original text (for debugging) */
} CypherToken;

/* Scanner error information */
typedef struct CypherScannerError {
    int line;
    int column;
    char *message;
} CypherScannerError;

/* Scanner state: holds Flex reentrant handle and per-scan mutable state */
typedef struct CypherScannerState {
    void *flex_scanner;            /* Flex reentrant yyscan_t handle */
    void *flex_buffer;             /* YY_BUFFER_STATE from yy_scan_string */
    const char *input_string;      /* Input string */
    CypherScannerError last_error; /* Last error encountered */
    bool has_error;                /* Error flag */
    /* Per-scan state (no globals, which enables concurrent parsing) */
    int current_line;
    int current_column;
    CypherToken current_token;
    /* 2^63 is in range only as the operand of a unary minus
     * (`-9223372036854775808`, Literals2-4 [8]). The scanner gives it as
     * INT64_MIN and counts it here. The unary-minus rule takes one off. One
     * left at the end of the parse is an IntegerOverflow. */
    int int_min_pending;
    int int_min_line;
    int int_min_column;
    char int_min_text[64];
} CypherScannerState;

/* Function prototypes */

/* Scanner lifecycle */
CypherScannerState* cypher_scanner_create(void);
void cypher_scanner_destroy(CypherScannerState *state);

/* Input setup */
int cypher_scanner_set_input_string(CypherScannerState *state, const char *input);
int cypher_scanner_reserve_states(void *yyscanner, size_t len);

/* Token retrieval */
CypherToken cypher_scanner_next_token(CypherScannerState *state);

/* Error handling */
bool cypher_scanner_has_error(const CypherScannerState *state);
const CypherScannerError* cypher_scanner_get_error(const CypherScannerState *state);
void cypher_scanner_clear_error(CypherScannerState *state);

/* Utility functions */
const char* cypher_token_type_name(CypherTokenType type);
void cypher_token_free(CypherToken *token);

/* Internal function to get current token (used by API) */
CypherToken cypher_scanner_get_current_token(const CypherScannerState *state);

#endif /* CYPHER_SCANNER_H */