#ifndef POLICY_CACHE_H
#define POLICY_CACHE_H

#include "config.h"
#include "http.h"

typedef enum {
  CACHE_MISS = 0,
  CACHE_HIT = 1
} CacheResult;

// Si HIT, escribe la respuesta cacheada al cliente.
CacheResult policy_cache_lookup(const ProxyConfig* cfg, const HttpRequest* req, int client_fd);

// Intenta almacenar response_bytes (response completo) si aplica.
// Devuelve 0 si ok (aunque no se cachee), -1 si error crítico.
int policy_cache_store(const ProxyConfig* cfg, const HttpRequest* req, const char* response_bytes, size_t response_len);

#endif
