#include "upstream.h"
#include "log.h"
#include <stdio.h>
#include <ctype.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <netdb.h>
#include <arpa/inet.h>

/* -------------------------------------------------
 * Helpers
 * ------------------------------------------------- */

static long find_crlfcrlf(const char* buf, size_t len) {
  for (size_t i = 3; i < len; i++) {
    if (buf[i-3] == '\r' && buf[i-2] == '\n' && buf[i-1] == '\r' && buf[i] == '\n') {
      return (long)(i - 3); // posición donde empieza "\r\n\r\n"
    }
  }
  return -1;
}

static int starts_with_ci(const char* s, const char* pref) {
  while (*pref && *s) {
    if (tolower((unsigned char)*s) != tolower((unsigned char)*pref)) return 0;
    s++; pref++;
  }
  return *pref == '\0';
}

static int build_upstream_request(const HttpRequest* req,
                                  const RouteDecision* rd,
                                  char** out_buf,
                                  size_t* out_len)
{
  const char* raw = req->raw;
  size_t header_len = req->header_len;
  size_t body_len = (req->raw_len > header_len) ? (req->raw_len - header_len) : 0;

  // Copia temporal de headers para tokenizar por líneas
  char* hdr = (char*)malloc(header_len + 1);
  if (!hdr) return -1;
  memcpy(hdr, raw, header_len);
  hdr[header_len] = '\0';

  // Buffer de salida (sobra un poco)
  size_t cap = header_len + body_len + 256;
  char* out = (char*)malloc(cap);
  if (!out) { free(hdr); return -1; }

  size_t w = 0;

  // 1) Request line (primera línea)
  char* save = NULL;
  char* line = strtok_r(hdr, "\r\n", &save);
  if (!line) { free(hdr); free(out); return -1; }

  size_t l = strlen(line);
  memcpy(out + w, line, l); w += l;
  memcpy(out + w, "\r\n", 2); w += 2;

  // 2) Headers: copiar casi todos, pero filtrando y reescribiendo Host/Connection
  while ((line = strtok_r(NULL, "\r\n", &save)) != NULL) {
    if (*line == '\0') continue;

    // Skip headers que NO queremos reenviar tal cual
    if (starts_with_ci(line, "Host:")) continue;
    if (starts_with_ci(line, "Connection:")) continue;
    if (starts_with_ci(line, "Proxy-Connection:")) continue;
    if (starts_with_ci(line, "Keep-Alive:")) continue;

    // Para no filtrar secretos a upstream:
    if (starts_with_ci(line, "x-api-key:")) continue;

    // Copiar header
    l = strlen(line);
    memcpy(out + w, line, l); w += l;
    memcpy(out + w, "\r\n", 2); w += 2;
  }

  // 3) Host reescrito al upstream real (incluye puerto si no es 80)
  if (rd->upstream_port != 80) {
    int n = snprintf(out + w, cap - w, "Host: %s:%d\r\n", rd->upstream_host, rd->upstream_port);
    if (n < 0) { free(hdr); free(out); return -1; }
    w += (size_t)n;
  } else {
    int n = snprintf(out + w, cap - w, "Host: %s\r\n", rd->upstream_host);
    if (n < 0) { free(hdr); free(out); return -1; }
    w += (size_t)n;
  }

  // 4) Forzar cierre
  memcpy(out + w, "Connection: close\r\n", 19); w += 19;

  // Fin de headers
  memcpy(out + w, "\r\n", 2); w += 2;

  // 5) Body (POST)
  if (body_len > 0) {
    memcpy(out + w, raw + header_len, body_len);
    w += body_len;
  }

  free(hdr);

  *out_buf = out;
  *out_len = w;
  return 0;
}


static int connect_tcp(const char *host, int port)
{
  char port_s[16];
  snprintf(port_s, sizeof(port_s), "%d", port);

  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;

  struct addrinfo *res = NULL;
  if (getaddrinfo(host, port_s, &hints, &res) != 0 || !res)
    return -1;

  int fd = -1;
  for (struct addrinfo *p = res; p; p = p->ai_next)
  {
    fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
    if (fd < 0)
      continue;
    if (connect(fd, p->ai_addr, p->ai_addrlen) == 0)
      break;
    close(fd);
    fd = -1;
  }

  freeaddrinfo(res);
  return fd;
}


static int send_all(int fd, const char *buf, size_t len)
{
  size_t off = 0;
  while (off < len)
  {
    ssize_t n = send(fd, buf + off, len - off, 0);
    if (n <= 0)
      return -1;
    off += (size_t)n;
  }
  return 0;
}

static int host_eq_noport_ci(const char* host, const char* want) {
  size_t i = 0;
  while (host[i] && host[i] != ':' && i < 255) i++;
  size_t wn = strlen(want);
  if (i != wn) return 0;
  for (size_t k = 0; k < i; k++) {
    if (tolower((unsigned char)host[k]) != tolower((unsigned char)want[k])) return 0;
  }
  return 1;
}

