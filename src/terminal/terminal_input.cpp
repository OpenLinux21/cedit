#include "terminal_input.hpp"

#include <FL/Fl.H>
#include <FL/fl_utf8.h>

namespace terminal::input {
namespace {

VTermKey terminalKey(int key) {
  switch (key) {
    case FL_Enter: return VTERM_KEY_ENTER;
    case FL_Tab: return VTERM_KEY_TAB;
    case FL_BackSpace: return VTERM_KEY_BACKSPACE;
    case FL_Escape: return VTERM_KEY_ESCAPE;
    case FL_Up: return VTERM_KEY_UP;
    case FL_Down: return VTERM_KEY_DOWN;
    case FL_Left: return VTERM_KEY_LEFT;
    case FL_Right: return VTERM_KEY_RIGHT;
    case FL_Insert: return VTERM_KEY_INS;
    case FL_Delete: return VTERM_KEY_DEL;
    case FL_Home: return VTERM_KEY_HOME;
    case FL_End: return VTERM_KEY_END;
    case FL_Page_Up: return VTERM_KEY_PAGEUP;
    case FL_Page_Down: return VTERM_KEY_PAGEDOWN;
    case FL_KP_Enter: return VTERM_KEY_KP_ENTER;
    case FL_KP + '*': return VTERM_KEY_KP_MULT;
    case FL_KP + '+': return VTERM_KEY_KP_PLUS;
    case FL_KP + ',': return VTERM_KEY_KP_COMMA;
    case FL_KP + '-': return VTERM_KEY_KP_MINUS;
    case FL_KP + '.': return VTERM_KEY_KP_PERIOD;
    case FL_KP + '/': return VTERM_KEY_KP_DIVIDE;
    case FL_KP + '=': return VTERM_KEY_KP_EQUAL;
    default: break;
  }
  if (key > FL_F && key <= FL_F + 12) return static_cast<VTermKey>(VTERM_KEY_FUNCTION(key - FL_F));
  if (key >= FL_KP + '0' && key <= FL_KP + '9')
    return static_cast<VTermKey>(VTERM_KEY_KP_0 + key - FL_KP - '0');
  return VTERM_KEY_NONE;
}

} // namespace

VTermModifier modifiers() {
  return static_cast<VTermModifier>((Fl::event_shift() ? VTERM_MOD_SHIFT : 0) |
                                   (Fl::event_alt() ? VTERM_MOD_ALT : 0) |
                                   (Fl::event_ctrl() ? VTERM_MOD_CTRL : 0));
}

void keyboard(TerminalSession &session) {
  const auto mods = modifiers();
  const auto key = Fl::event_key();
  const auto special = terminalKey(key);
  if (special != VTERM_KEY_NONE) {
    session.key(special, mods);
    return;
  }
  const auto *text = Fl::event_text();
  const auto *end = text + Fl::event_length();
  if (Fl::event_ctrl() && key >= 0x20 && key < 0x7f) {
    // FLTK may supply a pretranslated C0 byte. Use the printable key so
    // libvterm can distinguish Ctrl+letter from modified special keys.
    const auto printable = text < end && *text >= 0x20 && *text < 0x7f ? *text : key;
    session.character(printable, mods);
    return;
  }
  int replaced = 0;
  if (!Fl::event_alt() && !Fl::compose(replaced)) return;
  if (Fl::compose_state != 0) return; // still composing; wait for committed text
  for (auto *next = text; next < end;) {
    int count = 0;
    const auto codepoint = fl_utf8decode(next, end, &count);
    if (count <= 0) break;
    session.character(codepoint, static_cast<VTermModifier>(mods & ~VTERM_MOD_SHIFT));
    next += count;
  }
}

} // namespace terminal::input
