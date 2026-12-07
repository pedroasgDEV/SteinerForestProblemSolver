#include "Tests.hpp"

#include "../utils/Graph.hpp"
#include "../utils/GraphIO.hpp"
#include "../utils/GraphMetrics.hpp"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

// ============================================================================
// Temporary File RAII Helper & Exact Comparison Utilities
// ============================================================================

struct TempGpmFile {
  std::string path;

  explicit TempGpmFile(const std::string& tag) {
    auto dir = std::filesystem::temp_directory_path();
    path = (dir / ("gpm_test_" + tag + ".gpm")).string();
    std::remove(path.c_str());
  }

  ~TempGpmFile() { std::remove(path.c_str()); }

  TempGpmFile(const TempGpmFile&) = delete;
  TempGpmFile& operator=(const TempGpmFile&) = delete;
};

static bool exactOrNearDouble(double a, double b) {
  if (a == b) return true;
  return std::abs(a - b) <= 1e-14 * std::max(1.0, std::max(std::abs(a), std::abs(b)));
}

static bool exactOrNearFloat(float a, float b) {
  if (a == b) return true;
  return std::abs(a - b) <= 1e-6f * std::max(1.0f, std::max(std::abs(a), std::abs(b)));
}

static void verifyExactGraphEquality(const Graph& a, const Graph& b, bool checkName = true) {
  if (checkName) assert(a.getName() == b.getName());
  assert(a.getNumNodes() == b.getNumNodes());
  assert(a.getNumEdges() == b.getNumEdges());
  assert(a.getNumLogicalEdges() == b.getNumLogicalEdges());
  assert(exactOrNearDouble(a.getTotalWeight(), b.getTotalWeight()));
  assert(exactOrNearFloat(a.getMinEdgeWeight(), b.getMinEdgeWeight()));
  assert(exactOrNearFloat(a.getMaxEdgeWeight(), b.getMaxEdgeWeight()));

  assert(a.isDirected() == b.isDirected());
  assert(a.isMixed() == b.isMixed());
  assert(a.isWeighted() == b.isWeighted());
  assert(a.hasNegativeWeights() == b.hasNegativeWeights());
  assert(a.hasSelfLoops() == b.hasSelfLoops());
  assert(a.hasParallelEdges() == b.hasParallelEdges());

  assert(a.getPtrs() == b.getPtrs());
  const auto& ea = a.getEdges();
  const auto& eb = b.getEdges();
  assert(ea.size() == eb.size());
  for (size_t i = 0; i < ea.size(); ++i) {
    assert(ea[i].source == eb[i].source);
    assert(ea[i].target == eb[i].target);
    assert(ea[i].reverseEdgePtr == eb[i].reverseEdgePtr);
    assert(exactOrNearFloat(ea[i].weight, eb[i].weight));
  }
}

