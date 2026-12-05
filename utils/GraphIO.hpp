/**
 * @file GraphIO.hpp
 * @brief High-speed, human- and GNN-readable serialization (.gpm) for Graph and GraphMetrics.
 * @details Stores the static CSR graph and all precomputed topological metrics
 *          (global, degree distributions, components, nodes, and edges) in a
 *          sectioned key-value + TSV format. Reloading reconstructs both Graph
 *          and GraphMetrics directly without re-running CSR sorting or metric algorithms.
 */

#ifndef GRAPHIO_HPP
#define GRAPHIO_HPP

#include "Graph.hpp"
#include "GraphMetrics.hpp"

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

/**
 * @class GraphIO
 * @brief Fast serializer and deserializer for Graph and GraphMetrics (.gpm format).
 */
class GraphIO {
 private:
  static constexpr size_t WRITE_BUF_CAPACITY = 1 << 18;  // 256 KB
  static constexpr size_t READ_BUF_CAPACITY  = 1 << 20;  // 1 MB

  // --------------------------------------------------------------------------
  // Fast Buffered Writer Helpers
  // --------------------------------------------------------------------------

  class BufferedWriter {
   private:
    std::ofstream out;
    std::string buf;

   public:
    explicit BufferedWriter(const std::string& filepath)
        : out(filepath, std::ios::out | std::ios::binary | std::ios::trunc) {
      if (!out) throw std::runtime_error("Failed to open file for writing: " + filepath);
      buf.reserve(WRITE_BUF_CAPACITY + 4096);
    }

    inline void flushIfNeeded() {
      if (buf.size() >= WRITE_BUF_CAPACITY) flush();
    }

    inline void flush() {
      if (!buf.empty()) {
        out.write(buf.data(), static_cast<std::streamsize>(buf.size()));
        if (!out) throw std::runtime_error("I/O error while writing .gpm file.");
        buf.clear();
      }
    }

    inline void writeStr(const char* s) { buf.append(s); }
    inline void writeStr(const std::string& s) { buf.append(s); }
    inline void writeChar(char c) { buf.push_back(c); }

    inline void writeInt(int v) {
      char tmp[32];
      auto res = std::to_chars(tmp, tmp + sizeof(tmp), v);
      buf.append(tmp, static_cast<size_t>(res.ptr - tmp));
    }

    inline void writeUint(uint32_t v) {
      char tmp[32];
      auto res = std::to_chars(tmp, tmp + sizeof(tmp), v);
      buf.append(tmp, static_cast<size_t>(res.ptr - tmp));
    }

    inline void writeBool(bool v) { buf.push_back(v ? '1' : '0'); }

    inline void writeFloat(float v) {
      char tmp[64];
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
      auto res = std::to_chars(tmp, tmp + sizeof(tmp), v);
      buf.append(tmp, static_cast<size_t>(res.ptr - tmp));
#else
      int n = std::snprintf(tmp, sizeof(tmp), "%.9g", static_cast<double>(v));
      buf.append(tmp, static_cast<size_t>(n));
#endif
    }

    inline void writeDouble(double v) {
      char tmp[64];
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
      auto res = std::to_chars(tmp, tmp + sizeof(tmp), v);
      buf.append(tmp, static_cast<size_t>(res.ptr - tmp));
#else
      int n = std::snprintf(tmp, sizeof(tmp), "%.17g", v);
      buf.append(tmp, static_cast<size_t>(n));
#endif
    }

    inline void writeKV(const char* key, const std::string& val) {
      buf.append(key);
      buf.push_back('\t');
      buf.append(val);
      buf.push_back('\n');
    }

    inline void writeKVInt(const char* key, int val) {
      buf.append(key);
      buf.push_back('\t');
      writeInt(val);
      buf.push_back('\n');
    }

    inline void writeKVBool(const char* key, bool val) {
      buf.append(key);
      buf.push_back('\t');
      writeBool(val);
      buf.push_back('\n');
    }

    inline void writeKVFloat(const char* key, float val) {
      buf.append(key);
      buf.push_back('\t');
      writeFloat(val);
      buf.push_back('\n');
    }

