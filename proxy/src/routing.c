#include "routing.h"
#include <string.h>
#include <stdlib.h>

static void split_host_port(const char* host_hdr, char* out_host, size_t out_host_sz, int* out_port, int default_port) {
  *out_port = default_port;
  out_host[0] = '\0';

  if (!host_hdr || !*host_hdr) return;

  // Copia segura
  char tmp[256];
  strncpy(tmp, host_hdr, sizeof(tmp)-1);
  tmp[sizeof(tmp)-1] = '\0';

  // Si viene con :puerto
  char* colon = strrchr(tmp, ':');
  if (colon) {
    *colon = '\0';
    int p = atoi(colon + 1);
    if (p > 0 && p <= 65535) *out_port = p;
  }

  strncpy(out_host, tmp, out_host_sz-1);
  out_host[out_host_sz-1] = '\0';
}

static void host_fallback_localhost(char *host, size_t cap)
{
  if (!host || !host[0])
    return;

  // cortar puerto si viene "localhost:30080"
  for (size_t i = 0; i < cap && host[i]; i++)
  {
    if (host[i] == ':')
    {
      host[i] = '\0';
      break;
    }
  }

  // fallback: localhost -> web.local
  if (strcmp(host, "localhost") == 0 ||
      strcmp(host, "127.0.0.1") == 0)
  {
    strncpy(host, "web.local", cap - 1);
    host[cap - 1] = '\0';
  }
}


int routing_select(const ProxyConfig* cfg, const HttpRequest* req, RouteDecision* out_decision) {
  memset(out_decision, 0, sizeof(*out_decision));

  // 🔹 AQUI: fallback localhost → web.local
  host_fallback_localhost(req->host, sizeof(req->host));
  // Match exacto por Host header contra ROUTES (incluyendo host:port si así se definió)
  if (req->host[0] != '\0') {
    for (size_t i = 0; i < cfg->route_count; i++) {
      if (strcmp(cfg->routes[i].host, req->host) == 0) {
        strncpy(out_decision->upstream_host, cfg->routes[i].upstream_host, MAX_HOST-1);
        out_decision->upstream_host[MAX_HOST-1] = '\0';
        out_decision->upstream_port = cfg->routes[i].upstream_port;
        out_decision->is_default = 0;
        return 0;
      }
    }

    // Si no matcheó por host completo, intenta match por host sin puerto
    char h[256];
    int p = 80;
    split_host_port(req->host, h, sizeof(h), &p, 80);
    if (h[0] != '\0') {
      for (size_t i = 0; i < cfg->route_count; i++) {
        if (strcmp(cfg->routes[i].host, h) == 0) {
          strncpy(out_decision->upstream_host, cfg->routes[i].upstream_host, MAX_HOST-1);
          out_decision->upstream_host[MAX_HOST-1] = '\0';
          out_decision->upstream_port = cfg->routes[i].upstream_port;
          out_decision->is_default = 0;
          return 0;
        }
      }
    }

    // Si se permite, usa el Host del request (externo o interno)
    if (cfg->allow_any_host) {
      char upstream_host[256];
      int upstream_port = 80;
      split_host_port(req->host, upstream_host, sizeof(upstream_host), &upstream_port, 80);
      if (upstream_host[0] != '\0') {
        strncpy(out_decision->upstream_host, upstream_host, MAX_HOST-1);
        out_decision->upstream_host[MAX_HOST-1] = '\0';
        out_decision->upstream_port = upstream_port;
        out_decision->is_default = 1;
        return 0;
      }
    }
  }

  // Si no se puede usar el host del request, cae a DEFAULT_UPSTREAM
  if (cfg->has_default_upstream) {
    strncpy(out_decision->upstream_host, cfg->default_upstream_host, MAX_HOST-1);
    out_decision->upstream_host[MAX_HOST-1] = '\0';
    out_decision->upstream_port = cfg->default_upstream_port;
    out_decision->is_default = 1;
    return 0;
  }

  return -1;
}
