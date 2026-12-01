#include <algorithm>
#include <utility>
#include <vector>
#include <cmath>

#include "Solver.hpp"

bool GRASPLocalSearch::optimize(SFPSolution* solution) {
  if (!dijkstra)
    dijkstra = std::make_shared<BidirectionalDijkstraEngine>(
        solution->getProblem()->getGraphPtr());

  int nEdges = solution->getProblem()->getNEdges();
  std::vector<uint8_t> ditchs(nEdges, 0);

  const std::vector<SolutionEdge>* edgesToTest = solution->getEdges();

  std::vector<int> affectedPairs;
  affectedPairs.reserve(solution->getNPairs());
  SFPNeighborhood destroy;
  destroy.moves.reserve(solution->getNPairs());
  SFPNeighborhood repair;
  repair.moves.reserve(solution->getNPairs());

  double currentBestCost = solution->getCurrentCost();
  bool foundAnyImprovement = false;

  for (const auto& edgeToDrop : *edgesToTest) {
    if (!solution->isEdgeActive(edgeToDrop.id)) continue;

    ditchs[edgeToDrop.id] = 1;
    if (edgeToDrop.reverse_id != -1) ditchs[edgeToDrop.reverse_id] = 1;

    affectedPairs.clear();
    destroy.moves.clear();
    repair.moves.clear();

    for (int pair_id : *solution->getEdgePairs(edgeToDrop.id)){
      affectedPairs.push_back(pair_id);
      destroy.moves.push_back({solution, MoveType::DSCNCT_PAIR, pair_id, *solution->getPairEdges(pair_id)});
    }

    destroy.apply();
    bool feasible = true;

    for (auto pair : affectedPairs) {
      auto [source, target] = solution->getPairNodes(pair);

      auto result = dijkstra->getShortPath(source, target, solution->getBitmask(), &ditchs);

      if (result.second < 0) {
        feasible = false;
        break;
      }

      repair.addMoveApplying({solution, MoveType::CNCT_PAIR, pair, std::move(result.first)});
    }

    double newCost = solution->getCurrentCost();

    if (feasible && newCost < currentBestCost - 1e-4) {
      currentBestCost = newCost;
      foundAnyImprovement = true;
    } else {
      repair.undo();
      destroy.undo();
    }

    ditchs[edgeToDrop.id] = 0;
    if (edgeToDrop.reverse_id != -1) ditchs[edgeToDrop.reverse_id] = 0;
  }
  return foundAnyImprovement;
}


