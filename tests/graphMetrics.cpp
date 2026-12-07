#include "Tests.hpp"

#include "../utils/Graph.hpp"
#include "../utils/GraphMetrics.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <numeric>
#include <queue>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

static bool approxEqual(double a, double b, double eps = 1e-6) {
  return std::abs(a - b) <= eps;
}

static bool approxEqualRel(double a, double b, double relEps = 1e-6, double absEps = 1e-7) {
  return std::abs(a - b) <= std::max(absEps, relEps * std::max(std::abs(a), std::abs(b)));
}

// ============================================================================
// Independent Reference Helpers & Universal Invariant Checker
// ============================================================================

struct SimpleUndirRef {
  int nNodes = 0;
  std::vector<std::vector<int>> adj;
  std::vector<std::vector<double>> weights;
  std::vector<std::pair<int, int>> edges;
};

static SimpleUndirRef buildSimpleUndirRef(const Graph& g) {
  const int V = g.getNumNodes();
  const int E = g.getNumEdges();
  const auto& edges = g.getEdges();
  const bool hasNeg = g.hasNegativeWeights();

  SimpleUndirRef ref;
  ref.nNodes = V;
  ref.adj.resize(V);
  ref.weights.resize(V);

  std::vector<std::vector<double>> mat(V, std::vector<double>(V, 0.0));
  std::vector<std::vector<bool>> hasEdge(V, std::vector<bool>(V, false));

  for (int i = 0; i < E; ++i) {
    int u = edges[i].source;
    int v = edges[i].target;
    if (u == v) continue;
    double w = hasNeg ? 1.0 : static_cast<double>(edges[i].weight);
    if (g.isEdgeDirected(i)) {
      hasEdge[u][v] = true;
      hasEdge[v][u] = true;
      mat[u][v] += w;
      mat[v][u] += w;
    } else if (edges[i].reverseEdgePtr >= i) {
      hasEdge[u][v] = true;
      hasEdge[v][u] = true;
      mat[u][v] += w;
      mat[v][u] += w;
    }
  }

  for (int u = 0; u < V; ++u) {
    for (int v = 0; v < V; ++v) {
      if (hasEdge[u][v]) {
        ref.adj[u].push_back(v);
        ref.weights[u].push_back(mat[u][v]);
        if (u < v) ref.edges.push_back({u, v});
      }
    }
  }
  return ref;
}

static int countWCCs(int V, const std::vector<std::vector<int>>& adj,
                     int skipNode = -1, std::pair<int, int> skipEdge = {-1, -1}) {
  std::vector<uint8_t> vis(V, 0);
  int comps = 0;
  for (int s = 0; s < V; ++s) {
    if (s == skipNode || vis[s]) continue;
    comps++;
    std::queue<int> q;
    q.push(s);
    vis[s] = 1;
    while (!q.empty()) {
      int u = q.front();
      q.pop();
      for (int v : adj[u]) {
        if (v == skipNode || vis[v]) continue;
        if ((u == skipEdge.first && v == skipEdge.second) ||
            (u == skipEdge.second && v == skipEdge.first)) {
          continue;
        }
        vis[v] = 1;
        q.push(v);
      }
    }
  }
  return comps;
}

/**
 * @brief Verifies structural and mathematical invariants for any computed tier.
 */
