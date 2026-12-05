/**
 * @file GraphMetrics.hpp
 * @brief Decoupled tiered topological metric precomputation for static CSR
 * graphs.
 * @details Operates read-only over an immutable @ref Graph instance, storing
 *          per-node metrics in Structure-of-Arrays (SoA) layout, per-component
 *          statistics, bridge edge flags, and global topological summaries.
 */

#ifndef GRAPHMETRICS_HPP
#define GRAPHMETRICS_HPP

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <numeric>
#include <vector>

#include "Graph.hpp"

#ifdef _OPENMP
#include <omp.h>
#endif

// ============================================================================
// Bitmask Flags and Computation Tiers
// ============================================================================

/**
 * @enum EdgeFlag
 * @brief Compact 1-byte bitmask describing derived topological edge properties.
 * @details Directionality is intrinsic to @ref Graph (queried via
 *          @ref Graph::isEdgeDirected); this bitmask stores only derived flags.
 */
enum EdgeFlag : uint8_t {
  EDGE_NONE = 0,  ///< Regular non-bridge edge.
  EDGE_BRIDGE = 1
      << 0  ///< Edge is a bridge whose removal disconnects its component.
};

/**
 * @enum NodeFlag
 * @brief Compact 1-byte bitmask describing structural roles of a node.
 */
enum NodeFlag : uint8_t {
  NODE_NONE = 0,  ///< Regular node with no special structural flags.
  NODE_IS_HUB = 1
      << 0,  ///< High-degree hub (top 5% or > avg + 2*stdDev, and > avg).
  NODE_IS_LEAF = 1 << 1,  ///< Leaf node with degree == 1.
  NODE_ARTICULATION = 1
      << 2,  ///< Articulation point (cut vertex) of its component.
};

/**
 * @enum MetricTier
 * @brief Incremental precomputation tiers ordered by computational complexity.
 */
enum class MetricTier : uint8_t {
  None = 0,  ///< No topological metrics computed.
  Fast = 1,  ///< O(V + E): degrees, strengths, WCCs, bipartiteness, Tarjan
             ///< bridges/cut vertices, p_k.
  Intermediate = 2,  ///< Fast + O(E * alpha(G)) triangles, C_i, C_delta, C(k),
                     ///< k_nn, assortativity, Louvain.
  Full = 3  ///< Intermediate + O(V(V + E)) Brandes betweenness, eccentricity,
            ///< avg distance, diameter, <d>.
};

// ============================================================================
// Metric Storage Structures
// ============================================================================

/**
 * @struct NodeMetrics
 * @brief Per-node structural attributes stored as a Structure of Arrays (SoA)
 *        for cache-friendly sequential access.
 */
struct NodeMetrics {
  // --- Fast Tier ---
  std::vector<int> degree;     ///< Total incident degree k_i.
  std::vector<int> inDegree;   ///< In-degree k_i^in.
  std::vector<int> outDegree;  ///< Out-degree k_i^out.
  std::vector<double>
      strength;  ///< Weighted degree s_i (sum of incident weights).
  std::vector<float> avgEdgeWeight;  ///< Mean weight of incident edges.
  std::vector<float> minEdgeWeight;  ///< Minimum weight among incident edges.
  std::vector<float> maxEdgeWeight;  ///< Maximum weight among incident edges.
  std::vector<int> componentId;      ///< Weakly connected component (WCC) ID.
  std::vector<uint8_t> flags;        ///< Bitmask of NodeFlag attributes.

  // --- Intermediate Tier ---
  std::vector<double> clusteringCoeff;  ///< Local clustering coefficient C_i.
  std::vector<double>
      avgNeighborDegree;         ///< Average degree of neighbors k_{nn, i}.
  std::vector<int> communityId;  ///< Community label detected via Louvain.

  // --- Full (Heavy) Tier ---
  std::vector<double>
      betweenness;  ///< Unnormalized shortest-path betweenness centrality.
  std::vector<double> avgDistance;  ///< Mean shortest-path distance to
                                    ///< reachable nodes (inverse closeness).
  std::vector<int>
      eccentricity;  ///< Maximum shortest-path distance from this node.

  /**
   * @brief Allocates and zero-initializes buffers for the Fast metric tier.
   * @param n Number of nodes in the graph.
   */
  void resizeFast(int n) {
    degree.assign(n, 0);
    inDegree.assign(n, 0);
    outDegree.assign(n, 0);
    strength.assign(n, 0.0);
    avgEdgeWeight.assign(n, 0.0f);
    minEdgeWeight.assign(n, 0.0f);
    maxEdgeWeight.assign(n, 0.0f);
    componentId.assign(n, -1);
    flags.assign(n, NODE_NONE);
  }

  /**
   * @brief Allocates and zero-initializes buffers for the Intermediate metric
   * tier without overwriting Fast tier data.
   * @param n Number of nodes in the graph.
   */
  void resizeIntermediate(int n) {
    clusteringCoeff.assign(n, 0.0);
    avgNeighborDegree.assign(n, 0.0);
    communityId.assign(n, -1);
  }

  /**
   * @brief Allocates and zero-initializes buffers for the Full (heavy) metric
   * tier without overwriting Fast or Intermediate tier data.
   * @param n Number of nodes in the graph.
   */
  void resizeHeavy(int n) {
    betweenness.assign(n, 0.0);
    avgDistance.assign(n, 0.0);
    eccentricity.assign(n, 0);
  }

  /// @brief Returns true if node @p u is classified as a hub.
  inline bool isHub(int u) const noexcept {
    assert(u >= 0 && u < static_cast<int>(flags.size()));
    return (flags[u] & NODE_IS_HUB) != 0;
  }

  /// @brief Returns true if node @p u is a leaf (degree == 1).
  inline bool isLeaf(int u) const noexcept {
    assert(u >= 0 && u < static_cast<int>(flags.size()));
    return (flags[u] & NODE_IS_LEAF) != 0;
  }

  /// @brief Returns true if node @p u is an articulation point (cut vertex).
  inline bool isArticulationPoint(int u) const noexcept {
    assert(u >= 0 && u < static_cast<int>(flags.size()));
    return (flags[u] & NODE_ARTICULATION) != 0;
  }
};

/**
 * @struct ComponentMetrics
 * @brief Aggregated topological metrics for a single weakly connected component
 * (WCC).
 */
struct ComponentMetrics {
  // --- Fast Tier ---
  int id = 0;                ///< Zero-based component identifier.
  int nNodes = 0;            ///< Number of nodes N_c in the component.
  int nEdges = 0;            ///< Number of logical edges L_c in the component.
  double totalWeight = 0.0;  ///< Sum of logical edge weights in the component.
  bool isGiant = false;      ///< True if this is the largest (giant) component.

  double density = 0.0;       ///< Edge density L_c / L_max.
  double avgDegree = 0.0;     ///< Mean degree <k>_c.
  int maxDegree = 0;          ///< Maximum degree k_max in the component.
  double degreeStdDev = 0.0;  ///< Standard deviation of node degrees sigma_k.
  double secondMoment = 0.0;  ///< Second moment of degree distribution <k^2>_c.
  double heterogeneityRatio = 0.0;  ///< Heterogeneity ratio <k^2>_c / <k>_c.

  int nBridges = 0;  ///< Number of bridge edges in the component.
  int nArticulationPoints =
      0;  ///< Number of articulation points in the component.

  // --- Intermediate Tier ---
  double avgClustering = 0.0;     ///< Mean local clustering coefficient <C>_c.
  double globalClustering = 0.0;  ///< Global transitivity C_delta = 3 *
                                  ///< triangles / connected triples.
  double assortativity = 0.0;  ///< Newman degree assortativity coefficient r_c.

