#include "child_process.hpp"
#include "process_tree.hpp"

#include <uv.h>

#include <array>
#include <csignal>
#include <utility>

struct ChildProcess::State {
  uv_loop_t loop{};
  uv_pipe_t input{}, output{}, errors{};
  uv_process_t process{};
  bool alive = false;
  bool outputOpen = false, errorsOpen = false;
  std::optional<Exit> result;
  std::unique_ptr<ProcessTree> tree;
  std::string failure;
  std::array<char, 65536> buffer{};
  std::string received, receivedErrors;

  State() { uv_loop_init(&loop); }

  ~State() {
    if (tree && (alive || outputOpen || errorsOpen)) tree->terminate(true);
    if (alive) uv_process_kill(&process, SIGKILL);
    uv_walk(&loop, [](uv_handle_t *handle, void *) {
      if (handle->type != UV_PROCESS && !uv_is_closing(handle)) uv_close(handle, nullptr);
    }, nullptr);
    uv_run(&loop, UV_RUN_DEFAULT);
    uv_loop_close(&loop);
  }
};

ChildProcess::ChildProcess() : state(std::make_unique<State>()) {}
ChildProcess::~ChildProcess() = default;

bool ChildProcess::start(const std::vector<std::string> &args, const fs::path &directory) {
  return start(args, directory, {});
}

bool ChildProcess::start(const std::vector<std::string> &args, const fs::path &directory,
                         const Options &config) {
  if (args.empty()) return false;
  auto &s = *state;
  uv_pipe_init(&s.loop, &s.input, 0);
  uv_pipe_init(&s.loop, &s.output, 0);
  s.output.data = &s;
  s.process.data = &s;
  uv_stdio_container_t stdio[3]{};
  stdio[0].flags = static_cast<uv_stdio_flags>(UV_CREATE_PIPE | UV_READABLE_PIPE);
  stdio[0].data.stream = reinterpret_cast<uv_stream_t *>(&s.input);
  stdio[1].flags = static_cast<uv_stdio_flags>(UV_CREATE_PIPE | UV_WRITABLE_PIPE);
  stdio[1].data.stream = reinterpret_cast<uv_stream_t *>(&s.output);
  if (config.captureErrors) {
    uv_pipe_init(&s.loop, &s.errors, 0);
    s.errors.data = &s;
    stdio[2].flags = static_cast<uv_stdio_flags>(UV_CREATE_PIPE | UV_WRITABLE_PIPE);
    stdio[2].data.stream = reinterpret_cast<uv_stream_t *>(&s.errors);
  }

  std::vector<char *> argv;
  for (const auto &arg : args) argv.push_back(const_cast<char *>(arg.c_str()));
  argv.push_back(nullptr);
  const auto cwd = u8(directory);
  uv_process_options_t options{};
  options.file = argv[0];
  options.args = argv.data();
  options.cwd = cwd.empty() ? nullptr : cwd.c_str();
  options.stdio = stdio;
  options.stdio_count = 3;
  options.flags = UV_PROCESS_WINDOWS_HIDE;
  if (config.processTree) options.flags |= UV_PROCESS_DETACHED;
  options.exit_cb = [](uv_process_t *child, int64_t code, int signal) {
    auto &state = *static_cast<State *>(child->data);
    state.alive = false;
    state.result = Exit{code, signal};
    uv_close(reinterpret_cast<uv_handle_t *>(child), nullptr);
  };
  std::vector<std::string> environment;
  std::vector<char *> env;
  if (!config.environment.empty()) {
    uv_env_item_t *items = nullptr;
    int count = 0;
    const int status = uv_os_environ(&items, &count);
    if (status < 0) {
      s.failure = uv_strerror(status);
      return false;
    }
    for (int i = 0; i < count; ++i) {
      if (!config.environment.count(items[i].name))
        environment.emplace_back(std::string(items[i].name) + "=" + items[i].value);
    }
    uv_os_free_environ(items, count);
    for (const auto &[key, value] : config.environment) environment.push_back(key + "=" + value);
    for (auto &item : environment) env.push_back(item.data());
    env.push_back(nullptr);
    options.env = env.data();
  }
  const int status = uv_spawn(&s.loop, &s.process, &options);
  if (status != 0) {
    s.failure = uv_strerror(status);
    uv_close(reinterpret_cast<uv_handle_t *>(&s.process), nullptr);
    return false;
  }
  s.alive = true;
  if (config.processTree) {
    s.tree = std::make_unique<ProcessTree>();
    if (!s.tree->attach(s.process)) {
      s.failure = "Cannot attach the process to a job";
      return false;
    }
  }
  auto read = [](uv_pipe_t &pipe) {
    return uv_read_start(reinterpret_cast<uv_stream_t *>(&pipe),
    [](uv_handle_t *handle, size_t, uv_buf_t *buffer) {
      auto &read = static_cast<State *>(handle->data)->buffer;
      *buffer = uv_buf_init(read.data(), static_cast<unsigned>(read.size()));
    },
    [](uv_stream_t *stream, ssize_t count, const uv_buf_t *buffer) {
      auto &state = *static_cast<State *>(stream->data);
      const bool errors = stream == reinterpret_cast<uv_stream_t *>(&state.errors);
      if (count > 0) {
        (errors ? state.receivedErrors : state.received).append(buffer->base, static_cast<size_t>(count));
      } else if (count < 0) {
        (errors ? state.errorsOpen : state.outputOpen) = false;
        uv_close(reinterpret_cast<uv_handle_t *>(stream), nullptr);
      }
    });
  };
  const int outputStatus = read(s.output);
  const int errorStatus = config.captureErrors ? read(s.errors) : 0;
  s.outputOpen = outputStatus == 0;
  s.errorsOpen = config.captureErrors && errorStatus == 0;
  if (outputStatus || errorStatus) s.failure = uv_strerror(outputStatus ? outputStatus : errorStatus);
  return s.failure.empty();
}

bool ChildProcess::send(std::string message) {
  constexpr size_t limit = 16 * 1024 * 1024;
  auto *input = reinterpret_cast<uv_stream_t *>(&state->input);
  if (!running() || message.size() > limit ||
      uv_stream_get_write_queue_size(input) + message.size() > limit)
    return false;
  struct Write {
    uv_write_t request{};
    std::string data;
  };
  auto write = std::make_unique<Write>();
  write->data = std::move(message);
  write->request.data = write.get();
  auto buffer = uv_buf_init(write->data.data(), static_cast<unsigned>(write->data.size()));
  if (uv_write(&write->request, input, &buffer, 1, [](uv_write_t *request, int) {
        delete static_cast<Write *>(request->data);
      }) != 0)
    return false;
  write.release();
  return true;
}

std::string ChildProcess::poll() {
  uv_run(&state->loop, UV_RUN_NOWAIT);
  return std::exchange(state->received, {});
}

bool ChildProcess::running() const { return state->alive; }
bool ChildProcess::finished() const {
  return state->result && !state->outputOpen && !state->errorsOpen;
}
std::string ChildProcess::takeErrors() { return std::exchange(state->receivedErrors, {}); }
std::optional<ChildProcess::Exit> ChildProcess::exit() const { return state->result; }
std::string ChildProcess::error() const { return state->failure; }
void ChildProcess::terminate(bool force) {
  if (state->tree) state->tree->terminate(force);
  else if (state->alive) uv_process_kill(&state->process, force ? SIGKILL : SIGTERM);
}
