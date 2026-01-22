#ifndef SESSION_H
#define SESSION_H

#include "http.h"

// Si el request es /login (GET o POST), responde y retorna 1.
// Si no es /login, retorna 0.
int session_handle_login(int client_fd, const HttpRequest* req, int* out_status);

// Valida cookie session_id contra Redis.
// Si no hay sesión válida: responde 302 -> /login y retorna 0.
// Si hay sesión válida: retorna 1.
int session_check_or_redirect(int client_fd, const HttpRequest* req, int* out_status);

int auth_key_allows(const HttpRequest* req);

typedef enum { AUTH_MODE_NONE=0, AUTH_MODE_KEY=1, AUTH_MODE_PASS=2 } AuthMode;

AuthMode auth_mode_for_host(const HttpRequest* req);

int session_handle_logout(int client_fd,
                          const HttpRequest* req,
                          int* out_status);

#endif