  // --- Full (Heavy) Tier ---
  int diameter = 0;  ///< Component diameter d_max (longest shortest path).
  double avgPathLength = 0.0;  ///< Average shortest-path length <d>_c.
};

/**
 * @struct GlobalMetrics
 * @brief Global topological distributions and aggregated metrics for the entire
 * graph.
 */
struct GlobalMetrics {
  // --- Fragmentation & Bipartiteness ---
  int nComponents = 0;        ///< Total number of weakly connected components.
  int giantComponentId = -1;  ///< ID of the giant component (-1 if empty).
  double giantComponentFraction =
      0.0;  ///< Fraction of nodes in the giant component (N_giant / N).
  bool isBipartite =
      true;  ///< True if the underlying undirected graph is 2-colorable.

  // --- Degree-Indexed Distributions (k in [0, maxDegree]) ---
  std::vector<double>
      degreeDistribution;  ///< Empirical degree distribution p_k.
  std::vector<double> clusteringByDegree;  ///< Hierarchy profile C(k): mean
                                           ///< clustering for degree k.

  // --- Global Aggregations (Fast Tier) ---
  double avgDegree = 0.0;     ///< Global mean degree <k>.
  int maxDegree = 0;          ///< Global maximum degree k_max.
  double degreeStdDev = 0.0;  ///< Global degree standard deviation sigma_k.
  double secondMoment = 0.0;  ///< Global second moment <k^2>.
  double heterogeneityRatio = 0.0;  ///< Global heterogeneity ratio <k^2> / <k>.
  int totalBridges =
      0;  ///< Total number of bridge edges across all components.
  int totalArticulationPoints =
      0;  ///< Total number of articulation points across all components.

  // --- Global Aggregations (Intermediate Tier) ---
  double avgClustering = 0.0;     ///< Global mean local clustering <C>.
  double globalClustering = 0.0;  ///< Global transitivity C_delta.
  double assortativity = 0.0;     ///< Global Newman degree assortativity r.
  int nCommunities = 0;     ///< Number of communities detected by Louvain.
  double modularity = 0.0;  ///< Louvain modularity score Q.

  // --- Global Aggregations (Full Tier) ---
  int diameter = 0;  ///< Maximum diameter across all components.
  double avgPathLength =
      0.0;  ///< Global average shortest-path length <d> over reachable pairs.
};

// ============================================================================
// Decoupled GraphMetrics Analyzer Class
// ============================================================================

/**
 * @class GraphMetrics
 * @brief Tiered topological analysis engine bound to an immutable @ref Graph.
 * @details Computes Fast, Intermediate, and Full metric tiers incrementally
 *          without mutating the underlying CSR graph. The referenced @ref Graph
 *          must outlive this @c GraphMetrics instance.
 */
class GraphMetrics {
 private:
  friend class GraphIO;

  std::shared_ptr<const Graph>
      graph;  ///< Shared ownership of the target CSR graph.
  std::vector<uint8_t>
      edgeFlags;  ///< Derived EdgeFlag bitmasks parallel to Graph::getEdges().
  NodeMetrics nodeMetrics;  ///< Per-node precomputed metrics (SoA).
  std::vector<ComponentMetrics>
      componentMetrics;         ///< Per-component precomputed metrics.
  GlobalMetrics globalMetrics;  ///< Global graph-level metrics.
  MetricTier computedTier =
      MetricTier::None;  ///< Highest metric tier currently computed.

  /**
   * @struct SimpleUndirectedView
   * @brief Temporary deduplicated, loop-free undirected CSR projection used
   *        internally during topological precomputation.
   */
  struct SimpleUndirectedView {
    std::vector<int> ptrs;       ///< Row pointers of the simple undirected CSR.
    std::vector<int> targets;    ///< Sorted unique neighbor IDs per node.
    std::vector<float> weights;  ///< Aggregated positive weights (1.0 if graph
                                 ///< has negative weights).
    std::vector<int> origEdgeIdx;  ///< Index of the corresponding edge in the
                                   ///< main CSR array, or -1 if parallel.
    std::vector<int> deg;          ///< Simple undirected degree per node.
    int nNodes = 0;                ///< Number of nodes.
    int nUndirEdges = 0;           ///< Number of unique undirected edges.
  };

  /**
   * @brief Builds a temporary simple undirected CSR projection in strict O(V +
   * E) time.
   * @details Exploits the pre-sorted rows of the main CSR to avoid std::sort:
   *          uses a single linear scan for undirected graphs, and a linear
   * 2-way merge with a reverse-directed CSR for directed or mixed graphs.
   * @return SimpleUndirectedView Contiguous simple undirected view.
   */
  SimpleUndirectedView buildSimpleUndirectedView() const {
    const int nNodes = graph->getNumNodes();
    const int nEdges = graph->getNumEdges();
    const auto& ptrs = graph->getPtrs();
    const auto& edges = graph->getEdges();
    const bool hasDirected = graph->isDirected() || graph->isMixed();
    const bool hasNeg = graph->hasNegativeWeights();

    SimpleUndirectedView view;
    view.nNodes = nNodes;
    view.ptrs.assign(nNodes + 1, 0);
    view.deg.assign(nNodes, 0);

    // Fast path (undirected): main CSR is already symmetric and sorted by
    // target
    if (!hasDirected) {
      view.targets.reserve(nEdges);
      view.weights.reserve(nEdges);
      view.origEdgeIdx.reserve(nEdges);

      for (int u = 0; u < nNodes; u++) {
        int idx = ptrs[u];
        const int end = ptrs[u + 1];

        while (idx < end) {
          int v = edges[idx].target;
          if (v == u) {  // Skip self-loops
            idx++;
            continue;
          }
          float wSum = hasNeg ? 1.0f : edges[idx].weight;
          int origIdx = idx;
          int count = 1;
          idx++;

          while (idx < end && edges[idx].target == v) {
            wSum += hasNeg ? 1.0f : edges[idx].weight;
            count++;
            idx++;
          }

          view.targets.push_back(v);
          view.weights.push_back(wSum);
          view.origEdgeIdx.push_back(count == 1 ? origIdx : -1);
        }

        view.ptrs[u + 1] = static_cast<int>(view.targets.size());
        view.deg[u] = view.ptrs[u + 1] - view.ptrs[u];
      }

      view.nUndirEdges = static_cast<int>(view.targets.size()) / 2;
      return view;
    }

    // Directed/mixed path: scatter ONLY reverse copies of directed edges.
    // Iterating u = 0..nNodes-1 guarantees each reverse row is already sorted.
    struct Entry {
      int target;
      float weight;
      int origIdx;
    };

    std::vector<int> revPtrs(nNodes + 1, 0);
    for (int i = 0; i < nEdges; i++)
      if (graph->isEdgeDirected(i) && edges[i].source != edges[i].target)
        revPtrs[edges[i].target + 1]++;
    for (int u = 0; u < nNodes; u++) revPtrs[u + 1] += revPtrs[u];

    std::vector<Entry> revEntries(revPtrs[nNodes]);
    std::vector<int> writePos = revPtrs;
    for (int u = 0; u < nNodes; u++)
      for (int i = ptrs[u]; i < ptrs[u + 1]; i++) {
        int v = edges[i].target;
        if (graph->isEdgeDirected(i) && u != v) {
          float w = hasNeg ? 1.0f : edges[i].weight;
          revEntries[writePos[v]++] = {u, w, i};
        }
      }

    // Linear 2-way merge per node (both ranges are already sorted)
    const int maxEntries = nEdges + revPtrs[nNodes];
    view.targets.reserve(maxEntries);
    view.weights.reserve(maxEntries);
    view.origEdgeIdx.reserve(maxEntries);

    for (int u = 0; u < nNodes; u++) {
      int a = ptrs[u], aEnd = ptrs[u + 1];
      int b = revPtrs[u], bEnd = revPtrs[u + 1];

      while (a < aEnd || b < bEnd) {
        while (a < aEnd && edges[a].target == u) a++;  // Skip self-loops
        if (a == aEnd && b == bEnd) break;

        int v =
            (b == bEnd || (a < aEnd && edges[a].target < revEntries[b].target))
                ? edges[a].target
                : revEntries[b].target;

        float wSum = 0.0f;
        int count = 0;
        int origIdx = -1;

        while (a < aEnd && edges[a].target == v) {
          wSum += hasNeg ? 1.0f : edges[a].weight;
          origIdx = a;
          count++;
          a++;
        }
        while (b < bEnd && revEntries[b].target == v) {
          wSum += revEntries[b].weight;
          origIdx = revEntries[b].origIdx;
          count++;
          b++;
        }

        view.targets.push_back(v);
        view.weights.push_back(wSum);
        view.origEdgeIdx.push_back(count == 1 ? origIdx : -1);
      }

      view.ptrs[u + 1] = static_cast<int>(view.targets.size());
      view.deg[u] = view.ptrs[u + 1] - view.ptrs[u];
    }

    view.nUndirEdges = static_cast<int>(view.targets.size()) / 2;
    return view;
  }

