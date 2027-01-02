#include "settings/settings_isolation.h"
#include "../smooth_gdi.h"

#include <algorithm>
#include <commdlg.h>

#include "icon_util.h"
#include "isolated_contexts.h"
#include "isolation_hooks.h"
#include "name_prompt.h"
#include "passwords.h"
#include "picture_cache.h"
#include "theme.h"
#include "themed_dialog.h"

namespace vibrium {

using namespace settings;

namespace {

constexpr int kTile = 176;          // containers and websites are squares
constexpr int kTileGap = 18;
constexpr int kToolbarButton = 38;  // icon buttons above the grid
constexpr int kToolbarGap = 8;
constexpr int kTileButton = 28;     // icon buttons inside a website tile
constexpr int kTileButtonGap = 6;
constexpr int kCookieRowHeight = 60;
constexpr int kBottomReserve = 36;  // room for the Flash() footer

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

void IsolationSection::OnShow(bool /*page_opened*/) {
  view_ = View::kContainers;
  openId_.clear();
  openHost_.clear();
  ++cookieGeneration_;
  scrollY_ = 0;
  Rebuild();
}

void IsolationSection::OnTick() {
  // Containers can also change from the three-dots menu while this page is
  // open: notice that without repainting every tick.
  if (Signature() != signature_) Rebuild();
  if (FaviconCache::Get().TakeUpdated()) RepaintContent();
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
                             const std::string& id, const std::wstring& host,
                             const std::wstring& tip, int index) {
  RECT visible{};
  if (!IntersectRect(&visible, &rect, &clip_)) return 0;
  Action action;
  action.type = type;
  action.id = id;
  action.host = host;
  action.index = index;
  action.tip = tip;
  actions_.push_back(std::move(action));
  const int hit = kHitBase + static_cast<int>(actions_.size()) - 1;
  hits_.Add(visible, hit);
  return hit;
}

IsolationSection::IconButton IsolationSection::MakeIcon(
    const RECT& rect, Icon icon, Type type, const std::string& id,
    const std::wstring& host, const std::wstring& tip, bool danger,
    int index) {
  IconButton button;
  button.rect = rect;
  button.icon = icon;
  button.danger = danger;
  button.hit = AddHit(rect, type, id, host, tip, index);
  return button;
}

// ---------------------------------------------------------------------------
// Navigation
// ---------------------------------------------------------------------------

void IsolationSection::ShowContainers() {
  view_ = View::kContainers;
  openId_.clear();
  openHost_.clear();
  ++cookieGeneration_;
  scrollY_ = 0;
  Rebuild();
}

void IsolationSection::ShowContainer(const std::string& id) {
  if (const IsolatedContainer* container = IsolatedContainers::Get().Find(id)) {
    FaviconCache::Get().Request(container->sites);  // missing or >24 h old
  }
  view_ = View::kContainer;
  openId_ = id;
  openHost_.clear();
  ++cookieGeneration_;
  scrollY_ = 0;
  Rebuild();
}

void IsolationSection::ShowCookies(const std::string& id,
                                   const std::wstring& host) {
  view_ = View::kCookies;
  openId_ = id;
  openHost_ = host;
  cookies_.clear();
  scrollY_ = 0;
  LoadCookies();
  Rebuild();
}

void IsolationSection::GoBack() {
  if (view_ == View::kCookies) {
    ShowContainer(openId_);
  } else if (view_ == View::kContainer) {
    ShowContainers();
  }
}

void IsolationSection::LoadCookies() {
  cookiesLoading_ = cookies_.empty();
  cookiesFailed_ = false;
  const int generation = ++cookieGeneration_;
  ListContainerCookies(
      openId_, openHost_,
      [this, generation](bool ok, std::vector<ContainerCookie> list) {
        if (generation != cookieGeneration_ || view_ != View::kCookies) return;
        cookiesLoading_ = false;
        cookiesFailed_ = !ok;
        cookies_.clear();
        for (ContainerCookie& c : list) {
          CookieRow row;
          row.name = std::move(c.name);
          row.domain = std::move(c.domain);
          row.path = std::move(c.path);
          row.secure = c.secure;
          row.httpOnly = c.httpOnly;
          row.session = c.session;
          cookies_.push_back(std::move(row));
        }
        std::sort(cookies_.begin(), cookies_.end(),
                  [](const CookieRow& a, const CookieRow& b) {
                    if (a.domain != b.domain) return a.domain < b.domain;
                    return a.name < b.name;
                  });
        Compute();
        RepaintContent();
      });
}

void IsolationSection::DeleteCookie(int index) {
  if (index < 0 || index >= static_cast<int>(cookies_.size())) return;
  const CookieRow& row = cookies_[static_cast<size_t>(index)];
  ContainerCookie cookie;
  cookie.name = row.name;
  cookie.domain = row.domain;
  cookie.path = row.path;
  const int generation = cookieGeneration_;
  DeleteContainerCookie(openId_, cookie, [this, generation](bool ok) {
    if (generation != cookieGeneration_ || view_ != View::kCookies) return;
    Flash(ok ? L"Cookie deleted. Reload open tabs to see it."
             : L"Could not delete the cookie.");
    LoadCookies();
  });
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------

// Lays the current view out for the current scroll position and registers the
// hit areas of whatever is visible. Cheap enough to run on every scroll step.
void IsolationSection::Compute() {
  if (!host_ || width_ <= 0) return;
  hits_.Clear();
  actions_.clear();
  items_.clear();
  backButton_ = IconButton{};

  IsolatedContainers& store = IsolatedContainers::Get();
  const IsolatedContainer* open = nullptr;
  if (view_ != View::kContainers) {
    open = store.Find(openId_);
    if (!open) {  // the container was removed
      view_ = View::kContainers;
      openId_.clear();
      openHost_.clear();
      ++cookieGeneration_;
    }
  }

  const PageFrame frame = MakePageFrame(width_);
  clip_ = RECT{0, kTop, width_, std::max(kTop + 1, height_ - kBottomReserve)};
  const int left = frame.cx;
  const int right = frame.right;
  const int cols = std::max(1, (frame.cw + kTileGap) / (kTile + kTileGap));
  PasswordStore& passwords = PasswordStore::Get();

  int y = kTop - scrollY_;

  // Places tile number `n` of a grid that starts at `gridTop`.
  auto tileRect = [&](int gridTop, int n) {
    const int col = n % cols;
    const int row = n / cols;
    const int x = left + col * (kTile + kTileGap);
    const int top = gridTop + row * (kTile + kTileGap);
    return RECT{x, top, x + kTile, top + kTile};
  };
  auto gridBottom = [&](int gridTop, int count) {
    const int rows = (count + cols - 1) / cols;
    return gridTop + rows * (kTile + kTileGap);
  };
  auto message = [&](const std::wstring& title, const std::wstring& sub) {
    Item item;
    item.kind = ItemKind::kMessage;
    item.rect = RECT{left, y, right, y + 110};
    item.title = title;
    item.sub = sub;
    items_.push_back(std::move(item));
    y += 110 + kTileGap;
  };

  if (view_ == View::kContainers) {
    titleText_ = L"Isolation";
    subtitleText_ =
        L"Keep websites and accounts apart. Click a container to open it.";
    const std::vector<IsolatedContainer>& containers = store.All();
    int n = 0;
    for (const IsolatedContainer& container : containers) {
      Item item;
      item.kind = ItemKind::kContainerTile;
      item.rect = tileRect(y, n++);
      item.title = container.name;
      item.id = container.id;
      const int logins =
          passwords.CountForHost(Wide(container.id), std::wstring());
      item.sub = Plural(container.sites.size(), L"website", L"websites") +
                 L"\n" +
                 Plural(static_cast<size_t>(logins), L"saved login",
                        L"saved logins");
      int r = 0, g = 0, b = 0;
      IsolatedContainers::ColorRgb(container.colorIndex, &r, &g, &b);
      item.color = RGB(r, g, b);
      const RECT editRect{item.rect.right - 8 - kTileButton, item.rect.top + 8,
                          item.rect.right - 8, item.rect.top + 8 + kTileButton};
      item.icons.push_back(MakeIcon(editRect, Icon::kRename,
                                    Type::kEditContainer, container.id, L"",
                                    L"Edit name and picture"));
      item.hit = AddHit(item.rect, Type::kOpenContainer, container.id, L"");
      items_.push_back(std::move(item));
    }
    Item add;
    add.kind = ItemKind::kNewContainerTile;
    add.rect = tileRect(y, n++);
    add.title = L"New container";
    add.hit = AddHit(add.rect, Type::kNewContainer, "", L"");
    items_.push_back(std::move(add));
    y = gridBottom(y, n);
  } else {
    const std::string& id = open->id;
    int r = 0, g = 0, b = 0;
    IsolatedContainers::ColorRgb(open->colorIndex, &r, &g, &b);
    const COLORREF color = RGB(r, g, b);
    titleText_ = L"Isolation:" + open->name;

    // Toolbar: back on the left, the actions next to it.
    int x = left;
    auto toolbar = [&](Icon icon, Type type, const std::wstring& host,
                       const std::wstring& tip, bool danger = false) {
      return MakeIcon(RECT{x, y, x + kToolbarButton, y + kToolbarButton},
                      icon, type, id, host, tip, danger);
    };
    backButton_ = toolbar(Icon::kBack, Type::kBack, L"", L"Back");
    x += kToolbarButton + kToolbarGap * 3;

    if (view_ == View::kContainer) {
      subtitleText_ =
          Plural(open->sites.size(), L"website", L"websites") + L"  \u00B7  " +
          Plural(static_cast<size_t>(
                     passwords.CountForHost(Wide(id), std::wstring())),
                 L"saved login", L"saved logins") +
          L".  Click a website to open it in this container.";
      Item bar;
      bar.kind = ItemKind::kMessage;  // icon strip only, nothing else drawn
      bar.rect = RECT{left, y, right, y + kToolbarButton};
      auto push = [&](Icon icon, Type type, const std::wstring& tip,
                      bool danger = false) {
        bar.icons.push_back(toolbar(icon, type, L"", tip, danger));
        x += kToolbarButton + kToolbarGap;
      };
      push(Icon::kRename, Type::kRename, L"Rename container");
      push(Icon::kProfile, Type::kChangePicture, L"Change picture");
      push(Icon::kClear, Type::kClearAll, L"Clear all cookies");
      push(Icon::kTrash, Type::kDeleteAll, L"Delete data\u2026");
      push(Icon::kRemove, Type::kRemoveAll, L"Remove container", true);
      items_.push_back(std::move(bar));
      y += kToolbarButton + kTileGap;

      int n = 0;
      for (const std::wstring& host : open->sites) {
        Item item;
        item.kind = ItemKind::kSiteTile;
        item.rect = tileRect(y, n++);
        item.title = host;
        item.color = color;
        // Icons first: the hit map gives the first match, so they win over
        // the tile body registered below.
        const int rowWidth = 5 * kTileButton + 4 * kTileButtonGap;
        int bx = item.rect.left + (kTile - rowWidth) / 2;
        const int by = item.rect.bottom - kTileButton - 12;
        auto tileIcon = [&](Icon icon, Type type, const std::wstring& tip,
                            bool danger = false) {
          item.icons.push_back(MakeIcon(
              RECT{bx, by, bx + kTileButton, by + kTileButton}, icon, type,
              id, host, tip, danger));
          bx += kTileButton + kTileButtonGap;
        };
        tileIcon(Icon::kCookies, Type::kViewCookies, L"View cookies");
        tileIcon(Icon::kClear, Type::kClearSite, L"Clear cookies");
        tileIcon(Icon::kMove, Type::kMoveSite, L"Move\u2026");
        tileIcon(Icon::kTrash, Type::kDeleteSite, L"Delete data\u2026");
        tileIcon(Icon::kRemove, Type::kRemoveSite, L"Remove website", true);
        item.hit = AddHit(item.rect, Type::kOpenSite, id, host, L"Open");
        items_.push_back(std::move(item));
      }
      Item add;
      add.kind = ItemKind::kAddSiteTile;
      add.rect = tileRect(y, n++);
      add.title = L"Add website";
      add.hit = AddHit(add.rect, Type::kAddSite, id, L"");
      items_.push_back(std::move(add));
      y = gridBottom(y, n);
    } else {  // View::kCookies
      subtitleText_ = openHost_ + L" in " + Quote(open->name) +
                      L".  Values are not shown.";
      Item bar;
      bar.kind = ItemKind::kMessage;
      bar.rect = RECT{left, y, right, y + kToolbarButton};
      bar.icons.push_back(toolbar(Icon::kClear, Type::kClearSite, openHost_,
                                  L"Clear all cookies of this website"));
      items_.push_back(std::move(bar));
      y += kToolbarButton + kTileGap;

      if (cookiesLoading_) {
        message(L"Loading cookies\u2026", L"");
      } else if (cookiesFailed_) {
        message(L"Could not read the cookies",
                L"This container's storage could not be opened.");
      } else if (cookies_.empty()) {
        message(L"No cookies",
                L"This website has not stored any cookies in this container.");
      } else {
        for (size_t i = 0; i < cookies_.size(); ++i) {
          const CookieRow& cookie = cookies_[i];
          Item item;
          item.kind = ItemKind::kCookieRow;
          item.rect = RECT{left, y, right, y + kCookieRowHeight - 8};
          item.title = cookie.name;
          item.sub = cookie.domain + cookie.path + L"   \u00B7   " +
                     (cookie.session ? L"Session" : L"Persistent") +
                     (cookie.secure ? L"   \u00B7   Secure" : L"") +
                     (cookie.httpOnly ? L"   \u00B7   HttpOnly" : L"");
          const int top = item.rect.top +
                          (item.rect.bottom - item.rect.top - kToolbarButton) / 2;
          item.icons.push_back(MakeIcon(
              RECT{item.rect.right - 14 - kToolbarButton, top,
                   item.rect.right - 14, top + kToolbarButton},
              Icon::kTrash, Type::kDeleteCookie, id, openHost_,
              L"Delete cookie", true, static_cast<int>(i)));
          items_.push_back(std::move(item));
          y += kCookieRowHeight;
        }
      }
    }
  }

  contentHeight_ = (y + scrollY_) - kTop;
  const int view = clip_.bottom - clip_.top;
  const int maxScroll = std::max(0, contentHeight_ - view);
  if (scrollY_ > maxScroll) {  // content shrank
    scrollY_ = maxScroll;
    Compute();
  }
}

// ---------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------

namespace {

// Icons that have a file in icons\ ; null = drawn by DrawGlyph.
const wchar_t* IconFile(int icon) {
  switch (icon) {
    case 0: return L"backward.png";  // kBack
    case 1: return L"pencil.png";    // kRename
    case 2: return L"cookies.png";   // kCookies
    case 3: return L"refresh.png";   // kClear
    case 4: return L"forward.png";   // kMove
    case 5: return L"delete.png";    // kTrash
    case 8: return L"profile.png";   // kProfile
    default: return nullptr;         // kRemove, kPlus
  }
}

void DrawGlyph(HDC hdc, int icon, int cx, int cy, int size, COLORREF color) {
  HPEN pen = CreatePen(PS_SOLID, 2, color);
  HGDIOBJ old = SelectObject(hdc, pen);
  const int h = size / 2;
  switch (icon) {
    case 5: {  // trash can
      MoveToEx(hdc, cx - h, cy - h + 3, nullptr);
      vibrium::SmoothLineTo(hdc, cx + h + 1, cy - h + 3);          // lid
      MoveToEx(hdc, cx - 2, cy - h + 3, nullptr);
      vibrium::SmoothLineTo(hdc, cx - 2, cy - h);
      vibrium::SmoothLineTo(hdc, cx + 3, cy - h);
      vibrium::SmoothLineTo(hdc, cx + 3, cy - h + 3);              // handle
      MoveToEx(hdc, cx - h + 2, cy - h + 5, nullptr);
      vibrium::SmoothLineTo(hdc, cx - h + 3, cy + h);
      vibrium::SmoothLineTo(hdc, cx + h - 2, cy + h);
      vibrium::SmoothLineTo(hdc, cx + h - 1, cy - h + 5);          // body
      break;
    }
    case 6: {  // cross
      MoveToEx(hdc, cx - h + 2, cy - h + 2, nullptr);
      vibrium::SmoothLineTo(hdc, cx + h - 1, cy + h - 1);
      MoveToEx(hdc, cx + h - 2, cy - h + 2, nullptr);
      vibrium::SmoothLineTo(hdc, cx - h + 1, cy + h - 1);
      break;
    }
    default: {  // plus
      MoveToEx(hdc, cx - h, cy, nullptr);
      vibrium::SmoothLineTo(hdc, cx + h + 1, cy);
      MoveToEx(hdc, cx, cy - h, nullptr);
      vibrium::SmoothLineTo(hdc, cx, cy + h + 1);
      break;
    }
  }
  SelectObject(hdc, old);
  DeleteObject(pen);
}

void DrawIconShape(HDC hdc, int icon, const RECT& rect, int size,
                   COLORREF color) {
  const int cx = (rect.left + rect.right) / 2;
  const int cy = (rect.top + rect.bottom) / 2;
  const wchar_t* file = IconFile(icon);
  if (file && DrawTintedIcon(hdc, file, color, cx, cy, size)) return;
  DrawGlyph(hdc, (icon == 5 || icon == 6) ? icon : 7, cx, cy, size, color);
}

}  // namespace

void IsolationSection::Paint(HDC hdc) {
  const SettingsFonts& f = fonts();
  const PageFrame frame = MakePageFrame(width_);
  DrawLabel(hdc, titleText_, frame.title, f.title, kText,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS |
                DT_NOPREFIX);
  DrawLabel(hdc, subtitleText_, frame.subtitle, f.ui, kMuted,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS |
                DT_NOPREFIX);

  const int saved = SaveDC(hdc);
  IntersectClipRect(hdc, clip_.left, clip_.top, clip_.right, clip_.bottom);

  auto drawIcons = [&](const std::vector<IconButton>& icons, int size) {
    for (const IconButton& b : icons) {
      const bool hover = b.hit != 0 && hoverId_ == b.hit;
      if (hover) {
        FillRound(hdc, b.rect, 8, b.danger ? Theme::Mix(kBad, kPanel3, 40)
                                           : kSoftStrong);
      }
      const COLORREF color =
          b.danger ? kBad : (hover ? Theme::Accent() : kMuted);
      DrawIconShape(hdc, static_cast<int>(b.icon), b.rect, size, color);
    }
  };

  if (backButton_.rect.right > backButton_.rect.left) {
    drawIcons({backButton_}, 20);
  }

  for (const Item& item : items_) {
    if (item.rect.bottom < clip_.top || item.rect.top > clip_.bottom) continue;
    const bool hover = item.hit != 0 && hoverId_ == item.hit;
    const RECT& r = item.rect;
    const int cx = (r.left + r.right) / 2;
    const COLORREF border = hover ? Theme::Accent() : kBorder;
    const COLORREF fill = hover ? kPanel2 : kPanel;

    switch (item.kind) {
      case ItemKind::kContainerTile: {
        FillRound(hdc, r, 16, fill, border);
        {
          const std::string id = item.id;
          const std::filesystem::path avatar =
              IsolatedContainers::Get().AvatarPath(id);
          if (!DrawPicture(hdc, L"av:" + Wide(id), avatar, cx, r.top + 58, 64,
                           true)) {
            DrawTintedIcon(hdc, L"isolated.png", item.color, cx, r.top + 58,
                           52);
          }
        }
        drawIcons(item.icons, 16);
        DrawLabel(hdc, item.title,
                  RECT{r.left + 12, r.top + 98, r.right - 12, r.top + 126},
                  f.brand, kText,
                  DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
        DrawLabel(hdc, item.sub,
                  RECT{r.left + 12, r.top + 128, r.right - 12, r.bottom - 10},
                  f.label, kMuted, DT_CENTER | DT_TOP | DT_NOPREFIX);
        break;
      }
      case ItemKind::kNewContainerTile:
      case ItemKind::kAddSiteTile: {
        FillRound(hdc, r, 16, hover ? kPanel2 : kBg, border);
        DrawGlyph(hdc, 7, cx, r.top + 70, 30,
                  hover ? Theme::Accent() : kMuted);
        DrawLabel(hdc, item.title,
                  RECT{r.left + 12, r.top + 104, r.right - 12, r.top + 132},
                  f.ui, hover ? kText : kMuted,
                  DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
        break;
      }
      case ItemKind::kSiteTile: {
        FillRound(hdc, r, 16, fill, border);
        // Round "favicon": the first letter of the website on its colour.
        const RECT disc{cx - 24, r.top + 18, cx + 24, r.top + 66};
        if (!FaviconCache::Get().Draw(hdc, item.title, cx, r.top + 42, 48)) {
          FillRound(hdc, disc, 48, item.color);
          std::wstring letter(1, item.title.empty() ? L'?' : item.title[0]);
          DrawLabel(hdc, ToLower(letter), disc, f.stat, RGB(255, 255, 255),
                    DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
        }
        DrawLabel(hdc, item.title,
                  RECT{r.left + 10, r.top + 74, r.right - 10, r.top + 116},
                  f.label, hover ? Theme::Accent() : kText,
                  DT_WORDBREAK | DT_CENTER | DT_VCENTER | DT_NOPREFIX |
                      DT_END_ELLIPSIS);
        drawIcons(item.icons, 16);
        break;
      }
      case ItemKind::kCookieRow: {
        FillRound(hdc, r, 12, kPanel, kBorder);
        DrawLabel(hdc, item.title,
                  RECT{r.left + 18, r.top + 8, r.right - 70, r.top + 30},
                  f.ui, kText,
                  DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
        DrawLabel(hdc, item.sub,
                  RECT{r.left + 18, r.top + 30, r.right - 70, r.bottom - 6},
                  f.label, kMuted,
                  DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
        drawIcons(item.icons, 20);
        break;
      }
      case ItemKind::kMessage: {
        if (!item.title.empty()) {
          FillRound(hdc, r, 14, kPanel, kBorder);
          DrawLabel(hdc, item.title,
                    RECT{r.left + 24, r.top + 20, r.right - 24, r.top + 48},
                    f.brand, kText, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
          DrawLabel(hdc, item.sub,
                    RECT{r.left + 24, r.top + 52, r.right - 24, r.bottom - 14},
                    f.ui, kMuted, DT_WORDBREAK | DT_LEFT | DT_TOP);
        }
        drawIcons(item.icons, 20);  // the toolbar strip
        break;
      }
    }
  }
  RestoreDC(hdc, saved);

  RECT thumb{};
  if (Thumb(&thumb)) {
    FillRound(hdc, thumb, 8, dragging_ ? Theme::Accent() : kSoftStrong);
  }

  // Tooltip of the hovered icon button.
  const int hoverIndex = hoverId_ - kHitBase;
  if (!dragging_ && hoverIndex >= 0 &&
      hoverIndex < static_cast<int>(actions_.size()) &&
      !actions_[static_cast<size_t>(hoverIndex)].tip.empty() &&
      actions_[static_cast<size_t>(hoverIndex)].type != Type::kOpenSite) {
    const std::wstring& tip = actions_[static_cast<size_t>(hoverIndex)].tip;
    const RECT target = hits_.RectOf(hoverId_);
    const int w = TextWidth(hdc, f.label, tip) + 22;
    int x = (target.left + target.right) / 2 - w / 2;
    x = std::clamp(x, 8, std::max(8, width_ - w - 8));
    int top = target.bottom + 6;
    if (top + 26 > height_ - 4) top = target.top - 32;
    const RECT box{x, top, x + w, top + 26};
    FillRound(hdc, box, 8, kPanel3, kBorderStrong);
    DrawLabel(hdc, tip, box, f.label, kText,
              DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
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
    case VK_UP:     ScrollBy(-60); return true;
    case VK_DOWN:   ScrollBy(60); return true;
    case VK_PRIOR:  ScrollBy(-page); return true;
    case VK_NEXT:   ScrollBy(page); return true;
    case VK_HOME:   ScrollBy(-contentHeight_); return true;
    case VK_END:    ScrollBy(contentHeight_); return true;
    case VK_ESCAPE:
    case VK_BACK:
      if (view_ == View::kContainers) return false;
      GoBack();
      return true;
    default:        return false;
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
  // Copy: the action may open a dialog or change view, and the page is
  // rebuilt afterwards.
  const Action action = actions_[static_cast<size_t>(index)];
  switch (action.type) {
    case Type::kOpenContainer: ShowContainer(action.id); break;
    case Type::kEditContainer: EditContainer(action.id); break;
    case Type::kChangePicture: ChoosePicture(action.id); break;
    case Type::kBack:          GoBack(); break;
    case Type::kNewContainer:  NewContainer(); break;
    case Type::kRename:        Rename(action.id); break;
    case Type::kClearAll:      ClearCookies(action.id, L""); break;
    case Type::kDeleteAll:     DeleteData(action.id, L""); break;
    case Type::kRemoveAll:     RemoveContainer(action.id); break;
    case Type::kAddSite:       AddSite(action.id); break;
    case Type::kOpenSite:      OpenSite(action.id, action.host); break;
    case Type::kViewCookies:   ShowCookies(action.id, action.host); break;
    case Type::kClearSite:     ClearCookies(action.id, action.host); break;
    case Type::kMoveSite:      MoveSite(action.id, action.host); break;
    case Type::kDeleteSite:    DeleteData(action.id, action.host); break;
    case Type::kRemoveSite:    RemoveSite(action.id, action.host); break;
    case Type::kDeleteCookie:  DeleteCookie(action.index); break;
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

void IsolationSection::EditContainer(const std::string& id) {
  const bool hasPicture = std::filesystem::exists(
      IsolatedContainers::Get().AvatarPath(id));
  DialogSpec spec;
  spec.title = L"Edit container";
  spec.message = L"What do you want to change?";
  spec.choices = {L"Rename", L"Change picture"};
  if (hasPicture) spec.choices.push_back(L"Remove picture");
  spec.okLabel = L"Continue";
  if (!ShowThemedDialog(host_->window(), Theme::Accent(), &spec)) return;
  if (spec.choice == 0) Rename(id);
  else if (spec.choice == 1) ChoosePicture(id);
  else RemovePicture(id);
}

void IsolationSection::ChoosePicture(const std::string& id) {
  IsolatedContainers& store = IsolatedContainers::Get();
  const IsolatedContainer* container = store.Find(id);
  if (!container) return;
  wchar_t file[MAX_PATH * 2]{};
  OPENFILENAMEW dialog{};
  dialog.lStructSize = sizeof(dialog);
  dialog.hwndOwner = host_->window();
  dialog.lpstrFilter =
      L"Pictures (png, jpg, bmp, gif, ico)\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.ico\0";
  dialog.lpstrFile = file;
  dialog.nMaxFile = static_cast<DWORD>(std::size(file));
  dialog.lpstrTitle = L"Choose a picture for this container";
  dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
                 OFN_EXPLORER;
  if (!GetOpenFileNameW(&dialog)) return;  // cancelled
  if (!SaveSquareAvatar(file, store.AvatarPath(id), 256)) {
    Flash(L"That file is not a picture Vibrium can read.");
    return;
  }
  ForgetPicture(L"av:" + Wide(id));
  Flash(L"Picture set for " + Quote(container->name) + L".");
  RepaintContent();
}

void IsolationSection::RemovePicture(const std::string& id) {
  std::error_code ec;
  std::filesystem::remove(IsolatedContainers::Get().AvatarPath(id), ec);
  ForgetPicture(L"av:" + Wide(id));
  Flash(L"Picture removed.");
  RepaintContent();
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
    if (view_ == View::kCookies) LoadCookies();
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