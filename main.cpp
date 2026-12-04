#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>

#include "tests/Tests.hpp"
#include "utils/Graph.hpp"
// #include "models/SFP.hpp"
// #include "algorithms/Solver.hpp"
#include "utils/CLI11.hpp"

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

  // bool flag_test_all = false;
  bool flag_test_graph = false;
  // bool flag_test_DSU = false;
  // bool flag_test_dijkstra = false;
  // bool flag_test_bidijkstra = false;
  // bool flag_test_SFP = false;

  // app.add_flag("--test", flag_test_all, "Runs all available tests");
  app.add_flag("--test-graph", flag_test_graph,
               "Runs only the Graph class tests");
  // app.add_flag("--test-DSU", flag_test_DSU, "Runs only the DSU struct tests");
  // app.add_flag("--test-dijkstra", flag_test_bidijkstra,
  //         "Runs only the Bidirectional Dijkstra algorithm tests");
  // app.add_flag("--test-sfp", flag_test_SFP,
  //              "Runs only the Steiner Forest Problem implementation tests");

  std::string input_file;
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
  // app.add_option("-f,--file", input_file, "Path to a single .stp file to solve")
  //     ->check(CLI::ExistingFile);
  app.add_option("-f,--file", input_file, "Path to a single .gph file to inspect")
      ->check(CLI::ExistingFile);
  // app.add_option("-a,--alpha", alpha, "Alpha parameter for constructive heuristic")
  //     ->check(CLI::Range(0.0, 1.0));
  // app.add_option("-i,--iterations", maxIter, "The limit of iterations of the metaheuristic")
  //     ->check(CLI::PositiveNumber);

  CLI11_PARSE(app, argc, argv);

  // if (flag_test_all || flag_test_graph || flag_test_dijkstra || flag_test_SFP || flag_test_DSU) {
  //   if (flag_test_all) {
  //     BidirectionalDijkstraTests();
  //     dsuTests();
  //     steinerForestTests();
  //     return 0;
  //   }
  //   if (flag_test_graph) graphTests();
  //   if (flag_test_bidijkstra) BidirectionalDijkstraTests();
  //   if (flag_test_DSU) dsuTests();
  //   if (flag_test_SFP) steinerForestTests();
  //   return 0;
  // }
  if (flag_test_graph) {
    graphTests();
    return 0;
  } 
  else if (!input_file.empty()) {
    if (!hasExtension(input_file, ".gph")) panic("The file extension must be '.gph'.");

    std::ifstream file(input_file);
    if (!file.is_open()) panic("The file cannot be opened");

    Graph g;
    auto start = std::chrono::high_resolution_clock::now();
    try {
      file >> g;
    } 
    catch (const std::exception& e) {
      panic("Error parsing .gph file\n" + std::string(e.what()));
    }
    
    auto end = std::chrono::high_resolution_clock::now();

    double timeMs = std::chrono::duration<double, std::milli>(end - start).count();
    std::cout << g;
    std::cout << "Loaded in " << std::fixed << std::setprecision(3) << timeMs
              << " ms" << std::endl;

    // if(!hasExtension(input_file, ".stp")){ panic("The file extension must be '.stp'."); }
    //
    // std::ifstream file(input_file);
    // if (!file.is_open()) { panic("The file cannot be opened"); }
    //
    // SFPProblem problem;
    // try { file >> problem;}
    // catch (const std::exception& e) { panic("Error parsing file\n" + std::string(e.what())); }
    //
    // int selectedSolvers = flag_grasp + flag_hubBreak + flag_sa + flag_guideSa;
    // if (selectedSolvers > 1) panic("Select only one metaheuristic flag at a time.");
    //
    // if (selectedSolvers == 0) {
    //   static std::random_device rd;
    //   static std::mt19937 rng(rd());
    //
    //   std::unique_ptr<ConstructiveStrategy> generate;
    //   if (flag_rapid)
    //     generate = std::make_unique<ConstructiveHeuristic>(rng, nullptr);
    //   else
    //     generate = std::make_unique<GRASPConstructiveHeuristic>(rng, nullptr, alpha);
    //
    //   auto start = std::chrono::high_resolution_clock::now();
    //   auto solution = generate->generate(&problem);
    //   auto end = std::chrono::high_resolution_clock::now();
    //
    //   if (!solution.isFeasible()) panic("No valid solution was found.");
    //   double timeMs = std::chrono::duration<double, std::milli>(end - start).count();
    //   std::cout << 0 << " " << std::fixed << std::setprecision(3) << timeMs
    //             << " " << (int)solution.getCurrentCost() << std::endl;
    // }
    // else {
    //   std::unique_ptr<SolverStrategy> metaheuristic;
    //   if (flag_grasp)
    //     metaheuristic = std::make_unique<Metaheuristics<GRASPLocalSearch>>(&problem, maxIter, alpha, flag_rapid);
    //   else if (flag_hubBreak)
    //     metaheuristic = std::make_unique<Metaheuristics<HubBreakingLocalSearch>>(&problem, maxIter, alpha, flag_rapid);
    //   else if (flag_sa)
    //     metaheuristic = std::make_unique<Metaheuristics<SALocalSearch>>(&problem, maxIter, alpha, flag_rapid);
    //   else if (flag_guideSa)
    //     metaheuristic = std::make_unique<Metaheuristics<GuideSALocalSearch>>(&problem, maxIter, alpha, flag_rapid);
    //
    //   auto solution = metaheuristic->solve();
    //   if (!solution.isFeasible()) panic("No valid solution was found.");
    // }

    return 0;
  } 
  else {
    std::cout << "No input provided. Use --help to see options." << std::endl;
    return 0;
  }
}
