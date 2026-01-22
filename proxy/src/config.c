#include "config.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>
#include <ctype.h>

static int parse_int_port(const char* s, int* out) {
  if (!s || !*s) return -1;
  char* end = NULL;
  long v = strtol(s, &end, 10);
  if (!end || *end != '\0') return -1;
  if (v < 1 || v > 65535) return -1;
  *out = (int)v;
  return 0;
}

static void trim(char* s) {
  if (!s) return;
  size_t n = strlen(s);
  while (n > 0 && isspace((unsigned char)s[n-1])) s[--n] = '\0';
  size_t i = 0;
  while (s[i] && isspace((unsigned char)s[i])) i++;
  if (i > 0) memmove(s, s+i, strlen(s+i)+1);
}

// ROUTES="host1=up1:8080,host2=up2:80"
static int parse_routes(const char* env, ProxyConfig* cfg) {
  cfg->route_count = 0;
  if (!env || !*env) return 0;

  char* tmp = strdup(env);
  if (!tmp) return -1;

  char* save = NULL;
  char* tok = strtok_r(tmp, ",", &save);
  while (tok) {
    if (cfg->route_count >= MAX_ROUTES) break;

    char* eq = strchr(tok, '=');
    if (!eq) { tok = strtok_r(NULL, ",", &save); continue; }
    *eq = '\0';
    char* host = tok;
    char* up = eq + 1;
    trim(host); trim(up);
    if (!*host || !*up) { tok = strtok_r(NULL, ",", &save); continue; }

    char* colon = strrchr(up, ':');
    if (!colon) { tok = strtok_r(NULL, ",", &save); continue; }
    *colon = '\0';
    char* up_host = up;
    char* up_port_s = colon + 1;
    trim(up_host); trim(up_port_s);

    int up_port = 0;
    if (parse_int_port(up_port_s, &up_port) != 0) { tok = strtok_r(NULL, ",", &save); continue; }

    RouteRule* rr = &cfg->routes[cfg->route_count++];
    strncpy(rr->host, host, MAX_HOST-1);
    rr->host[MAX_HOST-1] = '\0';
    strncpy(rr->upstream_host, up_host, MAX_HOST-1);
    rr->upstream_host[MAX_HOST-1] = '\0';
    rr->upstream_port = up_port;

    tok = strtok_r(NULL, ",", &save);
  }

  free(tmp);
  return 0;
}

static CachePolicy parse_cache_policy(const char* s) {
  if (!s || !*s) return CACHE_POLICY_LRU;
  if (strcasecmp(s, "LRU") == 0) return CACHE_POLICY_LRU;
  if (strcasecmp(s, "LFU") == 0) return CACHE_POLICY_LFU;
  if (strcasecmp(s, "FIFO") == 0) return CACHE_POLICY_FIFO;
  if (strcasecmp(s, "MRU") == 0) return CACHE_POLICY_MRU;
  if (strcasecmp(s, "RANDOM") == 0) return CACHE_POLICY_RANDOM;
  return CACHE_POLICY_LRU;
}

const char* cache_policy_to_string(CachePolicy p) {
  switch (p) {
    case CACHE_POLICY_LRU: return "LRU";
    case CACHE_POLICY_LFU: return "LFU";
    case CACHE_POLICY_FIFO: return "FIFO";
    case CACHE_POLICY_MRU: return "MRU";
    case CACHE_POLICY_RANDOM: return "RANDOM";
    default: return "LRU";
  }
}

static void parse_api_keys(const char* env, ProxyConfig* cfg) {
  cfg->api_key_count = 0;
  if (!env || !*env) return;

  char* tmp = strdup(env);
  if (!tmp) return;

  char* save = NULL;
  char* tok = strtok_r(tmp, ",", &save);
  while (tok && cfg->api_key_count < MAX_API_KEYS) {
    trim(tok);
    if (*tok) {
      strncpy(cfg->api_keys[cfg->api_key_count], tok, MAX_KEY_LEN-1);
      cfg->api_keys[cfg->api_key_count][MAX_KEY_LEN-1] = '\0';
      cfg->api_key_count++;
    }
    tok = strtok_r(NULL, ",", &save);
  }

  free(tmp);
}