  // --------------------------------------------------------------------------
  // Fast Metrics
  // --------------------------------------------------------------------------

  /**
   * @brief Computes all linear-time node, component, edge-bridge, and global
   * metrics.
   * @param view Prebuilt simple undirected view of the graph.
   */
  void computeFastMetrics(const SimpleUndirectedView& view) {
    const int nNodes = graph->getNumNodes();
    const int nEdges = graph->getNumEdges();
    const auto& ptrs = graph->getPtrs();
    const auto& edges = graph->getEdges();

    nodeMetrics.resizeFast(nNodes);
    edgeFlags.assign(nEdges, EDGE_NONE);
    componentMetrics.clear();

    // Weakly connected components (WCC) and bipartiteness check in a single BFS
    globalMetrics.isBipartite = !graph->hasSelfLoops();
    std::vector<int8_t> color(nNodes, -1);
    std::vector<int> bfsQueue(nNodes);
    int nComps = 0;

    for (int start = 0; start < nNodes; start++) {
      if (nodeMetrics.componentId[start] != -1) continue;

      int compId = nComps++;
      ComponentMetrics cm;
      cm.id = compId;

      int head = 0, tail = 0;
      bfsQueue[tail++] = start;
      nodeMetrics.componentId[start] = compId;
      color[start] = 0;

      while (head < tail) {
        int u = bfsQueue[head++];
        cm.nNodes++;
        for (int idx = view.ptrs[u]; idx < view.ptrs[u + 1]; idx++) {
          int v = view.targets[idx];
          if (nodeMetrics.componentId[v] == -1) {
            nodeMetrics.componentId[v] = compId;
            color[v] = static_cast<int8_t>(1 - color[u]);
            bfsQueue[tail++] = v;
          } else if (color[v] == color[u])
            globalMetrics.isBipartite = false;
        }
      }
      componentMetrics.push_back(cm);
    }

    // Degrees, strengths, incident weight stats, and component edge totals
    const bool directedOrMixed = graph->isDirected() || graph->isMixed();
    int maxDegGlobal = 0;

    if (!directedOrMixed)
      // Undirected fast path: row-wise scan keeps all accumulators in CPU
      // registers
      for (int u = 0; u < nNodes; u++) {
        const int start = ptrs[u];
        const int end = ptrs[u + 1];
        const int deg = end - start;

        nodeMetrics.degree[u] = deg;
        nodeMetrics.inDegree[u] = deg;
        nodeMetrics.outDegree[u] = deg;
        if (deg > maxDegGlobal) maxDegGlobal = deg;
        if (deg == 0) continue;

        double s = 0.0;
        float minW = std::numeric_limits<float>::infinity();
        float maxW = -std::numeric_limits<float>::infinity();
        int compEdges = 0;
        double compWeight = 0.0;

        for (int i = start; i < end; i++) {
          const float w = edges[i].weight;
          s += w;
          if (w < minW) minW = w;
          if (w > maxW) maxW = w;
          if (edges[i].reverseEdgePtr >= i) {
            compEdges++;
            compWeight += w;
          }
        }

        nodeMetrics.strength[u] = s;
        nodeMetrics.avgEdgeWeight[u] = static_cast<float>(s / deg);
        nodeMetrics.minEdgeWeight[u] = minW;
        nodeMetrics.maxEdgeWeight[u] = maxW;

        const int c = nodeMetrics.componentId[u];
        componentMetrics[c].nEdges += compEdges;
        componentMetrics[c].totalWeight += compWeight;
      }
    else {
      // Directed/mixed path: write min/max directly into nodeMetrics buffers
      std::fill(nodeMetrics.minEdgeWeight.begin(),
                nodeMetrics.minEdgeWeight.end(),
                std::numeric_limits<float>::infinity());
      std::fill(nodeMetrics.maxEdgeWeight.begin(),
                nodeMetrics.maxEdgeWeight.end(),
                -std::numeric_limits<float>::infinity());

      for (int i = 0; i < nEdges; i++) {
        const int u = edges[i].source;
        const int v = edges[i].target;
        const float w = edges[i].weight;
        const int c = nodeMetrics.componentId[u];
        const bool isDir = graph->isEdgeDirected(i);

        if (isDir) {
          nodeMetrics.outDegree[u]++;
          nodeMetrics.inDegree[v]++;
          nodeMetrics.degree[u]++;
          nodeMetrics.strength[u] += w;
          if (w < nodeMetrics.minEdgeWeight[u])
            nodeMetrics.minEdgeWeight[u] = w;
          if (w > nodeMetrics.maxEdgeWeight[u])
            nodeMetrics.maxEdgeWeight[u] = w;

          if (u != v) {
            nodeMetrics.degree[v]++;
            nodeMetrics.strength[v] += w;
            if (w < nodeMetrics.minEdgeWeight[v])
              nodeMetrics.minEdgeWeight[v] = w;
            if (w > nodeMetrics.maxEdgeWeight[v])
              nodeMetrics.maxEdgeWeight[v] = w;
          }

          componentMetrics[c].nEdges++;
          componentMetrics[c].totalWeight += w;
        } else {
          nodeMetrics.outDegree[u]++;
          nodeMetrics.inDegree[u]++;
          nodeMetrics.degree[u]++;
          nodeMetrics.strength[u] += w;
          if (w < nodeMetrics.minEdgeWeight[u])
            nodeMetrics.minEdgeWeight[u] = w;
          if (w > nodeMetrics.maxEdgeWeight[u])
            nodeMetrics.maxEdgeWeight[u] = w;

          if (edges[i].reverseEdgePtr >= i) {
            componentMetrics[c].nEdges++;
            componentMetrics[c].totalWeight += w;
          }
        }
      }

      for (int u = 0; u < nNodes; u++) {
        const int deg = nodeMetrics.degree[u];
        if (deg > 0) {
          nodeMetrics.avgEdgeWeight[u] =
              static_cast<float>(nodeMetrics.strength[u] / deg);
          if (deg > maxDegGlobal) maxDegGlobal = deg;
        } else {
          nodeMetrics.minEdgeWeight[u] = 0.0f;
          nodeMetrics.maxEdgeWeight[u] = 0.0f;
        }
      }
    }

    // Component/global degree moments, leaf flags, and degree distribution p_k
    std::vector<double> compDegSum(nComps, 0.0);
    std::vector<double> compDegSqSum(nComps, 0.0);
    std::vector<int> degCounts(maxDegGlobal + 1, 0);

    for (int u = 0; u < nNodes; u++) {
      const int k = nodeMetrics.degree[u];
      const int c = nodeMetrics.componentId[u];
      degCounts[k]++;
      compDegSum[c] += k;
      compDegSqSum[c] += static_cast<double>(k) * k;
      if (k > componentMetrics[c].maxDegree) componentMetrics[c].maxDegree = k;
      if (k == 1) nodeMetrics.flags[u] |= NODE_IS_LEAF;
    }

    int giantId = 0;
    int giantSize = 0;
    double globalDegSum = 0.0;
    double globalDegSqSum = 0.0;

    for (int c = 0; c < nComps; c++) {
      auto& cm = componentMetrics[c];
      globalDegSum += compDegSum[c];
      globalDegSqSum += compDegSqSum[c];

      if (cm.nNodes > giantSize) {
        giantSize = cm.nNodes;
        giantId = c;
      }
      if (cm.nNodes > 1) {
        double maxEdges = static_cast<double>(cm.nNodes) * (cm.nNodes - 1);
        if (!directedOrMixed) maxEdges *= 0.5;
        cm.density = std::min(1.0, cm.nEdges / maxEdges);
      }
      cm.avgDegree = compDegSum[c] / cm.nNodes;
      cm.secondMoment = compDegSqSum[c] / cm.nNodes;
      double var = std::max(0.0, cm.secondMoment - cm.avgDegree * cm.avgDegree);
      cm.degreeStdDev = std::sqrt(var);
      cm.heterogeneityRatio =
          (cm.avgDegree > 0.0) ? (cm.secondMoment / cm.avgDegree) : 0.0;
    }

    if (nComps > 0) componentMetrics[giantId].isGiant = true;

    const double invN = 1.0 / nNodes;
    globalMetrics.nComponents = nComps;
    globalMetrics.giantComponentId = (nComps > 0) ? giantId : -1;
    globalMetrics.giantComponentFraction =
        static_cast<double>(giantSize) * invN;

    globalMetrics.maxDegree = maxDegGlobal;
    globalMetrics.avgDegree = globalDegSum * invN;
    globalMetrics.secondMoment = globalDegSqSum * invN;
    double globalVar =
        std::max(0.0, globalMetrics.secondMoment -
                          globalMetrics.avgDegree * globalMetrics.avgDegree);
    globalMetrics.degreeStdDev = std::sqrt(globalVar);
    globalMetrics.heterogeneityRatio =
        (globalMetrics.avgDegree > 0.0)
            ? (globalMetrics.secondMoment / globalMetrics.avgDegree)
            : 0.0;

    globalMetrics.degreeDistribution.resize(maxDegGlobal + 1);
    for (int k = 0; k <= maxDegGlobal; k++)
      globalMetrics.degreeDistribution[k] =
          static_cast<double>(degCounts[k]) * invN;

    // Hub detection in O(k_max + V) directly from degCounts (zero extra copy)
    const int top5Idx =
        std::max(0, static_cast<int>(std::floor(0.95 * (nNodes - 1))));
    const int needFromRight = nNodes - top5Idx;
    int acc = 0;
    int top5Threshold = 0;
    for (int k = maxDegGlobal; k >= 0; --k) {
      acc += degCounts[k];
      if (acc >= needFromRight) {
        top5Threshold = k;
        break;
      }
    }

    const int minAboveAvg =
        static_cast<int>(std::floor(globalMetrics.avgDegree)) + 1;
    const int minAboveStat =
        static_cast<int>(std::floor(globalMetrics.avgDegree +
                                    2.0 * globalMetrics.degreeStdDev)) +
        1;
    const int hubThreshold =
        std::max(minAboveAvg, std::min(top5Threshold, minAboveStat));

    for (int u = 0; u < nNodes; ++u)
      if (nodeMetrics.degree[u] >= hubThreshold)
        nodeMetrics.flags[u] |= NODE_IS_HUB;

    // Iterative Tarjan algorithm for bridges and articulation points
    computeTarjanIterative(view);
  }

