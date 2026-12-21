#include "app.hpp"
#include "font_dialog.hpp"
#include "terminal_preferences.hpp"

#include <FL/Fl_Choice.H>
#include <FL/Fl_Color_Chooser.H>

namespace {
constexpr int WIDTH = 700, HEIGHT = 460;

struct Sample {
  const char *text;
  char style;
};

constexpr Sample sample[] = {
    {"#define", Preprocessor}, {" ", Plain}, {"LIMIT", Macro}, {" ", Plain}, {"10", Number},
    {"\n", Plain}, {"// Sample C++ code", Comment}, {"\n", Plain},
    {"namespace", Keyword}, {" ", Plain}, {"demo", Namespace}, {" {\n", Punctuation},
    {"enum", Keyword}, {" ", Plain}, {"Level", UserType}, {" { ", Punctuation},
    {"Low", EnumConstant}, {" };\n", Punctuation},
    {"struct", Keyword}, {" ", Plain}, {"Item", UserType}, {" { ", Punctuation},
    {"int", BuiltinType}, {" ", Plain}, {"count", Member}, {"; };\n", Punctuation},
    {"int", BuiltinType}, {" ", Plain}, {"size", Function}, {"(", Punctuation},
    {"Item", UserType}, {" item", Plain}, {") {\n", Punctuation},
    {"    const", Keyword}, {" ", Plain}, {"char", BuiltinType}, {"* ", Punctuation},
    {"name ", Plain}, {"= ", Punctuation}, {"\"example\"", StringLiteral}, {";\n", Punctuation},
    {"    char", withDiagnostic(BuiltinType, DiagnosticStyle::Warning)},
    {" tag ", withDiagnostic(Plain, DiagnosticStyle::Warning)},
    {"= ", withDiagnostic(Punctuation, DiagnosticStyle::Warning)},
    {"'x'", withDiagnostic(CharacterLiteral, DiagnosticStyle::Warning)},
    {";\n", withDiagnostic(Punctuation, DiagnosticStyle::Warning)},
    {"    return ", withDiagnostic(Keyword, DiagnosticStyle::Error)},
    {"item", withDiagnostic(Plain, DiagnosticStyle::Error)},
    {".", withDiagnostic(Punctuation, DiagnosticStyle::Error)},
    {"count", withDiagnostic(Member, DiagnosticStyle::Error)},
    {" + ", withDiagnostic(Punctuation, DiagnosticStyle::Error)},
    {"LIMIT", withDiagnostic(Macro, DiagnosticStyle::Error)},
    {"\n", withDiagnostic(Plain, DiagnosticStyle::Error)},
    {"}\n}\n", Punctuation},
};

class ColorPage : public Fl_Group {
public:
  ColorPage(App &app, const char *label, const char *description, const ColorSpec *specs,
            int count, ColorOverrides &overrides)
      : Fl_Group(12, 42, WIDTH - 24, 356, label),
        app(app), specs(specs), overrides(overrides) {
    end();
    hint.label(description);
    hint.align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_WRAP);
    for (int i = 0; i < count; ++i) choice.add(tr(specs[i].label));
    choice.value(0);
    choice.callback([](Fl_Widget *, void *data) { static_cast<ColorPage *>(data)->refreshColor(); }, this);
    swatch.box(FL_BORDER_BOX);
    swatch.tooltip(tr("Current color"));
    hex.tooltip(tr("Enter a color as #RRGGBB"));
    hex.when(FL_WHEN_ENTER_KEY_ALWAYS);
    hex.callback([](Fl_Widget *, void *data) { static_cast<ColorPage *>(data)->setHex(); }, this);
    set.callback([](Fl_Widget *, void *data) { static_cast<ColorPage *>(data)->setHex(); }, this);
    picker.callback([](Fl_Widget *, void *data) { static_cast<ColorPage *>(data)->pickColor(); }, this);
    reset.callback([](Fl_Widget *, void *data) {
      auto &self = *static_cast<ColorPage *>(data);
      if (self.overrides.erase(self.selected().id)) self.changed();
      else self.refreshColor();
    }, this);
    resetAll.callback([](Fl_Widget *, void *data) {
      auto &self = *static_cast<ColorPage *>(data);
      if (!self.overrides.empty()) {
        self.overrides.clear();
        self.changed();
      } else self.refreshColor();
    }, this);

