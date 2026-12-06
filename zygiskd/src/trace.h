#ifndef TRACE_H
#define TRACE_H

/* INFO: Best-effort runtime event trace: a capped tmpfs log shared by the
           monitor and the daemons. Nothing here may ever surface a failure:
           no output, no state change, never a bail path for the caller. */

/* INFO: Stores the trace file path for the process. NULL (or a path that
           cannot fit) leaves tracing disabled: every trace_log() is a no-op. */
void trace_init(const char *path);

/* INFO: Appends one "MM-DD HH:MM:SS <message>" line. Any failure is swallowed. */
void trace_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif /* TRACE_H */
