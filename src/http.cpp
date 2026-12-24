#include "http.h"
#include <esp_crt_bundle.h>
#include <strings.h>
#include "state.h"

struct Ctx { Resp *r; size_t max; bool tooBig; };

static esp_err_t onEvent(esp_http_client_event_t *e) {
  Ctx *c = (Ctx *)e->user_data;
  if (!c) return ESP_OK;
  if (e->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(e->header_key, "Retry-After")) {
    c->r->retryAfter = atoi(e->header_value);
  } else if (e->event_id == HTTP_EVENT_ON_DATA && esp_http_client_get_status_code(e->client) / 100 != 3) {
    if (c->r->body.size() + e->data_len > c->max) c->tooBig = true;
    else c->r->body.append((char *)e->data, e->data_len);
  }
  return ESP_OK;
}

bool httpReq(esp_http_client_method_t method, const char *url, const Headers &h, const std::string &body,
             Resp &r, size_t maxBody, esp_http_client_handle_t *keep) {
  bool reused = keep && *keep;
  for (int attempt = 0; attempt < 2; attempt++) {
    r = Resp();
    Ctx ctx = {&r, maxBody, false};
    esp_http_client_handle_t c = keep ? *keep : nullptr;
    if (!c) {
      esp_http_client_config_t k = {};
      k.url = url;
      k.event_handler = onEvent;
      k.timeout_ms = 8000;
      k.buffer_size = 4096;             // release downloads redirect to very long URLs
      k.buffer_size_tx = 4096;
      k.crt_bundle_attach = esp_crt_bundle_attach;
      k.keep_alive_enable = true;
      k.user_agent = "led-matrix";
      c = esp_http_client_init(&k);
      if (!c) return false;
    } else {
      esp_http_client_set_url(c, url);
    }
    esp_http_client_set_user_data(c, &ctx);
    esp_http_client_set_method(c, method);
    for (auto &p : h) esp_http_client_set_header(c, p.first, p.second.c_str());
    if (method == HTTP_METHOD_POST) esp_http_client_set_post_field(c, body.data(), body.size());
    esp_err_t err = esp_http_client_perform(c);
    r.status = esp_http_client_get_status_code(c);
    esp_http_client_set_user_data(c, nullptr);
    bool ok = err == ESP_OK && !ctx.tooBig;
    lastHttp = ok ? r.status : -err;
    if (ok && keep) {
      *keep = c;
      return true;
    }
    esp_http_client_cleanup(c);
    if (keep) *keep = nullptr;
    if (ok) return true;
    if (!reused) return false;          // retry once only if a kept connection had gone stale
    reused = false;
  }
  return false;
}
