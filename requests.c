#include "py_common.h"

/* Pure C99 HTTP request/response model + URL parameter encoding + JSON helpers.
 * Mirrors the Python requests API cleanly across portable ZX, native, and web. */

static char *encode_query_part(const char *s, size_t len) {
  static const char *hex = "0123456789ABCDEF";
  char *out = (char *)malloc(len * 3 + 1);
  size_t pos = 0;
  for (size_t i = 0; i < len; i++) {
    unsigned char c = (unsigned char)s[i];
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
        c == '-' || c == '.' || c == '_' || c == '~') {
      out[pos++] = (char)c;
    } else if (c == ' ') {
      out[pos++] = '+';
    } else {
      out[pos++] = '%';
      out[pos++] = hex[c >> 4];
      out[pos++] = hex[c & 0xf];
    }
  }
  out[pos] = 0;
  return out;
}

static zx_value append_params(zx_value url, zx_value params) {
  if (py_absent(params)) {
    return url;
  }
  zx_value entries = py_map_entries(params);
  size_t len = (size_t)zxv_length(entries);
  if (len == 0) {
    return url;
  }
  zx_value parts = zxv_array();
  for (size_t i = 0; i < len; i++) {
    zx_value pair = zxv_get(entries, zxv_number((double)i));
    size_t kl = 0, vl = 0;
    char *k = py_cstr(zxv_get(pair, zxv_number(0)), &kl);
    char *v = py_cstr(zxv_get(pair, zxv_number(1)), &vl);
    char *ek = encode_query_part(k, kl);
    char *ev = encode_query_part(v, vl);
    zxv_set(parts, zxv_number((double)i),
            zxv_concat(zxv_string(ek), zxv_concat(zxv_string("="), zxv_string(ev))));
    free(k);
    free(v);
    free(ek);
    free(ev);
  }
  zx_value qs = zxv_method1(parts, "join", zxv_string("&"));
  char *u = py_cstr(url, NULL);
  const char *sep = strchr(u, '?') ? "&" : "?";
  free(u);
  return zxv_concat(url, zxv_concat(zxv_string(sep), qs));
}

static zx_value normalize_headers(zx_value raw) {
  zx_value out = zxv_object();
  if (py_absent(raw)) {
    return out;
  }
  zx_value entries = py_map_entries(raw);
  size_t len = (size_t)zxv_length(entries);
  for (size_t i = 0; i < len; i++) {
    zx_value pair = zxv_get(entries, zxv_number((double)i));
    zxv_set(out, zxv_to_string(zxv_get(pair, zxv_number(0))),
            zxv_to_string(zxv_get(pair, zxv_number(1))));
  }
  return out;
}

static zx_value resp_json(zx_value self, zx_value args) {
  (void)args;
  zx_value parsed = zxv_json_parse_safe(zxv_get(self, zxv_string("text")));
  if (!zxv_truth(zxv_get(parsed, zxv_string("ok")))) {
    py_throw("ValueError", "Invalid JSON in response");
  }
  return zxv_get(parsed, zxv_string("value"));
}

static zx_value resp_raise_for_status(zx_value self, zx_value args) {
  (void)args;
  int code = (int)zxv_as_number(zxv_get(self, zxv_string("status_code")));
  if (code >= 400) {
    py_throw("RuntimeError", "HTTP error status");
  }
  return zxv_null();
}

static zx_value make_response(int status, zx_value url, zx_value headers,
                              zx_value content, zx_value reason) {
  zx_value text;
  if (zxv_is_string(content)) {
    text = content;
    size_t len = 0;
    char *s = py_cstr(content, &len);
    content = py_make_bytes((const uint8_t *)s, len);
    free(s);
  } else if (py_is_bytes(content)) {
    size_t len = 0;
    uint8_t *b = py_bytes_data(content, &len);
    text = py_str_n((const char *)b, len);
    free(b);
  } else {
    content = py_make_bytes((const uint8_t *)"", 0);
    text = __zxv_empty_string();
  }
  zx_value obj =
      zxv_record("status_code", zxv_number((double)status), "ok",
                 zxv_boolean(status >= 200 && status < 400), "url", url, "headers",
                 normalize_headers(headers), "content", content, "text", text, "reason",
                 py_absent(reason) ? zxv_string(status == 200 ? "OK" : "") : reason,
                 "encoding", zxv_string("utf-8"));
  zxv_set(obj, zxv_string("json"), zxv_bind(resp_json, obj));
  zxv_set(obj, zxv_string("raise_for_status"), zxv_bind(resp_raise_for_status, obj));
  return obj;
}