static void verifyMetricInvariants(const GraphMetrics& gm) {
  const auto& gPtr = gm.getGraph();
  if (!gPtr) {
    assert(gm.getComputedTier() == MetricTier::None);
    return;
  }

  const Graph& g = *gPtr;
  const int V = g.getNumNodes();
  const int E = g.getNumEdges();
  const MetricTier tier = gm.getComputedTier();
  const auto& nm = gm.getNodeMetrics();
  const auto& cms = gm.getComponentMetrics();
  const auto& glob = gm.getGlobalMetrics();
  const auto& eFlags = gm.getEdgeFlags();

  if (tier == MetricTier::None || V == 0) return;

  // --- Fast Tier Invariants ---
  assert(static_cast<int>(nm.degree.size()) == V);
  assert(static_cast<int>(nm.inDegree.size()) == V);
  assert(static_cast<int>(nm.outDegree.size()) == V);
  assert(static_cast<int>(nm.strength.size()) == V);
  assert(static_cast<int>(nm.avgEdgeWeight.size()) == V);
  assert(static_cast<int>(nm.minEdgeWeight.size()) == V);
  assert(static_cast<int>(nm.maxEdgeWeight.size()) == V);
  assert(static_cast<int>(nm.componentId.size()) == V);
  assert(static_cast<int>(nm.flags.size()) == V);
  assert(static_cast<int>(eFlags.size()) == E);

  assert(glob.nComponents == static_cast<int>(cms.size()));
  assert(glob.nComponents >= 1);
  assert(glob.giantComponentId >= 0 && glob.giantComponentId < glob.nComponents);

  int sumNodes = 0;
  int sumEdges = 0;
  double sumWeight = 0.0;
  int sumBridges = 0;
  int sumArtic = 0;
  int giantCount = 0;
  int maxCompNodes = 0;

  for (int c = 0; c < glob.nComponents; ++c) {
    const auto& cm = cms[c];
    assert(cm.id == c);
    assert(cm.nNodes > 0);
    assert(cm.nEdges >= 0);
    assert(cm.density >= 0.0 && cm.density <= 1.0 + 1e-12);
    assert(cm.avgDegree >= 0.0);
    assert(cm.degreeStdDev >= 0.0);
    assert(cm.secondMoment >= 0.0);
    assert(cm.heterogeneityRatio >= 0.0);
    assert(cm.nBridges >= 0);
    assert(cm.nArticulationPoints >= 0);

    sumNodes += cm.nNodes;
    sumEdges += cm.nEdges;
    sumWeight += cm.totalWeight;
    sumBridges += cm.nBridges;
    sumArtic += cm.nArticulationPoints;
    if (cm.isGiant) {
      giantCount++;
      assert(c == glob.giantComponentId);
    }
    if (cm.nNodes > maxCompNodes) maxCompNodes = cm.nNodes;
  }

  assert(giantCount == 1);
  assert(cms[glob.giantComponentId].nNodes == maxCompNodes);
  assert(approxEqual(glob.giantComponentFraction, static_cast<double>(maxCompNodes) / V, 1e-12));
  assert(sumNodes == V);
  assert(sumEdges == g.getNumLogicalEdges());
  assert(approxEqualRel(sumWeight, g.getTotalWeight(), 1e-6, 1e-5));
  assert(sumBridges == glob.totalBridges);
  assert(sumArtic == glob.totalArticulationPoints);

  int articFlagCount = 0;
  for (int u = 0; u < V; ++u) {
    assert(nm.componentId[u] >= 0 && nm.componentId[u] < glob.nComponents);
    assert(gm.isLeaf(u) == (nm.degree[u] == 1));
    assert(gm.isHub(u) == nm.isHub(u));
    assert(gm.isArticulationPoint(u) == nm.isArticulationPoint(u));
    if (gm.isArticulationPoint(u)) articFlagCount++;
    if (nm.degree[u] == 0) {
      assert(nm.strength[u] == 0.0);
      assert(nm.avgEdgeWeight[u] == 0.0f);
      assert(nm.minEdgeWeight[u] == 0.0f);
      assert(nm.maxEdgeWeight[u] == 0.0f);
    } else {
      assert(nm.minEdgeWeight[u] <= nm.maxEdgeWeight[u]);
    }
  }
  assert(articFlagCount == glob.totalArticulationPoints);

  // Check bridge flag symmetry and count
  const auto& edges = g.getEdges();
  int logicalBridges = 0;
  for (int i = 0; i < E; ++i) {
    assert(nm.componentId[edges[i].source] == nm.componentId[edges[i].target]);
    bool isBr = gm.isEdgeBridge(i);
    if (g.isEdgeDirected(i)) {
      if (isBr) logicalBridges++;
    } else {
      int rev = edges[i].reverseEdgePtr;
      assert(isBr == gm.isEdgeBridge(rev));
      if (isBr && rev >= i) logicalBridges++;
    }
  }
  assert(logicalBridges == glob.totalBridges);

  // Degree distribution sums to 1.0
  assert(static_cast<int>(glob.degreeDistribution.size()) == glob.maxDegree + 1);
  double pkSum = 0.0;
  for (double pk : glob.degreeDistribution) {
    assert(pk >= 0.0 && pk <= 1.0 + 1e-12);
    pkSum += pk;
  }
  assert(approxEqual(pkSum, 1.0, 1e-12));

  // --- Intermediate Tier Invariants ---
  if (tier >= MetricTier::Intermediate) {
    assert(static_cast<int>(nm.clusteringCoeff.size()) == V);
    assert(static_cast<int>(nm.avgNeighborDegree.size()) == V);
    assert(static_cast<int>(nm.communityId.size()) == V);
    assert(static_cast<int>(glob.clusteringByDegree.size()) == glob.maxDegree + 1);

    assert(glob.avgClustering >= 0.0 && glob.avgClustering <= 1.0 + 1e-12);
    assert(glob.globalClustering >= 0.0 && glob.globalClustering <= 1.0 + 1e-12);
    assert(glob.assortativity >= -1.0 - 1e-9 && glob.assortativity <= 1.0 + 1e-9);
    assert(glob.nCommunities >= 1 && glob.nCommunities <= V);

    std::vector<int> commCounts(glob.nCommunities, 0);
    for (int u = 0; u < V; ++u) {
      assert(nm.clusteringCoeff[u] >= 0.0 && nm.clusteringCoeff[u] <= 1.0 + 1e-12);
      assert(nm.avgNeighborDegree[u] >= 0.0);
      assert(nm.communityId[u] >= 0 && nm.communityId[u] < glob.nCommunities);
      commCounts[nm.communityId[u]]++;
    }
    for (int c = 0; c < glob.nCommunities; ++c) {
      assert(commCounts[c] > 0);
    }

    for (double ck : glob.clusteringByDegree) {
      assert(ck >= 0.0 && ck <= 1.0 + 1e-12);
    }

    for (int c = 0; c < glob.nComponents; ++c) {
      assert(cms[c].avgClustering >= 0.0 && cms[c].avgClustering <= 1.0 + 1e-12);
      assert(cms[c].globalClustering >= 0.0 && cms[c].globalClustering <= 1.0 + 1e-12);
      assert(cms[c].assortativity >= -1.0 - 1e-9 && cms[c].assortativity <= 1.0 + 1e-9);
    }

    // Recompute modularity Q independently from communityId and simple view weights
    if (V <= 250) {
      auto ref = buildSimpleUndirRef(g);
      double m2 = 0.0;
      std::vector<double> kW(V, 0.0);
      for (int u = 0; u < V; ++u) {
        for (double w : ref.weights[u]) {
          kW[u] += w;
          m2 += w;
        }
      }
      if (m2 <= 1e-12) {
        assert(approxEqual(glob.modularity, 0.0, 1e-12));
      } else {
        std::vector<double> inW(glob.nCommunities, 0.0);
        std::vector<double> totW(glob.nCommunities, 0.0);
        for (int u = 0; u < V; ++u) {
          int cu = nm.communityId[u];
          totW[cu] += kW[u];
          for (size_t i = 0; i < ref.adj[u].size(); ++i) {
            if (nm.communityId[ref.adj[u][i]] == cu) inW[cu] += ref.weights[u][i];
          }
        }
        double expectedQ = 0.0;
        for (int c = 0; c < glob.nCommunities; ++c) {
          double frac = totW[c] / m2;
          expectedQ += (inW[c] / m2) - frac * frac;
        }
        assert(approxEqualRel(glob.modularity, expectedQ, 1e-5, 1e-6));
      }
    }
  }

  // --- Full Tier Invariants ---
  if (tier >= MetricTier::Full) {
    assert(static_cast<int>(nm.betweenness.size()) == V);
    assert(static_cast<int>(nm.avgDistance.size()) == V);
    assert(static_cast<int>(nm.eccentricity.size()) == V);
    assert(glob.diameter >= 0);
    assert(glob.avgPathLength >= 0.0);

    int maxCompDiam = 0;
    for (int c = 0; c < glob.nComponents; ++c) {
      assert(cms[c].diameter >= 0);
      assert(cms[c].avgPathLength >= 0.0);
      if (cms[c].diameter > maxCompDiam) maxCompDiam = cms[c].diameter;
    }
    assert(glob.diameter == maxCompDiam);

    for (int u = 0; u < V; ++u) {
      assert(nm.betweenness[u] >= -1e-12);
      assert(nm.avgDistance[u] >= 0.0);
      assert(nm.eccentricity[u] >= 0);
      assert((nm.eccentricity[u] == 0) == (nm.avgDistance[u] == 0.0));
      assert(nm.eccentricity[u] <= glob.diameter);
    }
  }
}

/**
 * @brief Independent brute-force oracle verifying Fast, Intermediate, and Full metrics.
 */
