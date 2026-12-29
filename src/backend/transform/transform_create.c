/*
 * CREATE clause transformation
 * Converts CREATE patterns into SQL INSERT queries
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "transform/cypher_transform.h"
#include "transform/transform_helpers.h"
#include "transform/sql_builder.h"
#include "parser/cypher_debug.h"

/* Forward declarations */
static int transform_create_pattern(cypher_transform_context *ctx, ast_node *pattern);
static int generate_node_create(cypher_transform_context *ctx, cypher_node_pattern *node);
static int generate_relationship_create(cypher_transform_context *ctx, cypher_rel_pattern *rel,
                                       cypher_node_pattern *source_node, cypher_node_pattern *target_node);

/* Transform a CREATE clause into SQL */
int transform_create_clause(cypher_transform_context *ctx, cypher_create *create)
{
    CYPHER_DEBUG("Transforming CREATE clause");
    
    if (!ctx || !create) {
        return -1;
    }
    
    /* Mark this as a write query */
    if (ctx->query_type == QUERY_TYPE_UNKNOWN) {
        ctx->query_type = QUERY_TYPE_WRITE;
    } else if (ctx->query_type == QUERY_TYPE_READ) {
        ctx->query_type = QUERY_TYPE_MIXED;
    }
    
    /* Process each pattern in the CREATE */
    for (int i = 0; i < create->pattern->count; i++) {
        ast_node *pattern = create->pattern->items[i];
        
        if (pattern->type != AST_NODE_PATH) {
            ctx->has_error = true;
            ctx->error_message = strdup("Invalid pattern type in CREATE");
            return -1;
        }
        
        if (transform_create_pattern(ctx, pattern) < 0) {
            return -1;
        }
    }
    
    return 0;
}

/* Transform a single CREATE pattern (path) */
static int transform_create_pattern(cypher_transform_context *ctx, ast_node *pattern)
{
    cypher_path *path = (cypher_path*)pattern;
    
    CYPHER_DEBUG("Transforming CREATE path with %d elements", path->elements->count);
    
    /* Process each element in the path */
    for (int i = 0; i < path->elements->count; i++) {
        ast_node *element = path->elements->items[i];
        
        if (element->type == AST_NODE_NODE_PATTERN) {
            cypher_node_pattern *node = (cypher_node_pattern*)element;
            
            if (generate_node_create(ctx, node) < 0) {
                return -1;
            }
            
        } else if (element->type == AST_NODE_REL_PATTERN) {
            /* Handle relationship creation, which needs source and target
             * nodes */
            if (i == 0 || i >= path->elements->count - 1) {
                ctx->has_error = true;
                ctx->error_message = strdup("Relationship must be between two nodes");
                return -1;
            }
            
            ast_node *prev_element = path->elements->items[i - 1];
            ast_node *next_element = path->elements->items[i + 1];
            
            if (prev_element->type != AST_NODE_NODE_PATTERN || next_element->type != AST_NODE_NODE_PATTERN) {
                ctx->has_error = true;
                ctx->error_message = strdup("Relationship must connect node patterns");
                return -1;
            }
            
            cypher_rel_pattern *rel = (cypher_rel_pattern*)element;
            cypher_node_pattern *source_node = (cypher_node_pattern*)prev_element;
            cypher_node_pattern *target_node = (cypher_node_pattern*)next_element;
            
            if (generate_relationship_create(ctx, rel, source_node, target_node) < 0) {
                return -1;
            }
        }
    }
    
    return 0;
}