  /**
   * @brief Detects all bridges and articulation points using an iterative
   *        Tarjan DFS (stack-overflow safe for deep/sparse graphs).
   * @param view Prebuilt simple undirected view with O(1) main CSR index
   * mapping.
   */
  void computeTarjanIterative(const SimpleUndirectedView& view) {
    const int nNodes = graph->getNumNodes();
    const auto& edges = graph->getEdges();

    struct Frame {
      int u;
      int edgeIdx;
      int edgeEnd;
      int parentEdgeIdx;
    };

    struct NodeState {
      int disc;
      int low;
    };

    std::vector<NodeState> state(nNodes, {-1, 0});
    std::vector<Frame> stack;
    stack.reserve(nNodes);
    int timer = 0;

    globalMetrics.totalBridges = 0;
    globalMetrics.totalArticulationPoints = 0;

    for (int root = 0; root < nNodes; root++) {
      if (state[root].disc != -1 || view.deg[root] == 0) continue;

      const int compId = nodeMetrics.componentId[root];
      int compBridges = 0;
      int compArtic = 0;
      int rootChildren = 0;

      state[root] = {timer, timer};
      timer++;
      stack.push_back({root, view.ptrs[root], view.ptrs[root + 1], -1});

      while (!stack.empty()) {
        Frame& f = stack.back();
        const int u = f.u;
        const int p = (stack.size() > 1) ? stack[stack.size() - 2].u : -1;
        int lowU = state[u].low;
        bool descended = false;

        while (f.edgeIdx < f.edgeEnd) {
          int idx = f.edgeIdx++;
          int v = view.targets[idx];
          if (v == p) continue;

          if (state[v].disc == -1) {
            if (p == -1) rootChildren++;
            state[u].low = lowU;
            state[v] = {timer, timer};
            timer++;
            stack.push_back({v, view.ptrs[v], view.ptrs[v + 1], idx});
            descended = true;
            break;
          } else if (state[v].disc < lowU)
            lowU = state[v].disc;
        }

        if (descended) continue;

        int pEdgeIdx = f.parentEdgeIdx;
        stack.pop_back();

        if (p == -1) {
          if (rootChildren > 1) {
            nodeMetrics.flags[u] |= NODE_ARTICULATION;
            compArtic++;
          }
        } else {
          if (lowU < state[p].low) state[p].low = lowU;

          // Mark p as articulation point if it is not the DFS root
          if (stack.size() > 1 && lowU >= state[p].disc)
            if (!(nodeMetrics.flags[p] & NODE_ARTICULATION)) {
              nodeMetrics.flags[p] |= NODE_ARTICULATION;
              compArtic++;
            }
          if (lowU > state[p].disc) {
            int mainIdx = view.origEdgeIdx[pEdgeIdx];
            if (mainIdx != -1) {
              compBridges++;
              edgeFlags[mainIdx] |= EDGE_BRIDGE;
              int rev = edges[mainIdx].reverseEdgePtr;
              if (rev != -1) edgeFlags[rev] |= EDGE_BRIDGE;
            }
          }
        }
      }

      componentMetrics[compId].nBridges += compBridges;
      componentMetrics[compId].nArticulationPoints += compArtic;
      globalMetrics.totalBridges += compBridges;
      globalMetrics.totalArticulationPoints += compArtic;
    }
  }