    inline void writeKVDouble(const char* key, double val) {
      buf.append(key);
      buf.push_back('\t');
      writeDouble(val);
      buf.push_back('\n');
    }
  };

  // --------------------------------------------------------------------------
  // Fast Line & Token Parsing Helpers
  // --------------------------------------------------------------------------

  static inline void stripCR(std::string& line) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
  }

  static inline bool nextToken(const char*& p, const char* end,
                               const char*& tokStart, const char*& tokEnd) {
    while (p < end && (*p == '\t' || *p == ' ')) p++;
    if (p >= end) return false;
    tokStart = p;
    while (p < end && *p != '\t' && *p != ' ') p++;
    tokEnd = p;
    return true;
  }

  static inline int parseInt(const char*& p, const char* end, const std::string& line) {
    const char *ts, *te;
    if (!nextToken(p, end, ts, te))
      throw std::runtime_error("Missing integer field in line: " + line);
    int val = 0;
    auto res = std::from_chars(ts, te, val);
    if (res.ec != std::errc() || res.ptr != te)
      throw std::runtime_error("Invalid integer field in line: " + line);
    return val;
  }

  static inline uint8_t parseUint8(const char*& p, const char* end, const std::string& line) {
    int val = parseInt(p, end, line);
    if (val < 0 || val > 255)
      throw std::runtime_error("Invalid uint8 flag in line: " + line);
    return static_cast<uint8_t>(val);
  }

  static inline bool parseBool(const char*& p, const char* end, const std::string& line) {
    return parseInt(p, end, line) != 0;
  }

  static inline float parseFloat(const char*& p, const char* end, const std::string& line) {
    const char *ts, *te;
    if (!nextToken(p, end, ts, te))
      throw std::runtime_error("Missing float field in line: " + line);
    float val = 0.0f;
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
    auto res = std::from_chars(ts, te, val);
    if (res.ec != std::errc() || res.ptr != te)
      throw std::runtime_error("Invalid float field in line: " + line);
#else
    char tmp[64];
    size_t len = static_cast<size_t>(te - ts);
    if (len >= sizeof(tmp)) throw std::runtime_error("Float token too long: " + line);
    std::memcpy(tmp, ts, len);
    tmp[len] = '\0';
    char* endPtr = nullptr;
    val = std::strtof(tmp, &endPtr);
    if (endPtr != tmp + len) throw std::runtime_error("Invalid float field in line: " + line);
#endif
    return val;
  }

  static inline double parseDouble(const char*& p, const char* end, const std::string& line) {
    const char *ts, *te;
    if (!nextToken(p, end, ts, te))
      throw std::runtime_error("Missing double field in line: " + line);
    double val = 0.0;
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
    auto res = std::from_chars(ts, te, val);
    if (res.ec != std::errc() || res.ptr != te)
      throw std::runtime_error("Invalid double field in line: " + line);
#else
    char tmp[64];
    size_t len = static_cast<size_t>(te - ts);
    if (len >= sizeof(tmp)) throw std::runtime_error("Double token too long: " + line);
    std::memcpy(tmp, ts, len);
    tmp[len] = '\0';
    char* endPtr = nullptr;
    val = std::strtod(tmp, &endPtr);
    if (endPtr != tmp + len) throw std::runtime_error("Invalid double field in line: " + line);
#endif
    return val;
  }

  static inline std::string sanitizeSingleLine(const std::string& s) {
    std::string out = s;
    for (char& c : out)
      if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    return out;
  }

 public:
  /**
   * @brief Saves a Graph and its precomputed GraphMetrics to a `.gpm` file.
   * @param filepath Output file path (recommended extension: `.gpm`).
   * @param graph    Immutable CSR graph to persist.
   * @param metrics  Precomputed topological metrics associated with @p graph.
   * @throws std::invalid_argument If @p metrics is bound to a different graph.
   * @throws std::runtime_error    If the file cannot be opened or written.
   */
  static void save(const std::string& filepath, const Graph& graph,
                   const GraphMetrics& metrics) {
    if (metrics.graph != nullptr && metrics.graph.get() != &graph)
      throw std::invalid_argument("GraphMetrics instance is bound to a different Graph.");

    BufferedWriter w(filepath);

    const MetricTier tier = metrics.computedTier;
    const auto& gm = metrics.globalMetrics;
    const auto& nm = metrics.nodeMetrics;
    const auto& cms = metrics.componentMetrics;
    const auto& edges = graph.edges;

    // Header comments (self-documenting for humans and external GNN scripts)
    w.writeStr("# GPM v1 | Graph & Precomputed Topological Metrics\n");
    w.writeStr("# NodeFlags: 1=HUB, 2=LEAF, 4=ARTICULATION | EdgeFlags: 1=BRIDGE\n");
    w.writeStr("# Directed edge iff reverseEdgePtr == -1\n\n");

    // 1. [GRAPH]
    w.writeStr("[GRAPH]\n");
    w.writeKV("name", sanitizeSingleLine(graph.name));
    w.writeKVInt("nNodes", graph.nNodes);
    w.writeKVInt("nEdges", graph.nEdges);
    w.writeKVInt("nLogicalEdges", graph.nLogicalEdges);
    w.writeKVDouble("totalWeight", graph.totalWeight);
    w.writeKVFloat("minEdgeWeight", graph.minEdgeWeight);
    w.writeKVFloat("maxEdgeWeight", graph.maxEdgeWeight);
    w.writeKVBool("directed", graph.directed);
    w.writeKVBool("mixed", graph.mixed);
    w.writeKVBool("weighted", graph.weighted);
    w.writeKVBool("negativeWeights", graph.negativeWeights);
    w.writeKVBool("selfLoops", graph.selfLoops);
    w.writeKVBool("parallelEdges", graph.parallelEdges);
    w.writeChar('\n');

    // 2. [GLOBAL]
    w.writeStr("[GLOBAL]\n");
    w.writeKVInt("computedTier", static_cast<int>(tier));
    if (tier >= MetricTier::Fast) {
      w.writeKVInt("nComponents", gm.nComponents);
      w.writeKVInt("giantComponentId", gm.giantComponentId);
      w.writeKVDouble("giantComponentFraction", gm.giantComponentFraction);
      w.writeKVBool("isBipartite", gm.isBipartite);
      w.writeKVDouble("avgDegree", gm.avgDegree);
      w.writeKVInt("maxDegree", gm.maxDegree);
      w.writeKVDouble("degreeStdDev", gm.degreeStdDev);
      w.writeKVDouble("secondMoment", gm.secondMoment);
      w.writeKVDouble("heterogeneityRatio", gm.heterogeneityRatio);
      w.writeKVInt("totalBridges", gm.totalBridges);
      w.writeKVInt("totalArticulationPoints", gm.totalArticulationPoints);
    }
    if (tier >= MetricTier::Intermediate) {
      w.writeKVDouble("avgClustering", gm.avgClustering);
      w.writeKVDouble("globalClustering", gm.globalClustering);
      w.writeKVDouble("assortativity", gm.assortativity);
      w.writeKVInt("nCommunities", gm.nCommunities);
      w.writeKVDouble("modularity", gm.modularity);
    }
    if (tier >= MetricTier::Full) {
      w.writeKVInt("diameter", gm.diameter);
      w.writeKVDouble("avgPathLength", gm.avgPathLength);
    }
    w.writeChar('\n');

    // 3. [DEGREE_DIST]
    if (tier >= MetricTier::Fast && !gm.degreeDistribution.empty()) {
      w.writeStr("[DEGREE_DIST]\n");
      if (tier >= MetricTier::Intermediate) w.writeStr("k\tp_k\tC_k\n");
      else w.writeStr("k\tp_k\n");

      const int maxK = static_cast<int>(gm.degreeDistribution.size()) - 1;
      for (int k = 0; k <= maxK; k++) {
        w.writeInt(k);
        w.writeChar('\t');
        w.writeDouble(gm.degreeDistribution[k]);
        if (tier >= MetricTier::Intermediate) {
          w.writeChar('\t');
          w.writeDouble(gm.clusteringByDegree[k]);
        }
        w.writeChar('\n');
        w.flushIfNeeded();
      }
      w.writeChar('\n');
    }

    // 4. [COMPONENTS]
    if (tier >= MetricTier::Fast && !cms.empty()) {
      w.writeStr("[COMPONENTS]\n");
      w.writeStr("id\tnNodes\tnEdges\ttotalWeight\tisGiant\tdensity\tavgDegree\tmaxDegree\t"
                 "degreeStdDev\tsecondMoment\theterogeneityRatio\tnBridges\tnArticulationPoints");
      if (tier >= MetricTier::Intermediate)
        w.writeStr("\tavgClustering\tglobalClustering\tassortativity");
      if (tier >= MetricTier::Full)
        w.writeStr("\tdiameter\tavgPathLength");
      w.writeChar('\n');

      for (size_t c = 0; c < cms.size(); c++) {
        const auto& cm = cms[c];
        w.writeInt(cm.id);                    w.writeChar('\t');
        w.writeInt(cm.nNodes);                w.writeChar('\t');
        w.writeInt(cm.nEdges);                w.writeChar('\t');
        w.writeDouble(cm.totalWeight);        w.writeChar('\t');
        w.writeBool(cm.isGiant);              w.writeChar('\t');
        w.writeDouble(cm.density);            w.writeChar('\t');
        w.writeDouble(cm.avgDegree);          w.writeChar('\t');
        w.writeInt(cm.maxDegree);             w.writeChar('\t');
        w.writeDouble(cm.degreeStdDev);       w.writeChar('\t');
        w.writeDouble(cm.secondMoment);       w.writeChar('\t');
        w.writeDouble(cm.heterogeneityRatio); w.writeChar('\t');
        w.writeInt(cm.nBridges);              w.writeChar('\t');
        w.writeInt(cm.nArticulationPoints);

        if (tier >= MetricTier::Intermediate) {
          w.writeChar('\t'); w.writeDouble(cm.avgClustering);
          w.writeChar('\t'); w.writeDouble(cm.globalClustering);
          w.writeChar('\t'); w.writeDouble(cm.assortativity);
        }
        if (tier >= MetricTier::Full) {
          w.writeChar('\t'); w.writeInt(cm.diameter);
          w.writeChar('\t'); w.writeDouble(cm.avgPathLength);
        }
        w.writeChar('\n');
        w.flushIfNeeded();
      }
      w.writeChar('\n');
    }

    // 5. [NODES]
    if (tier >= MetricTier::Fast && graph.nNodes > 0) {
      w.writeStr("[NODES]\n");
      w.writeStr("id\tdegree\tinDegree\toutDegree\tstrength\tavgEdgeWeight\t"
                 "minEdgeWeight\tmaxEdgeWeight\tcomponentId\tflags");
      if (tier >= MetricTier::Intermediate)
        w.writeStr("\tclusteringCoeff\tavgNeighborDegree\tcommunityId");
      if (tier >= MetricTier::Full)
        w.writeStr("\tbetweenness\tavgDistance\teccentricity");
      w.writeChar('\n');

      for (int u = 0; u < graph.nNodes; u++) {
        w.writeInt(u);                      w.writeChar('\t');
        w.writeInt(nm.degree[u]);           w.writeChar('\t');
        w.writeInt(nm.inDegree[u]);         w.writeChar('\t');
        w.writeInt(nm.outDegree[u]);        w.writeChar('\t');
        w.writeDouble(nm.strength[u]);      w.writeChar('\t');
        w.writeFloat(nm.avgEdgeWeight[u]);  w.writeChar('\t');
        w.writeFloat(nm.minEdgeWeight[u]);  w.writeChar('\t');
        w.writeFloat(nm.maxEdgeWeight[u]);  w.writeChar('\t');
        w.writeInt(nm.componentId[u]);      w.writeChar('\t');
        w.writeUint(nm.flags[u]);

        if (tier >= MetricTier::Intermediate) {
          w.writeChar('\t'); w.writeDouble(nm.clusteringCoeff[u]);
          w.writeChar('\t'); w.writeDouble(nm.avgNeighborDegree[u]);
          w.writeChar('\t'); w.writeInt(nm.communityId[u]);
        }
        if (tier >= MetricTier::Full) {
          w.writeChar('\t'); w.writeDouble(nm.betweenness[u]);
          w.writeChar('\t'); w.writeDouble(nm.avgDistance[u]);
          w.writeChar('\t'); w.writeInt(nm.eccentricity[u]);
        }
        w.writeChar('\n');
        w.flushIfNeeded();
      }
      w.writeChar('\n');
    }

    // 6. [EDGES] (CSR order: sorted by source, preserves reverseEdgePtr and flags)
    w.writeStr("[EDGES]\n");
    const bool hasEdgeFlags = (tier >= MetricTier::Fast &&
                               static_cast<int>(metrics.edgeFlags.size()) == graph.nEdges);
    if (hasEdgeFlags) w.writeStr("source\ttarget\treverseEdgePtr\tweight\tflags\n");
    else w.writeStr("source\ttarget\treverseEdgePtr\tweight\n");

    for (int i = 0; i < graph.nEdges; i++) {
      const auto& e = edges[i];
      w.writeInt(e.source);          w.writeChar('\t');
      w.writeInt(e.target);          w.writeChar('\t');
      w.writeInt(e.reverseEdgePtr);  w.writeChar('\t');
      w.writeFloat(e.weight);
      if (hasEdgeFlags) {
        w.writeChar('\t');
        w.writeUint(metrics.edgeFlags[i]);
      }
      w.writeChar('\n');
      w.flushIfNeeded();
    }

    w.flush();
  }

  /**
   * @brief Convenience overload saving the Graph bound inside @p metrics.
   * @param filepath Output `.gpm` file path.
   * @param metrics  Bound GraphMetrics instance.
   * @throws std::invalid_argument If @p metrics is unbound.
   */
  static void save(const std::string& filepath, const GraphMetrics& metrics) {
    if (!metrics.graph)
      throw std::invalid_argument("Cannot save unbound GraphMetrics without a Graph.");
    save(filepath, *metrics.graph, metrics);
  }

  /**
   * @brief Loads a `.gpm` file directly into a self-contained @ref GraphMetrics
   *        owning a shared @ref Graph without recomputing CSR or topological metrics.
   * @param filepath Input `.gpm` file path.
   * @return GraphMetrics Prepopulated metrics bound to the loaded Graph.
   * @throws std::runtime_error If the file is missing, truncated, or malformed.
   */
  static GraphMetrics load(const std::string& filepath) {
    std::ifstream in(filepath, std::ios::in | std::ios::binary);
    if (!in) throw std::runtime_error("Failed to open file for reading: " + filepath);

    std::vector<char> ioBuf(READ_BUF_CAPACITY);
    in.rdbuf()->pubsetbuf(ioBuf.data(), static_cast<std::streamsize>(ioBuf.size()));

    enum class Section : uint8_t {
      None,
      GraphSec,
      GlobalSec,
      DegreeDistSec,
      ComponentsSec,
      NodesSec,
      EdgesSec
    };

    auto gPtr = std::make_shared<Graph>();
    Graph& g = *gPtr;
    GraphMetrics m;

    Section sec = Section::None;
    bool expectHeader = false;
    bool hasGraphSection = false;
    bool hasGlobalSection = false;
    bool hasEdgesHeader = false;
    bool edgeSectionHasFlags = false;
    int prevSource = 0;

    std::string line;
    line.reserve(512);

    while (std::getline(in, line)) {
      stripCR(line);
      if (line.empty() || line[0] == '#') continue;

      if (line[0] == '[') {
        if (line == "[GRAPH]") {
          sec = Section::GraphSec;
          hasGraphSection = true;
          expectHeader = false;
        }
        else if (line == "[GLOBAL]") {
          sec = Section::GlobalSec;
          hasGlobalSection = true;
          expectHeader = false;
        }
        else if (line == "[DEGREE_DIST]") {
          sec = Section::DegreeDistSec;
          expectHeader = true;
          if (m.computedTier >= MetricTier::Fast && g.nNodes > 0) {
            if (m.globalMetrics.maxDegree < 0)
              throw std::runtime_error("Invalid negative maxDegree in .gpm file.");
            int sz = m.globalMetrics.maxDegree + 1;
            m.globalMetrics.degreeDistribution.assign(sz, 0.0);
            if (m.computedTier >= MetricTier::Intermediate)
              m.globalMetrics.clusteringByDegree.assign(sz, 0.0);
          }
        }
        else if (line == "[COMPONENTS]") {
          sec = Section::ComponentsSec;
          expectHeader = true;
          if (m.globalMetrics.nComponents < 0)
            throw std::runtime_error("Invalid negative nComponents in .gpm file.");
          if (m.globalMetrics.nComponents > 0)
            m.componentMetrics.resize(m.globalMetrics.nComponents);
        }
        else if (line == "[NODES]") {
          sec = Section::NodesSec;
          expectHeader = true;
          if (g.nNodes < 0)
            throw std::runtime_error("Invalid negative nNodes in .gpm file.");
          if (m.computedTier >= MetricTier::Fast) m.nodeMetrics.resizeFast(g.nNodes);
          if (m.computedTier >= MetricTier::Intermediate)
            m.nodeMetrics.resizeIntermediate(g.nNodes);
          if (m.computedTier >= MetricTier::Full) m.nodeMetrics.resizeHeavy(g.nNodes);
        }
        else if (line == "[EDGES]") {
          sec = Section::EdgesSec;
          expectHeader = true;
          hasEdgesHeader = true;
          if (g.nNodes < 0 || g.nEdges < 0)
            throw std::runtime_error("Invalid negative graph dimensions in .gpm file.");
          g.edges.clear();
          g.edges.reserve(static_cast<size_t>(g.nEdges));
          g.ptrs.assign(static_cast<size_t>(g.nNodes + 1), 0);
          prevSource = 0;
          if (m.computedTier >= MetricTier::Fast) {
            m.edgeFlags.clear();
            m.edgeFlags.reserve(static_cast<size_t>(g.nEdges));
          }
        }
        else throw std::runtime_error("Unknown section header in .gpm file: " + line);
        continue;
      }

      if (expectHeader) {
        if (sec == Section::EdgesSec)
          edgeSectionHasFlags = (line.find("flags") != std::string::npos);
        expectHeader = false;
        continue;
      }

      const char* p = line.data();
      const char* end = p + line.size();

      if (sec == Section::GraphSec) {
        const char *ks, *ke;
        if (!nextToken(p, end, ks, ke)) continue;
        std::string key(ks, static_cast<size_t>(ke - ks));

        if (key == "name") {
          while (p < end && (*p == '\t' || *p == ' ')) p++;
          g.name.assign(p, static_cast<size_t>(end - p));
        }
        else if (key == "nNodes") g.nNodes = parseInt(p, end, line);
        else if (key == "nEdges") g.nEdges = parseInt(p, end, line);
        else if (key == "nLogicalEdges") g.nLogicalEdges = parseInt(p, end, line);
        else if (key == "totalWeight") g.totalWeight = parseDouble(p, end, line);
        else if (key == "minEdgeWeight") g.minEdgeWeight = parseFloat(p, end, line);
        else if (key == "maxEdgeWeight") g.maxEdgeWeight = parseFloat(p, end, line);
        else if (key == "directed") g.directed = parseBool(p, end, line);
        else if (key == "mixed") g.mixed = parseBool(p, end, line);
        else if (key == "weighted") g.weighted = parseBool(p, end, line);
        else if (key == "negativeWeights") g.negativeWeights = parseBool(p, end, line);
        else if (key == "selfLoops") g.selfLoops = parseBool(p, end, line);
        else if (key == "parallelEdges") g.parallelEdges = parseBool(p, end, line);
      }
      else if (sec == Section::GlobalSec) {
        const char *ks, *ke;
        if (!nextToken(p, end, ks, ke)) continue;
        std::string key(ks, static_cast<size_t>(ke - ks));
        auto& gm = m.globalMetrics;

        if (key == "computedTier") {
          int t = parseInt(p, end, line);
          if (t < 0 || t > 3) throw std::runtime_error("Invalid computedTier in .gpm file.");
          m.computedTier = static_cast<MetricTier>(t);
        }
        else if (key == "nComponents") gm.nComponents = parseInt(p, end, line);
        else if (key == "giantComponentId") gm.giantComponentId = parseInt(p, end, line);
        else if (key == "giantComponentFraction") gm.giantComponentFraction = parseDouble(p, end, line);
        else if (key == "isBipartite") gm.isBipartite = parseBool(p, end, line);
        else if (key == "avgDegree") gm.avgDegree = parseDouble(p, end, line);
        else if (key == "maxDegree") gm.maxDegree = parseInt(p, end, line);
        else if (key == "degreeStdDev") gm.degreeStdDev = parseDouble(p, end, line);
        else if (key == "secondMoment") gm.secondMoment = parseDouble(p, end, line);
        else if (key == "heterogeneityRatio") gm.heterogeneityRatio = parseDouble(p, end, line);
        else if (key == "totalBridges") gm.totalBridges = parseInt(p, end, line);
        else if (key == "totalArticulationPoints") gm.totalArticulationPoints = parseInt(p, end, line);
        else if (key == "avgClustering") gm.avgClustering = parseDouble(p, end, line);
        else if (key == "globalClustering") gm.globalClustering = parseDouble(p, end, line);
        else if (key == "assortativity") gm.assortativity = parseDouble(p, end, line);
        else if (key == "nCommunities") gm.nCommunities = parseInt(p, end, line);
        else if (key == "modularity") gm.modularity = parseDouble(p, end, line);
        else if (key == "diameter") gm.diameter = parseInt(p, end, line);
        else if (key == "avgPathLength") gm.avgPathLength = parseDouble(p, end, line);
      }
      else if (sec == Section::DegreeDistSec) {
        int k = parseInt(p, end, line);
        if (k < 0 || k >= static_cast<int>(m.globalMetrics.degreeDistribution.size()))
          throw std::runtime_error("Degree index out of bounds in [DEGREE_DIST]: " + line);
        m.globalMetrics.degreeDistribution[k] = parseDouble(p, end, line);
        if (m.computedTier >= MetricTier::Intermediate)
          m.globalMetrics.clusteringByDegree[k] = parseDouble(p, end, line);
      }
      else if (sec == Section::ComponentsSec) {
        int id = parseInt(p, end, line);
        if (id < 0 || id >= static_cast<int>(m.componentMetrics.size()))
          throw std::runtime_error("Component ID out of bounds in [COMPONENTS]: " + line);

        auto& cm = m.componentMetrics[id];
        cm.id = id;
        cm.nNodes = parseInt(p, end, line);
        cm.nEdges = parseInt(p, end, line);
        cm.totalWeight = parseDouble(p, end, line);
        cm.isGiant = parseBool(p, end, line);
        cm.density = parseDouble(p, end, line);
        cm.avgDegree = parseDouble(p, end, line);
        cm.maxDegree = parseInt(p, end, line);
        cm.degreeStdDev = parseDouble(p, end, line);
        cm.secondMoment = parseDouble(p, end, line);
        cm.heterogeneityRatio = parseDouble(p, end, line);
        cm.nBridges = parseInt(p, end, line);
        cm.nArticulationPoints = parseInt(p, end, line);

        if (m.computedTier >= MetricTier::Intermediate) {
          cm.avgClustering = parseDouble(p, end, line);
          cm.globalClustering = parseDouble(p, end, line);
          cm.assortativity = parseDouble(p, end, line);
        }
        if (m.computedTier >= MetricTier::Full) {
          cm.diameter = parseInt(p, end, line);
          cm.avgPathLength = parseDouble(p, end, line);
        }
      }
      else if (sec == Section::NodesSec) {
        int u = parseInt(p, end, line);
        if (u < 0 || u >= static_cast<int>(m.nodeMetrics.degree.size()))
          throw std::runtime_error("Node ID out of bounds in [NODES]: " + line);

        auto& nm = m.nodeMetrics;
        nm.degree[u] = parseInt(p, end, line);
        nm.inDegree[u] = parseInt(p, end, line);
        nm.outDegree[u] = parseInt(p, end, line);
        nm.strength[u] = parseDouble(p, end, line);
        nm.avgEdgeWeight[u] = parseFloat(p, end, line);
        nm.minEdgeWeight[u] = parseFloat(p, end, line);
        nm.maxEdgeWeight[u] = parseFloat(p, end, line);
        nm.componentId[u] = parseInt(p, end, line);
        nm.flags[u] = parseUint8(p, end, line);

        if (m.computedTier >= MetricTier::Intermediate) {
          nm.clusteringCoeff[u] = parseDouble(p, end, line);
          nm.avgNeighborDegree[u] = parseDouble(p, end, line);
          nm.communityId[u] = parseInt(p, end, line);
        }
        if (m.computedTier >= MetricTier::Full) {
          nm.betweenness[u] = parseDouble(p, end, line);
          nm.avgDistance[u] = parseDouble(p, end, line);
          nm.eccentricity[u] = parseInt(p, end, line);
        }
      }
      else if (sec == Section::EdgesSec) {
        Edge e;
        e.source = parseInt(p, end, line);
        e.target = parseInt(p, end, line);
        e.reverseEdgePtr = parseInt(p, end, line);
        e.weight = parseFloat(p, end, line);

        if (e.source < 0 || e.source >= g.nNodes || e.target < 0 || e.target >= g.nNodes)
          throw std::runtime_error("Edge endpoint out of bounds in [EDGES]: " + line);
        if (e.source < prevSource)
          throw std::runtime_error("Edges in [EDGES] are not sorted by source vertex.");
        if (e.reverseEdgePtr != -1 && (e.reverseEdgePtr < 0 || e.reverseEdgePtr >= g.nEdges))
          throw std::runtime_error("Invalid reverseEdgePtr in [EDGES]: " + line);

        prevSource = e.source;
        g.edges.push_back(e);
        g.ptrs[e.source + 1]++;

        if (m.computedTier >= MetricTier::Fast) {
          uint8_t fl = edgeSectionHasFlags ? parseUint8(p, end, line) : static_cast<uint8_t>(EDGE_NONE);
          m.edgeFlags.push_back(fl);
        }
      }
    }

    if (!hasGraphSection || !hasGlobalSection || !hasEdgesHeader)
      throw std::runtime_error("Incomplete .gpm file (missing required sections): " + filepath);

    if (static_cast<int>(g.edges.size()) != g.nEdges)
      throw std::runtime_error("Edge count mismatch in .gpm file: expected " +
                               std::to_string(g.nEdges) + ", got " +
                               std::to_string(g.edges.size()));

    if (g.nNodes > 0)
      for (int u = 0; u < g.nNodes; u++) g.ptrs[u + 1] += g.ptrs[u];
    else g.ptrs.clear();

    m.graph = std::move(gPtr);
    return m;
  }

  /**
   * @brief Convenience overload unpacking the loaded Graph and GraphMetrics.
   * @param filepath   Input `.gpm` file path.
   * @param outGraph   Receives shared ownership of the loaded Graph.
   * @param outMetrics Receives the loaded GraphMetrics bound to @p outGraph.
   */
  static void load(const std::string& filepath,
                   std::shared_ptr<const Graph>& outGraph,
                   GraphMetrics& outMetrics) {
    outMetrics = load(filepath);
    outGraph = outMetrics.getGraph();
  }
};

#endif  // GRAPHIO_HPP
