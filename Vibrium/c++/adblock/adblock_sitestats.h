// Blocked requests counted by the site of the page that made them (the history
// file counts by the blocked domain, so it cannot answer "how many on this
// website"). Session counts live in memory; lifetime counts are saved to a
// "site<TAB>count" file. Header-only and thread-safe.
#ifndef VIBRIUM_ADBLOCK_SITESTATS_H_
#define VIBRIUM_ADBLOCK_SITESTATS_H_

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <system_error>
#include <unordered_map>

#include "adblock_policy.h"

namespace vibrium {

class AdblockSiteStats {
 public:
  struct Counts {
    uint64_t session = 0;
    uint64_t lifetime = 0;
  };

  static AdblockSiteStats& Get() {
    static AdblockSiteStats stats;
    return stats;
  }

  // "https://www.Example.com/a" -> "example.com"; empty for non-web pages.
  static std::string SiteOf(const std::string& url) {
    std::string host = ExtractHost(url);
    if (host.rfind("www.", 0) == 0) host.erase(0, 4);
    return host;
  }

  // Loads the saved lifetime counts. An empty path keeps everything in memory.
  void Start(const std::filesystem::path& file) {
    std::lock_guard<std::mutex> lock(mutex_);
    file_ = file;
    if (file_.empty()) return;
    std::ifstream in(file_, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
      const size_t tab = line.find('\t');
      if (tab == std::string::npos || tab == 0) continue;
      sites_[line.substr(0, tab)].lifetime =
          std::strtoull(line.c_str() + tab + 1, nullptr, 10);
    }
  }

  void Record(const std::string& page_url) {
    const std::string site = SiteOf(page_url);
    if (site.empty()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    Counts& counts = sites_[site];
    ++counts.session;
    ++counts.lifetime;
    dirty_ = true;
  }

  Counts For(const std::string& site) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = sites_.find(site);
    return it == sites_.end() ? Counts{} : it->second;
  }

  // Forgets earlier sessions; lifetime falls back to this session's numbers.
  void Clear() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      for (auto& entry : sites_) entry.second.lifetime = entry.second.session;
      dirty_ = true;
    }
    Save();
  }

  // Writes the file if anything changed (temporary file, then rename).
  void Save() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!dirty_ || file_.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(file_.parent_path(), ec);
    std::filesystem::path temp = file_;
    temp += ".tmp";
    {
      std::ofstream out(temp, std::ios::binary | std::ios::trunc);
      for (const auto& entry : sites_) {
        if (entry.second.lifetime == 0) continue;
        out << entry.first << '\t' << entry.second.lifetime << '\n';
      }
      if (!out.good()) return;
    }
    std::filesystem::rename(temp, file_, ec);
    if (!ec) dirty_ = false;
  }

 private:
  mutable std::mutex mutex_;
  std::filesystem::path file_;
  std::unordered_map<std::string, Counts> sites_;
  bool dirty_ = false;
};

}  // namespace vibrium

#endif  // VIBRIUM_ADBLOCK_SITESTATS_H_