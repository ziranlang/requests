/* API objects carry only request state. All clients share the URI, encoding
 * and HTTP implementations, including when multiple frontends are linked. */
static Value split_url, join_url, quote_url, urlencode, encode, decode, byte_count,
    execute, quote_json, encode_hex, decode_hex;

static Value opt(Value obj, const char *key, Value otherwise) {
  if (py_absent(obj)) {
    return otherwise;
  }
  Value v = zx_get(obj, key);
  return py_absent(v) ? otherwise : v;
}

static Value lower(Value v) {
  return py_lower(zx_text(v));
}

static Value upper(Value v) {
  return py_upper(zx_text(v));
}

static Value text_of(Value v) {
  if (py_absent(v)) {
    return zx("");
  }
  if (!py_is_bytes(v)) {
    return zx_text(v);
  }
  Value s = zx_call(decode, py_to_array(v));
  if (py_absent(s)) {
    py_throw("UnicodeDecodeError", "expected UTF-8 data");
  }
  return s;
}

static Value bytes_of(Value v) {
  return py_is_bytes(v) ? v : zxv_new_bytes(zx_call(encode, v));
}

static Value lookup(Value obj, Value key, int insensitive) {
  if (py_absent(obj)) {
    return zx_null();
  }
  if (!insensitive) {
    return zx_get(obj, key);
  }
  Value names = zxv_keys(obj), needle = lower(key);
  for (size_t i = 0; i < zx_length(names); i++) {
    Value k = zx_get(names, i);
    if (zx_equal(lower(k), needle)) {
      return zx_get(obj, k);
    }
  }
  return zx_null();
}

static Value dict_get(Value ctx, Value args) {
  Value v = lookup(zx_get(ctx, 0), zx_get(args, 0), zx_truth(zx_get(ctx, 1)));
  return py_absent(v) ? py_arg(args, zx_length(args), 1, zx_null(), NULL, zx_null())
                      : v;
}

static Value mapping(Value source, int insensitive) {
  Value out = zx_object();
  if (!py_absent(source)) {
    Value entries = zxv_is_array(source) ? source : py_map_entries(source);
    for (size_t i = 0; i < zx_length(entries); i++) {
      Value pair = zx_get(entries, i), v = zx_get(pair, 1);
      zx_set(out, zx_get(pair, 0), v);
    }
  }
  Value proto = zx_object();
  zx_set(proto, "get", zxv_bind(dict_get, zx_list(out, zx_bool(insensitive))));
  zxv_set_prototype(out, proto);
  return out;
}

static Value dict_ctor(Value ctx, Value args) {
  return mapping(zx_get(args, 0), zx_truth(ctx));
}

static Value merge(Value before, Value after, int headers) {
  Value first = mapping(before, headers), second = mapping(after, headers),
        keys = zxv_keys(first), out = mapping(zx_null(), headers);
  for (size_t i = 0; i < zx_length(keys); i++) {
    Value k = zx_get(keys, i);
    /* An explicit None removes a session default. Presence and value are
     * separate, including when the override uses different header casing. */
    Value names = zxv_keys(second);
    int present = 0;
    for (size_t j = 0; j < zx_length(names); j++) {
      Value name = zx_get(names, j);
      if (zx_equal(headers ? lower(k) : k, headers ? lower(name) : name)) {
        present = 1;
        break;
      }
    }
    if (!present && !py_absent(zx_get(first, k))) {
      zx_set(out, k, zx_get(first, k));
    }
  }
  keys = zxv_keys(second);
  for (size_t i = 0; i < zx_length(keys); i++) {
    Value k = zx_get(keys, i), v = zx_get(second, k);
    if (!py_absent(v)) {
      zx_set(out, k, v);
    }
  }
  return out;
}

static Value form(Value data) {
  if (py_absent(data)) {
    return zx("");
  }
  if (zxv_is_string(data) || py_is_bytes(data)) {
    return text_of(data);
  }
  Value entries = zxv_is_array(data) ? data : py_map_entries(data), pairs = zx_array();
  for (size_t i = 0; i < zx_length(entries); i++) {
    Value pair = zx_get(entries, i), v = zx_get(pair, 1);
    if (!py_absent(v)) {
      if (zxv_is_array(v)) {
        for (size_t j = 0; j < zx_length(v); j++) {
          Value item = zx_get(v, j);
          if (!py_absent(item)) {
            zxv_append(pairs, zx_list(zx_get(pair, 0), item));
          }
        }
      } else {
        zxv_append(pairs, pair);
      }
    }
  }
  return zx_call(urlencode, pairs, zx_bool(1));
}

static Value default_hooks(Value ctx, Value args) {
  (void)ctx;
  (void)args;
  return zx_props("response", zx_array());
}

