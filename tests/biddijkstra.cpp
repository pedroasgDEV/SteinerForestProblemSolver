#include "Tests.hpp"

#include "../utils/BidDijkstra.hpp"
#include "../utils/Graph.hpp"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <queue>
#include <random>
#include <stdexcept>
#include <utility>
#include <vector>

static bool approxEqual(float a, float b, float eps = 1e-4f) {
  return std::abs(a - b) <= eps;
}

/**
 * @brief Verifies that the returned CSR edge indices form a valid path matching
 *        the expected node sequence.
 */
static bool verifyPath(const Graph& g, const std::vector<int>& pathEdges,
                       const std::vector<int>& expectedNodes) {
  if (pathEdges.empty()) return expectedNodes.size() <= 1;
  if (pathEdges.size() != expectedNodes.size() - 1) return false;

  const auto& edges = g.getEdges();
  int expectedSource = expectedNodes[0];

  for (size_t i = 0; i < pathEdges.size(); ++i) {
    const int edgeIdx = pathEdges[i];
    if (edgeIdx < 0 || edgeIdx >= g.getNumEdges()) return false;
    const auto& edge = edges[edgeIdx];

    if (edge.source != expectedSource || edge.target != expectedNodes[i + 1])
      return false;

    expectedSource = edge.target;
  }
  return true;
}

/**
 * @brief Finds the CSR index of the first edge u -> v (or -1 if absent).
 */
static int findEdgeIdx(const Graph& g, int u, int v) {
  const auto& edges = g.getEdges();
  for (int i = g.getRowStart(u); i < g.getRowEnd(u); ++i) {
    if (edges[i].target == v) return i;
  }
  return -1;
}

/**
 * @brief Independent standard Dijkstra oracle for cross-validation.
 */
static float referenceDijkstra(const Graph& g, int source, int target,
                               const std::vector<uint8_t>* bridges = nullptr,
                               const std::vector<uint8_t>* ditchs = nullptr) {
  if (source == target) return 0.0f;

  const int V = g.getNumNodes();
  const auto& ptrs = g.getPtrs();
  const auto& edges = g.getEdges();

  std::vector<float> dist(V, std::numeric_limits<float>::infinity());
  using Pfi = std::pair<float, int>;
  std::priority_queue<Pfi, std::vector<Pfi>, std::greater<Pfi>> pq;

  dist[source] = 0.0f;
  pq.push({0.0f, source});

  while (!pq.empty()) {
    const auto [d, u] = pq.top();
    pq.pop();
    if (d > dist[u]) continue;
    if (u == target) return d;

    for (int i = ptrs[u]; i < ptrs[u + 1]; ++i) {
      if (ditchs && (*ditchs)[i]) continue;
      const float w = (bridges && (*bridges)[i]) ? 0.0f : edges[i].weight;
      const int v = edges[i].target;
      if (d + w < dist[v]) {
        dist[v] = d + w;
        pq.push({dist[v], v});
      }
    }
  }
  return -1.0f;
}

/**
 * @brief Validates path continuity, mask compliance, and exact cost against oracle.
 */
static void verifyPathResult(const Graph& g, int source, int target,
                             const std::pair<std::vector<int>, float>& res,
                             float expectedCost,
                             const std::vector<uint8_t>* bridges = nullptr,
                             const std::vector<uint8_t>* ditchs = nullptr) {
  if (expectedCost < 0.0f) {
    assert(res.first.empty());
    assert(res.second == -1.0f);
    return;
  }

  assert(approxEqual(res.second, expectedCost));
  const auto& edges = g.getEdges();
  int curr = source;
  float totalCost = 0.0f;

  for (int edgeIdx : res.first) {
    assert(edgeIdx >= 0 && edgeIdx < g.getNumEdges());
    assert(!ditchs || !(*ditchs)[edgeIdx]);
    assert(edges[edgeIdx].source == curr);
    totalCost += (bridges && (*bridges)[edgeIdx]) ? 0.0f : edges[edgeIdx].weight;
    curr = edges[edgeIdx].target;
  }

  assert(curr == target);
  assert(approxEqual(totalCost, expectedCost));
}

