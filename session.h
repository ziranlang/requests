static Value default_headers(Value ctx, Value args) {
  (void)ctx;
  (void)args;
  return mapping(zx_props("Accept", "*/*", "Connection", "keep-alive", "User-Agent",
                          "python-requests/2.32.3", "Accept-Encoding",
                          "gzip, deflate, br"),
                 1);
}

static Value adapter_send(Value a, Value args) {
  (void)a;
  Value p = zx_get(args, 0), options = zx_get(args, 1), headers = zx_get(p, "headers"),
        names = zxv_keys(headers), wire = zx_array(), body = zx_get(p, "body");
  body = py_absent(body)     ? zx_array()
         : py_is_bytes(body) ? py_to_array(body)
                             : zx_call(encode, text_of(body));
  if (!zx_equal(opt(options, "verify", zx_bool(1)), zx_bool(1)) ||
      !py_absent(opt(options, "cert", zx_null())) ||
      zx_length(zxv_keys(opt(options, "proxies", zx_object())))) {
    py_throw("NotImplementedError",
             "The HTTP service requires default TLS and proxy settings");
  }
  Value defaults = default_headers(zx_null(), zx_null());
  for (size_t i = 0; i < zx_length(names); i++) {
    Value k = zx_get(names, i), key = lower(k), val = zx_get(headers, k);
    if (py_absent(val)) {
      continue;
    }
    if (zx_equal(key, "content-length") && zx_equal(val, zx_text(zx_length(body)))) {
      continue;
    }
    if ((zx_equal(key, "user-agent") || zx_equal(key, "connection") ||
         zx_equal(key, "accept-encoding")) &&
        zx_equal(val, lookup(defaults, key, 1))) {
      continue;
    }
    zx_method(wire, "push", zx_props("name", k, "value", val));
  }
  Value url = zx_get(p, "url"), address = zx_get(zx_method(url, "split", "#"), 0);
  double ms = ceil(1000 * zx_number(opt(options, "timeout", zx(120))));
  if (!(ms >= 1 && ms <= 120000)) {
    py_throw("ValueError", "Timeout outside the transport range");
  }
  Value raw = zx_call(execute,
                      zx_props("url", address, "method", zx_get(p, "method"), "headers",
                               wire, "body", body, "timeout", ms, "maxBytes", 5242880),
                      encode_hex, decode_hex);
  if (!zx_equal(zx_get(raw, "state"), "done")) {
    Value err = zx_get(raw, "error");
    py_throw_val(zx_equal(err, "timeout")   ? "Timeout"
                 : zx_equal(err, "request") ? "InvalidRequest"
                                            : "ConnectionError",
                 err);
  }
  Value h = zx_object(), pairs = zx_get(raw, "headers");
  for (size_t i = 0; i < zx_length(pairs); i++) {
    Value item = zx_get(pairs, i), name = zx_get(item, "name"),
          val = zx_get(item, "value"), prev = zx_get(h, name);
    zx_set(h, name, py_absent(prev) ? val : zx_join(prev, ", ", val));
  }
  Value code = zx_get(raw, "status"),
        r = make_response(code, url, h, zxv_new_bytes(zx_get(raw, "bytes")),
                          reason_for(zx_number(code)));
  zx_set(r, "request", p);
  return r;
}

static Value adapter_close(Value a, Value args) {
  (void)args; /* The provider owns connection lifetime. No ticket survives execute. */
  zx_set(a, "_closed", zx_bool(1));
  return zx_null();
}

static Value adapter_ctor(Value ctx, Value args) {
  (void)ctx;
  Value kw;
  size_t n = py_split_args(args, &kw);
  Value a =
      zx_props("_pool_connections", py_arg(args, n, 0, kw, "pool_connections", zx(10)),
               "_pool_maxsize", py_arg(args, n, 1, kw, "pool_maxsize", zx(10)),
               "_pool_block", py_arg(args, n, 3, kw, "pool_block", zx_bool(0)));
  BIND(a, "send", adapter_send);
  BIND(a, "close", adapter_close);
  return a;
}

static Value mount(Value s, Value args) {
  zx_set(zx_get(s, "adapters"), zx_get(args, 0), zx_get(args, 1));
  return zx_null();
}