static void verifyAgainstBruteForce(const Graph& g, const GraphMetrics& gm) {
  const int V = g.getNumNodes();
  const int E = g.getNumEdges();
  const auto& edges = g.getEdges();
  const auto& nm = gm.getNodeMetrics();
  const auto& cms = gm.getComponentMetrics();
  const auto& glob = gm.getGlobalMetrics();

  auto ref = buildSimpleUndirRef(g);

  // 1. WCC count & bipartiteness
  int refComps = countWCCs(V, ref.adj);
  assert(glob.nComponents == refComps);

  bool refBip = !g.hasSelfLoops();
  std::vector<int> col(V, -1);
  for (int s = 0; s < V && refBip; ++s) {
    if (col[s] != -1) continue;
    std::queue<int> q;
    q.push(s);
    col[s] = 0;
    while (!q.empty() && refBip) {
      int u = q.front();
      q.pop();
      for (int v : ref.adj[u]) {
        if (col[v] == -1) {
          col[v] = 1 - col[u];
          q.push(v);
        } else if (col[v] == col[u]) {
          refBip = false;
          break;
        }
      }
    }
  }
  assert(glob.isBipartite == refBip);

  // 2. Articulation points by vertex removal
  int refArtic = 0;
  for (int u = 0; u < V; ++u) {
    bool isArtic = false;
    if (ref.adj[u].size() >= 2) {
      int compsWithoutU = countWCCs(V, ref.adj, u);
      isArtic = (compsWithoutU > refComps);
    }
    assert(gm.isArticulationPoint(u) == isArtic);
    if (isArtic) refArtic++;
  }
  assert(glob.totalArticulationPoints == refArtic);

  // 3. Bridges by edge removal (accounting for parallel & anti-parallel multiplicity)
  std::vector<std::vector<int>> mult(V, std::vector<int>(V, 0));
  for (int i = 0; i < E; ++i) {
    int u = edges[i].source;
    int v = edges[i].target;
    if (u == v) continue;
    if (g.isEdgeDirected(i) || edges[i].reverseEdgePtr >= i) {
      mult[u][v]++;
      mult[v][u]++;
    }
  }
  int refBridges = 0;
  for (int i = 0; i < E; ++i) {
    int u = edges[i].source;
    int v = edges[i].target;
    bool expectedBridge = false;
    if (u != v && mult[u][v] == 1) {
      int compsWithoutEdge = countWCCs(V, ref.adj, -1, {u, v});
      expectedBridge = (compsWithoutEdge > refComps);
    }
    assert(gm.isEdgeBridge(i) == expectedBridge);
    if (expectedBridge && (g.isEdgeDirected(i) || edges[i].reverseEdgePtr >= i)) {
      refBridges++;
    }
  }
  assert(glob.totalBridges == refBridges);

  // 4. Intermediate metrics: naive O(V^3) triangles, C_i, C_delta, k_nn, Newman r
  if (gm.getComputedTier() >= MetricTier::Intermediate) {
    std::vector<std::vector<uint8_t>> adjMat(V, std::vector<uint8_t>(V, 0));
    for (int u = 0; u < V; ++u) {
      for (int v : ref.adj[u]) adjMat[u][v] = 1;
    }

    std::vector<uint64_t> refTri(V, 0);
    for (int u = 0; u < V; ++u) {
      for (int v = u + 1; v < V; ++v) {
        if (!adjMat[u][v]) continue;
        for (int w = v + 1; w < V; ++w) {
          if (adjMat[u][w] && adjMat[v][w]) {
            refTri[u]++;
            refTri[v]++;
            refTri[w]++;
          }
        }
      }
    }

    double sumCi = 0.0;
    uint64_t sumTri = 0;
    uint64_t sumWedges2 = 0;
    for (int u = 0; u < V; ++u) {
      int k = static_cast<int>(ref.adj[u].size());
      double expectedCi = (k >= 2) ? (2.0 * refTri[u]) / (static_cast<double>(k) * (k - 1)) : 0.0;
      assert(approxEqual(nm.clusteringCoeff[u], expectedCi, 1e-9));
      sumCi += expectedCi;
      if (k >= 2) {
        sumTri += refTri[u];
        sumWedges2 += static_cast<uint64_t>(k) * (k - 1);
      }

      double expectedKnn = 0.0;
      if (k > 0) {
        double s = 0.0;
        for (int v : ref.adj[u]) s += static_cast<double>(ref.adj[v].size());
        expectedKnn = s / k;
      }
      assert(approxEqual(nm.avgNeighborDegree[u], expectedKnn, 1e-9));
    }

    assert(approxEqual(glob.avgClustering, sumCi / V, 1e-9));
    double expectedTrans =
        (sumWedges2 > 0) ? (2.0 * static_cast<double>(sumTri)) / static_cast<double>(sumWedges2) : 0.0;
    assert(approxEqual(glob.globalClustering, expectedTrans, 1e-9));

    // Exact Newman r directly from undirected edge list
    auto exactEdgeAssort = [&](int filterComp) -> double {
      double s1 = 0.0, s2 = 0.0, s3 = 0.0;
      uint64_t m = 0;
      for (const auto& [u, v] : ref.edges) {
        if (filterComp != -1 && nm.componentId[u] != filterComp) continue;
        double du = static_cast<double>(ref.adj[u].size());
        double dv = static_cast<double>(ref.adj[v].size());
        s1 += du + dv;
        s2 += du * du + dv * dv;
        s3 += du * dv;
        m++;
      }
      if (m == 0) return 0.0;
      double md = static_cast<double>(m);
      double mean = s1 / (2.0 * md);
      double meanSq = mean * mean;
      double num = (s3 / md) - meanSq;
      double den = (s2 / (2.0 * md)) - meanSq;
      return (den > 1e-12 * std::max(1.0, meanSq)) ? (num / den) : 0.0;
    };

    assert(approxEqual(glob.assortativity, exactEdgeAssort(-1), 1e-9));
    for (int c = 0; c < glob.nComponents; ++c) {
      assert(approxEqual(cms[c].assortativity, exactEdgeAssort(c), 1e-9));
    }
  }

  // 5. Full metrics: independent naive BFS APSP & Brandes reference
  if (gm.getComputedTier() >= MetricTier::Full) {
    const bool useDir = g.isDirected() || g.isMixed();
    std::vector<std::vector<int>> spAdj(V);
    if (useDir) {
      for (int u = 0; u < V; ++u) {
        std::vector<uint8_t> seen(V, 0);
        seen[u] = 1;
        for (int i = g.getRowStart(u); i < g.getRowEnd(u); ++i) {
          int v = edges[i].target;
          if (!seen[v]) {
            seen[v] = 1;
            spAdj[u].push_back(v);
          }
        }
      }
    } else {
      spAdj = ref.adj;
    }

    std::vector<double> refBetw(V, 0.0);
    std::vector<double> compDistSum(glob.nComponents, 0.0);
    std::vector<uint64_t> compPairs(glob.nComponents, 0);
    std::vector<int> compDiam(glob.nComponents, 0);

    for (int s = 0; s < V; ++s) {
      std::vector<int> dist(V, -1);
      std::vector<double> sigma(V, 0.0);
      std::vector<std::vector<int>> preds(V);
      std::vector<int> order;
      std::queue<int> q;

      dist[s] = 0;
      sigma[s] = 1.0;
      q.push(s);

      while (!q.empty()) {
        int v = q.front();
        q.pop();
        order.push_back(v);
        for (int w : spAdj[v]) {
          if (dist[w] < 0) {
            dist[w] = dist[v] + 1;
            q.push(w);
          }
          if (dist[w] == dist[v] + 1) {
            sigma[w] += sigma[v];
            preds[w].push_back(v);
          }
        }
      }

      int maxD = 0;
      double sumD = 0.0;
      int reach = 0;
      for (int v : order) {
        if (v == s) continue;
        reach++;
        sumD += dist[v];
        if (dist[v] > maxD) maxD = dist[v];
      }

      assert(nm.eccentricity[s] == maxD);
      double expectedAvgD = (reach > 0) ? (sumD / reach) : 0.0;
      assert(approxEqual(nm.avgDistance[s], expectedAvgD, 1e-9));

      int c = nm.componentId[s];
      compDistSum[c] += sumD;
      compPairs[c] += static_cast<uint64_t>(reach);
      if (maxD > compDiam[c]) compDiam[c] = maxD;

      std::vector<double> delta(V, 0.0);
      for (int idx = static_cast<int>(order.size()) - 1; idx >= 1; --idx) {
        int w = order[idx];
        for (int v : preds[w]) {
          delta[v] += (sigma[v] / sigma[w]) * (1.0 + delta[w]);
        }
        refBetw[w] += delta[w];
      }
    }

    if (!useDir) {
      for (int u = 0; u < V; ++u) refBetw[u] *= 0.5;
    }

    for (int u = 0; u < V; ++u) {
      assert(approxEqualRel(nm.betweenness[u], refBetw[u], 1e-7, 1e-8));
    }

    double gSum = 0.0;
    uint64_t gPairs = 0;
    int gDiam = 0;
    for (int c = 0; c < glob.nComponents; ++c) {
      assert(cms[c].diameter == compDiam[c]);
      double expectedAvgPath = (compPairs[c] > 0) ? (compDistSum[c] / compPairs[c]) : 0.0;
      assert(approxEqual(cms[c].avgPathLength, expectedAvgPath, 1e-9));
      gSum += compDistSum[c];
      gPairs += compPairs[c];
      if (compDiam[c] > gDiam) gDiam = compDiam[c];
    }
    assert(glob.diameter == gDiam);
    double expectedGlobalAvgPath = (gPairs > 0) ? (gSum / gPairs) : 0.0;
    assert(approxEqual(glob.avgPathLength, expectedGlobalAvgPath, 1e-9));
  }
}

