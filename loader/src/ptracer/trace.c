#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "trace.h"

/* INFO: Ring behaviour: lines are appended while the file is under
           TRACE_MAX_BYTES; once it passes the cap it is rewritten keeping
           only its newest TRACE_KEEP_BYTES. */

#define TRACE_MAX_BYTES 65536L
#define TRACE_KEEP_BYTES 32768
#define TRACE_PATH_MAX 128
#define TRACE_LINE_MAX 768

static char trace_path[TRACE_PATH_MAX];

/* INFO: Scratch for the retained tail. Static on purpose: no allocation,
           so trimming adds no failure path of its own. */
static char trace_tail[TRACE_KEEP_BYTES];

void trace_init(const char *path) {
  trace_path[0] = '\0';

  if (path == NULL || strlen(path) >= sizeof(trace_path)) return;

  strcpy(trace_path, path);
}

static FILE *open_trace(void) {
  /* INFO: Read/write: trimming reads the retained tail back through the same
             descriptor. O_EXCL tells whether this call created the file, so
             its mode does not depend on the umask the process inherited. */
  int fd = open(trace_path, O_RDWR | O_APPEND | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
  if (fd >= 0) {
    fchmod(fd, 0644);
  } else {
    /* INFO: O_NOFOLLOW: a symlink in place of the log is not followed,
               the write simply fails. */
    fd = open(trace_path, O_RDWR | O_APPEND | O_CLOEXEC | O_NOFOLLOW);
    if (fd == -1) return NULL;
  }

  FILE *file = fdopen(fd, "a+");
  if (file == NULL) close(fd);

  return file;
}

/* INFO: Past the cap, keep the newest TRACE_KEEP_BYTES, cut at a line start.
           Anything that fails before the truncate leaves the file untouched;
           after it, a failure only costs history. */
static void trim_trace(FILE *file) {
  if (fseek(file, 0, SEEK_END) != 0) return;

  long size = ftell(file);
  if (size <= TRACE_MAX_BYTES) return;

  if (fseek(file, size - TRACE_KEEP_BYTES, SEEK_SET) != 0) return;

  size_t n = fread(trace_tail, 1, sizeof(trace_tail), file);
  if (n == 0) return;

  char *start = memchr(trace_tail, '\n', n);
  start = (start == NULL) ? trace_tail : start + 1;

  size_t keep = n - (size_t)(start - trace_tail);

  if (ftruncate(fileno(file), 0) != 0) return;

  /* INFO: End-of-file is now 0: O_APPEND puts the retained tail back at the start. */
  if (fseek(file, 0, SEEK_SET) != 0) return;

  fwrite(start, 1, keep, file);
}

void trace_log(const char *fmt, ...) {
  if (trace_path[0] == '\0') return;

  time_t now = time(NULL);
  struct tm local;
  if (localtime_r(&now, &local) == NULL) return;

  char line[TRACE_LINE_MAX];
  size_t len = strftime(line, sizeof(line), "%m-%d %H:%M:%S ", &local);
  if (len == 0 || len >= sizeof(line)) return;

  va_list args;
  va_start(args, fmt);
  int written = vsnprintf(line + len, sizeof(line) - len, fmt, args);
  va_end(args);

  if (written < 0) return;

  /* INFO: Room for the line break whatever vsnprintf reported. */
  size_t event_len = (size_t)written;
  if (event_len > sizeof(line) - len - 2) event_len = sizeof(line) - len - 2;

  /* INFO: One event, one line: control characters inside the formatted
             message are blanked, so no call site can split or forge lines. */
  for (size_t i = len; i < len + event_len; i++) {
    unsigned char c = (unsigned char)line[i];
    if (c < 0x20 || c == 0x7f) line[i] = ' ';
  }

  len += event_len;
  line[len++] = '\n';

  FILE *file = open_trace();
  if (file == NULL) return;

  trim_trace(file);

  /* INFO: stdio hands the whole line to one write(2), and O_APPEND keeps
             the monitor and both daemons from overwriting each other. */
  fwrite(line, 1, len, file);
  fclose(file);
}
