#include "session.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netdb.h>
#include <fcntl.h>

static int send_all(int fd, const char* buf, size_t len) {
  size_t off = 0;
  while (off < len) {
    ssize_t n = send(fd, buf + off, len - off, 0);
    if (n <= 0) return -1;
    off += (size_t)n;
  }
  return 0;
}

static const char* skip_ws(const char* p, const char* end) {
  while (p < end && (*p==' ' || *p=='\t' || *p=='\r' || *p=='\n')) p++;
  return p;
}

// dado un puntero dentro del json, encuentra el rango exacto del objeto { ... } que inicia en la primera '{'
static int find_object_span(const char* start, const char* end, const char** out_obj_start, const char** out_obj_end) {
  const char* p = start;
  while (p < end && *p != '{') p++;
  if (p >= end) return 0;

  const char* obj_start = p;
  int depth = 0;

  for (; p < end; p++) {
    if (*p == '{') depth++;
    else if (*p == '}') {
      depth--;
      if (depth == 0) {
        *out_obj_start = obj_start;
        *out_obj_end   = p + 1; // incluye la '}'
        return 1;
      }
    }
  }
  return 0;
}

static int slice_contains_exact_auth(const char* obj_start, const char* obj_end, const char* mode) {
  // buscamos algo como: "auth":"pass" o "auth" : "pass"
  const char* p = obj_start;
  while (p < obj_end) {
    const char* a = strstr(p, "\"auth\"");
    if (!a || a >= obj_end) return 0;

    const char* q = a + 6; // después de "auth"
    q = skip_ws(q, obj_end);
    if (q >= obj_end || *q != ':') { p = a + 6; continue; }
    q++;
    q = skip_ws(q, obj_end);
    if (q >= obj_end || *q != '"') { p = a + 6; continue; }
    q++;

    size_t mlen = strlen(mode);
    if (q + mlen < obj_end && memcmp(q, mode, mlen) == 0 && q[mlen] == '"') {
      return 1;
    }

    p = a + 6;
  }
  return 0;
}

static char* replace_once(const char* src,
                          const char* key,
                          const char* val)
{
  const char* p = strstr(src, key);
  if (!p) return strdup(src);

  size_t newlen = strlen(src) - strlen(key) + strlen(val) + 1;
  char* out = malloc(newlen);
  if (!out) return NULL;

  size_t head = (size_t)(p - src);
  memcpy(out, src, head);
  strcpy(out + head, val);
  strcpy(out + head + strlen(val), p + strlen(key));
  return out;
}


static char* read_file(const char* path, size_t* out_len) {
  FILE* f = fopen(path, "rb");
  if (!f) return NULL;

  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (n < 0) { fclose(f); return NULL; }

  char* buf = (char*)malloc((size_t)n + 1);
  if (!buf) { fclose(f); return NULL; }

  size_t r = fread(buf, 1, (size_t)n, f);
  fclose(f);
  buf[r] = '\0';
  if (out_len) *out_len = r;
  return buf;
}

static const char* env_def(const char* k, const char* d) {
  const char* v = getenv(k);
  return (v && *v) ? v : d;
}

static int env_int_def(const char* k, int d) {
  const char* v = getenv(k);
  if (!v || !*v) return d;
  char* end = NULL;
  long x = strtol(v, &end, 10);
  if (!end || *end != '\0') return d;
  return (int)x;
}