  // --------------------------------------------------------------------------
  // Intermediate Metrics — Triangles, Clustering, Assortativity, Louvain
  // --------------------------------------------------------------------------

  /**
   * @brief Computes triangle counts, local/global clustering, C(k), average
   *        neighbor degree, Newman assortativity, and Louvain communities.
   * @param view Prebuilt simple undirected view of the graph.
   */
  void computeIntermediateMetrics(const SimpleUndirectedView& view) {
    const int nNodes = graph->getNumNodes();
    nodeMetrics.resizeIntermediate(nNodes);

    // Triangle counting via degree-oriented DAG (Chiba-Nishizeki)
    std::vector<uint64_t> triangles(nNodes, 0);

    if (!globalMetrics.isBipartite && view.nUndirEdges >= 3) {
      std::vector<int> dagPtrs(nNodes + 1, 0);
      std::vector<int> dagTargets;
      dagTargets.reserve(view.nUndirEdges);

      for (int u = 0; u < nNodes; u++) {
        int du = view.deg[u];
        for (int idx = view.ptrs[u]; idx < view.ptrs[u + 1]; idx++) {
          int v = view.targets[idx];
          int dv = view.deg[v];
          if (du < dv || (du == dv && u < v)) dagTargets.push_back(v);
        }
        dagPtrs[u + 1] = static_cast<int>(dagTargets.size());
      }

      std::vector<uint8_t> mark(nNodes, 0);

      for (int u = 0; u < nNodes; u++) {
        int uStart = dagPtrs[u];
        int uEnd = dagPtrs[u + 1];
        if (uEnd - uStart < 2) continue;

        for (int i = uStart; i < uEnd; i++) mark[dagTargets[i]] = 1;

        uint64_t triU = 0;
        for (int i = uStart; i < uEnd; i++) {
          int v = dagTargets[i];
          int vStart = dagPtrs[v];
          int vEnd = dagPtrs[v + 1];
          uint64_t triV = 0;

          for (int j = vStart; j < vEnd; j++) {
            int w = dagTargets[j];
            if (mark[w]) {
              triU++;
              triV++;
              triangles[w]++;
            }
          }
          if (triV > 0) triangles[v] += triV;
        }
        triangles[u] += triU;

        for (int i = uStart; i < uEnd; i++) mark[dagTargets[i]] = 0;
      }
    }

    // Local clustering C_i, transitivity C_delta, C(k), k_{nn, i}, and Newman
    // assortativity
    const int nComps = globalMetrics.nComponents;

    struct CompAcc {
      double clustSum = 0.0;
      uint64_t triSum = 0;
      uint64_t wedgeSum = 0;
      double s1 = 0.0;
      double s2 = 0.0;
      double s3_2 = 0.0;
      uint64_t m2 = 0;
    };

    std::vector<CompAcc> compAcc(nComps);
    globalMetrics.clusteringByDegree.assign(globalMetrics.maxDegree + 1, 0.0);

    for (int u = 0; u < nNodes; u++) {
      int kSimple = view.deg[u];
      int c = nodeMetrics.componentId[u];
      auto& acc = compAcc[c];

      if (kSimple >= 2) {
        uint64_t wedges2 = static_cast<uint64_t>(kSimple) * (kSimple - 1);
        acc.wedgeSum += wedges2;

        uint64_t tri = triangles[u];
        if (tri > 0) {
          double ci =
              (2.0 * static_cast<double>(tri)) / static_cast<double>(wedges2);
          nodeMetrics.clusteringCoeff[u] = ci;
          acc.clustSum += ci;
          acc.triSum += tri;
          globalMetrics.clusteringByDegree[nodeMetrics.degree[u]] += ci;
        }
      }

      if (kSimple > 0) {
        uint64_t degSum = 0;
        for (int idx = view.ptrs[u]; idx < view.ptrs[u + 1]; idx++)
          degSum += view.deg[view.targets[idx]];

        double d = static_cast<double>(kSimple);
        double d2 = d * d;
        nodeMetrics.avgNeighborDegree[u] = static_cast<double>(degSum) / d;

        acc.m2 += static_cast<uint64_t>(kSimple);
        acc.s1 += d2;
        acc.s2 += d2 * d;
        acc.s3_2 += d * static_cast<double>(degSum);
      }
    }

    auto calcNewmanR = [](double s1, double s2, double s3_2, uint64_t m2) -> double {
      if (m2 == 0) return 0.0;
      double m2d = static_cast<double>(m2);
      double mean = s1 / m2d;
      double meanSq = mean * mean;
      double num = (s3_2 / m2d) - meanSq;
      double den = (s2 / m2d) - meanSq;
      return (den > 1e-12 * std::max(1.0, meanSq)) ? (num / den) : 0.0;
    };

    double globalClustSum = 0.0;
    uint64_t globalTriSum = 0;
    uint64_t globalWedgeSum = 0;
    double gS1 = 0.0;
    double gS2 = 0.0;
    double gS3_2 = 0.0;
    uint64_t gM2 = 0;

    for (int c = 0; c < nComps; c++) {
      const auto& acc = compAcc[c];
      componentMetrics[c].avgClustering =
          acc.clustSum / componentMetrics[c].nNodes;
      componentMetrics[c].globalClustering =
          (acc.wedgeSum > 0) ? (2.0 * static_cast<double>(acc.triSum)) /
                                   static_cast<double>(acc.wedgeSum)
                             : 0.0;
      componentMetrics[c].assortativity =
          calcNewmanR(acc.s1, acc.s2, acc.s3_2, acc.m2);

      globalClustSum += acc.clustSum;
      globalTriSum += acc.triSum;
      globalWedgeSum += acc.wedgeSum;
      gS1 += acc.s1;
      gS2 += acc.s2;
      gS3_2 += acc.s3_2;
      gM2 += acc.m2;
    }

    globalMetrics.avgClustering = globalClustSum / nNodes;
    globalMetrics.globalClustering =
        (globalWedgeSum > 0) ? (2.0 * static_cast<double>(globalTriSum)) /
                                   static_cast<double>(globalWedgeSum)
                             : 0.0;
    globalMetrics.assortativity = calcNewmanR(gS1, gS2, gS3_2, gM2);
    
    if (globalTriSum > 0)
      for (int k = 0; k <= globalMetrics.maxDegree; k++) {
        double p = globalMetrics.degreeDistribution[k];
        if (p > 0.0) {
          double count = std::round(p * nNodes);
          globalMetrics.clusteringByDegree[k] /= count;
        }
      }

    // Community detection via flat-CSR Louvain
    computeLouvain(view);
  }

