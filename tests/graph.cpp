#include "Tests.hpp"

#include "../utils/Graph.hpp"

#include <cassert>
#include <cmath>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

static bool approxEqual(double a, double b, double eps = 1e-4) {
  return std::abs(a - b) <= eps;
}

/**
 * @brief Validates every structural invariant of the immutable CSR representation.
 */
static void verifyCSRInvariants(const Graph& g) {
  const int V = g.getNumNodes();
  const int E = g.getNumEdges();
  const auto& ptrs = g.getPtrs();
  const auto& edges = g.getEdges();

  assert(V > 0);
  assert(static_cast<int>(ptrs.size()) == V + 1);
  assert(ptrs[0] == 0);
  assert(ptrs[V] == E);
  assert(static_cast<int>(edges.size()) == E);

  bool sawDir = false;
  bool sawUndir = false;
  bool sawSelfLoop = false;
  bool sawParallel = false;
  bool sawWeighted = false;
  bool sawNeg = false;

  int countedLogical = 0;
  double countedWeight = 0.0;
  float minW = 0.0f;
  float maxW = 0.0f;
  bool hasAnyEdge = false;

  for (int u = 0; u < V; ++u) {
    int start = g.getRowStart(u);
    int end = g.getRowEnd(u);
    assert(start == ptrs[u]);
    assert(end == ptrs[u + 1]);
    assert(start <= end);
    assert(g.getDegree(u) == end - start);

    for (int i = start; i < end; ++i) {
      const Edge& e = edges[i];
      assert(e.source == u);
      assert(e.target >= 0 && e.target < V);
      assert(e.reverseEdgePtr != -2);  // Sentinel must never leak out of buildCSR

      // Verify row sorting: (target, isDirected, weight)
      if (i > start) {
        const Edge& prev = edges[i - 1];
        assert(prev.target <= e.target);
        if (prev.target == e.target) {
          sawParallel = true;
          bool prevDir = g.isEdgeDirected(i - 1);
          bool currDir = g.isEdgeDirected(i);
          assert(prevDir <= currDir);
          if (prevDir == currDir) {
            assert(prev.weight <= e.weight);
          }
        }
      }

      if (e.source == e.target) sawSelfLoop = true;

      if (g.isEdgeDirected(i)) {
        sawDir = true;
        assert(e.reverseEdgePtr == -1);
        countedLogical++;
        countedWeight += e.weight;
      } else {
        sawUndir = true;
        int rev = e.reverseEdgePtr;
        assert(rev >= 0 && rev < E);
        assert(!g.isEdgeDirected(rev));
        assert(edges[rev].reverseEdgePtr == i);
        assert(edges[rev].source == e.target);
        assert(edges[rev].target == e.source);
        assert(edges[rev].weight == e.weight);

        if (e.source == e.target) {
          assert(rev == i);
          countedLogical++;
          countedWeight += e.weight;
        } else if (i < rev) {
          countedLogical++;
          countedWeight += e.weight;
        }
      }

      if (!hasAnyEdge) {
        minW = maxW = e.weight;
        hasAnyEdge = true;
      } else {
        if (e.weight < minW) minW = e.weight;
        if (e.weight > maxW) maxW = e.weight;
      }
      if (e.weight != 1.0f) sawWeighted = true;
      if (e.weight < 0.0f) sawNeg = true;
    }
  }

  assert(g.getNumLogicalEdges() == countedLogical);
  assert(approxEqual(g.getTotalWeight(), countedWeight));
  assert(g.getMinEdgeWeight() == minW);
  assert(g.getMaxEdgeWeight() == maxW);
  assert(g.isDirected() == (sawDir && !sawUndir));
  assert(g.isMixed() == (sawDir && sawUndir));
  assert(g.hasSelfLoops() == sawSelfLoop);
  assert(g.hasParallelEdges() == sawParallel);
  assert(g.isWeighted() == sawWeighted);
  assert(g.hasNegativeWeights() == sawNeg);
}

static void testConstructionAndBasics() {
  std::cout << "[Test] Construction and Basics...";

  static_assert(sizeof(Edge) == 16, "Edge struct should remain 16 bytes for cache locality");

  // Undirected path: 0-1 (10.0), 1-2 (5.0)
  Graph g({{0, 1, 10.0f, false}, {1, 2, 5.0f, false}}, 3, "basic_path");
  verifyCSRInvariants(g);

  assert(g.getName() == "basic_path");
  assert(g.getNumNodes() == 3);
  assert(g.getNumLogicalEdges() == 2);
  assert(g.getNumEdges() == 4);
  assert(approxEqual(g.getTotalWeight(), 15.0));
  assert(g.getMinEdgeWeight() == 5.0f);
  assert(g.getMaxEdgeWeight() == 10.0f);
  assert(!g.isDirected());
  assert(!g.isMixed());
  assert(g.isWeighted());
  assert(!g.hasNegativeWeights());
  assert(!g.hasSelfLoops());
  assert(!g.hasParallelEdges());

  std::vector<int> expectedPtrs = {0, 1, 3, 4};
  assert(g.getPtrs() == expectedPtrs);

  std::cout << " -> Passed." << std::endl;
}

