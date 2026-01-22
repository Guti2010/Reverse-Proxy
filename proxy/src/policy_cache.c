#include "policy_cache.h"
#include "redis_client.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>

#define CACHE_KEYS_SET  "cache:keys"
#define CACHE_LRU_ZSET  "cache:lru"
#define CACHE_LFU_ZSET  "cache:lfu"
#define CACHE_FIFO_LIST "cache:fifo"

static int send_all(int fd, const char* buf, size_t len) {
  size_t off = 0;
  while (off < len) {
    ssize_t n = send(fd, buf + off, len - off, 0);
    if (n <= 0) return -1;
    off += (size_t)n;
  }
  return 0;
}

static long long now_millis_ll(void) {
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000LL);
}

static void normalize_host(const char* in, char* out, size_t out_sz) {
  if (!in) { out[0] = '\0'; return; }
  strncpy(out, in, out_sz - 1);
  out[out_sz - 1] = '\0';
  char* colon = strchr(out, ':');
  if (colon) *colon = '\0';
}

static uint64_t fnv1a64(const void* data, size_t len) {
  const uint8_t* p = (const uint8_t*)data;
  uint64_t h = 1469598103934665603ULL;
  for (size_t i = 0; i < len; i++) {
    h ^= (uint64_t)p[i];
    h *= 1099511628211ULL;
  }
  return h;
}

// Member corto y estable: k:<hash64>
static void build_cache_member(const HttpRequest* req, char* out, size_t out_sz) {
  char host_norm[256];
  normalize_host(req->host, host_norm, sizeof(host_norm));

  // hash de "host|path"
  char tmp[4096];
  int n = snprintf(tmp, sizeof(tmp), "%s|%s", host_norm, req->path);
  if (n <= 0) n = 0;
  if ((size_t)n >= sizeof(tmp)) n = (int)(sizeof(tmp) - 1);

  uint64_t h = fnv1a64(tmp, (size_t)n);
  snprintf(out, out_sz, "k:%016llx", (unsigned long long)h);
}

static void build_value_key(const char* member, char* out, size_t out_sz) {
  snprintf(out, out_sz, "cache:v:%s", member);
}

static void cache_meta_remove_all(const ProxyConfig* cfg, const char* member) {
  (void)cfg;
  redis_srem(cfg, CACHE_KEYS_SET, member);
  redis_zrem(cfg, CACHE_LRU_ZSET, member);
  redis_zrem(cfg, CACHE_LFU_ZSET, member);
  // FIFO list no se limpia (puede quedar entrada stale). Se filtra al evict.
}

static void cache_meta_on_hit(const ProxyConfig* cfg, const char* member) {
  if (!cfg->cache_enabled) return;

  long long now = now_millis_ll();
  switch (cfg->cache_policy) {
    case CACHE_POLICY_LRU:
    case CACHE_POLICY_MRU:
      (void)redis_zadd(cfg, CACHE_LRU_ZSET, (double)now, member);
      break;
    case CACHE_POLICY_LFU:
      (void)redis_zincrby(cfg, CACHE_LFU_ZSET, 1.0, member);
      break;
    case CACHE_POLICY_FIFO:
    case CACHE_POLICY_RANDOM:
    default:
      break;
  }
}

static void cache_meta_on_store(const ProxyConfig* cfg, const char* member) {
  if (!cfg->cache_enabled) return;

  // Agregar a set principal (sirve para conteo y RANDOM)
  int added = redis_sadd(cfg, CACHE_KEYS_SET, member);
  if (added < 0) return;

  long long now = now_millis_ll();
  switch (cfg->cache_policy) {
    case CACHE_POLICY_LRU:
    case CACHE_POLICY_MRU:
      (void)redis_zadd(cfg, CACHE_LRU_ZSET, (double)now, member);
      break;
    case CACHE_POLICY_LFU:
      // Inicializar frecuencia a 1 (sobrescribe si existía por meta stale)
      (void)redis_zadd(cfg, CACHE_LFU_ZSET, 1.0, member);
      break;
    case CACHE_POLICY_FIFO:
      // Evitar duplicados en FIFO: solo encolar si fue recién agregado
      if (added == 1) (void)redis_rpush(cfg, CACHE_FIFO_LIST, member);
      break;
    case CACHE_POLICY_RANDOM:
    default:
      break;
  }
}

static int select_victim_fifo(const ProxyConfig* cfg, char** out_member) {
  // Puede haber entradas stale, filtramos con SISMEMBER
  for (int i = 0; i < 32; i++) {
    char* m = NULL;
    int rc = redis_lpop(cfg, CACHE_FIFO_LIST, &m);
    if (rc < 0) return -1;
    if (rc == 0) return 0; // lista vacía

    int ismem = redis_sismember(cfg, CACHE_KEYS_SET, m);
    if (ismem == 1) { *out_member = m; return 1; }
    free(m);
    if (ismem < 0) return -1;
  }
  return 0;
}