static void verifyExactMetricsMatch(const GraphMetrics& a, const GraphMetrics& b) {
  assert(a.getComputedTier() == b.getComputedTier());
  assert(a.getEdgeFlags() == b.getEdgeFlags());

  const auto& ga = a.getGlobalMetrics();
  const auto& gb = b.getGlobalMetrics();
  assert(ga.nComponents == gb.nComponents);
  assert(ga.giantComponentId == gb.giantComponentId);
  assert(ga.giantComponentFraction == gb.giantComponentFraction);
  assert(ga.isBipartite == gb.isBipartite);
  assert(ga.degreeDistribution == gb.degreeDistribution);
  assert(ga.clusteringByDegree == gb.clusteringByDegree);
  assert(ga.avgDegree == gb.avgDegree);
  assert(ga.maxDegree == gb.maxDegree);
  assert(ga.degreeStdDev == gb.degreeStdDev);
  assert(ga.secondMoment == gb.secondMoment);
  assert(ga.heterogeneityRatio == gb.heterogeneityRatio);
  assert(ga.totalBridges == gb.totalBridges);
  assert(ga.totalArticulationPoints == gb.totalArticulationPoints);
  assert(ga.avgClustering == gb.avgClustering);
  assert(ga.globalClustering == gb.globalClustering);
  assert(ga.assortativity == gb.assortativity);
  assert(ga.nCommunities == gb.nCommunities);
  assert(ga.modularity == gb.modularity);
  assert(ga.diameter == gb.diameter);
  assert(ga.avgPathLength == gb.avgPathLength);

  const auto& na = a.getNodeMetrics();
  const auto& nb = b.getNodeMetrics();
  assert(na.degree == nb.degree);
  assert(na.inDegree == nb.inDegree);
  assert(na.outDegree == nb.outDegree);
  assert(na.strength == nb.strength);
  assert(na.avgEdgeWeight == nb.avgEdgeWeight);
  assert(na.minEdgeWeight == nb.minEdgeWeight);
  assert(na.maxEdgeWeight == nb.maxEdgeWeight);
  assert(na.componentId == nb.componentId);
  assert(na.flags == nb.flags);
  assert(na.clusteringCoeff == nb.clusteringCoeff);
  assert(na.avgNeighborDegree == nb.avgNeighborDegree);
  assert(na.communityId == nb.communityId);
  assert(na.betweenness == nb.betweenness);
  assert(na.avgDistance == nb.avgDistance);
  assert(na.eccentricity == nb.eccentricity);

  const auto& ca = a.getComponentMetrics();
  const auto& cb = b.getComponentMetrics();
  assert(ca.size() == cb.size());
  for (size_t i = 0; i < ca.size(); ++i) {
    assert(ca[i].id == cb[i].id);
    assert(ca[i].nNodes == cb[i].nNodes);
    assert(ca[i].nEdges == cb[i].nEdges);
    assert(ca[i].totalWeight == cb[i].totalWeight);
    assert(ca[i].isGiant == cb[i].isGiant);
    assert(ca[i].density == cb[i].density);
    assert(ca[i].avgDegree == cb[i].avgDegree);
    assert(ca[i].maxDegree == cb[i].maxDegree);
    assert(ca[i].degreeStdDev == cb[i].degreeStdDev);
    assert(ca[i].secondMoment == cb[i].secondMoment);
    assert(ca[i].heterogeneityRatio == cb[i].heterogeneityRatio);
    assert(ca[i].nBridges == cb[i].nBridges);
    assert(ca[i].nArticulationPoints == cb[i].nArticulationPoints);
    assert(ca[i].avgClustering == cb[i].avgClustering);
    assert(ca[i].globalClustering == cb[i].globalClustering);
    assert(ca[i].assortativity == cb[i].assortativity);
    assert(ca[i].diameter == cb[i].diameter);
    assert(ca[i].avgPathLength == cb[i].avgPathLength);
  }
}

// ============================================================================
// Unit Tests
// ============================================================================

static void testUnboundEmptyAndNoneTier() {
  std::cout << "[Test] Unbound, Empty Graph, None Tier & Stream Output...";

  // Unbound default instance
  GraphMetrics unbound;
  assert(unbound.getGraph() == nullptr);
  assert(unbound.getComputedTier() == MetricTier::None);
  unbound.compute(MetricTier::Full);  // Must remain no-op
  assert(unbound.getComputedTier() == MetricTier::None);
  verifyMetricInvariants(unbound);

  {
    std::ostringstream oss;
    oss.precision(6);
    auto flagsBefore = oss.flags();
    auto precBefore = oss.precision();
    oss << unbound;
    assert(oss.flags() == flagsBefore);
    assert(oss.precision() == precBefore);
    assert(oss.str().find("<unbound>") != std::string::npos);
  }

  // Empty graph (0 nodes)
  auto gEmpty = std::make_shared<Graph>();
  GraphMetrics emptyMetrics(gEmpty, MetricTier::Full);
  assert(emptyMetrics.getGraph() == gEmpty);
  assert(emptyMetrics.getComputedTier() == MetricTier::Full);
  assert(emptyMetrics.getComponentMetrics().empty());

  // Non-empty graph with MetricTier::None
  auto gSimple = std::make_shared<Graph>(std::vector<RawEdge>{{0, 1, 2.0f, false}}, 2, "none_tier");
  GraphMetrics noneMetrics(gSimple, MetricTier::None);
  assert(noneMetrics.getComputedTier() == MetricTier::None);
  assert(noneMetrics.getNodeMetrics().degree.empty());
  assert(noneMetrics.getEdgeFlags().empty());
  {
    std::ostringstream oss;
    oss << noneMetrics;
    assert(oss.str().find("Tier: None") != std::string::npos);
  }

  std::cout << " -> Passed." << std::endl;
}

