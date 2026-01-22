#include "policy_auth.h"
#include <string.h>
#include <ctype.h>

static const char* auth_normalized_host(const HttpRequest *req)
{
  static char buf[256];

  // copiar host
  strncpy(buf, req->host, sizeof(buf) - 1);
  buf[sizeof(buf) - 1] = '\0';

  // quitar puerto si viene localhost:30080
  for (size_t i = 0; buf[i]; i++) {
    if (buf[i] == ':') {
      buf[i] = '\0';
      break;
    }
  }

  // fallback localhost -> web.local
  if (strcmp(buf, "localhost") == 0 ||
      strcmp(buf, "127.0.0.1") == 0 ||
      buf[0] == '\0') {
    return "web.local";
  }

  return buf;
}


static int is_web_host(const HttpRequest *req)
{
  // req->host ya viene normalizado por routing fallback
  return strcmp(req->host, "web.local") == 0;
}

/*
 * Compara prefijo de forma case-insensitive.
 */
static int ci_starts_with(const char *s, const char *prefix)
{
  while (*s && *prefix)
  {
    if (tolower((unsigned char)*s) != tolower((unsigned char)*prefix))
      return 0;
    s++;
    prefix++;
  }
  return (*prefix == '\0');
}

/*
 * Busca el valor de un header dentro del bloque de headers HTTP.
 * Devuelve puntero al inicio del valor (no null-terminated).
 */
static const char *find_header_value(const HttpRequest *req, const char *header_name)
{
  const char *p = req->raw;
  const char *end = req->raw + req->header_len;

  /* Saltar request line */
  while (p + 1 < end)
  {
    if (p[0] == '\r' && p[1] == '\n')
    {
      p += 2;
      break;
    }
    p++;
  }

  size_t name_len = strlen(header_name);

  while (p + 1 < end)
  {
    /* Fin de headers */
    if (p[0] == '\r' && p[1] == '\n')
      return NULL;

    const char *line_start = p;
    const char *line_end = p;

    while (line_end + 1 < end && !(line_end[0] == '\r' && line_end[1] == '\n'))
      line_end++;

    if ((size_t)(line_end - line_start) > name_len + 1 &&
        ci_starts_with(line_start, header_name) &&
        line_start[name_len] == ':')
    {

      const char *v = line_start + name_len + 1;
      while (v < line_end && (*v == ' ' || *v == '\t'))
        v++;
      return v;
    }

    p = line_end + 2;
  }

  return NULL;
}

/*
 * Compara valor de header contra un token exacto (trim incluido).
 */
static int header_value_equals(const char *v_start, const char *v_end, const char *token)
{
  while (v_start < v_end && (*v_start == ' ' || *v_start == '\t'))
    v_start++;
  while (v_end > v_start && (v_end[-1] == ' ' || v_end[-1] == '\t'))
    v_end--;

  size_t vlen = (size_t)(v_end - v_start);
  size_t tlen = strlen(token);

  if (vlen != tlen)
    return 0;

  return memcmp(v_start, token, tlen) == 0;
}

/*
 * Política de autenticación x-api-key.
 */
AuthResult policy_auth_apply(const ProxyConfig *cfg,
                             const HttpRequest *req,
                             AuthDecision *out)
{
  if (out)
  {
    out->deny_status = 403;
    out->deny_reason = "Forbidden";
    out->deny_message = "Forbidden";
  }

  const char *host = auth_normalized_host(req);

  /* web.local usa auth por pass (login), no x-api-key */
  if (strcmp(host, "web.local") == 0)
    return AUTH_OK;

  /* Si no se requiere API key globalmente, permitir */
  if (!cfg->require_api_key)
    return AUTH_OK;



  /* Buscar header x-api-key */
  const char *v = find_header_value(req, "x-api-key");
  if (!v)
  {
    if (out)
    {
      out->deny_status = 401;
      out->deny_reason = "Unauthorized";
      out->deny_message = "Missing x-api-key";
    }
    return AUTH_DENY;
  }

  /* Determinar fin de línea */
  const char *end = req->raw + req->header_len;
  const char *eol = v;
  while (eol + 1 < end && !(eol[0] == '\r' && eol[1] == '\n'))
    eol++;

  /* Comparar contra whitelist */
  for (size_t i = 0; i < cfg->api_key_count; i++)
  {
    if (header_value_equals(v, eol, cfg->api_keys[i]))
    {
      return AUTH_OK;
    }
  }

  if (out)
  {
    out->deny_status = 403;
    out->deny_reason = "Forbidden";
    out->deny_message = "Invalid x-api-key";
  }
  return AUTH_DENY;
}