static zx_value response_ctor(zx_value ctx, zx_value args) {
  (void)ctx;
  zx_value kw;
  size_t n = py_split_args(args, &kw);
  int status =
      (int)zxv_as_number(py_arg(args, n, 0, kw, "status_code", zxv_number(200)));
  zx_value url = py_arg(args, n, 1, kw, "url", __zxv_empty_string());
  zx_value headers = py_arg(args, n, 2, kw, "headers", zxv_object());
  zx_value content = py_arg(args, n, 3, kw, "content", __zxv_empty_string());
  zx_value reason = py_arg(args, n, 4, kw, "reason", zxv_string("OK"));
  return make_response(status, url, headers, content, reason);
}

static zx_value build_prepared(zx_value method, zx_value url, zx_value params,
                               zx_value headers, zx_value data, zx_value json_val) {
  zx_value full_url = append_params(url, params);
  zx_value hdrs = normalize_headers(headers);
  zx_value body = zxv_null();
  if (!py_absent(json_val)) {
    body = zxv_json_stringify(json_val);
    if (py_absent(zxv_get(hdrs, zxv_string("Content-Type")))) {
      zxv_set(hdrs, zxv_string("Content-Type"), zxv_string("application/json"));
    }
  } else if (!py_absent(data)) {
    body = zxv_is_string(data) || py_is_bytes(data)
               ? data
               : append_params(__zxv_empty_string(), data);
    if (zxv_is_string(body) && zxv_length(body) > 0 && zxv_char_code(body, 0) == '?') {
      body = zxv_method1(body, "slice", zxv_number(1));
    }
  }
  char *m = py_cstr(method, NULL);
  for (char *c = m; *c; c++) {
    if (*c >= 'a' && *c <= 'z') {
      *c = (char)(*c - 32);
    }
  }
  zx_value prep = zxv_record("method", zxv_string(m), "url", full_url, "headers", hdrs,
                             "body", body);
  free(m);
  return prep;
}

static zx_value req_prepare(zx_value self, zx_value args) {
  (void)args;
  return build_prepared(
      zxv_get(self, zxv_string("method")), zxv_get(self, zxv_string("url")),
      zxv_get(self, zxv_string("params")), zxv_get(self, zxv_string("headers")),
      zxv_get(self, zxv_string("data")), zxv_get(self, zxv_string("json")));
}

static zx_value request_ctor(zx_value ctx, zx_value args) {
  (void)ctx;
  zx_value kw;
  size_t n = py_split_args(args, &kw);
  zx_value method = py_arg(args, n, 0, kw, "method", zxv_string("GET"));
  zx_value url = py_arg(args, n, 1, kw, "url", __zxv_empty_string());
  zx_value headers = py_arg(args, n, 2, kw, "headers", zxv_object());
  zx_value data = py_arg(args, n, 3, kw, "data", zxv_null());
  zx_value params = py_arg(args, n, 4, kw, "params", zxv_null());
  zx_value json_val = py_arg(args, n, 5, kw, "json", zxv_null());
  zx_value obj =
      zxv_record("method", method, "url", url, "headers", normalize_headers(headers),
                 "data", data, "params", params, "json", json_val);
  zxv_set(obj, zxv_string("prepare"), zxv_bind(req_prepare, obj));
  return obj;
}

static zx_value req_dispatch(zx_value default_method, zx_value args) {
  zx_value kw;
  size_t n = py_split_args(args, &kw);
  zx_value method = default_method;
  size_t url_idx = 0;
  if (py_absent(method)) {
    method = py_require_arg(args, n, 0, kw, "method");
    url_idx = 1;
  }
  zx_value url = py_require_arg(args, n, url_idx, kw, "url");
  zx_value params = py_arg(args, n, url_idx + 1, kw, "params", zxv_null());
  zx_value headers = py_arg(args, n, url_idx + 2, kw, "headers", zxv_null());
  zx_value data = py_arg(args, n, url_idx + 3, kw, "data", zxv_null());
  zx_value json_val = py_arg(args, n, url_idx + 4, kw, "json", zxv_null());
  zx_value prep = build_prepared(method, url, params, headers, data, json_val);
  zx_value svc = zxv_service("http");
  if (!py_absent(svc) &&
      zxv_equal(zxv_typeof(zxv_get(svc, zxv_string("send"))), zxv_string("function"))) {
    zx_value raw = zxv_method1(svc, "send", prep);
    if (!py_absent(raw) && !py_absent(zxv_get(raw, zxv_string("status")))) {
      return make_response((int)zxv_as_number(zxv_get(raw, zxv_string("status"))),
                           zxv_get(prep, zxv_string("url")),
                           zxv_get(raw, zxv_string("headers")),
                           zxv_get(raw, zxv_string("body")), zxv_string("OK"));
    }
  }
  py_throw("RuntimeError", "no http transport provider registered");
}