static void testIncrementalTierUpgrades() {
  std::cout << "[Test] Incremental Tier Upgrades (Undirected & Directed/Mixed)...";

  // Undirected graph: critically exercises Intermediate -> Full upgrade (SimpleUndirectedView)
  auto gUndir = std::make_shared<Graph>(
      std::vector<RawEdge>{
          {0, 1, 1.0f, false}, {1, 2, 2.0f, false}, {2, 0, 3.0f, false},
          {2, 3, 4.0f, false}, {3, 4, 5.0f, false}, {4, 5, 6.0f, false},
          {5, 3, 7.0f, false}},
      6, "inc_undir");

  GraphMetrics directFull(gUndir, MetricTier::Full);

  // Step-by-step: None -> Fast -> Intermediate -> Full
  GraphMetrics stepByStep(gUndir, MetricTier::None);
  stepByStep.compute(MetricTier::Fast);
  assert(stepByStep.getComputedTier() == MetricTier::Fast);
  verifyMetricInvariants(stepByStep);

  stepByStep.compute(MetricTier::None);  // Downgrade must be no-op
  assert(stepByStep.getComputedTier() == MetricTier::Fast);

  stepByStep.compute(MetricTier::Intermediate);
  assert(stepByStep.getComputedTier() == MetricTier::Intermediate);
  verifyMetricInvariants(stepByStep);

  stepByStep.compute(MetricTier::Full);
  assert(stepByStep.getComputedTier() == MetricTier::Full);
  verifyMetricInvariants(stepByStep);
  verifyExactMetricsMatch(directFull, stepByStep);

  // Direct Intermediate -> Full upgrade
  GraphMetrics interToFull(gUndir, MetricTier::Intermediate);
  interToFull.compute(MetricTier::Full);
  verifyExactMetricsMatch(directFull, interToFull);

  // Directed/mixed graph: Fast -> Full and Intermediate -> Full
  auto gMixed = std::make_shared<Graph>(
      std::vector<RawEdge>{
          {0, 1, 2.0f, true},  {1, 2, 3.0f, true},  {2, 0, 1.5f, true},
          {2, 3, 4.0f, false}, {3, 4, 1.0f, true},  {4, 3, 2.5f, true}},
      5, "inc_mixed");

  GraphMetrics mixedDirect(gMixed, MetricTier::Full);
  GraphMetrics mixedInc(gMixed, MetricTier::Intermediate);
  mixedInc.compute(MetricTier::Full);
  verifyMetricInvariants(mixedInc);
  verifyExactMetricsMatch(mixedDirect, mixedInc);

  std::cout << " -> Passed." << std::endl;
}

static void testEdgelessAndSingleNode() {
  std::cout << "[Test] Edgeless & Single-Node Edge Cases...";

  // 5 isolated nodes
  auto gIso = std::make_shared<Graph>(std::vector<RawEdge>{}, 5, "edgeless_5");
  GraphMetrics gmIso(gIso, MetricTier::Full);
  verifyMetricInvariants(gmIso);
  verifyAgainstBruteForce(*gIso, gmIso);

  const auto& gi = gmIso.getGlobalMetrics();
  assert(gi.nComponents == 5);
  assert(approxEqual(gi.giantComponentFraction, 0.2, 1e-12));
  assert(gi.isBipartite);
  assert(gi.maxDegree == 0);
  assert(gi.avgDegree == 0.0);
  assert(gi.heterogeneityRatio == 0.0);
  assert(gi.totalBridges == 0 && gi.totalArticulationPoints == 0);
  assert(gi.avgClustering == 0.0 && gi.globalClustering == 0.0);
  assert(gi.assortativity == 0.0);
  assert(gi.nCommunities == 5 && gi.modularity == 0.0);
  assert(gi.diameter == 0 && gi.avgPathLength == 0.0);

  // Single vertex with no edges
  auto g1 = std::make_shared<Graph>(std::vector<RawEdge>{}, 1, "single_isolated");
  GraphMetrics gm1(g1, MetricTier::Full);
  verifyMetricInvariants(gm1);
  verifyAgainstBruteForce(*g1, gm1);
  assert(gm1.getGlobalMetrics().isBipartite);
  assert(!gm1.isHub(0) && !gm1.isLeaf(0) && !gm1.isArticulationPoint(0));

  // Single vertex with undirected self-loop
  auto g1LoopU = std::make_shared<Graph>(std::vector<RawEdge>{{0, 0, 3.5f, false}}, 1, "single_loop_u");
  GraphMetrics gm1LoopU(g1LoopU, MetricTier::Full);
  verifyMetricInvariants(gm1LoopU);
  verifyAgainstBruteForce(*g1LoopU, gm1LoopU);
  assert(!gm1LoopU.getGlobalMetrics().isBipartite);
  assert(gm1LoopU.getNodeMetrics().degree[0] == 1);
  assert(approxEqual(gm1LoopU.getNodeMetrics().strength[0], 3.5));
  assert(gm1LoopU.isLeaf(0));
  assert(gm1LoopU.getGlobalMetrics().totalBridges == 0);

  // Single vertex with directed self-loop
  auto g1LoopD = std::make_shared<Graph>(std::vector<RawEdge>{{0, 0, -2.0f, true}}, 1, "single_loop_d");
  GraphMetrics gm1LoopD(g1LoopD, MetricTier::Full);
  verifyMetricInvariants(gm1LoopD);
  verifyAgainstBruteForce(*g1LoopD, gm1LoopD);
  assert(!gm1LoopD.getGlobalMetrics().isBipartite);
  assert(gm1LoopD.getNodeMetrics().degree[0] == 1);
  assert(gm1LoopD.getNodeMetrics().inDegree[0] == 1);
  assert(gm1LoopD.getNodeMetrics().outDegree[0] == 1);
  assert(approxEqual(gm1LoopD.getNodeMetrics().strength[0], -2.0));

  std::cout << " -> Passed." << std::endl;
}