static Value get_adapter(Value s, Value args) {
  Value adapters = zx_get(s, "adapters"), names = zxv_keys(adapters),
        url = lower(zx_get(args, 0)), chosen = zx_null();
  for (size_t i = 0; i < zx_length(names); i++) {
    Value name = zx_get(names, i);
    if ((py_absent(chosen) || zx_length(name) > zx_length(chosen)) &&
        zx_truth(zx_method(url, "startsWith", lower(name)))) {
      chosen = name;
    }
  }
  if (py_absent(chosen)) {
    py_throw("InvalidSchema", "No connection adapters were found");
  }
  return zx_get(adapters, chosen);
}

static Value session_close(Value s, Value args) {
  (void)args;
  Value adapters = zx_get(s, "adapters"), keys = zxv_keys(adapters);
  for (size_t i = 0; i < zx_length(keys); i++) {
    zx_method(zx_get(adapters, zx_get(keys, i)), "close");
  }
  return zx_null();
}

static Value prepare_request(Value s, Value args) {
  Value r = zx_get(args, 0), input = zx_object(), keys = zxv_keys(r);
  for (size_t i = 0; i < zx_length(keys); i++) {
    Value k = zx_get(keys, i);
    zx_set(input, k, zx_get(r, k));
  }
  zx_set(input, "headers", merge(zx_get(s, "headers"), zx_get(r, "headers"), 1));
  Value params = zx_get(r, "params");
  if (!zxv_is_array(params) && !zxv_is_string(params)) {
    zx_set(input, "params", merge(zx_get(s, "params"), params, 0));
  }
  zx_set(input, "cookies", merge(zx_get(s, "cookies"), zx_get(r, "cookies"), 0));
  zx_set(input, "auth", opt(r, "auth", zx_get(s, "auth")));
  Value hooks = opt(r, "hooks", zx_null());
  if (py_absent(hooks) || !zx_length(opt(hooks, "response", zx_array()))) {
    zx_set(input, "hooks", zx_get(s, "hooks"));
  }
  return build(new_prepared(), input);
}

static Value target(Value s, Value args) {
  (void)s;
  Value r = zx_get(args, 0);
  return zx_truth(zx_get(r, "is_redirect"))
             ? lookup(zx_get(r, "headers"), zx("location"), 1)
             : zx_null();
}

static Value origin(Value url) {
  Value u = zx_call(split_url, url), scheme = lower(zx_get(u, 0)),
        authority = lower(zx_get(u, 1));
  int at = zx_number(zx_method(authority, "lastIndexOf", "@"));
  if (at >= 0) {
    authority = zx_method(authority, "slice", at + 1);
  }
  if (zx_equal(scheme, "http") && zx_truth(zx_method(authority, "endsWith", ":80"))) {
    authority = zx_method(authority, "slice", 0, -3);
  }
  if (zx_equal(scheme, "https") && zx_truth(zx_method(authority, "endsWith", ":443"))) {
    authority = zx_method(authority, "slice", 0, -4);
  }
  return zx_list(scheme, authority);
}

static Value strip_auth(Value s, Value args) {
  (void)s;
  Value a = origin(zx_get(args, 0)), b = origin(zx_get(args, 1)), from = zx_get(a, 0),
        to = zx_get(b, 0), host = zx_get(a, 1);
  if (!zx_equal(host, zx_get(b, 1))) {
    return zx_bool(1);
  }
  int upgrade = zx_equal(from, "http") && zx_equal(to, "https") &&
                zx_number(zx_method(host, "lastIndexOf", ":")) <=
                    zx_number(zx_method(host, "lastIndexOf", "]"));
  return zx_bool(!zx_equal(from, to) && !upgrade);
}

static void remove_header(Value p, const char *name) {
  Value h = zx_get(p, "headers"), out = mapping(zx_null(), 1), names = zxv_keys(h);
  for (size_t i = 0; i < zx_length(names); i++) {
    Value k = zx_get(names, i);
    if (!zx_equal(lower(k), name)) {
      zx_set(out, k, zx_get(h, k));
    }
  }
  zx_set(p, "headers", out);
}

