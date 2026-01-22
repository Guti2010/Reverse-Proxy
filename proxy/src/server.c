#include "server.h"
#include "http.h"
#include "routing.h"
#include "upstream.h"
#include "policy_auth.h"
#include "policy_cache.h"
#include "log.h"
#include "session.h"

#include <pthread.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/in.h>

static volatile sig_atomic_t g_stop = 0;
static int g_listen_fd = -1;

static void on_signal(int sig)
{
  (void)sig;
  g_stop = 1;
  if (g_listen_fd >= 0)
    close(g_listen_fd);
}

typedef struct
{
  int client_fd;
  struct sockaddr_in client_addr;
  ProxyConfig cfg;
} ConnCtx;

static int host_is(const char* host, const char* expected) {
  if (!host || !*host) return 0;
  size_t n = 0;
  while (host[n] && host[n] != ':') n++;
  size_t m = 0;
  while (expected[m]) m++;
  if (n != m) return 0;
  for (size_t i = 0; i < n; i++) {
    char a = host[i], b = expected[i];
    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
    if (a != b) return 0;
  }
  return 1;
}

static void *handle_conn(void *arg)
{
  ConnCtx *ctx = (ConnCtx *)arg;
  int fd = ctx->client_fd;

  long long t0 = now_millis();

  char ip[64];
  inet_ntop(AF_INET, &ctx->client_addr.sin_addr, ip, sizeof(ip));

  HttpRequest req;
  HttpError err;

  if (http_read_request(fd, ctx->cfg.max_header_bytes, ctx->cfg.max_body_bytes, &req, &err) != 0)
  {
    http_send_error(fd, err.status_code, err.reason, "Request parse failed");
    log_info("client=%s decision=DENY status=%d method=? host=? path=? upstream=- latency_ms=%lld",
             ip, err.status_code, now_millis() - t0);
    close(fd);
    free(ctx);
    return NULL;
  }

  /* Endpoint local */
  if (strcmp(req.method, "GET") == 0 && strcmp(req.path, "/_health") == 0)
  {
    http_send_simple(fd, 200, "OK", "text/plain", "ok\n");
    log_info("client=%s decision=LOCAL status=200 method=%s host=%s path=%s upstream=- latency_ms=%lld",
             ip, req.method, req.host[0] ? req.host : "-", req.path, now_millis() - t0);
    http_free_request(&req);
    close(fd);
    free(ctx);
    return NULL;
  }

  /* Métodos mínimos */
  if (strcmp(req.method, "GET") != 0 && strcmp(req.method, "HEAD") != 0 && strcmp(req.method, "POST") != 0)
  {
    http_send_error(fd, 405, "Method Not Allowed", "Only GET, HEAD, POST are supported");
    log_info("client=%s decision=DENY status=405 method=%s host=%s path=%s upstream=- latency_ms=%lld",
             ip, req.method, req.host[0] ? req.host : "-", req.path, now_millis() - t0);
    http_free_request(&req);
    close(fd);
    free(ctx);
    return NULL;
  }

  /* No soportamos chunked en este MVP */
  if (req.has_chunked)
  {
    http_send_error(fd, 400, "Bad Request", "Transfer-Encoding: chunked not supported in this MVP");
    log_info("client=%s decision=DENY status=400 method=%s host=%s path=%s upstream=- latency_ms=%lld",
             ip, req.method, req.host[0] ? req.host : "-", req.path, now_millis() - t0);
    http_free_request(&req);
    close(fd);
    free(ctx);
    return NULL;
  }

  // ---------------------------------------------------
  // AUTH por host según auth.json: none | key | pass
  // ---------------------------------------------------

  // Canonicalizar host para browser
  // - si no viene Host => web.local
  // - si viene localhost / 127.0.0.1 / ::1 => web.local
  if (req.host[0] == '\0' ||
      host_is(req.host, "localhost") ||
      host_is(req.host, "127.0.0.1") ||
      host_is(req.host, "::1"))
  {
    strncpy(req.host, "web.local", sizeof(req.host) - 1);
    req.host[sizeof(req.host) - 1] = '\0';
  }


  int st = 0;

  // Importante:
  // /login y /logout deben ser "locales" SIEMPRE para que NUNCA los agarre el upstream (nginx),
  // pero el handler (session.c) decide si existen o no según el mode (none => 404).
  if (session_handle_login(fd, &req, &st))
  {
    log_info("client=%s decision=LOCAL status=%d method=%s host=%s path=%s upstream=- latency_ms=%lld",
             ip, st, req.method, req.host[0] ? req.host : "-", req.path, now_millis() - t0);
    http_free_request(&req);
    close(fd);
    free(ctx);
    return NULL;
  }

  if (session_handle_logout(fd, &req, &st))
  {
    log_info("client=%s decision=LOCAL status=%d method=%s host=%s path=%s upstream=- latency_ms=%lld",
             ip, st, req.method, req.host[0] ? req.host : "-", req.path, now_millis() - t0);
    http_free_request(&req);
    close(fd);
    free(ctx);
    return NULL;
  }

  AuthMode mode = auth_mode_for_host(&req);
  log_info("AUTH host=%s mode=%d path=%s", req.host, (int)mode, req.path);

  if (mode == AUTH_MODE_PASS)
  {
    // cualquier otra ruta requiere sesión válida
    if (!session_check_or_redirect(fd, &req, &st))
    {
      log_info("client=%s decision=DENY status=%d method=%s host=%s path=%s upstream=- latency_ms=%lld",
               ip, st, req.method, req.host[0] ? req.host : "-", req.path, now_millis() - t0);
      http_free_request(&req);
      close(fd);
      free(ctx);
      return NULL;
    }
    // sesión válida => sigue a routing/forward
  }
  else if (mode == AUTH_MODE_KEY)
  {
    if (!auth_key_allows(&req))
    {
      http_send_error(fd, 401, "Unauthorized", "Missing or invalid x-api-key");
      log_info("client=%s decision=DENY status=401 method=%s host=%s path=%s upstream=- latency_ms=%lld",
               ip, req.method, req.host[0] ? req.host : "-", req.path, now_millis() - t0);
      http_free_request(&req);
      close(fd);
      free(ctx);
      return NULL;
    }
    // key ok => sigue a routing/forward
  }
  else
  {
    // AUTH_MODE_NONE => no auth, sigue a routing/forward
  }

  /* Cache lookup (solo GET) */
  if (strcmp(req.method, "GET") == 0)
  {
    if (policy_cache_lookup(&ctx->cfg, &req, fd) == CACHE_HIT)
    {
      log_info("client=%s decision=HIT status=200 method=%s host=%s path=%s upstream=- latency_ms=%lld",
               ip, req.method, req.host[0] ? req.host : "-", req.path, now_millis() - t0);
      http_free_request(&req);
      close(fd);
      free(ctx);
      return NULL;
    }
  }

  /* Routing */
  RouteDecision rd;
  if (routing_select(&ctx->cfg, &req, &rd) != 0)
  {
    http_send_error(fd, 502, "Bad Gateway", "No route available");
    log_info("client=%s decision=DENY status=502 method=%s host=%s path=%s upstream=- latency_ms=%lld",
             ip, req.method, req.host[0] ? req.host : "-", req.path, now_millis() - t0);
    http_free_request(&req);
    close(fd);
    free(ctx);
    return NULL;
  }

  /* Forward + relay + capture (para cache store) */
  char *captured = NULL;
  size_t captured_len = 0;

  int status = upstream_forward_relay_and_capture(fd, &ctx->cfg, &req, &rd, &captured, &captured_len);
  if (status == 0)
  {
    http_send_error(fd, 502, "Bad Gateway", "Upstream connection failed");
    status = 502;
  }
  else
  {
    (void)policy_cache_store(&ctx->cfg, &req, captured, captured_len);
  }

  log_info("client=%s decision=FORWARD status=%d method=%s host=%s path=%s upstream=%s:%d latency_ms=%lld",
           ip, status, req.method, req.host[0] ? req.host : "-", req.path, rd.upstream_host, rd.upstream_port,
           now_millis() - t0);

  free(captured);
  http_free_request(&req);
  close(fd);
  free(ctx);
  return NULL;
}



int server_run(const ProxyConfig *cfg)
{
  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);

  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0)
    return -1;
  g_listen_fd = fd;

  int opt = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons((uint16_t)cfg->listen_port);

  if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0)
  {
    close(fd);
    return -1;
  }

  if (listen(fd, 128) != 0)
  {
    close(fd);
    return -1;
  }

  log_info("Reverse proxy listening on 0.0.0.0:%d", cfg->listen_port);

  while (!g_stop)
  {
    struct sockaddr_in caddr;
    socklen_t clen = sizeof(caddr);
    int cfd = accept(fd, (struct sockaddr *)&caddr, &clen);
    if (cfd < 0)
    {
      if (errno == EINTR)
        continue;
      break;
    }

    ConnCtx *ctx = (ConnCtx *)calloc(1, sizeof(ConnCtx));
    ctx->client_fd = cfd;
    ctx->client_addr = caddr;
    ctx->cfg = *cfg;

    pthread_t th;
    if (pthread_create(&th, NULL, handle_conn, ctx) == 0)
    {
      pthread_detach(th);
    }
    else
    {
      close(cfd);
      free(ctx);
    }
  }

  if (fd >= 0)
    close(fd);
  g_listen_fd = -1;
  return 0;
}