static void verifyExactMetricsEquality(const GraphMetrics& a, const GraphMetrics& b,
                                       bool checkName = true) {
  assert(a.getGraph() != nullptr && b.getGraph() != nullptr);
  verifyExactGraphEquality(*a.getGraph(), *b.getGraph(), checkName);

  const MetricTier tier = a.getComputedTier();
  assert(tier == b.getComputedTier());

  if (tier == MetricTier::None) {
    assert(b.getEdgeFlags().empty());
    assert(b.getComponentMetrics().empty());
    assert(b.getNodeMetrics().degree.empty());
    return;
  }

  assert(a.getEdgeFlags() == b.getEdgeFlags());

  // GlobalMetrics
  const auto& ga = a.getGlobalMetrics();
  const auto& gb = b.getGlobalMetrics();
  assert(ga.nComponents == gb.nComponents);
  assert(ga.giantComponentId == gb.giantComponentId);
  assert(exactOrNearDouble(ga.giantComponentFraction, gb.giantComponentFraction));
  assert(ga.isBipartite == gb.isBipartite);
  assert(exactOrNearDouble(ga.avgDegree, gb.avgDegree));
  assert(ga.maxDegree == gb.maxDegree);
  assert(exactOrNearDouble(ga.degreeStdDev, gb.degreeStdDev));
  assert(exactOrNearDouble(ga.secondMoment, gb.secondMoment));
  assert(exactOrNearDouble(ga.heterogeneityRatio, gb.heterogeneityRatio));
  assert(ga.totalBridges == gb.totalBridges);
  assert(ga.totalArticulationPoints == gb.totalArticulationPoints);

  assert(ga.degreeDistribution.size() == gb.degreeDistribution.size());
  for (size_t k = 0; k < ga.degreeDistribution.size(); ++k) {
    assert(exactOrNearDouble(ga.degreeDistribution[k], gb.degreeDistribution[k]));
  }

  if (tier >= MetricTier::Intermediate) {
    assert(exactOrNearDouble(ga.avgClustering, gb.avgClustering));
    assert(exactOrNearDouble(ga.globalClustering, gb.globalClustering));
    assert(exactOrNearDouble(ga.assortativity, gb.assortativity));
    assert(ga.nCommunities == gb.nCommunities);
    assert(exactOrNearDouble(ga.modularity, gb.modularity));
    assert(ga.clusteringByDegree.size() == gb.clusteringByDegree.size());
    for (size_t k = 0; k < ga.clusteringByDegree.size(); ++k) {
      assert(exactOrNearDouble(ga.clusteringByDegree[k], gb.clusteringByDegree[k]));
    }
  }

  if (tier >= MetricTier::Full) {
    assert(ga.diameter == gb.diameter);
    assert(exactOrNearDouble(ga.avgPathLength, gb.avgPathLength));
  }

  // ComponentMetrics
  const auto& ca = a.getComponentMetrics();
  const auto& cb = b.getComponentMetrics();
  assert(ca.size() == cb.size());
  for (size_t i = 0; i < ca.size(); ++i) {
    assert(ca[i].id == cb[i].id);
    assert(ca[i].nNodes == cb[i].nNodes);
    assert(ca[i].nEdges == cb[i].nEdges);
    assert(exactOrNearDouble(ca[i].totalWeight, cb[i].totalWeight));
    assert(ca[i].isGiant == cb[i].isGiant);
    assert(exactOrNearDouble(ca[i].density, cb[i].density));
    assert(exactOrNearDouble(ca[i].avgDegree, cb[i].avgDegree));
    assert(ca[i].maxDegree == cb[i].maxDegree);
    assert(exactOrNearDouble(ca[i].degreeStdDev, cb[i].degreeStdDev));
    assert(exactOrNearDouble(ca[i].secondMoment, cb[i].secondMoment));
    assert(exactOrNearDouble(ca[i].heterogeneityRatio, cb[i].heterogeneityRatio));
    assert(ca[i].nBridges == cb[i].nBridges);
    assert(ca[i].nArticulationPoints == cb[i].nArticulationPoints);
    if (tier >= MetricTier::Intermediate) {
      assert(exactOrNearDouble(ca[i].avgClustering, cb[i].avgClustering));
      assert(exactOrNearDouble(ca[i].globalClustering, cb[i].globalClustering));
      assert(exactOrNearDouble(ca[i].assortativity, cb[i].assortativity));
    }
    if (tier >= MetricTier::Full) {
      assert(ca[i].diameter == cb[i].diameter);
      assert(exactOrNearDouble(ca[i].avgPathLength, cb[i].avgPathLength));
    }
  }

  // NodeMetrics
  const auto& na = a.getNodeMetrics();
  const auto& nb = b.getNodeMetrics();
  assert(na.degree == nb.degree);
  assert(na.inDegree == nb.inDegree);
  assert(na.outDegree == nb.outDegree);
  assert(na.componentId == nb.componentId);
  assert(na.flags == nb.flags);
  assert(na.strength.size() == nb.strength.size());
  for (size_t u = 0; u < na.strength.size(); ++u) {
    assert(exactOrNearDouble(na.strength[u], nb.strength[u]));
    assert(exactOrNearFloat(na.avgEdgeWeight[u], nb.avgEdgeWeight[u]));
    assert(exactOrNearFloat(na.minEdgeWeight[u], nb.minEdgeWeight[u]));
    assert(exactOrNearFloat(na.maxEdgeWeight[u], nb.maxEdgeWeight[u]));
  }
  if (tier >= MetricTier::Intermediate) {
    assert(na.communityId == nb.communityId);
    assert(na.clusteringCoeff.size() == nb.clusteringCoeff.size());
    assert(na.avgNeighborDegree.size() == nb.avgNeighborDegree.size());
    for (size_t u = 0; u < na.clusteringCoeff.size(); ++u) {
      assert(exactOrNearDouble(na.clusteringCoeff[u], nb.clusteringCoeff[u]));
      assert(exactOrNearDouble(na.avgNeighborDegree[u], nb.avgNeighborDegree[u]));
    }
  }
  if (tier >= MetricTier::Full) {
    assert(na.eccentricity == nb.eccentricity);
    assert(na.betweenness.size() == nb.betweenness.size());
    assert(na.avgDistance.size() == nb.avgDistance.size());
    for (size_t u = 0; u < na.betweenness.size(); ++u) {
      assert(exactOrNearDouble(na.betweenness[u], nb.betweenness[u]));
      assert(exactOrNearDouble(na.avgDistance[u], nb.avgDistance[u]));
    }
  }
}