bool HubBreakingLocalSearch::optimize(SFPSolution* solution) {
  if (!dijkstra)
    dijkstra = std::make_shared<BidirectionalDijkstraEngine>(
        solution->getProblem()->getGraphPtr());

  const auto* problem = solution->getProblem();
  const auto graph = problem->getGraphPtr();
  int nNodes = problem->getNNodes();
  int nEdges = problem->getNEdges();

  struct HubInfo {
    int nodeId;
    std::vector<int> activeEdges;
    double totalCost = 0.0;
    double instabilityIndex = 0.0;
  };

  std::vector<HubInfo> hubs(nNodes);
  for (int i = 0; i < nNodes; ++i) hubs[i].nodeId = i;

  const auto* active_edges = solution->getEdges();
  for (const auto& sEdge : *active_edges) { 
    int u = graph->edges[sEdge.id].source;
    int v = graph->edges[sEdge.id].target;
    double weight = sEdge.weight; 

    hubs[u].activeEdges.push_back(sEdge.id);
    hubs[u].totalCost += weight;

    hubs[v].activeEdges.push_back(sEdge.id);
    hubs[v].totalCost += weight;
  }

  std::vector<HubInfo> hubsToTest;
  hubsToTest.reserve(nNodes);

  for (auto& hub : hubs) {
    if ((int) hub.activeEdges.size() < 3) continue;
 
    std::vector<int> affectedPairs; 
    for (int edgeId : hub.activeEdges) { 
      const auto* pList = solution->getEdgePairs(edgeId); 
      affectedPairs.insert(affectedPairs.end(), pList->begin(), pList->end());
    }
    
    std::sort(affectedPairs.begin(), affectedPairs.end());
    affectedPairs.erase(std::unique(affectedPairs.begin(), affectedPairs.end()), affectedPairs.end());

    if (affectedPairs.empty()) continue;
 
    double sumSynergy = 0.0; 
    for (int pId : affectedPairs) 
      sumSynergy += (1.0 + solution->getPair(pId).synergy); 
    
    double averageSynergy = sumSynergy / affectedPairs.size();

    hub.instabilityIndex = hub.totalCost / averageSynergy;
    hubsToTest.push_back(hub);
  }

  std::sort(hubsToTest.begin(), hubsToTest.end(),
            [](const HubInfo& a, const HubInfo& b) {
              return a.instabilityIndex > b.instabilityIndex;
            }); 
 
  std::vector<uint8_t> ditchs(nEdges, 0); 
  double currentBestCost = solution->getCurrentCost(); 
  bool foundAnyImprovement = false;

  for (const auto& hub : hubsToTest) {
 
    std::vector<int> validEdgesToDrop; 
    for (int edgeId : hub.activeEdges) 
      if (solution->isEdgeActive(edgeId)) validEdgesToDrop.push_back(edgeId);

    if ((int) validEdgesToDrop.size() < 3) continue;
 
    std::vector<int> pairsToRepair; 
    for (int edgeId : validEdgesToDrop) { 
      const auto* pList = solution->getEdgePairs(edgeId); 
      pairsToRepair.insert(pairsToRepair.end(), pList->begin(), pList->end());
    }
    std::sort(pairsToRepair.begin(), pairsToRepair.end());
    pairsToRepair.erase(std::unique(pairsToRepair.begin(), pairsToRepair.end()), pairsToRepair.end());

    std::sort(pairsToRepair.begin(), pairsToRepair.end(), [&](int a, int b) {
      return solution->getPair(a).synergy > solution->getPair(b).synergy; 
    });

    for (int id : validEdgesToDrop) {
      ditchs[id] = 1;
      int rev = graph->edges[id].reverseEdgePtr;
      if (rev != -1) ditchs[rev] = 1;
    }  
  
    SFPNeighborhood destroy; 
    SFPNeighborhood repair;

    for (int pId : pairsToRepair) {  
      std::vector<int> currentPath = *solution->getPairEdges(pId);  
      destroy.addMoveApplying({solution, MoveType::DSCNCT_PAIR, pId, currentPath}); 
    }
 
    bool feasible = true; 
    for (int pId : pairsToRepair) {
      auto [src, tgt] = solution->getPairNodes(pId);  
       
      auto res = dijkstra->getShortPath(src, tgt, solution->getBitmask(), &ditchs); 

      if (res.second < 0) {
        feasible = false; 
        break; 
      } 
      repair.addMoveApplying({solution, MoveType::CNCT_PAIR, pId, std::move(res.first)});
    } 
 
    if (feasible && solution->getCurrentCost() < currentBestCost - 1e-4) {
      currentBestCost = solution->getCurrentCost();
      foundAnyImprovement = true;
    } 
    else {  
      repair.undo();  
      destroy.undo(); 
    }

    for (int id : validEdgesToDrop) {
      ditchs[id] = 0;
      int rev = graph->edges[id].reverseEdgePtr;
      if (rev != -1) ditchs[rev] = 0;
    }
  }

  return foundAnyImprovement;
}


