/**
 * @file BidDijkstra.hpp
 * @brief Reusable Bidirectional Dijkstra shortest-path engine for static CSR graphs.
 * @details Supports undirected, directed, and mixed graphs with non-negative
 *          edge weights, parallel edges, and self-loops. Reuses all internal
 *          frontier buffers across queries in O(1) via generation tokens and
 *          builds a compact transpose CSR only when directed edges are present.
 */

#ifndef BID_DIJKSTRA_HPP
#define BID_DIJKSTRA_HPP

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include "Graph.hpp"

// ============================================================================
// Bidirectional Dijkstra Shortest-Path Engine
// ============================================================================

/**
 * @class BidirectionalDijkstraEngine
 * @brief High-performance reusable Bidirectional Dijkstra engine bound to a @ref Graph.
 * @details Expands the smaller active frontier at each iteration and supports
 *          dynamic zero-cost edges (@p bridges), edge blocking (@p ditchs), and
 *          optional heuristic hop limits (@p maxHops) without mutating the
 *          underlying immutable CSR graph.
 * @note Requires non-negative edge weights. Graphs containing negative weights
 *       are rejected upon construction.
 */
class BidirectionalDijkstraEngine {
 private:
  using Pfi = std::pair<float, int>;          ///< Min-heap entry: {distance, vertexId}.

  std::shared_ptr<const Graph> graph;         ///< Shared ownership of the target CSR graph.
  bool useTranspose = false;                  ///< True if a transpose CSR is used for backward search.

  // --- Transpose CSR (Directed / Mixed Graphs Only) ---
  std::vector<int> inPtrs;                    ///< Transpose CSR row offset array of size (V + 1).
  std::vector<int> inOrigEdgeIdx;             ///< Original forward CSR edge indices grouped by target.

  // --- Forward Frontier Buffers ---
  std::vector<float> distF;                   ///< Shortest known distance from source per vertex.
  std::vector<int> hopsCountF;                ///< Edge hop count along the forward tree per vertex.
  std::vector<uint64_t> visitedTokenF;        ///< Generation token marking forward-visited vertices.
  std::vector<std::pair<int, int>> parentF;   ///< Forward parent record: {prevNode, forwardCsrEdgeIdx}.

  // --- Backward Frontier Buffers ---
  std::vector<float> distB;                   ///< Shortest known distance to target per vertex.
  std::vector<int> hopsCountB;                ///< Edge hop count along the backward tree per vertex.
  std::vector<uint64_t> visitedTokenB;        ///< Generation token marking backward-visited vertices.
  std::vector<std::pair<int, int>> parentB;   ///< Backward parent record: {nextNode, forwardCsrEdgeIdx}.

  // --- Query State & Reusable Binary Heaps ---
  uint64_t currentToken = 0;                  ///< Monotonic query counter for O(1) buffer resets.
  std::vector<Pfi> pqF;                       ///< Reusable min-heap buffer for forward expansion.
  std::vector<Pfi> pqB;                       ///< Reusable min-heap buffer for backward expansion.

  /**
   * @brief Builds the transpose CSR index in O(V + E) time via counting sort.
   * @details Maps each vertex @c u to the original forward CSR indices of all
   *          incoming edges @c v -> u, enabling exact backward traversal on
   *          directed and mixed graphs without duplicating @ref Edge payloads.
   */
  void buildTransposeCSR() {
    const int nNodes = graph->getNumNodes();
    const int nEdges = graph->getNumEdges();
    const auto& edges = graph->getEdges();

    inPtrs.assign(nNodes + 1, 0);
    for (int i = 0; i < nEdges; ++i) inPtrs[edges[i].target + 1]++;
    for (int u = 0; u < nNodes; ++u) inPtrs[u + 1] += inPtrs[u];

    inOrigEdgeIdx.resize(nEdges);
    std::vector<int> writePos = inPtrs;
    for (int i = 0; i < nEdges; ++i) {
      inOrigEdgeIdx[writePos[edges[i].target]++] = i;
    }
  }

 public:
  // --------------------------------------------------------------------------
  // Construction
  // --------------------------------------------------------------------------