static std::string readAllText(const std::string& path) {
  std::ifstream in(path, std::ios::in | std::ios::binary);
  assert(in.good());
  std::ostringstream oss;
  oss << in.rdbuf();
  return oss.str();
}

static void writeAllText(const std::string& path, const std::string& content) {
  std::ofstream out(path, std::ios::out | std::ios::binary | std::ios::trunc);
  assert(out.good());
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
  assert(out.good());
}

// ============================================================================
// Unit Tests
// ============================================================================

static void testRoundTripAllTiersAndOverloads() {
  std::cout << "[Test] Round-Trip Across All MetricTiers & API Overloads...";

  auto g = std::make_shared<Graph>(
      std::vector<RawEdge>{
          {0, 1, 1.5f, false}, {1, 2, 2.25f, false}, {2, 0, 3.75f, false},
          {2, 3, 4.0f, false}, {3, 4, 5.5f, false},  {4, 5, 6.125f, false},
          {5, 3, 2.0f, false}, {6, 7, 1.0f, false}},
      9, "all_tiers_graph");

  const MetricTier tiers[] = {MetricTier::None, MetricTier::Fast,
                              MetricTier::Intermediate, MetricTier::Full};

  for (MetricTier tier : tiers) {
    GraphMetrics orig(g, tier);

    // 1. Two-arg save + single-arg load
    TempGpmFile f1("tier_" + std::to_string(static_cast<int>(tier)));
    GraphIO::save(f1.path, orig);
    GraphMetrics loaded1 = GraphIO::load(f1.path);
    verifyExactMetricsEquality(orig, loaded1);

    // 2. Three-arg save + three-arg load (checks shared_ptr unpacking)
    TempGpmFile f2("tier_ov_" + std::to_string(static_cast<int>(tier)));
    GraphIO::save(f2.path, *g, orig);
    std::shared_ptr<const Graph> outGraph;
    GraphMetrics outMetrics;
    GraphIO::load(f2.path, outGraph, outMetrics);
    assert(outGraph != nullptr);
    assert(outGraph.get() == outMetrics.getGraph().get());
    assert(outGraph.use_count() >= 2);
    verifyExactMetricsEquality(orig, outMetrics);
  }

  // Explicitly test saving unbound GraphMetrics paired with a Graph via 3-arg save
  {
    TempGpmFile fUnbound("unbound_with_graph");
    GraphMetrics unboundNone;
    GraphIO::save(fUnbound.path, *g, unboundNone);
    GraphMetrics loaded = GraphIO::load(fUnbound.path);
    assert(loaded.getComputedTier() == MetricTier::None);
    verifyExactGraphEquality(*g, *loaded.getGraph());
  }

  std::cout << " -> Passed." << std::endl;
}

static void testRoundTripAllGraphTypes() {
  std::cout << "[Test] Round-Trip for Directed, Mixed, Multigraph, Edgeless, Single & Empty...";

  auto roundTripCheck = [](const std::shared_ptr<Graph>& g, MetricTier tier,
                           const std::string& tag) {
    GraphMetrics orig(g, tier);
    TempGpmFile tmp(tag);
    GraphIO::save(tmp.path, orig);
    GraphMetrics loaded = GraphIO::load(tmp.path);
    verifyExactMetricsEquality(orig, loaded);
  };

  // Directed graph with anti-parallel arcs & sink
  roundTripCheck(
      std::make_shared<Graph>(
          std::vector<RawEdge>{{0, 1, 1.0f, true}, {1, 0, 2.0f, true},
                               {1, 2, 3.0f, true}, {0, 2, 4.0f, true},
                               {2, 3, 5.0f, true}},
          4, "directed_g"),
      MetricTier::Full, "directed");

  // Mixed multigraph with parallel edges, self-loops, negative weights, isolated node
  roundTripCheck(
      std::make_shared<Graph>(
          std::vector<RawEdge>{{0, 1, -10.5f, false}, {0, 1, 2.5f, false},
                               {1, 2, 3.0f, true},    {1, 2, 4.0f, false},
                               {2, 2, -1.25f, false}, {2, 2, 0.75f, true},
                               {3, 1, 8.0f, true}},
          5, "mixed_multi_neg"),
      MetricTier::Full, "mixed_multi");

  // Edgeless graph (V > 0, E = 0)
  roundTripCheck(std::make_shared<Graph>(std::vector<RawEdge>{}, 6, "edgeless_6"),
                 MetricTier::Full, "edgeless");

  // Single vertex with self-loop
  roundTripCheck(std::make_shared<Graph>(std::vector<RawEdge>{{0, 0, 1.0f, false}}, 1, "single_loop"),
                 MetricTier::Full, "single_loop");

  // Zero-weight edges
  roundTripCheck(
      std::make_shared<Graph>(
          std::vector<RawEdge>{{0, 1, 0.0f, false}, {1, 2, 0.0f, false}},
          3, "zero_w"),
      MetricTier::Full, "zero_w");

  // Empty default Graph (V = 0, E = 0) at None and Full tiers
  roundTripCheck(std::make_shared<Graph>(), MetricTier::None, "empty_none");
  roundTripCheck(std::make_shared<Graph>(), MetricTier::Full, "empty_full");

  std::cout << " -> Passed." << std::endl;
}

