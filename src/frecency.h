#ifndef FRECENCY_H
#define FRECENCY_H

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;

// A directory usage record. `rank` grows by 1 on every visit and `lastAccess`
// is the Unix timestamp of the most recent visit; the displayed score is derived
// from both (see FrecencyStore::computeScore).
struct FrecencyEntry {
  std::string path;
  double rank = 0.0;
  uint64_t lastAccess = 0;
  double score = 0.0;
};

// Zoxide-style "frecency" (frequency + recency) directory store.
//
// Two interchangeable backends:
//  - Zoxide: delegates to the `zoxide` CLI when it is installed, so directory
//    history is shared with the user's shell (`z` / `zi`).
//  - Local: a small text database using the exact same ranking rules, used as a
//    fallback so the feature works without any external dependency.
class FrecencyStore {
public:
  static constexpr double MAX_AGE = 10000.0;       // zoxide _ZO_MAXAGE default
  static constexpr uint64_t PRUNE_AFTER_SECS = 90 * 24 * 3600;

  // An empty storePath selects the default per-user data file.
  // preferZoxide=false forces the local backend (used by tests).
  explicit FrecencyStore(const fs::path& storePath = "", bool preferZoxide = true);

  bool usingZoxide() const { return useZoxide_; }
  fs::path storePath() const { return storePath_; }

  // Records a visit. No-op for missing/non-directory paths.
  void add(const fs::path& dir);

  // Entries sorted by descending frecency score.
  std::vector<FrecencyEntry> ranked();

  // Persists the local backend (no-op for zoxide, which writes on every add).
  void save();

  static uint64_t now();
  static fs::path defaultStorePath();

  // zoxide frecency: rank * 4 (<1h), * 2 (<1d), * 0.5 (<1w), * 0.25 (older).
  static double computeScore(double rank, uint64_t lastAccess, uint64_t now);

  static std::vector<std::string> splitTerms(const std::string& query);

  // zoxide keyword matching: case-insensitive, terms must appear in order, and
  // the last term must match the final path component.
  static bool matches(const std::string& path, const std::vector<std::string>& terms);

private:
  void load();
  void age();
  std::vector<FrecencyEntry> rankedLocal();
  std::vector<FrecencyEntry> rankedZoxide() const;
  static std::map<std::string, FrecencyEntry> readFile(const fs::path& file);

  bool useZoxide_ = false;
  fs::path storePath_;
  std::map<std::string, FrecencyEntry> entries_;
  bool dirty_ = false;
};

#endif // FRECENCY_H