static void testDirectedGraph() {
  std::cout << "[Test] Directed Graph & Anti-Parallel Arcs...";

  // Anti-parallel arcs (0->1 and 1->0) are NOT parallel edges in the same row
  Graph g({{0, 1, 1.0f, true}, {1, 0, 1.0f, true}, {1, 2, 1.0f, true}}, 3, "dir_test");
  verifyCSRInvariants(g);

  assert(g.isDirected());
  assert(!g.isMixed());
  assert(!g.isWeighted());
  assert(!g.hasParallelEdges());
  assert(g.getNumLogicalEdges() == 3);
  assert(g.getNumEdges() == 3);
  assert(g.getDegree(0) == 1);
  assert(g.getDegree(1) == 2);
  assert(g.getDegree(2) == 0);

  std::cout << " -> Passed." << std::endl;
}

static void testMixedParallelAndSelfLoops() {
  std::cout << "[Test] Mixed, Parallel Edges, Self-Loops & Isolated Nodes...";

  // Exercises nextMatch tie-breaking:
  // - Parallel undirected edges with distinct weights inserted out of order
  // - Mixed U and D edges between the same endpoints
  // - Both U and D self-loops on the same node
  // - Isolated nodes (0 and 4)
  std::vector<RawEdge> raw = {
      {3, 1, 10.0f, false},
      {1, 3, 2.0f, false},
      {1, 3, 5.0f, false},
      {1, 3, 1.0f, true},
      {3, 1, 7.0f, true},
      {2, 2, 4.0f, false},
      {2, 2, -3.0f, true},
      {2, 3, 8.0f, false},
      {1, 2, 6.0f, true},
  };

  Graph g(raw, 5, "mixed_stress");
  verifyCSRInvariants(g);

  assert(g.isMixed());
  assert(!g.isDirected());
  assert(g.hasSelfLoops());
  assert(g.hasParallelEdges());
  assert(g.hasNegativeWeights());
  assert(g.getDegree(0) == 0);  // Isolated at start
  assert(g.getDegree(4) == 0);  // Isolated at end
  assert(g.getNumLogicalEdges() == 9);
  assert(g.getNumEdges() == 13);  // 4 U (u!=v) * 2 + 1 U self-loop + 4 D

  std::cout << " -> Passed." << std::endl;
}

static void testWeightsAndEdgeCases() {
  std::cout << "[Test] Weights & Edge Cases (Empty, Single Node, All Negative)...";

  // Edgeless graph
  Graph gEmpty({}, 4, "edgeless");
  verifyCSRInvariants(gEmpty);
  assert(gEmpty.getNumNodes() == 4);
  assert(gEmpty.getNumEdges() == 0);
  assert(gEmpty.getTotalWeight() == 0.0);
  assert(gEmpty.getMinEdgeWeight() == 0.0f);
  assert(gEmpty.getMaxEdgeWeight() == 0.0f);
  assert(!gEmpty.isDirected() && !gEmpty.isMixed() && !gEmpty.isWeighted());

  // Single vertex with undirected self-loop
  Graph gSingle({{0, 0, 1.0f, false}}, 1, "single_loop");
  verifyCSRInvariants(gSingle);
  assert(gSingle.getNumEdges() == 1);
  assert(gSingle.getEdges()[0].reverseEdgePtr == 0);
  assert(!gSingle.isWeighted());
  assert(gSingle.hasSelfLoops());

  // All negative weights (ensures maxEdgeWeight is not stuck at 0.0)
  Graph gNeg({{0, 1, -10.0f, false}, {1, 2, -2.5f, false}}, 3, "all_neg");
  verifyCSRInvariants(gNeg);
  assert(gNeg.hasNegativeWeights());
  assert(gNeg.getMinEdgeWeight() == -10.0f);
  assert(gNeg.getMaxEdgeWeight() == -2.5f);

  std::cout << " -> Passed." << std::endl;
}