static void testSpecialNamesAndFloatingPointPrecision() {
  std::cout << "[Test] Special Graph Names (Spaces/Control Chars/Empty) & Float Precision...";

  // Name with spaces
  {
    auto g = std::make_shared<Graph>(
        std::vector<RawEdge>{{0, 1, 1e-6f, false}, {1, 2, 1e6f, false},
                             {2, 0, -0.12345678f, false}, {0, 3, 3.14159265f, false}},
        4, "Steiner Forest Instance 42 (v2)");
    GraphMetrics orig(g, MetricTier::Full);
    TempGpmFile tmp("name_spaces");
    GraphIO::save(tmp.path, orig);
    GraphMetrics loaded = GraphIO::load(tmp.path);
    verifyExactMetricsEquality(orig, loaded);
    assert(loaded.getGraph()->getName() == "Steiner Forest Instance 42 (v2)");
  }

  // Name with \t, \r, \n -> sanitized to spaces on save
  {
    auto g = std::make_shared<Graph>(
        std::vector<RawEdge>{{0, 1, 1.0f, false}}, 2, "line1\tcol2\r\nline2");
    GraphMetrics orig(g, MetricTier::Fast);
    TempGpmFile tmp("name_ctrl");
    GraphIO::save(tmp.path, orig);
    GraphMetrics loaded = GraphIO::load(tmp.path);
    verifyExactMetricsEquality(orig, loaded, /*checkName=*/false);
    assert(loaded.getGraph()->getName() == "line1 col2  line2");
  }

  // Empty name
  {
    auto g = std::make_shared<Graph>(
        std::vector<RawEdge>{{0, 1, 2.5f, false}}, 2, "");
    GraphMetrics orig(g, MetricTier::Fast);
    TempGpmFile tmp("name_empty");
    GraphIO::save(tmp.path, orig);
    GraphMetrics loaded = GraphIO::load(tmp.path);
    verifyExactMetricsEquality(orig, loaded);
    assert(loaded.getGraph()->getName().empty());
  }

  std::cout << " -> Passed." << std::endl;
}