/* Generate SQL for creating a node */
static int generate_node_create(cypher_transform_context *ctx, cypher_node_pattern *node)
{
    const char *first_label = has_labels(node) ? get_label_string(node->labels->items[0]) : NULL;
    CYPHER_DEBUG("Generating CREATE for node %s (labels: %s, count: %d)",
                 node->variable ? node->variable : "<anonymous>",
                 first_label ? first_label : "<no label>",
                 node->labels ? node->labels->count : 0);

    /* Start a new statement if needed (I-0039 migration). */
    if (!dbuf_is_empty(&ctx->unified_builder->raw_output)) {
        sql_raw(ctx->unified_builder, "; ");
    }

    /* Insert into nodes table */
    sql_raw(ctx->unified_builder, "INSERT INTO nodes DEFAULT VALUES");

    /* If we need to track the node ID for labels or properties */
    if (has_labels(node) || node->properties || node->variable) {
        sql_raw(ctx->unified_builder, "; ");

        /* Get the last inserted node ID */
        /* A real implementation would need to handle this better, possibly with
         * a RETURNING clause or last_insert_rowid() */

        /* Insert each label */
        if (has_labels(node)) {
            for (int i = 0; i < node->labels->count; i++) {
                const char *label = get_label_string(node->labels->items[i]);
                if (label) {
                    if (i > 0) sql_raw(ctx->unified_builder, "; ");
                    {
                        char *_e_lbl = escape_sql_string(label);
                        if (!_e_lbl) _e_lbl = strdup(label ? label : "");
                        sql_raw(ctx->unified_builder,
                            "INSERT INTO node_labels (node_id, label) VALUES (last_insert_rowid(), '%s')",
                            _e_lbl);
                        free(_e_lbl);
                    }
                }
            }
        }
        
        if (node->properties) {
            /* TODO: Handle property creation */
            /* This would involve parsing the property map and creating
             * appropriate entries in the properties table */
            CYPHER_DEBUG("Property creation not yet implemented");
        }
        
        if (node->variable) {
            /* Register the variable for later use */
            /* A real implementation would need to track the created node ID */
            /* Register in unified system */
            transform_var_register_node(ctx->var_ctx, node->variable, "last_insert_rowid()", NULL);
        }
    }
    
    return 0;
}

/* Generate SQL for creating a relationship */
static int generate_relationship_create(cypher_transform_context *ctx, cypher_rel_pattern *rel, 
                                       cypher_node_pattern *source_node, cypher_node_pattern *target_node)
{
    CYPHER_DEBUG("Generating CREATE for relationship %s between nodes %s and %s", 
                 rel->type ? rel->type : "<no type>",
                 source_node->variable ? source_node->variable : "<anonymous>",
                 target_node->variable ? target_node->variable : "<anonymous>");
    
    /* We need to know the IDs of the source and target nodes */
    /* For now, assume they were just created and use last_insert_rowid() approach */
    /* A more sophisticated implementation would track created node IDs
     * properly */
    
    /* Start a new statement */
    sql_raw(ctx->unified_builder, "; ");
    
    /* Create temporary variables for source and target node IDs */
    /* This is a simplified approach. A real implementation would need better ID
     * tracking. */
    char source_var[64], target_var[64];
    
    if (source_node->variable) {
        snprintf(source_var, sizeof(source_var), "@%s_id", source_node->variable);
    } else {
        snprintf(source_var, sizeof(source_var), "@source_id");
    }
    
    if (target_node->variable) {
        snprintf(target_var, sizeof(target_var), "@%s_id", target_node->variable);
    } else {
        snprintf(target_var, sizeof(target_var), "@target_id");
    }
    
    /* For a simple implementation, assume the nodes were just created in sequence */
    /* This needs improvement for real-world usage */
    
    /* Insert into edges table */
    sql_raw(ctx->unified_builder, "INSERT INTO edges (source_id, target_id, type) VALUES (");
    
    /* Handle direction: if there is only a left arrow, reverse source/target */
    if (rel->left_arrow && !rel->right_arrow) {
        /* <-[:TYPE]- means target -> source */
        sql_raw(ctx->unified_builder, "(SELECT id FROM nodes WHERE rowid = last_insert_rowid() - 1), ");
        sql_raw(ctx->unified_builder, "(SELECT id FROM nodes WHERE rowid = last_insert_rowid()), ");
    } else {
        /* -[:TYPE]-> or -[:TYPE]- (forward or undirected, treat as forward) */
        sql_raw(ctx->unified_builder, "(SELECT id FROM nodes WHERE rowid = last_insert_rowid()), ");
        sql_raw(ctx->unified_builder, "(SELECT id FROM nodes WHERE rowid = last_insert_rowid() - 1), ");
    }
    
    /* Add relationship type */
    if (rel->type) {
        char *_e_t = escape_sql_string(rel->type);
        if (!_e_t) _e_t = strdup(rel->type);
        sql_raw(ctx->unified_builder, "'%s'", _e_t);
        free(_e_t);
    } else {
        sql_raw(ctx->unified_builder, "''"); /* Empty string for no type */
    }
    
    sql_raw(ctx->unified_builder, ")");
    
    /* Register relationship variable if present */
    if (rel->variable) {
        /* Register in unified system */
        transform_var_register_edge(ctx->var_ctx, rel->variable, "last_insert_rowid()", rel->type);
    }
    
    /* TODO: Handle relationship properties */
    if (rel->properties) {
        CYPHER_DEBUG("Relationship property creation not yet implemented");
    }
    
    return 0;
}