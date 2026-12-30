/*
 * All Pairs Shortest Path Algorithm Implementation
 *
 * Uses Floyd-Warshall algorithm to compute shortest paths between all pairs.
 * O(V³) time complexity, O(V²) space complexity.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <float.h>

#include "executor/graph_algorithms.h"
#include "transform/sql_builder.h"
#include "executor/graph_algo_internal.h"

#define APSP_INF DBL_MAX

/*
 * Execute All Pairs Shortest Path using Floyd-Warshall algorithm.
 *
 * Returns distances between all reachable pairs of nodes.
 * Only includes pairs where a path exists (distance < infinity).
 */
graph_algo_result* execute_apsp(sqlite3 *db, csr_graph *cached)
{
    graph_algo_result *result = calloc(1, sizeof(graph_algo_result));
    if (!result) return NULL;

    CYPHER_DEBUG("Executing C-based All Pairs Shortest Path (Floyd-Warshall): cached=%s",
                 cached ? "yes" : "no");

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

    int n = graph->node_count;

    /* Guard against O(N^2) memory and O(N^3) compute */
    if (n > 5000) {
        char error[256];
        snprintf(error, sizeof(error),
                 "allPairsShortestPath: graph too large (%d nodes, limit 5000). "
                 "Use dijkstra() for specific source-target pairs.", n);
        result->success = false;
        result->error_message = strdup(error);
        if (should_free_graph) csr_graph_free(graph);
        return result;
    }

    /* Allocate the distance matrix: O(V²) space */
    double *dist = malloc(n * n * sizeof(double));
    if (!dist) {
        if (should_free_graph) csr_graph_free(graph);
        result->success = false;
        result->error_message = strdup("Memory allocation failed for distance matrix");
        return result;
    }

    /* Initialize distances */
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) {
            if (i == j) {
                dist[i * n + j] = 0.0;
            } else {
                dist[i * n + j] = APSP_INF;
            }
        }
    }

    /* Set direct edge distances to 1 (unweighted) */
    for (int i = 0; i < n; i++) {
        int start = graph->row_ptr[i];
        int end = graph->row_ptr[i + 1];
        for (int e = start; e < end; e++) {
            int j = graph->col_idx[e];
            dist[i * n + j] = 1.0;
        }
    }

    /* Floyd-Warshall main loop: O(V³) */
    for (int k = 0; k < n; k++) {
        for (int i = 0; i < n; i++) {
            double dist_ik = dist[i * n + k];
            if (dist_ik >= APSP_INF) continue;  /* Optimization: skip if no path to k */

            for (int j = 0; j < n; j++) {
                double dist_kj = dist[k * n + j];
                if (dist_kj >= APSP_INF) continue;  /* Optimization: skip if no path from k */

                double new_dist = dist_ik + dist_kj;
                if (new_dist < dist[i * n + j]) {
                    dist[i * n + j] = new_dist;
                }
            }
        }
    }

    CYPHER_DEBUG("Floyd-Warshall completed for %d nodes", n);

    /* Build JSON output */
    /* Estimate: each entry ~80 chars: {"source":"...","target":"...","distance":...} */
    dynamic_buffer json;
    dbuf_init(&json);
    dbuf_append_char(&json, '[');
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) {
            double d = dist[i * n + j];
            if (i == j || d >= APSP_INF) continue;  /* Skip self-loops and unreachable pairs */

            dbuf_appendf(&json, "%s{\"source\":%s,\"target\":%s,\"distance\":%.10g}",
                         dbuf_len(&json) > 1 ? "," : "",
                         csr_uid(graph, i), csr_uid(graph, j), d);
        }
    }
    dbuf_append_char(&json, ']');

    free(dist);
    if (should_free_graph) csr_graph_free(graph);

    result->success = true;
    result->json_result = dbuf_finish(&json);
    return result;
}