    std::string source, codes;
    for (const auto &span : sample) {
      source += span.text;
      codes.append(std::strlen(span.text), span.style);
    }
    text.text(source.c_str());
    style.text(codes.c_str());
    preview.buffer(text);
    preview.clear_visible_focus();
    refresh();
  }

  void refresh() {
    refreshColor();
    preview.textfont(app.font);
    preview.textsize(app.fontSize);
    preview.linenumber_width(40);
    preview.linenumber_font(app.font);
    preview.linenumber_size(app.fontSize);
    preview.linenumber_align(FL_ALIGN_RIGHT);
    preview.highlight_data(&style, app.styles, STYLE_COUNT, 0, nullptr, nullptr);
    app.colorTextDisplay(preview);
  }

private:
  const ColorSpec &selected() const { return specs[choice.value()]; }

  void refreshColor() {
    const auto rgb = colorValue(overrides, selected());
    hex.value(colorText(rgb).c_str());
    swatch.color(displayColor(rgb));
    swatch.redraw();
  }

  void changed() {
    app.applyAppearance();
    refreshColor();
    app.colorTextDisplay(preview);
    app.savePreferences();
  }

  void setColor(std::uint32_t rgb) {
    if (rgb == selected().rgb) overrides.erase(selected().id);
    else overrides[selected().id] = rgb;
    changed();
  }

  void setHex() {
    if (const auto rgb = parseColor(hex.value())) setColor(*rgb);
    else {
      App::error(tr("Invalid color"), tr("Enter six hexadecimal digits, for example #A1B2C3."));
      hex.take_focus();
    }
  }

  void pickColor() {
    unsigned char red, green, blue;
    Fl::get_color(displayColor(colorValue(overrides, selected())), red, green, blue);
    if (fl_color_chooser(tr("Choose Color"), red, green, blue))
      setColor((static_cast<std::uint32_t>(red) << 16) |
               (static_cast<std::uint32_t>(green) << 8) | blue);
  }

  App &app;
  const ColorSpec *specs;
  ColorOverrides &overrides;
  Fl_Box hint{24, 51, 652, 29};
  Fl_Choice choice{24, 86, 222, 29};
  Fl_Box swatch{257, 86, 30, 29};
  Fl_Input hex{298, 86, 100, 29};
  Fl_Button set{409, 86, 57, 29, tr("Set")};
  Fl_Button picker{477, 86, 101, 29, tr("Pick Color...")};
  Fl_Button reset{589, 86, 87, 29, tr("Reset Color")};
  Fl_Button resetAll{24, 361, 210, 29, tr("Reset This Section")};
  Fl_Text_Buffer text, style;
  Fl_Text_Display preview{24, 127, 652, 221};
};

class SettingsWindow : public Fl_Double_Window {
public:
  using Fl_Double_Window::Fl_Double_Window;
  Fl_Tabs *tabs = nullptr;

  int handle(int event) override {
    const int key = Fl::event_key();
    if ((event == FL_KEYBOARD || event == FL_SHORTCUT) && Fl::event_ctrl() &&
        (key == FL_Page_Up || key == FL_Page_Down)) {
      const int count = tabs->children();
      const int current = tabs->find(tabs->value());
      const int step = key == FL_Page_Up ? -1 : 1;
      auto *next = tabs->child((current + step + count) % count);
      tabs->value(next);
      tabs->do_callback();
      next->take_focus();
      return 1;
    }
    return Fl_Double_Window::handle(event);
  }
};

