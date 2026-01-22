#ifndef ROUTING_H
#define ROUTING_H

#include "config.h"
#include "http.h"

typedef struct {
  char upstream_host[MAX_HOST];
  int  upstream_port;
  int  is_default;
} RouteDecision;

// Devuelve 0 si encontró upstream, -1 si no se puede rutear (y debe responder error)
int routing_select(const ProxyConfig* cfg, const HttpRequest* req, RouteDecision* out_decision);

#endif
