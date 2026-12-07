/**
 * @file Graph.hpp
 * @brief Immutable Compressed Sparse Row (CSR) static graph representation.
 * @details Supports undirected, directed, mixed, weighted, unweighted, and
 *          negative-weight static graphs. Designed for high cache locality
 *          via a 16-byte Edge struct and two-pass counting-sort construction.
 */

#ifndef GRAPH_HPP
#define GRAPH_HPP

#include <algorithm>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <cstddef>


/**
 * @class GraphIO
 * @brief Fast serializer and deserializer for Graph and GraphMetrics (.gpm format).
 */
class GraphIO;

// ============================================================================
// Core CSR Edge Structures
// ============================================================================

/**
 * @struct RawEdge
 * @brief Temporary edge record used during parsing and CSR construction.
 */
struct RawEdge {
  int source;     ///< 0-indexed source vertex ID.
  int target;     ///< 0-indexed target vertex ID.
  float weight;   ///< Edge weight (may be negative).
  bool directed;  ///< True if directed ('D'), false if undirected ('U').
};

/**
 * @struct Edge
 * @brief Compact 16-byte CSR edge entry (4 edges per 64-byte cache line).
 * @details Optimized for metaheuristic traversal with direct access to source,
 *          target, reverse twin index, and edge weight.
 */
struct Edge {
  int source;          ///< ID of the source node.
  int target;          ///< ID of the target node.
  int reverseEdgePtr;  ///< CSR index of the reverse edge, or -1 for directed edges.
  float weight;        ///< Weight associated with this edge.
};

// ============================================================================
// Main Static CSR Graph Class
// ============================================================================

/**
 * @class Graph
 * @brief Immutable Compressed Sparse Row (CSR) representation of a static graph.
 * @details Built in two linear passes via counting sort without nested adjacency
 *          vectors. Exposes read-only accessors for metaheuristics and external
 *          topological analysis modules (such as GraphMetrics).
 */
class Graph {
 private:
  friend class GraphIO;
  
  std::string name;                ///< Instance identifier from the NAME header.
  std::vector<int> ptrs;           ///< CSR row offset array of size (nNodes + 1).
  std::vector<Edge> edges;         ///< Contiguous array of CSR edges of size nEdges.

  double totalWeight = 0.0;        ///< Sum of weights across all logical edges.
  float minEdgeWeight = 0.0f;      ///< Minimum logical edge weight (0.0 if no edges).
  float maxEdgeWeight = 0.0f;      ///< Maximum logical edge weight (0.0 if no edges).

  int nNodes = 0;                  ///< Number of vertices V.
  int nEdges = 0;                  ///< Number of stored CSR edge entries.
  int nLogicalEdges = 0;           ///< Number of logical edges declared in the instance.

  bool directed = false;           ///< True if all edges are directed ('D').
  bool mixed = false;              ///< True if both 'U' and 'D' edges are present.
  bool weighted = false;           ///< True if any edge weight differs from 1.0.
  bool negativeWeights = false;    ///< True if any edge has a negative weight.
  bool selfLoops = false;          ///< True if any edge has source == target.
  bool parallelEdges = false;      ///< True if duplicate targets exist in any CSR row.

