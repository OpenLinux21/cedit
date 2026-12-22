#pragma once
#include "widgets.hpp"
#include "highlight.hpp"
#include "commands.hpp"
#include "i18n.hpp"
#include "settings.hpp"
#include "debugger.hpp"
#include "workspace_files.hpp"
#include "workspace_search.hpp"
#include "git_status.hpp"

#include <future>

static const int DEFAULT_FONT_SIZE = 14;
Fl_Color displayColor(std::uint32_t rgb);

enum class CommandList { Run, Rebind, Shortcuts, ViewShortcuts };
enum class PreferencesPage { Appearance, EditorFont, Language };
namespace terminal { class TerminalPanel; }

class App {
public:
  MainWindow *win = nullptr;
  MainMenu *menu = nullptr;
  Fl_Group *toolbar = nullptr;
  std::map<Cmd, Fl_Button *> toolButtons;
  Body *body = nullptr;
  Fl_Box *stPos = nullptr, *stEnc = nullptr, *stMod = nullptr, *stCheck = nullptr;
  Fl_Group *status = nullptr;

  fs::path workspace;
  fs::path compilationDirectory;
  bool customCompilationDirectory = false;
  std::vector<std::unique_ptr<Doc>> docs;
  int nextId = 1, untitledNo = 1;
  Fl_Font font = FL_COURIER;
  int fontSize = DEFAULT_FONT_SIZE;
  bool wrap = true;
  Settings settings = Settings::load();
  std::string_view activeLocale = "en_US";
  CommandBindings bindings;
  Fl_Text_Display::Style_Table_Entry styles[STYLE_COUNT];
  LanguageAnalysis analysis{[this] { Fl::awake(resultsReady, this); }};
  project::Jobs projectJobs;
  std::shared_ptr<const project::Model> projectModel;
  bool projectBusy = false;
  Fl_Hold_Browser *taskLog = nullptr;
  Fl_Box *taskStatus = nullptr;
  std::vector<project::Location> taskLocations;
  terminal::TerminalPanel *terminalPanel = nullptr;
  debug::Debugger debugger;
  debug::Status debugStatus = debug::Status::Idle;
  debug::Event debugSnapshot{debug::Event::Kind::Snapshot};
  std::vector<project::Location> breakpoints;
  std::vector<project::Location> debugBreakpoints; // coordinates in the running build
  std::set<fs::path> editedDebugSources;
  bool debugBuildPending = false;
  std::vector<debug::Breakpoint> installedBreakpoints;
  bool debugActive() const;
  bool debugCoordinatesInUse() const { return debugBuildPending || debugActive(); }

  struct Node { fs::path path; bool dir; bool loaded; bool listed = false; };
  std::map<const Fl_Tree_Item *, Node> nodes;
  std::map<fs::path, Fl_Tree_Item *> treeItems;
  std::unique_ptr<workspace_files::Monitor> treeMonitor;
  fs::path treeClipboard;
  fs::path treeReveal;
  project::GitStatus gitStatus;
  std::future<project::GitStatus> gitJob;
  std::shared_ptr<const workspace_files::FileIndex> indexedFiles;
  std::future<workspace_files::FileIndex> quickIndex;
  std::shared_ptr<std::atomic<bool>> cancelQuickIndex;
  fs::path quickIndexRoot;
  std::chrono::steady_clock::time_point quickIndexedAt{};
  std::future<workspace_files::TextSearch> textSearch;
  std::shared_ptr<std::atomic<bool>> cancelTextSearch;
  std::chrono::steady_clock::time_point gitRefreshDue{};
  unsigned long workspaceGeneration = 0, gitJobGeneration = 0;
  bool treeCut = false;
  struct TreeOperation {
    workspace_files::Action action;
    fs::path source, target;
    std::future<workspace_files::Result> result;
  };
  std::optional<TreeOperation> treeOperation;
  bool treePrompt = false;
  std::vector<Diag> shown; // entries matching the rows of the problem panel
  struct EditorLocation {
    int id, line, byteColumn;
    fs::path file;
  };
  std::vector<EditorLocation> navigationHistory;
  unsigned long definitionRequest = 0;
  int definitionPosition = 0;

  Fl_Double_Window *findWin = nullptr;
  Fl_Input *findIn = nullptr, *replIn = nullptr;
  Fl_Check_Button *findCase = nullptr;
  Fl_Button *replOne = nullptr, *replAll = nullptr;
  Fl_Box *findMsg = nullptr;

  // ---------------------------------------------------------- User interface
  void build();

  Fl_Box * statusBox(int X, int W);

  void buildMenu();
  void buildToolbar();
  void updateToolbar();

  static void menuCb(Fl_Widget *, void *data);

  void setToggle(Cmd c, bool on);

