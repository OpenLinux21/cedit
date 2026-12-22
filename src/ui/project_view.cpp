#include "app.hpp"
#include "picker.hpp"

#include <FL/Fl_Choice.H>
#include <FL/Fl_Multiline_Input.H>

namespace {
class ProfileDialog {
public:
  Fl_Double_Window window;
  Fl_Return_Button save{508, 0, 100, 30, tr("Save")};
  Fl_Button cancel{398, 0, 100, 30, tr("Cancel")};
  bool accepted = false;
  int nextY = 14;

  explicit ProfileDialog(const char *title) : window(620, 150, title) {
    save.callback([](Fl_Widget *, void *data) {
      auto &self = *static_cast<ProfileDialog *>(data);
      self.accepted = true;
      self.window.hide();
    }, this);
    cancel.callback([](Fl_Widget *, void *data) { static_cast<ProfileDialog *>(data)->window.hide(); }, this);
  }

  Fl_Input &field(const char *label, const std::string &value, int lines = 1) {
    const int height = lines == 1 ? 27 : 20 * lines;
    auto *input = lines == 1 ? new Fl_Input(220, nextY, 388, height, tr(label))
                            : new Fl_Multiline_Input(220, nextY, 388, height, tr(label));
    input->value(value.c_str());
    nextY += height + 8;
    return *input;
  }

  bool show() {
    window.end();
    save.position(508, nextY);
    cancel.position(398, nextY);
    window.size(620, nextY + 45);
    window.set_modal();
    window.show();
    while (window.shown()) Fl::wait();
    return accepted;
  }
};

ProjectSettings &profiles(App &app) { return app.settings.projects[u8(app.workspace)]; }

std::string variableLines(const std::map<std::string, std::string> &variables) {
  std::string lines;
  for (const auto &[name, value] : variables) lines += name + '=' + value + '\n';
  return lines;
}

bool readVariables(const char *text, std::map<std::string, std::string> &variables) {
  std::istringstream input(text);
  std::string line;
  while (std::getline(input, line)) {
    if (line.empty()) continue;
    const auto equals = line.find('=');
    if (equals == 0 || equals == std::string::npos ||
        line.substr(0, equals).find_first_of(" \t\r") != std::string::npos)
      return false;
    variables[line.substr(0, equals)] = line.substr(equals + 1);
  }
  return true;
}

void editBuildProfile(App &app) {
  auto &settings = profiles(app);
  const auto selected = pick(tr("Build Configuration"),
                             {{1, "Debug", {}}, {2, "Release", {}}});
  if (!selected) return;
  const std::string name = *selected == 1 ? "Debug" : "Release";
  const auto saved = settings.builds.find(name);
  auto profile = saved == settings.builds.end() ? project::BuildProfile{} : saved->second;
  profile.configuration = name;
  ProfileDialog dialog(tr("Build Configuration"));
  auto *system = new Fl_Choice(220, dialog.nextY, 388, 27, tr("Build system"));
  const char *names[] = {tr("Automatic"), "CMake", "GNU Make"};
  for (const auto *label : names) system->add(label);
  system->value(static_cast<int>(profile.system));
  dialog.nextY += 35;
  auto &target = dialog.field("Build target", profile.target);
  auto &directory = dialog.field("Build directory", u8(profile.directory));
  auto &preset = dialog.field("CMake configure preset", profile.preset);
  auto &generator = dialog.field("CMake generator", profile.generator);
  auto &toolchain = dialog.field("CMake toolchain file", u8(profile.toolchain));
  auto &cc = dialog.field("C compiler", profile.cCompiler);
  auto &cxx = dialog.field("C++ compiler", profile.cxxCompiler);
  auto &variables = dialog.field("Build variables (NAME=value)", variableLines(profile.variables), 4);
  if (!dialog.show()) return;
  profile.system = static_cast<project::System>(system->value());
  profile.target = target.value();
  profile.directory = fromU8(directory.value());
  profile.preset = preset.value();
  profile.generator = generator.value();
  profile.toolchain = fromU8(toolchain.value());
  profile.cCompiler = cc.value();
  profile.cxxCompiler = cxx.value();
  profile.variables.clear();
  if (!readVariables(variables.value(), profile.variables)) {
    App::error(tr("Build Configuration"), tr("Enter variables as NAME=value."));
    return;
  }
  settings.builds[name] = std::move(profile);
  settings.configuration = name;
  app.inspectProject(true);
}

void editRunProfile(App &app) {
  auto &settings = profiles(app);
  std::vector<std::string> names;
  std::vector<PickerRow> rows{{0, tr("New run profile..."), {}}};
  for (const auto &[name, run] : settings.runs) {
    names.push_back(name);
    rows.push_back({static_cast<int>(names.size()), name,
                    run.target.empty() ? u8(run.program) : run.target});
  }
  const auto selected = pick(tr("Run Profiles"), std::move(rows));
  if (!selected) return;
  const std::string current = *selected ? names[static_cast<size_t>(*selected - 1)] : "";
  const auto it = settings.runs.find(current);
  const auto profile = it == settings.runs.end() ? project::RunProfile{} : it->second;
  ProfileDialog dialog(tr("Run Profile"));
  auto &name = dialog.field("Profile name", current.empty() ? settings.runProfile : current);
  auto &target = dialog.field("Executable target", profile.target);
  auto &program = dialog.field("Executable path", u8(profile.program));
  auto &directory = dialog.field("Working directory", u8(profile.directory));
  std::string arguments;
  for (const auto &argument : profile.arguments) arguments += argument + '\n';
  auto &args = dialog.field("Arguments (one per line)", arguments, 5);
  auto &env = dialog.field("Environment (NAME=value)", variableLines(profile.environment), 5);
  if (!dialog.show()) return;
  if (!*name.value()) {
    App::error(tr("Run Profile"), tr("Enter a profile name."));
    return;
  }
  project::RunProfile result;
  result.target = target.value();
  result.program = fromU8(program.value());
  result.directory = fromU8(directory.value());
  std::istringstream argLines(args.value());
  std::string line;
  while (std::getline(argLines, line)) result.arguments.push_back(line);
  if (!readVariables(env.value(), result.environment)) {
    App::error(tr("Run Profile"), tr("Enter variables as NAME=value."));
    return;
  }
  settings.runProfile = name.value();
  settings.runs[settings.runProfile] = std::move(result);
}
} // namespace