double SALocalSearch::calcInitTemp(SFPSolution* solution) {
  if (!dijkstra)
    dijkstra = std::make_shared<BidirectionalDijkstraEngine>(
        solution->getProblem()->getGraphPtr());

  int nEdges = solution->getProblem()->getNEdges();
  std::vector<uint8_t> ditchs(nEdges, 0);

  std::vector<int> affectedPairs;
  affectedPairs.reserve(solution->getNPairs());
  SFPNeighborhood destroy;
  destroy.moves.reserve(solution->getNPairs());
  SFPNeighborhood repair;
  repair.moves.reserve(solution->getNPairs());

  double cost = solution->getCurrentCost();
  std::vector<double> delta_vec;
  delta_vec.reserve(maxIterTemp);

  for (int i = 0; i < maxIterTemp; i++) {
    int activeCount = solution->getNEdges();
    if (activeCount == 0) break;

    std::uniform_int_distribution<int> edgeDist(0, activeCount - 1);
    const auto& edge = (*solution->getEdges())[edgeDist(rng)];
    int edgeId = edge.id;
    int revId = edge.reverse_id;

    ditchs[edgeId] = 1;
    if (revId != -1) ditchs[revId] = 1;

    affectedPairs.clear();
    destroy.moves.clear();
    repair.moves.clear();

    for (int pair_id : *solution->getEdgePairs(edgeId)) {
      affectedPairs.push_back(pair_id);
      destroy.moves.push_back(
          {solution, MoveType::DSCNCT_PAIR, pair_id, *solution->getPairEdges(pair_id)});
    }

    destroy.apply();
    bool feasible = true;

    for (int pair : affectedPairs) {
      auto [source, target] = solution->getPairNodes(pair);
      auto result = dijkstra->getShortPath(source, target, solution->getBitmask(), &ditchs);

      if (result.second < 0) {
        feasible = false;
        break;
      }
      repair.addMoveApplying({solution, MoveType::CNCT_PAIR, pair, std::move(result.first)});
    }

    if (feasible) delta_vec.push_back(solution->getCurrentCost() - cost);

    repair.undo();
    destroy.undo();

    ditchs[edgeId] = 0;
    if (revId != -1) ditchs[revId] = 0;
  }

  if (delta_vec.empty()) return initTempGuess;

  std::uniform_real_distribution<double> probDist(0.0, 1.0);
  double crntTemp = initTempGuess;
  int acptCount;

  do {
    acptCount = 0;
    for (double delta : delta_vec)
      if (delta <= 0.0 || probDist(rng) < std::exp(-delta / crntTemp)) acptCount++;
    crntTemp *= heatFactor;
  } while (acptCount < minAcptRate * delta_vec.size() && crntTemp < 1e12);

  return crntTemp / heatFactor;
}

bool SALocalSearch::optimize(SFPSolution* solution) {
  if (!dijkstra)
    dijkstra = std::make_shared<BidirectionalDijkstraEngine>(
        solution->getProblem()->getGraphPtr());

  if (solution->getNEdges() == 0) return false;

  if (initTemp <= 0.0) initTemp = calcInitTemp(solution);

  int nEdges = solution->getProblem()->getNEdges();
  std::vector<uint8_t> ditchs(nEdges, 0);

  std::vector<int> affectedPairs;
  affectedPairs.reserve(solution->getNPairs());
  SFPNeighborhood destroy;
  destroy.moves.reserve(solution->getNPairs());
  SFPNeighborhood repair;
  repair.moves.reserve(solution->getNPairs());

  std::uniform_real_distribution<double> probDist(0.0, 1.0);

  SFPSolution bestSolution = *solution;
  double bestCost = bestSolution.getCurrentCost();
  double currentCost = bestCost;
  double crntTemp = initTemp;

  const double minTemp = std::max(1e-3, initTemp * 1e-3);

  while (crntTemp > minTemp) {
    int acceptedInTemp = 0;

    for (int i = 0; i < maxIterTemp; i++) {
      int activeCount = solution->getNEdges();
      if (activeCount == 0) break;

      std::uniform_int_distribution<int> edgeDist(0, activeCount - 1);
      const auto& edge = (*solution->getEdges())[edgeDist(rng)];
      int edgeId = edge.id;
      int revId = edge.reverse_id;

      ditchs[edgeId] = 1;
      if (revId != -1) ditchs[revId] = 1;

      affectedPairs.clear();
      destroy.moves.clear();
      repair.moves.clear();

      for (int pair_id : *solution->getEdgePairs(edgeId)) {
        affectedPairs.push_back(pair_id);
        destroy.moves.push_back(
            {solution, MoveType::DSCNCT_PAIR, pair_id, *solution->getPairEdges(pair_id)});
      }

      destroy.apply();
      bool feasible = true;

      for (int pair : affectedPairs) {
        auto [source, target] = solution->getPairNodes(pair);
        auto result = dijkstra->getShortPath(source, target, solution->getBitmask(), &ditchs);

        if (result.second < 0) {
          feasible = false;
          break;
        }
        repair.addMoveApplying({solution, MoveType::CNCT_PAIR, pair, std::move(result.first)});
      }

      bool accepted = false;
      if (feasible) {
        double newCost = solution->getCurrentCost();
        double delta = newCost - currentCost;

        if (delta <= 0.0) {
          accepted = true;
          currentCost = newCost;
          if (currentCost < bestCost - 1e-4) {
            bestCost = currentCost;
            bestSolution = *solution;
          }
        } 
        else if (probDist(rng) < std::exp(-delta / crntTemp)) {
          accepted = true;
          currentCost = newCost;
        }
      }

      if (accepted) acceptedInTemp++;
      else {
        repair.undo();
        destroy.undo();
      }

      ditchs[edgeId] = 0;
      if (revId != -1) ditchs[revId] = 0;
    }

    crntTemp *= coolRate;
  }

  *solution = bestSolution;
  return false;
}

