#pragma once

#include "terminal_session.hpp"

namespace terminal::input {

VTermModifier modifiers();
void keyboard(TerminalSession &session);

} // namespace terminal::input