AuthMode auth_mode_for_host(const HttpRequest* req) {
  const char* cfgp = env_def("AUTH_CONFIG_PATH", "/etc/proxy/auth/auth.json");
  size_t len = 0;
  char* json = read_file(cfgp, &len);
  if (!json) return AUTH_MODE_NONE; // si no hay config, NO auth

  const char* end = json + len;

  // host sin puerto
  const char* host = (req->host[0] ? req->host : "");
  char host_np[256];
  size_t i = 0;
  while (host[i] && host[i] != ':' && i + 1 < sizeof(host_np)) {
    host_np[i] = host[i];
    i++;
  }
  host_np[i] = '\0';

  char needle_host[300];
  snprintf(needle_host, sizeof(needle_host), "\"%s\"", host_np);

  char* hp = strstr(json, needle_host);
  if (!hp) { free(json); return AUTH_MODE_NONE; } // sin defaults

  // encontrar solo el objeto { ... } de ESTE host
  const char* obj_s = NULL;
  const char* obj_e = NULL;
  if (!find_object_span(hp, end, &obj_s, &obj_e)) {
    free(json);
    return AUTH_MODE_NONE;
  }

  AuthMode mode = AUTH_MODE_NONE;
  if (slice_contains_exact_auth(obj_s, obj_e, "pass")) mode = AUTH_MODE_PASS;
  else if (slice_contains_exact_auth(obj_s, obj_e, "key")) mode = AUTH_MODE_KEY;
  else if (slice_contains_exact_auth(obj_s, obj_e, "none")) mode = AUTH_MODE_NONE;

  free(json);
  return mode;
}




static int auth_pass_allows_user(const HttpRequest* req, const char* user, const char* pass) {
  const char* cfgp = env_def("AUTH_CONFIG_PATH", "/etc/proxy/auth/auth.json");
  size_t len = 0;
  char* json = read_file(cfgp, &len);
  if (!json) return 0;

  // host actual (ej: web.local)
  const char* host = req->host[0] ? req->host : "";
  // quitar puerto si viene "web.local:18080"
  char host_np[256];
  size_t i = 0;
  while (host[i] && host[i] != ':' && i + 1 < sizeof(host_np)) { host_np[i] = host[i]; i++; }
  host_np[i] = '\0';

  // buscamos el bloque del host:  "web.local": { ... "pass": [ ... ] }
  char needle_host[300];
  snprintf(needle_host, sizeof(needle_host), "\"%s\"", host_np);

  char* p = strstr(json, needle_host);
  if (!p) { free(json); return 0; }

  // buscamos "pass" después del host
  char* pass_key = strstr(p, "\"pass\"");
  if (!pass_key) { free(json); return 0; }

  // credencial exacta: "user:pass"
  char cred[300];
  snprintf(cred, sizeof(cred), "\"%s:%s\"", user, pass);

  int ok = (strstr(pass_key, cred) != NULL);
  free(json);
  return ok;
}

int auth_key_allows(const HttpRequest* req) {
  // 1. Buscar header x-api-key
  const char* p = req->raw;
  const char* end = req->raw + req->header_len;

  const char* v = NULL;

  // saltar request line
  while (p + 1 < end) {
    if (p[0] == '\r' && p[1] == '\n') {
      p += 2;
      break;
    }
    p++;
  }

  while (p < end) {
    const char* line_end = memchr(p, '\n', (size_t)(end - p));
    if (!line_end) break;
    const char* le = line_end;
    if (le > p && le[-1] == '\r') le--;

    if (le == p) break;

    // case-insensitive compare "x-api-key:"
    const char* key = "x-api-key:";
    size_t klen = strlen(key);
    if ((size_t)(le - p) > klen) {
      int ok = 1;
      for (size_t i = 0; i < klen; i++) {
        char a = p[i], b = key[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) { ok = 0; break; }
      }
      if (ok) {
        v = p + klen;
        while (v < le && (*v == ' ' || *v == '\t')) v++;
        break;
      }
    }
    p = line_end + 1;
  }

  if (!v) return 0; // no header

  char provided[256];
  size_t n = 0;
  while (v[n] && v + n < end && v[n] != '\r' && n + 1 < sizeof(provided)) n++;
  memcpy(provided, v, n);
  provided[n] = '\0';

  // 2. Leer auth.json
  const char* cfgp = env_def("AUTH_CONFIG_PATH", "/etc/proxy/auth/auth.json");
  char* json = read_file(cfgp, NULL);
  if (!json) return 0;

  // 3. Host sin puerto
  const char* host = req->host[0] ? req->host : "";
  char h[256];
  size_t i = 0;
  while (host[i] && host[i] != ':' && i + 1 < sizeof(h)) {
    h[i] = host[i];
    i++;
  }
  h[i] = '\0';

  char needle_host[300];
  snprintf(needle_host, sizeof(needle_host), "\"%s\"", h);

  char* hp = strstr(json, needle_host);
  if (!hp) { free(json); return 0; }

  // 4. Buscar bloque "key"
  char* kp = strstr(hp, "\"key\"");
  if (!kp) { free(json); return 0; }

  char needle_key[300];
  snprintf(needle_key, sizeof(needle_key), "\"%s\"", provided);

  int ok = (strstr(kp, needle_key) != NULL);
  free(json);
  return ok;
}