static void testPathAndStarAnalytical() {
  std::cout << "[Test] Analytical Verification (Weighted Path P5 & Star S25)...";

  // Weighted Path P5: 0 -(1)- 1 -(2)- 2 -(3)- 3 -(4)- 4
  auto gP5 = std::make_shared<Graph>(
      std::vector<RawEdge>{
          {0, 1, 1.0f, false}, {1, 2, 2.0f, false},
          {2, 3, 3.0f, false}, {3, 4, 4.0f, false}},
      5, "path_5");
  GraphMetrics gmP5(gP5, MetricTier::Full);
  verifyMetricInvariants(gmP5);
  verifyAgainstBruteForce(*gP5, gmP5);

  const auto& gp5 = gmP5.getGlobalMetrics();
  const auto& np5 = gmP5.getNodeMetrics();
  assert(gp5.isBipartite);
  assert(gp5.nComponents == 1);
  assert(approxEqual(gmP5.getComponentMetrics()[0].density, 0.4, 1e-12));
  assert(approxEqual(gp5.avgDegree, 1.6, 1e-12));
  assert(approxEqual(gp5.secondMoment, 2.8, 1e-12));
  assert(approxEqual(gp5.degreeStdDev, std::sqrt(0.24), 1e-12));
  assert(approxEqual(gp5.heterogeneityRatio, 1.75, 1e-12));
  assert(gp5.totalBridges == 4);
  assert(gp5.totalArticulationPoints == 3);
  assert(gp5.diameter == 4);
  assert(approxEqual(gp5.avgPathLength, 2.0, 1e-12));  // (4*1 + 3*2 + 2*3 + 1*4)/10 = 2.0

  assert(gmP5.isLeaf(0) && gmP5.isLeaf(4));
  assert(!gmP5.isArticulationPoint(0) && !gmP5.isArticulationPoint(4));
  assert(gmP5.isArticulationPoint(1) && gmP5.isArticulationPoint(2) && gmP5.isArticulationPoint(3));
  assert(approxEqual(np5.strength[2], 5.0) && np5.minEdgeWeight[2] == 2.0f && np5.maxEdgeWeight[2] == 3.0f);
  assert(approxEqual(np5.betweenness[0], 0.0) && approxEqual(np5.betweenness[1], 3.0) &&
         approxEqual(np5.betweenness[2], 4.0) && approxEqual(np5.betweenness[3], 3.0) &&
         approxEqual(np5.betweenness[4], 0.0));

  // Star S25: center 0 connected to 1..24 (tests DFS root with > 1 children, hub detection, r = -1.0)
  std::vector<RawEdge> starEdges;
  for (int i = 1; i < 25; ++i) starEdges.push_back({0, i, 1.0f, false});
  auto gStar = std::make_shared<Graph>(starEdges, 25, "star_25");
  GraphMetrics gmStar(gStar, MetricTier::Full);
  verifyMetricInvariants(gmStar);
  verifyAgainstBruteForce(*gStar, gmStar);

  const auto& gs = gmStar.getGlobalMetrics();
  const auto& ns = gmStar.getNodeMetrics();
  assert(gs.isBipartite);
  assert(gs.totalBridges == 24);
  assert(gs.totalArticulationPoints == 1);
  assert(gmStar.isArticulationPoint(0));
  assert(gmStar.isHub(0));
  assert(!gmStar.isLeaf(0));
  assert(approxEqual(gs.assortativity, -1.0, 1e-9));
  assert(gs.diameter == 2);
  assert(ns.eccentricity[0] == 1);
  assert(approxEqual(ns.avgDistance[0], 1.0, 1e-12));
  assert(approxEqual(ns.betweenness[0], 276.0, 1e-9));  // C(24, 2) = 276

  for (int i = 1; i < 25; ++i) {
    assert(gmStar.isLeaf(i) && !gmStar.isHub(i) && !gmStar.isArticulationPoint(i));
    assert(ns.eccentricity[i] == 2);
    assert(approxEqual(ns.avgDistance[i], 47.0 / 24.0, 1e-12));
    assert(approxEqual(ns.betweenness[i], 0.0, 1e-12));
  }

  std::cout << " -> Passed." << std::endl;
}

static void testBarbellAndCompleteCliques() {
  std::cout << "[Test] Barbell Graph & Complete Cliques (K5, K120 Regular Assortativity)...";

  // Barbell: K4 {0,1,2,3} + bridge (3,4) + K4 {4,5,6,7}
  std::vector<RawEdge> barbell;
  for (int u = 0; u < 4; ++u)
    for (int v = u + 1; v < 4; ++v) barbell.push_back({u, v, 1.0f, false});
  for (int u = 4; u < 8; ++u)
    for (int v = u + 1; v < 8; ++v) barbell.push_back({u, v, 1.0f, false});
  barbell.push_back({3, 4, 1.0f, false});

  auto gBar = std::make_shared<Graph>(barbell, 8, "barbell_k4");
  GraphMetrics gmBar(gBar, MetricTier::Full);
  verifyMetricInvariants(gmBar);
  verifyAgainstBruteForce(*gBar, gmBar);

  const auto& gb = gmBar.getGlobalMetrics();
  const auto& nb = gmBar.getNodeMetrics();
  assert(!gb.isBipartite);
  assert(gb.totalBridges == 1);
  assert(gb.totalArticulationPoints == 2);
  assert(gmBar.isArticulationPoint(3) && gmBar.isArticulationPoint(4));
  assert(approxEqual(nb.clusteringCoeff[0], 1.0, 1e-12));
  assert(approxEqual(nb.clusteringCoeff[3], 0.5, 1e-12));
  assert(approxEqual(gb.globalClustering, 0.8, 1e-12));
  assert(approxEqual(gb.clusteringByDegree[3], 1.0, 1e-12));
  assert(approxEqual(gb.clusteringByDegree[4], 0.5, 1e-12));
  assert(approxEqual(nb.avgNeighborDegree[0], 10.0 / 3.0, 1e-12));
  assert(approxEqual(nb.avgNeighborDegree[3], 3.25, 1e-12));
  assert(approxEqual(nb.betweenness[3], 12.0, 1e-9));
  assert(approxEqual(nb.betweenness[4], 12.0, 1e-9));
  assert(approxEqual(nb.betweenness[0], 0.0, 1e-9));
  assert(gb.diameter == 3);
  assert(gb.nCommunities == 2);
  assert(gb.modularity > 0.35);

  // K120: exercises calcNewmanR regular-graph relative tolerance (must be 0.0, NOT 1.0),
  // OpenMP parallel region (nNodes >= 64), Brandes maxDist == 1 skip, and std::fill reset.
  std::vector<RawEdge> k120Edges;
  k120Edges.reserve(120 * 119 / 2);
  for (int u = 0; u < 120; ++u)
    for (int v = u + 1; v < 120; ++v) k120Edges.push_back({u, v, 1.0f, false});

  auto gK120 = std::make_shared<Graph>(k120Edges, 120, "complete_k120");
  GraphMetrics gmK120(gK120, MetricTier::Full);
  verifyMetricInvariants(gmK120);

  const auto& gk = gmK120.getGlobalMetrics();
  assert(!gk.isBipartite);
  assert(gk.nComponents == 1);
  assert(approxEqual(gmK120.getComponentMetrics()[0].density, 1.0, 1e-12));
  assert(approxEqual(gk.assortativity, 0.0, 1e-12));
  assert(approxEqual(gmK120.getComponentMetrics()[0].assortativity, 0.0, 1e-12));
  assert(approxEqual(gk.avgClustering, 1.0, 1e-12));
  assert(approxEqual(gk.globalClustering, 1.0, 1e-12));
  assert(gk.diameter == 1);
  assert(approxEqual(gk.avgPathLength, 1.0, 1e-12));
  assert(gk.totalBridges == 0 && gk.totalArticulationPoints == 0);
  for (int u = 0; u < 120; ++u) {
    assert(approxEqual(gmK120.getNodeMetrics().betweenness[u], 0.0, 1e-12));
    assert(gmK120.getNodeMetrics().eccentricity[u] == 1);
    assert(approxEqual(gmK120.getNodeMetrics().avgDistance[u], 1.0, 1e-12));
  }

  std::cout << " -> Passed." << std::endl;
}

