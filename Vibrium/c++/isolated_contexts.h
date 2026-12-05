// The CEF side of isolated containers: one CefRequestContext per container
// (its own cookies, localStorage, IndexedDB and cache on disk), plus the cookie
// operations the Isolation settings page needs (clear, move).
//
// The list of containers lives in isolated_containers.h (no CEF); this header
// turns a container id into storage CEF can use.
//
// Everything runs on the browser's UI thread.
#ifndef VIBRIUM_ISOLATED_CONTEXTS_H_
#define VIBRIUM_ISOLATED_CONTEXTS_H_

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "include/cef_app.h"
#include "include/cef_cookie.h"
#include "include/cef_request_context.h"
#include "include/cef_request_context_handler.h"
#include "include/cef_task.h"
#include "isolated_containers.h"
#include "diagnostics.h"

namespace vibrium {

// ---- Contexts --------------------------------------------------------------
// Every container gets its own CefRequestContext with its own folder on disk,
// so its cookies, localStorage, IndexedDB and cache are completely separate
// from the profile's (and from every other container's). All the websites of a
// container share that one context.
inline std::map<std::string, CefRefPtr<CefRequestContext>>& IsolatedContexts() {
  // Intentionally never destroyed: the contexts are released explicitly
  // before CefShutdown (releasing CEF objects after it is unsafe).
  static auto* contexts =
      new std::map<std::string, CefRefPtr<CefRequestContext>>();
  return *contexts;
}

// The context for a tab. An empty id is the profile's own storage. Each
// non-empty container id maps to a distinct, persistent cache directory that
// is a direct child of CefSettings.root_cache_path.
inline CefRefPtr<CefRequestContext> RequestContextForContainer(
    const std::string& id) {
  if (id.empty()) {
    CefRefPtr<CefRequestContext> global = CefRequestContext::GetGlobalContext();
    LogDiagnostic("CEF-CONTEXT", std::string("resolve normal/global context=") +
        (global ? "available" : "NULL"));
    return global;
  }
  if (!IsolatedContainers::ValidId(id)) {
    LogDiagnostic("CEF-CONTEXT", "reject invalid context id=" + id);
    return nullptr;
  }
  auto& contexts = IsolatedContexts();
  auto found = contexts.find(id);
  if (found != contexts.end()) {
    LogDiagnostic("CEF-CONTEXT", "reuse in-process context id=" + id);
    return found->second;
  }

  CefRequestContextSettings settings;
  const std::filesystem::path cachePath =
      IsolatedContainers::Get().DataDir(id);
  CefString(&settings.cache_path) = cachePath.wstring();
  // Preserve session cookies (including cookies without an expiry date).
  settings.persist_session_cookies = true;

  LogDiagnostic("CEF-CONTEXT", "create isolated id=" + id +
      " cache_path=" + cachePath.string() + " persist_session_cookies=true");
  CefRefPtr<CefRequestContext> context =
      CefRequestContext::CreateContext(settings, nullptr);
  if (context) {
    contexts[id] = context;
    LogDiagnostic("CEF-CONTEXT", "created isolated context id=" + id);
  } else {
    LogDiagnostic("CEF-CONTEXT", "FAILED to create isolated context id=" + id);
  }
  return context;
}
inline void ReleaseIsolatedContext(const std::string& id) {
  IsolatedContexts().erase(id);
}

inline void ReleaseIsolatedContexts() { IsolatedContexts().clear(); }

// ---- Small CEF adapters ----------------------------------------------------

namespace isolation_internal {

// Runs `fn` on the CEF UI thread: now if already there, otherwise posted.
class FnTask : public CefTask {
 public:
  explicit FnTask(std::function<void()> fn) : fn_(std::move(fn)) {}
  void Execute() override {
    if (fn_) fn_();
  }

 private:
  std::function<void()> fn_;
  IMPLEMENT_REFCOUNTING(FnTask);
};

// Always posts (never runs inline), so the caller's own function has returned
// and can have recorded its result before `fn` looks at it.
inline void PostToUi(std::function<void()> fn) {
  CefPostTask(TID_UI, new FnTask(std::move(fn)));
}

class FnCompletion : public CefCompletionCallback {
 public:
  explicit FnCompletion(std::function<void()> fn) : fn_(std::move(fn)) {}
  void OnComplete() override {
    if (fn_) fn_();
  }

 private:
  std::function<void()> fn_;
  IMPLEMENT_REFCOUNTING(FnCompletion);
};

// Visits every cookie of one container and picks the ones that belong to
// `host` (an empty host = every cookie). Picked cookies are copied out, and
// deleted when `deletePicked` is set. CEF releases a visitor once it has seen
// every cookie (or none), so the destructor is the "finished" signal: it posts
// the copies to `done` on the UI thread. `done` therefore never runs inside
// VisitAllCookies itself, so the caller can read VisitAllCookies' result (false
// = cookies could not be reached) before `done` looks at it.
//
// A URL-based DeleteCookies() would miss domain cookies (".instagram.com"),
// which is where most sign-ins live, so the domains are matched here.
class CookieSweep : public CefCookieVisitor {
 public:
  using Done = std::function<void(std::vector<CefCookie> picked, int total)>;