struct Preferences {
  App &app;
  SettingsWindow window{WIDTH, HEIGHT, tr("Settings")};
  Fl_Tabs tabs{12, 12, WIDTH - 24, 386};
  ColorPage appearance{app, tr("Appearance"), tr("Adjust the window colors. Changes apply immediately."),
                       interfaceColors.data(), UiColorCount, app.settings.interfaceOverrides};
  ColorPage syntax{app, tr("Syntax Highlighting"), tr("Adjust C/C++ syntax colors. Changes apply immediately."),
                   syntaxColors.data(), STYLE_BASE, app.settings.syntaxOverrides};
  Fl_Group *editorPage = nullptr, *languagePage = nullptr;
  Fl_Input *uiFamily = nullptr, *codeFamily = nullptr;
  Fl_Spinner *codeSize = nullptr;
  Fl_Box *uiFontNote = nullptr, *codeFontNote = nullptr, *fontError = nullptr;
  Fl_Choice *language = nullptr;
  Fl_Box *languageNote = nullptr;

  explicit Preferences(App &app) : app(app) {
    editorPage = section(tr("Editor"), tr("Configure fonts and how source files are displayed."));
    auto *wrap = new Fl_Check_Button(24, 86, 290, 30, tr("Word Wrap"));
    wrap->value(app.wrap);
    wrap->callback([](Fl_Widget *, void *data) { static_cast<App *>(data)->command(CMD_WRAP); }, &app);
    uiFamily = new Fl_Input(162, 124, 514, 28, tr("Interface font:"));
    codeFamily = new Fl_Input(162, 184, 398, 28, tr("Code font:"));
    uiFamily->value(app.settings.uiFont.c_str());
    codeFamily->value(app.settings.font.c_str());
    for (auto *input : {uiFamily, codeFamily}) {
      input->when(FL_WHEN_ENTER_KEY_ALWAYS);
      input->callback([](Fl_Widget *, void *data) { static_cast<Preferences *>(data)->applyFonts(); }, this);
    }
    uiFontNote = note(162, 154, 514, 23);
    codeFontNote = note(162, 214, 514, 23);
    auto *browse = new Fl_Button(572, 184, 104, 28, tr("Browse..."));
    browse->callback([](Fl_Widget *, void *data) { static_cast<Preferences *>(data)->browseFonts(); }, this);
    codeSize = new Fl_Spinner(162, 247, 85, 28, tr("Code font size:"));
    codeSize->range(8, 48);
    codeSize->value(app.fontSize);
    note(24, 290, 652, 44, tr("Enter comma-separated font families, for example 'JetBrains Mono', "
                              "'Noto Sans Mono', monospace. Leave blank for the default."));
    auto *apply = new Fl_Button(24, 353, 134, 30, tr("Apply Fonts"));
    apply->callback([](Fl_Widget *, void *data) { static_cast<Preferences *>(data)->applyFonts(); }, this);
    fontError = note(172, 353, 504, 30);
    refreshFontNotes();
    editorPage->end();

    auto *shortcutPage = section(tr("Shortcuts"), tr("View or customize command shortcuts."));
    auto *shortcuts = new Fl_Button(24, 86, 242, 30, tr("Keyboard Shortcuts"));
    shortcuts->callback([](Fl_Widget *, void *data) {
      static_cast<App *>(data)->commandPalette(CommandList::ViewShortcuts);
    }, &app);
    action(tr("Change Shortcut..."), 126, CMD_REBIND);
    shortcutPage->end();

    languagePage = section(tr("Language and Analysis"),
                           tr("Choose the interface language and configure project diagnostics."));
    language = new Fl_Choice(162, 86, 235, 29, tr("Interface language:"));
    const auto &locales = uiLocales();
    for (size_t i = 0; i < locales.size(); ++i) {
      language->add(locales[i].label);
      if (app.settings.locale == locales[i].id) language->value(static_cast<int>(i));
    }
    if (locales.size() < 2) language->deactivate();
    languageNote = note(162, 121, 514, 28);
    refreshLanguageNote();
    language->callback([](Fl_Widget *, void *data) {
      auto &self = *static_cast<Preferences *>(data);
      const auto &locale = uiLocales()[self.language->value()];
      if (self.app.settings.locale == locale.id) return;
      self.app.settings.locale = locale.id;
      self.refreshLanguageNote();
      self.app.savePreferences();
    }, this);
    action(tr("Compilation Database..."), 170, CMD_DATABASE);
    languagePage->end();
    createTerminalPreferences(app, 12, 42, WIDTH - 24, 356);
    tabs.end();
    tabs.when(FL_WHEN_CHANGED);
    tabs.callback([](Fl_Widget *, void *data) {
      auto &self = *static_cast<Preferences *>(data);
      if (self.tabs.value() == &self.appearance) self.appearance.refresh();
      if (self.tabs.value() == &self.syntax) self.syntax.refresh();
    }, this);
    tabs.value(&appearance);
    window.tabs = &tabs;
    auto *navigation = new Fl_Box(24, 415, 540, 30, tr("Ctrl+Page Up / Ctrl+Page Down: switch sections"));
    navigation->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT);
    auto *close = new Fl_Button(WIDTH - 120, 415, 96, 30, tr("Close"));
    close->callback([](Fl_Widget *, void *data) { static_cast<Preferences *>(data)->window.hide(); }, this);
    window.end();
    window.set_modal();
  }

  void run(PreferencesPage page) {
    Fl_Widget *focus = nullptr;
    if (page == PreferencesPage::EditorFont) {
      tabs.value(editorPage);
      focus = codeFamily;
    } else if (page == PreferencesPage::Language) {
      tabs.value(languagePage);
      focus = language;
    }
    window.position(app.win->x() + (app.win->w() - WIDTH) / 2,
                    app.win->y() + (app.win->h() - HEIGHT) / 2);
    window.show();
    if (focus) focus->take_focus();
    while (window.shown()) Fl::wait();
  }