  /**
   * @brief Constructs the engine, preallocating all frontier buffers once.
   * @details Automatically builds the transpose CSR when @p g is directed or
   *          mixed; pure undirected graphs reuse @ref Edge::reverseEdgePtr
   *          with zero extra adjacency memory.
   * @param g Immutable CSR graph (must be non-null and have non-negative weights).
   * @throws std::invalid_argument If @p g is null or contains negative edge weights.
   */
  explicit BidirectionalDijkstraEngine(std::shared_ptr<const Graph> g)
      : graph(std::move(g)), currentToken(0) {
    if (!graph) {
      throw std::invalid_argument("BidirectionalDijkstraEngine requires a non-null Graph.");
    }
    if (graph->hasNegativeWeights()) {
      throw std::invalid_argument(
          "BidirectionalDijkstraEngine does not support graphs with negative edge weights.");
    }

    const int n = graph->getNumNodes();
    const int m = graph->getNumEdges();

    distF.resize(n);
    distB.resize(n);
    parentF.resize(n);
    parentB.resize(n);
    visitedTokenF.assign(n, 0);
    visitedTokenB.assign(n, 0);
    hopsCountF.assign(n, 0);
    hopsCountB.assign(n, 0);

    const size_t pqCap = static_cast<size_t>(std::max(1, m / 2));
    pqF.reserve(pqCap);
    pqB.reserve(pqCap);

    useTranspose = graph->isDirected() || graph->isMixed();
    if (useTranspose) buildTransposeCSR();
  }

  // --------------------------------------------------------------------------
  // Shortest-Path Queries
  // --------------------------------------------------------------------------

