#include "child_process.hpp"

#include <uv.h>

#include <array>
#include <csignal>
#include <utility>

struct ChildProcess::State {
  uv_loop_t loop{};
  uv_pipe_t input{}, output{};
  uv_process_t process{};
  bool alive = false;
  std::array<char, 65536> buffer{};
  std::string received;

  State() { uv_loop_init(&loop); }

  ~State() {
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
  stdio[2].flags = UV_IGNORE; // stderr is separate from LSP stdout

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
  options.exit_cb = [](uv_process_t *child, int64_t, int) {
    static_cast<State *>(child->data)->alive = false;
    uv_close(reinterpret_cast<uv_handle_t *>(child), nullptr);
  };
  if (uv_spawn(&s.loop, &s.process, &options) != 0) {
    uv_close(reinterpret_cast<uv_handle_t *>(&s.process), nullptr);
    return false;
  }
  s.alive = true;
  return uv_read_start(reinterpret_cast<uv_stream_t *>(&s.output),
    [](uv_handle_t *handle, size_t, uv_buf_t *buffer) {
      auto &read = static_cast<State *>(handle->data)->buffer;
      *buffer = uv_buf_init(read.data(), static_cast<unsigned>(read.size()));
    },
    [](uv_stream_t *stream, ssize_t count, const uv_buf_t *buffer) {
      if (count > 0) {
        static_cast<State *>(stream->data)->received.append(buffer->base, static_cast<size_t>(count));
      } else if (count < 0) {
        uv_close(reinterpret_cast<uv_handle_t *>(stream), nullptr);
      }
    }) == 0;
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