struct ActiveNodeSlot {
  int nodeId = -1;
  double totalCost = 0.0;
  std::vector<int> activeEdges;
};

/**
 * @brief Populates active non-terminal nodes and their cumulative instability weights.
 * Reuses all buffers to avoid heap allocations inside the SA loop.
 * @return Number of active non-terminal nodes.
 */
int buildNodeRoulette(const SFPSolution* solution,
                      std::vector<int>& nodeToIdx,
                      std::vector<uint64_t>& pairToken,
                      uint64_t& curToken,
                      std::vector<ActiveNodeSlot>& nodePool,
                      std::vector<double>& prefixSum) {
  int rawNodeCount = 0;
  prefixSum.clear();

  const auto graph = solution->getProblem()->getGraphPtr();

  // 1. Group active edges for non-terminal nodes present in the solution
  for (const auto& sEdge : *solution->getEdges()) {
    int u = graph->edges[sEdge.id].source;
    int v = graph->edges[sEdge.id].target;
    double w = sEdge.weight;

    for (int nodeId : {u, v}) {

      int idx = nodeToIdx[nodeId];
      if (idx == -1) {
        idx = rawNodeCount++;
        nodeToIdx[nodeId] = idx;
        if (idx >= static_cast<int>(nodePool.size())) {
          nodePool.emplace_back();
          nodePool.back().activeEdges.reserve(8);
        }
        nodePool[idx].nodeId = nodeId;
        nodePool[idx].totalCost = 0.0;
        nodePool[idx].activeEdges.clear();
      }
      nodePool[idx].activeEdges.push_back(sEdge.id);
      nodePool[idx].totalCost += w;
    }
  }

  if (rawNodeCount == 0) return 0;

  // Reset nodeToIdx for ALL touched nodes before filtering
  bool hasBranchingHubs = false;
  for (int i = 0; i < rawNodeCount; ++i) {
    nodeToIdx[nodePool[i].nodeId] = -1;
    if (nodePool[i].activeEdges.size() >= 3) hasBranchingHubs = true;
  }

  // 2. Keep true branching hubs (deg >= 3) when available; fallback to deg >= 2
  const size_t minDegree = hasBranchingHubs ? 3 : 2;
  int activeNodeCount = 0;
  double runningSum = 0.0;

  for (int i = 0; i < rawNodeCount; ++i) {
    if (nodePool[i].activeEdges.size() < minDegree) continue;

    if (activeNodeCount != i) {
      std::swap(nodePool[activeNodeCount], nodePool[i]);
    }
    const auto& node = nodePool[activeNodeCount];
    curToken++;

    double sumSynergy = 0.0;
    int uniquePairs = 0;

    for (int edgeId : node.activeEdges) {
      for (int pId : *solution->getEdgePairs(edgeId)) {
        if (pairToken[pId] != curToken) {
          pairToken[pId] = curToken;
          sumSynergy += (1.0 + solution->getPair(pId).synergy);
          uniquePairs++;
        }
      }
    }

    double avgSynergy = (uniquePairs > 0) ? (sumSynergy / uniquePairs) : 1.0;
    // log1p prevents extreme edge weights (e.g., 10^6 pins) from monopolizing the roulette
    double instability = std::max(std::log1p(node.totalCost) / avgSynergy, 1e-9);

    runningSum += instability;
    prefixSum.push_back(runningSum);
    activeNodeCount++;
  }

  return activeNodeCount;
}

/**
 * @brief Samples an active node index proportionally to its instability in O(log k).
 */
inline int sampleNodeIndex(const std::vector<double>& prefixSum, double u01) {
  double target = u01 * prefixSum.back();
  auto it = std::lower_bound(prefixSum.begin(), prefixSum.end(), target);
  int idx = static_cast<int>(it - prefixSum.begin());
  int maxIdx = static_cast<int>(prefixSum.size()) - 1;
  return (idx > maxIdx) ? maxIdx : idx;
}

