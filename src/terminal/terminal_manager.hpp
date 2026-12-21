#pragma once

#include "terminal_session.hpp"

#include <algorithm>

namespace terminal {

class TerminalManager {
public:
  ~TerminalManager() {
    for (auto &session : sessions) stop(*session);
  }

  TerminalSession *add(std::filesystem::path directory, std::string shell, std::function<void()> changed) {
    if (sessions.size() >= 16) return nullptr;
    sessions.push_back(std::make_unique<TerminalSession>(std::move(directory), std::move(shell),
                                                        std::move(changed)));
    return sessions.back().get();
  }

  std::string restart(TerminalSession &session, const TerminalSettings &settings) {
    stop(session);
    return session.start(settings);
  }

  void close(TerminalSession &session) {
    stop(session);
    sessions.erase(std::remove_if(sessions.begin(), sessions.end(), [&](const auto &current) {
      return current.get() == &session;
    }), sessions.end());
  }

private:
  void stop(TerminalSession &session) {
    retired.erase(std::remove_if(retired.begin(), retired.end(),
                                [](const auto &process) { return process->finished(); }), retired.end());
    if (auto process = session.stop()) retired.push_back(std::move(process));
  }

  std::vector<std::unique_ptr<PtyProcess>> retired;
  std::vector<std::unique_ptr<TerminalSession>> sessions;
};

} // namespace terminal
