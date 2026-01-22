#ifndef UPSTREAM_H
#define UPSTREAM_H

#include "config.h"
#include "http.h"
#include "routing.h"

// Relaya request a upstream y copia la respuesta al cliente (streaming)
// Retorna status HTTP si puede inferirlo, o 0 si no lo pudo determinar.
int upstream_forward_and_relay(int client_fd, const ProxyConfig *cfg, const HttpRequest *req, const RouteDecision *rd);

int upstream_forward_relay_and_capture(int client_fd,
                                       const ProxyConfig *cfg,
                                       const HttpRequest *req,
                                       const RouteDecision *rd,
                                       char **out_capture,
                                       size_t *out_capture_len);

#endif
