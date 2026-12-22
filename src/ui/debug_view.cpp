#include "app.hpp"
#include "picker.hpp"

namespace {
const char *statusText(debug::Status status) {
  switch (status) {
    case debug::Status::Idle: return tr("Debug session idle");
    case debug::Status::Starting: return tr("Starting GDB...");
    case debug::Status::Running: return tr("Debugged program running");
    case debug::Status::Paused: return tr("Debugged program paused");
    case debug::Status::Stopping: return tr("Stopping debugger...");
    case debug::Status::Exited: return tr("Debug session ended");
    case debug::Status::Failed: return tr("Debug session failed");
  }
  return "";
}

bool sameLocation(const project::Location &a, const project::Location &b) {
  return a.line == b.line && a.file == b.file;
}

std::string locationText(const project::Location &location, const fs::path &root) {
  if (!location) return {};
  const auto file = location.file.lexically_relative(root);
  return u8(file.empty() ? location.file : file) + ':' + std::to_string(location.line);
}
} // namespace

std::vector<int> editorBreakpoints(const Editor *editor) {
  const auto *app = App::instance;
  std::vector<int> lines;
  if (!app || app->breakpoints.empty()) return lines;
  for (const auto &doc : app->docs) {
    if (doc->editor != editor) continue;
    for (const auto &point : app->breakpoints)
      if (point.file == doc->path && point.line <= doc->lineCount) lines.push_back(point.line);
    break;
  }
  return lines;
}

bool App::debugActive() const {
  return debugStatus == debug::Status::Starting || debugStatus == debug::Status::Running ||
         debugStatus == debug::Status::Paused || debugStatus == debug::Status::Stopping;
}

void App::debugEvents() {
  for (auto &event : debugger.take()) {
    switch (event.kind) {
      case debug::Event::Kind::Output: {
        std::istringstream output(event.text);
        std::string line;
        while (std::getline(output, line)) {
          if (!line.empty() && line.back() == '\r') line.pop_back();
          appendTaskOutput(line);
        }
        break;
      }
      case debug::Event::Kind::State: {
        if (debugStatus == debug::Status::Stopping &&
            (event.status == debug::Status::Paused || event.status == debug::Status::Running)) break;
        debugStatus = event.status;
        const auto *label = statusText(debugStatus);
        if (taskStatus) taskStatus->copy_label(label);
        if (!event.text.empty()) appendTaskOutput(tr(event.text.c_str()));
        if (debugStatus != debug::Status::Paused) debugSnapshot = {debug::Event::Kind::Snapshot};
        if (!debugActive()) installedBreakpoints.clear();
        break;
      }
      case debug::Event::Kind::Snapshot:
        if (debugStatus != debug::Status::Paused) break;
        debugSnapshot = std::move(event);
        if (debugSnapshot.location) {
          appendTaskOutput(message("Paused at {0}", {locationText(debugSnapshot.location, workspace)}),
                           debugSnapshot.location);
          jumpToProjectLocation(debugSnapshot.location);
        }
        break;
      case debug::Event::Kind::Breakpoints:
        if (debugActive()) installedBreakpoints = std::move(event.breakpoints);
        break;
    }
  }
}

void App::debugCommand(Cmd command) {
  switch (command) {
    case CMD_DEBUG_CONTINUE: debugger.control(debug::Control::Continue); break;
    case CMD_DEBUG_PAUSE: debugger.control(debug::Control::Pause); break;
    case CMD_DEBUG_NEXT: debugger.control(debug::Control::StepOver); break;
    case CMD_DEBUG_STEP: debugger.control(debug::Control::StepInto); break;
    case CMD_DEBUG_FINISH: debugger.control(debug::Control::StepOut); break;
    case CMD_DEBUG_STOP:
      if (debugActive()) {
        debugStatus = debug::Status::Stopping;
        debugger.control(debug::Control::Stop);
      }
      break;
    case CMD_DEBUG_BREAKPOINT: {
      const auto *doc = current();
      if (!doc || doc->path.empty()) {
        error(tr("Debug"), tr("Save the file before setting a breakpoint."));
        break;
      }
      toggleBreakpoint(*doc, doc->text->count_lines(0, doc->editor->sourceCursor()) + 1);
      break;
    }
    case CMD_DEBUG_BREAKPOINTS: {
      const auto requested = breakpoints;
      std::vector<PickerRow> rows;
      for (size_t i = 0; i < requested.size(); ++i) {
        const auto &source = requested[i];
        const auto installed = std::find_if(installedBreakpoints.begin(), installedBreakpoints.end(),
                  [&](const auto &item) { return sameLocation(source, item.requested); });
        const auto detail = installed != installedBreakpoints.end() && installed->resolved
                          ? locationText(installed->resolved, workspace) : tr("Pending");
        rows.push_back({static_cast<int>(i + 1), locationText(source, workspace), detail});
      }
      if (auto result = pick(tr("Breakpoints"), std::move(rows)))
        jumpToProjectLocation(requested[static_cast<size_t>(*result - 1)]);
      break;
    }
    case CMD_DEBUG_INSPECT: {
      const auto snapshot = debugSnapshot;
      std::vector<PickerRow> rows;
      for (size_t i = 0; i < snapshot.stack.size(); ++i) {
        const auto &frame = snapshot.stack[i];
        rows.push_back({static_cast<int>(i + 1), frame.function, locationText(frame.source, workspace),
                        static_cast<bool>(frame.source)});
      }
      for (const auto &[name, value] : snapshot.locals)
        rows.push_back({0, name, value, false});
      if (auto result = pick(tr("Call Stack and Locals"), std::move(rows)); result && *result > 0)
        jumpToProjectLocation(snapshot.stack[static_cast<size_t>(*result - 1)].source);
      break;
    }
    default: break;
  }
}

void App::toggleBreakpoint(const Doc &doc, int line) {
  const project::Location location{doc.path, line, 1};
  const auto matches = [&](const auto &other) { return sameLocation(other, location); };
  const auto item = std::find_if(breakpoints.begin(), breakpoints.end(), matches);
  const bool added = item == breakpoints.end();
  if (added) {
    breakpoints.push_back(location);
    appendTaskOutput(tr("Breakpoint added."), location);
  } else {
    breakpoints.erase(item);
    appendTaskOutput(tr("Breakpoint removed."), location);
  }
  if (debugCoordinatesInUse()) {
    if (editedDebugSources.contains(doc.path)) {
      appendTaskOutput(tr("Breakpoint change will take effect after rebuilding."));
    } else {
      std::erase_if(debugBreakpoints, matches);
      if (added) debugBreakpoints.push_back(location);
      if (debugActive()) debugger.breakpoints(debugBreakpoints);
    }
  }
  doc.editor->redraw();
}