  /**
   * @brief Builds the static CSR representation directly from raw edges using
   *        a two-pass counting sort and links reverse pointers on the fly
   *        during in-place row sorting
   * @param rawEdges  List of raw edges (0-indexed).
   * @param numNodes  Total number of vertices (must be positive).
   * @param graphName Instance identifier.
   * @throws std::runtime_error If @p numNodes <= 0 or any edge endpoint is out of bounds.
   */
  void buildCSR(const std::vector<RawEdge>& rawEdges, int numNodes, std::string graphName) {
    if (numNodes <= 0) throw std::runtime_error("Number of nodes must be positive.");

    name = std::move(graphName);
    nNodes = numNodes;
    nLogicalEdges = static_cast<int>(rawEdges.size());
    totalWeight = 0.0;
    minEdgeWeight = rawEdges.empty() ? 0.0f : rawEdges[0].weight;
    maxEdgeWeight = rawEdges.empty() ? 0.0f : rawEdges[0].weight;

    directed = false;
    mixed = false;
    weighted = false;
    negativeWeights = false;
    selfLoops = false;
    parallelEdges = false;

    bool hasDir = false;
    bool hasUndir = false;
    ptrs.assign(nNodes + 1, 0);

    // Validate endpoints, collect intrinsic stats, and count CSR row degrees
    for (const auto& e : rawEdges) {
      if (e.source < 0 || e.source >= nNodes || e.target < 0 || e.target >= nNodes)
        throw std::runtime_error("Edge index out of bounds.");

      totalWeight += e.weight;
      if (e.weight < minEdgeWeight) minEdgeWeight = e.weight;
      if (e.weight > maxEdgeWeight) maxEdgeWeight = e.weight;
      if (e.weight < 0.0f) negativeWeights = true;
      if (e.weight != 1.0f) weighted = true;

      if (e.directed) {
        hasDir = true;
        ptrs[e.source + 1]++;
      } 
      else {
        hasUndir = true;
        ptrs[e.source + 1]++;
        if (e.source != e.target) ptrs[e.target + 1]++;
      }

      if (e.source == e.target) selfLoops = true;
    }

    directed = hasDir && !hasUndir;
    mixed = hasDir && hasUndir;

    // Prefix sum for CSR row offsets
    for (int u = 0; u < nNodes; u++) ptrs[u + 1] += ptrs[u];
    nEdges = ptrs[nNodes];

    edges.resize(nEdges);
    std::vector<int> writePos = ptrs;

    // Scatter edges (-1 = directed, -2 = undirected awaiting reverse link)
    for (const auto& e : rawEdges) {
      int revTag = e.directed ? -1 : -2;
      int posU = writePos[e.source]++;
      edges[posU] = {e.source, e.target, revTag, e.weight};

      if (!e.directed && e.source != e.target) {
        int posV = writePos[e.target]++;
        edges[posV] = {e.target, e.source, -2, e.weight};
      }
    }

    // Sort each row in-place and link reverse pointers on the fly in O(V + E)
    std::vector<int> nextMatch(nNodes);

    for (int u = 0; u < nNodes; u++) {
      int start = ptrs[u];
      int end = ptrs[u + 1];

      if (end - start > 1)
        std::sort(edges.begin() + start, edges.begin() + end,
                  [](const Edge& a, const Edge& b) {
                    if (a.target != b.target) return a.target < b.target;
                    bool aDir = (a.reverseEdgePtr == -1);
                    bool bDir = (b.reverseEdgePtr == -1);
                    if (aDir != bDir) return aDir < bDir;
                    return a.weight < b.weight;
                  });

      nextMatch[u] = end;

      for (int i = start; i < end; i++) {
        if (i > start && edges[i].target == edges[i - 1].target)
          parallelEdges = true;

        if (edges[i].reverseEdgePtr == -1) continue;

        int v = edges[i].target;
        if (v < u) {
          while (edges[nextMatch[v]].reverseEdgePtr == -1) nextMatch[v]++;
          int rev = nextMatch[v]++;
          edges[i].reverseEdgePtr = rev;
          edges[rev].reverseEdgePtr = i;
        } 
        else if (v == u) edges[i].reverseEdgePtr = i;
        else if (nextMatch[u] == end) nextMatch[u] = i;
      }
    }
  }

 public:
  /// @brief Default constructor creating an empty graph.
  Graph() = default;

  /**
   * @brief Constructs a static CSR graph from raw edge records.
   * @param rawEdges  Vector of RawEdge entries (supports 'U' and 'D', 0-indexed).
   * @param numNodes  Total number of vertices in the graph (must be positive).
   * @param graphName Optional instance identifier.
   * @throws std::runtime_error If @p numNodes <= 0 or any edge endpoint is out of bounds.
   */
  Graph(const std::vector<RawEdge>& rawEdges, int numNodes,
        std::string graphName = "unnamed") {
    buildCSR(rawEdges, numNodes, std::move(graphName));
  }

  /// @brief Default copy constructor (explicit deep copy).
  Graph(const Graph&) = default;

  /// @brief Default move constructor (zero-cost transfer).
  Graph(Graph&&) noexcept = default;

  /// @brief Default move assignment operator (zero-cost transfer).
  Graph& operator=(Graph&&) noexcept = default;

  /// @brief Deleted copy assignment operator to prevent accidental expensive copies.
  Graph& operator=(const Graph&) = delete;

  // --------------------------------------------------------------------------
  // Read-Only CSR and Intrinsic Property Accessors
  // --------------------------------------------------------------------------

  /// @brief Returns the instance name.
  const std::string& getName() const noexcept { return name; }

  /// @brief Returns the CSR row offset array of size (V + 1).
  const std::vector<int>& getPtrs() const noexcept { return ptrs; }

  /// @brief Returns the contiguous array of CSR edges.
  const std::vector<Edge>& getEdges() const noexcept { return edges; }

  /// @brief Returns the number of vertices V.
  int getNumNodes() const noexcept { return nNodes; }

  /// @brief Returns the number of stored CSR edge entries.
  int getNumEdges() const noexcept { return nEdges; }

  /// @brief Returns the number of logical edges declared in the instance.
  int getNumLogicalEdges() const noexcept { return nLogicalEdges; }

  /// @brief Returns the starting CSR index of vertex @p u's adjacency range.
  int getRowStart(int u) const noexcept { return ptrs[u]; }

  /// @brief Returns the past-the-end CSR index of vertex @p u's adjacency range.
  int getRowEnd(int u) const noexcept { return ptrs[u + 1]; }

  /**
   * @brief Returns the number of CSR entries outgoing from vertex @p u.
   * @details Equals the total degree in undirected graphs, or the out-degree
   *          plus incident undirected edges in directed/mixed graphs.
   * @param u 0-indexed vertex ID.
   * @return int Row length in the CSR array.
   */
  int getDegree(int u) const noexcept { return ptrs[u + 1] - ptrs[u]; }

