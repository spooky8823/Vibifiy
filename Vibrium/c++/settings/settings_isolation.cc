#include "settings/settings_isolation.h"

#include <algorithm>

#include "isolated_contexts.h"
#include "isolation_hooks.h"
#include "name_prompt.h"
#include "passwords.h"
#include "theme.h"
#include "themed_dialog.h"

namespace vibrium {

using namespace settings;

namespace {

constexpr int kButtonHeight = 30;
constexpr int kButtonGap = 8;
constexpr int kHeaderHeight = 72;
constexpr int kSiteRowHeight = 52;
constexpr int kAddRowHeight = 58;
constexpr int kCardGap = 18;
constexpr int kBottomReserve = 36;  // room for the Flash() footer
constexpr int kStackedBelow = 780;  // narrower content: buttons go below text

std::wstring Wide(const std::string& ascii) {
  return std::wstring(ascii.begin(), ascii.end());  // ids are plain ASCII
}

std::wstring Plural(size_t count, const wchar_t* one, const wchar_t* many) {
  return std::to_wstring(count) + L" " + (count == 1 ? one : many);
}

std::wstring Quote(const std::wstring& text) {
  return L"\u201C" + text + L"\u201D";
}

}  // namespace

// ---------------------------------------------------------------------------
// Showing the page
// ---------------------------------------------------------------------------

void IsolationSection::OnShow(bool /*page_opened*/) { Rebuild(); }

void IsolationSection::OnTick() {
  // Containers can also change from the three-dots menu while this page is
  // open: notice that without repainting every tick.
  if (Signature() != signature_) Rebuild();
}

std::wstring IsolationSection::Signature() const {
  std::wstring sig;
  for (const IsolatedContainer& container : IsolatedContainers::Get().All()) {
    sig += Wide(container.id) + L"|" + container.name + L"|";
    for (const std::wstring& site : container.sites) sig += site + L",";
    sig += L";";
  }
  return sig;
}

void IsolationSection::Rebuild() {
  signature_ = Signature();
  Compute();
  RepaintContent();
}

void IsolationSection::Layout(const RECT& area) {
  width_ = area.right;
  height_ = area.bottom;
  const PageFrame frame = MakePageFrame(width_);
  const int footerTop = std::max(0, height_ - 20 - 24) + 6;
  footer_ = RECT{frame.cx, footerTop, frame.right, footerTop + 20};
  Compute();
}

int IsolationSection::AddHit(const RECT& rect, Type type,
                             const std::string& id, const std::wstring& host) {
  RECT visible{};
  if (!IntersectRect(&visible, &rect, &clip_)) return 0;
  Action action;
  action.type = type;
  action.id = id;
  action.host = host;
  actions_.push_back(std::move(action));
  const int hit = kHitBase + static_cast<int>(actions_.size()) - 1;
  hits_.Add(visible, hit);
  return hit;
}

// Lays every card out for the current scroll position and registers the hit
// areas of whatever is visible. Cheap enough to run on every scroll step.
void IsolationSection::Compute() {
  if (!host_ || width_ <= 0) return;
  hits_.Clear();
  actions_.clear();
  cards_.clear();
  empty_ = false;

  const SettingsFonts& f = fonts();
  const PageFrame frame = MakePageFrame(width_);
  clip_ = RECT{0, kTop, width_, std::max(kTop + 1, height_ - kBottomReserve)};
  const bool stacked = frame.cw < kStackedBelow;
  const std::vector<IsolatedContainer>& containers =
      IsolatedContainers::Get().All();
  PasswordStore& passwords = PasswordStore::Get();

  HDC dc = GetDC(host_->window());
  auto widthOf = [&](const std::wstring& label) {
    return TextWidth(dc, f.label, label) + 30;
  };
  // Lays buttons out right to left (or left to right from `leftStart` when
  // stacked) and registers their hit areas.
  auto placeButtons = [&](std::vector<Button>* buttons, int right, int top,
                          bool leftAligned, int leftStart,
                          const std::vector<Type>& types,
                          const std::string& id, const std::wstring& host) {
    int total = 0;
    for (const Button& b : *buttons) total += widthOf(b.label) + kButtonGap;
    total -= kButtonGap;
    int x = leftAligned ? leftStart : right - total;
    for (size_t i = 0; i < buttons->size(); ++i) {
      Button& b = (*buttons)[i];
      const int w = widthOf(b.label);
      b.rect = RECT{x, top, x + w, top + kButtonHeight};
      b.hit = AddHit(b.rect, types[i], id, host);
      x += w + kButtonGap;
    }
  };

  int y = kTop - scrollY_;

  // "New isolated container" sits above the cards.
  {
    newButton_.label = L"+  New isolated container";
    newButton_.primary = true;
    const int w = TextWidth(dc, f.ui, newButton_.label) + 40;
    newButton_.rect = RECT{frame.cx, y, frame.cx + w, y + 38};
    newButton_.hit = AddHit(newButton_.rect, Type::kNewContainer, "", L"");
    y += 38 + kCardGap;
  }

  if (containers.empty()) {
    empty_ = true;
    emptyRect_ = RECT{frame.cx, y, frame.right, y + 120};
    y += 120 + kCardGap;
  }

  for (const IsolatedContainer& container : containers) {
    Card card;
    card.nameText = container.name;
    int r = 0, g = 0, b = 0;
    IsolatedContainers::ColorRgb(container.colorIndex, &r, &g, &b);
    card.color = RGB(r, g, b);
    const std::wstring scope = Wide(container.id);
    const int logins =
        passwords.CountForHost(scope, std::wstring());
    card.subText = Plural(container.sites.size(), L"website", L"websites") +
                   L"  \u00B7  " + Plural(static_cast<size_t>(logins),
                                           L"saved login", L"saved logins");

    const int top = y;
    const int left = frame.cx;
    const int right = frame.right;
    const int headerHeight = stacked ? kHeaderHeight + kButtonHeight + 12
                                     : kHeaderHeight;

    card.dot = RECT{left + 22, top + 24, left + 36, top + 38};
    card.name = RECT{left + 48, top + 14, right - 22, top + 40};
    card.sub = RECT{left + 48, top + 40, right - 22, top + 60};

    card.buttons = {Button{{}, L"Rename"}, Button{{}, L"Clear cookies"},
                    Button{{}, L"Delete\u2026"}, Button{{}, L"Remove"}};
    card.buttons.back().danger = true;
    const std::vector<Type> types = {Type::kRename, Type::kClearAll,
                                     Type::kDeleteAll, Type::kRemoveAll};
    if (stacked) {
      placeButtons(&card.buttons, 0, top + kHeaderHeight - 6, true,
                   left + 48, types, container.id, L"");
    } else {
      placeButtons(&card.buttons, right - 22, top + 21, false, 0, types,
                   container.id, L"");
      // Keep the name clear of the buttons.
      card.name.right = card.buttons.front().rect.left - 16;
      card.sub.right = card.name.right;
    }

    int rowTop = top + headerHeight;
    const int rowHeight = stacked ? kSiteRowHeight + kButtonHeight + 8
                                  : kSiteRowHeight;
    for (const std::wstring& host : container.sites) {
      SiteRow row;
      row.host = host;
      row.row = RECT{left, rowTop, right, rowTop + rowHeight};
      row.buttons = {Button{{}, L"Clear cookies"}, Button{{}, L"Move\u2026"},
                     Button{{}, L"Delete\u2026"}, Button{{}, L"Remove"}};
      row.buttons.back().danger = true;
      const std::vector<Type> siteTypes = {Type::kClearSite, Type::kMoveSite,
                                           Type::kDeleteSite,
                                           Type::kRemoveSite};
      if (stacked) {
        row.text = RECT{left + 48, rowTop + 10, right - 22, rowTop + 34};
        placeButtons(&row.buttons, 0, rowTop + 40, true, left + 48,
                     siteTypes, container.id, host);
      } else {
        placeButtons(&row.buttons, right - 22, rowTop + 11, false, 0,
                     siteTypes, container.id, host);
        row.text = RECT{left + 48, rowTop + 10,
                        row.buttons.front().rect.left - 16, rowTop + 42};
      }
      row.openHit = AddHit(row.text, Type::kOpenSite, container.id, host);
      card.sites.push_back(std::move(row));
      rowTop += rowHeight;
    }

    // "+ Add website"
    card.add.label = L"+  Add website";
    {
      const int w = TextWidth(dc, f.label, card.add.label) + 34;
      card.add.rect = RECT{left + 22, rowTop + 14, left + 22 + w,
                           rowTop + 14 + kButtonHeight + 2};
      card.add.hit = AddHit(card.add.rect, Type::kAddSite, container.id, L"");
    }
    rowTop += kAddRowHeight;

    card.rect = RECT{left, top, right, rowTop};
    y = rowTop + kCardGap;
    cards_.push_back(std::move(card));
  }
  ReleaseDC(host_->window(), dc);

  contentHeight_ = (y + scrollY_) - kTop;
  const int view = clip_.bottom - clip_.top;
  const int maxScroll = std::max(0, contentHeight_ - view);
  if (scrollY_ > maxScroll) {  // content shrank (a container was removed)
    scrollY_ = maxScroll;
    Compute();
  }
}

// ---------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------

namespace {

void DrawButton(HDC hdc, HFONT font, const RECT& rect,
                const std::wstring& label, bool danger, bool primary,
                bool hover) {
  if (danger) {
    const COLORREF text = hover ? RGB(255, 255, 255) : kBad;
    const COLORREF fill =
        hover ? Theme::Mix(kBad, kPanel3, 55) : kPanel3;
    FillRound(hdc, rect, 14, fill, hover ? kBad : kBorderStrong);
    DrawLabel(hdc, label, rect, font, text,
              DT_SINGLELINE | DT_VCENTER | DT_CENTER);
  } else {
    DrawPill(hdc, rect, label, font, primary, hover);
  }
}

}  // namespace

void IsolationSection::Paint(HDC hdc) {
  const SettingsFonts& f = fonts();
  const PageFrame frame = MakePageFrame(width_);
  DrawLabel(hdc, L"Isolation", frame.title, f.title, kText,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT);
  DrawLabel(hdc,
            L"Keep websites and accounts apart. Click a website to open it in "
            L"its container.",
            frame.subtitle, f.ui, kMuted,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);

  const int saved = SaveDC(hdc);
  IntersectClipRect(hdc, clip_.left, clip_.top, clip_.right, clip_.bottom);

  DrawButton(hdc, f.ui, newButton_.rect, newButton_.label, false, true,
             newButton_.hit != 0 && hoverId_ == newButton_.hit);

  if (empty_) {
    FillRound(hdc, emptyRect_, 14, kPanel, kBorder);
    DrawLabel(hdc, L"No isolated containers yet",
              RECT{emptyRect_.left + 24, emptyRect_.top + 20,
                   emptyRect_.right - 24, emptyRect_.top + 48},
              f.brand, kText, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    DrawLabel(hdc,
              L"Create a container, add websites to it, then open them from "
              L"the three-dots menu \u2192 Isolation. Each container keeps its "
              L"own sign-ins, cookies and site data.",
              RECT{emptyRect_.left + 24, emptyRect_.top + 52,
                   emptyRect_.right - 24, emptyRect_.bottom - 14},
              f.ui, kMuted, DT_WORDBREAK | DT_LEFT | DT_TOP);
  }

  for (const Card& card : cards_) {
    if (card.rect.bottom < clip_.top || card.rect.top > clip_.bottom) continue;
    FillRound(hdc, card.rect, 14, kPanel, kBorder);

    FillRound(hdc, card.dot, 14, card.color);
    DrawLabel(hdc, card.nameText, card.name, f.brand, kText,
              DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    DrawLabel(hdc, card.subText, card.sub, f.label, kMuted,
              DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    for (const Button& b : card.buttons) {
      DrawButton(hdc, f.label, b.rect, b.label, b.danger, false,
                 b.hit != 0 && hoverId_ == b.hit);
    }

    for (const SiteRow& row : card.sites) {
      HPEN pen = CreatePen(PS_SOLID, 1, kBorder);
      HGDIOBJ old = SelectObject(hdc, pen);
      MoveToEx(hdc, row.row.left + 16, row.row.top, nullptr);
      LineTo(hdc, row.row.right - 16, row.row.top);
      SelectObject(hdc, old);
      DeleteObject(pen);

      const bool hover = row.openHit != 0 && hoverId_ == row.openHit;
      DrawLabel(hdc, row.host, row.text, f.ui,
                hover ? Theme::Accent() : kText,
                DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
      for (const Button& b : row.buttons) {
        DrawButton(hdc, f.label, b.rect, b.label, b.danger, false,
                   b.hit != 0 && hoverId_ == b.hit);
      }
    }
    if (card.sites.empty()) {
      DrawLabel(hdc, L"No websites yet. Add one, or use the three-dots menu \u2192 Isolation on any page.",
                RECT{card.rect.left + 48, card.rect.top +
                     (card.rect.bottom - card.rect.top) - kAddRowHeight - 30,
                     card.rect.right - 22,
                     card.rect.top + (card.rect.bottom - card.rect.top) -
                         kAddRowHeight - 6},
                f.label, kMuted, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    }
    DrawButton(hdc, f.label, card.add.rect, card.add.label, false, false,
               card.add.hit != 0 && hoverId_ == card.add.hit);
  }
  RestoreDC(hdc, saved);

  RECT thumb{};
  if (Thumb(&thumb)) {
    FillRound(hdc, thumb, 8, dragging_ ? Theme::Accent() : kSoftStrong);
  }
  if (!flash_.empty()) {
    DrawLabel(hdc, flash_, footer_, f.label, Theme::Accent(),
              DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
  }
}

// ---------------------------------------------------------------------------
// Scrolling and input
// ---------------------------------------------------------------------------

bool IsolationSection::Thumb(RECT* out) const {
  const int view = clip_.bottom - clip_.top - 8;
  if (view <= 0 || contentHeight_ <= view) return false;
  const int thumbHeight = std::max(32, view * view / contentHeight_);
  const int travel = view - thumbHeight;
  const int maxScroll = contentHeight_ - (clip_.bottom - clip_.top);
  const int top = clip_.top + 4 +
                  (maxScroll > 0 ? travel * scrollY_ / maxScroll : 0);
  *out = RECT{width_ - kScrollbarWidth - 6, top, width_ - 6, top + thumbHeight};
  return true;
}

void IsolationSection::ScrollBy(int delta) {
  const int view = clip_.bottom - clip_.top;
  const int maxScroll = std::max(0, contentHeight_ - view);
  const int next = std::clamp(scrollY_ + delta, 0, maxScroll);
  if (next == scrollY_) return;
  scrollY_ = next;
  Compute();
  RepaintContent();
}

void IsolationSection::MouseWheel(int notches) { ScrollBy(-notches * 60); }

bool IsolationSection::KeyDown(WPARAM key) {
  const int view = static_cast<int>(clip_.bottom - clip_.top);
  const int page = std::max(60, view - 60);
  switch (key) {
    case VK_UP:    ScrollBy(-60); return true;
    case VK_DOWN:  ScrollBy(60); return true;
    case VK_PRIOR: ScrollBy(-page); return true;
    case VK_NEXT:  ScrollBy(page); return true;
    case VK_HOME:  ScrollBy(-contentHeight_); return true;
    case VK_END:   ScrollBy(contentHeight_); return true;
    default:       return false;
  }
}

bool IsolationSection::MouseDown(int x, int y) {
  RECT thumb{};
  if (Thumb(&thumb) && InRect(Inflated(thumb, 4, 0), x, y)) {
    dragging_ = true;
    dragStartY_ = y;
    dragStartScroll_ = scrollY_;
    RepaintContent();
    return true;  // capture the mouse for the drag
  }
  return SettingsSection::MouseDown(x, y);
}

void IsolationSection::MouseMove(int x, int y) {
  if (dragging_) {
    const int view = clip_.bottom - clip_.top - 8;
    RECT thumb{};
    if (!Thumb(&thumb)) return;
    const int travel = view - (thumb.bottom - thumb.top);
    if (travel <= 0) return;
    const int maxScroll = contentHeight_ - (clip_.bottom - clip_.top);
    const int target = dragStartScroll_ +
                       (y - dragStartY_) * maxScroll / travel;
    ScrollBy(target - scrollY_);
    return;
  }
  SettingsSection::MouseMove(x, y);
}

void IsolationSection::MouseUp(int x, int y) {
  if (dragging_) {
    dragging_ = false;
    RepaintContent();
    return;
  }
  SettingsSection::MouseUp(x, y);
}

void IsolationSection::OnClick(int hitId) {
  const int index = hitId - kHitBase;
  if (index < 0 || index >= static_cast<int>(actions_.size())) return;
  // Copy: the action may open a dialog and the page is rebuilt afterwards.
  const Action action = actions_[static_cast<size_t>(index)];
  switch (action.type) {
    case Type::kNewContainer: NewContainer(); break;
    case Type::kRename:       Rename(action.id); break;
    case Type::kClearAll:     ClearCookies(action.id, L""); break;
    case Type::kDeleteAll:    DeleteData(action.id, L""); break;
    case Type::kRemoveAll:    RemoveContainer(action.id); break;
    case Type::kAddSite:      AddSite(action.id); break;
    case Type::kOpenSite:     OpenSite(action.id, action.host); break;
    case Type::kClearSite:    ClearCookies(action.id, action.host); break;
    case Type::kMoveSite:     MoveSite(action.id, action.host); break;
    case Type::kDeleteSite:   DeleteData(action.id, action.host); break;
    case Type::kRemoveSite:   RemoveSite(action.id, action.host); break;
  }
}

// ---------------------------------------------------------------------------
// What the buttons do
// ---------------------------------------------------------------------------

void IsolationSection::Changed() {
  const IsolationHooks& hooks = GetIsolationHooks();
  if (hooks.changed) hooks.changed();
  Rebuild();
}

void IsolationSection::NewContainer() {
  std::wstring name;
  if (!PromptForName(host_->window(), L"New isolated container",
                     L"Name this container (for example Work or Personal)", L"",
                     Theme::Accent(), &name, 40, L"Create")) {
    return;
  }
  const IsolatedContainer created = IsolatedContainers::Get().Create(name);
  if (created.id.empty()) {
    Flash(L"Could not create the container.");
    return;
  }
  Flash(L"Created " + Quote(created.name) + L". Add websites to it below.");
  Changed();
}

void IsolationSection::Rename(const std::string& id) {
  IsolatedContainers& store = IsolatedContainers::Get();
  const IsolatedContainer* container = store.Find(id);
  if (!container) return;
  std::wstring name;
  if (!PromptForName(host_->window(), L"Rename container",
                     L"New name for this container", container->name,
                     Theme::Accent(), &name)) {
    return;
  }
  if (store.Rename(id, name)) {
    Flash(L"Renamed to " + Quote(store.Find(id)->name) + L".");
    Changed();
  } else {
    Flash(L"Could not rename the container.");
  }
}

void IsolationSection::AddSite(const std::string& id) {
  IsolatedContainers& store = IsolatedContainers::Get();
  const IsolatedContainer* container = store.Find(id);
  if (!container) return;
  std::wstring text;
  if (!PromptForName(host_->window(), L"Add website",
                     L"Website address (for example instagram.com)", L"",
                     Theme::Accent(), &text, 200, L"Add")) {
    return;
  }
  const std::wstring host = IsolatedContainers::HostFromUserText(text);
  if (host.empty()) {
    Flash(L"That is not a website address.");
    return;
  }
  if (container->HasSite(host)) {
    Flash(host + L" is already in " + Quote(container->name) + L".");
    return;
  }
  const std::wstring name = container->name;
  if (!store.AddSite(id, host)) {
    Flash(L"Could not add the website (the container may be full).");
    return;
  }
  Flash(L"Added " + host + L" to " + Quote(name) + L".");
  Changed();
}

void IsolationSection::OpenSite(const std::string& id,
                                const std::wstring& host) {
  const IsolationHooks& hooks = GetIsolationHooks();
  if (hooks.openSite) hooks.openSite(id, host);
}

void IsolationSection::ClearCookies(const std::string& id,
                                    const std::wstring& host) {
  const IsolatedContainer* container = IsolatedContainers::Get().Find(id);
  if (!container) return;
  const std::wstring what = host.empty() ? Quote(container->name) : host;
  const std::wstring message =
      host.empty()
          ? L"Delete all cookies in " + what +
                L"? You will be signed out of every website in it."
          : L"Delete the cookies of " + what + L" in " +
                Quote(container->name) + L"? You will be signed out of it.";
  if (MessageBoxW(host_->window(), message.c_str(), L"Clear cookies",
                  MB_OKCANCEL | MB_ICONQUESTION) != IDOK) {
    return;
  }
  ClearContainerCookies(id, host, [this, what](bool ok, int removed) {
    Flash(ok ? (removed > 0 ? Plural(static_cast<size_t>(removed), L"cookie",
                                     L"cookies") +
                                  L" cleared for " + what +
                                  L". Reload open tabs to see it."
                            : L"There were no cookies to clear for " + what +
                                  L".")
             : L"Could not clear the cookies.");
  });
}

// One dialog for both the whole container (host empty) and a single website:
// the user ticks exactly what is deleted; everything unticked is kept.
void IsolationSection::DeleteData(const std::string& id,
                                  const std::wstring& host) {
  IsolatedContainers& store = IsolatedContainers::Get();
  const IsolatedContainer* container = store.Find(id);
  if (!container) return;
  const std::wstring name = container->name;
  const std::wstring scope = Wide(id);
  const int logins = PasswordStore::Get().CountForHost(scope, host);

  DialogSpec spec;
  spec.title = L"Delete";
  spec.message = host.empty() ? L"Delete data from " + Quote(name) + L"?"
                              : L"Delete data of " + host + L" in " +
                                    Quote(name) + L"?";
  spec.hint = L"Only the ticked items are deleted. Everything else is kept. "
              L"To delete the container and all of its data in one go, use "
              L"Remove.";
  spec.checkHeading = L"What should be deleted?";
  DialogCheck cookies;
  cookies.label = L"Cookies and sign-ins";
  cookies.detail = L"You will be signed out.";
  cookies.checked = true;
  DialogCheck passwords;
  passwords.label = L"Saved passwords";
  passwords.detail = Plural(static_cast<size_t>(logins), L"saved login",
                            L"saved logins");
  passwords.checked = true;
  DialogCheck websites;
  websites.label = host.empty() ? L"The websites in this container"
                                : L"The website itself";
  websites.detail = host.empty()
                        ? L"They are taken out of the list; the container stays."
                        : L"It is taken out of this container's list.";
  websites.checked = false;
  spec.checks = {cookies, passwords, websites};
  spec.okLabel = L"Delete";
  spec.dangerous = true;
  spec.requireCheck = true;
  if (!ShowThemedDialog(host_->window(), Theme::Accent(), &spec)) return;

  const bool doCookies = spec.checks[0].checked;
  const bool doPasswords = spec.checks[1].checked;
  const bool doWebsites = spec.checks[2].checked;

  std::wstring summary;
  if (doPasswords) {
    const int removed = PasswordStore::Get().RemoveForHost(scope, host);
    summary += Plural(static_cast<size_t>(removed), L"saved login",
                      L"saved logins") + L" deleted. ";
  }
  if (doWebsites) {
    if (host.empty()) {
      const std::vector<std::wstring> sites = container->sites;  // copy
      for (const std::wstring& site : sites) store.RemoveSite(id, site);
      summary += Plural(sites.size(), L"website", L"websites") +
                 L" removed from the list. ";
    } else {
      store.RemoveSite(id, host);
      summary += host + L" removed from the list. ";
    }
  }
  Changed();
  if (!doCookies) {
    Flash(summary.empty() ? L"Nothing was deleted." : summary);
    return;
  }
  ClearContainerCookies(id, host, [this, summary](bool ok, int removed) {
    Flash(summary +
          (ok ? Plural(static_cast<size_t>(removed), L"cookie", L"cookies") +
                    L" deleted."
              : L"Could not clear the cookies."));
  });
}

void IsolationSection::RemoveContainer(const std::string& id) {
  IsolatedContainers& store = IsolatedContainers::Get();
  const IsolatedContainer* container = store.Find(id);
  if (!container) return;
  const std::wstring name = container->name;
  const std::wstring message =
      L"Remove " + Quote(name) + L"?\n\n"
      L"This permanently deletes the container with its " +
      Plural(container->sites.size(), L"website", L"websites") +
      L", every cookie and all site data, and the passwords saved in it. "
      L"Its open tabs are closed. Your normal tabs are not affected.";
  if (MessageBoxW(host_->window(), message.c_str(), L"Remove container",
                  MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
    return;
  }
  // Close the container's tabs first so nothing keeps its files open.
  const IsolationHooks& hooks = GetIsolationHooks();
  if (hooks.closeTabs) hooks.closeTabs(id);
  PasswordStore::Get().RemoveForHost(Wide(id), L"");
  store.Remove(id);
  ReleaseIsolatedContext(id);
  Flash(Quote(name) + L" removed.");
  Changed();
}

void IsolationSection::RemoveSite(const std::string& id,
                                  const std::wstring& host) {
  IsolatedContainers& store = IsolatedContainers::Get();
  const IsolatedContainer* container = store.Find(id);
  if (!container) return;
  const std::wstring name = container->name;
  const std::wstring message =
      L"Remove " + host + L" from " + Quote(name) + L"?\n\n"
      L"Its cookies and saved passwords in this container are deleted too, "
      L"and the website is taken out of the list.";
  if (MessageBoxW(host_->window(), message.c_str(), L"Remove website",
                  MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
    return;
  }
  PasswordStore::Get().RemoveForHost(Wide(id), host);
  store.RemoveSite(id, host);
  Changed();
  ClearContainerCookies(id, host, [this, host, name](bool ok, int) {
    Flash(ok ? host + L" removed from " + Quote(name) + L"."
             : host + L" removed, but its cookies could not be cleared.");
  });
}

void IsolationSection::MoveSite(const std::string& id,
                                const std::wstring& host) {
  IsolatedContainers& store = IsolatedContainers::Get();
  const IsolatedContainer* source = store.Find(id);
  if (!source) return;
  const std::wstring sourceName = source->name;
  const std::wstring sourceScope = Wide(id);

  // Destinations: every other container, then "a new container".
  std::vector<std::string> targets;
  DialogSpec spec;
  for (const IsolatedContainer& other : store.All()) {
    if (other.id == id) continue;
    targets.push_back(other.id);
    spec.choices.push_back(other.name);
  }
  spec.choices.push_back(L"A new isolated container\u2026");
  spec.choice = 0;

  spec.title = L"Move";
  spec.message = L"Move " + host + L" from " + Quote(sourceName) + L" to:";
  spec.hint = L"Only the ticked items move. Anything left unticked stays in " +
              Quote(sourceName) + L".";
  spec.checkHeading = L"What should move?";
  DialogCheck website;
  website.label = L"The website";
  website.detail = L"Unticked: it is added to the new container and also stays here.";
  website.checked = true;
  DialogCheck cookies;
  cookies.label = L"Cookies and sign-ins";
  cookies.detail = L"The account stays signed in after the move.";
  cookies.checked = true;
  DialogCheck passwords;
  passwords.label = L"Saved passwords";
  passwords.detail = Plural(
      static_cast<size_t>(PasswordStore::Get().CountForHost(sourceScope, host)),
      L"saved login", L"saved logins");
  passwords.checked = true;
  spec.checks = {website, cookies, passwords};
  spec.okLabel = L"Move";
  spec.requireCheck = true;
  if (!ShowThemedDialog(host_->window(), Theme::Accent(), &spec)) return;

  std::string targetId;
  if (spec.choice >= 0 && spec.choice < static_cast<int>(targets.size())) {
    targetId = targets[static_cast<size_t>(spec.choice)];
  } else {
    std::wstring name;
    if (!PromptForName(host_->window(), L"New isolated container",
                       L"Name the new container", L"", Theme::Accent(), &name,
                       40, L"Create")) {
      return;
    }
    const IsolatedContainer created = store.Create(name);
    if (created.id.empty()) {
      Flash(L"Could not create the container.");
      return;
    }
    targetId = created.id;
  }
  const IsolatedContainer* target = store.Find(targetId);
  if (!target || !store.Find(id)) return;
  const std::wstring targetName = target->name;

  const bool moveWebsite = spec.checks[0].checked;
  const bool moveCookies = spec.checks[1].checked;
  const bool movePasswords = spec.checks[2].checked;

  // The destination always gets the website, so what moved is never orphaned;
  // the source only loses it when "The website" was ticked.
  if (!store.MoveSite(id, targetId, host, /*keepInSource=*/!moveWebsite)) {
    Flash(L"Could not move the website.");
    Changed();
    return;
  }
  std::wstring summary = host + L" moved to " + Quote(targetName) + L". ";
  if (movePasswords) {
    const int moved = PasswordStore::Get().MoveToScope(sourceScope,
                                                       Wide(targetId), host);
    summary += Plural(static_cast<size_t>(moved), L"saved login",
                      L"saved logins") + L" moved. ";
  }
  Changed();
  if (!moveCookies) {
    Flash(summary);
    return;
  }
  TransferContainerCookies(
      id, targetId, host, /*removeFromSource=*/true,
      [this, summary](bool ok, int moved) {
        Flash(summary +
              (ok ? Plural(static_cast<size_t>(moved), L"cookie", L"cookies") +
                        L" moved."
                  : L"Cookies could not be moved."));
      });
}

}  // namespace vibrium
