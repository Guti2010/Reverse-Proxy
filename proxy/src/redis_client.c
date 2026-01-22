#include "redis_client.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <stdio.h>
#include <ctype.h>

#include <sys/socket.h>
#include <netdb.h>
#include <arpa/inet.h>

typedef struct {
  int fd;
  char buf[4096];
  size_t pos;
  size_t len;
} RespReader;

static int connect_tcp(const char* host, int port) {
  char port_s[16];
  snprintf(port_s, sizeof(port_s), "%d", port);

  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;

  struct addrinfo* res = NULL;
  if (getaddrinfo(host, port_s, &hints, &res) != 0 || !res)
    return -1;

  int fd = -1;
  for (struct addrinfo* p = res; p; p = p->ai_next) {
    fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
    if (fd < 0) continue;
    if (connect(fd, p->ai_addr, p->ai_addrlen) == 0) break;
    close(fd);
    fd = -1;
  }

  freeaddrinfo(res);
  return fd;
}

static int send_all(int fd, const char* buf, size_t len) {
  size_t off = 0;
  while (off < len) {
    ssize_t n = send(fd, buf + off, len - off, 0);
    if (n <= 0) return -1;
    off += (size_t)n;
  }
  return 0;
}

static int rr_fill(RespReader* r) {
  if (r->pos < r->len) return 0;
  ssize_t n = recv(r->fd, r->buf, sizeof(r->buf), 0);
  if (n <= 0) return -1;
  r->pos = 0;
  r->len = (size_t)n;
  return 0;
}

static int rr_getc(RespReader* r, char* out) {
  if (rr_fill(r) != 0) return -1;
  *out = r->buf[r->pos++];
  return 0;
}

// Lee hasta CRLF, sin incluir CRLF. Devuelve 0 ok.
static int rr_readline(RespReader* r, char* out, size_t out_sz) {
  size_t w = 0;
  char c = 0;
  for (;;) {
    if (rr_getc(r, &c) != 0) return -1;
    if (c == '\r') {
      if (rr_getc(r, &c) != 0) return -1;
      if (c != '\n') return -1;
      break;
    }
    if (w + 1 >= out_sz) return -1;
    out[w++] = c;
  }
  out[w] = '\0';
  return 0;
}

static int rr_readn(RespReader* r, char* out, size_t n) {
  size_t off = 0;
  while (off < n) {
    if (rr_fill(r) != 0) return -1;
    size_t avail = r->len - r->pos;
    size_t take = n - off;
    if (take > avail) take = avail;
    memcpy(out + off, r->buf + r->pos, take);
    r->pos += take;
    off += take;
  }
  return 0;
}

static int resp_read_int(RespReader* r, long long* out) {
  char line[64];
  if (rr_readline(r, line, sizeof(line)) != 0) return -1;
  char* end = NULL;
  long long v = strtoll(line, &end, 10);
  if (!end || *end != '\0') return -1;
  *out = v;
  return 0;
}

static int resp_read_simple_or_error(RespReader* r) {
  // '+' o '-'
  char line[256];
  if (rr_readline(r, line, sizeof(line)) != 0) return -1;
  // si es error, devolvemos -1
  return 0;
}

// Lee bulk string. Retorna:
//  1: bulk presente (caller debe free)
//  0: nil bulk
// -1: error
static int resp_read_bulk(RespReader* r, char** out_buf, size_t* out_len) {
  long long blen = 0;
  if (resp_read_int(r, &blen) != 0) return -1;
  if (blen == -1) {
    *out_buf = NULL;
    *out_len = 0;
    return 0;
  }
  if (blen < 0 || blen > (long long)(64 * 1024 * 1024)) return -1;

  char* buf = (char*)malloc((size_t)blen);
  if (!buf) return -1;
  if (rr_readn(r, buf, (size_t)blen) != 0) { free(buf); return -1; }

  // consumir CRLF final
  char crlf[2];
  if (rr_readn(r, crlf, 2) != 0) { free(buf); return -1; }
  if (crlf[0] != '\r' || crlf[1] != '\n') { free(buf); return -1; }

  *out_buf = buf;
  *out_len = (size_t)blen;
  return 1;
}