static Value rebuild_auth(Value s, Value args) {
  Value p = zx_get(args, 0), r = zx_get(args, 1);
  if (zx_truth(strip_auth(
          s, zx_list(zx_get(zx_get(r, "request"), "url"), zx_get(p, "url"))))) {
    remove_header(p, "authorization");
  }
  return zx_null();
}

static Value rebuild_method(Value s, Value args) {
  (void)s;
  Value p = zx_get(args, 0), m = zx_get(p, "method");
  int code = zx_number(zx_get(zx_get(args, 1), "status_code"));
  if (((code == 302 || code == 303) && !zx_equal(m, "HEAD")) ||
      (code == 301 && zx_equal(m, "POST"))) {
    zx_set(p, "method", "GET");
  }
  return zx_null();
}

static Value rebuild_proxies(Value s, Value args) {
  Value p = zx_get(args, 0);
  remove_header(p, "proxy-authorization");
  return merge(zx_get(s, "proxies"), zx_get(args, 1), 0);
}

static Value settings(Value s, Value args) {
  Value out = zx_props("proxies", merge(zx_get(s, "proxies"), zx_get(args, 1), 0));
  const char *fields[] = {"stream", "verify", "cert"};
  for (size_t i = 0; i < 3; i++) {
    Value v = zx_get(args, i + 2);
    zx_set(out, fields[i], py_absent(v) ? zx_get(s, fields[i]) : v);
  }
  return out;
}

static Value redirect_request(Value s, Value r, Value p) {
  Value location = target(s, zx_list(r));
  if (py_absent(location)) {
    return zx_null();
  }
  Value next = copy_request(p, zx_array());
  prepare_url(next, zx_list(zx_call(join_url, zx_get(p, "url"), location), zx_null()));
  rebuild_method(s, zx_list(next, r));
  int code = zx_number(zx_get(r, "status_code"));
  if (code != 307 && code != 308) {
    zx_set(next, "body", zx_null());
    remove_header(next, "content-length");
    remove_header(next, "content-type");
    remove_header(next, "transfer-encoding");
  }
  remove_header(next, "cookie");
  remove_header(next, "proxy-authorization");
  rebuild_auth(s, zx_list(next, r));
  return next;
}

static Value send_one(Value s, Value p, Value opts) {
  Value adapter = get_adapter(s, zx_list(zx_get(p, "url"))),
        r = zx_method(adapter, "send", p, opts);
  Value hooks = zx_get(zx_get(p, "hooks"), "response");
  for (size_t i = 0; i < zx_length(hooks); i++) {
    Value result = zx_call(zx_get(hooks, i), r);
    if (!py_absent(result)) {
      r = result;
    }
  }
  return r;
}

static Value follow(Value s, Value r, Value p, Value opts, int collect) {
  Value history = zx_array(), responses = zx_array();
  for (;;) {
    Value next = redirect_request(s, r, p);
    if (py_absent(next) || !zx_truth(opt(opts, "allow_redirects", zx_bool(1)))) {
      zx_set(r, "next", next);
      break;
    }
    if (zx_length(history) >= zx_number(zx_get(s, "max_redirects"))) {
      py_throw("TooManyRedirects", "Exceeded redirect limit");
    }
    zx_method(history, "push", r);
    p = next;
    r = send_one(s, p, opts);
    zx_set(r, "history", zx_method(history, "slice", 0));
    zx_method(responses, "push", r);
  }
  return collect ? responses : r;
}

static Value resolve_redirects(Value s, Value args) {
  Value kw;
  py_split_args(args, &kw);
  return follow(s, zx_get(args, 0), zx_get(args, 1), kw, 1);
}

static Value send_prepared(Value s, Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  Value opts = n > 1 ? zx_get(args, 1) : kw, p = zx_get(args, 0);
  return follow(s, send_one(s, p, opts), p, opts, 0);
}

static Value session_ctor(Value ctx, Value args);

