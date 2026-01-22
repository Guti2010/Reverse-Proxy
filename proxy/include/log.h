#ifndef LOG_H
#define LOG_H

#include <stdio.h>

typedef enum {
  LOG_INFO = 1,
  LOG_ERROR = 2
} LogLevel;

void log_init(LogLevel level);
void log_info(const char* fmt, ...);
void log_error(const char* fmt, ...);
long long now_millis(void);

#endif