static void testDisconnectedMultiComponent() {
  std::cout << "[Test] Disconnected Multi-Component Graph (5 Heterogeneous WCCs)...";

  // Comp A: K4 (0..3)
  // Comp B: C4 (4..7)
  // Comp C: P3 (8..10)
  // Comp D: isolated (11)
  // Comp E: K5 (12..16) -> Giant component (5 / 17)
  std::vector<RawEdge> raw;
  for (int u = 0; u < 4; ++u)
    for (int v = u + 1; v < 4; ++v) raw.push_back({u, v, 1.0f, false});
  raw.push_back({4, 5, 2.0f, false});
  raw.push_back({5, 6, 2.0f, false});
  raw.push_back({6, 7, 2.0f, false});
  raw.push_back({7, 4, 2.0f, false});
  raw.push_back({8, 9, 3.0f, false});
  raw.push_back({9, 10, 3.0f, false});
  for (int u = 12; u < 17; ++u)
    for (int v = u + 1; v < 17; ++v) raw.push_back({u, v, 1.5f, false});

  auto g = std::make_shared<Graph>(raw, 17, "multi_comp");
  GraphMetrics gm(g, MetricTier::Full);
  verifyMetricInvariants(gm);
  verifyAgainstBruteForce(*g, gm);

  const auto& glob = gm.getGlobalMetrics();
  assert(glob.nComponents == 5);
  assert(approxEqual(glob.giantComponentFraction, 5.0 / 17.0, 1e-12));
  assert(!glob.isBipartite);
  assert(glob.totalBridges == 2);
  assert(glob.totalArticulationPoints == 1);
  assert(glob.diameter == 2);

  int cIso = gm.getNodeMetrics().componentId[11];
  assert(gm.getComponentMetrics()[cIso].nNodes == 1);
  assert(gm.getComponentMetrics()[cIso].diameter == 0);
  assert(gm.getComponentMetrics()[cIso].avgPathLength == 0.0);

  int cGiant = gm.getNodeMetrics().componentId[12];
  assert(cGiant == glob.giantComponentId);
  assert(gm.getComponentMetrics()[cGiant].isGiant);
  assert(gm.getComponentMetrics()[cGiant].nNodes == 5);

  std::cout << " -> Passed." << std::endl;
}

static void testDirectedGraphAndDiamond() {
  std::cout << "[Test] Directed Graph (Diamond Multiple Shortest Paths, Sinks, Anti-Parallel)...";

  // Diamond 0->{1,2}->3 + anti-parallel 3<->4 + bridge 4->5 (sink)
  std::vector<RawEdge> raw = {
      {0, 1, 1.0f, true},
      {0, 2, 2.0f, true},
      {1, 3, 3.0f, true},
      {2, 3, 4.0f, true},
      {3, 4, 5.0f, true},
      {4, 3, 6.0f, true},  // Anti-parallel: {3,4} is NOT a bridge
      {4, 5, 7.0f, true},  // Single directed arc: IS a bridge in underlying undirected graph
  };

  auto g = std::make_shared<Graph>(raw, 6, "directed_diamond");
  GraphMetrics gm(g, MetricTier::Full);
  verifyMetricInvariants(gm);
  verifyAgainstBruteForce(*g, gm);

  const auto& nm = gm.getNodeMetrics();
  const auto& glob = gm.getGlobalMetrics();
  assert(g->isDirected());
  assert(glob.totalBridges == 1);
  assert(nm.inDegree[0] == 0 && nm.outDegree[0] == 2 && nm.degree[0] == 2);
  assert(nm.inDegree[5] == 1 && nm.outDegree[5] == 0 && nm.degree[5] == 1);
  assert(nm.eccentricity[5] == 0 && nm.avgDistance[5] == 0.0);  // Sink has 0 outgoing reachable nodes
  assert(nm.eccentricity[0] == 4);  // 0 -> {1,2} -> 3 -> 4 -> 5

  // Shortest paths from 0 to {3, 4, 5} each split 50/50 through 1 and 2 -> betw[1] = betw[2] = 1.5
  assert(approxEqual(nm.betweenness[1], 1.5, 1e-9));
  assert(approxEqual(nm.betweenness[2], 1.5, 1e-9));
  assert(approxEqual(nm.betweenness[0], 0.0, 1e-9));
  assert(approxEqual(nm.betweenness[5], 0.0, 1e-9));

  std::cout << " -> Passed." << std::endl;
}

static void testMixedParallelSelfLoopsNegAndZeroWeights() {
  std::cout << "[Test] Mixed Multigraph, Self-Loops, Density Clamp, Negative & Zero Weights...";

  // Parallel U edges on (0,1), mixed U+D on (1,2), U+D self-loops on 2, negative weights, isolated node 4
  std::vector<RawEdge> raw = {
      {0, 1, -5.0f, false},
      {0, 1, 2.0f, false},
      {0, 1, 3.0f, false},  // 3 parallel U edges -> density exceeds simple max => clamped to 1.0
      {1, 2, 4.0f, false},
      {1, 2, -1.0f, true},  // Mixed U + D on same pair -> NOT a bridge
      {2, 2, 2.5f, false},
      {2, 2, -3.5f, true},
      {2, 3, 1.5f, true},   // Single arc to node 3 -> IS a bridge
  };

  auto g = std::make_shared<Graph>(raw, 5, "mixed_neg_multi");
  GraphMetrics gm(g, MetricTier::Full);
  verifyMetricInvariants(gm);
  verifyAgainstBruteForce(*g, gm);

  assert(g->isMixed() && g->hasParallelEdges() && g->hasSelfLoops() && g->hasNegativeWeights());
  assert(!gm.getGlobalMetrics().isBipartite);
  assert(gm.getGlobalMetrics().totalBridges == 1);
  assert(gm.getComponentMetrics()[gm.getNodeMetrics().componentId[0]].density <= 1.0);

  // Zero-weight edges: Louvain must take the m2 <= 1e-12 singleton fallback
  auto gZero = std::make_shared<Graph>(
      std::vector<RawEdge>{{0, 1, 0.0f, false}, {1, 2, 0.0f, false}, {2, 0, 0.0f, false}},
      3, "zero_weights");
  GraphMetrics gmZero(gZero, MetricTier::Full);
  verifyMetricInvariants(gmZero);
  verifyAgainstBruteForce(*gZero, gmZero);
  assert(gmZero.getGlobalMetrics().nCommunities == 3);
  assert(gmZero.getGlobalMetrics().modularity == 0.0);

  std::cout << " -> Passed." << std::endl;
}

static void testLouvainMultiLevel() {
  std::cout << "[Test] Multi-Level Louvain Modularity Optimization...";

  // 4 cliques of 12 nodes connected in a ring by single weak bridges (V = 48)
  const int nCliques = 4;
  const int cSize = 12;
  const int V = nCliques * cSize;
  std::vector<RawEdge> raw;
  for (int c = 0; c < nCliques; ++c) {
    int base = c * cSize;
    for (int i = 0; i < cSize; ++i)
      for (int j = i + 1; j < cSize; ++j)
        raw.push_back({base + i, base + j, 5.0f, false});
    int nextBase = ((c + 1) % nCliques) * cSize;
    raw.push_back({base, nextBase, 1.0f, false});
  }

  auto g = std::make_shared<Graph>(raw, V, "ring_of_cliques");
  GraphMetrics gm(g, MetricTier::Intermediate);
  verifyMetricInvariants(gm);

  const auto& glob = gm.getGlobalMetrics();
  assert(glob.nCommunities == nCliques);
  assert(glob.modularity > 0.70);

  // All nodes in the same clique must share the same community label
  const auto& comm = gm.getNodeMetrics().communityId;
  for (int c = 0; c < nCliques; ++c) {
    int base = c * cSize;
    for (int i = 1; i < cSize; ++i) {
      assert(comm[base + i] == comm[base]);
    }
  }

  std::cout << " -> Passed." << std::endl;
}