static Value hook_change(Value ctx, Value args) {
  Value hooks = zx_get(zx_get(ctx, 0), "hooks"), event = zx_get(args, 0),
        fn = zx_get(args, 1), list = zx_get(hooks, event);
  if (py_absent(list)) {
    py_throw("ValueError", "Unsupported event specified");
  }
  if (zx_truth(zx_get(ctx, 1))) {
    double i = zxv_index(list, fn, 0);
    if (i < 0) {
      return zx_bool(0);
    }
    zxv_splice(list, i, 1, zx_undefined());
    return zx_bool(1);
  }
  if (zx_equal(zxv_typeof(fn), "function")) {
    zxv_append(list, fn);
  } else if (!py_absent(fn)) {
    for (size_t i = 0; i < zx_length(fn); i++) {
      Value f = zx_get(fn, i);
      if (zx_equal(zxv_typeof(f), "function")) {
        zxv_append(list, f);
      }
    }
  }
  return zx_null();
}

static void init_hooks(Value obj, Value hooks) {
  zx_set(obj, "hooks", default_hooks(zx_null(), zx_null()));
  zx_set(obj, "register_hook", zxv_bind(hook_change, zx_list(obj, 0)));
  zx_set(obj, "deregister_hook", zxv_bind(hook_change, zx_list(obj, 1)));
  if (!py_absent(hooks)) {
    zx_method(obj, "register_hook", "response", zx_get(mapping(hooks, 0), "response"));
  }
}

static Value prepare_url(Value p, Value args) {
  Value url = py_lstrip(text_of(zx_get(args, 0))), u = zx_call(split_url, url);
  Value scheme = lower(zx_get(u, 0)), host = zx_get(u, 1), path = zx_get(u, 2),
        query = zx_get(u, 3), frag = zx_get(u, 4);
  if (!zx_length(scheme)) {
    py_throw("MissingSchema", "No scheme supplied");
  }
  if (zx_equal(scheme, "http") || zx_equal(scheme, "https")) {
    if (!zx_length(host)) {
      py_throw("InvalidURL", "No host supplied");
    }
    /* Userinfo is case sensitive; only the hostname is normalized. */
    double at = zxv_find_last(host, zx("@"), INFINITY);
    host = at < 0 ? lower(host)
                  : zx_join(zxv_units(host, 0, at + 1),
                            lower(zxv_units_after(host, at + 1)));
    if (!zx_length(path)) {
      path = zx("/");
    }
    Value params = form(zx_get(args, 1));
    if (zx_length(params)) {
      query = zx_join(query, zx_length(query) ? "&" : "", params);
    }
    url = zx_call(quote_url,
                  zx_join(scheme, "://", host, path, zx_length(query) ? "?" : "", query,
                          zx_length(frag) ? "#" : "", frag),
                  "!#$%&'()*+,/:;=?@[]~");
    u = zx_call(split_url, url);
    path = zx_get(u, 2);
    query = zx_get(u, 3);
  }
  zx_set(p, "url", url);
  zx_set(p, "path_url",
         zx_join(zx_length(path) ? path : zx("/"), zx_length(query) ? "?" : "", query));
  return zx_null();
}

static Value prepare_method(Value p, Value args) {
  Value m = zx_get(args, 0);
  zx_set(p, "method", py_absent(m) ? zx_null() : upper(m));
  return zx_null();
}

static Value prepare_headers(Value p, Value args) {
  Value h = mapping(zx_get(args, 0), 1), keys = zxv_keys(h);
  for (size_t i = 0; i < zx_length(keys); i++) {
    Value k = zx_get(keys, i), v = zx_get(h, k);
    if (!zxv_is_string(v) || !zx_length(k) || zxv_find(k, zx(":"), 0) >= 0 ||
        !zx_equal(py_lstrip(v), v) || zxv_find(zx_join(k, v), zx("\n"), 0) >= 0 ||
        zxv_find(zx_join(k, v), zx("\r"), 0) >= 0) {
      py_throw("InvalidHeader", "Invalid HTTP header");
    }
  }
  zx_set(p, "headers", h);
  return zx_null();
}

static Value prepare_content_length(Value p, Value args) {
  Value b = zx_get(args, 0), m = zx_get(p, "method"), h = zx_get(p, "headers");
  if (py_absent(h)) {
    h = mapping(zx_null(), 1);
    zx_set(p, "headers", h);
  }
  if (!py_absent(b)) {
    Value len = py_is_bytes(b) ? zx(zx_length(b)) : zx_call(byte_count, b);
    if (zx_truth(len)) {
      zx_set(h, "Content-Length", zx_text(len));
    }
  } else if (!zx_equal(m, "GET") && !zx_equal(m, "HEAD") &&
             py_absent(lookup(h, zx("Content-Length"), 1))) {
    zx_set(h, "Content-Length", "0");
  }
  return zx_null();
}

