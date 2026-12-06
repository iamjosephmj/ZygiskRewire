#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>

#include <fcntl.h>
#include <unistd.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>

#include "daemon.h"
#include "socket_utils.h"
#include "utils.h"

#include "monitor.h"
#include "overlay_mount.h"
#include "trace.h"

#ifndef SOCKET_NAME
#error "SOCKET_NAME must come from IDENTITY_CFLAGS"
#endif

#define STOPPED_WITH(sig, event) (WIFSTOPPED(sigchld_status) && (sigchld_status >> 8 == ((sig) | ((event) << 8))))

static bool update_status(const char *message);

const char *monitor_stop_reason = NULL;

struct environment_information {
  char *root_impl;
  char **modules;
  uint32_t modules_len;
};

static struct environment_information environment_information64;
static struct environment_information environment_information32;

enum ptracer_tracing_state {
  TRACING,
  STOPPING,
  STOPPED,
  EXITING
};

enum ptracer_tracing_state tracing_state = TRACING;

struct daemon_status {
  bool supported;
  bool zygote_injected;
  bool daemon_running;
  pid_t daemon_pid;
  char *daemon_info;
  char *daemon_error_info;
};

struct daemon_status status64 = {
  .supported = false,
  .zygote_injected = false,
  .daemon_running = false,
  .daemon_pid = -1,
  .daemon_info = NULL,
  .daemon_error_info = NULL
};
struct daemon_status status32 = {
  .supported = false,
  .zygote_injected = false,
  .daemon_running = false,
  .daemon_pid = -1,
  .daemon_info = NULL,
  .daemon_error_info = NULL
};

int monitor_epoll_fd;
bool monitor_events_running = true;
typedef void (*monitor_event_callback_t)();

bool monitor_events_init() {
  monitor_epoll_fd = epoll_create(1);
  if (monitor_epoll_fd == -1) {
    PLOGE("epoll_create");

    return false;
  }

  return true;
}

bool monitor_events_register_event(monitor_event_callback_t event_cb, int fd, uint32_t events) {
  struct epoll_event ev = {
    .data.ptr = (void *)event_cb,
    .events = events
  };

  if (epoll_ctl(monitor_epoll_fd, EPOLL_CTL_ADD, fd, &ev) == -1) {
    PLOGE("epoll_ctl");

    return false;
  }

  return true;
}

void monitor_events_stop() {
  monitor_events_running = false;
}

void monitor_events_loop() {
  struct epoll_event events[2];
  while (monitor_events_running) {
    int nfds = epoll_wait(monitor_epoll_fd, events, 2, -1);
    if (nfds == -1 && errno != EINTR) {
      PLOGE("epoll_wait");

      monitor_events_running = false;

      break;
    }

    for (int i = 0; i < nfds; i++) {
      if (events[i].events & (EPOLLERR | EPOLLHUP)) {
        LOGE("Failed event on fd %d: %s", ((struct epoll_event *)&events[i])->data.fd, strerror(errno));

        monitor_events_running = false;

        break;
      }

      ((monitor_event_callback_t)events[i].data.ptr)();

      if (!monitor_events_running) break;
    }
  }

  if (monitor_epoll_fd >= 0) close(monitor_epoll_fd);
  monitor_epoll_fd = -1;
}

int monitor_sock_fd;

