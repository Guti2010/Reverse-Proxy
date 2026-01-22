#ifndef HTTP_H
#define HTTP_H

#include <stddef.h>

#define MAX_METHOD 8
#define MAX_PATH   2048
#define MAX_VERSION 16

typedef struct {
  char method[MAX_METHOD];
  char path[MAX_PATH];
  char version[MAX_VERSION];

  // Host header (sin espacios). Puede venir como "example.com" o "example.com:8080"
  char host[256];

  long content_length;   // -1 si no existe
  int  has_chunked;      // 1 si Transfer-Encoding: chunked (no soportado por ahora)

  // Buffers crudos para forwarding
  char* raw;             // request completo (headers + body)
  size_t raw_len;

  // Punteros internos
  size_t header_len;     // longitud hasta \r\n\r\n inclusive
} HttpRequest;

typedef struct {
  int status_code;
  const char* reason;
} HttpError;

int http_read_request(int client_fd, size_t max_header, size_t max_body, HttpRequest* out_req, HttpError* out_err);
void http_free_request(HttpRequest* req);

int http_send_simple(int client_fd, int status, const char* reason, const char* content_type, const char* body);
int http_send_error(int client_fd, int status, const char* reason, const char* message);

#endif