project::Request App::projectRequest(project::Action action) {
  const auto saved = settings.projects.find(u8(workspace));
  if (saved == settings.projects.end()) return {workspace, {}, {}, action};
  const auto &preferences = saved->second;
  const auto buildProfile = preferences.builds.find(preferences.configuration);
  auto build = buildProfile == preferences.builds.end() ? project::BuildProfile{} : buildProfile->second;
  build.configuration = preferences.configuration;
  const auto run = preferences.runs.find(preferences.runProfile);
  return {workspace, std::move(build),
          run == preferences.runs.end() ? project::RunProfile{} : run->second, action};
}

void App::inspectProject(bool profileChanged) {
  projectBusy = false;
  debugBuildPending = false;
  if (profileChanged && projectModel) {
    const bool resetAnalysis = !projectModel->database.empty() && !customCompilationDirectory;
    projectModel.reset();
    if (resetAnalysis) configureAnalysis();
  }
  projectJobs.submit(projectRequest(project::Action::Inspect));
}

void App::jumpToProjectLocation(const project::Location &location) {
  if (location && openFile(location.file))
    if (auto *doc = current()) jumpTo(*doc, location.line, location.column);
}

void App::showTaskLog() {
  if (!body->buildPane) {
    Fl_Group *previous = Fl_Group::current();
    body->begin();
    auto *pane = new Fl_Group(0, 0, 820, 220);
    body->buildPane = pane;
    taskStatus = new Fl_Box(8, 4, 800, 24, tr("Build"));
    taskStatus->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    taskLog = new Problems(8, 30, 804, 150);
    taskLog->textfont(FL_COURIER);
    taskLog->format_char(0);
    taskLog->when(FL_WHEN_NEVER);
    taskLog->callback([](Fl_Widget *, void *data) {
      auto &app = *static_cast<App *>(data);
      const auto line = app.taskLog->value();
      if (line > 0 && static_cast<size_t>(line) <= app.taskLocations.size())
        app.jumpToProjectLocation(app.taskLocations[static_cast<size_t>(line - 1)]);
    }, this);
    auto *input = new Fl_Input(111, 185, 585, 28, tr("Program input"));
    input->when(FL_WHEN_ENTER_KEY_ALWAYS);
    input->callback([](Fl_Widget *widget, void *data) {
      auto &field = *static_cast<Fl_Input *>(widget);
      auto &app = *static_cast<App *>(data);
      auto input = std::string(field.value()) + '\n';
      if (app.debugActive()) app.debugger.send(std::move(input));
      else if (app.projectBusy) app.projectJobs.send(std::move(input));
      field.value("");
    }, this);
    auto *cancel = new Fl_Button(704, 185, 108, 28, tr("Cancel Task"));
    cancel->callback([](Fl_Widget *, void *data) { static_cast<App *>(data)->command(CMD_CANCEL_BUILD); }, this);
    pane->end();
    pane->resizable(taskLog);
    Fl_Group::current(previous);
    taskLog->color(uiColor(ProblemsBg));
    taskLog->textcolor(fl_contrast(FL_FOREGROUND_COLOR, uiColor(ProblemsBg)));
    taskLog->selection_color(uiColor(SelectionBg));
  }
  body->bottom = BottomPane::Build;
  setToggle(CMD_PANEL, false);
  setToggle(CMD_TERMINAL, false);
  body->layout();
}

