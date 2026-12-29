/*
 * runtime/udf_helpers.h
 *    Public symbols for the cache-less helper UDFs that the transform /
 *    executor layer emits into generated SQL. Implementations live in
 *    src/backend/runtime/udf_helpers.c. Registration is in udf_register.c.
 */

#ifndef RUNTIME_UDF_HELPERS_H
#define RUNTIME_UDF_HELPERS_H

#include "graphqlite_sqlite.h"

/* Equality, containment, subscript, type strictness, bool coercion */
void gql_eq_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_subscript_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_in_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
/* Dynamic property lookup on a node/edge by runtime key (Graph7). */
void gql_node_prop_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_edge_prop_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
/* Static property access on a JSON value of unknown shape (Graph6). */
void gql_dyn_prop_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
/* Cypher-orderability min()/max() aggregates (step + final). */
void gql_min_step(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_min_final(sqlite3_context *ctx);
void gql_max_step(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_max_final(sqlite3_context *ctx);
void gql_to_bool_strict_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_to_integer_strict_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_to_float_strict_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_to_string_strict_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_bool_str_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_typetag_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_retag_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_json_elem_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_subscript_tag_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_map_get_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_bool_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);

/* T-0308: cross-type ordering comparison (returns null on type mismatch). */
void gql_order_cmp_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);

/* Order key + namespace/timezone extractors */
void gql_order_key_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_order_rank_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_fmt_offset_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_string_arg_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_labels_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_type_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_extract_ns_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_strip_tz_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_extract_tz_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);

/* Duration arithmetic + temporal +/- */
void gql_duration_from_total_ns_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_duration_in_days_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_duration_in_months_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_duration_in_seconds_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_duration_calendar_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_tz_offset_for_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_dyn_add_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_dyn_sub_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_dyn_mul_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_dyn_div_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);

/* Temporal value construction + parsing + reflection */
void gql_date_compose_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_time_compose_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_duration_compose_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_duration_parse_iso_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_temporal_field_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_duration_field_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_normalize_date_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_normalize_time_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_normalize_datetime_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_tcanon_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_temporal_diff_ns_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);

/* Regex + Cypher reflection */
void regexp_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void cypher_validate_func(sqlite3_context *context, int argc, sqlite3_value **argv);
/* GQLITE-T-0100: cypher_capabilities() -> JSON document describing the
 * extension version, Cypher dialect, feature flags and SQLite/JSON support. */
void cypher_capabilities_func(sqlite3_context *context, int argc, sqlite3_value **argv);

/* Percentile aggregates (M15). Register as aggregates with these
 * step+final pairs. percentileCont = linear interp, percentileDisc =
 * nearest-rank. The second argument is the percentile in [0,1]. */
void gql_percentile_cont_step(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_percentile_cont_final(sqlite3_context *ctx);
void gql_percentile_disc_step(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_percentile_disc_final(sqlite3_context *ctx);

/* JSON constructors that honor GQL_SUBTYPE_BOOLEAN (T-0304). */
void gql_list_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);
void gql_map_func(sqlite3_context *ctx, int argc, sqlite3_value **argv);

/* Cypher order of two lists given as JSON array texts: -1, 0, 1, or -2
 * when undefined (GQLITE-T-0548). */
int gql_compare_json_lists(sqlite3 *db, const char *a, const char *b);

#endif /* RUNTIME_UDF_HELPERS_H */
