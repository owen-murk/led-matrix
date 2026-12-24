#pragma once
#include <Arduino.h>
#include <esp_http_client.h>
#include <string>
#include <utility>
#include <vector>

struct Resp { int status = 0, retryAfter = 0; std::string body; };
typedef std::vector<std::pair<const char *, std::string>> Headers;

// One HTTPS request, verified against the built-in Mozilla root bundle.
// Returns false on network failure. Pass `keep` to reuse the connection.
bool httpReq(esp_http_client_method_t method, const char *url, const Headers &h, const std::string &body,
             Resp &r, size_t maxBody = 65536, esp_http_client_handle_t *keep = nullptr);