double GuideSALocalSearch::calcInitTemp(SFPSolution* solution) {
  if (!dijkstra)
    dijkstra = std::make_shared<BidirectionalDijkstraEngine>(
        solution->getProblem()->getGraphPtr());

  const auto* problem = solution->getProblem();
  const auto graph = problem->getGraphPtr();
  int nNodes = problem->getNNodes();
  int nEdges = problem->getNEdges();
  int nPairs = solution->getNPairs();

  std::vector<uint8_t> ditchs(nEdges, 0);
  std::vector<int> nodeToIdx(nNodes, -1);
  std::vector<uint64_t> pairToken(nPairs, 0);
  uint64_t curToken = 0;

  std::vector<ActiveNodeSlot> nodePool;
  std::vector<double> prefixSum;
  int activeNodeCount = buildNodeRoulette(
      solution, nodeToIdx, pairToken, curToken, nodePool, prefixSum);

  if (activeNodeCount == 0) return initTempGuess;

  std::vector<int> pairsToRepair;
  pairsToRepair.reserve(nPairs);
  SFPNeighborhood destroy;
  destroy.moves.reserve(nPairs);
  SFPNeighborhood repair;
  repair.moves.reserve(nPairs);

  std::uniform_real_distribution<double> probDist(0.0, 1.0);

  double baseCost = solution->getCurrentCost();
  std::vector<double> deltaVec;
  deltaVec.reserve(maxIterTemp);

  // Sample neighborhood once (base solution remains unchanged)
  for (int i = 0; i < maxIterTemp; ++i) {
    const auto& node = nodePool[sampleNodeIndex(prefixSum, probDist(rng))];

    pairsToRepair.clear();
    destroy.moves.clear();
    repair.moves.clear();
    curToken++;

    for (int edgeId : node.activeEdges) {
      ditchs[edgeId] = 1;
      int rev = graph->edges[edgeId].reverseEdgePtr;
      if (rev != -1) ditchs[rev] = 1;

      for (int pId : *solution->getEdgePairs(edgeId))
        if (pairToken[pId] != curToken) {
          pairToken[pId] = curToken;
          pairsToRepair.push_back(pId);
        }
    }

    if (pairsToRepair.size() > 1)
      std::sort(pairsToRepair.begin(), pairsToRepair.end(), [&](int a, int b) {
        return solution->getPair(a).synergy > solution->getPair(b).synergy;
      });

    for (int pId : pairsToRepair)
      destroy.moves.push_back(
          {solution, MoveType::DSCNCT_PAIR, pId, *solution->getPairEdges(pId)});
    
    destroy.apply();

    bool feasible = true;
    for (int pId : pairsToRepair) {
      auto [src, tgt] = solution->getPairNodes(pId);
      auto res = dijkstra->getShortPath(src, tgt, solution->getBitmask(), &ditchs);
      if (res.second < 0) {
        feasible = false;
        break;
      }
      repair.addMoveApplying({solution, MoveType::CNCT_PAIR, pId, std::move(res.first)});
    }

    if (feasible) deltaVec.push_back(solution->getCurrentCost() - baseCost);

    repair.undo();
    destroy.undo();

    for (int edgeId : node.activeEdges) {
      ditchs[edgeId] = 0;
      int rev = graph->edges[edgeId].reverseEdgePtr;
      if (rev != -1) ditchs[rev] = 0;
    }
  }

  if (deltaVec.empty()) return initTempGuess;

  // Heat temperature purely in memory
  double crntTemp = initTempGuess;
  int acptCount;

  do {
    acptCount = 0;
    for (double delta : deltaVec)
      if (delta <= 0.0 || probDist(rng) < std::exp(-delta / crntTemp)) acptCount++;
    crntTemp *= heatFactor;
  } while (acptCount < minAcptRate * deltaVec.size() && crntTemp < 1e12);

  return crntTemp / heatFactor;
}