static void testIncrementalUpgradeAfterLoad() {
  std::cout << "[Test] Post-Load Incremental Tier Upgrades (Zero Re-Parse / Zero Re-Sort)...";

  auto testUpgradeForGraph = [](const std::shared_ptr<Graph>& g, const std::string& tag) {
    GraphMetrics referenceFull(g, MetricTier::Full);

    // Save None -> Load -> compute(Full)
    {
      GraphMetrics mNone(g, MetricTier::None);
      TempGpmFile tmp(tag + "_none");
      GraphIO::save(tmp.path, mNone);
      GraphMetrics loaded = GraphIO::load(tmp.path);
      loaded.compute(MetricTier::Full);
      verifyExactMetricsEquality(referenceFull, loaded);
    }

    // Save Fast -> Load -> compute(Intermediate) -> compute(Full)
    {
      GraphMetrics mFast(g, MetricTier::Fast);
      TempGpmFile tmp(tag + "_fast");
      GraphIO::save(tmp.path, mFast);
      GraphMetrics loaded = GraphIO::load(tmp.path);
      loaded.compute(MetricTier::Intermediate);
      loaded.compute(MetricTier::Full);
      verifyExactMetricsEquality(referenceFull, loaded);
    }

    // Save Intermediate -> Load -> compute(Full)
    {
      GraphMetrics mInter(g, MetricTier::Intermediate);
      TempGpmFile tmp(tag + "_inter");
      GraphIO::save(tmp.path, mInter);
      GraphMetrics loaded = GraphIO::load(tmp.path);
      loaded.compute(MetricTier::Full);
      verifyExactMetricsEquality(referenceFull, loaded);
    }

    // Verify loaded Graph can also drive a brand-new GraphMetrics cleanly
    {
      GraphMetrics mFull(g, MetricTier::Full);
      TempGpmFile tmp(tag + "_recompute");
      GraphIO::save(tmp.path, mFull);
      GraphMetrics loaded = GraphIO::load(tmp.path);
      GraphMetrics recomputed(loaded.getGraph(), MetricTier::Full);
      verifyExactMetricsEquality(referenceFull, recomputed);
    }
  };

  // Undirected
  testUpgradeForGraph(
      std::make_shared<Graph>(
          std::vector<RawEdge>{{0, 1, 1.0f, false}, {1, 2, 2.0f, false}, {2, 0, 3.0f, false},
                               {2, 3, 4.0f, false}, {3, 4, 5.0f, false}, {4, 5, 6.0f, false},
                               {5, 3, 7.0f, false}},
          6, "upgrade_undir"),
      "up_undir");

  // Directed/Mixed
  testUpgradeForGraph(
      std::make_shared<Graph>(
          std::vector<RawEdge>{{0, 1, 1.0f, true},  {1, 2, 2.0f, true},  {2, 0, 3.0f, true},
                               {2, 3, 4.0f, false}, {3, 4, 5.0f, true},  {4, 3, 6.0f, true}},
          5, "upgrade_mixed"),
      "up_mixed");

  std::cout << " -> Passed." << std::endl;
}

static void testHumanReadableFormatCRLFAndOptionalEdgeFlags() {
  std::cout << "[Test] Human-Readable Format, Windows CRLF, Comments & Legacy Edge Header...";

  auto g = std::make_shared<Graph>(
      std::vector<RawEdge>{{0, 1, 1.5f, false}, {1, 2, 2.5f, false}, {2, 0, 3.5f, false}},
      3, "format_check");
  GraphMetrics orig(g, MetricTier::Full);

  TempGpmFile tmp("format_orig");
  GraphIO::save(tmp.path, orig);

  std::string text = readAllText(tmp.path);
  assert(text.find("# GPM v1") != std::string::npos);
  assert(text.find("[GRAPH]\n") != std::string::npos);
  assert(text.find("[GLOBAL]\n") != std::string::npos);
  assert(text.find("[DEGREE_DIST]\nk\tp_k\tC_k\n") != std::string::npos);
  assert(text.find("[COMPONENTS]\nid\tnNodes\t") != std::string::npos);
  assert(text.find("[NODES]\nid\tdegree\t") != std::string::npos);
  assert(text.find("[EDGES]\nsource\ttarget\treverseEdgePtr\tweight\tflags\n") != std::string::npos);

  // Convert LF -> CRLF and inject extra comments and blank lines
  std::string crlf = "# Custom user note\r\n\r\n";
  for (char c : text) {
    if (c == '\n') crlf += "\r\n";
    else crlf += c;
  }
  crlf += "\r\n# Trailing comment\r\n";

  TempGpmFile tmpCrlf("format_crlf");
  writeAllText(tmpCrlf.path, crlf);
  GraphMetrics loadedCrlf = GraphIO::load(tmpCrlf.path);
  verifyExactMetricsEquality(orig, loadedCrlf);

  // Strip "flags" column from [EDGES] while tier >= Fast -> should default edgeFlags to EDGE_NONE
  std::string noFlagsText;
  std::istringstream iss(text);
  std::string line;
  bool inEdges = false;
  bool headerSeen = false;
  while (std::getline(iss, line)) {
    if (line == "[EDGES]") {
      inEdges = true;
      noFlagsText += line + "\n";
      continue;
    }
    if (inEdges && !headerSeen) {
      headerSeen = true;
      noFlagsText += "source\ttarget\treverseEdgePtr\tweight\n";
      continue;
    }
    if (inEdges && !line.empty()) {
      size_t lastTab = line.rfind('\t');
      assert(lastTab != std::string::npos);
      noFlagsText += line.substr(0, lastTab) + "\n";
    } else {
      noFlagsText += line + "\n";
    }
  }

  TempGpmFile tmpNoFlags("edges_no_flags");
  writeAllText(tmpNoFlags.path, noFlagsText);
  GraphMetrics loadedNoFlags = GraphIO::load(tmpNoFlags.path);
  assert(static_cast<int>(loadedNoFlags.getEdgeFlags().size()) == g->getNumEdges());
  for (uint8_t fl : loadedNoFlags.getEdgeFlags()) assert(fl == EDGE_NONE);

  std::cout << " -> Passed." << std::endl;
}