  /**
   * @brief Runs multi-level Louvain modularity optimization directly over flat
   *        CSR arrays without hash maps in the inner loop.
   * @param view Prebuilt simple undirected view (uses unit weights if the graph
   *             contains negative weights).
   * @note Populates @c nodeMetrics.communityId, @c globalMetrics.nCommunities,
   *       and @c globalMetrics.modularity.
   */
  void computeLouvain(const SimpleUndirectedView& view) {
    const int nNodes = graph->getNumNodes();
    if (nNodes == 0) return;

    double m2 = 0.0;
    for (float w : view.weights) m2 += static_cast<double>(w);

    std::vector<int> nodeToComm(nNodes);
    std::iota(nodeToComm.begin(), nodeToComm.end(), 0);

    if (m2 <= 1e-12) {
      nodeMetrics.communityId = std::move(nodeToComm);
      globalMetrics.nCommunities = nNodes;
      globalMetrics.modularity = 0.0;
      return;
    }

    const double invM2 = 1.0 / m2;
    const double moveEps = 1e-12 * m2;

    std::vector<int> lvlPtrs;
    std::vector<int> lvlTargets;
    std::vector<double> lvlWeights;
    std::vector<double> selfLoops;

    // Scratch buffers reused across all levels and phases
    std::vector<double> commEdgeW(nNodes, 0.0);
    std::vector<uint8_t> commMark(nNodes, 0);
    std::vector<int> touched;
    touched.reserve(64);

    int curN = nNodes;
    int nFinalComms = nNodes;
    double bestModularity = -1.0;
    bool firstLevel = true;

    while (true) {
      const bool useBase = firstLevel;
      const int* curPtrs = useBase ? view.ptrs.data() : lvlPtrs.data();
      const int* curTargets = useBase ? view.targets.data() : lvlTargets.data();

      std::vector<double> k(curN, 0.0);
      for (int u = 0; u < curN; u++) {
        double s = useBase ? 0.0 : selfLoops[u];
        for (int i = curPtrs[u]; i < curPtrs[u + 1]; i++)
          s += useBase ? static_cast<double>(view.weights[i]) : lvlWeights[i];
        k[u] = s;
      }

      std::vector<int> comm(curN);
      std::iota(comm.begin(), comm.end(), 0);
      std::vector<double> totWeight = k;

      bool anyMovedInLevel = false;
      bool improved = true;
      int pass = 0;
      const int maxPasses = 50;

      // Local modularity-maximizing moves
      while (improved && pass++ < maxPasses) {
        improved = false;
        for (int u = 0; u < curN; u++) {
          int uStart = curPtrs[u];
          int uEnd = curPtrs[u + 1];
          double ku = k[u];
          if (uStart == uEnd || ku <= 0.0) continue;

          int oldC = comm[u];
          touched.clear();
          commMark[oldC] = 1;
          commEdgeW[oldC] = 0.0;
          touched.push_back(oldC);

          for (int i = uStart; i < uEnd; i++) {
            int c = comm[curTargets[i]];
            double w =
                useBase ? static_cast<double>(view.weights[i]) : lvlWeights[i];
            if (!commMark[c]) {
              commMark[c] = 1;
              commEdgeW[c] = w;
              touched.push_back(c);
            } else
              commEdgeW[c] += w;
          }

          totWeight[oldC] -= ku;

          int bestC = oldC;
          double kuInvM2 = ku * invM2;
          double bestScore = commEdgeW[oldC] - kuInvM2 * totWeight[oldC];
          commMark[oldC] = 0;

          for (size_t t = 1; t < touched.size(); t++) {
            int c = touched[t];
            commMark[c] = 0;
            double score = commEdgeW[c] - kuInvM2 * totWeight[c];
            if (score > bestScore + moveEps) {
              bestScore = score;
              bestC = c;
            }
          }

          comm[u] = bestC;
          totWeight[bestC] += ku;

          if (bestC != oldC) {
            improved = true;
            anyMovedInLevel = true;
          }
        }
      }

      if (!anyMovedInLevel) {
        if (firstLevel) {
          double Q = 0.0;
          for (int u = 0; u < curN; u++) {
            double frac = k[u] * invM2;
            Q -= frac * frac;
          }
          bestModularity = Q;
        }
        break;
      }

      // Compact community IDs into [0, numComms - 1] and group nodes by
      // community
      std::vector<int> remap(curN, -1);
      std::vector<int> commNodePtrs;
      commNodePtrs.reserve(curN + 1);
      commNodePtrs.push_back(0);
      int numComms = 0;

      for (int u = 0; u < curN; u++) {
        int c = comm[u];
        if (remap[c] == -1) {
          remap[c] = numComms++;
          commNodePtrs.push_back(0);
        }
        int newC = remap[c];
        comm[u] = newC;
        commNodePtrs[newC + 1]++;
      }

      for (int c = 0; c < numComms; c++) commNodePtrs[c + 1] += commNodePtrs[c];
      std::vector<int> commNodes(curN);
      std::vector<int> writePos = commNodePtrs;
      for (int u = 0; u < curN; u++) commNodes[writePos[comm[u]]++] = u;

      // Exact modularity Q and linear-time super-node CSR coarsening
      std::vector<double> nextSelfLoops(numComms, 0.0);
      std::vector<int> nextPtrs(numComms + 1, 0);
      std::vector<int> nextTargets;
      std::vector<double> nextWeights;
      size_t maxSuperEdges =
          static_cast<size_t>(numComms) * static_cast<size_t>(numComms - 1);
      size_t estEdges =
          std::min(static_cast<size_t>(curPtrs[curN]), maxSuperEdges);
      nextTargets.reserve(estEdges);
      nextWeights.reserve(estEdges);

      double Q = 0.0;
      for (int c = 0; c < numComms; c++) {
        double inW = 0.0;
        double totW = 0.0;
        touched.clear();

        for (int idx = commNodePtrs[c]; idx < commNodePtrs[c + 1]; idx++) {
          int u = commNodes[idx];
          totW += k[u];
          if (!useBase) inW += selfLoops[u];

          for (int i = curPtrs[u]; i < curPtrs[u + 1]; i++) {
            int cv = comm[curTargets[i]];
            double w =
                useBase ? static_cast<double>(view.weights[i]) : lvlWeights[i];
            if (cv == c)
              inW += w;
            else {
              if (!commMark[cv]) {
                commMark[cv] = 1;
                commEdgeW[cv] = w;
                touched.push_back(cv);
              } else
                commEdgeW[cv] += w;
            }
          }
        }

        nextSelfLoops[c] = inW;
        double frac = totW * invM2;
        Q += (inW * invM2) - frac * frac;

        for (int cv : touched) {
          commMark[cv] = 0;
          nextTargets.push_back(cv);
          nextWeights.push_back(commEdgeW[cv]);
        }
        nextPtrs[c + 1] = static_cast<int>(nextTargets.size());
      }

      if (!firstLevel && Q <= bestModularity + 1e-7) break;

      bestModularity = Q;
      firstLevel = false;
      nFinalComms = numComms;
      for (int orig = 0; orig < nNodes; orig++)
        nodeToComm[orig] = comm[nodeToComm[orig]];

      if (numComms == curN) break;

      curN = numComms;
      lvlPtrs = std::move(nextPtrs);
      lvlTargets = std::move(nextTargets);
      lvlWeights = std::move(nextWeights);
      selfLoops = std::move(nextSelfLoops);
    }

    nodeMetrics.communityId = std::move(nodeToComm);
    globalMetrics.nCommunities = nFinalComms;
    globalMetrics.modularity = bestModularity;
  }

  // --------------------------------------------------------------------------
  // Heavy Metrics — Unified Parallel Brandes
  // --------------------------------------------------------------------------

