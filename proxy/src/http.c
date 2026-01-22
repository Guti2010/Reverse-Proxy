#include "http.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdio.h>
#include <ctype.h>
#include <sys/socket.h>

static int send_all(int fd, const char* buf, size_t len) {
  size_t off = 0;
  while (off < len) {
    ssize_t n = send(fd, buf + off, len - off, 0);
    if (n <= 0) return -1;
    off += (size_t)n;
  }
  return 0;
}

int http_send_simple(int client_fd, int status, const char* reason, const char* content_type, const char* body) {
  if (!content_type) content_type = "text/plain";
  if (!body) body = "";

  char header[512];
  int body_len = (int)strlen(body);

  int n = snprintf(header, sizeof(header),
    "HTTP/1.1 %d %s\r\n"
    "Content-Type: %s\r\n"
    "Content-Length: %d\r\n"
    "Connection: close\r\n"
    "\r\n",
    status, reason, content_type, body_len);

  if (n <= 0 || (size_t)n >= sizeof(header)) return -1;

  if (send_all(client_fd, header, (size_t)n) != 0) return -1;
  if (body_len > 0 && send_all(client_fd, body, (size_t)body_len) != 0) return -1;
  return 0;
}

int http_send_error(int client_fd, int status, const char* reason, const char* message) {
  return http_send_simple(client_fd, status, reason, "text/plain", message ? message : "");
}

static int find_crlfcrlf(const char* buf, size_t len, size_t* out_pos) {
  for (size_t i = 3; i < len; i++) {
    if (buf[i-3] == '\r' && buf[i-2] == '\n' && buf[i-1] == '\r' && buf[i] == '\n') {
      *out_pos = i + 1;
      return 0;
    }
  }
  return -1;
}

static void lower_inplace(char* s) {
  for (; *s; s++) *s = (char)tolower((unsigned char)*s);
}

static int parse_request_line(const char* line, HttpRequest* r) {
  // "METHOD SP TARGET SP HTTP/1.1"
  char m[MAX_METHOD] = {0}, p[MAX_PATH] = {0}, v[MAX_VERSION] = {0};
  if (sscanf(line, "%7s %2047s %15s", m, p, v) != 3) return -1;
  strncpy(r->method, m, sizeof(r->method)-1);
  strncpy(r->path, p, sizeof(r->path)-1);
  strncpy(r->version, v, sizeof(r->version)-1);
  return 0;
}

static void parse_headers(const char* headers, size_t headers_len, HttpRequest* r) {
  r->content_length = -1;
  r->has_chunked = 0;
  r->host[0] = '\0';

  // copiamos a buffer temporal para tokenizar por líneas
  char* tmp = (char*)malloc(headers_len + 1);
  if (!tmp) return;
  memcpy(tmp, headers, headers_len);
  tmp[headers_len] = '\0';

  char* save = NULL;
  char* line = strtok_r(tmp, "\r\n", &save);
  // primera línea ya fue parseada fuera
  int first = 1;
  while (line) {
    if (first) { first = 0; line = strtok_r(NULL, "\r\n", &save); continue; }
    if (!*line) { line = strtok_r(NULL, "\r\n", &save); continue; }

    char* colon = strchr(line, ':');
    if (!colon) { line = strtok_r(NULL, "\r\n", &save); continue; }
    *colon = '\0';
    char* key = line;
    char* val = colon + 1;
    while (*val == ' ' || *val == '\t') val++;

    char key_l[128];
    strncpy(key_l, key, sizeof(key_l)-1);
    key_l[sizeof(key_l)-1] = '\0';
    lower_inplace(key_l);

    if (strcmp(key_l, "host") == 0) {
      strncpy(r->host, val, sizeof(r->host)-1);
      r->host[sizeof(r->host)-1] = '\0';
    } else if (strcmp(key_l, "content-length") == 0) {
      r->content_length = strtol(val, NULL, 10);
    } else if (strcmp(key_l, "transfer-encoding") == 0) {
      char v2[128];
      strncpy(v2, val, sizeof(v2)-1);
      v2[sizeof(v2)-1] = '\0';
      lower_inplace(v2);
      if (strstr(v2, "chunked")) r->has_chunked = 1;
    }

    line = strtok_r(NULL, "\r\n", &save);
  }

  free(tmp);
}

int http_read_request(int client_fd, size_t max_header, size_t max_body, HttpRequest* out_req, HttpError* out_err) {
  memset(out_req, 0, sizeof(*out_req));
  out_req->content_length = -1;

  char* buf = (char*)malloc(max_header + 1);
  if (!buf) {
    if (out_err) { out_err->status_code = 500; out_err->reason = "Internal Server Error"; }
    return -1;
  }

  size_t used = 0;
  size_t header_end = 0;
  int found = 0;

  while (used < max_header) {
    ssize_t n = recv(client_fd, buf + used, max_header - used, 0);
    if (n <= 0) {
      free(buf);
      if (out_err) { out_err->status_code = 400; out_err->reason = "Bad Request"; }
      return -1;
    }
    used += (size_t)n;

    // buscar \r\n\r\n
    if (find_crlfcrlf(buf, used, &header_end) == 0) {
      found = 1;
      break;
    }
  }

  if (!found) {
    free(buf);
    if (out_err) { out_err->status_code = 413; out_err->reason = "Payload Too Large"; }
    return -1;
  }

  out_req->header_len = header_end;

  // Parse request line: first line ends at \r\n
  // Nota: usamos memmem (GNU). En Docker Debian es OK.
  char* line_end = (char*)memmem(buf, header_end, "\r\n", 2);
  if (!line_end) {
    free(buf);
    if (out_err) { out_err->status_code = 400; out_err->reason = "Bad Request"; }
    return -1;
  }

  size_t line_len = (size_t)(line_end - buf);
  char line[4096];
  if (line_len >= sizeof(line)) line_len = sizeof(line)-1;
  memcpy(line, buf, line_len);
  line[line_len] = '\0';

  if (parse_request_line(line, out_req) != 0) {
    free(buf);
    if (out_err) { out_err->status_code = 400; out_err->reason = "Bad Request"; }
    return -1;
  }

  parse_headers(buf, header_end, out_req);

  if (out_req->has_chunked) {
    free(buf);
    if (out_err) { out_err->status_code = 400; out_err->reason = "Bad Request"; }
    return -1;
  }

  long cl = out_req->content_length;
  if (cl < 0) cl = 0;

  if ((size_t)cl > max_body) {
    free(buf);
    if (out_err) { out_err->status_code = 413; out_err->reason = "Payload Too Large"; }
    return -1;
  }

  size_t total_needed = header_end + (size_t)cl;

  char* full = (char*)malloc(total_needed + 1);
  if (!full) {
    free(buf);
    if (out_err) { out_err->status_code = 500; out_err->reason = "Internal Server Error"; }
    return -1;
  }

  // Copiamos lo que ya leímos
  size_t copy = used;
  if (copy > total_needed) copy = total_needed;
  memcpy(full, buf, copy);

  // Leemos el resto del body si hace falta
  while (copy < total_needed) {
    ssize_t n = recv(client_fd, full + copy, total_needed - copy, 0);
    if (n <= 0) {
      free(buf);
      free(full);
      if (out_err) { out_err->status_code = 400; out_err->reason = "Bad Request"; }
      return -1;
    }
    copy += (size_t)n;
  }

  full[total_needed] = '\0';

  out_req->raw = full;
  out_req->raw_len = total_needed;

  free(buf);

  return 0;
}

void http_free_request(HttpRequest* req) {
  if (!req) return;
  free(req->raw);
  memset(req, 0, sizeof(*req));
}