static void testLargeBufferFlushStress() {
  std::cout << "[Test] Large File (>1 MB) BufferedWriter & Reader Refill Stress...";

  // V = 5000, ~18000 logical edges -> ~36000 CSR edges -> >1.2 MB .gpm file
  const int V = 5000;
  std::mt19937 rng(2026);
  std::uniform_int_distribution<int> nodeDist(0, V - 1);
  std::uniform_real_distribution<float> wDist(0.1f, 50.0f);

  std::vector<RawEdge> raw;
  raw.reserve(18000);
  for (int u = 0; u < V - 1; ++u) raw.push_back({u, u + 1, wDist(rng), false});
  for (int i = 0; i < 13000; ++i) {
    raw.push_back({nodeDist(rng), nodeDist(rng), wDist(rng), false});
  }

  auto g = std::make_shared<Graph>(raw, V, "large_buffer_5000");
  GraphMetrics orig(g, MetricTier::Fast);

  TempGpmFile tmp("large_buf");
  GraphIO::save(tmp.path, orig);

  auto fileSize = std::filesystem::file_size(tmp.path);
  assert(fileSize > (1u << 20));  // Exceeds both 256 KB write buffer and 1 MB read buffer

  GraphMetrics loaded = GraphIO::load(tmp.path);
  verifyExactMetricsEquality(orig, loaded);

  std::cout << " -> Passed (" << (fileSize / 1024) << " KB)." << std::endl;
}

