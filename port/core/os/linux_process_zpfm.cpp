// Other programs started and watched on Linux (port/abi/linux/zpfm_linux_process.h).
#include "os_edge.hpp"
#include "../../abi/linux/zpfm_linux_process.h"
#include "../../abi/launch/zpfm_external.h"
#include "system_result.hpp"
#include "../models/text.hpp"
#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <string>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vector>

extern char **environ;

struct ZpfProcess {
  pid_t pid = -1;
  int pidfd = -1;
  int output = -1;
  bool ended = false;
  int64_t status = 0;
  ~ZpfProcess() {
    if (pidfd >= 0)
      ::close(pidfd);
    if (output >= 0)
      ::close(output);
  }
};

namespace {
constexpr int64_t kOutput = 4096;
// A temporary file without a name for a program's error output: in TMPDIR
// when it is absolute, else /tmp. -1 with errno.
int nameless() {
  std::string folder;
  if (!zpf::os::getenv("TMPDIR", folder) || folder.empty() || folder[0] != '/')
    folder = "/tmp";
  int fd = zpf::os::open(folder.c_str(), O_TMPFILE | O_RDWR | O_CLOEXEC, 0600);
  if (fd >= 0 || (errno != EOPNOTSUPP && errno != EISDIR && errno != EINVAL))
    return fd;
  // A filesystem without O_TMPFILE: a name of its own, gone at once.
  std::string path = folder + "/zpf-output-XXXXXX";
  fd = zpf::os::mkostemp(path, O_CLOEXEC);
  if (fd >= 0)
    zpf::os::unlink(path.c_str());
  return fd;
}
int64_t ended(ZpfProcess *p, int raw) {
  p->ended = true;
  p->status = WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? -WTERMSIG(raw) : 0;
  if (p->pidfd >= 0) {
    ::close(p->pidfd);
    p->pidfd = -1;
  }
  return 1;
}
// Collects the end without waiting: 1 ended, 0 runs, -1 with errno.
int collect(ZpfProcess *p) {
  int raw = 0;
  for (;;) {
    const pid_t r = ::waitpid(p->pid, &raw, WNOHANG);
    if (r == p->pid)
      return int(ended(p, raw));
    if (r == 0)
      return 0;
    if (errno != EINTR)
      return -1;
  }
}
int64_t now() {
  struct timespec t{};
  ::clock_gettime(CLOCK_MONOTONIC, &t);
  return int64_t(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
}
} // namespace

extern "C" int64_t zpf_process_abi_version(void) {
  return ZPF_PROCESS_ABI_VERSION;
}

extern "C" int64_t zpf_process_start(const char *program, const char *const *argv, int64_t argc,
                                     const char *folder, int64_t flags, ZpfProcess **out, int64_t *error) {
  return zpf_process_start_with(program, argv, argc, folder, nullptr, flags, out, error);
}

extern "C" int64_t zpf_process_start_with(const char *program, const char *const *argv, int64_t argc,
                                          const char *folder, const char *const *environment, int64_t flags,
                                          ZpfProcess **out, int64_t *error) {
  int64_t ignored = 0;
  int64_t &failure = error ? *error : ignored;
  failure = 0;
  if (!program || program[0] != '/' || !argv || argc < 1 || !out || (flags & ~ZPF_PROCESS_KEEP_OUTPUT))
    return ZPFM_ERR_INVALID_ARG;
  for (int64_t i = 0; i < argc; ++i)
    if (!argv[i])
      return ZPFM_ERR_INVALID_ARG;
  for (auto *each = environment; each && *each; ++each)
    if (!std::strchr(*each, '=') || **each == '=')
      return ZPFM_ERR_INVALID_ARG;
  *out = nullptr;
  return zpf::entry([&]() -> int64_t {
    // Built here, never by changing 7zpfm's own environment: workers may run.
    std::vector<char *> variables;
    for (auto *each = environment; each && *each; ++each)
      variables.push_back(const_cast<char *>(*each));
    const size_t added = variables.size();
    for (char **each = environ; added && *each; ++each) {
      bool replaced = false;
      for (size_t i = 0; i < added && !replaced; ++i)
        replaced =
            !std::strncmp(*each, variables[i], size_t(std::strchr(variables[i], '=') - variables[i]) + 1);
      if (!replaced)
        variables.push_back(*each);
    }
    variables.push_back(nullptr);
    std::vector<char *> args;
    for (int64_t i = 0; i < argc; ++i)
      args.push_back(const_cast<char *>(argv[i]));
    args.push_back(nullptr);
    std::unique_ptr<ZpfProcess> p(new ZpfProcess); // freed on every failure
    // Only the words of a failure are lost without the file: the program
    // still starts, its error output on /dev/null, as without the flag.
    if (flags & ZPF_PROCESS_KEEP_OUTPUT)
      p->output = nameless();
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    int rc = ::posix_spawn_file_actions_init(&actions);
    if (rc) {
      failure = rc;
      return zpf::system_result(ZPFM_ERR_INTERNAL, rc);
    }
    rc = ::posix_spawnattr_init(&attributes);
    if (rc) {
      ::posix_spawn_file_actions_destroy(&actions);
      failure = rc;
      return zpf::system_result(ZPFM_ERR_INTERNAL, rc);
    }
    sigset_t none, every;
    sigemptyset(&none);
    sigfillset(&every);
    if (!rc)
      rc = zpf::os::posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    if (!rc)
      rc = zpf::os::posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    if (!rc)
      rc = p->output >= 0 ? ::posix_spawn_file_actions_adddup2(&actions, p->output, 2)
                          : zpf::os::posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    if (!rc && folder)
      rc = zpf::os::posix_spawn_file_actions_addchdir_np(&actions, folder);
    if (!rc)
      rc = ::posix_spawn_file_actions_addclosefrom_np(&actions, 3);
    if (!rc)
      rc = ::posix_spawnattr_setsigmask(&attributes, &none);
    if (!rc)
      rc = ::posix_spawnattr_setsigdefault(&attributes, &every);
    if (!rc)
      // A session of its own: 7zpfm's terminal, if it has one, ends it
      // neither by Ctrl+C nor when it closes.
      rc = ::posix_spawnattr_setflags(&attributes,
                                      POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSID);
    if (!rc)
      rc = zpf::os::posix_spawn(&p->pid, program, &actions, &attributes, args.data(),
                                added ? variables.data() : environ);
    ::posix_spawnattr_destroy(&attributes);
    ::posix_spawn_file_actions_destroy(&actions);
    if (rc) {
      failure = rc;
      return rc == ENOENT ? ZPFM_ERR_NOT_FOUND : zpf::system_result(ZPFM_ERR_INTERNAL, rc);
    }
#ifdef SYS_pidfd_open
    // Not inherited by later programs: a pidfd is always close-on-exec.
    p->pidfd = int(::syscall(SYS_pidfd_open, p->pid, 0));
#endif
    *out = p.release();
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_process_fd(const ZpfProcess *process) {
  return process && !process->ended ? process->pidfd : -1;
}

extern "C" int64_t zpf_process_wait(ZpfProcess *process, int64_t timeout_ms, int64_t *status) {
  if (!process || !status || timeout_ms < -1)
    return ZPFM_ERR_INVALID_ARG;
  // The deadline stops at the clock's last value rather than pass it.
  const int64_t start = timeout_ms < 0 ? 0 : now();
  const int64_t deadline = timeout_ms < 0                   ? -1
                           : timeout_ms > INT64_MAX - start ? INT64_MAX
                                                            : start + timeout_ms;
  while (!process->ended) {
    const int r = collect(process);
    if (r < 0)
      return zpf::system_result(ZPFM_ERR_INTERNAL);
    if (r > 0)
      break;
    const int64_t left = deadline < 0 ? -1 : deadline - now();
    if (deadline >= 0 && left <= 0)
      return 0;
    if (process->pidfd >= 0) {
      struct pollfd fd{process->pidfd, POLLIN, 0};
      // poll counts in an int: a longer wait is taken in pieces, the
      // deadline looked at again after each.
      if (::poll(&fd, 1, left < 0 ? -1 : int(std::min<int64_t>(left, INT_MAX))) < 0 && errno != EINTR)
        return zpf::system_result(ZPFM_ERR_INTERNAL);
    } else {
      // No pidfd: look again every 10 ms.
      struct timespec pause{0, 10 * 1000 * 1000};
      ::nanosleep(&pause, nullptr);
    }
  }
  *status = process->status;
  return 1;
}

extern "C" int64_t zpf_process_end(ZpfProcess *process) {
  if (!process)
    return ZPFM_ERR_INVALID_ARG;
  if (process->ended)
    return ZPFM_OK;
  // Its end is not yet collected, so the number is still its own.
  if (::kill(process->pid, SIGKILL) && errno != ESRCH)
    return zpf::system_result(ZPFM_ERR_INTERNAL);
  return ZPFM_OK;
}

extern "C" int64_t zpf_process_kill(ZpfProcess *process) {
  const auto signalled = zpf_process_end(process);
  if (signalled != ZPFM_OK || process->ended)
    return signalled;
  int64_t status = 0;
  const auto r = zpf_process_wait(process, -1, &status);
  return r < 0 ? r : ZPFM_OK;
}

extern "C" int64_t zpf_process_output(const ZpfProcess *process, char *out, int64_t capacity) {
  if (!process || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  char said[kOutput];
  ssize_t n = 0;
  if (process->output >= 0)
    do
      n = ::pread(process->output, said, sizeof said, 0);
    while (n < 0 && errno == EINTR);
  if (n < 0)
    return zpf::read_result();
  return zpf::copyText(said, size_t(n), out, capacity);
}

extern "C" int64_t zpf_process_unread_text(int64_t result, ZpfTextLookup lookup, void *user, char *out,
                                           int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    char why[256] = {};
    const auto n = zpf_result_text(result, lookup, user, why, sizeof why);
    if (n < 0)
      return n;
    return zpf::copyText(t(ZPF_TEXT("Its error output could not be read: %1"), why), out, capacity);
  });
}

extern "C" void zpf_process_free(ZpfProcess *process) {
  delete process;
}

extern "C" int64_t zpf_process_status_text(int64_t status, ZpfTextLookup lookup, void *user, char *out,
                                           int64_t capacity) {
  if (capacity < 0 || (!out && capacity) || status > 255 || status < -127)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    if (status >= 0)
      return zpf::copyText(t(ZPF_TEXT("exit status %1"), std::to_string(status).c_str()), out, capacity);
    const char *name = ::strsignal(int(-status));
    const std::string signal = std::to_string(-status) + (name ? std::string(" (") + name + ")" : "");
    return zpf::copyText(t(ZPF_TEXT("ended by signal %1"), signal.c_str()), out, capacity);
  });
}

extern "C" int64_t zpf_mail_start(const char *attachment, const char *search, ZpfProcess **out,
                                  int64_t *error) {
  int64_t ignored = 0;
  int64_t &failure = error ? *error : ignored;
  failure = 0;
  if (!attachment || attachment[0] != '/' || !out)
    return ZPFM_ERR_INVALID_ARG;
  *out = nullptr;
  std::string path;
  const int64_t searched = zpf::entry([&]() -> int64_t {
    if (!search && zpf::os::getenv("PATH", path))
      search = path.c_str();
    return ZPFM_OK;
  });
  if (searched != ZPFM_OK)
    return searched;
  char program[PATH_MAX + 1] = {};
  const auto found = zpf_command_program("xdg-email", search ? search : "", program, sizeof program);
  if (found <= 0)
    return found < 0 && found != ZPFM_ERR_NOT_FOUND ? found : ZPFM_ERR_NOT_FOUND;
  if (found > int64_t(sizeof program))
    return ZPFM_ERR_NAME_TOO_LONG;
  // The path is UTF-8 already: without --utf8, xdg-email converts it from
  // the locale's character set, and under the C locale cuts it at its first
  // byte past ASCII.
  const char *argv[] = {"xdg-email", "--utf8", "--attach", attachment};
  return zpf_process_start(program, argv, 4, nullptr, ZPF_PROCESS_KEEP_OUTPUT, out, error);
}

extern "C" int64_t zpf_mail_attachment_name(const char *name, char *out, int64_t capacity) {
  if (!name || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // A byte of the name that is not UTF-8 (its escape character) too:
    // xdg-email --utf8 hands the mail program a UTF-8 path.
    std::string made;
    const auto *bytes = reinterpret_cast<const unsigned char *>(name);
    for (size_t i = 0, n = std::strlen(name); i < n; ++i) {
      const char c = name[i];
      if (n - i >= 3 && zpf::os::escape_char(bytes + i) && (bytes[i + 2] & 0xc0) == 0x80) {
        made += '_';
        i += 2;
      } else
        made += c == ',' || c == '\\' || static_cast<unsigned char>(c) < 0x20 || c == 0x7f ? '_' : c;
    }
    return zpf::copyText(made, out, capacity);
  });
}