int config_load_from_env(ProxyConfig* cfg) {
  memset(cfg, 0, sizeof(*cfg));

  // Listen
  const char* lp = getenv("LISTEN_PORT");
  cfg->listen_port = lp ? atoi(lp) : 8080;
  if (cfg->listen_port < 1 || cfg->listen_port > 65535) cfg->listen_port = 8080;

  // Routing
  const char* allow = getenv("ALLOW_ANY_HOST");
  cfg->allow_any_host = (allow && atoi(allow) == 1) ? 1 : 0;

  cfg->max_header_bytes = 64 * 1024;
  cfg->max_body_bytes   = 1024 * 1024;

  const char* mh = getenv("MAX_HEADER_BYTES");
  if (mh && *mh) cfg->max_header_bytes = (size_t)strtoul(mh, NULL, 10);

  const char* mb = getenv("MAX_BODY_BYTES");
  if (mb && *mb) cfg->max_body_bytes = (size_t)strtoul(mb, NULL, 10);

  const char* routes = getenv("ROUTES");
  if (parse_routes(routes, cfg) != 0) return -1;

  const char* def = getenv("DEFAULT_UPSTREAM"); // "host:port"
  if (def && *def) {
    char tmp[MAX_HOST];
    strncpy(tmp, def, MAX_HOST-1);
    tmp[MAX_HOST-1] = '\0';

    char* colon = strrchr(tmp, ':');
    if (colon) {
      *colon = '\0';
      int port = 0;
      if (parse_int_port(colon+1, &port) == 0) {
        trim(tmp);
        strncpy(cfg->default_upstream_host, tmp, MAX_HOST-1);
        cfg->default_upstream_host[MAX_HOST-1] = '\0';
        cfg->default_upstream_port = port;
        cfg->has_default_upstream = 1;
      }
    }
  }

  if (!cfg->allow_any_host && !cfg->has_default_upstream && cfg->route_count == 0) {
    log_error("Config inválida: define DEFAULT_UPSTREAM o ROUTES, o habilita ALLOW_ANY_HOST=1");
    return -1;
  }

  // Auth
  const char* rak = getenv("REQUIRE_API_KEY");
  cfg->require_api_key = (rak && atoi(rak) == 1) ? 1 : 0;

  const char* keys = getenv("API_KEYS"); // "k1,k2,k3"
  parse_api_keys(keys, cfg);

  if (cfg->require_api_key && cfg->api_key_count == 0) {
    log_error("Config inválida: REQUIRE_API_KEY=1 pero API_KEYS está vacío");
    return -1;
  }

  // Cache + Redis
  const char* ce = getenv("CACHE_ENABLED");
  cfg->cache_enabled = (ce && atoi(ce) == 1) ? 1 : 0;

  cfg->cache_policy = parse_cache_policy(getenv("CACHE_POLICY"));
  cfg->cache_max_items = 100;
  cfg->cache_ttl_seconds = 30;
  cfg->cache_max_object_bytes = 256 * 1024;

  const char* cmi = getenv("CACHE_MAX_ITEMS");
  if (cmi && *cmi) cfg->cache_max_items = atoi(cmi);

  const char* ttl = getenv("CACHE_TTL_SECONDS");
  if (ttl && *ttl) cfg->cache_ttl_seconds = atoi(ttl);

  const char* mo = getenv("CACHE_MAX_OBJECT_BYTES");
  if (mo && *mo) cfg->cache_max_object_bytes = (size_t)strtoul(mo, NULL, 10);

  cfg->redis_host[0] = '\0';
  cfg->redis_port = 6379;

  const char* rh = getenv("REDIS_HOST");
  if (rh && *rh) {
    strncpy(cfg->redis_host, rh, MAX_HOST-1);
    cfg->redis_host[MAX_HOST-1] = '\0';
  }

  const char* rp = getenv("REDIS_PORT");
  if (rp && *rp) cfg->redis_port = atoi(rp);

  if (cfg->cache_enabled) {
    if (cfg->redis_host[0] == '\0') {
      log_error("Config inválida: CACHE_ENABLED=1 pero REDIS_HOST no está definido");
      return -1;
    }
    if (cfg->redis_port < 1 || cfg->redis_port > 65535) {
      log_error("Config inválida: REDIS_PORT fuera de rango");
      return -1;
    }
    if (cfg->cache_max_items <= 0) {
      log_error("Config inválida: CACHE_MAX_ITEMS debe ser > 0");
      return -1;
    }
    if (cfg->cache_ttl_seconds <= 0) {
      log_error("Config inválida: CACHE_TTL_SECONDS debe ser > 0");
      return -1;
    }
  }

  return 0;
}

void config_print(const ProxyConfig* cfg) {
  log_info("LISTEN_PORT=%d", cfg->listen_port);
  log_info("ALLOW_ANY_HOST=%d", cfg->allow_any_host);
  log_info("MAX_HEADER_BYTES=%zu", cfg->max_header_bytes);
  log_info("MAX_BODY_BYTES=%zu", cfg->max_body_bytes);

  if (cfg->has_default_upstream) {
    log_info("DEFAULT_UPSTREAM=%s:%d", cfg->default_upstream_host, cfg->default_upstream_port);
  } else {
    log_info("DEFAULT_UPSTREAM=(none)");
  }

  for (size_t i = 0; i < cfg->route_count; i++) {
    log_info("ROUTE[%zu]=%s => %s:%d", i, cfg->routes[i].host, cfg->routes[i].upstream_host, cfg->routes[i].upstream_port);
  }

  log_info("REQUIRE_API_KEY=%d", cfg->require_api_key);
  log_info("API_KEY_COUNT=%zu", cfg->api_key_count);

  log_info("CACHE_ENABLED=%d", cfg->cache_enabled);
  if (cfg->cache_enabled) {
    log_info("CACHE_POLICY=%s", cache_policy_to_string(cfg->cache_policy));
    log_info("CACHE_MAX_ITEMS=%d", cfg->cache_max_items);
    log_info("CACHE_TTL_SECONDS=%d", cfg->cache_ttl_seconds);
    log_info("CACHE_MAX_OBJECT_BYTES=%zu", cfg->cache_max_object_bytes);
    log_info("REDIS=%s:%d", cfg->redis_host, cfg->redis_port);
  }
}
