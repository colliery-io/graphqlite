/*
 * graph_algo_knn.c
 *
 * K-Nearest Neighbors algorithm.
 * Finds the K most similar nodes to a given node using Jaccard similarity.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "executor/graph_algorithms.h"
#include "transform/sql_builder.h"

/* Compute intersection and union sizes of two sorted arrays */
static void compute_intersection_union(const int *a, int count_a, const int *b, int count_b,
                                        int *intersection, int *union_size) {
    int i = 0, j = 0;
    *intersection = 0;
    *union_size = 0;

    while (i < count_a && j < count_b) {
        if (a[i] < b[j]) {
            (*union_size)++;
            i++;
        } else if (a[i] > b[j]) {
            (*union_size)++;
            j++;
        } else {
            (*intersection)++;
            (*union_size)++;
            i++;
            j++;
        }
    }

    *union_size += (count_a - i) + (count_b - j);
}

/* Compute Jaccard similarity between two nodes using the pre-sorted
 * adjacency (perf review F4: no per-candidate malloc/sort). */
static double jaccard_similarity(const csr_graph *graph, const int *sorted, int node_a, int node_b) {
    int start_a = graph->row_ptr[node_a], count_a = graph->row_ptr[node_a + 1] - start_a;
    int start_b = graph->row_ptr[node_b], count_b = graph->row_ptr[node_b + 1] - start_b;

    if (count_a == 0 || count_b == 0 || !sorted) return 0.0;

    int intersection, union_size;
    compute_intersection_union(sorted + start_a, count_a, sorted + start_b, count_b,
                               &intersection, &union_size);

    if (union_size == 0) return 0.0;
    return (double)intersection / (double)union_size;
}

/* Structure for storing neighbor similarities */
typedef struct {
    int node_idx;
    double similarity;
} neighbor_sim;

/* Comparison function for sorting by similarity descending */
static int compare_neighbors(const void *a, const void *b) {
    neighbor_sim *na = (neighbor_sim *)a;
    neighbor_sim *nb = (neighbor_sim *)b;

    if (nb->similarity > na->similarity) return 1;
    if (nb->similarity < na->similarity) return -1;
    return 0;
}

graph_algo_result* execute_knn(sqlite3 *db, csr_graph *cached, const char *node_id, int k) {
    graph_algo_result *result = calloc(1, sizeof(graph_algo_result));
    if (!result) return NULL;

    if (!node_id || k <= 0) {
        result->success = false;
        result->error_message = strdup("KNN requires a node_id and k > 0");
        return result;
    }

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
        result->success = true;
        result->json_result = strdup("[]");
        return result;
    }

    /* Find the source node index (O(1) via the user-id hash) */
    int source_idx = csr_find_user_id(graph, node_id);

    if (source_idx < 0) {
        result->success = true;
        result->json_result = strdup("[]");
        if (should_free_graph) csr_graph_free(graph);
        return result;
    }

    /* Sort every adjacency list once. Each candidate is then a linear merge. */
    int *sorted = csr_sorted_col_idx(graph);

    /* Compute similarity to all other nodes */
    neighbor_sim *similarities = malloc((graph->node_count - 1) * sizeof(neighbor_sim));
    if (!similarities) {
        result->success = false;
        result->error_message = strdup("Out of memory");
        free(sorted);
        if (should_free_graph) csr_graph_free(graph);
        return result;
    }

    int sim_count = 0;
    for (int i = 0; i < graph->node_count; i++) {
        if (i == source_idx) continue;

        double sim = jaccard_similarity(graph, sorted, source_idx, i);

        /* Only include nodes with non-zero similarity */
        if (sim > 0.0) {
            similarities[sim_count].node_idx = i;
            similarities[sim_count].similarity = sim;
            sim_count++;
        }
    }

    free(sorted);

    /* Sort by similarity descending */
    if (sim_count > 0) {
        qsort(similarities, sim_count, sizeof(neighbor_sim), compare_neighbors);
    }

    /* Limit to k neighbors */
    int result_count = (sim_count < k) ? sim_count : k;

    /* Build JSON result */
    dynamic_buffer json;
    dbuf_init(&json);
    dbuf_append_char(&json, '[');
    for (int i = 0; i < result_count; i++) {
        dbuf_appendf(&json, "%s{\"neighbor\":%s,\"similarity\":%.6f,\"rank\":%d}",
                     i > 0 ? "," : "", csr_uid(graph, similarities[i].node_idx),
                     similarities[i].similarity, i + 1);
    }
    dbuf_append_char(&json, ']');

    result->json_result = dbuf_finish(&json);
    result->success = true;

    free(similarities);
    if (should_free_graph) csr_graph_free(graph);
    return result;
}