extern "C" int64_t zpf_mail_failure_text(int64_t result, int64_t error, int64_t status, const char *output,
                                         const char *attachment, ZpfTextLookup lookup, void *user, char *out,
                                         int64_t capacity) {
  if (!attachment || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    if (result == ZPFM_ERR_NOT_FOUND)
      return zpf::copyText(
          t(ZPF_TEXT("Install xdg-utils and configure a desktop mail client that supports attachments.")) +
              "\n",
          out, capacity);
    if (result != ZPFM_OK) {
      std::string text = t(ZPF_TEXT("Cannot start external program: ")) + "xdg-email";
      if (error > 0)
        text += " : " + zpf::error_text(int(error), t);
      return zpf::copyText(text + "\n", out, capacity);
    }
    std::string text =
        t(ZPF_TEXT(
              "Mail composition failed. Configure an attachment-capable desktop mail client. Archive retained at %1"),
          attachment) +
        "\n";
    if (status == ZPF_MAIL_TIMED_OUT)
      text += t(ZPF_TEXT("xdg-email did not finish within 30 seconds and was stopped.")) + "\n";
    else {
      char how[256] = {};
      const auto n = zpf_process_status_text(status, lookup, user, how, sizeof how);
      if (n < 0)
        return n;
      text += std::string("xdg-email : ") + how + "\n";
    }
    std::string said = output ? output : "";
    while (!said.empty() && (said.back() == '\n' || said.back() == '\r'))
      said.pop_back();
    if (!said.empty())
      text += said + "\n";
    return zpf::copyText(text, out, capacity);
  });
}
