#include "config.h"
#include "server.h"
#include "log.h"
#include <stdlib.h>

int main(void)
{
  setvbuf(stdout, NULL, _IOLBF, 0); // line-buffered
  setvbuf(stderr, NULL, _IONBF, 0); // sin buffering

  log_init(LOG_INFO);

  ProxyConfig cfg;
  if (config_load_from_env(&cfg) != 0)
  {
    return 1;
  }

  config_print(&cfg);

  if (server_run(&cfg) != 0)
  {
    log_error("server_run failed");
    return 1;
  }

  return 0;
}
