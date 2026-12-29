// Saved split views: a layout plus the page (and isolation) in each pane.
// One tab-separated line per view: preset, name, then url / isolation pairs.
#ifndef VIBRIUM_SPLIT_SAVED_H_
#define VIBRIUM_SPLIT_SAVED_H_

#include "bookmarks.h"
#include "split_layout.h"

namespace vibrium {

struct SavedSplit {
  int id = 0;  // set by the store; not written to disk
  int preset = 0;
  std::wstring name;
  std::wstring url[split::kMaxPanes];
  std::string container[split::kMaxPanes];
};

class SavedSplitStore {
 public:
  static constexpr size_t kMax = 6;  // as many as the picker can show

  static SavedSplitStore& Get() {
    static SavedSplitStore store;
    return store;
  }

  void Initialize(const std::filesystem::path& folder) {
    std::error_code ignored;
    std::filesystem::create_directories(folder, ignored);
    file_ = folder / L"saved_splits.tsv";
    items_.clear();
    std::ifstream in(file_, std::ios::binary);
    std::string line;
    while (items_.size() < kMax && std::getline(in, line)) {
      std::vector<std::string> f;
      for (size_t a = 0;;) {
        const size_t b = line.find('\t', a);
        f.push_back(line.substr(a, b - a));
        if (b == std::string::npos) break;
        a = b + 1;
      }
      if (f.size() != 2 + 2 * split::kMaxPanes) continue;
      SavedSplit view;
      view.preset = std::atoi(f[0].c_str());
      if (!split::FindPreset(view.preset)) continue;
      view.name = bookmark_internal::FromUtf8(f[1]);
      for (int i = 0; i < split::kMaxPanes; ++i) {
        view.url[i] = bookmark_internal::FromUtf8(f[2 + 2 * i]);
        view.container[i] = f[3 + 2 * i];
      }
      view.id = ++lastId_;
      items_.push_back(std::move(view));
    }
  }

  const std::vector<SavedSplit>& items() const { return items_; }

  // Returns the new view's id, or 0 when the list is full.
  int Add(SavedSplit view) {
    if (items_.size() >= kMax) return 0;
    view.id = ++lastId_;
    view.name = bookmark_internal::Clean(view.name);
    items_.push_back(std::move(view));
    Save();
    return lastId_;
  }

  void Rename(int id, const std::wstring& name) {
    for (SavedSplit& view : items_) {
      if (view.id != id) continue;
      view.name = bookmark_internal::Clean(name);
      Save();
      return;
    }
  }

  void Erase(size_t index) {
    if (index >= items_.size()) return;
    items_.erase(items_.begin() + index);
    Save();
  }

 private:
  void Save() {
    std::ofstream out(file_, std::ios::binary | std::ios::trunc);
    for (const SavedSplit& v : items_) {
      out << v.preset << '\t' << bookmark_internal::ToUtf8(v.name);
      for (int i = 0; i < split::kMaxPanes; ++i) {
        out << '\t' << bookmark_internal::ToUtf8(v.url[i]) << '\t'
            << v.container[i];
      }
      out << '\n';
    }
  }

  std::filesystem::path file_;
  int lastId_ = 0;
  std::vector<SavedSplit> items_;
};

}  // namespace vibrium

#endif  // VIBRIUM_SPLIT_SAVED_H_