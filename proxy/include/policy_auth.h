#ifndef POLICY_AUTH_H
#define POLICY_AUTH_H

#include "config.h"
#include "http.h"

typedef enum
{
  AUTH_OK = 0,
  AUTH_DENY = 1
} AuthResult;

typedef struct
{
  int deny_status;
  const char *deny_reason;
  const char *deny_message;
} AuthDecision;

AuthResult policy_auth_apply(const ProxyConfig *cfg, const HttpRequest *req, AuthDecision *out);

#endif