  /**
   * @brief Computes betweenness centrality, node eccentricity, average
   * distance, component/global diameter, and average shortest-path length in a
   * single Brandes pass over unweighted hop distances.
   * @details Uses rescaled dependency accumulation over reverse CSR neighbors
   *          whose distance equals (dist[w] - 1) without dynamic predecessor
   *          lists. Thread-local buffers are reset per source and parallelized
   *          via OpenMP.
   * @param view Prebuilt simple undirected view of the graph.
   */
  void computeHeavyMetrics(const SimpleUndirectedView& view) {
    const int nNodes = graph->getNumNodes();
    const int nEdges = graph->getNumEdges();
    const auto& ptrs = graph->getPtrs();
    const auto& edges = graph->getEdges();

    nodeMetrics.resizeHeavy(nNodes);
    if (nNodes == 0) return;

    const bool useDirected = graph->isDirected() || graph->isMixed();

    std::vector<int> dirOutPtrs;
    std::vector<int> dirOutTargets;
    std::vector<int> inPtrs;
    std::vector<int> inTargets;

    if (useDirected) {
      dirOutPtrs.assign(nNodes + 1, 0);
      dirOutTargets.reserve(nEdges);
      std::vector<int> seen(nNodes, -1);

      for (int u = 0; u < nNodes; u++) {
        seen[u] = u;
        for (int i = ptrs[u]; i < ptrs[u + 1]; i++) {
          int v = edges[i].target;
          if (seen[v] == u) continue;
          seen[v] = u;
          dirOutTargets.push_back(v);
        }
        dirOutPtrs[u + 1] = static_cast<int>(dirOutTargets.size());
      }

      inPtrs.assign(nNodes + 1, 0);
      for (int v : dirOutTargets) inPtrs[v + 1]++;
      for (int u = 0; u < nNodes; u++) inPtrs[u + 1] += inPtrs[u];
      inTargets.resize(inPtrs[nNodes]);
      std::vector<int> wPos = inPtrs;
      for (int u = 0; u < nNodes; u++) {
        for (int i = dirOutPtrs[u]; i < dirOutPtrs[u + 1]; i++)
          inTargets[wPos[dirOutTargets[i]]++] = u;
      }
    }

    const int* outPtrs = useDirected ? dirOutPtrs.data() : view.ptrs.data();
    const int* outTargets =
        useDirected ? dirOutTargets.data() : view.targets.data();
    const int* backPtrs = useDirected ? inPtrs.data() : view.ptrs.data();
    const int* backTargets =
        useDirected ? inTargets.data() : view.targets.data();

    const int nComps = globalMetrics.nComponents;
    std::vector<double> compDistSum(nComps, 0.0);
    std::vector<uint64_t> compPairs(nComps, 0);
    std::vector<int> compDiam(nComps, 0);

    int maxThreads = 1;
    #ifdef _OPENMP
    if (nNodes >= 64) maxThreads = omp_get_max_threads();
    #endif

    std::vector<std::vector<double>> threadBetw(maxThreads);
    std::vector<std::vector<double>> threadCompDist(maxThreads);
    std::vector<std::vector<uint64_t>> threadCompPairs(maxThreads);
    std::vector<std::vector<int>> threadCompDiam(maxThreads);

    #pragma omp parallel if (nNodes >= 64)
    {
      int tid = 0;
      #ifdef _OPENMP
      tid = omp_get_thread_num();
      #endif

      std::vector<int> dist(nNodes, -1);
      std::vector<double> sigma(nNodes, 0.0);
      std::vector<double> delta(nNodes, 0.0);
      std::vector<int> order(nNodes);

      // First-touch allocation per thread preserves NUMA locality
      auto& localBetw = threadBetw[tid];
      auto& localCompDist = threadCompDist[tid];
      auto& localCompPairs = threadCompPairs[tid];
      auto& localCompDiam = threadCompDiam[tid];

      localBetw.assign(nNodes, 0.0);
      localCompDist.assign(nComps, 0.0);
      localCompPairs.assign(nComps, 0);
      localCompDiam.assign(nComps, 0);

      #pragma omp for schedule(static, 8)
      for (int s = 0; s < nNodes; s++) {
        int sStart = outPtrs[s];
        int sEnd = outPtrs[s + 1];
        if (sStart == sEnd) continue;

        int tail = 0;
        order[tail++] = s;
        dist[s] = 0;
        sigma[s] = 1.0;

        // Unrolled BFS level 0 (outTargets is loop-free and deduplicated)
        for (int i = sStart; i < sEnd; i++) {
          int w = outTargets[i];
          dist[w] = 1;
          sigma[w] = 1.0;
          order[tail++] = w;
        }

        const int firstDist2 = tail;
        int head = 1;
        uint64_t sumDist = static_cast<uint64_t>(firstDist2 - 1);

        // Forward BFS for distances >= 2
        while (head < tail) {
          int v = order[head++];
          int nextDist = dist[v] + 1;
          double sigmaV = sigma[v];
          int vStart = outPtrs[v];
          int vEnd = outPtrs[v + 1];

          for (int i = vStart; i < vEnd; i++) {
            int w = outTargets[i];
            int dw = dist[w];
            if (dw < 0) {
              dist[w] = nextDist;
              sigma[w] = sigmaV;
              order[tail++] = w;
              sumDist += static_cast<uint64_t>(nextDist);
            } else if (dw == nextDist)
              sigma[w] += sigmaV;
          }
        }

        int maxDist = dist[order[tail - 1]];
        int reachable = tail - 1;
        nodeMetrics.eccentricity[s] = maxDist;
        nodeMetrics.avgDistance[s] = static_cast<double>(sumDist) / reachable;

        int comp = nodeMetrics.componentId[s];
        localCompDist[comp] += static_cast<double>(sumDist);
        localCompPairs[comp] += static_cast<uint64_t>(reachable);
        if (maxDist > localCompDiam[comp]) localCompDiam[comp] = maxDist;

        // Backward rescaled dependency accumulation (skip entirely if maxDist
        // == 1)
        if (tail > firstDist2) {
          for (int idx = tail - 1; idx >= firstDist2; idx--) {
            int w = order[idx];
            double dw = delta[w];
            delta[w] = 0.0;

            double coeff = 1.0 / sigma[w];
            if (dw > 0.0) {
              localBetw[w] += sigma[w] * dw;
              coeff += dw;
            }

            int targetDist = dist[w] - 1;
            int wStart = backPtrs[w];
            int wEnd = backPtrs[w + 1];
            for (int i = wStart; i < wEnd; i++) {
              int v = backTargets[i];
              if (dist[v] == targetDist) delta[v] += coeff;
            }
          }

          // Level-1 nodes have sigma[w] == 1.0 and only source s as predecessor
          for (int idx = firstDist2 - 1; idx >= 1; idx--) {
            int w = order[idx];
            double dw = delta[w];
            if (dw > 0.0) {
              localBetw[w] += dw;
              delta[w] = 0.0;
            }
          }
        }

        // Reset visited distances only (sigma is overwritten on discovery,
        // delta is already zeroed)
        if (tail >= (nNodes >> 2))
          std::fill(dist.begin(), dist.end(), -1);
        else
          for (int idx = 0; idx < tail; idx++) dist[order[idx]] = -1;
      }
    }

    for (int t = 0; t < maxThreads; t++) {
        if (threadBetw[t].empty()) continue;
        for (int u = 0; u < nNodes; u++) nodeMetrics.betweenness[u] += threadBetw[t][u];
        for (int c = 0; c < nComps; c++) {
          compDistSum[c] += threadCompDist[t][c];
          compPairs[c] += threadCompPairs[t][c];
          if (threadCompDiam[t][c] > compDiam[c]) compDiam[c] = threadCompDiam[t][c];
        }
    }


    if (!useDirected) {
      for (int u = 0; u < nNodes; u++) nodeMetrics.betweenness[u] *= 0.5;
    }

    double globalDistSum = 0.0;
    uint64_t globalPairs = 0;
    int globalDiam = 0;

    for (int c = 0; c < nComps; c++) {
      componentMetrics[c].diameter = compDiam[c];
      componentMetrics[c].avgPathLength =
          (compPairs[c] > 0)
              ? (compDistSum[c] / static_cast<double>(compPairs[c]))
              : 0.0;
      globalDistSum += compDistSum[c];
      globalPairs += compPairs[c];
      if (compDiam[c] > globalDiam) globalDiam = compDiam[c];
    }

    globalMetrics.diameter = globalDiam;
    globalMetrics.avgPathLength =
        (globalPairs > 0) ? (globalDistSum / static_cast<double>(globalPairs))
                          : 0.0;
  }