// Envía un comando RESP (argc/argv). Devuelve fd conectado o -1.
static int redis_send_cmd(const ProxyConfig* cfg, int argc, const char** argv, const size_t* argl) {
  int fd = connect_tcp(cfg->redis_host, cfg->redis_port);
  if (fd < 0) return -1;

  char head[64];
  int n = snprintf(head, sizeof(head), "*%d\r\n", argc);
  if (n <= 0 || (size_t)n >= sizeof(head)) { close(fd); return -1; }
  if (send_all(fd, head, (size_t)n) != 0) { close(fd); return -1; }

  for (int i = 0; i < argc; i++) {
    char h2[64];
    int m = snprintf(h2, sizeof(h2), "$%zu\r\n", argl[i]);
    if (m <= 0 || (size_t)m >= sizeof(h2)) { close(fd); return -1; }
    if (send_all(fd, h2, (size_t)m) != 0) { close(fd); return -1; }
    if (send_all(fd, argv[i], argl[i]) != 0) { close(fd); return -1; }
    if (send_all(fd, "\r\n", 2) != 0) { close(fd); return -1; }
  }

  return fd;
}

static int redis_expect_integer(const ProxyConfig* cfg, int argc, const char** argv, const size_t* argl, long long* out_int) {
  int fd = redis_send_cmd(cfg, argc, argv, argl);
  if (fd < 0) return -1;

  RespReader r;
  memset(&r, 0, sizeof(r));
  r.fd = fd;

  char t = 0;
  if (rr_getc(&r, &t) != 0) { close(fd); return -1; }

  if (t == ':') {
    long long v = 0;
    int rc = resp_read_int(&r, &v);
    close(fd);
    if (rc != 0) return -1;
    *out_int = v;
    return 0;
  }

  if (t == '-') {
    // error
    close(fd);
    return -1;
  }

  if (t == '+') {
    // OK pero no es int
    close(fd);
    return -1;
  }

  close(fd);
  return -1;
}

static int redis_expect_simple_ok(const ProxyConfig* cfg, int argc, const char** argv, const size_t* argl) {
  int fd = redis_send_cmd(cfg, argc, argv, argl);
  if (fd < 0) return -1;

  RespReader r;
  memset(&r, 0, sizeof(r));
  r.fd = fd;

  char t = 0;
  if (rr_getc(&r, &t) != 0) { close(fd); return -1; }
  if (t == '+') {
    int rc = resp_read_simple_or_error(&r);
    close(fd);
    return rc;
  }
  if (t == ':') {
    long long v = 0;
    int rc = resp_read_int(&r, &v);
    close(fd);
    return rc == 0 ? 0 : -1;
  }
  if (t == '-') {
    close(fd);
    return -1;
  }
  close(fd);
  return -1;
}

static int redis_expect_bulk(const ProxyConfig* cfg, int argc, const char** argv, const size_t* argl, char** out_buf, size_t* out_len, int* out_is_nil) {
  *out_buf = NULL;
  *out_len = 0;
  *out_is_nil = 0;

  int fd = redis_send_cmd(cfg, argc, argv, argl);
  if (fd < 0) return -1;

  RespReader r;
  memset(&r, 0, sizeof(r));
  r.fd = fd;

  char t = 0;
  if (rr_getc(&r, &t) != 0) { close(fd); return -1; }

  if (t == '$') {
    char* b = NULL;
    size_t l = 0;
    int rc = resp_read_bulk(&r, &b, &l);
    close(fd);
    if (rc < 0) return -1;
    if (rc == 0) { *out_is_nil = 1; return 0; }
    *out_buf = b;
    *out_len = l;
    return 0;
  }

  if (t == '-') {
    close(fd);
    return -1;
  }

  close(fd);
  return -1;
}