static void testErrorHandlingAndCorruptedFiles() {
  std::cout << "[Test] Error Handling & Corrupted .gpm Files (All Exception Paths)...";

  auto expectInvalidArg = [](auto fn) {
    bool threw = false;
    try {
      fn();
    } catch (const std::invalid_argument&) {
      threw = true;
    }
    assert(threw);
  };

  auto expectRuntimeErr = [](auto fn) {
    bool threw = false;
    try {
      fn();
    } catch (const std::runtime_error&) {
      threw = true;
    }
    assert(threw);
  };

  auto g1 = std::make_shared<Graph>(std::vector<RawEdge>{{0, 1, 1.0f, false}}, 2, "g1");
  auto g2 = std::make_shared<Graph>(std::vector<RawEdge>{{0, 1, 2.0f, false}}, 2, "g2");
  GraphMetrics m1(g1, MetricTier::Fast);
  GraphMetrics unbound;

  TempGpmFile errOut("err_out");

  // 1. Save with unbound GraphMetrics (2-arg overload)
  expectInvalidArg([&]() { GraphIO::save(errOut.path, unbound); });

  // 2. Save with mismatched Graph vs GraphMetrics (3-arg overload)
  expectInvalidArg([&]() { GraphIO::save(errOut.path, *g2, m1); });

  // 3. Save to invalid/nonexistent path
  expectRuntimeErr([&]() {
    GraphIO::save("/nonexistent_gpm_dir_999999/should_fail.gpm", m1);
  });

  // 4. Load nonexistent file
  expectRuntimeErr([]() {
    GraphIO::load("/nonexistent_gpm_dir_999999/missing.gpm");
  });

  // Helper to test corrupted file contents
  auto expectCorruptedLoad = [&](const std::string& tag, const std::string& badContent) {
    TempGpmFile tmp("bad_" + tag);
    writeAllText(tmp.path, badContent);
    expectRuntimeErr([&]() { GraphIO::load(tmp.path); });
  };

  // 5. Unknown section header
  expectCorruptedLoad("unknown_sec", "[GRAPH]\n[BOGUS]\n");

  // 6. Missing required sections ([GRAPH], [GLOBAL], [EDGES])
  expectCorruptedLoad("missing_graph", "[GLOBAL]\ncomputedTier\t0\n[EDGES]\ns\tt\tr\tw\n");
  expectCorruptedLoad("missing_global", "[GRAPH]\nnNodes\t0\nnEdges\t0\n[EDGES]\ns\tt\tr\tw\n");
  expectCorruptedLoad("missing_edges", "[GRAPH]\nnNodes\t0\nnEdges\t0\n[GLOBAL]\ncomputedTier\t0\n");

  // 7. Invalid computedTier (< 0 and > 3)
  expectCorruptedLoad("bad_tier_neg",
                      "[GRAPH]\nnNodes\t1\nnEdges\t0\n[GLOBAL]\ncomputedTier\t-1\n[EDGES]\ns\tt\tr\tw\n");
  expectCorruptedLoad("bad_tier_hi",
                      "[GRAPH]\nnNodes\t1\nnEdges\t0\n[GLOBAL]\ncomputedTier\t4\n[EDGES]\ns\tt\tr\tw\n");

  // 8. Negative graph/metric dimensions
  expectCorruptedLoad("neg_nodes",
                      "[GRAPH]\nnNodes\t-1\nnEdges\t0\n[GLOBAL]\ncomputedTier\t1\n[NODES]\nid\n[EDGES]\ns\tt\tr\tw\n");
  expectCorruptedLoad("neg_edges",
                      "[GRAPH]\nnNodes\t1\nnEdges\t-5\n[GLOBAL]\ncomputedTier\t0\n[EDGES]\ns\tt\tr\tw\n");
  expectCorruptedLoad("neg_maxdeg",
                      "[GRAPH]\nnNodes\t1\nnEdges\t0\n[GLOBAL]\ncomputedTier\t1\nmaxDegree\t-1\n"
                      "[DEGREE_DIST]\nk\tp_k\n[EDGES]\ns\tt\tr\tw\n");
  expectCorruptedLoad("neg_comps",
                      "[GRAPH]\nnNodes\t1\nnEdges\t0\n[GLOBAL]\ncomputedTier\t1\nnComponents\t-2\n"
                      "[COMPONENTS]\nid\n[EDGES]\ns\tt\tr\tw\n");

  // 9. Malformed numbers / missing tokens / uint8 overflow
  expectCorruptedLoad("bad_int",
                      "[GRAPH]\nnNodes\tabc\nnEdges\t0\n[GLOBAL]\ncomputedTier\t0\n[EDGES]\ns\tt\tr\tw\n");
  expectCorruptedLoad("missing_int",
                      "[GRAPH]\nnNodes\n[GLOBAL]\ncomputedTier\t0\n[EDGES]\ns\tt\tr\tw\n");
  expectCorruptedLoad("bad_float",
                      "[GRAPH]\nnNodes\t1\nnEdges\t0\nminEdgeWeight\tnot_a_float\n"
                      "[GLOBAL]\ncomputedTier\t0\n[EDGES]\ns\tt\tr\tw\n");
  expectCorruptedLoad("bad_double",
                      "[GRAPH]\nnNodes\t1\nnEdges\t0\ntotalWeight\tnot_a_double\n"
                      "[GLOBAL]\ncomputedTier\t0\n[EDGES]\ns\tt\tr\tw\n");
  expectCorruptedLoad("bad_uint8_flag",
                      "[GRAPH]\nnNodes\t2\nnEdges\t1\n[GLOBAL]\ncomputedTier\t1\n"
                      "[EDGES]\nsource\ttarget\treverseEdgePtr\tweight\tflags\n0\t1\t-1\t1.0\t256\n");

  // 10. Out-of-bounds indices in [DEGREE_DIST], [COMPONENTS], [NODES]
  expectCorruptedLoad("oob_deg_dist",
                      "[GRAPH]\nnNodes\t1\nnEdges\t0\n[GLOBAL]\ncomputedTier\t1\nmaxDegree\t0\n"
                      "[DEGREE_DIST]\nk\tp_k\n5\t1.0\n[EDGES]\ns\tt\tr\tw\n");
  expectCorruptedLoad("oob_comp",
                      "[GRAPH]\nnNodes\t1\nnEdges\t0\n[GLOBAL]\ncomputedTier\t1\nnComponents\t1\n"
                      "[COMPONENTS]\nid\tnNodes\tnEdges\ttotalWeight\tisGiant\tdensity\tavgDegree\t"
                      "maxDegree\tdegreeStdDev\tsecondMoment\theterogeneityRatio\tnBridges\tnArticulationPoints\n"
                      "3\t1\t0\t0\t1\t0\t0\t0\t0\t0\t0\t0\t0\n[EDGES]\ns\tt\tr\tw\n");
  expectCorruptedLoad("oob_node",
                      "[GRAPH]\nnNodes\t1\nnEdges\t0\n[GLOBAL]\ncomputedTier\t1\n"
                      "[NODES]\nid\tdegree\tinDegree\toutDegree\tstrength\tavgEdgeWeight\t"
                      "minEdgeWeight\tmaxEdgeWeight\tcomponentId\tflags\n"
                      "4\t0\t0\t0\t0\t0\t0\t0\t0\t0\n[EDGES]\ns\tt\tr\tw\n");

  // 11. Out-of-bounds edge endpoints, unsorted sources, invalid reverseEdgePtr, edge count mismatch
  expectCorruptedLoad("oob_edge_ep",
                      "[GRAPH]\nnNodes\t2\nnEdges\t1\n[GLOBAL]\ncomputedTier\t0\n"
                      "[EDGES]\nsource\ttarget\treverseEdgePtr\tweight\n0\t9\t-1\t1.0\n");
  expectCorruptedLoad("unsorted_edges",
                      "[GRAPH]\nnNodes\t3\nnEdges\t2\n[GLOBAL]\ncomputedTier\t0\n"
                      "[EDGES]\nsource\ttarget\treverseEdgePtr\tweight\n"
                      "2\t0\t-1\t1.0\n1\t0\t-1\t1.0\n");
  expectCorruptedLoad("bad_rev_ptr",
                      "[GRAPH]\nnNodes\t2\nnEdges\t1\n[GLOBAL]\ncomputedTier\t0\n"
                      "[EDGES]\nsource\ttarget\treverseEdgePtr\tweight\n0\t1\t5\t1.0\n");
  expectCorruptedLoad("edge_count_mismatch",
                      "[GRAPH]\nnNodes\t2\nnEdges\t3\n[GLOBAL]\ncomputedTier\t0\n"
                      "[EDGES]\nsource\ttarget\treverseEdgePtr\tweight\n0\t1\t-1\t1.0\n");

  std::cout << " -> Passed." << std::endl;
}