bool GuideSALocalSearch::optimize(SFPSolution* solution) {
  if (!dijkstra)
    dijkstra = std::make_shared<BidirectionalDijkstraEngine>(
        solution->getProblem()->getGraphPtr());

  if (solution->getNEdges() == 0) return false;

  if (initTemp <= 0.0) initTemp = calcInitTemp(solution);

  const auto* problem = solution->getProblem();
  const auto graph = problem->getGraphPtr();
  int nNodes = problem->getNNodes();
  int nEdges = problem->getNEdges();
  int nPairs = solution->getNPairs();

  std::vector<uint8_t> ditchs(nEdges, 0);
  std::vector<int> nodeToIdx(nNodes, -1);
  std::vector<uint64_t> pairToken(nPairs, 0);
  uint64_t curToken = 0;

  std::vector<ActiveNodeSlot> nodePool;
  std::vector<double> prefixSum;
  int activeNodeCount = 0;
  bool needsRebuild = true;

  std::vector<int> edgesToDrop;
  edgesToDrop.reserve(32);
  std::vector<int> pairsToRepair;
  pairsToRepair.reserve(nPairs);
  SFPNeighborhood destroy;
  destroy.moves.reserve(nPairs);
  SFPNeighborhood repair;
  repair.moves.reserve(nPairs);

  std::uniform_real_distribution<double> probDist(0.0, 1.0);

  SFPSolution bestSolution = *solution;
  double bestCost = bestSolution.getCurrentCost();
  double currentCost = bestCost;
  double crntTemp = initTemp;

  const double minTemp = std::max(1e-3, initTemp * 1e-3);
  const double coldThreshold = initTemp * 0.25;

  while (crntTemp > minTemp) {
    for (int i = 0; i < maxIterTemp; ++i) {
      if (needsRebuild) {
        activeNodeCount = buildNodeRoulette(
            solution, nodeToIdx, pairToken, curToken, nodePool, prefixSum);
        needsRebuild = false;
        if (activeNodeCount == 0) break;
      }

      const auto& node = nodePool[sampleNodeIndex(prefixSum, probDist(rng))];

      // Hot phase: break full hub (diversification)
      // Cold phase: drop 1 edge incident to the unstable hub (fine-tuning)
      edgesToDrop.clear();
      if (crntTemp > coldThreshold || node.activeEdges.size() <= 1) {
        edgesToDrop.assign(node.activeEdges.begin(), node.activeEdges.end());
      } else {
        std::uniform_int_distribution<int> edgeDist(
            0, static_cast<int>(node.activeEdges.size()) - 1);
        edgesToDrop.push_back(node.activeEdges[edgeDist(rng)]);
      }

      pairsToRepair.clear();
      destroy.moves.clear();
      repair.moves.clear();
      curToken++;

      for (int edgeId : edgesToDrop) {
        ditchs[edgeId] = 1;
        int rev = graph->edges[edgeId].reverseEdgePtr;
        if (rev != -1) ditchs[rev] = 1;

        for (int pId : *solution->getEdgePairs(edgeId)) {
          if (pairToken[pId] != curToken) {
            pairToken[pId] = curToken;
            pairsToRepair.push_back(pId);
          }
        }
      }

      if (pairsToRepair.size() > 1) {
        std::sort(pairsToRepair.begin(), pairsToRepair.end(), [&](int a, int b) {
          return solution->getPair(a).synergy > solution->getPair(b).synergy;
        });
      }

      for (int pId : pairsToRepair) {
        destroy.moves.push_back(
            {solution, MoveType::DSCNCT_PAIR, pId, *solution->getPairEdges(pId)});
      }

      destroy.apply();

      bool feasible = true;
      for (int pId : pairsToRepair) {
        auto [src, tgt] = solution->getPairNodes(pId);
        auto res = dijkstra->getShortPath(src, tgt, solution->getBitmask(), &ditchs);
        if (res.second < 0) {
          feasible = false;
          break;
        }
        repair.addMoveApplying({solution, MoveType::CNCT_PAIR, pId, std::move(res.first)});
      }

      bool accepted = false;
      if (feasible) {
        double newCost = solution->getCurrentCost();
        double delta = newCost - currentCost;

        if (delta <= 0.0) {
          accepted = true;
          currentCost = newCost;
          if (currentCost < bestCost - 1e-4) {
            bestCost = currentCost;
            bestSolution = *solution;
          }
        } else if (probDist(rng) < std::exp(-delta / crntTemp)) {
          accepted = true;
          currentCost = newCost;
        }
      }

      if (accepted) {
        needsRebuild = true;
      } else {
        repair.undo();
        destroy.undo();
      }

      for (int edgeId : edgesToDrop) {
        ditchs[edgeId] = 0;
        int rev = graph->edges[edgeId].reverseEdgePtr;
        if (rev != -1) ditchs[rev] = 0;
      }
    }

    if (activeNodeCount == 0) break;
    crntTemp *= coolRate;
  }

  *solution = bestSolution;
  return false;
}
