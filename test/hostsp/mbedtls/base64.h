#pragma once
#include <stddef.h>
inline int mbedtls_base64_encode(unsigned char *d, size_t, size_t *n, const unsigned char *, size_t) { d[0] = 88; *n = 1; return 0; }
