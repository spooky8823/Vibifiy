// A small modal dialog in the settings window's look: a message, an optional
// list of radio choices ("Move to ...") and an optional list of check boxes
// ("What should be deleted?"), then Cancel / OK. Used by the Isolation page for
// Delete and Move, where the user picks exactly which items are affected.
//
// Win32 only. Runs a nested message loop like MessageBox does, so the browser
// keeps working while it is open.
#ifndef VIBRIUM_THEMED_DIALOG_H_
#define VIBRIUM_THEMED_DIALOG_H_

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#include <vector>

namespace vibrium {

struct DialogCheck {
  std::wstring label;
  std::wstring detail;   // optional second line, muted
  bool checked = false;  // in: initial state, out: what the user chose
  bool enabled = true;   // a disabled check keeps its state and cannot change
};

struct DialogSpec {
  std::wstring title;    // window caption
  std::wstring message;  // main text (wraps)
  std::wstring hint;     // optional muted text under the message (wraps)

  std::wstring choiceHeading;           // shown above the radio list
  std::vector<std::wstring> choices;    // radio list; empty = none
  int choice = 0;                       // in: initial, out: chosen index

  std::wstring checkHeading;            // shown above the check boxes
  std::vector<DialogCheck> checks;      // empty = none

  std::wstring okLabel = L"OK";
  bool dangerous = false;       // OK is drawn in red
  bool requireCheck = false;    // OK stays disabled until a box is checked
};

// Shows the dialog over `owner` (the owner is disabled meanwhile). Returns true
// when the user pressed OK; spec->choice and spec->checks[i].checked then hold
// the answers. Returns false on Cancel, Esc or the close button.
bool ShowThemedDialog(HWND owner, COLORREF accent, DialogSpec* spec);

}  // namespace vibrium

#endif  // VIBRIUM_THEMED_DIALOG_H_