/* Match the Requests JSON wire representation, including separators, ASCII
 * escaping and rejection of non-finite numbers. Maps and records share it. */
static Value json_body(Value v, Value ancestors) {
  if (zxv_is_string(v)) {
    return zx_call(quote_json, v);
  }
  if (zxv_is_number(v) && !isfinite(zx_number(v))) {
    py_throw("InvalidJSONError", "Out of range float values are not JSON compliant");
  }
  if (zx_equal(v, zx_null()) || zxv_is_number(v) ||
      zx_equal(zxv_typeof(v), "boolean")) {
    return zxv_json_stringify(v);
  }
  if (!zx_equal(zxv_typeof(v), "object") || py_is_bytes(v)) {
    py_throw("TypeError", "Object is not JSON serializable");
  }
  if (zxv_index(ancestors, v, 0) >= 0) {
    py_throw("InvalidJSONError", "Circular reference detected");
  }
  zxv_append(ancestors, v);
  int array = zxv_is_array(v);
  Value items = array ? v : py_map_entries(v), parts = zx_array();
  for (size_t i = 0; i < zx_length(items); i++) {
    Value item = zx_get(items, i);
    Value encoded = json_body(array ? item : zx_get(item, 1), ancestors);
    if (!array) {
      encoded = zx_join(zx_call(quote_json, zx_text(zx_get(item, 0))), ": ", encoded);
    }
    zxv_append(parts, encoded);
  }
  py_list_pop(ancestors);
  return zx_join(array ? "[" : "{", py_join(zx(", "), parts), array ? "]" : "}");
}

#include "multipart.h"

static Value prepare_body(Value p, Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  Value data = py_arg(args, n, 0, kw, "data", zx_null()),
        files = py_arg(args, n, 1, kw, "files", zx_null()),
        json = py_arg(args, n, 2, kw, "json", zx_null()), body = zx_null(),
        type = zx_null();
  int has_files = !py_absent(files) &&
                  zx_length(zxv_is_array(files) ? files : py_map_entries(files));
  int has_data = !py_absent(data) && zx_truth(data) &&
                 (!(zxv_is_string(data) || py_is_bytes(data) || zxv_is_array(data)) ||
                  zx_length(data));
  if (has_files) {
    body = multipart_body(data, files, &type);
  } else if (has_data && (zxv_is_string(data) || py_is_bytes(data))) {
    body = data;
  } else if (has_data) {
    body = form(data);
    type = zx("application/x-www-form-urlencoded");
  }
  if (!has_data && !has_files && !py_absent(json)) {
    body = bytes_of(json_body(json, zx_array()));
    type = zx("application/json");
  }
  zx_set(p, "body", body);
  prepare_content_length(p, zx_list(body));
  Value h = zx_get(p, "headers");
  if (!py_absent(type) && py_absent(lookup(h, zx("Content-Type"), 1))) {
    zx_set(h, "Content-Type", type);
  }
  return zx_null();
}

static Value basic_auth(Value ctx, Value args) {
  Value p = zx_get(args, 0), s = zx_join(zx_get(ctx, 0), ":", zx_get(ctx, 1));
  size_t n = zx_length(s);
  char *buf = malloc(4 * ((n + 2) / 3) + 1);
  if (!buf) {
    py_throw("MemoryError", "basic auth");
  }
  size_t out = 0;
  for (size_t i = 0; i < n; i += 3) {
    unsigned a = zx_char_code(s, i), b = i + 1 < n ? zx_char_code(s, i + 1) : 0,
             c = i + 2 < n ? zx_char_code(s, i + 2) : 0;
    if ((a | b | c) > 255) {
      free(buf);
      py_throw("UnicodeEncodeError", "Basic credentials require Latin-1");
    }
    out += zx_base64url_encode_group(a, b, c, n - i < 3 ? n - i : 3, buf + out);
  }
  for (size_t i = 0; i < out; i++) {
    if (buf[i] == '-') {
      buf[i] = '+';
    } else if (buf[i] == '_') {
      buf[i] = '/';
    }
  }
  while (out % 4) {
    buf[out++] = '=';
  }
  buf[out] = 0;
  zx_set(zx_get(p, "headers"), "Authorization", zx_join("Basic ", zx(buf)));
  free(buf);
  return p;
}

static Value auth_ctor(Value ctx, Value args) {
  (void)ctx;
  return zxv_bind(basic_auth, args);
}

static Value prepare_auth(Value p, Value args) {
  Value a = zx_get(args, 0);
  if (!py_absent(a)) {
    if (zx_equal(zxv_typeof(a), "function")) {
      zx_call(a, p);
    } else {
      basic_auth(a, zx_list(p));
    }
    prepare_content_length(p, zx_list(zx_get(p, "body")));
  }
  return zx_null();
}

