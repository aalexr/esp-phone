#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Builds the value of an Authorization / Proxy-Authorization header answering a Digest
// challenge (MD5, qop=auth or none). Returns false for challenges it cannot answer.
bool sip_digest_response(const char *challenge, const char *method, const char *uri,
                         const char *user, const char *password, uint32_t nc,
                         char *out, size_t n);