static zx_value session_request(zx_value self, zx_value args) {
  zx_value kw;
  size_t n = py_split_args(args, &kw);
  zx_value merged = zxv_object();
  zx_value sh = zxv_get(self, zxv_string("headers"));
  zx_value sk = zxv_keys(sh);
  for (size_t i = 0; i < (size_t)zxv_length(sk); i++) {
    zx_value k = zxv_get(sk, zxv_number((double)i));
    zxv_set(merged, k, zxv_get(sh, k));
  }
  zx_value kh = py_arg(args, n, 2, kw, "headers", zxv_null());
  if (!py_absent(kh)) {
    zx_value entries = py_map_entries(kh);
    for (size_t i = 0; i < (size_t)zxv_length(entries); i++) {
      zx_value pair = zxv_get(entries, zxv_number((double)i));
      zxv_set(merged, zxv_get(pair, zxv_number(0)), zxv_get(pair, zxv_number(1)));
    }
  }
  zx_value next_args = zxv_array();
  for (size_t i = 0; i < n; i++) {
    zxv_set(next_args, zxv_number((double)i), zxv_get(args, zxv_number((double)i)));
  }
  zx_value next_kw = py_absent(kw) ? zxv_object() : kw;
  zxv_set(next_kw, zxv_string("headers"), merged);
  zxv_set(next_args, zxv_number((double)n), zxv_record("$keywords", next_kw));
  return req_dispatch(zxv_undefined(), next_args);
}

static zx_value session_close(zx_value self, zx_value args) {
  (void)self;
  (void)args;
  return zxv_null();
}

static zx_value session_ctor(zx_value ctx, zx_value args) {
  (void)ctx;
  (void)args;
  zx_value obj = zxv_record("headers", zxv_object(), "params", zxv_object());
  zxv_set(obj, zxv_string("request"), zxv_bind(session_request, obj));
  zxv_set(obj, zxv_string("close"), zxv_bind(session_close, obj));
  return obj;
}

static void zx_module_init(void) {
  zx_value codes = zxv_record(
      "ok", zxv_number(200), "created", zxv_number(201), "accepted", zxv_number(202),
      "no_content", zxv_number(204), "moved_permanently", zxv_number(301), "found",
      zxv_number(302), "not_modified", zxv_number(304), "bad_request", zxv_number(400),
      "unauthorized", zxv_number(401), "forbidden", zxv_number(403), "not_found",
      zxv_number(404), "internal_server_error", zxv_number(500));
  zxv_export("codes", codes, "Record<string, number>");
  zxv_export("Request", zxv_bind(request_ctor, zxv_undefined()),
             "(...args: any[]) => any");
  zxv_export("Response", zxv_bind(response_ctor, zxv_undefined()),
             "(...args: any[]) => any");
  zxv_export("Session", zxv_bind(session_ctor, zxv_undefined()), "() => any");
  zxv_export("request", zxv_bind(req_dispatch, zxv_undefined()),
             "(method: string, url: string, options?: any) => any");
  zxv_export("get", zxv_bind(req_dispatch, zxv_string("GET")),
             "(url: string, options?: any) => any");
  zxv_export("post", zxv_bind(req_dispatch, zxv_string("POST")),
             "(url: string, options?: any) => any");
  zxv_export("put", zxv_bind(req_dispatch, zxv_string("PUT")),
             "(url: string, options?: any) => any");
  zxv_export("delete", zxv_bind(req_dispatch, zxv_string("DELETE")),
             "(url: string, options?: any) => any");
  zxv_export("head", zxv_bind(req_dispatch, zxv_string("HEAD")),
             "(url: string, options?: any) => any");
  zxv_export("patch", zxv_bind(req_dispatch, zxv_string("PATCH")),
             "(url: string, options?: any) => any");
  zxv_export("options", zxv_bind(req_dispatch, zxv_string("OPTIONS")),
             "(url: string, options?: any) => any");
}
