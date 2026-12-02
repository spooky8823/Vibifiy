// What the Isolation settings page needs from the browser window. The window
// fills these in once; the page calls them. Everything is optional.
#ifndef VIBRIUM_ISOLATION_HOOKS_H_
#define VIBRIUM_ISOLATION_HOOKS_H_

#include <functional>
#include <string>

namespace vibrium {

struct IsolationHooks {
  // Closes every tab of this window that runs in the container. Called before
  // the container's storage is deleted, so nothing keeps its files open.
  std::function<void(const std::string& containerId)> closeTabs;
  // Containers or their websites changed: refresh new-tab pages, tab badges.
  std::function<void()> changed;
  // Opens https://<host> in a new tab that uses the container's storage.
  std::function<void(const std::string& containerId, const std::wstring& host)>
      openSite;
};

inline IsolationHooks& GetIsolationHooks() {
  static IsolationHooks hooks;
  return hooks;
}

}  // namespace vibrium

#endif  // VIBRIUM_ISOLATION_HOOKS_H_
