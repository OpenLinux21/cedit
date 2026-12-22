#include "app.hpp"
#include "breadcrumb.hpp"

Fl_Color displayColor(std::uint32_t rgb) {
  return fl_rgb_color(static_cast<unsigned char>(rgb >> 16),
                      static_cast<unsigned char>(rgb >> 8),
                      static_cast<unsigned char>(rgb));
}

Fl_Color App::uiColor(UiColor region) const {
  return displayColor(colorValue(settings.interfaceOverrides, interfaceColors[region]));
}

void App::buildStyles() {
  const Fl_Color backgrounds[] = {uiColor(EditorBg), uiColor(ErrorBg), uiColor(WarningBg),
                                  fl_color_average(uiColor(SelectionBg), uiColor(EditorBg), 0.22f)};
  for (int base = 0; base < STYLE_BASE; ++base) {
    const auto fg = displayColor(colorValue(settings.syntaxOverrides, syntaxColors[base]));
    for (int bank = 0; bank < std::size(backgrounds); ++bank) {
      styles[base + bank * STYLE_BASE] = {fg, font, fontSize,
          bank ? static_cast<unsigned>(Fl_Text_Display::ATTR_BGCOLOR_EXT) : 0u,
          backgrounds[bank]};
    }
  }
}

void App::colorTextDisplay(Fl_Text_Display &view) const {
  const auto editor = uiColor(EditorBg);
  const auto gutter = uiColor(GutterBg);
  const auto text = styles[0].color;
  view.color(editor);
  view.textcolor(text);
  view.cursor_color(fl_contrast(text, editor));
  view.selection_color(uiColor(SelectionBg));
  view.secondary_selection_color(uiColor(SelectionBg));
  view.linenumber_bgcolor(gutter);
  view.linenumber_fgcolor(fl_contrast(displayColor(0x59636E), gutter));
  view.redraw();
}

void App::colorTabs() {
  const auto inactive = uiColor(TabsBg), active = uiColor(ActiveTabBg);
  auto *tabs = body->tabs;
  tabs->color(inactive);
  tabs->selection_color(active);
  auto *selected = tabs->value();
  for (auto &doc : docs) {
    doc->page->color(inactive);
    doc->page->selection_color(active);
    doc->page->labelcolor(fl_contrast(FL_FOREGROUND_COLOR, doc->page == selected ? active : inactive));
  }
  tabs->redraw();
}

void App::applyAppearance() {
  buildStyles();
  const auto selection = uiColor(SelectionBg);
  const auto chrome = uiColor(WindowBg);
  const auto menuBg = uiColor(MenuBg), treeBg = uiColor(TreeBg);
  const auto problemsBg = uiColor(ProblemsBg), statusBg = uiColor(StatusBg);
  const auto editorBg = uiColor(EditorBg);

  win->color(chrome);
  body->color(chrome);
  body->vsplit->color(chrome);
  body->hsplit->color(chrome);
  menu->color(menuBg);
  menu->textcolor(fl_contrast(FL_FOREGROUND_COLOR, menuBg));
  menu->selection_color(selection);
  toolbar->color(menuBg);
  for (const auto &[command, button] : toolButtons) {
    button->color(menuBg);
    button->labelcolor(fl_contrast(FL_FOREGROUND_COLOR, menuBg));
    button->selection_color(selection);
  }
  body->tree->color(treeBg);
  body->treeTitle->color(treeBg);
  body->treeNew->color(treeBg);
  body->tree->selection_color(selection);
  const auto treeText = fl_contrast(FL_FOREGROUND_COLOR, treeBg);
  static_cast<Tree *>(body->tree)->setArrowColor(treeText);
  body->treeTitle->labelcolor(treeText);
  body->treeNew->labelcolor(treeText);
  body->tree->item_labelfgcolor(treeText);
  for (auto *item = body->tree->first(); item; item = body->tree->next(item))
    item->labelcolor(treeText);
  colorTabs();
  static_cast<Breadcrumb *>(body->breadcrumb)->colors(uiColor(TabsBg),
      fl_contrast(FL_FOREGROUND_COLOR, uiColor(TabsBg)), selection);
  body->welcome->color(editorBg);
  body->welcome->labelcolor(fl_contrast(FL_FOREGROUND_COLOR, editorBg));
  body->header->color(problemsBg);
  body->header->labelcolor(fl_contrast(FL_FOREGROUND_COLOR, problemsBg));
  body->problems->color(problemsBg);
  body->problems->textcolor(fl_contrast(FL_FOREGROUND_COLOR, problemsBg));
  body->problems->selection_color(selection);
  for (auto *button : {body->problemsButton, body->buildButton, body->terminalButton}) {
    button->color(statusBg);
    button->labelcolor(fl_contrast(FL_FOREGROUND_COLOR, statusBg));
    button->selection_color(selection);
  }
  if (taskLog) {
    taskLog->color(problemsBg);
    taskLog->textcolor(fl_contrast(FL_FOREGROUND_COLOR, problemsBg));
    taskLog->selection_color(selection);
  }
  applyTerminalPreferences();
  status->color(statusBg);
  for (auto *label : {stPos, stEnc, stMod, stCheck}) {
    label->color(statusBg);
    label->labelcolor(fl_contrast(FL_FOREGROUND_COLOR, statusBg));
  }
  for (auto &doc : docs) colorTextDisplay(*doc->editor);
  win->redraw();
}