  void command(Cmd c, std::string problemText = {});
  bool commandAvailable(Cmd c);
  void commandPalette(CommandList mode = CommandList::Run);
  void quickOpen();
  std::shared_ptr<const workspace_files::FileIndex> freshFileIndex() const;
  void focusPane(int direction);
  void cycleProblem(int direction);
  void chooseDatabase();
  void configureAnalysis(fs::path directory = {});
  project::Request projectRequest(project::Action action);
  void inspectProject(bool profileChanged = false);
  void projectCommand(Cmd command);
  void debugCommand(Cmd command);
  void debugEvents();
  void toggleBreakpoint(const Doc &doc, int line);
  void showTaskLog();
  void appendTaskOutput(const std::string &text, project::Location location = {});
  void jumpToProjectLocation(const project::Location &location);
  static void projectTimer(void *app);
  void showPreferences(PreferencesPage page = PreferencesPage::Appearance);
  void savePreferences();
  void rememberFile(const fs::path &path);
  void saveSettings();
  void openTerminal(const fs::path &directory, std::string shell = {});
  void terminalCommand(Cmd command);
  bool terminalCommandAvailable(Cmd command) const;
  bool terminalShortcut();
  void applyTerminalPreferences();
  void shutdownTerminal();
  void focusEditorOrTree();

  // ---------------------------------------------------------- Documents
  Doc * current();
  Doc * byId(int id);

  Doc & addDoc(const fs::path &path, const FileData &data, SourceLanguage untitled = SourceLanguage::C);

  void selectDoc(Doc &d);

  void tabChanged();

  void cycleTab(int dir);

  void newDoc(SourceLanguage language = SourceLanguage::C);

  bool openFile(const fs::path &p, bool restoring = false);
  void restoreTabs();

  void chooseOpen();

  bool writeDoc(Doc &d, const fs::path &path, std::optional<fs::file_time_type> expected = {});

  bool save(Doc &d);

  bool saveAs(Doc &d);

  void saveAll();

  // returns true if the document may be discarded
  bool confirmDiscard(Doc &d);

  void removeDoc(Doc &d);

  void closeDoc(int id);
  void closeOtherDocs(int id);
  void tabContext(Fl_Widget *page);
  void reorderTabs(int from, int to);

  // Close only after every prompt succeeds; cancelling any one changes nothing
  bool closeAll(bool rememberTabs = false);

  void quit();

  // ---------------------------------------------------------- Editor appearance
  void buildStyles();
  Fl_Color uiColor(UiColor region) const;
  void colorTextDisplay(Fl_Text_Display &view) const;
  void colorTabs();
  void applyAppearance();

  void applyView(Doc &d);

  void updateLineNumberWidth(Doc &d);

  void setFontSize(int size);
  void applyFontPreferences();

  // Restyle; without redisplay, the style buffer selection tells the display what to redraw
  void highlight(Doc &d, bool redisplay);

  static void modifiedCb(int pos, int inserted, int deleted, int, const char *, void *data);

  // ---------------------------------------------------------- Syntax checking
  static void checkTimer(void *p);

  void scheduleCheck();

  void runCheck();

  static void resultsReady(void *);

  void refreshProblems();

  void problemClicked();

  const Diag *problemAt(int row) const;
  std::string selectedProblemText();
  void problemMenu(int row, bool pointer);
  void problemAction(Cmd command, const std::string &text);

  void jumpTo(Doc &d, int line, int col);
  void fileSymbols();
  void goToDefinition();
  void definitionReady(const AnalysisResult &result, Doc &source);
  void navigateBack();

  void togglePanel();

  // ---------------------------------------------------------- Status and tabs
  void updateStatus();

  void updateLabels();

  void refreshAll();

  static void error(const char *title, const std::string &msg);

  // ---------------------------------------------------------- Directory tree
  void forgetChildren(Fl_Tree_Item *it);
  void removeTreeItem(Fl_Tree_Item *item);

  void requestDirectory(Fl_Tree_Item *item);
  bool applyListing(const fs::path &directory, const workspace_files::Listing &listing);
  void loadTree();
  void revealCurrentFile();
  void advanceTreeReveal();
  void refreshGit();
  void updateGit();
  void labelTreeItem(Fl_Tree_Item *item);
  void refreshTree(const fs::path &directory = {});
  void moveTreeItem(const fs::path &from, const fs::path &to);
  void updateTreePaths(Fl_Tree_Item *item, const fs::path &path);
  static void treeTimer(void *app);
  void treeMenu(Fl_Tree_Item *item, bool pointer, bool newOnly = false);
  void fileTreeCommand(Cmd command);
  bool fileTreeCommandAvailable(Cmd command);
  void finishTreeOperation();
  void moveOpenDocuments(const fs::path &from, const fs::path &to);
  void reconcileDeletedDocuments(const fs::path &from);

  void activate(Fl_Tree_Item *item, bool toggleDir);

  void treeEvent();

  bool setWorkspace(const fs::path &p);

  void chooseWorkspace();

  // ---------------------------------------------------------- Find / replace / go to line
  void buildFindDialog();

  void showFind(bool replace);
  void findInFiles();

  // Text copy used for matching (case-insensitive folds ASCII only, byte length unchanged)
  std::string searchable(const char *s);
  bool find(bool forward);

  void replaceOne();

  void replaceAll();

  void gotoLine();

  static App *instance;
};
