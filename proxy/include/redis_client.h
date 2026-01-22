#ifndef REDIS_CLIENT_H
#define REDIS_CLIENT_H

#include "config.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Devuelve 1 si existe (hit), 0 si no existe (miss), -1 si error.
// Si hit, *out_buf se asigna (malloc) y *out_len contiene longitud. El caller debe free().
int redis_get_bytes(const ProxyConfig* cfg, const char* key, char** out_buf, size_t* out_len);

// Devuelve 0 si ok, -1 si error.
int redis_setex_bytes(const ProxyConfig* cfg, const char* key, int ttl_seconds, const char* buf, size_t len);
int redis_del_key(const ProxyConfig* cfg, const char* key);

// Sets
// Devuelve 1 si el elemento se agregó (no existía), 0 si ya existía, -1 si error.
int redis_sadd(const ProxyConfig* cfg, const char* set_key, const char* member);
int redis_srem(const ProxyConfig* cfg, const char* set_key, const char* member);
// Devuelve 1 si es miembro, 0 si no, -1 si error.
int redis_sismember(const ProxyConfig* cfg, const char* set_key, const char* member);
// Devuelve 0 si ok, -1 si error. out_count se llena.
int redis_scard(const ProxyConfig* cfg, const char* set_key, long long* out_count);
// Devuelve 1 si obtuvo un member, 0 si set vacío, -1 si error. Caller debe free(out_member) si 1.
int redis_srandmember(const ProxyConfig* cfg, const char* set_key, char** out_member);

// Sorted sets
int redis_zadd(const ProxyConfig* cfg, const char* zkey, double score, const char* member);
int redis_zincrby(const ProxyConfig* cfg, const char* zkey, double inc, const char* member);
int redis_zrem(const ProxyConfig* cfg, const char* zkey, const char* member);
// Devuelve 1 si obtuvo un member, 0 si vacío, -1 si error. Caller debe free(out_member) si 1.
int redis_zpopmin_member(const ProxyConfig* cfg, const char* zkey, char** out_member);
int redis_zpopmax_member(const ProxyConfig* cfg, const char* zkey, char** out_member);

// Lists
int redis_rpush(const ProxyConfig* cfg, const char* list_key, const char* member);
// Devuelve 1 si obtuvo un member, 0 si lista vacía, -1 si error. Caller debe free(out_member) si 1.
int redis_lpop(const ProxyConfig* cfg, const char* list_key, char** out_member);

#ifdef __cplusplus
}
#endif

#endif
