#include "terminal_panel.hpp"

#include "i18n.hpp"
#include "layout_damage.hpp"

#include <FL/Fl.H>
#include <FL/fl_ask.H>
#include <FL/fl_draw.H>

namespace terminal {
namespace {

constexpr std::array<PanelAction, 8> actions{
    PanelAction::New, PanelAction::Shell, PanelAction::Rename, PanelAction::Restart,
    PanelAction::Clear, PanelAction::Collapse, PanelAction::Maximize, PanelAction::Hide};

} // namespace

TerminalPanel::TerminalPanel(std::function<void(PanelAction)> dispatch, std::function<void()> empty,
                             std::function<bool()> key)
    : Fl_Group(0, 0, 1, 1), action(std::move(dispatch)), onEmpty(std::move(empty)),
      shortcut(std::move(key)) {
  const std::array<const char *, 8> labels{"+", "▾", tr("Rename"), tr("Restart"), tr("Clear"), "–", "□", "×"};
  const std::array<const char *, 8> tips{
      tr("New Terminal"), tr("Choose Shell"), tr("Rename Terminal"), tr("Restart Terminal"),
      tr("Clear Terminal"), tr("Collapse Terminal"), tr("Toggle Terminal Maximized"), tr("Hide Terminal")};
  box(FL_FLAT_BOX);
  clip_children(1);
  info.box(FL_FLAT_BOX);
  info.align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_CLIP);
  info.labelsize(13);
  tabs.end();
  tabs.tab_align(FL_ALIGN_CENTER | FL_ALIGN_CLIP);
  tabs.handle_overflow(Fl_Tabs::OVERFLOW_PULLDOWN);
  tabs.callback([](Fl_Widget *, void *data) { static_cast<TerminalPanel *>(data)->focusPage(); }, this);
  for (size_t i = 0; i < buttons.size(); ++i) {
    auto *button = buttons[i] = new Fl_Button(0, 0, 1, 1, labels[i]);
    button->align(FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    button->tooltip(tips[i]);
    button->callback([](Fl_Widget *widget, void *data) {
      auto &self = *static_cast<TerminalPanel *>(data);
      const auto i = std::find(self.buttons.begin(), self.buttons.end(), widget) - self.buttons.begin();
      self.action(actions[i]);
    }, this);
  }
  end();
}

TerminalPanel::~TerminalPanel() {
  Fl::remove_timeout(finishClose, this);
  // The manager hangs up the sessions after their widgets are gone.
  for (auto &page : pages) delete page->widget;
}

void TerminalPanel::draw() {
  tracePaint("terminal", *this, Fl_Rect(this));
  Fl_Group::draw();
}

void TerminalPanel::resize(int x, int y, int w, int h) {
  const Fl_Rect before(this), after(x, y, w, h);
  if (before == after) return;
  Fl_Widget::resize(x, y, w, h);
  const std::array<int, 8> widths{30, 30, 76, 76, 64, 30, 30, 30};
  int right = x + w;
  for (int i = static_cast<int>(buttons.size()) - 1; i >= 0; --i) {
    right -= widths[i];
    buttons[i]->resize(right, y, widths[i] - 2, toolbarHeight - 2);
  }
  info.resize(x + 4, y, std::max(1, right - x - 8), toolbarHeight);
  tabs.resize(x, y + toolbarHeight, w, std::max(1, h - toolbarHeight));
  if (visible_r()) damageLayout(parent(), before, after);
}

void TerminalPanel::configure(const TerminalSettings &theme, std::string_view language, Fl_Color text,
                              Fl_Color background, Fl_Color inactive, Fl_Color selected) {
  settings = theme;
  locale = language;
  fg = text;
  bg = background;
  inactiveTab = inactive;
  activeTab = selected;
  info.color(color());
  info.labelcolor(fl_contrast(FL_FOREGROUND_COLOR, color()));
  tabs.color(inactiveTab);
  tabs.selection_color(activeTab);
  for (auto *button : buttons) {
    button->color(inactiveTab);
    button->labelcolor(fl_contrast(FL_FOREGROUND_COLOR, inactiveTab));
  }
  for (const auto &page : pages) {
    page->widget->configure(settings, locale, fg, bg);
    update(*page);
  }
  redraw();
}

std::string TerminalPanel::addSession(const std::filesystem::path &directory, std::string shell) {
  auto owned = std::make_unique<Page>();
  auto *page = owned.get();
  page->session = manager.add(directory, std::move(shell), [this, page] {
    page->widget->update();
    update(*page);
  });
  if (!page->session) return tr("Close a terminal tab before opening another one (limit: 16).");
  page->session->name = message("Terminal {0}", {std::to_string(nextSession++)});
  auto *parent = Fl_Group::current();
  tabs.begin();
  page->widget = new TerminalWidget(*page->session, shortcut);
  Fl_Group::current(parent);
  page->widget->when(FL_WHEN_CLOSED);
  page->widget->callback([](Fl_Widget *widget, void *data) {
    if (Fl::callback_reason() == FL_REASON_CLOSED)
      static_cast<TerminalPanel *>(data)->scheduleClose(static_cast<TerminalWidget *>(widget));
  }, this);
  pages.push_back(std::move(owned));
  page->widget->configure(settings, locale, fg, bg);
  tabs.layoutPage(*page->widget);
  tabs.value(page->widget);
  const auto error = page->session->start(settings);
  focusPage();
  return error;
}

TerminalPanel::Page *TerminalPanel::active() {
  const auto *selected = tabs.value();
  for (const auto &page : pages)
    if (page->widget == selected) return page.get();
  return nullptr;
}

TerminalWidget *TerminalPanel::activeWidget() {
  const auto *page = active();
  return page ? page->widget : nullptr;
}

bool TerminalPanel::hasFocus() const {
  const auto *focused = Fl::focus();
  return focused && contains(focused);
}

void TerminalPanel::focusTerminal() { focusPage(); }

void TerminalPanel::cycle(int direction) {
  const int count = tabs.children();
  if (count < 2) return;
  const auto current = tabs.find(tabs.value());
  tabs.value(tabs.child((current + direction + count) % count));
  focusPage();
}

void TerminalPanel::focusPage() {
  for (const auto &page : pages) update(*page);
  if (auto *widget = activeWidget()) widget->focusTerminal();
}

void TerminalPanel::update(Page &page) {
  auto &session = *page.session;
  std::string label = session.name;
  if (!session.title.empty()) label += " — " + session.title;
  if (label.size() > 96) {
    size_t end = 96;
    while ((static_cast<unsigned char>(label[end]) & 0xc0) == 0x80) --end;
    label.resize(end);
    label += "…";
  }
  if (session.status) label += message(" [{0}]", {std::to_string(*session.status)});
  if (label != page.label) {
    page.label = std::move(label);
    page.widget->copy_label(page.label.c_str());
    tabs.redraw();
  }
  const auto selected = page.widget == tabs.value();
  const auto background = selected ? activeTab : inactiveTab;
  page.widget->selection_color(background);
  page.widget->labelcolor(fl_contrast(FL_FOREGROUND_COLOR, background));
  if (selected && (!info.label() || session.cwd != info.label())) info.copy_label(session.cwd.c_str());
}

std::string TerminalPanel::restart() {
  auto *page = active();
  if (!page) return {};
  page->widget->resetView();
  const auto error = manager.restart(*page->session, settings);
  focusPage();
  return error;
}

void TerminalPanel::clearActive() {
  if (auto *page = active()) {
    page->session->clear();
    page->widget->resetView();
    page->widget->focusTerminal();
  }
}

void TerminalPanel::renameActive() {
  auto *page = active();
  if (!page) return;
  fl_message_title(tr("Rename Terminal"));
  const auto *name = fl_input("%s", page->session->name.c_str(), tr("Session name:"));
  if (name && *name) page->session->name = name;
  focusPage();
}

void TerminalPanel::scheduleClose(TerminalWidget *widget) {
  closing = widget;
  if (!Fl::has_timeout(finishClose, this)) Fl::add_timeout(0, finishClose, this);
}

void TerminalPanel::closeActive() {
  if (auto *widget = activeWidget()) scheduleClose(widget);
}

void TerminalPanel::finishClose(void *data) {
  auto &self = *static_cast<TerminalPanel *>(data);
  const auto closing = self.closing;
  self.closing = nullptr;
  const auto page = std::find_if(self.pages.begin(), self.pages.end(),
                                 [closing](const auto &entry) { return entry->widget == closing; });
  if (page == self.pages.end()) return;
  auto *selection = self.activeWidget();
  const auto index = page - self.pages.begin();
  auto &session = *(*page)->session;
  delete closing;
  self.manager.close(session);
  self.pages.erase(page);
  if (self.pages.empty()) self.onEmpty();
  else {
    if (selection == closing)
      self.tabs.value(self.pages[std::min(static_cast<size_t>(index), self.pages.size() - 1)]->widget);
    if (self.visible_r()) self.focusPage();
  }
  self.tabs.redraw();
}

} // namespace terminal