  CookieSweep(std::wstring host, bool deletePicked, Done done)
      : host_(std::move(host)),
        deletePicked_(deletePicked),
        done_(std::move(done)) {}

  bool Visit(const CefCookie& cookie, int /*count*/, int /*total*/,
             bool& deleteCookie) override {
    ++seen_;
    if (host_.empty() ||
        IsolatedContainers::DomainCoversHost(
            CefString(&cookie.domain).ToWString(), host_)) {
      picked_.push_back(cookie);
      if (deletePicked_) deleteCookie = true;
    }
    return true;
  }

  ~CookieSweep() override {
    Done done = std::move(done_);
    std::vector<CefCookie> picked = std::move(picked_);
    const int seen = seen_;
    if (!done) return;
    PostToUi([done, picked = std::move(picked), seen]() mutable {
      done(std::move(picked), seen);
    });
  }

 private:
  std::wstring host_;
  bool deletePicked_;
  Done done_;
  std::vector<CefCookie> picked_;
  int seen_ = 0;
  IMPLEMENT_REFCOUNTING(CookieSweep);
};

// The cookie manager of a container, once its storage is ready. `fn` gets null
// when the container's storage cannot be opened.
inline void WithCookieManager(
    const std::string& id,
    std::function<void(CefRefPtr<CefCookieManager>)> fn) {
  CefRefPtr<CefRequestContext> context = RequestContextForContainer(id);
  if (!context) {
    fn(nullptr);
    return;
  }
  context->GetCookieManager(new FnCompletion([context, fn]() {
    fn(context->GetCookieManager(nullptr));
  }));
}

}  // namespace isolation_internal

// ---- Making sign-ins durable -------------------------------------------------
// Chromium writes cookies to disk lazily (on a timer of about 30 seconds, or
// when the store shuts down cleanly). A sign-in made shortly before the browser
// is closed could therefore be lost, which looks like "the container forgot my
// account after a restart". These helpers commit the cookie stores explicitly.

// Commits one context's cookies to disk. `done` runs once on the UI thread
// (immediately when the store cannot be reached).
inline void FlushContextCookies(CefRefPtr<CefRequestContext> context,
                                std::function<void()> done,
                                const std::string& label = "unknown") {
  if (!context) {
    LogDiagnostic("COOKIE", "flush skipped; context NULL label=" + label);
    done();
    return;
  }
  LogDiagnostic("COOKIE", "flush begin label=" + label);

  // GetCookieManager(callback) signals when the backing store is initialized.
  // Calling GetCookieManager(nullptr) first can return before initialization,
  // which used to make FlushContainerStore/exit flushing silently do nothing.
  auto completed = std::make_shared<bool>(false);
  auto finish = [completed, done = std::move(done)]() mutable {
    if (*completed) return;
    *completed = true;
    if (done) done();
  };

  context->GetCookieManager(new isolation_internal::FnCompletion(
      [context, finish, label]() mutable {
        LogDiagnostic("COOKIE", "cookie manager initialized label=" + label);
        CefRefPtr<CefCookieManager> manager = context->GetCookieManager(nullptr);
        if (!manager) {
          LogDiagnostic("COOKIE", "flush FAILED; cookie manager NULL label=" + label);
          finish();
          return;
        }
        const bool accepted = manager->FlushStore(
            new isolation_internal::FnCompletion([finish, label]() mutable {
              LogDiagnostic("COOKIE", "flush callback completed label=" + label);
              finish();
            }));
        LogDiagnostic("COOKIE", "FlushStore accepted=" +
            std::string(accepted ? "true" : "false") + " label=" + label);
        if (!accepted) {
          LogDiagnostic("COOKIE", "flush FAILED; request rejected label=" + label);
          finish();
        }
      }));
}

// Fire and forget: commit the cookies of the Normal profile (empty id) or of a
// container that is in use.
inline void FlushContainerStore(const std::string& id) {
  if (id.empty()) {
    FlushContextCookies(CefRequestContext::GetGlobalContext(), []() {}, "normal");
    return;
  }
  const auto found = IsolatedContexts().find(id);
  if (found != IsolatedContexts().end()) {
    FlushContextCookies(found->second, []() {}, "isolated:" + id);
  } else {
    LogDiagnostic("COOKIE", "flush skipped; context not instantiated id=" + id);
  }
}

// Starts committing the normal profile and every instantiated container.
// Returns a counter that reaches 0 once every write has finished.
inline std::shared_ptr<int> StartFlushAllCookieStores() {
  std::vector<std::pair<std::string, CefRefPtr<CefRequestContext>>> all;
  all.emplace_back("normal", CefRequestContext::GetGlobalContext());
  for (const auto& entry : IsolatedContexts())
    all.emplace_back("isolated:" + entry.first, entry.second);
  LogDiagnostic("COOKIE", "flush all stores count=" + std::to_string(all.size()));
  auto pending = std::make_shared<int>(static_cast<int>(all.size()));
  for (const auto& entry : all) {
    FlushContextCookies(entry.second, [pending]() { --*pending; }, entry.first);
  }
  return pending;
}

// Call once at exit, after the browsers have closed and before the contexts are
// released: commits the normal profile and every open container, and keeps
// CEF running (up to `timeoutMs`) until the writes have finished.
inline void FlushAllCookieStores(int timeoutMs) {
  auto pending = StartFlushAllCookieStores();
  const ULONGLONG start = GetTickCount64();
  while (*pending > 0 &&
         GetTickCount64() - start < static_cast<ULONGLONG>(timeoutMs)) {
    CefDoMessageLoopWork();
    Sleep(10);
  }
  LogDiagnostic("COOKIE", "flush all finished pending=" +
      std::to_string(*pending) + " timeout_ms=" + std::to_string(timeoutMs));
}

// Windows sign-out / shutdown / restart does NOT send WM_CLOSE: the process is
// terminated right after WM_ENDSESSION, so the exit flush above never runs.
// This commits every store from inside the running message loop, dispatching
// window messages (which is what drives CEF while CefRunMessageLoop is active)
// for at most `timeoutMs`.
inline void FlushAllCookieStoresForSessionEnd(int timeoutMs) {
  auto pending = StartFlushAllCookieStores();
  const ULONGLONG start = GetTickCount64();
  while (*pending > 0 &&
         GetTickCount64() - start < static_cast<ULONGLONG>(timeoutMs)) {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    Sleep(5);
  }
  LogDiagnostic("COOKIE", "session-end flush finished pending=" +
      std::to_string(*pending));
}

// ---- Cookie operations -----------------------------------------------------
// `done` is always called once, on the UI thread, possibly after the caller's
// function returned. `ok` is false when the container's cookies could not be
// reached. Cookies are matched to a website with
// IsolatedContainers::DomainCoversHost; an empty host means every website.

// Deletes the container's cookies for `host` (or all of them).
inline void ClearContainerCookies(const std::string& id,
                                  const std::wstring& host,
                                  std::function<void(bool ok, int removed)> done) {
  using namespace isolation_internal;
  WithCookieManager(id, [host, done](CefRefPtr<CefCookieManager> manager) {
    if (!manager) {
      done(false, 0);
      return;
    }
    auto started = std::make_shared<bool>(false);
    *started = manager->VisitAllCookies(new CookieSweep(
        host, /*deletePicked=*/true,
        [done, started](std::vector<CefCookie> picked, int) {
          done(*started, *started ? static_cast<int>(picked.size()) : 0);
        }));
  });
}

// Copies the cookies of `host` from one container to another and, when
// `removeFromSource`, deletes them from the first. Cookies are written to the
// destination BEFORE anything is deleted, so a failure never loses a sign-in.
inline void TransferContainerCookies(
    const std::string& fromId, const std::string& toId,
    const std::wstring& host, bool removeFromSource,
    std::function<void(bool ok, int moved)> done) {
  using namespace isolation_internal;
  WithCookieManager(fromId, [=](CefRefPtr<CefCookieManager> source) {
    if (!source) {
      done(false, 0);
      return;
    }
    WithCookieManager(toId, [=](CefRefPtr<CefCookieManager> target) {
      if (!target) {
        done(false, 0);
        return;
      }
      auto started = std::make_shared<bool>(false);
      *started = source->VisitAllCookies(new CookieSweep(
          host, /*deletePicked=*/false,
          [=](std::vector<CefCookie> picked, int) {
            if (!*started) {
              done(false, 0);
              return;
            }
            int written = 0;
            for (const CefCookie& cookie : picked) {
              std::wstring domain = CefString(&cookie.domain).ToWString();
              while (!domain.empty() && domain.front() == L'.') {
                domain.erase(0, 1);
              }
              std::wstring path = CefString(&cookie.path).ToWString();
              if (path.empty()) path = L"/";
              if (domain.empty()) continue;
              if (target->SetCookie(L"https://" + domain + path, cookie,
                                    nullptr)) {
                ++written;
              }
            }
            if (!removeFromSource || written != static_cast<int>(picked.size())) {
              done(true, written);  // nothing is deleted unless every copy worked
              return;
            }
            ClearContainerCookies(fromId, host,
                                  [done, written](bool ok, int) {
                                    done(ok, written);
                                  });
          }));
    });
  });
}

}  // namespace vibrium

#endif  // VIBRIUM_ISOLATED_CONTEXTS_H_