void bidirectionalDijkstraTests() {
  std::cout << "\n========================================" << std::endl;
  std::cout << "    STARTING BIDIRECTIONAL DIJKSTRA TEST" << std::endl;
  std::cout << "========================================" << std::endl;

  std::cout << "[Bi-DIJKSTRA] Simple Path & Same-Node Query... ";
  {
    auto g1 = std::make_shared<Graph>(
        std::vector<RawEdge>{{0, 1, 10.0f, false}, {1, 2, 10.0f, false}}, 3, "simple");
    BidirectionalDijkstraEngine engine(g1);

    auto res = engine.getShortPath(0, 2);
    assert(verifyPath(*g1, res.first, {0, 1, 2}));
    assert(approxEqual(res.second, 20.0f));

    auto same = engine.getShortPath(1, 1);
    assert(same.first.empty());
    assert(same.second == 0.0f);
  }
  std::cout << "Passed." << std::endl;

  std::cout << "[Bi-DIJKSTRA] Shortcut (Dense Check)... ";
  {
    auto g2 = std::make_shared<Graph>(
        std::vector<RawEdge>{
            {0, 1, 10.0f, false}, {1, 2, 10.0f, false}, {0, 2, 5.0f, false}},
        3, "shortcut");
    BidirectionalDijkstraEngine engine(g2);

    auto res = engine.getShortPath(0, 2);
    assert(verifyPath(*g2, res.first, {0, 2}));
    assert(approxEqual(res.second, 5.0f));
  }
  std::cout << "Passed." << std::endl;

  std::cout << "[Bi-DIJKSTRA] Unreachable... ";
  {
    auto g3 = std::make_shared<Graph>(
        std::vector<RawEdge>{{0, 1, 5.0f, false}, {2, 3, 5.0f, false}}, 4, "disconnected");
    BidirectionalDijkstraEngine engine(g3);

    auto res = engine.getShortPath(0, 3);
    assert(res.first.empty());
    assert(res.second == -1.0f);
  }
  std::cout << "Passed." << std::endl;

  std::cout << "[Bi-DIJKSTRA] Ditch & Bridge Masks (Undirected)... ";
  {
    auto g4 = std::make_shared<Graph>(
        std::vector<RawEdge>{{0, 1, 10.0f, false},
                             {1, 2, 10.0f, false},
                             {0, 3, 50.0f, false},
                             {3, 2, 50.0f, false}},
        4, "masks");
    BidirectionalDijkstraEngine engine(g4);
    const auto& edges = g4->getEdges();

    // Ditch Mask: block 0-1 (both directions for undirected consistency)
    std::vector<uint8_t> ditchMask(g4->getNumEdges(), 0);
    int blockedEdge = findEdgeIdx(*g4, 0, 1);
    assert(blockedEdge != -1);
    ditchMask[blockedEdge] = 1;
    ditchMask[edges[blockedEdge].reverseEdgePtr] = 1;

    auto resDitch = engine.getShortPath(0, 2, nullptr, &ditchMask);
    assert(verifyPath(*g4, resDitch.first, {0, 3, 2}));
    assert(approxEqual(resDitch.second, 100.0f));

    // Bridge Mask: make 0-3 and 3-2 zero-cost
    std::vector<uint8_t> bridgeMask(g4->getNumEdges(), 0);
    int free1 = findEdgeIdx(*g4, 0, 3);
    int free2 = findEdgeIdx(*g4, 3, 2);
    assert(free1 != -1 && free2 != -1);
    bridgeMask[free1] = 1;
    bridgeMask[free2] = 1;
    bridgeMask[edges[free1].reverseEdgePtr] = 1;
    bridgeMask[edges[free2].reverseEdgePtr] = 1;

    auto resBridge = engine.getShortPath(0, 2, &bridgeMask, nullptr);
    assert(verifyPath(*g4, resBridge.first, {0, 3, 2}));
    assert(approxEqual(resBridge.second, 0.0f));

    // Combined Bridge + Ditch on the same engine (also verifies token reuse)
    auto resBoth = engine.getShortPath(0, 2, &bridgeMask, &ditchMask);
    assert(verifyPath(*g4, resBoth.first, {0, 3, 2}));
    assert(approxEqual(resBoth.second, 0.0f));
  }
  std::cout << "Passed." << std::endl;

  std::cout << "[Bi-DIJKSTRA] Directed & Mixed Graphs (Asymmetric Paths)... ";
  {
    // Directed: 0 -> 1 (2), 1 -> 2 (3), 2 -> 0 (100), 0 -> 2 (10)
    auto gDir = std::make_shared<Graph>(
        std::vector<RawEdge>{{0, 1, 2.0f, true},
                             {1, 2, 3.0f, true},
                             {2, 0, 100.0f, true},
                             {0, 2, 10.0f, true}},
        3, "directed");
    BidirectionalDijkstraEngine engDir(gDir);

    auto fwd = engDir.getShortPath(0, 2);
    assert(verifyPath(*gDir, fwd.first, {0, 1, 2}));
    assert(approxEqual(fwd.second, 5.0f));

    auto rev = engDir.getShortPath(2, 0);
    assert(verifyPath(*gDir, rev.first, {2, 0}));
    assert(approxEqual(rev.second, 100.0f));

    // One-way unreachability: 2 -> 1 must go 2 -> 0 -> 1 (102), but block 2 -> 0
    std::vector<uint8_t> block20(gDir->getNumEdges(), 0);
    block20[findEdgeIdx(*gDir, 2, 0)] = 1;
    auto unreach = engDir.getShortPath(2, 1, nullptr, &block20);
    assert(unreach.first.empty() && unreach.second == -1.0f);

    // Mixed graph: undirected 0-1 (4), directed 1->2 (3), undirected 2-3 (2), directed 3->0 (1)
    auto gMix = std::make_shared<Graph>(
        std::vector<RawEdge>{{0, 1, 4.0f, false},
                             {1, 2, 3.0f, true},
                             {2, 3, 2.0f, false},
                             {3, 0, 1.0f, true}},
        4, "mixed");
    BidirectionalDijkstraEngine engMix(gMix);

    auto m1 = engMix.getShortPath(0, 3);
    assert(verifyPath(*gMix, m1.first, {0, 1, 2, 3}));
    assert(approxEqual(m1.second, 9.0f));

    auto m2 = engMix.getShortPath(3, 1);
    assert(verifyPath(*gMix, m2.first, {3, 0, 1}));
    assert(approxEqual(m2.second, 5.0f));
  }
  std::cout << "Passed." << std::endl;

  std::cout << "[Bi-DIJKSTRA] Parallel Edges, Self-Loops, Zero Weights & MaxHops... ";
  {
    auto gPar = std::make_shared<Graph>(
        std::vector<RawEdge>{{0, 0, 0.0f, false},
                             {0, 1, 15.0f, false},
                             {0, 1, 3.0f, false},
                             {1, 2, 0.0f, false},
                             {2, 3, 2.0f, false},
                             {0, 3, 50.0f, false}},
        4, "parallel_hops");
    BidirectionalDijkstraEngine eng(gPar);

    // Picks cheapest parallel edge (3.0) + zero-weight edge (0.0) + (2.0) = 5.0
    auto res = eng.getShortPath(0, 3);
    assert(verifyPath(*gPar, res.first, {0, 1, 2, 3}));
    assert(approxEqual(res.second, 5.0f));

    // maxHops == 0 -> unreachable for distinct vertices
    auto hop0 = eng.getShortPath(0, 3, nullptr, nullptr, 0);
    assert(hop0.first.empty() && hop0.second == -1.0f);

    // maxHops == 1 -> must take direct edge 0-3 (cost 50)
    auto hop1 = eng.getShortPath(0, 3, nullptr, nullptr, 1);
    assert(verifyPath(*gPar, hop1.first, {0, 3}));
    assert(approxEqual(hop1.second, 50.0f));
  }
  std::cout << "Passed." << std::endl;

  std::cout << "[Bi-DIJKSTRA] Error Handling (Null, Negative Weights, Out-of-Bounds)... ";
  {
    auto expectInvalidArg = [](auto fn) {
      bool threw = false;
      try {
        fn();
      } catch (const std::invalid_argument&) {
        threw = true;
      }
      assert(threw);
    };

    auto expectOutOfRange = [](auto fn) {
      bool threw = false;
      try {
        fn();
      } catch (const std::out_of_range&) {
        threw = true;
      }
      assert(threw);
    };

    // Null graph
    expectInvalidArg([]() { BidirectionalDijkstraEngine eng(nullptr); });

    // Negative edge weight
    auto gNeg = std::make_shared<Graph>(
        std::vector<RawEdge>{{0, 1, -1.0f, false}}, 2, "neg");
    expectInvalidArg([&]() { BidirectionalDijkstraEngine eng(gNeg); });

    // Out-of-bounds query vertices
    auto gOk = std::make_shared<Graph>(
        std::vector<RawEdge>{{0, 1, 1.0f, false}}, 2, "ok");
    BidirectionalDijkstraEngine engOk(gOk);
    expectOutOfRange([&]() { engOk.getShortPath(-1, 1); });
    expectOutOfRange([&]() { engOk.getShortPath(0, 2); });
  }
  std::cout << "Passed." << std::endl;

  std::cout << "[Bi-DIJKSTRA] Randomized Oracle Cross-Validation (Undir/Dir/Mixed)... ";
  {
    std::mt19937 rng(42);
    for (int mode = 0; mode < 3; ++mode) {
      for (int trial = 0; trial < 10; ++trial) {
        const int V = 8 + trial * 4;
        std::uniform_int_distribution<int> nodeDist(0, V - 1);
        std::uniform_int_distribution<int> wDist(0, 20);
        std::bernoulli_distribution dirDist(mode == 0 ? 0.0 : (mode == 1 ? 1.0 : 0.45));

        std::vector<RawEdge> raw;
        raw.reserve(static_cast<size_t>(V * 3));
        for (int i = 0; i < V * 3; ++i) {
          raw.push_back({nodeDist(rng), nodeDist(rng),
                         static_cast<float>(wDist(rng)) * 0.5f, dirDist(rng)});
        }

        auto g = std::make_shared<const Graph>(raw, V, "rand_bid");
        BidirectionalDijkstraEngine eng(g);

        std::vector<uint8_t> bridges(g->getNumEdges(), 0);
        std::vector<uint8_t> ditchs(g->getNumEdges(), 0);
        for (int i = 0; i < g->getNumEdges(); ++i) {
          if (i % 7 == 0) bridges[i] = 1;
          if (i % 11 == 0) ditchs[i] = 1;
        }

        for (int q = 0; q < 15; ++q) {
          int s = nodeDist(rng);
          int t = nodeDist(rng);

          auto rPlain = eng.getShortPath(s, t);
          verifyPathResult(*g, s, t, rPlain, referenceDijkstra(*g, s, t));

          auto rMasked = eng.getShortPath(s, t, &bridges, &ditchs);
          verifyPathResult(*g, s, t, rMasked,
                           referenceDijkstra(*g, s, t, &bridges, &ditchs),
                           &bridges, &ditchs);
        }
      }
    }
  }
  std::cout << "Passed." << std::endl;

  std::cout << "========================================" << std::endl;
  std::cout << "      ALL BI-DIJKSTRA TESTS PASSED      " << std::endl;
  std::cout << "========================================" << std::endl;
}