bool daemon_listener_init() {
  monitor_sock_fd = socket(PF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (monitor_sock_fd == -1) {
    PLOGE("socket create");

    return false;
  }

  struct sockaddr_un addr = {
    .sun_family = AF_UNIX,
    .sun_path = { 0 }
  };

  size_t sun_path_len = sprintf(addr.sun_path, "%s/%s", daemon_get_path(), SOCKET_NAME);

  socklen_t socklen = sizeof(sa_family_t) + sun_path_len;
  if (bind(monitor_sock_fd, (struct sockaddr *)&addr, socklen) == -1) {
    PLOGE("bind socket");

    return false;
  }

  return true;
}

struct rzd_msg_header {
  uint8_t cmd;
  uint32_t len;
  char data[0];
} __attribute__((packed));

#define LONGEST_ROOT_IMPL_NAME sizeof("KernelSU Next")

struct rzd_info_payload {
  char impl[LONGEST_ROOT_IMPL_NAME];
  uint32_t modules_count;
  char data[0];
} __attribute__((packed));

void daemon_listener_callback() {
  while (1) {
    ssize_t dlen = recv(monitor_sock_fd, NULL, 0, MSG_PEEK | MSG_TRUNC);
    if (dlen == -1) {
      if (errno == EINTR || errno == EWOULDBLOCK) break;

      PLOGE("recv socket size");

      continue;
    }

    if ((size_t)dlen < sizeof(struct rzd_msg_header)) {
      LOGE("Failed to receive header of message, datagram size: %zd", dlen);

      /* INFO: Consume the rest of the datagram to not loop */
      char tmp;
      recv(monitor_sock_fd, &tmp, sizeof(tmp), 0);

      continue;
    }

    struct rzd_msg_header *msg = malloc((size_t)dlen);
    if (msg == NULL) {
      PLOGE("malloc datagram");

      /* INFO: Consume the rest of the datagram to not loop */
      char tmp;
      recv(monitor_sock_fd, &tmp, sizeof(tmp), 0);

      continue;
    }

    ssize_t nread = recv(monitor_sock_fd, msg, (size_t)dlen, 0);
    if (nread == -1) {
      if (errno == EINTR || errno == EWOULDBLOCK) {
        free(msg);

        break;
      }

      PLOGE("recv socket");
      free(msg);

      continue;
    }

    if (nread != dlen) {
      LOGE("Failed to receive full datagram, expected %zd, got %zd", dlen, nread);

      free(msg);

      continue;
    }

    switch (msg->cmd) {
      case START: {
        if (tracing_state == STOPPING) {
          LOGI("Continue tracing init");

          tracing_state = TRACING;

          trace_log("monitor resumed");
        } else if (tracing_state == STOPPED) {
          LOGI("Start tracing init");

          ptrace(PTRACE_SEIZE, 1, 0, PTRACE_O_TRACEFORK);

          tracing_state = TRACING;

          trace_log("monitor re-attached to init");
        }

        update_status(NULL);

        break;
      }
      case STOP: {
        if (tracing_state == TRACING) {
          LOGI("Stop tracing requested");

          tracing_state = STOPPING;
          monitor_stop_reason = "user requested";

          trace_log("monitor stopping: %s", monitor_stop_reason);

          ptrace(PTRACE_INTERRUPT, 1, 0, 0);
          update_status(NULL);
        }

        break;
      }
      case EXIT: {
        LOGI("Prepare for exit ...");

        tracing_state = EXITING;
        monitor_stop_reason = "user requested";

        trace_log("monitor exiting: %s", monitor_stop_reason);

        update_status(NULL);
        monitor_events_stop();

        break;
      }
      case ZYGOTE64_INJECTED:
      case ZYGOTE32_INJECTED: {
        LOGI("Received Zygote%s injected command", msg->cmd == ZYGOTE64_INJECTED ? "64" : "32");

        trace_log("zygote%s injected", msg->cmd == ZYGOTE64_INJECTED ? "64" : "32");

        struct daemon_status *status = msg->cmd == ZYGOTE64_INJECTED ? &status64 : &status32;
        status->zygote_injected = true;

        /* INFO: A fresh zygote instance has to consume the overlay again;
                   this also arms the degrade timer for the restart cycle. */
        overlay_notify_injected(msg->cmd == ZYGOTE64_INJECTED);

        update_status(NULL);

        break;
      }
      case OVERLAY64_CONSUMED:
      case OVERLAY32_CONSUMED: {
        LOGD("Received overlay consumed from %s loader", msg->cmd == OVERLAY64_CONSUMED ? "64" : "32");

        overlay_notify_consumed(msg->cmd == OVERLAY64_CONSUMED);

        break;
      }
      case DAEMON64_SET_INFO:
      case DAEMON32_SET_INFO: {
        const char *daemon_name = (msg->cmd == DAEMON64_SET_INFO ? "daemon64" : "daemon32");

        LOGD("Received %s info", daemon_name);

        /* INFO: Don't try to parse the data if too small */
        if (msg->len != (size_t)nread - sizeof(struct rzd_msg_header) || msg->len < sizeof(struct rzd_info_payload)) {
          LOGE("truncated %s info", daemon_name);

          break;
        }

        struct environment_information *environment_information = msg->cmd == DAEMON64_SET_INFO ? &environment_information64 : &environment_information32;
        if (environment_information->root_impl) {
          LOGD("freeing old %s root impl", daemon_name);

          free((void *)environment_information->root_impl);
          environment_information->root_impl = NULL;
        }

        struct rzd_info_payload *info = (void *)msg->data;
        environment_information->root_impl = strndup(info->impl, sizeof(info->impl));
        if (environment_information->root_impl == NULL) {
          PLOGE("malloc %s root impl", daemon_name);

          break;
        }

        LOGD("%s root impl: %s", daemon_name, environment_information->root_impl);

        if (environment_information->modules) {
          LOGD("freeing old %s modules", daemon_name);

          for (size_t i = 0; i < environment_information->modules_len; i++) {
            free((void *)environment_information->modules[i]);
          }

          free((void *)environment_information->modules);
          environment_information->modules = NULL;
        }

        environment_information->modules_len = info->modules_count;
        environment_information->modules = info->modules_count > 0 ? malloc(info->modules_count * sizeof(char *)) : NULL;
        if (info->modules_count > 0 && environment_information->modules == NULL) {
          PLOGE("malloc %s modules", daemon_name);

          free((void *)environment_information->root_impl);
          environment_information->root_impl = NULL;

          break;
        }

        char *raw_modules = info->data;
        char *end = (char *)msg + nread;

        /* INFO: Retrieve the list of n NULL-terminated strings, one after the other */
        size_t i;
        for (i = 0; i < environment_information->modules_len; i++) {
          if (raw_modules >= end) {
            LOGE("Found truncated %s modules, expected %u, got %zu", daemon_name, environment_information->modules_len, i);

            goto set_info_modules_cleanup;
          }

          environment_information->modules[i] = strndup(raw_modules, (size_t)(end - raw_modules));
          if (environment_information->modules[i] == NULL) {
            PLOGE("malloc %s module name", daemon_name);

            goto set_info_modules_cleanup;
          }

          LOGD("%s module %zu: %s", daemon_name, i, environment_information->modules[i]);

          raw_modules += strlen(environment_information->modules[i]) + 1;
        }

        update_status(NULL);

        break;

        set_info_modules_cleanup:
          free((void *)environment_information->root_impl);
          environment_information->root_impl = NULL;

          for (size_t j = 0; j < i; j++) {
            free((void *)environment_information->modules[j]);
          }

          free((void *)environment_information->modules);
          environment_information->modules = NULL;

          break;
      }
      case DAEMON64_SET_ERROR_INFO:
      case DAEMON32_SET_ERROR_INFO: {
        const char *daemon_name = (msg->cmd == DAEMON64_SET_ERROR_INFO ? "daemon64" : "daemon32");

        LOGD("Received %s error info", daemon_name);

        if (msg->len != (size_t)nread - sizeof(struct rzd_msg_header) || msg->len == 0) {
          LOGE("truncated %s error info", daemon_name);

          break;
        }

        struct daemon_status *status = msg->cmd == DAEMON64_SET_ERROR_INFO ? &status64 : &status32;
        if (status->daemon_error_info) {
          LOGD("freeing old %s error info", daemon_name);

          free(status->daemon_error_info);
          status->daemon_error_info = NULL;
        }

        status->daemon_error_info = strndup(msg->data, msg->len);
        if (status->daemon_error_info == NULL) {
          PLOGE("malloc %s error info", daemon_name);

          break;
        }
        LOGD("%s error info: %s", daemon_name, status->daemon_error_info);

        update_status(NULL);

        break;
      }
    }

    free(msg);
  }
}

void daemon_listener_stop() {
  if (monitor_sock_fd >= 0) close(monitor_sock_fd);
  monitor_sock_fd = -1;
}

#define MAX_RETRY_COUNT 5

/* INFO: Two signals per bitness (split from the former overloaded exec counter):
           - zygote_seen: an app_process of this bitness already exec'd this
             boot; gates --restart for the companion (not the first zygote).
           - zygote_restart_count: counts only GENUINE restarts, i.e. an exec
             while the previously tracked zygote process is gone. Secondary
             app_process starts that leave it alive (webview zygote, services)
             are still injected but do not count. A missed count fails open:
             the monitor keeps injecting rather than going inert. */
#define CREATE_ZYGOTE_START_COUNTER(abi)                                                              \
  struct timespec last_restart ## abi = {                                                             \
    .tv_sec = 0,                                                                                      \
    .tv_nsec = 0                                                                                      \
  };                                                                                                  \
                                                                                                      \
  pid_t last_zygote_pid ## abi = 0;                                                                   \
  int zygote_restart_count ## abi = 0;                                                                \
  bool zygote_seen ## abi = false;                                                                    \
  bool should_stop_inject ## abi() {                                                                  \
    return zygote_restart_count ## abi >= MAX_RETRY_COUNT;                                            \
  }                                                                                                   \
  void note_zygote_exec ## abi(pid_t pid) {                                                           \
    if (last_zygote_pid ## abi != 0 && kill(last_zygote_pid ## abi, 0) != 0) {                        \
      struct timespec now = {};                                                                       \
      clock_gettime(CLOCK_MONOTONIC, &now);                                                           \
      if (now.tv_sec - last_restart ## abi.tv_sec < 30)                                               \
        zygote_restart_count ## abi++;                                                                \
      else                                                                                            \
        zygote_restart_count ## abi = 0;                                                              \
      last_restart ## abi = now;                                                                      \
    }                                                                                                 \
    last_zygote_pid ## abi = pid;                                                                     \
  }