static void testDeepChainIterativeTarjan() {
  std::cout << "[Test] Deep Chain (P5000) Iterative Tarjan Stack-Overflow Safety...";

  const int V = 5000;
  std::vector<RawEdge> raw;
  raw.reserve(V - 1);
  for (int u = 0; u < V - 1; ++u) raw.push_back({u, u + 1, 1.0f, false});

  auto g = std::make_shared<Graph>(raw, V, "deep_chain_5000");
  GraphMetrics gm(g, MetricTier::Fast);
  verifyMetricInvariants(gm);

  const auto& glob = gm.getGlobalMetrics();
  assert(glob.nComponents == 1);
  assert(glob.isBipartite);
  assert(glob.totalBridges == V - 1);
  assert(glob.totalArticulationPoints == V - 2);
  assert(gm.isLeaf(0) && gm.isLeaf(V - 1));
  assert(!gm.isArticulationPoint(0) && !gm.isArticulationPoint(V - 1));
  assert(gm.isArticulationPoint(V / 2));

  std::cout << " -> Passed." << std::endl;
}

static void testOpenMPDeterminismAndParallelThreshold() {
  std::cout << "[Test] OpenMP Parallel Brandes Determinism & Oracle Cross-Check (V=75)...";

  // V = 75 >= 64 triggers #pragma omp parallel in computeHeavyMetrics
  auto buildRandGraph = [](uint32_t seed, bool mixed) {
    std::mt19937 rng(seed);
    const int V = 75;
    std::uniform_int_distribution<int> nodeDist(0, V - 1);
    std::bernoulli_distribution dirDist(mixed ? 0.45 : 0.0);
    std::vector<RawEdge> raw;
    for (int u = 0; u < V - 1; ++u) raw.push_back({u, u + 1, 1.0f, dirDist(rng)});
    for (int i = 0; i < 180; ++i) {
      raw.push_back({nodeDist(rng), nodeDist(rng), 1.0f + (i % 7), dirDist(rng)});
    }
    return std::make_shared<Graph>(raw, V, mixed ? "omp_mixed_75" : "omp_undir_75");
  };

  for (bool mixed : {false, true}) {
    auto g = buildRandGraph(mixed ? 999 : 777, mixed);
    GraphMetrics run1(g, MetricTier::Full);
    GraphMetrics run2(g, MetricTier::Full);
    GraphMetrics run3(g, MetricTier::Full);

    verifyMetricInvariants(run1);
    verifyAgainstBruteForce(*g, run1);
    // Bit-for-bit identical across repeated OpenMP runs
    verifyExactMetricsMatch(run1, run2);
    verifyExactMetricsMatch(run1, run3);
  }

  std::cout << " -> Passed." << std::endl;
}

static void testCopyMoveAndStreamFormatting() {
  std::cout << "[Test] Copy/Move Semantics, Shared Ownership & Stream Formatting...";

  auto g = std::make_shared<Graph>(
      std::vector<RawEdge>{{0, 1, 2.0f, false}, {1, 2, 3.0f, false}, {2, 0, 4.0f, false}},
      3, "copy_move_gm");
  assert(g.use_count() == 1);

  GraphMetrics orig(g, MetricTier::Full);
  assert(g.use_count() == 2);

  // Copy constructor
  GraphMetrics copied(orig);
  assert(g.use_count() == 3);
  verifyExactMetricsMatch(orig, copied);

  // Move constructor
  GraphMetrics moved(std::move(copied));
  assert(moved.getGraph() == g);
  verifyExactMetricsMatch(orig, moved);

  // Move assignment
  GraphMetrics assigned;
  assigned = std::move(moved);
  assert(assigned.getGraph() == g);
  verifyExactMetricsMatch(orig, assigned);

  // Verify operator<< formatting and stream state restoration
  std::ostringstream oss;
  oss.precision(5);
  auto flagsBefore = oss.flags();
  auto precBefore = oss.precision();
  oss << assigned;
  assert(oss.flags() == flagsBefore);
  assert(oss.precision() == precBefore);
  std::string out = oss.str();
  assert(out.find("copy_move_gm") != std::string::npos);
  assert(out.find("GiantFrac=") != std::string::npos);
  assert(out.find(")\n<k>=") != std::string::npos);
  assert(out.find("Diameter=") != std::string::npos);

  std::cout << " -> Passed." << std::endl;
}

static void testRandomizedBruteForceCrossValidation() {
  std::cout << "[Test] Randomized Cross-Validation Against Brute-Force Oracle (24 Graphs)...";

  std::mt19937 rng(1337);
  for (int trial = 0; trial < 24; ++trial) {
    int V = 4 + (trial * 3) % 36;
    int mode = trial % 4;  // 0=undir simple, 1=dir, 2=mixed multi, 3=sparse disconnected
    int nRaw = (mode == 3) ? (V / 2) : (V * 2 + (trial % 15));

    std::uniform_int_distribution<int> nodeDist(0, V - 1);
    std::uniform_int_distribution<int> wDist(-6, 12);
    std::bernoulli_distribution mixDir(0.5);

    std::vector<RawEdge> raw;
    raw.reserve(nRaw);
    for (int i = 0; i < nRaw; ++i) {
      int u = nodeDist(rng);
      int v = nodeDist(rng);
      if (mode == 0 && u == v) continue;
      bool isDir = (mode == 1) ? true : ((mode == 2) ? mixDir(rng) : false);
      float w = (mode == 0) ? (1.0f + std::abs(wDist(rng))) : (static_cast<float>(wDist(rng)) * 0.5f);
      raw.push_back({u, v, w, isDir});
    }

    auto g = std::make_shared<Graph>(raw, V, "rand_gm_" + std::to_string(trial));
    GraphMetrics gm(g, MetricTier::Full);
    verifyMetricInvariants(gm);
    verifyAgainstBruteForce(*g, gm);
  }

  std::cout << " -> Passed." << std::endl;
}

void graphMetricsTests() {
  std::cout << std::endl;
  std::cout << "========================================" << std::endl;
  std::cout << "     STARTING GRAPH METRICS TEST SUITE  " << std::endl;
  std::cout << "========================================" << std::endl;

  testUnboundEmptyAndNoneTier();
  testIncrementalTierUpgrades();
  testEdgelessAndSingleNode();
  testPathAndStarAnalytical();
  testBarbellAndCompleteCliques();
  testDisconnectedMultiComponent();
  testDirectedGraphAndDiamond();
  testMixedParallelSelfLoopsNegAndZeroWeights();
  testLouvainMultiLevel();
  testDeepChainIterativeTarjan();
  testOpenMPDeterminismAndParallelThreshold();
  testCopyMoveAndStreamFormatting();
  testRandomizedBruteForceCrossValidation();

  std::cout << "========================================" << std::endl;
  std::cout << "   ALL GRAPH METRICS TESTS PASSED!      " << std::endl;
  std::cout << "========================================" << std::endl;
}