static int select_victim_zpop(const ProxyConfig* cfg, const char* zkey, int pop_max, char** out_member) {
  for (int i = 0; i < 32; i++) {
    char* m = NULL;
    int rc = pop_max ? redis_zpopmax_member(cfg, zkey, &m) : redis_zpopmin_member(cfg, zkey, &m);
    if (rc < 0) return -1;
    if (rc == 0) return 0;

    int ismem = redis_sismember(cfg, CACHE_KEYS_SET, m);
    if (ismem == 1) { *out_member = m; return 1; }
    free(m);
    if (ismem < 0) return -1;
  }
  return 0;
}

static int select_victim_random(const ProxyConfig* cfg, char** out_member) {
  return redis_srandmember(cfg, CACHE_KEYS_SET, out_member);
}

static int select_victim(const ProxyConfig* cfg, char** out_member) {
  *out_member = NULL;

  switch (cfg->cache_policy) {
    case CACHE_POLICY_FIFO:
      return select_victim_fifo(cfg, out_member);
    case CACHE_POLICY_LRU:
      return select_victim_zpop(cfg, CACHE_LRU_ZSET, 0, out_member);
    case CACHE_POLICY_MRU:
      return select_victim_zpop(cfg, CACHE_LRU_ZSET, 1, out_member);
    case CACHE_POLICY_LFU:
      return select_victim_zpop(cfg, CACHE_LFU_ZSET, 0, out_member);
    case CACHE_POLICY_RANDOM:
    default:
      return select_victim_random(cfg, out_member);
  }
}

static void evict_member(const ProxyConfig* cfg, const char* member) {
  char vkey[128];
  build_value_key(member, vkey, sizeof(vkey));
  (void)redis_del_key(cfg, vkey);
  cache_meta_remove_all(cfg, member);
}

static void cache_evict_if_needed(const ProxyConfig* cfg) {
  if (!cfg->cache_enabled) return;

  long long count = 0;
  if (redis_scard(cfg, CACHE_KEYS_SET, &count) != 0) return;

  while (count > (long long)cfg->cache_max_items) {
    char* victim = NULL;
    int rc = select_victim(cfg, &victim);
    if (rc <= 0) break;

    evict_member(cfg, victim);
    free(victim);

    if (redis_scard(cfg, CACHE_KEYS_SET, &count) != 0) break;
  }
}

CacheResult policy_cache_lookup(const ProxyConfig* cfg, const HttpRequest* req, int client_fd) {
  if (!cfg->cache_enabled) return CACHE_MISS;
  if (strcasecmp(req->method, "GET") != 0) return CACHE_MISS;

  char member[64];
  build_cache_member(req, member, sizeof(member));

  char vkey[128];
  build_value_key(member, vkey, sizeof(vkey));

  char* buf = NULL;
  size_t len = 0;
  int rc = redis_get_bytes(cfg, vkey, &buf, &len);
  if (rc < 0) return CACHE_MISS;

  if (rc == 0) {
    // value expiró pero meta puede quedar; limpiar meta principal
    cache_meta_remove_all(cfg, member);
    return CACHE_MISS;
  }

  // HIT
  if (send_all(client_fd, buf, len) != 0) {
    free(buf);
    return CACHE_MISS;
  }
  free(buf);

  cache_meta_on_hit(cfg, member);
  return CACHE_HIT;
}

static int should_cache_response(const ProxyConfig* cfg, const HttpRequest* req, const char* resp, size_t resp_len) {
  (void)resp;

  if (!cfg->cache_enabled) return 0;
  if (strcasecmp(req->method, "GET") != 0) return 0;

  // No cachear truncado (si capturaste exactamente al límite, asume truncamiento)
  if (resp_len == cfg->cache_max_object_bytes) return 0;

  if (resp_len > cfg->cache_max_object_bytes) return 0;

  // Aceptamos únicamente 200 para MVP
  // Parse simple: "HTTP/1.1 200"
  if (resp_len < 12) return 0;
  const char* p = strstr(resp, " ");
  if (!p || (size_t)(p - resp) > 16) return 0;
  int code = atoi(p + 1);
  if (code != 200) return 0;

  return 1;
}

int policy_cache_store(const ProxyConfig* cfg,
                       const HttpRequest* req,
                       const char* response_bytes,
                       size_t response_len)
{
  if (!should_cache_response(cfg, req, response_bytes, response_len))
    return 0;

  char member[64];
  build_cache_member(req, member, sizeof(member));

  char vkey[128];
  build_value_key(member, vkey, sizeof(vkey));

  // 1) Guardar el valor primero (con TTL)
  if (redis_setex_bytes(cfg,
                        vkey,
                        cfg->cache_ttl_seconds,
                        response_bytes,
                        response_len) != 0) {
    return -1;
  }

  // 2) Actualizar metadata (keys + política)
  cache_meta_on_store(cfg, member);

  // 3) Evictar SOLO si ahora se pasó del máximo
  cache_evict_if_needed(cfg);

  return 0;
}