CREATE_ZYGOTE_START_COUNTER(64)
CREATE_ZYGOTE_START_COUNTER(32)

/* INFO: All binaries are opened once at monitor startup (cwd = runtime dir)
           and every later exec goes through /proc/self/fd, so deleting the
           on-disk copies leaves no file behind any spawned process.
           [0] = 32-bit slot, [1] = 64-bit slot. */
static int fd_daemon[2] = { -1, -1 };
static int fd_tracer[2] = { -1, -1 };

static int open_bin(const char *name, bool required) {
  char path[PATH_MAX];
  snprintf(path, sizeof(path), "./bin/%s", name);

  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd == -1) {
    /* INFO: A missing 32-bit binary on a 64-bit-only device is normal, so
               only the 64-bit slots are worth an error. */
    if (required) LOGE("failed to open %s", path);
    else LOGD("%s not available", path);
  }

  return fd;
}

/* INFO: The fds are opened O_CLOEXEC so they survive only the fork; the flag
           is cleared here on purpose, immediately before the exec. Returns
           false (without returning from the child) so callers can fall back
           to the direct on-disk path. */
static bool exec_via_fd(int fd, char *const argv[]) {
  if (fd == -1) return false;
  if (fcntl(fd, F_SETFD, 0) == -1) return false;

  char fd_path[32];
  snprintf(fd_path, sizeof(fd_path), "/proc/self/fd/%d", fd);

  execv(fd_path, argv);

  return false;
}