  /**
   * @brief Computes a shortest path from @p source to @p target.
   * @details Runs balanced bidirectional Dijkstra using generation tokens to
   *          avoid O(V) clearing between queries. Returns the ordered sequence
   *          of forward CSR edge indices from @p source to @p target.
   * @param source  0-indexed origin vertex ID.
   * @param target  0-indexed destination vertex ID.
   * @param bridges Optional bitmask/flags array parallel to @ref Graph::getEdges;
   *                entries with non-zero values are traversed at zero cost (0.0f).
   * @param ditchs  Optional bitmask/flags array parallel to @ref Graph::getEdges;
   *                entries with non-zero values are treated as blocked/removed.
   * @param maxHops Optional heuristic hop cap (-1 disables the limit).
   * @return std::pair<std::vector<int>, float> Pair containing the forward CSR
   *         edge indices along the path and its total cost, or @c {{}, -1.0f}
   *         if @p target is unreachable from @p source.
   * @throws std::out_of_range If @p source or @p target is outside @c [0, V).
   * @note Exact optimality is guaranteed when @p maxHops == -1. Under finite
   *       @p maxHops, single-label Dijkstra acts as a heuristic pruning bound.
   */
  std::pair<std::vector<int>, float> getShortPath(
      const int source, const int target,
      const std::vector<uint8_t>* bridges = nullptr,
      const std::vector<uint8_t>* ditchs = nullptr,
      const int maxHops = -1) {
    const int nNodes = graph->getNumNodes();
    if (source < 0 || source >= nNodes || target < 0 || target >= nNodes) {
      throw std::out_of_range("Source or target vertex index out of bounds.");
    }
    if (source == target) return {{}, 0.0f};
    if (maxHops == 0) return {{}, -1.0f};

    const auto& ptrs = graph->getPtrs();
    const auto& edges = graph->getEdges();
    assert(!bridges || bridges->size() == edges.size());
    assert(!ditchs || ditchs->size() == edges.size());

    currentToken++;
    pqF.clear();
    pqB.clear();

    // Forward initialization
    distF[source] = 0.0f;
    hopsCountF[source] = 0;
    visitedTokenF[source] = currentToken;
    parentF[source] = {-1, -1};
    pqF.push_back({0.0f, source});

    // Backward initialization
    distB[target] = 0.0f;
    hopsCountB[target] = 0;
    visitedTokenB[target] = currentToken;
    parentB[target] = {-1, -1};
    pqB.push_back({0.0f, target});

    float bestPathCost = std::numeric_limits<float>::infinity();
    int meetingNode = -1;

    while (!pqF.empty() && !pqB.empty()) {
      const float topF = pqF.front().first;
      const float topB = pqB.front().first;
      if (topF + topB >= bestPathCost) break;

      if (pqF.size() <= pqB.size()) {
        // Forward expansion: u -> v
        std::pop_heap(pqF.begin(), pqF.end(), std::greater<Pfi>());
        const float d_u = pqF.back().first;
        const int u = pqF.back().second;
        pqF.pop_back();

        if (d_u > distF[u]) continue;
        if (maxHops != -1 && hopsCountF[u] >= maxHops) continue;

        for (int i = ptrs[u]; i < ptrs[u + 1]; ++i) {
          if (ditchs && (*ditchs)[i]) continue;

          const auto& edge = edges[i];
          const int v = edge.target;
          const float edgeCost = (bridges && (*bridges)[i]) ? 0.0f : edge.weight;
          const float newDist = d_u + edgeCost;

          if (visitedTokenF[v] != currentToken || newDist < distF[v]) {
            distF[v] = newDist;
            parentF[v] = {u, i};
            visitedTokenF[v] = currentToken;
            hopsCountF[v] = hopsCountF[u] + 1;

            pqF.push_back({newDist, v});
            std::push_heap(pqF.begin(), pqF.end(), std::greater<Pfi>());

            if (visitedTokenB[v] == currentToken) {
              if (maxHops == -1 || hopsCountF[v] + hopsCountB[v] <= maxHops) {
                const float pathCost = newDist + distB[v];
                if (pathCost < bestPathCost) {
                  bestPathCost = pathCost;
                  meetingNode = v;
                }
              }
            }
          }
        }
      } else {
        // Backward expansion: explore incoming edges v -> u
        std::pop_heap(pqB.begin(), pqB.end(), std::greater<Pfi>());
        const float d_u = pqB.back().first;
        const int u = pqB.back().second;
        pqB.pop_back();

        if (d_u > distB[u]) continue;
        if (maxHops != -1 && hopsCountB[u] >= maxHops) continue;

        auto relaxIncoming = [&](int v, int origEdgeIdx) {
          if (ditchs && (*ditchs)[origEdgeIdx]) return;

          const float edgeCost =
              (bridges && (*bridges)[origEdgeIdx]) ? 0.0f : edges[origEdgeIdx].weight;
          const float newDist = d_u + edgeCost;

          if (visitedTokenB[v] != currentToken || newDist < distB[v]) {
            distB[v] = newDist;
            parentB[v] = {u, origEdgeIdx};  // Forward CSR edge v -> u
            visitedTokenB[v] = currentToken;
            hopsCountB[v] = hopsCountB[u] + 1;

            pqB.push_back({newDist, v});
            std::push_heap(pqB.begin(), pqB.end(), std::greater<Pfi>());

            if (visitedTokenF[v] == currentToken) {
              if (maxHops == -1 || hopsCountF[v] + hopsCountB[v] <= maxHops) {
                const float pathCost = distF[v] + newDist;
                if (pathCost < bestPathCost) {
                  bestPathCost = pathCost;
                  meetingNode = v;
                }
              }
            }
          }
        };

        if (useTranspose) {
          for (int idx = inPtrs[u]; idx < inPtrs[u + 1]; ++idx) {
            const int orig_i = inOrigEdgeIdx[idx];
            relaxIncoming(edges[orig_i].source, orig_i);
          }
        } else {
          for (int i = ptrs[u]; i < ptrs[u + 1]; ++i) {
            const int rev_i = edges[i].reverseEdgePtr;
            relaxIncoming(edges[i].target, rev_i);
          }
        }
      }
    }

    if (meetingNode == -1) return {{}, -1.0f};

    // Reconstruct forward segment (source -> meetingNode)
    std::vector<int> path;
    path.reserve(static_cast<size_t>(std::max(16, nNodes / 10)));

    int curr = meetingNode;
    while (curr != source) {
      path.push_back(parentF[curr].second);
      curr = parentF[curr].first;
    }
    std::reverse(path.begin(), path.end());

    // Append backward segment (meetingNode -> target)
    curr = meetingNode;
    while (curr != target) {
      path.push_back(parentB[curr].second);
      curr = parentB[curr].first;
    }

    return {path, bestPathCost};
  }
};

#endif  // BID_DIJKSTRA_HPP