private:
  Fl_Box *note(int x, int y, int w, int h, const char *label = nullptr) {
    auto *text = new Fl_Box(x, y, w, h, label);
    text->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_WRAP);
    return text;
  }

  Fl_Group *section(const char *label, const char *description) {
    auto *group = new Fl_Group(12, 42, WIDTH - 24, 356, label);
    note(24, 51, 652, 29, description);
    return group;
  }

  void refreshLanguageNote() {
    languageNote->label(app.settings.locale == app.activeLocale ? nullptr :
                        tr("Restart cedit to apply the selected language."));
    languageNote->redraw();
  }

  void refreshFontNotes() {
    uiFontNote->copy_label(message("Using: {0}", {Fl::get_font_name(FL_HELVETICA)}).c_str());
    codeFontNote->copy_label(message("Using: {0}", {Fl::get_font_name(app.font)}).c_str());
  }

  void applyFonts() {
    for (auto *input : {uiFamily, codeFamily}) {
      if (parseFontList(input->value())) continue;
      fontError->label(tr("Invalid font list. Check the commas and quotes."));
      fontError->redraw();
      input->take_focus();
      return;
    }
    app.settings.uiFont = uiFamily->value();
    app.settings.font = codeFamily->value();
    app.settings.fontSize = static_cast<int>(codeSize->value());
    app.applyFontPreferences();
    refreshFontNotes();
    fontError->label(nullptr);
    app.savePreferences();
  }

  void browseFonts() {
    Fl_Group::current(nullptr);
    const auto &family = resolveFont(codeFamily->value(), FontRole::Code, app.activeLocale);
    FontDialog dialog(family.faces[0], static_cast<int>(codeSize->value()));
    if (!dialog.run()) return;
    std::string quoted = "\"";
    for (const char ch : std::string_view(Fl::get_font_name(dialog.chosen))) {
      if (ch == '"' || ch == '\\') quoted += '\\';
      quoted += ch;
    }
    quoted += '"';
    codeFamily->value(quoted.c_str());
    codeSize->value(dialog.size.value());
  }

  void action(const char *label, int y, Cmd command) {
    auto *button = new Fl_Button(24, y, 242, 30, label);
    button->callback(App::menuCb, reinterpret_cast<void *>(static_cast<intptr_t>(command)));
  }
};
}

void App::showPreferences(PreferencesPage page) {
  auto *previous = Fl::focus();
  Fl_Group::current(nullptr);
  {
    Preferences preferences(*this);
    preferences.run(page);
  }
  if (previous && previous->visible_r()) previous->take_focus();
}
