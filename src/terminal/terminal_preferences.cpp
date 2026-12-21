#include "terminal_preferences.hpp"

#include "app.hpp"
#include "font_dialog.hpp"

#include <FL/Fl_Choice.H>
#include <FL/Fl_Multiline_Input.H>

namespace {

class TerminalPreferences : public Fl_Group {
public:
  TerminalPreferences(App &app, int x, int y, int w, int h)
      : Fl_Group(x, y, w, h, tr("Terminal")), app(app), settings(app.settings.terminal) {
    auto *tabs = new Fl_Tabs(x + 10, y + 9, w - 20, h - 54);
    auto *page = new Fl_Group(x + 10, y + 39, w - 20, h - 84, tr("Display"));
    font = new Fl_Box(x + 160, y + 47, w - 295, 27);
    font->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_CLIP);
    refreshFont();
    auto *fontLabel = new Fl_Box(x + 24, y + 47, 128, 27, tr("Terminal font:"));
    fontLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    auto *browse = new Fl_Button(x + w - 122, y + 47, 100, 27, tr("Browse..."));
    browse->callback([](Fl_Widget *, void *data) { static_cast<TerminalPreferences *>(data)->browseFont(); }, this);

    size = spinner(x + 160, y + 84, tr("Font size:"), settings.fontSize, 8, 48);
    line = spinner(x + 160, y + 118, tr("Line spacing:"), settings.lineSpacing, 0, 20);
    character = spinner(x + 160, y + 152, tr("Character spacing:"), settings.characterSpacing, 0, 12);
    padding = spinner(x + 160, y + 186, tr("Padding:"), settings.padding, 0, 32);
    history = spinner(x + 160, y + 220, tr("History lines:"), settings.history, 0, 20000);
    theme = choice(x + 418, y + 84, tr("Terminal theme:"),
                   {tr("Follow IDE"), tr("Light"), tr("Dark")}, settings.theme);
    shape = choice(x + 418, y + 118, tr("Cursor shape:"),
                   {tr("Block"), tr("Bar"), tr("Underline")}, settings.cursor);
    scrollbar = choice(x + 418, y + 152, tr("Scrollbar:"),
                       {tr("Standard"), tr("Thin"), tr("Hidden")}, settings.scrollbar);
    blink = new Fl_Check_Button(x + 407, y + 186, 212, 27, tr("Blink cursor"));
    blink->value(settings.blink);
    page->end();

    page = new Fl_Group(x + 10, y + 39, w - 20, h - 84, tr("Terminal Colors"));
    note(x + 22, y + 46, w - 44, tr("Enter #RRGGBB or leave blank to use the theme color."));
    foreground = color(x + 166, y + 79, tr("Foreground:"), settings.foreground);
    background = color(x + 438, y + 79, tr("Background:"), settings.background);
    cursor = color(x + 166, y + 113, tr("Cursor:"), settings.cursorColor);
    selection = color(x + 438, y + 113, tr("Selection:"), settings.selection);
    note(x + 22, y + 151, w - 44, tr("ANSI palette (0–15):"));
    for (size_t i = 0; i < ansi.size(); ++i) {
      auto *input = color(x + 46 + static_cast<int>(i % 8) * 76,
                          y + 181 + static_cast<int>(i / 8) * 39, nullptr, settings.palette[i], 56);
      input->copy_label(std::to_string(i).c_str());
      ansi[i] = input;
    }
    page->end();