static void testStreamIO() {
  std::cout << "[Test] Stream Parsing (operator>>) and Printing (operator<<)...";

  const std::string gphContent =
      "NAME    sample_mixed\n"
      "NODES   4\n"
      "EDGES   4\n"
      "\n"
      "TYPE    SOURCE  TARGET  WEIGHT\n"
      "U       0       1       2.5\n"
      "D       1       2       -1.0\n"
      "U       2       2       3.0\n"
      "U       3       0       4.0\n";

  std::istringstream iss(gphContent);
  Graph g;
  iss >> g;

  verifyCSRInvariants(g);
  assert(g.getName() == "sample_mixed");
  assert(g.getNumNodes() == 4);
  assert(g.getNumLogicalEdges() == 4);
  assert(g.isMixed());
  assert(g.hasSelfLoops());
  assert(g.hasNegativeWeights());
  assert(approxEqual(g.getTotalWeight(), 8.5));

  // Verify operator<< preserves stream flags and precision
  std::ostringstream oss;
  oss.precision(6);
  const auto flagsBefore = oss.flags();
  const auto precBefore = oss.precision();

  oss << g;

  assert(oss.flags() == flagsBefore);
  assert(oss.precision() == precBefore);
  assert(oss.str().find("sample_mixed") != std::string::npos);

  std::cout << " -> Passed." << std::endl;
}

static void testErrorHandling() {
  std::cout << "[Test] Error Handling (Exceptions)...";

  auto expectThrow = [](auto fn) {
    bool threw = false;
    try {
      fn();
    } catch (const std::runtime_error&) {
      threw = true;
    }
    assert(threw);
  };

  // Invalid vertex counts
  expectThrow([]() { Graph g({}, 0); });
  expectThrow([]() { Graph g({}, -3); });

  // Out-of-bounds endpoints
  expectThrow([]() { Graph g({{-1, 0, 1.0f, false}}, 3); });
  expectThrow([]() { Graph g({{0, 3, 1.0f, false}}, 3); });
  expectThrow([]() { Graph g({{3, 0, 1.0f, true}}, 3); });

  // Malformed .gph edge line
  expectThrow([]() {
    std::istringstream iss("NAME bad\nNODES 2\nEDGES 1\nTYPE S T W\nU 0 1\n");
    Graph g;
    iss >> g;
  });

  // Missing NODES header
  expectThrow([]() {
    std::istringstream iss("NAME no_nodes\nEDGES 0\nTYPE S T W\n");
    Graph g;
    iss >> g;
  });

  std::cout << " -> Passed." << std::endl;
}

static void testCopyAndMoveSemantics() {
  std::cout << "[Test] Copy and Move Semantics...";

  Graph orig({{0, 1, 3.0f, false}, {1, 2, 4.0f, true}}, 3, "copy_move");

  // Explicit copy constructor
  Graph copied(orig);
  verifyCSRInvariants(copied);
  assert(copied.getName() == orig.getName());
  assert(copied.getPtrs() == orig.getPtrs());
  assert(copied.getNumEdges() == orig.getNumEdges());

  // Move constructor
  Graph moved(std::move(copied));
  verifyCSRInvariants(moved);
  assert(moved.getName() == "copy_move");

  // Move assignment
  Graph assigned;
  assigned = std::move(moved);
  verifyCSRInvariants(assigned);
  assert(assigned.getNumEdges() == 3);

  std::cout << " -> Passed." << std::endl;
}

static void testRandomizedStress() {
  std::cout << "[Test] Randomized Mixed Multigraph Stress Test...";

  std::mt19937 rng(42);
  for (int trial = 0; trial < 20; ++trial) {
    int nNodes = 5 + (trial * 7) % 60;
    int nRaw = trial * 25;

    std::uniform_int_distribution<int> nodeDist(0, nNodes - 1);
    std::uniform_int_distribution<int> weightDist(-10, 20);
    std::bernoulli_distribution dirDist(0.4);

    std::vector<RawEdge> raw;
    raw.reserve(nRaw);
    for (int i = 0; i < nRaw; ++i) {
      raw.push_back({nodeDist(rng), nodeDist(rng),
                     static_cast<float>(weightDist(rng)) * 0.5f, dirDist(rng)});
    }

    Graph g(raw, nNodes, "rand_" + std::to_string(trial));
    verifyCSRInvariants(g);
  }

  std::cout << " -> Passed." << std::endl;
}

static void testPrint() {
  std::cout << "[Test] Printing (Visual Check)..." << std::endl;
  Graph g({{0, 1, 1.5f, false}, {1, 2, 2.5f, false}}, 3, "visual_check");
  std::cout << g << std::endl;
}

void graphTests() {
  std::cout << std::endl;
  std::cout << "========================================" << std::endl;
  std::cout << "      STARTING CSR GRAPH TEST SUITE     " << std::endl;
  std::cout << "========================================" << std::endl;

  testConstructionAndBasics();
  testDirectedGraph();
  testMixedParallelAndSelfLoops();
  testWeightsAndEdgeCases();
  testStreamIO();
  testErrorHandling();
  testCopyAndMoveSemantics();
  testRandomizedStress();
  testPrint();

  std::cout << "========================================" << std::endl;
  std::cout << "      ALL TESTS PASSED SUCCESSFULLY     " << std::endl;
  std::cout << "========================================" << std::endl;
}