static int connect_tcp(const char* host, int port) {
  char port_s[16];
  snprintf(port_s, sizeof(port_s), "%d", port);

  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;

  struct addrinfo* res = NULL;
  if (getaddrinfo(host, port_s, &hints, &res) != 0 || !res) return -1;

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

/* ---------------- Redis RESP mínimal ---------------- */

static int redis_send_bulk(int fd, const char* s, size_t n) {
  char hdr[64];
  int h = snprintf(hdr, sizeof(hdr), "$%zu\r\n", n);
  if (h <= 0) return -1;
  if (send_all(fd, hdr, (size_t)h) != 0) return -1;
  if (send_all(fd, s, n) != 0) return -1;
  return send_all(fd, "\r\n", 2);
}

static int redis_send_cmd(int fd, int argc, const char** argv) {
  char line[64];
  int n = snprintf(line, sizeof(line), "*%d\r\n", argc);
  if (n <= 0) return -1;
  if (send_all(fd, line, (size_t)n) != 0) return -1;
  for (int i = 0; i < argc; i++) {
    if (redis_send_bulk(fd, argv[i], strlen(argv[i])) != 0) return -1;
  }
  return 0;
}

static int recv_line(int fd, char* out, size_t cap) {
  size_t used = 0;
  while (used + 1 < cap) {
    char c;
    ssize_t n = recv(fd, &c, 1, 0);
    if (n <= 0) return -1;
    out[used++] = c;
    if (used >= 2 && out[used-2] == '\r' && out[used-1] == '\n') {
      out[used-2] = '\0';
      return 0;
    }
  }
  return -1;
}

static int recv_exact(int fd, char* out, size_t n) {
  size_t got = 0;
  while (got < n) {
    ssize_t r = recv(fd, out + got, n - got, 0);
    if (r <= 0) return -1;
    got += (size_t)r;
  }
  return 0;
}

static int redis_setex(const char* host, int port, const char* key, int ttl, const char* val) {
  int fd = connect_tcp(host, port);
  if (fd < 0) return -1;

  char ttl_s[32];
  snprintf(ttl_s, sizeof(ttl_s), "%d", ttl);

  const char* argv[] = {"SETEX", key, ttl_s, val};
  if (redis_send_cmd(fd, 4, argv) != 0) { close(fd); return -1; }

  char line[256];
  if (recv_line(fd, line, sizeof(line)) != 0) { close(fd); return -1; }
  close(fd);

  // +OK
  return (line[0] == '+' ) ? 0 : -1;
}

// devuelve 1 si existe, 0 si no existe, -1 error
static int redis_get(const char* host, int port, const char* key, char* out, size_t out_cap) {
  int fd = connect_tcp(host, port);
  if (fd < 0) return -1;

  const char* argv[] = {"GET", key};
  if (redis_send_cmd(fd, 2, argv) != 0) { close(fd); return -1; }

  char line[256];
  if (recv_line(fd, line, sizeof(line)) != 0) { close(fd); return -1; }

  if (line[0] != '$') { close(fd); return -1; }

  long n = strtol(line + 1, NULL, 10);
  if (n == -1) { close(fd); return 0; } // no existe

  if ((size_t)n + 2 > out_cap) { close(fd); return -1; }

  if (recv_exact(fd, out, (size_t)n) != 0) { close(fd); return -1; }
  out[n] = '\0';

  // consumir \r\n
  char crlf[2];
  if (recv_exact(fd, crlf, 2) != 0) { close(fd); return -1; }

  close(fd);
  return 1;
}

/* ---------------- HTTP helpers ---------------- */

static int send_redirect(int fd, const char* location, const char* set_cookie_opt) {
  char buf[1024];
  int n;
  if (set_cookie_opt && *set_cookie_opt) {
    n = snprintf(buf, sizeof(buf),
      "HTTP/1.1 302 Found\r\n"
      "Location: %s\r\n"
      "Set-Cookie: %s\r\n"
      "Content-Length: 0\r\n"
      "Connection: close\r\n"
      "\r\n", location, set_cookie_opt);
  } else {
    n = snprintf(buf, sizeof(buf),
      "HTTP/1.1 302 Found\r\n"
      "Location: %s\r\n"
      "Content-Length: 0\r\n"
      "Connection: close\r\n"
      "\r\n", location);
  }
  if (n <= 0 || (size_t)n >= sizeof(buf)) return -1;
  return send_all(fd, buf, (size_t)n);
}

static int send_html(int fd, int status, const char* reason, const char* html) {
  size_t blen = html ? strlen(html) : 0;
  char hdr[512];
  int n = snprintf(hdr, sizeof(hdr),
    "HTTP/1.1 %d %s\r\n"
    "Content-Type: text/html\r\n"
    "Content-Length: %zu\r\n"
    "Connection: close\r\n"
    "\r\n", status, reason, blen);
  if (n <= 0 || (size_t)n >= sizeof(hdr)) return -1;
  if (send_all(fd, hdr, (size_t)n) != 0) return -1;
  if (blen) return send_all(fd, html, blen);
  return 0;
}

/* ---------------- parsing cookie + form ---------------- */

static const char* find_header(const HttpRequest* req, const char* name) {
  // buscar en headers (raw hasta header_len)
  if (!req->raw || req->header_len == 0) return NULL;

  size_t nlen = strlen(name);
  const char* p = req->raw;
  const char* end = req->raw + req->header_len;

  // saltar primera línea
  const char* nl = memchr(p, '\n', (size_t)(end - p));
  if (!nl) return NULL;
  p = nl + 1;

  while (p < end) {
    const char* line_end = memchr(p, '\n', (size_t)(end - p));
    if (!line_end) break;
    const char* le = line_end;
    // \r\n
    if (le > p && le[-1] == '\r') le--;

    if (le == p) break; // línea vacía fin headers

    // comparar "Name:"
    const char* colon = memchr(p, ':', (size_t)(le - p));
    if (colon) {
      size_t klen = (size_t)(colon - p);
      if (klen == nlen) {
        int ok = 1;
        for (size_t i = 0; i < nlen; i++) {
          char a = p[i], b = name[i];
          if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
          if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
          if (a != b) { ok = 0; break; }
        }
        if (ok) {
          const char* v = colon + 1;
          while (v < le && (*v == ' ' || *v == '\t')) v++;
          return v; // hasta le
        }
      }
    }

    p = line_end + 1;
  }
  return NULL;
}

static int get_cookie_session_id(const HttpRequest* req, char* out, size_t out_cap) {
  const char* v = find_header(req, "Cookie");
  if (!v) return 0;

  // Cookie: a=b; session_id=XYZ; c=d
  const char* end = req->raw + req->header_len;
  const char* line_end = memchr(v, '\n', (size_t)(end - v));
  if (!line_end) return 0;
  const char* le = line_end;
  if (le > v && le[-1] == '\r') le--;

  const char* p = v;
  while (p < le) {
    while (p < le && (*p == ' ' || *p == '\t' || *p == ';')) p++;
    const char* k = p;
    while (p < le && *p != '=' && *p != ';') p++;
    const char* k_end = p;
    if (p < le && *p == '=') p++;

    const char* val = p;
    while (p < le && *p != ';') p++;
    const char* val_end = p;

    // trim key
    while (k_end > k && (k_end[-1] == ' ' || k_end[-1] == '\t')) k_end--;

    const char* target = "session_id";
    size_t tlen = strlen(target);
    if ((size_t)(k_end - k) == tlen && memcmp(k, target, tlen) == 0) {
      size_t n = (size_t)(val_end - val);
      if (n + 1 > out_cap) n = out_cap - 1;
      memcpy(out, val, n);
      out[n] = '\0';
      return 1;
    }
  }
  return 0;
}

static int form_get_value(const char* body, size_t blen, const char* key, char* out, size_t out_cap) {
  // body: k=v&x=y
  size_t klen = strlen(key);
  for (size_t i = 0; i + klen + 1 < blen; i++) {
    if (memcmp(body + i, key, klen) == 0 && body[i + klen] == '=') {
      size_t j = i + klen + 1;
      size_t w = 0;
      while (j < blen && body[j] != '&') {
        if (w + 1 < out_cap) out[w++] = body[j];
        j++;
      }
      out[w] = '\0';
      return 1;
    }
  }
  return 0;
}

static void gen_session_id(char* out, size_t out_cap) {
  // 16 bytes -> 32 hex
  unsigned char bytes[16];
  int fd = open("/dev/urandom", O_RDONLY);
  if (fd >= 0) {
    (void)read(fd, bytes, sizeof(bytes));
    close(fd);
  } else {
    for (int i = 0; i < 16; i++) bytes[i] = (unsigned char)(rand() & 0xFF);
  }

  static const char* hex = "0123456789abcdef";
  if (out_cap < 33) { if (out_cap) out[0] = '\0'; return; }
  for (int i = 0; i < 16; i++) {
    out[i*2]     = hex[(bytes[i] >> 4) & 0xF];
    out[i*2 + 1] = hex[bytes[i] & 0xF];
  }
  out[32] = '\0';
}

/* ---------------- API principal ---------------- */

int session_handle_logout(int client_fd,
                          const HttpRequest* req,
                          int* out_status)
{
  if (strcmp(req->path, "/logout") != 0)
    return 0;

  char sid[128] = {0};

  if (get_cookie_session_id(req, sid, sizeof(sid))) {
    char key[256];
    snprintf(key, sizeof(key), "sess:%s", sid);

    const char* rh = env_def("REDIS_HOST", "redis");
    int rp = env_int_def("REDIS_PORT", 6379);

    // Redis DEL sess:<id>
    int fd = connect_tcp(rh, rp);
    if (fd >= 0) {
      const char* argv[] = {"DEL", key};
      redis_send_cmd(fd, 2, argv);
      close(fd);
    }
  }

  // Expirar cookie
  const char* clear_cookie =
    "session_id=deleted; Path=/; Max-Age=0; HttpOnly; SameSite=Lax";

  send_redirect(client_fd, "/login", clear_cookie);

  if (out_status)
    *out_status = 302;

  return 1;
}


int session_handle_login(int client_fd, const HttpRequest* req, int* out_status) {
  if (strcmp(req->path, "/login") != 0) return 0;

  const char* html_form =
    "<!doctype html><html><head><meta charset='utf-8'><title>Login</title></head>"
    "<body><h2>Login prueba</h2>"
    "<form method='POST' action='/login'>"
    "<label>User:</label><input name='username'/><br/>"
    "<label>Pass:</label><input type='password' name='password'/><br/>"
    "<button type='submit'>Login</button>"
    "</form></body></html>";

  if (strcmp(req->method, "GET") == 0) {
  const char* tdir = env_def("TEMPLATE_DIR", "/etc/proxy/templates");
  char path[512];
  snprintf(path, sizeof(path), "%s/login.html", tdir);

  char* tpl = read_file(path, NULL);   // <-- AQUÍ
  if (!tpl) {
    perror("login template fopen failed");
  }
  if (tpl) {
    send_html(client_fd, 200, "OK", tpl);
    free(tpl);
  } else {
    send_html(client_fd, 200, "OK", html_form);
  }

  if (out_status) *out_status = 200;
  return 1;
}

  if (strcmp(req->method, "POST") == 0) {
    const char* body = (req->raw && req->raw_len > req->header_len) ? (req->raw + req->header_len) : "";
    size_t blen = (req->raw && req->raw_len > req->header_len) ? (req->raw_len - req->header_len) : 0;

    char user[128] = {0}, pass[128] = {0};
    (void)form_get_value(body, blen, "username", user, sizeof(user));
    (void)form_get_value(body, blen, "password", pass, sizeof(pass));

    if (!auth_pass_allows_user(req, user, pass)) {
      const char* tdir = env_def("TEMPLATE_DIR", "/etc/proxy/templates");
      char path[512];
      snprintf(path, sizeof(path), "%s/login.html", tdir);

      char* tpl = read_file(path, NULL);
      if (!tpl) {
        send_html(client_fd, 403, "Forbidden", "Invalid credentials");
      } else {
        char* t1 = replace_once(tpl, "{{ERROR_CLASS}}", "show");
        char* t2 = replace_once(t1, "{{ERROR_MSG}}", "Usuario o contraseña incorrectos");

        send_html(client_fd, 403, "Forbidden", t2);

        free(tpl);
        free(t1);
        free(t2);
      }

      if (out_status) *out_status = 403;
      return 1;
    }


    char sid[64];
    gen_session_id(sid, sizeof(sid));

    char key[128];
    snprintf(key, sizeof(key), "sess:%s", sid);

    const char* rh = env_def("REDIS_HOST", "redis");
    int rp = env_int_def("REDIS_PORT", 6379);
    int ttl = env_int_def("SESSION_TTL_SECONDS", 3600);

    if (redis_setex(rh, rp, key, ttl, user) != 0) {
      const char* e = "<!doctype html><html><body><h3>Redis error</h3></body></html>";
      send_html(client_fd, 500, "Internal Server Error", e);
      if (out_status) *out_status = 500;
      return 1;
    }

    char cookie[256];
    snprintf(cookie, sizeof(cookie), "session_id=%s; HttpOnly; Path=/; SameSite=Lax", sid);

    send_redirect(client_fd, "/", cookie);
    if (out_status) *out_status = 302;
    return 1;
  }

  // otros métodos
  send_html(client_fd, 405, "Method Not Allowed", "<html><body>Use GET/POST</body></html>");
  if (out_status) *out_status = 405;
  return 1;
}

int session_check_or_redirect(int client_fd, const HttpRequest* req, int* out_status) {
  char sid[128] = {0};
  if (!get_cookie_session_id(req, sid, sizeof(sid))) {
    send_redirect(client_fd, "/login", NULL);
    if (out_status) *out_status = 302;
    return 0;
  }

  char key[256];
  snprintf(key, sizeof(key), "sess:%s", sid);

  const char* rh = env_def("REDIS_HOST", "redis");
  int rp = env_int_def("REDIS_PORT", 6379);

  char val[256];
  int ok = redis_get(rh, rp, key, val, sizeof(val));
  if (ok == 1) {
    if (out_status) *out_status = 200;
    return 1; // sesión válida
  }

  send_redirect(client_fd, "/login", NULL);
  if (out_status) *out_status = 302;
  return 0;
}
