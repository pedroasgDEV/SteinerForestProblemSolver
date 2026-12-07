/**
 * @file DSU.hpp
 * @brief Disjoint Set Union (Union-Find) data structure with path compression
 *        and union by rank.
 * @details Designed for fast incremental connectivity queries and component
 *          tracking during constructive heuristics and local search for the
 *          Steiner Forest Problem, supporting zero-allocation resets.
 */

#ifndef DSU_HPP
#define DSU_HPP

#include <numeric>
#include <vector>

// ============================================================================
// Disjoint Set Union Structure
// ============================================================================

/**
 * @struct DSU
 * @brief Reusable Disjoint Set Union (Union-Find) data structure.
 * @details Combines path compression in @ref find with union by rank in
 *          @ref unite to maintain dynamic connected components over 0-indexed
 *          vertices @c [0, nNodes).
 * @note Amortized time complexity per operation is O(alpha(N)), where alpha is
 *       the inverse Ackermann function.
 */
struct DSU {
  std::vector<int> parent;  ///< Parent pointer array (parent[i] == i for set roots).
  std::vector<int> rank;    ///< Upper bound on subtree height used for union by rank.
  int components;           ///< Current number of disjoint connected components.

  // --------------------------------------------------------------------------
  // Construction & Reset
  // --------------------------------------------------------------------------

  /**
   * @brief Allocates storage and initializes @p nNodes singleton sets.
   * @param nNodes Total number of elements (vertices) managed by the DSU.
   */
  explicit DSU(int nNodes) {
    parent.resize(nNodes);
    rank.resize(nNodes);
    reset();
  }

  /**
   * @brief Resets all elements to singleton sets without reallocating memory.
   * @details Restores @c parent[i] = i, @c rank[i] = 0, and resets
   *          @ref components to the total number of elements.
   */
  void reset() {
    std::iota(parent.begin(), parent.end(), 0);
    std::fill(rank.begin(), rank.end(), 0);
    components = parent.size();
  }

  // --------------------------------------------------------------------------
  // Disjoint-Set Operations
  // --------------------------------------------------------------------------

  /**
   * @brief Finds the representative (root) of the set containing @p i.
   * @details Applies recursive path compression so traversed nodes point
   *          directly to the root.
   * @param i 0-indexed element ID.
   * @return int Representative root ID of @p i's set.
   */
  int find(int i) {
    if (parent[i] == i) return i;
    // Path compression assignment
    return parent[i] = find(parent[i]);
  }

  /**
   * @brief Merges the sets containing @p source and @p target using union by rank.
   * @param source 0-indexed ID of the first element.
   * @param target 0-indexed ID of the second element.
   * @return bool True if the two elements belonged to distinct sets and were
   *         merged; false if they were already in the same set.
   */
  bool unite(int source, int target) {
    int root_source = find(source);
    int root_target = find(target);

    if (root_source != root_target) {
      // Union by rank logic
      if (rank[root_source] < rank[root_target]) {
        parent[root_source] = root_target;
      } else {
        parent[root_target] = root_source;
        if (rank[root_source] == rank[root_target]) {
          rank[root_source]++;
        }
      }
      components--;
      return true;
    }
    return false;
  }

  /// @brief Returns true if @p source and @p target belong to the same set.
  bool isConnected(int source, int target) {
    return find(source) == find(target);
  }
};

#endif  // DSU_HPP