static Value dispatch(Value ctx, Value args) {
  Value s = zx_get(ctx, 0), method = zx_get(ctx, 1), kw;
  size_t n = py_split_args(args, &kw);
  int own = py_absent(s);
  if (own) {
    s = session_ctor(zx_null(), zx_array());
  }
  size_t pos = 0;
  int generic = py_absent(method);
  if (generic) {
    method = py_require_arg(args, n, pos++, kw, "method");
  }
  method = upper(method);
  Value url = py_require_arg(args, n, pos++, kw, "url");
  Value options = py_absent(kw) ? zx_object() : mapping(kw, 0);
  if (pos < n) {
    Value item = zx_get(args, pos);
    if (!py_absent(item) && !zxv_is_string(item) && !zxv_is_array(item) &&
        !py_is_bytes(item) && !py_is_map(item) &&
        (!py_absent(zx_get(item, "headers")) || !py_absent(zx_get(item, "params")) ||
         !py_absent(zx_get(item, "json")) || !py_absent(zx_get(item, "data")) ||
         !py_absent(zx_get(item, "allow_redirects")) ||
         !py_absent(zx_get(item, "timeout")) || !py_absent(zx_get(item, "auth")) ||
         !py_absent(zx_get(item, "proxies")) || !py_absent(zx_get(item, "cookies")) ||
         !py_absent(zx_get(item, "files")) || !py_absent(zx_get(item, "verify")) ||
         !py_absent(zx_get(item, "cert")) || !py_absent(zx_get(item, "hooks")))) {
      options = merge(options, item, 0);
    } else if (generic || zx_equal(method, "GET")) {
      zx_set(options, "params", item);
    } else {
      zx_set(options, "data", item);
      if (n > pos + 1) {
        zx_set(options, "json", zx_get(args, pos + 1));
      }
    }
  }
  zx_set(options, "url", url);
  zx_set(options, "method", method);
  if (!generic && zx_equal(method, "HEAD") &&
      py_absent(zx_get(options, "allow_redirects"))) {
    zx_set(options, "allow_redirects", zx_bool(0));
  }
  Value p = prepare_request(s, zx_list(options));
  Value merged =
      settings(s, zx_list(url, zx_get(options, "proxies"), zx_get(options, "stream"),
                          zx_get(options, "verify"), zx_get(options, "cert")));
  zx_set(merged, "timeout", zx_get(options, "timeout"));
  zx_set(merged, "allow_redirects", opt(options, "allow_redirects", zx_bool(1)));
  Value response = send_prepared(s, zx_list(p, merged));
  if (own) {
    session_close(s, zx_array());
  }
  return response;
}

static Value session_ctor(Value ctx, Value args) {
  (void)ctx;
  (void)args;
  Value s = zx_props("headers", default_headers(ctx, args), "params", zx_object(),
                     "cookies", mapping(zx_null(), 0), "auth", zx_null(), "stream",
                     zx_bool(0), "verify", zx_bool(1), "cert", zx_null(), "proxies",
                     zx_object(), "trust_env", zx_bool(1), "max_redirects", 30, "hooks",
                     default_hooks(ctx, args), "adapters", zx_object());
  mount(s, zx_list("https://", adapter_ctor(ctx, zx_array())));
  mount(s, zx_list("http://", adapter_ctor(ctx, zx_array())));
  BIND(s, "prepare_request", prepare_request);
  BIND(s, "send", send_prepared);
  BIND(s, "close", session_close);
  BIND(s, "mount", mount);
  BIND(s, "get_adapter", get_adapter);
  BIND(s, "get_redirect_target", target);
  BIND(s, "merge_environment_settings", settings);
  BIND(s, "rebuild_auth", rebuild_auth);
  BIND(s, "rebuild_method", rebuild_method);
  BIND(s, "rebuild_proxies", rebuild_proxies);
  BIND(s, "resolve_redirects", resolve_redirects);
  BIND(s, "should_strip_auth", strip_auth);
  zx_set(s, "request", zxv_bind(dispatch, zx_list(s, zx_null())));
  const char *methods[] = {"GET", "POST", "PUT", "PATCH", "DELETE", "OPTIONS", "HEAD"};
  for (size_t i = 0; i < 7; i++) {
    zx_set(s, lower(zx(methods[i])), zxv_bind(dispatch, zx_list(s, methods[i])));
  }
  return s;
}