static void testRandomizedRoundTripStress() {
  std::cout << "[Test] Randomized Round-Trip Stress Across Tiers & Topologies (16 Trials)...";

  std::mt19937 rng(4242);
  const MetricTier tiers[] = {MetricTier::None, MetricTier::Fast,
                              MetricTier::Intermediate, MetricTier::Full};

  for (int trial = 0; trial < 16; ++trial) {
    int V = 3 + (trial * 7) % 50;
    int nRaw = (trial % 5 == 0) ? 0 : (V * 3);
    std::uniform_int_distribution<int> nodeDist(0, V - 1);
    std::uniform_int_distribution<int> wDist(-20, 40);
    std::bernoulli_distribution dirDist((trial % 3 == 0) ? 0.0 : ((trial % 3 == 1) ? 1.0 : 0.45));

    std::vector<RawEdge> raw;
    raw.reserve(nRaw);
    for (int i = 0; i < nRaw; ++i) {
      raw.push_back({nodeDist(rng), nodeDist(rng),
                     static_cast<float>(wDist(rng)) * 0.25f, dirDist(rng)});
    }

    auto g = std::make_shared<Graph>(raw, V, "rand_io_" + std::to_string(trial));
    MetricTier tier = tiers[trial % 4];
    GraphMetrics orig(g, tier);

    TempGpmFile tmp("rand_" + std::to_string(trial));
    GraphIO::save(tmp.path, orig);
    GraphMetrics loaded = GraphIO::load(tmp.path);
    verifyExactMetricsEquality(orig, loaded);
  }

  std::cout << " -> Passed." << std::endl;
}

void graphIOTests() {
  std::cout << std::endl;
  std::cout << "========================================" << std::endl;
  std::cout << "        STARTING GRAPH IO TEST SUITE    " << std::endl;
  std::cout << "========================================" << std::endl;

  testRoundTripAllTiersAndOverloads();
  testRoundTripAllGraphTypes();
  testSpecialNamesAndFloatingPointPrecision();
  testIncrementalUpgradeAfterLoad();
  testHumanReadableFormatCRLFAndOptionalEdgeFlags();
  testLargeBufferFlushStress();
  testErrorHandlingAndCorruptedFiles();
  testRandomizedRoundTripStress();

  std::cout << "========================================" << std::endl;
  std::cout << "      ALL GRAPH IO TESTS PASSED!        " << std::endl;
  std::cout << "========================================" << std::endl;
}