    page = new Fl_Group(x + 10, y + 39, w - 20, h - 84, tr("Shell"));
    note(x + 22, y + 46, w - 44, tr("Shell settings apply to new or restarted sessions."));
    shell = new Fl_Input(x + 151, y + 79, w - 176, 27, tr("Shell path:"));
    shell->value(settings.shell.c_str());
    shell->tooltip(tr("Leave empty to use the account's default shell. Use an absolute path for a custom shell."));
    arguments = new Fl_Multiline_Input(x + 151, y + 119, w - 176, 59, tr("Arguments:"));
    arguments->tooltip(tr("One argument per line. Text is passed directly to the shell."));
    environment = new Fl_Multiline_Input(x + 151, y + 191, w - 176, 81, tr("Environment:"));
    environment->tooltip(tr("One NAME=value per line. TERM and COLORTERM are set by the terminal."));
    std::string args, env;
    for (const auto &arg : settings.arguments) {
      if (!args.empty()) args += '\n';
      args += arg;
    }
    for (const auto &[key, value] : settings.environment) env += key + '=' + value + '\n';
    arguments->value(args.c_str());
    environment->value(env.c_str());
    page->end();
    tabs->end();
    tabs->value(tabs->child(0));
    auto *apply = new Fl_Button(x + 15, y + h - 39, 130, 28, tr("Apply"));
    apply->callback([](Fl_Widget *, void *data) { static_cast<TerminalPreferences *>(data)->apply(); }, this);
    end();
  }

private:
  void note(int x, int y, int w, const char *label) {
    auto *box = new Fl_Box(x, y, w, 26, label);
    box->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_CLIP);
  }

  Fl_Spinner *spinner(int x, int y, const char *label, int value, int low, int high) {
    auto *widget = new Fl_Spinner(x, y, 85, 27, label);
    widget->range(low, high);
    widget->value(value);
    return widget;
  }

  Fl_Choice *choice(int x, int y, const char *label, std::initializer_list<const char *> options, int value) {
    auto *widget = new Fl_Choice(x, y, 174, 27, label);
    for (const auto *option : options) widget->add(option);
    widget->value(value);
    return widget;
  }

  Fl_Input *color(int x, int y, const char *label, std::optional<std::uint32_t> rgb, int width = 73) {
    auto *widget = new Fl_Input(x, y, width, 27, label);
    if (rgb) widget->value(colorText(*rgb).c_str());
    return widget;
  }

  void refreshFont() {
    const auto &family = resolveFont(settings.font.empty() ? "monospace" : settings.font, FontRole::Code, app.activeLocale);
    font->copy_label(family.name.c_str());
  }

  void browseFont() {
    const auto &family = resolveFont(settings.font.empty() ? "monospace" : settings.font, FontRole::Code, app.activeLocale);
    Fl_Group::current(nullptr);
    FontDialog dialog(family.faces[0], static_cast<int>(size->value()), true);
    if (!dialog.run()) return;
    settings.font = "\"";
    for (const char ch : std::string_view(Fl::get_font_name(dialog.chosen))) {
      if (ch == '"' || ch == '\\') settings.font += '\\';
      settings.font += ch;
    }
    settings.font += '"';
    size->value(dialog.size.value());
    refreshFont();
  }

  void apply() {
    const auto readColor = [&app = app](Fl_Input *input, std::optional<std::uint32_t> &rgb) {
      rgb = parseColor(input->value());
      if (!*input->value() || rgb) return true;
      app.error(tr("Terminal Settings"), tr("Use a color in #RRGGBB format or leave it blank."));
      return false;
    };
    auto proposed = settings;
    if (!readColor(foreground, proposed.foreground) || !readColor(background, proposed.background) ||
        !readColor(cursor, proposed.cursorColor) || !readColor(selection, proposed.selection)) return;
    for (size_t i = 0; i < ansi.size(); ++i)
      if (!readColor(ansi[i], proposed.palette[i])) return;

    proposed.shell = shell->value();
    if (!proposed.shell.empty() && proposed.shell.front() != '/') {
      app.error(tr("Terminal Settings"), tr("Enter an absolute shell path or leave it blank."));
      return;
    }
    proposed.arguments.clear();
    proposed.environment.clear();
    std::istringstream argStream(arguments->value()), envStream(environment->value());
    for (std::string value; std::getline(argStream, value);) proposed.arguments.push_back(std::move(value));
    for (std::string pair; std::getline(envStream, pair);) {
      if (pair.empty()) continue;
      const auto separator = pair.find('=');
      if (separator == 0 || separator == pair.npos || pair.find_first_of(" \t") < separator) {
        app.error(tr("Terminal Settings"), tr("Use NAME=value for each environment variable."));
        return;
      }
      proposed.environment[pair.substr(0, separator)] = pair.substr(separator + 1);
    }
    proposed.fontSize = static_cast<int>(size->value());
    proposed.lineSpacing = static_cast<int>(line->value());
    proposed.characterSpacing = static_cast<int>(character->value());
    proposed.padding = static_cast<int>(padding->value());
    proposed.history = static_cast<int>(history->value());
    proposed.theme = static_cast<terminal::TerminalSettings::Theme>(theme->value());
    proposed.cursor = static_cast<terminal::TerminalSettings::Cursor>(shape->value());
    proposed.scrollbar = static_cast<terminal::TerminalSettings::Scrollbar>(scrollbar->value());
    proposed.blink = blink->value();
    settings = proposed;
    app.settings.terminal = std::move(proposed);
    app.applyTerminalPreferences();
    app.savePreferences();
  }

  App &app;
  terminal::TerminalSettings settings;
  Fl_Box *font;
  Fl_Spinner *size, *line, *character, *padding, *history;
  Fl_Choice *theme, *shape, *scrollbar;
  Fl_Check_Button *blink;
  Fl_Input *foreground, *background, *cursor, *selection, *shell;
  Fl_Multiline_Input *arguments, *environment;
  std::array<Fl_Input *, 16> ansi{};
};

} // namespace

Fl_Group *createTerminalPreferences(App &app, int x, int y, int width, int height) {
  return new TerminalPreferences(app, x, y, width, height);
}
