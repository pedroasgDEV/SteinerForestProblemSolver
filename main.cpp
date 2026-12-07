#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>

#include "tests/Tests.hpp"
#include "utils/CLI11.hpp"
#include "utils/Graph.hpp"
#include "utils/GraphIO.hpp"
#include "utils/GraphMetrics.hpp"
// #include "models/SFP.hpp"
// #include "algorithms/Solver.hpp"

std::string getFileName(const std::string& path) {
  size_t lastSlash = path.find_last_of("/\\");
  if (lastSlash != std::string::npos) return path.substr(lastSlash + 1);
  return path;
}

bool hasExtension(const std::string& str, const std::string& suffix) {
  std::string tmp_str = getFileName(str);
  if (tmp_str.length() < suffix.length()) return false;
  return tmp_str.compare(tmp_str.length() - suffix.length(), suffix.length(), suffix) == 0;
}

void panic(const std::string& msg) {
  std::cerr << "\n========================================" << std::endl;
  std::cerr << "[FATAL ERROR]: " << msg << std::endl;
  std::cerr << "========================================\n" << std::endl;
  std::exit(EXIT_FAILURE);
}

int main(int argc, char** argv) {
  CLI::App app{"Steiner Forest Problem Solver"};

  // --- Test Flags ---
  bool flag_test_all = false;
  bool flag_test_graph = false;
  bool flag_test_metrics = false;
  bool flag_test_io = false;
  bool flag_test_DSU = false;
  bool flag_test_bidijkstra = false;
  // bool flag_test_SFP = false;

  app.add_flag("--test", flag_test_all, "Runs all available tests");
  app.add_flag("--test-graph", flag_test_graph,
               "Runs only the Graph class tests");
  app.add_flag("--test-metrics", flag_test_metrics,
               "Runs only the GraphMetrics tests");
  app.add_flag("--test-io", flag_test_io,
               "Runs only the GraphIO (.gpm) serialization tests");
  app.add_flag("--test-DSU", flag_test_DSU, "Runs only the DSU struct tests");
  app.add_flag("--test-dijkstra", flag_test_bidijkstra,
               "Runs only the Bidirectional Dijkstra algorithm tests");
  // app.add_flag("--test-sfp", flag_test_SFP,
  //              "Runs only the Steiner Forest Problem implementation tests");

  // --- Graph & Instance Inputs ---
  std::string graph_file;
  std::string instance_file;
  std::string save_gpm_file;

  bool flag_tier_fast = false;
  bool flag_tier_intermediate = false;
  bool flag_tier_full = false;

  app.add_option("-g,--graph", graph_file,
                 "Path to the graph file (.gph raw or .gpm precomputed)")
      ->check(CLI::ExistingFile);
  app.add_option("-i,--instance", instance_file,
                 "Path to the problem-specific instance file")
      ->check(CLI::ExistingFile);
  app.add_option("-o,--save-gpm", save_gpm_file,
                 "Optional output .gpm path to persist the graph and computed metrics");

  // --- Metric Tier Flags ---
  app.add_flag("-t,--tier", flag_tier_fast,
               "Compute Fast metrics O(V+E): degrees, strengths, edge weight stats, "
               "WCCs, bipartiteness, degree moments & p_k, hubs/leaves, Tarjan bridges & articulation points");
  app.add_flag("--tier-intermediate", flag_tier_intermediate,
               "Compute Intermediate metrics (Fast + O(E*alpha)): triangle counts, "
               "local/global clustering (C_i, C_delta, C(k)), avg neighbor degree (k_nn), "
               "Newman assortativity, Louvain communities & modularity Q");
  app.add_flag("--tier-full", flag_tier_full,
               "Compute Full metrics (Intermediate + O(V(V+E))): parallel Brandes "
               "betweenness centrality, node eccentricity, avg distance, diameter & avg path length <d>");
  app.footer(
    "Note (.gpm incremental computation):\n"
    "  When a precomputed .gpm file is passed via -g/--graph, metrics already\n"
    "  present in the file are preserved and will not be recomputed.\n"
    "  Example: if the .gpm file already contains Intermediate metrics, passing\n"
    "  --tier (Fast) or --tier-intermediate computes nothing new (and -o is skipped);\n"
    "  passing --tier-full computes only the missing Full-tier metrics.");

  // --- Solver Options (Reserved) ---
  // float alpha = 1.0f;
  // int maxIter = 1;
  // bool flag_grasp = false;
  // bool flag_hubBreak = false;
  // bool flag_sa = false;
  // bool flag_guideSa = false;
  // bool flag_rapid = false;

  // app.add_flag("--GRASP", flag_grasp, "Runs GRASP-SFP metaheuristic");
  // app.add_flag("--HUB", flag_hubBreak, "Runs GRASP and Hubs Break metaheuristic");
  // app.add_flag("--SA", flag_sa, "Runs Simulated Annealing metaheuristic");
  // app.add_flag("--GUIDE-SA", flag_guideSa, "Runs Instability-Guided Simulated Annealing metaheuristic");
  // app.add_flag("-r,--rapid", flag_rapid, "Runs with a rapid constructive heuristic");
  // app.add_option("-a,--alpha", alpha, "Alpha parameter for constructive heuristic")
  //     ->check(CLI::Range(0.0, 1.0));
  // app.add_option("-n,--iterations", maxIter, "The limit of iterations of the metaheuristic")
  //     ->check(CLI::PositiveNumber);

  CLI11_PARSE(app, argc, argv);

  // Test Mode
  if (flag_test_all || flag_test_graph || flag_test_metrics || flag_test_io || flag_test_DSU || flag_test_bidijkstra) {
    if (flag_test_all) {
      graphTests();
      graphMetricsTests();
      graphIOTests();
      bidirectionalDijkstraTests();
      dsuTests();
      return 0;
    }
    if (flag_test_graph) graphTests();
    if (flag_test_metrics) graphMetricsTests();
    if (flag_test_io) graphIOTests();
    if (flag_test_bidijkstra) bidirectionalDijkstraTests();
    if (flag_test_DSU) dsuTests();
    return 0;
  }

  // Validate metric tier selection
  int selectedTiers = flag_tier_fast + flag_tier_intermediate + flag_tier_full;
  if (selectedTiers > 1)
    panic("Select only one metric tier flag at a time (--tier, --tier-intermediate, or --tier-full).");

  const bool tier_requested = (selectedTiers == 1);
  MetricTier requested_tier = MetricTier::None;
  if (flag_tier_fast) requested_tier = MetricTier::Fast;
  else if (flag_tier_intermediate) requested_tier = MetricTier::Intermediate;
  else if (flag_tier_full) requested_tier = MetricTier::Full;

  // Graph (.gph / .gpm) + Optional Problem Instance Mode
  if (graph_file.empty()) {
    if (!instance_file.empty())
      panic("An instance file (-i/--instance) requires a graph file (-g/--graph).");
    std::cout << "No input provided. Use --help to see options." << std::endl;
    return 0;
  }

  const bool isGph = hasExtension(graph_file, ".gph");
  const bool isGpm = hasExtension(graph_file, ".gpm");
  if (!isGph && !isGpm)
    panic("The graph file extension must be '.gph' or '.gpm'.");

  if (!save_gpm_file.empty() && !hasExtension(save_gpm_file, ".gpm"))
    panic("The output file extension must be '.gpm'.");

  std::shared_ptr<const Graph> graph;
  GraphMetrics metrics;
  bool shouldSave = false;

  if (isGph) {
    std::ifstream file(graph_file);
    if (!file.is_open()) panic("The .gph file cannot be opened: " + graph_file);

    auto rawGraph = std::make_shared<Graph>();
    auto t0 = std::chrono::high_resolution_clock::now();
    try {
      file >> *rawGraph;
    }
    catch (const std::exception& e) {
      panic("Error parsing .gph file:\n" + std::string(e.what()));
    }
    auto t1 = std::chrono::high_resolution_clock::now();

    double parseMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

    if (tier_requested) {
      metrics = GraphMetrics(rawGraph, requested_tier);
      graph = metrics.getGraph();
      auto t2 = std::chrono::high_resolution_clock::now();
      double metricsMs = std::chrono::duration<double, std::milli>(t2 - t1).count();

      std::cout << *graph << metrics;
      std::cout << std::fixed << std::setprecision(3)
                << "Parsed .gph in " << parseMs << " ms | Computed metrics in "
                << metricsMs << " ms" << std::endl;
    }
    else {
      metrics = GraphMetrics(rawGraph, MetricTier::None);
      graph = metrics.getGraph();

      std::cout << *graph;
      std::cout << std::fixed << std::setprecision(3)
                << "Parsed .gph in " << parseMs << " ms (metrics not computed)"
                << std::endl;
    }

    shouldSave = !save_gpm_file.empty();
  }
  else {
    auto t0 = std::chrono::high_resolution_clock::now();
    try {
      metrics = GraphIO::load(graph_file);
    }
    catch (const std::exception& e) {
      panic("Error loading .gpm file:\n" + std::string(e.what()));
    }
    graph = metrics.getGraph();
    auto t1 = std::chrono::high_resolution_clock::now();

    double loadMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    double upgradeMs = 0.0;
    bool upgraded = false;

    if (tier_requested && requested_tier > metrics.getComputedTier()) {
      auto t2 = std::chrono::high_resolution_clock::now();
      metrics.compute(requested_tier);
      auto t3 = std::chrono::high_resolution_clock::now();
      upgradeMs = std::chrono::duration<double, std::milli>(t3 - t2).count();
      upgraded = true;
    }

    std::cout << *graph << metrics;
    std::cout << std::fixed << std::setprecision(3)
              << "Loaded .gpm in " << loadMs << " ms";
    if (upgraded) std::cout << " | Upgraded tier in " << upgradeMs << " ms";
    else if (tier_requested) std::cout << " | Tier already satisfied (kept existing metrics)";
    std::cout << std::endl;

    // For .gpm input: only write -o if a higher tier was actually computed
    shouldSave = !save_gpm_file.empty() && upgraded;
  }

  // Optional: Save/update .gpm cache on disk
  if (shouldSave) {
    auto t0 = std::chrono::high_resolution_clock::now();
    try {
      GraphIO::save(save_gpm_file, metrics);
    }
    catch (const std::exception& e) {
      panic("Error saving .gpm file:\n" + std::string(e.what()));
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    double saveMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    std::cout << "Saved .gpm to '" << save_gpm_file << "' in "
              << std::fixed << std::setprecision(3) << saveMs << " ms"
              << std::endl;
  }

  // Problem-Specific Instance File (uses `graph` and `metrics`)
  if (!instance_file.empty()) {
    std::ifstream instStream(instance_file);
    if (!instStream.is_open())
      panic("The instance file cannot be opened: " + instance_file);

    std::cout << "Instance file ready: " << instance_file << std::endl;

    // TODO: Plug problem model & solver here using `graph` and `metrics`:
    // SFPProblem problem(graph, metrics);
    // try { instStream >> problem; }
    // catch (const std::exception& e) {
    //   panic("Error parsing instance file:\n" + std::string(e.what()));
    // }
    //
    // int selectedSolvers = flag_grasp + flag_hubBreak + flag_sa + flag_guideSa;
    // if (selectedSolvers > 1) panic("Select only one metaheuristic flag at a time.");
    // ...
  }

  return 0;
}
