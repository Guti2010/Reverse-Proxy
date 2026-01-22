#include "log.h"
#include <stdarg.h>
#include <time.h>
#include <sys/time.h>

static LogLevel g_level = LOG_INFO;

void log_init(LogLevel level) {
  g_level = level;
}

long long now_millis(void) {
  struct timeval tv;
  gettimeofday(&tv, NULL);
  return (long long)tv.tv_sec * 1000LL + (long long)(tv.tv_usec / 1000);
}

static void vlog(FILE* f, const char* prefix, const char* fmt, va_list ap) {
  fprintf(f, "%s", prefix);
  vfprintf(f, fmt, ap);
  fprintf(f, "\n");
  fflush(f);
}

void log_info(const char* fmt, ...) {
  if (g_level > LOG_INFO) return;
  va_list ap;
  va_start(ap, fmt);
  vlog(stdout, "[INFO] ", fmt, ap);
  va_end(ap);
}

void log_error(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vlog(stderr, "[ERROR] ", fmt, ap);
  va_end(ap);
}