  /// @brief Returns true if the CSR entry at @p edgeIdx is a directed edge ('D').
  bool isEdgeDirected(int edgeIdx) const noexcept {
    return edges[edgeIdx].reverseEdgePtr == -1;
  }

  /// @brief Returns the sum of weights across all logical edges.
  double getTotalWeight() const noexcept { return totalWeight; }

  /// @brief Returns the minimum logical edge weight (0.0 if the graph has no edges).
  float getMinEdgeWeight() const noexcept { return minEdgeWeight; }

  /// @brief Returns the maximum logical edge weight (0.0 if the graph has no edges).
  float getMaxEdgeWeight() const noexcept { return maxEdgeWeight; }

  /// @brief Returns true if all edges in the graph are directed.
  bool isDirected() const noexcept { return directed; }

  /// @brief Returns true if the graph contains both directed and undirected edges.
  bool isMixed() const noexcept { return mixed; }

  /// @brief Returns true if any edge weight differs from 1.0.
  bool isWeighted() const noexcept { return weighted; }

  /// @brief Returns true if any edge has a negative weight.
  bool hasNegativeWeights() const noexcept { return negativeWeights; }

  /// @brief Returns true if the graph contains at least one self-loop.
  bool hasSelfLoops() const noexcept { return selfLoops; }

  /// @brief Returns true if any CSR row contains duplicate target vertices.
  bool hasParallelEdges() const noexcept { return parallelEdges; }

  // --------------------------------------------------------------------------
  // Stream I/O
  // --------------------------------------------------------------------------

  /**
   * @brief Stream extraction operator parsing a `.gph` instance.
   * @details Expects the whitespace-delimited `.gph` format:
   * @code
   *   NAME    <instance_name>
   *   NODES   <num_nodes>
   *   EDGES   <num_edges>
   *   TYPE    SOURCE  TARGET  WEIGHT
   *   U|D     <u>     <v>     <w>
   * @endcode   
   * @param in Input stream containing the graph instance.
   * @param gph Target Graph object to overwrite via move assignment.
   * @return std::istream& Reference to the input stream.
   * @throws std::runtime_error If NODES <= 0, an edge record is malformed, or
   *                            any vertex index is out of bounds.
   */
  friend std::istream& operator>>(std::istream& in, Graph& gph) {
    std::string graphName = "unnamed";
    int numNodes = 0;
    int expectedEdges = 0;
    std::vector<RawEdge> rawEdges;

    std::string line;
    bool readingEdges = false;

    while (std::getline(in, line)) {
      if (line.empty()) continue;
      std::istringstream iss(line);
      std::string token;
      if (!(iss >> token)) continue;

      if (!readingEdges) {
        if (token == "NAME") {
          std::string rest;
          std::getline(iss, rest);
          size_t first = rest.find_first_not_of(" \t\r");
          if (first != std::string::npos) {
            size_t last = rest.find_last_not_of(" \t\r");
            graphName = rest.substr(first, last - first + 1);
          }
        }
        else if (token == "NODES") iss >> numNodes;
        else if (token == "EDGES") {
          if (iss >> expectedEdges && expectedEdges > 0)
            rawEdges.reserve(static_cast<size_t>(expectedEdges));
        }
        else if (token == "TYPE") readingEdges = true;
      } 
      else
        if (token == "U" || token == "D") {
          int u, v;
          float w;
          if (!(iss >> u >> v >> w)) throw std::runtime_error("Malformed edge line: " + line);
          rawEdges.push_back({u, v, w, token == "D"});
        }
    }

    gph = Graph(rawEdges, numNodes, std::move(graphName));
    return in;
  }

  /**
   * @brief Stream insertion operator printing a concise structural summary.
   * @param out Output stream.
   * @param g   Graph instance to print.
   * @return std::ostream& Reference to the output stream.
   */
  friend std::ostream& operator<<(std::ostream& out, const Graph& g) {
    const auto oldFlags = out.flags();
    const auto oldPrec = out.precision();
    out << "===================================================================\n";
    out << "Graph: " << g.name << " | V=" << g.nNodes
        << " | E_logical=" << g.nLogicalEdges << " | E_csr=" << g.nEdges << "\n";
    out << std::fixed << std::setprecision(4)
        << "Weights: Total=" << g.totalWeight
        << " | Min=" << g.minEdgeWeight
        << " | Max=" << g.maxEdgeWeight << "\n";
    out << "Type: "
        << (g.mixed ? "Mixed" : (g.directed ? "Directed" : "Undirected"))
        << " | Weighted=" << g.weighted
        << " | NegWeights=" << g.negativeWeights
        << " | SelfLoops=" << g.selfLoops
        << " | Parallel=" << g.parallelEdges << "\n";
    out << "===================================================================\n";
    out.flags(oldFlags);
    out.precision(oldPrec);
    return out;
  }
};

#endif  // GRAPH_HPP