static bool ensure_daemon_created(bool is_64bit) {
  struct daemon_status *status = is_64bit ? &status64 : &status32;
  if (status->daemon_pid != -1) {
    LOGI("daemon%s already running", is_64bit ? "64" : "32");

    return status->daemon_running;
  }

  int fd = fd_daemon[is_64bit ? 1 : 0];
  if (fd == -1) {
    LOGW("daemon%s binary not available", is_64bit ? "64" : "32");

    return false;
  }

  pid_t pid = fork();
  if (pid < 0) {
    PLOGE("create daemon%s", is_64bit ? "64" : "32");

    return false;
  }

  if (pid == 0) {
    char argv0[64];
    snprintf(argv0, sizeof(argv0), "%s%s", DAEMON_BIN, is_64bit ? "64" : "32");

    char *argv[] = { argv0, NULL };

    exec_via_fd(fd, argv);

    /* INFO: Fallback to the direct path if the fd-based exec failed. */
    char daemon_name[PATH_MAX] = "./bin/" DAEMON_BIN;
    strcat(daemon_name, is_64bit ? "64" : "32");

    execl(daemon_name, daemon_name, NULL);

    PLOGE("exec daemon%s failed", is_64bit ? "64" : "32");

    exit(1);
  }

  status->supported = true;
  status->daemon_pid = pid;
  status->daemon_running = true;

  return true;
}