// Lee respuesta tipo array y extrae el primer bulk string.
// Formato esperado: *2\r\n$<len>\r\n<member>\r\n$<len>\r\n<score>\r\n
static int redis_expect_array_first_bulk(const ProxyConfig* cfg, int argc, const char** argv, const size_t* argl, char** out_member) {
  *out_member = NULL;

  int fd = redis_send_cmd(cfg, argc, argv, argl);
  if (fd < 0) return -1;

  RespReader r;
  memset(&r, 0, sizeof(r));
  r.fd = fd;

  char t = 0;
  if (rr_getc(&r, &t) != 0) { close(fd); return -1; }

  if (t == '*') {
    long long cnt = 0;
    if (resp_read_int(&r, &cnt) != 0) { close(fd); return -1; }
    if (cnt == 0) { close(fd); return 0; }
    if (cnt < 0) { close(fd); return -1; }

    // primer elemento: bulk (member)
    if (rr_getc(&r, &t) != 0) { close(fd); return -1; }
    if (t != '$') { close(fd); return -1; }

    char* m = NULL;
    size_t ml = 0;
    int rc = resp_read_bulk(&r, &m, &ml);
    if (rc <= 0) { close(fd); return rc == 0 ? 0 : -1; }

    // Segundo elemento (score) puede ser bulk; lo descartamos si existe
    if (cnt >= 2) {
      if (rr_getc(&r, &t) != 0) { free(m); close(fd); return -1; }
      if (t == '$') {
        char* s = NULL;
        size_t sl = 0;
        int rc2 = resp_read_bulk(&r, &s, &sl);
        if (rc2 > 0) free(s);
      } else if (t == ':') {
        long long dummy = 0;
        (void)resp_read_int(&r, &dummy);
      } else if (t == '+') {
        (void)resp_read_simple_or_error(&r);
      } else if (t == '-') {
        // ignore
        (void)resp_read_simple_or_error(&r);
      }
    }

    close(fd);
    *out_member = m;
    return 1;
  }

  if (t == '-') {
    close(fd);
    return -1;
  }

  close(fd);
  return -1;
}

int redis_get_bytes(const ProxyConfig* cfg, const char* key, char** out_buf, size_t* out_len) {
  const char* argv[2] = {"GET", key};
  size_t argl[2] = {3, strlen(key)};
  char* b = NULL;
  size_t l = 0;
  int is_nil = 0;

  if (redis_expect_bulk(cfg, 2, argv, argl, &b, &l, &is_nil) != 0) return -1;
  if (is_nil) {
    *out_buf = NULL;
    *out_len = 0;
    return 0; // miss
  }
  *out_buf = b;
  *out_len = l;
  return 1; // hit
}

int redis_setex_bytes(const ProxyConfig* cfg, const char* key, int ttl_seconds, const char* buf, size_t len) {
  char ttl_s[32];
  snprintf(ttl_s, sizeof(ttl_s), "%d", ttl_seconds);

  const char* argv[4] = {"SETEX", key, ttl_s, buf};
  size_t argl[4] = {5, strlen(key), strlen(ttl_s), len};

  return redis_expect_simple_ok(cfg, 4, argv, argl);
}

int redis_del_key(const ProxyConfig* cfg, const char* key) {
  const char* argv[2] = {"DEL", key};
  size_t argl[2] = {3, strlen(key)};

  long long v = 0;
  int rc = redis_expect_integer(cfg, 2, argv, argl, &v);
  return rc == 0 ? 0 : -1;
}

int redis_sadd(const ProxyConfig* cfg, const char* set_key, const char* member) {
  const char* argv[3] = {"SADD", set_key, member};
  size_t argl[3] = {4, strlen(set_key), strlen(member)};

  long long v = 0;
  if (redis_expect_integer(cfg, 3, argv, argl, &v) != 0) return -1;
  return (v == 1) ? 1 : 0;
}

int redis_srem(const ProxyConfig* cfg, const char* set_key, const char* member) {
  const char* argv[3] = {"SREM", set_key, member};
  size_t argl[3] = {4, strlen(set_key), strlen(member)};

  long long v = 0;
  if (redis_expect_integer(cfg, 3, argv, argl, &v) != 0) return -1;
  (void)v;
  return 0;
}

int redis_sismember(const ProxyConfig* cfg, const char* set_key, const char* member) {
  const char* argv[3] = {"SISMEMBER", set_key, member};
  size_t argl[3] = {9, strlen(set_key), strlen(member)};

  long long v = 0;
  if (redis_expect_integer(cfg, 3, argv, argl, &v) != 0) return -1;
  return (v == 1) ? 1 : 0;
}

int redis_scard(const ProxyConfig* cfg, const char* set_key, long long* out_count) {
  const char* argv[2] = {"SCARD", set_key};
  size_t argl[2] = {5, strlen(set_key)};

  long long v = 0;
  if (redis_expect_integer(cfg, 2, argv, argl, &v) != 0) return -1;
  *out_count = v;
  return 0;
}

