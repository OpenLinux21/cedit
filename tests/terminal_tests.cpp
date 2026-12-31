#include "pty_process.hpp"
#include "terminal_panel.hpp"
#include "terminal_session.hpp"
#include "widgets.hpp"

#include <FL/Fl.H>
#include <FL/Fl_Double_Window.H>
#include <chrono>
#include <csignal>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unistd.h>

namespace {
using namespace std::chrono_literals;
using namespace terminal;

void check(bool condition, const char *description) {
  if (!condition) throw std::runtime_error(description);
}

template<typename Test>
void until(Test test, const char *description) {
  const auto deadline = std::chrono::steady_clock::now() + 4s;
  while (!test()) {
    check(std::chrono::steady_clock::now() < deadline, description);
    Fl::wait(0.01);
  }
}

bool running(pid_t pid) {
  std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
  std::string line;
  std::getline(stat, line);
  const auto end = line.rfind(')');
  return end != line.npos && end + 2 < line.size() && line[end + 2] != 'Z';
}

void shell() {
  TerminalSettings settings;
  settings.shell = "/bin/bash";
  settings.arguments = {"--noprofile", "--norc", "-i"};
  settings.environment = {{"PS1", "ready> "}, {"CEDIT_TEST_TERMINAL", "inherited-test-value"},
                          {"TERM", "invalid-user-override"}};
  PtyProcess process;
  std::string output;
  int status = -1;
  check(process.start(settings, "/tmp", {37, 91}, [&output](std::string_view bytes) {
    output += bytes;
  }, [&status](int code) { status = code; }).empty(), "start Bash");
  until([&] { return output.find("ready> ") != output.npos; }, "Bash prompt");
  check(process.send("printf '\\nTEST:%s:%s:%s\\n' \"$PWD\" \"$CEDIT_TEST_TERMINAL\" \"$TERM\"; stty size\r"),
        "send Bash input");
  until([&] {
    return output.find("TEST:/tmp:inherited-test-value:xterm-256color") != output.npos &&
           output.find("37 91") != output.npos;
  }, "working directory, environment, and initial PTY size");

  output.clear();
  check(process.send("trap 'stty size' WINCH; sleep 45 & printf '\\nJOB:%s\\n' \"$!\"\r"),
        "start Bash background job");
  until([&] { return output.find("\nJOB:") != output.npos; }, "background job PID");
  const auto child = static_cast<pid_t>(std::stoi(output.substr(output.find("\nJOB:") + 5)));
  check(running(child), "Bash job running");
  process.resize({42, 105});
  until([&] { return output.find("42 105") != output.npos; }, "pty resize delivers SIGWINCH");

  check(process.send("bash -c 'printf \"\\nFOREGROUND\\n\"; exec sleep 45'\r"), "start foreground job");
  until([&] { return output.find("\nFOREGROUND\r\n") != output.npos; }, "foreground process running");
  output.clear();
  check(process.send("\x03"), "send interrupt byte");
  until([&] { return output.find("ready> ") != output.npos; }, "prompt after interrupt");
  check(process.send("\rprintf '\\nALIVE\\n'\r"), "shell still accepts input after interrupt");
  until([&] { return output.find("\nALIVE\r\n") != output.npos; }, "Ctrl+C interrupts foreground job");

  process.stop();
  until([&] { return process.finished() && !running(child); }, "reap Bash and stop background group");
  check(status == -1, "explicit close does not call an obsolete session callback");
}

void protocol() {
  TerminalSettings settings;
  settings.shell = "/bin/sh";
  settings.arguments = {"-c",
      "printf '\\033]2;Test title\\007\\033]7;file:///tmp/test%%20dir\\033\\\\'; "
      "printf '\\033[38;2;12;34;56m\\344'; sleep .04; "
      "printf '\\270\\255\\033[0m\\033]8;;https://example.org\\007link\\033]8;;\\007'; "
      "printf '\\033]8;;file:///etc/passwd\\007Z\\033]8;;\\007'; "
      "printf '\\033[?1049h\\033[Halt\\033[?25l'; "
      "stty -icanon -echo; dd bs=1 count=3 of=/dev/null status=none; "
      "printf '\\033[?1049l\\033[?25h'; exit 7"};
  TerminalSession session("/tmp", {}, [] {});
  session.resize({8, 24});
  check(session.start(settings).empty(), "start protocol fixture over a real PTY");
  session.configure(settings, 0xeeeeee, 0x000000);
  until([&] { return session.alternate && !session.cursorVisible; }, "alternate screen and cursor visibility");
  check(cellText(session.cell({0, 0}).glyph) == "a", "alternate screen data");
  check(session.title == "Test title" && session.cwd == "/tmp/test dir", "OSC title and directory");
  session.key(VTERM_KEY_UP, VTERM_MOD_NONE);
  until([&] { return session.status.has_value(); }, "child exits and is observed");
  check(session.status == 7 && !session.alternate && session.cursorVisible, "exit status and restored screen");
  const auto han = session.cell({0, 0}).glyph;
  check(cellText(han) == "中" && han.width == 2, "split multibyte CJK glyph");
  const auto rgb = session.rgb(han.fg);
  check(rgb.rgb.red == 12 && rgb.rgb.green == 34 && rgb.rgb.blue == 56, "SGR true color");
  const auto linked = session.cell({0, 2});
  check(linked.link && *linked.link == "https://example.org", "OSC 8 attaches a link to displayed cells");
  check(!session.cell({0, 6}).link, "only supported HTTP(S) links can be opened");
}

void inputModesAndHistory() {
  TerminalSettings settings;
  settings.shell = "/bin/sh";
  settings.history = 5;
  settings.arguments = {"-c",
      "stty raw -echo; printf '\\033[?1h\\033[?2004h\\033[?1000h\\033[?1006h'; "
      "bytes=$(od -A n -v -t x1 -N 27); set -- $bytes; "
      "[ \"$*\" = '1b 4f 41 1b 5b 32 30 30 7e 68 69 1b 5b 32 30 31 7e 1b 5b 3c 30 3b 31 3b 31 4d 01' ] || exit 9; "
      "i=0; while [ \"$i\" -le 50 ]; do printf '\\r\\nline-%s' \"$i\"; i=$((i + 1)); done"};
  TerminalSession session("/tmp", {}, [] {});
  session.resize({4, 90});
  check(session.start(settings).empty(), "start input protocol fixture");
  session.configure(settings, 0xffffff, 0x000000);
  until([&] { return session.mouseMode == VTERM_PROP_MOUSE_CLICK; }, "mouse mode observed");
  session.key(VTERM_KEY_UP, VTERM_MOD_NONE);          // ESC O A
  check(session.paste("hi\x1b"), "queue bracketed paste"); // ESC [200~ hi ESC [201~
  session.mouse(0, 0, 1, true, VTERM_MOD_NONE);      // ESC [<0;1;1M
  session.character('a', VTERM_MOD_CTRL);
  until([&] { return session.status.has_value(); }, "raw input fixture received expected byte count");
  check(session.status == 0, "application keys, paste, mouse and Ctrl modifier byte encoding");
  check(session.screenLine() - session.firstLine() == settings.history, "scrollback respects configured limit");
  check(cellText(session.cell({session.screenLine() + 3, 5}).glyph) == "5", "display continues after scrolling");
  session.clear();
  check(session.firstLine() == session.screenLine(), "clear also clears scrollback");
}

void widgets() {
  Fl_Window window(800, 400);
  bool empty = false;
  TerminalPanel panel([](PanelAction) {}, [&] { empty = true; }, [] { return false; });
  panel.resize(0, 0, window.w(), window.h());
  window.end();
  window.show();
  TerminalSettings settings;
  settings.shell = "/bin/sh";
  settings.arguments = {"-c", "yes terminal-output"};
  panel.configure(settings, "en_US", FL_BLACK, FL_WHITE, FL_BACKGROUND_COLOR, FL_BACKGROUND2_COLOR);
  for (int attempt = 0; attempt < 4; ++attempt) {
    check(panel.addSession("/tmp").empty(), "open terminal widget");
    check(panel.addSession("/tmp").empty(), "open second terminal widget");
    for (int frame = 0; frame < 5; ++frame) Fl::wait(0.01);
    panel.closeActive();
    for (int frame = 0; frame < 5; ++frame) Fl::wait(0.01);
    check(!panel.empty(), "closing one widget keeps the other session");
    panel.hide();
    for (int frame = 0; frame < 5; ++frame) Fl::wait(0.01);
    panel.show();
    panel.focusTerminal();
    panel.closeActive();
    until([&] { return empty && panel.empty(); }, "close final widget while output is queued");
    for (int frame = 0; frame < 5; ++frame) Fl::wait(0.01);
    empty = false;
  }
}

void terminalLayoutDamage() {
  Fl_Double_Window window(800, 400);
  window.color(FL_WHITE);
  Fl_Group transparent(0, 0, window.w(), window.h());
  transparent.box(FL_NO_BOX);
  TerminalPanel panel([](PanelAction) {}, [] {}, [] { return false; });
  panel.color(FL_DARK_BLUE);
  panel.resize(20, 20, 640, 135);
  transparent.end();
  window.end();
  window.show();
  TerminalSettings settings;
  settings.shell = "/bin/sh";
  settings.arguments = {"-c", "exit 0"};
  panel.configure(settings, "en_US", FL_WHITE, FL_BLACK, FL_GRAY, FL_DARK_BLUE);
  check(panel.addSession("/tmp").empty(), "open terminal for resize damage check");
  for (int frame = 0; frame < 15; ++frame) Fl::wait(0.01);

  const auto chrome = [&] {
    std::vector<uchar> pixels;
    for (int y : {20, 170}) {
      std::unique_ptr<Fl_RGB_Image> image(fl_capture_window(&window, 20, y, 740, 56));
      check(image && image->d() == 3, "capture terminal toolbar and tabs");
      const auto rowSize = image->data_w() * image->d();
      const auto stride = image->ld() ? image->ld() : rowSize;
      for (int row = 0; row < image->data_h(); ++row) {
        const auto *start = image->array + row * stride;
        pixels.insert(pixels.end(), start, start + rowSize);
      }
    }
    return pixels;
  };
  const auto original = chrome();
  panel.resize(100, 170, 660, 195);
  for (int frame = 0; frame < 8; ++frame) Fl::wait(0.01);
  const auto moved = chrome();
  window.redraw();
  for (int frame = 0; frame < 8; ++frame) Fl::wait(0.01);
  const auto repainted = chrome();
  check(original != repainted, "test moves the terminal toolbar and tabs");
  check(moved == repainted, "moving the terminal repaints both old and new toolbar and tab pixels");
}

class CountingPage : public Fl_Group {
public:
  using Fl_Group::Fl_Group;
  int resizes = 0;
  void resize(int x, int y, int w, int h) override {
    ++resizes;
    Fl_Group::resize(x, y, w, h);
  }
};

void documentLayout() {
  Fl_Window window(800, 400);
  Body body(0, 0, window.w(), window.h());
  body.tree = new Fl_Tree(0, 0, 1, 1);
  body.treeTitle = new Fl_Box(0, 0, 1, 1);
  body.treeNew = new Fl_Button(0, 0, 1, 1);
  body.vsplit = new Splitter(true);
  body.hsplit = new Splitter(false);
  auto *tabs = new DocumentTabs(0, 0, 1, 1, TAB_H);
  body.tabs = tabs;
  body.tabs->end();
  body.welcome = new Fl_Box(0, 0, 1, 1);
  body.header = new Fl_Button(0, 0, 1, 1);
  body.problems = new Fl_Hold_Browser(0, 0, 1, 1);
  body.problemsButton = new Fl_Button(0, 0, 1, 1);
  body.buildButton = new Fl_Button(0, 0, 1, 1);
  body.terminalButton = new Fl_Button(0, 0, 1, 1);
  body.terminalPane = new TerminalPanel([](PanelAction) {}, [] {}, [] { return false; });
  body.end();
  window.end();

  body.layout();
  check(!body.tabs->visible() && body.welcome->visible(), "empty editor shows only the welcome view");
  body.tabs->begin();
  auto *first = new Fl_Group(0, 0, 1, 1, "README.md");
  first->end();
  auto *second = new CountingPage(0, 0, 1, 1, "untitled-1");
  second->end();
  body.tabs->end();
  tabs->layoutPage(*first);
  tabs->layoutPage(*second);
  body.tabs->value(second);
  body.layout();
  check(body.tabs->visible() && !body.welcome->visible(), "welcome view cannot cover open document tabs");
  second->resizes = 0;
  body.treeW += 24;
  body.layout();
  body.layout();
  check(second->resizes == 1 && second->y() == body.tabs->y() + TAB_H,
        "a splitter change lays out each tab page once at its final geometry");

  body.bottom = BottomPane::Terminal;
  body.layout();
  check(body.tabs->visible() && !body.welcome->visible(), "docked terminal keeps document tabs visible");
  body.terminalMaximized = true;
  body.layout();
  check(!body.tabs->visible() && !body.welcome->visible(), "maximized terminal hides both editor views");
  body.bottom = BottomPane::None;
  body.layout();
  check(body.tabs->visible() && !body.welcome->visible(), "restoring the editor shows only the document tabs");
  check(body.tabs->value() == second, "restoring the editor preserves the selected document");

  delete second;
  delete first;
  body.layout();
  check(!body.tabs->visible() && body.welcome->visible(), "closing all documents restores only the welcome view");
}

} // namespace

int main(int argc, char **argv) {
  Fl::lock();
  try {
    if (argc > 1 && std::string_view(argv[1]) == "widgets") {
      terminalLayoutDamage();
      documentLayout();
      widgets();
      return 0;
    }
    shell();
    protocol();
    inputModesAndHistory();
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