 public:
  /// @brief Default constructor creating an unbound metrics object.
  GraphMetrics() = default;

  /**
   * @brief Constructs metrics bound to @p g and computes up to @p tier.
   * @param g    Immutable CSR graph to analyze (must outlive this object).
   * @param tier Target MetricTier to precompute upon construction.
   */
  explicit GraphMetrics(std::shared_ptr<const Graph> g, MetricTier tier = MetricTier::Full)
      : graph(std::move(g)) {
    compute(tier);
  }

  /// @brief Default copy constructor.
  GraphMetrics(const GraphMetrics&) = default;

  /// @brief Default move constructor.
  GraphMetrics(GraphMetrics&&) noexcept = default;

  /// @brief Default move assignment operator.
  GraphMetrics& operator=(GraphMetrics&&) noexcept = default;

  /// @brief Deleted copy assignment operator to prevent accidental expensive
  /// copies.
  GraphMetrics& operator=(const GraphMetrics&) = delete;

  /**
   * @brief Incrementally computes topological metrics up to @p targetTier.
   * @details Skips any tiers already computed. Shares a single temporary
   *          SimpleUndirectedView when both Fast and Intermediate tiers run.
   * @param targetTier Desired metric tier.
   */
  void compute(MetricTier targetTier) {
    if (!graph || targetTier <= computedTier) return;
    if (graph->getNumNodes() == 0) {
      computedTier = targetTier;
      return;
    }

    const bool needSimpleView =
        (computedTier < MetricTier::Fast && targetTier >= MetricTier::Fast) ||
        (computedTier < MetricTier::Intermediate && targetTier >= MetricTier::Intermediate) ||
        ((computedTier < MetricTier::Full && targetTier >= MetricTier::Full) &&
         !(graph->isDirected() || graph->isMixed()));

    SimpleUndirectedView view;
    if (needSimpleView) view = buildSimpleUndirectedView();

    if (computedTier < MetricTier::Fast && targetTier >= MetricTier::Fast) {
      computeFastMetrics(view);
      computedTier = MetricTier::Fast;
    }
    if (computedTier < MetricTier::Intermediate &&
        targetTier >= MetricTier::Intermediate) {
      computeIntermediateMetrics(view);
      computedTier = MetricTier::Intermediate;
    }
    if (computedTier < MetricTier::Full && targetTier >= MetricTier::Full) {
      computeHeavyMetrics(view);
      computedTier = MetricTier::Full;
    }
  }

  // --------------------------------------------------------------------------
  // Read-Only Metric Accessors
  // --------------------------------------------------------------------------

  /// @brief Returns shared pointer to the bound Graph (or nullptr if unbound).
  const std::shared_ptr<const Graph>& getGraph() const noexcept { return graph; }

  /// @brief Returns the highest MetricTier currently computed.
  MetricTier getComputedTier() const noexcept { return computedTier; }

  /// @brief Returns per-node metrics in Structure-of-Arrays (SoA) layout.
  const NodeMetrics& getNodeMetrics() const noexcept { return nodeMetrics; }

  /// @brief Returns per-component aggregated metrics.
  const std::vector<ComponentMetrics>& getComponentMetrics() const noexcept {
    return componentMetrics;
  }

  /// @brief Returns global graph-level metrics and distributions.
  const GlobalMetrics& getGlobalMetrics() const noexcept {
    return globalMetrics;
  }

  /// @brief Returns derived edge flags parallel to @ref Graph::getEdges.
  const std::vector<uint8_t>& getEdgeFlags() const noexcept {
    return edgeFlags;
  }

  /// @brief Returns true if CSR edge @p edgeIdx is a bridge (requires Fast
  /// tier).
  bool isEdgeBridge(int edgeIdx) const noexcept {
    assert(computedTier >= MetricTier::Fast &&
           edgeIdx >= 0 && edgeIdx < static_cast<int>(edgeFlags.size()));
    return (edgeFlags[edgeIdx] & EDGE_BRIDGE) != 0;
  }

  /// @brief Returns true if vertex @p u is classified as a hub (requires Fast
  /// tier).
  bool isHub(int u) const noexcept { return nodeMetrics.isHub(u); }

  /// @brief Returns true if vertex @p u is a leaf (requires Fast tier).
  bool isLeaf(int u) const noexcept { return nodeMetrics.isLeaf(u); }

  /// @brief Returns true if vertex @p u is an articulation point (requires Fast
  /// tier).
  bool isArticulationPoint(int u) const noexcept {
    return nodeMetrics.isArticulationPoint(u);
  }

  // --------------------------------------------------------------------------
  // Stream Output
  // --------------------------------------------------------------------------

  /**
   * @brief Stream insertion operator printing a concise topological summary.
   * @param out Output stream.
   * @param m   GraphMetrics instance to print.
   * @return std::ostream& Reference to the output stream.
   */
  friend std::ostream& operator<<(std::ostream& out, const GraphMetrics& m) {
    const auto oldFlags = out.flags();
    const auto oldPrec = out.precision();

    out << "==================================================================="
           "\n";
    if (!m.graph) {
      out << "GraphMetrics: <unbound>\n";
      out << "================================================================="
             "==\n";
      out.flags(oldFlags);
      out.precision(oldPrec);
      return out;
    }

    const Graph& g = *m.graph;
    const auto& gm = m.globalMetrics;

    out << "GraphMetrics: " << g.getName() << " | V=" << g.getNumNodes()
        << " | E_logical=" << g.getNumLogicalEdges()
        << " | E_csr=" << g.getNumEdges() << "\n";

    if (m.computedTier == MetricTier::None) {
      out << "Tier: None (no topological metrics computed)\n";
      out << "================================================================="
             "==\n";
      out.flags(oldFlags);
      out.precision(oldPrec);
      return out;
    }

    out << std::fixed << std::setprecision(4) << "Bipartite=" << gm.isBipartite
        << " | Components=" << gm.nComponents
        << " (GiantFrac=" << gm.giantComponentFraction << ")\n"
        << "<k>=" << gm.avgDegree << " | max(k)=" << gm.maxDegree
        << " | sigma_k=" << gm.degreeStdDev << " | <k^2>=" << gm.secondMoment
        << " | <k^2>/<k>=" << gm.heterogeneityRatio << "\n"
        << "Bridges=" << gm.totalBridges
        << " | ArticPts=" << gm.totalArticulationPoints << "\n";

    if (m.computedTier >= MetricTier::Intermediate) {
      out << "<C>=" << gm.avgClustering << " | C_delta=" << gm.globalClustering
          << " | Assort=" << gm.assortativity << " | Comms=" << gm.nCommunities
          << " (Q=" << gm.modularity << ")\n";
    }
    if (m.computedTier >= MetricTier::Full) {
      out << "Diameter=" << gm.diameter << " | <d>=" << gm.avgPathLength
          << "\n";
    }
    out << "==================================================================="
           "\n";

    out.flags(oldFlags);
    out.precision(oldPrec);
    return out;
  }
};

#endif  // GRAPHMETRICS_HPP