void App::appendTaskOutput(const std::string &text, project::Location location) {
  if (!taskLog) return;
  constexpr size_t limit = 10000;
  if (taskLocations.size() >= limit) {
    constexpr int trim = 1000;
    for (int i = 0; i < trim; ++i) taskLog->remove(1);
    taskLocations.erase(taskLocations.begin(), taskLocations.begin() + trim);
  }
  taskLog->add(text.c_str());
  taskLocations.push_back(std::move(location));
  taskLog->bottomline(taskLog->size());
}

void App::projectTimer(void *data) {
  auto &app = *static_cast<App *>(data);
  const bool busy = app.projectBusy;
  const auto debug = app.debugStatus;
  std::shared_ptr<const project::Launch> launch;
  for (const auto &event : app.projectJobs.take()) {
    switch (event.kind) {
      case project::Event::Kind::Output:
        if (app.projectBusy) {
          std::istringstream lines(event.text);
          std::string line;
          while (std::getline(lines, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            app.appendTaskOutput(tr(line.c_str()), event.location);
          }
        }
        break;
      case project::Event::Kind::Metadata: {
        const auto old = app.projectModel;
        app.projectModel = event.model;
        if (!app.customCompilationDirectory &&
            (!old || event.model->database != old->database ||
             event.model->configuration != old->configuration))
          app.configureAnalysis();
        break;
      }
      case project::Event::Kind::Finished:
        if (!event.success || event.cancelled) launch.reset();
        if (app.projectBusy) {
          const auto status = event.cancelled ? tr("Task cancelled") :
                              event.success ? tr("Task succeeded") : tr("Task failed");
          const auto summary = message("{0} ({1} ms)", {status, std::to_string(event.elapsed.count())});
          app.taskStatus->copy_label(summary.c_str());
          app.appendTaskOutput(summary);
        }
        app.projectBusy = false;
        app.debugBuildPending = false;
        break;
      case project::Event::Kind::DebugLaunch:
        launch = event.launch;
        break;
    }
  }
  if (launch) {
    app.debugStatus = debug::Status::Starting;
    app.debugger.start(*launch, app.debugBreakpoints);
  }
  app.debugEvents();
  if (busy != app.projectBusy || debug != app.debugStatus) app.updateToolbar();
  Fl::repeat_timeout(0.06, projectTimer, data);
}

void App::projectCommand(Cmd command) {
  if (workspace.empty()) return;
  if (command == CMD_CANCEL_BUILD) {
    if (debugActive()) debugCommand(CMD_DEBUG_STOP);
    else if (projectBusy) projectJobs.cancel();
    return;
  }
  if (command == CMD_BUILD_LOG) {
    if (body->bottom == BottomPane::Build) {
      body->bottom = BottomPane::None;
      body->layout();
      focusEditorOrTree();
    } else {
      showTaskLog();
      taskLog->take_focus();
    }
    return;
  }
  if (projectBusy || debugActive()) {
    showTaskLog();
    return;
  }
  if (command == CMD_BUILD_PROFILE) return editBuildProfile(*this);
  if (command == CMD_SELECT_BUILD_CONFIGURATION) {
    auto &preferences = profiles(*this);
    const auto selected = pick(tr("Select Build Configuration"), {{1, "Debug", {}}, {2, "Release", {}}});
    if (selected) {
      const std::string configuration = *selected == 1 ? "Debug" : "Release";
      if (configuration != preferences.configuration) {
        preferences.configuration = configuration;
        inspectProject(true);
      }
    }
    return;
  }
  if (command == CMD_RUN_PROFILE) return editRunProfile(*this);
  if (command == CMD_BUILD_TARGET || command == CMD_PROJECT_INFO) {
    const auto model = projectModel;
    std::vector<PickerRow> rows;
    if (command == CMD_BUILD_TARGET) rows.push_back({0, tr("Default target"), {}});
    if (model) {
      std::map<std::string, std::string> names;
      for (const auto &target : model->targets) names[target.id] = target.name;
      for (size_t i = 0; i < model->targets.size(); ++i) {
        const auto &target = model->targets[i];
        auto detail = target.project.empty() ? target.type : target.project + ": " + target.type;
        const auto directory = target.sourceDirectory.lexically_relative(workspace);
        if (!directory.empty() && directory != ".") detail += " — " + u8(directory);
        for (const auto &dependency : target.dependencies)
          detail += " " + (names.count(dependency) ? names.at(dependency) : dependency);
        rows.push_back({static_cast<int>(i + 1), target.name, std::move(detail)});
      }
    }
    if (rows.empty() || (command == CMD_BUILD_TARGET && rows.size() == 1)) {
      error(tr("Build Target"), tr("Configure the project to enumerate its targets, or enter a target in Build Configuration."));
      return;
    }
    const auto selected = pick(command == CMD_BUILD_TARGET ? tr("Build Target") : tr("Project Structure"),
                               std::move(rows));
    if (!selected) return;
    if (command == CMD_BUILD_TARGET) {
      auto &settings = profiles(*this);
      settings.builds[settings.configuration].target =
          *selected ? model->targets[static_cast<size_t>(*selected - 1)].name : "";
    } else {
      const auto &target = model->targets[static_cast<size_t>(*selected - 1)];
      std::vector<PickerRow> sources;
      for (size_t i = 0; i < target.sources.size(); ++i) {
        const auto &file = target.sources[i];
        sources.push_back({static_cast<int>(i + 1), u8(file.lexically_relative(workspace)), {}});
      }
      if (auto source = pick(target.name.c_str(), std::move(sources)))
        openFile(target.sources[static_cast<size_t>(*source - 1)]);
    }
    return;
  }
  project::Action action = project::Action::Build;
  if (command == CMD_CONFIGURE_PROJECT) action = project::Action::Configure;
  if (command == CMD_CAPTURE_DATABASE) action = project::Action::CaptureDatabase;
  if (command == CMD_RUN) action = project::Action::Run;
  if (command == CMD_BUILD_RUN) action = project::Action::BuildRun;
  if (command == CMD_DEBUG_START) {
#ifdef _WIN32
    error(tr("Debug"), tr("GDB program terminals are unavailable on this platform."));
    return;
#else
    action = project::Action::BuildDebug;
#endif
  }
  if (action != project::Action::Run) {
    saveAll();
    if (std::any_of(docs.begin(), docs.end(), [](const auto &doc) { return doc->modified; })) return;
  }
  showTaskLog();
  taskLog->clear();
  taskLocations.clear();
  taskStatus->copy_label(tr("Task running..."));
  projectBusy = true;
  debugBuildPending = action == project::Action::BuildDebug;
  if (debugBuildPending) {
    debugBreakpoints = breakpoints;
    editedDebugSources.clear();
  }
  projectJobs.submit(projectRequest(action));
}
