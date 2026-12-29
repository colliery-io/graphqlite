/*
 * graph_algo_triangle.c
 *
 * Triangle Count Algorithm Implementation
 *
 * Counts the triangles of each node and computes local clustering coefficients.
 * A triangle is a set of 3 nodes that are all connected to each other.
 *
 * Algorithm: Node-iterator approach (treats graph as undirected)
 * For each node u:
 *   For each pair of neighbors (v, w) where v < w:
 *     If edge (v, w) exists, increment triangle count for u, v, and w
 *
 * Clustering coefficient for node u = 2 * triangles[u] / (degree[u] * (degree[u] - 1))
 *
 * Complexity: O(d_max * E) where d_max is max degree
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "executor/graph_algorithms.h"
#include "transform/sql_builder.h"

/* Check if edge exists between two nodes (undirected) */
static int edge_exists(csr_graph *graph, int u, int v) {
    /* Check outgoing edges from u */
    for (int i = graph->row_ptr[u]; i < graph->row_ptr[u + 1]; i++) {
        if (graph->col_idx[i] == v) return 1;
    }
    /* Check incoming edges to u (for undirected treatment) */
    for (int i = graph->in_row_ptr[u]; i < graph->in_row_ptr[u + 1]; i++) {
        if (graph->in_col_idx[i] == v) return 1;
    }
    return 0;
}

/* Distinct neighbors of a node in the undirected graph. A self-loop is not a
 * neighbor (GQLITE-T-0385: it was counted as a triangle) and parallel
 * edges count once. */
static int* get_neighbors(csr_graph *graph, int node, int *neighbor_count) {
    int out_count = graph->row_ptr[node + 1] - graph->row_ptr[node];
    int in_count = graph->in_row_ptr[node + 1] - graph->in_row_ptr[node];
    int max_neighbors = out_count + in_count;

    int *neighbors = malloc((max_neighbors > 0 ? max_neighbors : 1) * sizeof(int));
    if (!neighbors) {
        *neighbor_count = 0;
        return NULL;
    }

    int count = 0;
    for (int dir = 0; dir < 2; dir++) {
        const int *ptr = dir == 0 ? graph->row_ptr : graph->in_row_ptr;
        const int *idx = dir == 0 ? graph->col_idx : graph->in_col_idx;
        for (int i = ptr[node]; i < ptr[node + 1]; i++) {
            int neighbor = idx[i];
            if (neighbor == node) continue;
            int is_dup = 0;
            for (int j = 0; j < count; j++) {
                if (neighbors[j] == neighbor) {
                    is_dup = 1;
                    break;
                }
            }
            if (!is_dup) neighbors[count++] = neighbor;
        }
    }

    *neighbor_count = count;
    return neighbors;
}

graph_algo_result* execute_triangle_count(sqlite3 *db, csr_graph *cached) {
    graph_algo_result *result = malloc(sizeof(graph_algo_result));
    if (!result) return NULL;

    result->success = false;
    result->error_message = NULL;
    result->json_result = NULL;

    /* Use cached graph or load from SQLite */
    csr_graph *graph;
    bool should_free_graph = false;

    if (cached) {
        graph = cached;
    } else {
        graph = csr_graph_load(db);
        should_free_graph = true;
    }

    if (!graph) {
        /* Empty graph: return an empty result */
        result->success = true;
        result->json_result = strdup("[]");
        return result;
    }

    int n = graph->node_count;

    /* Handle empty graph */
    if (n == 0) {
        if (should_free_graph) csr_graph_free(graph);
        result->success = true;
        result->json_result = strdup("[]");
        return result;
    }

    /* Allocate triangle counts and degrees */
    int *triangles = calloc(n, sizeof(int));
    int *degrees = calloc(n, sizeof(int));

    if (!triangles || !degrees) {
        free(triangles);
        free(degrees);
        if (should_free_graph) csr_graph_free(graph);
        result->error_message = strdup("Failed to allocate memory");
        return result;
    }

    /* Calculate degrees (undirected) */
    for (int u = 0; u < n; u++) {
        int neighbor_count;
        int *neighbors = get_neighbors(graph, u, &neighbor_count);
        degrees[u] = neighbor_count;
        free(neighbors);
    }

    /* Count triangles using node-iterator algorithm */
    /* For each node u, check all pairs of neighbors (v, w) */
    for (int u = 0; u < n; u++) {
        int neighbor_count;
        int *neighbors = get_neighbors(graph, u, &neighbor_count);

        if (!neighbors) continue;

        /* For each pair of neighbors */
        for (int i = 0; i < neighbor_count; i++) {
            int v = neighbors[i];
            for (int j = i + 1; j < neighbor_count; j++) {
                int w = neighbors[j];

                /* Check if v and w are connected (forming a triangle) */
                if (edge_exists(graph, v, w)) {
                    /* Found triangle (u, v, w): count it for u only here. Each
                     * triangle will be counted once per participating node. */
                    triangles[u]++;
                }
            }
        }

        free(neighbors);
    }

    /* Build JSON result */
    dynamic_buffer json;
    dbuf_init(&json);
    dbuf_append_char(&json, '[');
    for (int i = 0; i < n; i++) {
        /* clustering = triangles / possible triangles, d*(d-1)/2 */
        int d = degrees[i];
        double clustering = d >= 2 ? (2.0 * triangles[i]) / (d * (d - 1)) : 0.0;
        dbuf_appendf(&json, "%s{\"node_id\":%d,\"user_id\":%s,\"triangles\":%d,\"clustering_coefficient\":%.6f}",
                     i > 0 ? "," : "", graph->node_ids[i], csr_uid(graph, i),
                     triangles[i], clustering);
    }
    dbuf_append_char(&json, ']');

    /* Cleanup */
    free(triangles);
    free(degrees);
    if (should_free_graph) csr_graph_free(graph);

    result->success = true;
    result->json_result = dbuf_finish(&json);
    return result;
}