static char* read_file_local(const char* path, size_t* out_len) {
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

static void send_404_template(int client_fd) {
  const char* tdir = getenv("TEMPLATE_DIR");
  if (!tdir) tdir = "/etc/proxy/templates";

  char path[512];
  snprintf(path, sizeof(path), "%s/404.html", tdir);

  size_t len = 0;
  char* tpl = read_file_local(path, &len);
  if (!tpl) {
    const char* fallback = "<html><body><h2>404 Not Found</h2></body></html>";
    tpl = strdup(fallback);
    len = strlen(tpl);
  }

  dprintf(client_fd,
    "HTTP/1.1 404 Not Found\r\n"
    "Content-Type: text/html\r\n"
    "Content-Length: %zu\r\n"
    "Connection: close\r\n\r\n", len);

  send_all(client_fd, tpl, len);
  free(tpl);
}

/* -------------------------------------------------
 * Forward + relay + capture
 * ------------------------------------------------- */

int upstream_forward_relay_and_capture(int client_fd,
                                       const ProxyConfig *cfg,
                                       const HttpRequest *req,
                                       const RouteDecision *rd,
                                       char **out_capture,
                                       size_t *out_capture_len)
{
  *out_capture = NULL;
  *out_capture_len = 0;

  int up_fd = connect_tcp(rd->upstream_host, rd->upstream_port);
  if (up_fd < 0)
  {
    log_error("Upstream connect failed: %s:%d",
              rd->upstream_host, rd->upstream_port);
    return 0;
  }

  /* -------------------------------------------------
   * Enviar request al upstream
   * ------------------------------------------------- */
  char* up_req = NULL;
  size_t up_req_len = 0;

  if (build_upstream_request(req, rd, &up_req, &up_req_len) != 0) {
    close(up_fd);
    return 0;
  }

  if (send_all(up_fd, up_req, up_req_len) != 0) {
    free(up_req);
    close(up_fd);
    return 0;
  }

  free(up_req);

  if (strcmp(req->method, "HEAD") == 0)
  {
    // Leer y reenviar solo headers (hasta \r\n\r\n), sin body.
    size_t cap = cfg->max_header_bytes;
    if (cap < 4096) cap = 4096;

    char *hdrbuf = (char*)malloc(cap);
    if (!hdrbuf)
    {
      close(up_fd);
      return 0;
    }

    size_t used = 0;
    int status_code2 = 0;

    while (used < cap)
    {
      ssize_t rn = recv(up_fd, hdrbuf + used, cap - used, 0);
      if (rn <= 0) break;
      used += (size_t)rn;

      long pos = find_crlfcrlf(hdrbuf, used);
      if (pos >= 0)
      {
        size_t header_bytes = (size_t)pos + 4;

        // parse status line (best effort)
        int code = 0;
        if (sscanf(hdrbuf, "HTTP/%*s %d", &code) == 1)
          status_code2 = code;
        else
          status_code2 = 200;

        // enviar solo headers al cliente
        (void)send_all(client_fd, hdrbuf, header_bytes);
        break;
      }
    }

    free(hdrbuf);
    close(up_fd);

    if (status_code2 == 0) status_code2 = 200;
    return status_code2;
  }


    /* -------------------------------------------------
   * Leer headers primero para poder interceptar 404
   * ------------------------------------------------- */
  size_t hcap = cfg->max_header_bytes;
  if (hcap < 4096) hcap = 4096;

  char* first = (char*)malloc(hcap);
  if (!first) { close(up_fd); return 0; }

  size_t used = 0;
  long pos = -1;

  while (used < hcap) {
    ssize_t rn = recv(up_fd, first + used, hcap - used, 0);
    if (rn <= 0) break;
    used += (size_t)rn;
    pos = find_crlfcrlf(first, used);
    if (pos >= 0) break;
  }

  int status_code = 200;
  if (used > 0) {
    int code = 0;
    if (sscanf(first, "HTTP/%*s %d", &code) == 1) status_code = code;
  }

  // Si es 404 y Host=web.local => devolvemos template y NO reenviamos nginx
  if (status_code == 404 && host_eq_noport_ci(req->host, "web.local")) {
    send_404_template(client_fd);

    // drenar upstream (opcional)
    char drain[4096];
    while (recv(up_fd, drain, sizeof(drain), 0) > 0) {}

    free(first);
    close(up_fd);

    *out_capture = NULL;
    *out_capture_len = 0;
    return 404;
  }

  // Si no interceptamos: reenviar lo ya leído
  if (used > 0) {
    (void)send_all(client_fd, first, used);
  }

  // Captura para cache (best-effort)
  char *cap_buf = NULL;
  size_t cap_used = 0;
  size_t cap_limit = cfg->cache_max_object_bytes;
  int cap_enabled = cfg->cache_enabled ? 1 : 0;

  if (cap_enabled && used > 0 && cap_used < cap_limit) {
    size_t take = used;
    if (cap_used + take > cap_limit) take = cap_limit - cap_used;
    cap_buf = (char*)malloc(take);
    if (cap_buf) {
      memcpy(cap_buf, first, take);
      cap_used = take;
    } else {
      cap_enabled = 0;
    }
  }

  free(first);

  // seguir relay normal
  char buf[8192];
  ssize_t n;
  while ((n = recv(up_fd, buf, sizeof(buf), 0)) > 0) {
    if (send_all(client_fd, buf, (size_t)n) != 0) break;

    if (cap_enabled && cap_used < cap_limit) {
      size_t take = (size_t)n;
      if (cap_used + take > cap_limit) take = cap_limit - cap_used;

      char* nb = (char*)realloc(cap_buf, cap_used + take);
      if (!nb) {
        cap_enabled = 0;
      } else {
        cap_buf = nb;
        memcpy(cap_buf + cap_used, buf, take);
        cap_used += take;
      }
    }
  }

  close(up_fd);

  if (cap_buf && cap_used > 0) {
    *out_capture = cap_buf;
    *out_capture_len = cap_used;
  } else {
    free(cap_buf);
    *out_capture = NULL;
    *out_capture_len = 0;
  }

  return status_code;


  close(up_fd);

}