int redis_srandmember(const ProxyConfig* cfg, const char* set_key, char** out_member) {
  const char* argv[2] = {"SRANDMEMBER", set_key};
  size_t argl[2] = {11, strlen(set_key)};

  char* b = NULL;
  size_t l = 0;
  int is_nil = 0;
  if (redis_expect_bulk(cfg, 2, argv, argl, &b, &l, &is_nil) != 0) return -1;
  if (is_nil) return 0;
  // b no termina en '\0', hacemos copia null-terminated para facilidad
  char* s = (char*)malloc(l + 1);
  if (!s) { free(b); return -1; }
  memcpy(s, b, l);
  s[l] = '\0';
  free(b);
  *out_member = s;
  return 1;
}

int redis_zadd(const ProxyConfig* cfg, const char* zkey, double score, const char* member) {
  char score_s[64];
  snprintf(score_s, sizeof(score_s), "%.0f", score);

  const char* argv[4] = {"ZADD", zkey, score_s, member};
  size_t argl[4] = {4, strlen(zkey), strlen(score_s), strlen(member)};

  long long v = 0;
  int rc = redis_expect_integer(cfg, 4, argv, argl, &v);
  return rc == 0 ? 0 : -1;
}

int redis_zincrby(const ProxyConfig* cfg, const char* zkey, double inc, const char* member) {
  char inc_s[64];
  snprintf(inc_s, sizeof(inc_s), "%.0f", inc);

  const char* argv[4] = {"ZINCRBY", zkey, inc_s, member};
  size_t argl[4] = {7, strlen(zkey), strlen(inc_s), strlen(member)};

  // Redis devuelve bulk (nuevo score), lo ignoramos
  char* b = NULL;
  size_t l = 0;
  int is_nil = 0;
  if (redis_expect_bulk(cfg, 4, argv, argl, &b, &l, &is_nil) != 0) return -1;
  if (b) free(b);
  return 0;
}

int redis_zrem(const ProxyConfig* cfg, const char* zkey, const char* member) {
  const char* argv[3] = {"ZREM", zkey, member};
  size_t argl[3] = {4, strlen(zkey), strlen(member)};

  long long v = 0;
  int rc = redis_expect_integer(cfg, 3, argv, argl, &v);
  return rc == 0 ? 0 : -1;
}

int redis_zpopmin_member(const ProxyConfig* cfg, const char* zkey, char** out_member) {
  const char* argv[3] = {"ZPOPMIN", zkey, "1"};
  size_t argl[3] = {7, strlen(zkey), 1};

  char* m = NULL;
  int rc = redis_expect_array_first_bulk(cfg, 3, argv, argl, &m);
  if (rc < 0) return -1;
  if (rc == 0) return 0;
  // asegurar null-terminated
  size_t l = strlen(m);
  (void)l;
  *out_member = m;
  return 1;
}

int redis_zpopmax_member(const ProxyConfig* cfg, const char* zkey, char** out_member) {
  const char* argv[3] = {"ZPOPMAX", zkey, "1"};
  size_t argl[3] = {7, strlen(zkey), 1};

  char* m = NULL;
  int rc = redis_expect_array_first_bulk(cfg, 3, argv, argl, &m);
  if (rc < 0) return -1;
  if (rc == 0) return 0;
  *out_member = m;
  return 1;
}

int redis_rpush(const ProxyConfig* cfg, const char* list_key, const char* member) {
  const char* argv[3] = {"RPUSH", list_key, member};
  size_t argl[3] = {5, strlen(list_key), strlen(member)};

  long long v = 0;
  int rc = redis_expect_integer(cfg, 3, argv, argl, &v);
  return rc == 0 ? 0 : -1;
}

int redis_lpop(const ProxyConfig* cfg, const char* list_key, char** out_member) {
  const char* argv[2] = {"LPOP", list_key};
  size_t argl[2] = {4, strlen(list_key)};

  char* b = NULL;
  size_t l = 0;
  int is_nil = 0;
  if (redis_expect_bulk(cfg, 2, argv, argl, &b, &l, &is_nil) != 0) return -1;
  if (is_nil) return 0;

  char* s = (char*)malloc(l + 1);
  if (!s) { free(b); return -1; }
  memcpy(s, b, l);
  s[l] = '\0';
  free(b);
  *out_member = s;
  return 1;
}
