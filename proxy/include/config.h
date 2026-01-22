#ifndef CONFIG_H
#define CONFIG_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_ROUTES 64
#define MAX_HOST   256

#define MAX_API_KEYS 32
#define MAX_KEY_LEN  128

typedef struct {
  char host[MAX_HOST];   // host exacto, opcional con :puerto (ej: api.local o api.local:8080)
  char upstream_host[MAX_HOST];
  int  upstream_port;
} RouteRule;

typedef enum {
  CACHE_POLICY_LRU = 0,
  CACHE_POLICY_LFU = 1,
  CACHE_POLICY_FIFO = 2,
  CACHE_POLICY_MRU = 3,
  CACHE_POLICY_RANDOM = 4
} CachePolicy;

typedef struct {
  int listen_port;

  // Routing
  RouteRule routes[MAX_ROUTES];
  size_t route_count;

  // Default upstream (si no hay match y no se permite any-host)
  char default_upstream_host[MAX_HOST];
  int  default_upstream_port;
  int  has_default_upstream;

  // Si es 1, permite conectar al Host del request (útil para sitios externos)
  int allow_any_host;

  // Límites
  size_t max_header_bytes; // bytes máximos para headers
  size_t max_body_bytes;   // bytes máximos para body (Content-Length)

  // Auth (x-api-key)
  int require_api_key;
  char api_keys[MAX_API_KEYS][MAX_KEY_LEN];
  size_t api_key_count;

  // Cache + Redis
  int cache_enabled;
  CachePolicy cache_policy;
  int cache_max_items;
  int cache_ttl_seconds;
  size_t cache_max_object_bytes;

  char redis_host[MAX_HOST];
  int  redis_port;
} ProxyConfig;

int config_load_from_env(ProxyConfig* cfg);
void config_print(const ProxyConfig* cfg);

const char* cache_policy_to_string(CachePolicy p);

#ifdef __cplusplus
}
#endif

#endif