static Value prepare_cookies(Value p, Value args) {
  Value cookies = mapping(zx_get(args, 0), 0), names = zxv_keys(cookies),
        parts = zx_array();
  zx_set(p, "_cookies", cookies);
  for (size_t i = 0; i < zx_length(names); i++) {
    Value k = zx_get(names, i), v = zx_get(cookies, k);
    /* http.cookiejar writes a cookie without a value as its bare name and
     * accepts only text otherwise. */
    if (py_absent(v)) {
      zxv_append(parts, k);
    } else if (zxv_is_string(v)) {
      zxv_append(parts, zx_join(k, "=", v));
    } else {
      py_throw_val("TypeError", zx_join("expected string or bytes-like object, got '",
                                        py_type_name(v), "'"));
    }
  }
  if (zx_length(parts) && py_absent(lookup(zx_get(p, "headers"), zx("Cookie"), 1))) {
    zx_set(zx_get(p, "headers"), "Cookie", py_join(zx("; "), parts));
  }
  return zx_null();
}

static Value prepare_hooks(Value p, Value args) {
  Value hooks = zx_get(args, 0);
  if (!py_absent(hooks)) {
    zx_method(p, "register_hook", "response", zx_get(mapping(hooks, 0), "response"));
  }
  return zx_null();
}

static Value new_prepared(void);

static Value copy_request(Value p, Value args) {
  (void)args;
  Value out = new_prepared();
  zx_set(out, "method", zx_get(p, "method"));
  zx_set(out, "url", zx_get(p, "url"));
  zx_set(out, "path_url", zx_get(p, "path_url"));
  zx_set(out, "headers", mapping(zx_get(p, "headers"), 1));
  zx_set(out, "body", zx_get(p, "body"));
  zx_set(out, "_cookies", mapping(zx_get(p, "_cookies"), 0));
  zx_set(out, "hooks", zx_get(p, "hooks"));
  return out;
}

static Value build(Value p, Value r) {
  prepare_method(p, zx_list(zx_get(r, "method")));
  prepare_url(p, zx_list(zx_get(r, "url"), zx_get(r, "params")));
  prepare_headers(p, zx_list(zx_get(r, "headers")));
  prepare_cookies(p, zx_list(zx_get(r, "cookies")));
  prepare_body(p, zx_list(zx_get(r, "data"), zx_get(r, "files"), zx_get(r, "json")));
  prepare_auth(p, zx_list(zx_get(r, "auth")));
  prepare_hooks(p, zx_list(zx_get(r, "hooks")));
  return p;
}

static Value request_values(Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  const char *const names[] = {"method", "url",  "headers", "files", "data",
                               "params", "auth", "cookies", "hooks", "json"};
  if (n > 10) {
    py_throw("TypeError", "too many positional arguments");
  }
  py_validate_keywords(kw, n, names, 10);
  Value r = zx_object();
#define ARG(i, name, def) zx_set(r, #name, py_arg(args, n, i, kw, #name, def))
  ARG(0, method, zx_null());
  ARG(1, url, zx_null());
  ARG(2, headers, zx_object());
  ARG(3, files, zx_array());
  ARG(4, data, zx_array());
  ARG(5, params, zx_object());
  ARG(6, auth, zx_null());
  ARG(7, cookies, zx_null());
  ARG(8, hooks, zx_null());
  ARG(9, json, zx_null());
#undef ARG
  return r;
}

static Value prepare(Value p, Value args) {
  build(p, request_values(args));
  return zx_null();
}

#define BIND(o, k, f) zx_set(o, k, zxv_bind(f, o))

static Value new_prepared(void) {
  Value p = zx_props("method", zx_null(), "url", zx_null(), "headers", zx_null(),
                     "body", zx_null(), "_cookies", zx_null());
  init_hooks(p, zx_null());
  BIND(p, "prepare", prepare);
  BIND(p, "copy", copy_request);
  BIND(p, "prepare_url", prepare_url);
  BIND(p, "prepare_method", prepare_method);
  BIND(p, "prepare_headers", prepare_headers);
  BIND(p, "prepare_auth", prepare_auth);
  BIND(p, "prepare_cookies", prepare_cookies);
  BIND(p, "prepare_hooks", prepare_hooks);
  BIND(p, "prepare_body", prepare_body);
  BIND(p, "prepare_content_length", prepare_content_length);
  return p;
}

static Value prepared_ctor(Value ctx, Value args) {
  (void)ctx;
  (void)args;
  return new_prepared();
}

static Value req_prepare(Value r, Value args) {
  (void)args;
  return build(new_prepared(), r);
}

static Value request_ctor(Value ctx, Value args) {
  (void)ctx;
  Value r = request_values(args);
  init_hooks(r, zx_get(r, "hooks"));
  BIND(r, "prepare", req_prepare);
  return r;
}