#define CHECK_DAEMON_EXIT(abi)                                    \
  if (status##abi.supported && pid == status##abi.daemon_pid) {   \
    char status_str[64];                                          \
    parse_status(sigchld_status, status_str, sizeof(status_str)); \
                                                                  \
    LOGW("daemon" #abi " pid %d exited: %s", pid, status_str);    \
    status##abi.daemon_running = false;                           \
    trace_log("daemon" #abi " exited: %s", status_str);           \
                                                                  \
    if (!status##abi.daemon_error_info) {                         \
      status##abi.daemon_error_info = strdup(status_str);         \
      if (!status##abi.daemon_error_info) {                       \
        LOGE("malloc daemon" #abi " error info failed");          \
                                                                  \
        return;                                                   \
      }                                                           \
    }                                                             \
                                                                  \
    continue;                                                     \
  }

#define APP_PROCESS "/system/bin/app_process"
#define APP_PROCESS_64 APP_PROCESS "64"
#define APP_PROCESS_32 APP_PROCESS "32"

#define PRE_INJECT(abi, is_64)                                        \
  if (strcmp(program, APP_PROCESS_ ## abi) == 0) {                    \
    tracer = "./bin/" PTRACER_BIN # abi;                             \
    tracer_fd = fd_tracer[is_64];                                     \
    is_tango = false;                                                 \
                                                                      \
    /* INFO: Snapshot before this exec's updates: companions restart  \
              only when a zygote of this bitness was seen before. */  \
    restart_companions = zygote_seen ## abi;                          \
    zygote_seen ## abi = true;                                        \
    note_zygote_exec ## abi(pid);                                     \
                                                                      \
    if (should_stop_inject ## abi()) {                                \
      LOGW("Zygote" # abi " restart too much times, stop injecting"); \
                                                                      \
      tracing_state = STOPPING;                                       \
      monitor_stop_reason = "Zygote crashed";                         \
      trace_log("monitor stopping: %s", monitor_stop_reason);        \
      ptrace(PTRACE_INTERRUPT, 1, 0, 0);                              \
                                                                      \
      break;                                                          \
    }                                                                 \
                                                                      \
    if (!ensure_daemon_created(is_64)) {                              \
      LOGW("daemon " #abi "-bit not running, stop injecting");     \
                                                                      \
      tracing_state = STOPPING;                                       \
      monitor_stop_reason = "daemon not running";                  \
      trace_log("monitor stopping: %s", monitor_stop_reason);        \
      ptrace(PTRACE_INTERRUPT, 1, 0, 0);                              \
                                                                      \
      break;                                                          \
    }                                                                 \
                                                                      \
                                                                      \
    overlay_mount_all();                                              \
  }

#define PRE_INJECT_TANGO                                           \
  if (strcmp(program, "/system_ext/bin/tango_translator") == 0) {  \
    tracer = "./bin/" PTRACER_BIN "32";                              \
    tracer_fd = fd_tracer[0];                                      \
    is_tango = true;                                               \
                                                                   \
    /* INFO: Tango is the 32-bit zygote stand-in: same restart    \
              bookkeeping and companion gating as app_process32. */\
    restart_companions = zygote_seen32;                            \
    zygote_seen32 = true;                                          \
    note_zygote_exec32(pid);                                       \
                                                                   \
    if (should_stop_inject32()) {                                  \
      LOGW("Tango restart too many times, stop injecting");        \
                                                                   \
      tracing_state = STOPPING;                                    \
      monitor_stop_reason = "Zygote crashed";                      \
      trace_log("monitor stopping: %s (tango)", monitor_stop_reason);   \
      ptrace(PTRACE_INTERRUPT, 1, 0, 0);                           \
                                                                   \
      break;                                                       \
    }                                                              \
                                                                   \
    if (!ensure_daemon_created(false)) {                           \
      LOGW("daemon 32-bit not running, stop injecting");        \
                                                                   \
      tracing_state = STOPPING;                                    \
      monitor_stop_reason = "daemon not running";               \
      trace_log("monitor stopping: %s (tango)", monitor_stop_reason);   \
      ptrace(PTRACE_INTERRUPT, 1, 0, 0);                           \
                                                                   \
      break;                                                       \
    }                                                              \
                                                                     \
    overlay_mount_all();                                     \
  }

int sigchld_signal_fd;
struct signalfd_siginfo sigchld_fdsi;
int sigchld_status;

pid_t *sigchld_process;
size_t sigchld_process_count = 0;

static bool claim_init_tracer() {
  if (ptrace(PTRACE_SEIZE, 1, 0, PTRACE_O_TRACEFORK) == -1) {
    /* INFO: In cases where, for example, 2 ReZygisks were executed, the second
               process won't be able to seize init due to limitations of ptrace.
               In this case, we should just exit the second process to avoid
               conflicts. */
    if (errno == EPERM) {
      LOGW("Another process is already tracing init");

      update_status("❌ Multiple instances functioning");

      trace_log("another monitor is already tracing init, exiting");
    } else {
      int err = errno;
      PLOGE("failed to seize init");

      trace_log("failed to seize init (errno %d), exiting", err);
    }

    return false;
  }

  return true;
}

bool sigchld_listener_init() {
  sigchld_process = NULL;

  sigset_t mask;
  sigemptyset(&mask);
  sigaddset(&mask, SIGCHLD);

  if (sigprocmask(SIG_BLOCK, &mask, NULL) == -1) {
    PLOGE("set sigprocmask");

    return false;
  }

  sigchld_signal_fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
  if (sigchld_signal_fd == -1) {
    PLOGE("create signalfd");

    return false;
  }

  return true;
}

void sigchld_listener_callback() {
  while (1) {
    ssize_t s = read(sigchld_signal_fd, &sigchld_fdsi, sizeof(sigchld_fdsi));
    if (s == -1) {
      if (errno == EAGAIN) break;

      PLOGE("read signalfd");

      continue;
    }

    if (s != sizeof(sigchld_fdsi)) {
      LOGE("read %zu != %zu", s, sizeof(sigchld_fdsi));

      continue;
    }

    if (sigchld_fdsi.ssi_signo != SIGCHLD) {
      LOGE("No sigchld received");

      continue;
    }

    int pid;
    while ((pid = waitpid(-1, &sigchld_status, __WALL | WNOHANG)) != 0) {
      if (pid == -1) {
        if (tracing_state == STOPPED && errno == ECHILD) break;
        PLOGE("waitpid");
      }

      if (pid == 1) {
        if (STOPPED_WITH(SIGTRAP, PTRACE_EVENT_FORK)) {
          long child_pid;

          ptrace(PTRACE_GETEVENTMSG, pid, 0, &child_pid);

          LOGV("Forked %ld", child_pid);
        } else if (STOPPED_WITH(SIGTRAP, PTRACE_EVENT_STOP) && tracing_state == STOPPING) {
          if (ptrace(PTRACE_DETACH, 1, 0, 0) == -1) PLOGE("failed to detach init");

          tracing_state = STOPPED;

          LOGI("Stopped tracing init");

          trace_log("monitor stopped");

          continue;
        }

        if (WIFSTOPPED(sigchld_status)) {
          if (WPTEVENT(sigchld_status) == 0) {
            if (WSTOPSIG(sigchld_status) != SIGSTOP && WSTOPSIG(sigchld_status) != SIGTSTP && WSTOPSIG(sigchld_status) != SIGTTIN && WSTOPSIG(sigchld_status) != SIGTTOU) {
              LOGW("Injecting signal sent to init: %s %d", sigabbrev_np(WSTOPSIG(sigchld_status)), WSTOPSIG(sigchld_status));

              ptrace(PTRACE_CONT, pid, 0, WSTOPSIG(sigchld_status));

              continue;
            } else {
              LOGW("Suppressing stop signal sent to init: %s %d", sigabbrev_np(WSTOPSIG(sigchld_status)), WSTOPSIG(sigchld_status));
            }
          }

          ptrace(PTRACE_CONT, pid, 0, 0);
        }

        continue;
      }

      CHECK_DAEMON_EXIT(64)
      CHECK_DAEMON_EXIT(32)

      pid_t state = 0;
      for (size_t i = 0; i < sigchld_process_count; i++) {
        if (sigchld_process[i] != pid) continue;

        state = sigchld_process[i];

        break;
      }

      if (state == 0) {
        LOGV("New process %d attached", pid);

        for (size_t i = 0; i < sigchld_process_count; i++) {
          if (sigchld_process[i] != 0) continue;

          sigchld_process[i] = pid;

          goto ptrace_process;
        }

        pid_t *new_sigchld_process = (pid_t *)realloc(sigchld_process, sizeof(pid_t) * (sigchld_process_count + 1));
        if (new_sigchld_process == NULL) {
          PLOGE("realloc sigchld_process");

          continue;
        }
        sigchld_process = new_sigchld_process;

        sigchld_process[sigchld_process_count] = pid;
        sigchld_process_count++;

        ptrace_process:

        ptrace(PTRACE_SETOPTIONS, pid, 0, PTRACE_O_TRACEEXEC);
        ptrace(PTRACE_CONT, pid, 0, 0);

        continue;
      } else {
        if (STOPPED_WITH(SIGTRAP, PTRACE_EVENT_EXEC)) {
          char program[PATH_MAX];
          if (get_program(pid, program, sizeof(program)) == -1) {
            LOGW("failed to get program %d", pid);

            continue;
          }

          LOGV("%d program %s", pid, program);

          const char *tracer = NULL;
          int tracer_fd = -1;
          bool is_tango = false;
          bool restart_companions = false;

          do {
            if (tracing_state != TRACING) {
              LOGD("Stopped injecting %d because status is not set to tracing", pid);

              break;
            }

            PRE_INJECT(64, true)
            PRE_INJECT(32, false)
            PRE_INJECT_TANGO

            if (tracer != NULL) {
              LOGD("Stopping %d (program: %s, tracer: %s, tango: %s)", pid, program, tracer, is_tango ? "yes" : "no");

              /* INFO: An app_process just exec'd: the zygote start the tracer is spawned for. */
              trace_log("zygote%s exec (pid %d), injecting", is_tango ? "32 (tango)" : (tracer_fd == fd_tracer[1] ? "64" : "32"), pid);

              kill(pid, SIGSTOP);
              ptrace(PTRACE_CONT, pid, 0, 0);
              waitpid(pid, &sigchld_status, __WALL);

              if (!STOPPED_WITH(SIGSTOP, 0)) {
                LOGE("Failed to stop process %d", pid);

                break;
              }

              LOGD("Detaching %d", pid);
              ptrace(PTRACE_DETACH, pid, 0, SIGSTOP);

              {
                sigchld_status = 0;
                int p = fork_dont_care();

                if (p == 0) {
                  char pid_str[32];
                  sprintf(pid_str, "%d", pid);

                  LOGI("exec tracer command: %s trace %s --restart%s", tracer, pid_str, is_tango ? " --tango" : "");

                  /* INFO: Only restart companions if it's not the first time
                            (zygote_seen, snapshotted before this exec's updates) */
                  if (restart_companions) {
                    if (is_tango) {
                      char *argv[] = { PTRACER_BIN "32", "trace", pid_str, "--restart", "--tango", NULL };

                      if (!exec_via_fd(tracer_fd, argv)) execl(tracer, basename(tracer), "trace", pid_str, "--restart", "--tango", NULL);
                    } else {
                      char *argv[] = { PTRACER_BIN "64", "trace", pid_str, "--restart", NULL };

                      if (!exec_via_fd(tracer_fd, argv)) execl(tracer, basename(tracer), "trace", pid_str, "--restart", NULL);
                    }
                  } else {
                    if (is_tango) {
                      char *argv[] = { PTRACER_BIN "32", "trace", pid_str, "--tango", NULL };

                      if (!exec_via_fd(tracer_fd, argv)) execl(tracer, basename(tracer), "trace", pid_str, "--tango", NULL);
                    } else {
                      char *argv[] = { PTRACER_BIN "64", "trace", pid_str, NULL };

                      if (!exec_via_fd(tracer_fd, argv)) execl(tracer, basename(tracer), "trace", pid_str, NULL);
                    }
                  }

                  PLOGE("exec");

                  kill(pid, SIGKILL);
                  exit(1);
                } else if (p == -1) {
                  PLOGE("fork");

                  kill(pid, SIGKILL);
                }
              }
            }
          } while (false);
        } else {
          char status_str[64];
          parse_status(sigchld_status, status_str, sizeof(status_str));

          LOGW("process %d received unknown sigchld_status %s", pid, status_str);
        }

        for (size_t i = 0; i < sigchld_process_count; i++) {
          if (sigchld_process[i] != pid) continue;

          sigchld_process[i] = 0;

          break;
        }

        if (WIFSTOPPED(sigchld_status)) {
          LOGV("detach process %d", pid);

          ptrace(PTRACE_DETACH, pid, 0, 0);
        }
      }
    }
  }
}

void sigchld_listener_stop() {
  if (sigchld_signal_fd >= 0) close(sigchld_signal_fd);
  sigchld_signal_fd = -1;

  if (sigchld_process != NULL) free(sigchld_process);
  sigchld_process = NULL;
  sigchld_process_count = 0;
}

static char pre_section[1024];
static char post_section[1024];

#define WRITE_STATUS_ABI(suffix)                                                     \
  if (status ## suffix.supported) {                                                  \
    strcat(status_text, ", module " # suffix "-bit: ");                            \
                                                                                     \
    if (tracing_state != TRACING) strcat(status_text, "❌");                         \
    else if (status ## suffix.zygote_injected && status ## suffix.daemon_running)    \
      strcat(status_text, "✅");                                                     \
    else strcat(status_text, "⚠️");                                                  \
                                                                                     \
    if (!status ## suffix.daemon_running) {                                          \
      if (status ## suffix.daemon_error_info) {                                      \
        strcat(status_text, "(daemon: ");                                         \
        strcat(status_text, status ## suffix.daemon_error_info);                     \
        strcat(status_text, ")");                                                    \
      } else {                                                                       \
        strcat(status_text, "(daemon: not running)");                             \
      }                                                                              \
    }                                                                                \
  }

static bool update_status(const char *message) {
  FILE *prop = fopen("/data/adb/modules/" MOD_ID "/module.prop", "w");
  if (prop == NULL) {
    PLOGE("failed to open prop");

    return false;
  }

  if (message) {
    fprintf(prop, "%s[%s] %s", pre_section, message, post_section);
    fclose(prop);

    return true;
  }

  char status_text[256] = "Monitor: ";
  switch (tracing_state) {
    case TRACING: {
      strcat(status_text, "✅");

      break;
    }
    case STOPPING: [[fallthrough]];
    case STOPPED: {
      strcat(status_text, "⛔");

      break;
    }
    case EXITING: {
      strcat(status_text, "❌");

      break;
    }
  }

  WRITE_STATUS_ABI(64)
  WRITE_STATUS_ABI(32)

  fprintf(prop, "%s[%s] %s", pre_section, status_text, post_section);
  fclose(prop);

  if (environment_information64.root_impl || environment_information32.root_impl) {
    FILE *json = fopen(TMP_PATH "/" STATE_NAME, "w");
    if (json == NULL) {
      PLOGE("failed to open " STATE_NAME);

      return false;
    }

    fprintf(json, "{\n");
    fprintf(json, "  \"root\": \"%s\",\n", environment_information64.root_impl ? environment_information64.root_impl : environment_information32.root_impl);

    fprintf(json, "  \"monitor\": {\n");
    fprintf(json, "    \"state\": \"%d\"", tracing_state);
    if (monitor_stop_reason) fprintf(json, ",\n    \"reason\": \"%s\",\n", monitor_stop_reason);
    else fprintf(json, "\n");

    if (status64.supported || status32.supported)
      fprintf(json, "  },\n");
    else
      fprintf(json, "  }\n");


    if (status64.supported || status32.supported) {
      fprintf(json, "  \"" CP_BASE "_st\": {\n");
      if (status64.supported) {
        fprintf(json, "    \"64\": {\n");
        fprintf(json, "      \"state\": %d,\n", status64.daemon_running);
        if (status64.daemon_error_info) fprintf(json, "      \"reason\": \"%s\",\n", status64.daemon_error_info);
        fprintf(json, "      \"modules\": [");

        if (environment_information64.modules) for (uint32_t i = 0; i < environment_information64.modules_len; i++) {
          if (i > 0) fprintf(json, ", ");
          fprintf(json, "\"%s\"", environment_information64.modules[i]);
        }

        fprintf(json, "]\n");
        fprintf(json, "    }");
        if (status32.supported) fprintf(json, ",\n");
        else fprintf(json, "\n");
      }

      if (status32.supported) {
        fprintf(json, "    \"32\": {\n");
        fprintf(json, "      \"state\": %d,\n", status32.daemon_running);
        if (status32.daemon_error_info) fprintf(json, "      \"reason\": \"%s\",\n", status32.daemon_error_info);
        fprintf(json, "      \"modules\": [");

        if (environment_information32.modules) for (uint32_t i = 0; i < environment_information32.modules_len; i++) {
          if (i > 0) fprintf(json, ", ");
          fprintf(json, "\"%s\"", environment_information32.modules[i]);
        }

        fprintf(json, "]\n");
        fprintf(json, "    }\n");
      }

      fprintf(json, "  },\n");

      fprintf(json, "  \"zygote\": {\n");
      if (status64.supported) {
        fprintf(json, "    \"64\": %d", status64.zygote_injected);
        if (status32.supported && status32.zygote_injected) fprintf(json, ",\n");
        else fprintf(json, "\n");
      }
      if (status32.supported && status32.zygote_injected) {
        fprintf(json, "    \"32\": %d\n", status32.zygote_injected);
      }
      fprintf(json, "  }\n");
    }

    fprintf(json, "}\n");

    fclose(json);
  } else {
    if (remove(TMP_PATH "/" STATE_NAME) == -1) {
      PLOGE("failed to remove " STATE_NAME);
    }
  }

  LOGI("status updated: %s", status_text);

  return true;
}

static bool prepare_environment() {
  FILE *orig_prop = fopen("/data/adb/modules/" MOD_ID "/module.prop", "r");
  if (orig_prop == NULL) {
    PLOGE("failed to open orig prop");

    return false;
  }

  bool after_description = false;

  char line[1024];
  while (fgets(line, sizeof(line), orig_prop) != NULL) {
    if (strncmp(line, "description=", strlen("description=")) == 0) {
      strcat(pre_section, "description=");
      strcat(post_section, line + strlen("description="));
      after_description = true;

      continue;
    }

    if (after_description) strcat(post_section, line);
    else strcat(pre_section, line);
  }

  fclose(orig_prop);

  return true;
}

void init_monitor() {
  LOGI("Monitor %s", ZKSU_VERSION);

  trace_init(TMP_PATH "/trace.log");

  if (!prepare_environment()) exit(1);

  if (!claim_init_tracer()) exit(1);

  /* INFO: First event of the boot: written before any state file update. */
  trace_log("monitor started");

  /* INFO: Open every binary up front so all later execs can go through
             /proc/self/fd. Missing 32-bit binaries on a 64-bit-only device
             just mark those slots unsupported. */
  fd_daemon[1] = open_bin(DAEMON_BIN "64", true);
  fd_daemon[0] = open_bin(DAEMON_BIN "32", false);
  fd_tracer[1] = open_bin(PTRACER_BIN "64", true);
  fd_tracer[0] = open_bin(PTRACER_BIN "32", false);

  monitor_events_init();

  /* INFO: Mount the transient overlay scaffold before any zygote can start.
             Non-fatal on failure: loaders fall back to module-dir paths. */
  overlay_mount_all();

  int overlay_timer_fd = overlay_timer_create();
  if (overlay_timer_fd != -1) {
    monitor_events_register_event(overlay_timer_fired, overlay_timer_fd, EPOLLIN | EPOLLET);
  }

  if (!daemon_listener_init()) {
    LOGE("failed to create socket");

    close(monitor_epoll_fd);

    exit(1);
  }

  monitor_events_register_event(daemon_listener_callback, monitor_sock_fd, EPOLLIN | EPOLLET);

  if (sigchld_listener_init() == false) {
    LOGE("failed to create signalfd");

    daemon_listener_stop();
    close(monitor_epoll_fd);

    exit(1);
  }

  monitor_events_register_event(sigchld_listener_callback, sigchld_signal_fd, EPOLLIN | EPOLLET);

  monitor_events_loop();

  /* INFO: Once it stops the loop, we cannot access the epool data, so we
             either manually call the stops or save to a structure. */
  daemon_listener_stop();
  sigchld_listener_stop();

  if (status64.daemon_info) free(status64.daemon_info);
  if (status64.daemon_error_info) free(status64.daemon_error_info);
  if (status32.daemon_info) free(status32.daemon_info);
  if (status32.daemon_error_info) free(status32.daemon_error_info);

  if (environment_information64.root_impl) free((void *)environment_information64.root_impl);
  if (environment_information64.modules) {
    for (uint32_t i = 0; i < environment_information64.modules_len; i++) {
      free((void *)environment_information64.modules[i]);
    }
    free((void *)environment_information64.modules);
  }

  if (environment_information32.root_impl) free((void *)environment_information32.root_impl);
  if (environment_information32.modules) {
    for (uint32_t i = 0; i < environment_information32.modules_len; i++) {
      free((void *)environment_information32.modules[i]);
    }
    free((void *)environment_information32.modules);
  }

  LOGI("Terminating monitor");

  trace_log("monitor terminated");
}

int send_control_command(enum daemon_command cmd) {
  int sockfd = socket(PF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (sockfd == -1) return -1;

  struct sockaddr_un addr = {
    .sun_family = AF_UNIX,
    .sun_path = { 0 }
  };

  size_t sun_path_len = snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/%s", daemon_get_path(), SOCKET_NAME);

  socklen_t socklen = sizeof(sa_family_t) + sun_path_len;

  struct rzd_msg_header msg = {
    .cmd = cmd,
    .len = 0
  };
  ssize_t nsend = sendto(sockfd, (void *)&msg, sizeof(msg), 0, (struct sockaddr *)&addr, socklen);

  close(sockfd);

  return nsend != sizeof(struct rzd_msg_header) ? -1 : 0;
}
