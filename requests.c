#include <zx.h>
#include "../bytes/ziran_bytes.h"
#include "../bytes/encoding.h"
#include "../bytes/unicode.h"
#include "../json/reader.h"
#include "../python/py_common.h"
#include "../python/py_case.h"
#include "../python/py_text.h"
#include "../python/py_json_error.h"

static Value request_exception_types;
static Value request_logging;
static Value exception(Value kind, Value args);

static void requests_throw_val(const char *kind, Value message) {
  zxv_throw(exception(zx(kind), zx_list(message)));
}

static void requests_throw(const char *kind, const char *message) {
  requests_throw_val(kind, zx(message));
}

#define py_throw requests_throw
#define py_throw_val requests_throw_val
#include "models.h"
#include "response.h"
#include "session.h"
#include "status_codes.h"

static Value add_note(Value self, Value args) {
  Value note = zx_get(args, 0);
  if (zx_length(args) != 1 || !zxv_is_string(note)) {
    py_throw("TypeError", "note must be a str");
  }
  Value notes = zx_get(self, "__notes__");
  if (py_absent(notes)) {
    notes = zx_array();
    zx_set(self, "__notes__", notes);
  }
  if (!zxv_is_array(notes)) {
    py_throw("TypeError", "__notes__ is not a list");
  }
  zxv_append(notes, note);
  return zx_null();
}

static Value with_traceback(Value self, Value args) {
  Value tb = zx_get(args, 0);
  if (zx_length(args) != 1 ||
      (!py_absent(tb) && !zx_equal(zx_get(tb, "kind"), "traceback"))) {
    py_throw("TypeError", "__traceback__ must be a traceback or None");
  }
  zx_set(self, "__traceback__", py_absent(tb) ? zx_null() : tb);
  return self;
}

static Value get_written(Value state, Value args) {
  (void)args;
  Value n = zx_get(state, 0);
  if (py_absent(n) || zx_equal(n, -1)) {
    py_throw("AttributeError", "characters_written");
  }
  return n;
}

static Value set_written(Value state, Value args) {
  Value n = zx_get(args, 0);
  if (!zxv_is_number(n) || py_is_float(n)) {
    py_throw("TypeError", "characters_written must be an integer");
  }
  zx_set(state, 0, n);
  return zx_null();
}

static Value exception(Value kind, Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  Value message = n ? zx_get(args, 0) : zx("");
  Value out = zx_props("kind", kind, "message", message, "args",
                       py_tuple_from_array(zxv_range(args, 0, n)), "$type",
                       zx_get(request_exception_types, kind));
  zx_set(out, "add_note", zxv_bind(add_note, out));
  zx_set(out, "with_traceback", zxv_bind(with_traceback, out));
  zx_set(out, "__traceback__", zx_null());
  if (!zxv_ends_with(kind, zx("Warning")) && !zx_equal(kind, "BaseHTTPError")) {
    Value written = zx_array();
    zxv_define_property(out, zx("characters_written"),
                        zx_props("get", zxv_bind(get_written, written), "set",
                                 zxv_bind(set_written, written)));
    int os_args = n >= 2 && n <= 5 && !zx_equal(kind, "JSONDecodeError");
    int file = os_args && n >= 3 && !py_absent(zx_get(args, 2));
    zx_set(out, "errno", os_args ? message : zx_null());
    zx_set(out, "strerror", os_args ? zx_get(args, 1) : zx_null());
    zx_set(out, "filename", file ? zx_get(args, 2) : zx_null());
    zx_set(out, "filename2", file && n == 5 ? zx_get(args, 4) : zx_null());
    if (file) {
      zx_set(out, "args", py_tuple_from_array(zxv_range(args, 0, 2)));
    }
  }
  Value response = opt(kw, "response", zx_null());
  zx_set(out, "response", response);
  zx_set(out, "request", opt(kw, "request", opt(response, "request", zx_null())));
  if (zx_equal(kind, "JSONDecodeError") && n == 3) {
    Value fields = py_json_error(message, zx_get(args, 1), zx_get(args, 2));
    Value keys = zxv_keys(fields);
    for (size_t i = 0; i < zx_length(keys); i++) {
      Value key = zx_get(keys, i);
      zx_set(out, key, zx_get(fields, key));
    }
  }
  return out;
}

static Value version(Value s, int allow_pair) {
  Value parts = py_split(s, zx("."));
  size_t len = zx_length(parts);
  if (allow_pair && len == 2) {
    zxv_append(parts, zx("0"));
  }
  if (zx_length(parts) < 3 || (allow_pair && len > 3)) {
    py_throw("ValueError", "Invalid version");
  }
  for (int i = 0; i < 3; i++) {
    Value x = zx_get(parts, i);
    if (!zx_length(x)) {
      py_throw("ValueError", "Invalid version");
    }
    int num = 0;
    for (size_t j = 0; j < zx_length(x); j++) {
      int c = zx_char_code(x, j);
      if (c < '0' || c > '9' || num > 10000000) {
        py_throw("ValueError", "Invalid version");
      }
      num = num * 10 + c - '0';
    }
    zx_set(parts, i, num);
  }
  return parts;
}

static Value compatibility(Value ctx, Value args) {
  (void)ctx;
  Value v = version(zx_get(args, 0), 1), c = zx_get(args, 1), cn = zx_get(args, 2);
  int major = zx_number(zx_get(v, 0));
  if (major < 1 || (major == 1 && zx_number(zx_get(v, 1)) < 21)) {
    py_throw("AssertionError", "Unsupported urllib3 version");
  }
  if (zx_truth(c) || zx_truth(cn)) {
    v = version(zx_truth(c) ? c : cn, 0);
    major = zx_number(zx_get(v, 0));
    if (zx_truth(c)
            ? (major < 3 || major >= 6 ||
               (major == 3 && zx_equal(zx_get(v, 1), 0) && zx_number(zx_get(v, 2)) < 2))
            : (major < 2 || major >= 4)) {
      py_throw("AssertionError", "Unsupported charset detector");
    }
  } else {
    zxv_print(zx("RequestsDependencyWarning: Unable to find acceptable character "
                 "detection dependency"));
  }
  return zx_null();
}

static Value certs_where(Value ctx, Value args) {
  (void)args;
  Value path = zx_call(ctx);
  if (py_absent(path)) {
    py_throw("OSError", "The HTTP host has no file-backed CA bundle");
  }
  return path;
}

static Value log_level(Value ctx, Value args) {
  (void)ctx;
  Value level = zx_get(args, 0);
  const char *names[] = {"NOTSET", "DEBUG", "INFO", "WARNING", "ERROR", "CRITICAL"};
  for (int i = 0; i < 6; i++) {
    if (zx_equal(level, i * 10)) {
      return zx(names[i]);
    }
    if (zx_equal(level, names[i])) {
      return zx(i * 10);
    }
  }
  return zx_join("Level ", level);
}

static Value checked_level(Value level) {
  if (zxv_is_string(level)) {
    if (zx_equal(level, "WARN")) {
      return zx(30);
    }
    if (zx_equal(level, "FATAL")) {
      return zx(50);
    }
    Value n = log_level(zx_null(), zx_list(level));
    if (!zxv_is_number(n)) {
      py_throw("ValueError", "Unknown level");
    }
    return n;
  }
  if (!zxv_is_number(level) || py_is_float(level)) {
    py_throw("TypeError", "Level not an integer or a valid string");
  }
  return level;
}

static Value handler_method(Value state, Value args) {
  Value self = zx_get(state, 0), key = zx_get(state, 1), arg = zx_get(args, 0);
  Value filters = zx_get(self, "filters");
  if (zx_equal(key, "setLevel")) {
    zx_set(self, "level", checked_level(arg));
  } else if (zx_equal(key, "get_name")) {
    return zx_get(self, "name");
  } else if (zx_equal(key, "set_name")) {
    zx_set(self, "name", arg);
  } else if (zx_equal(key, "handleError")) {
    if (zx_truth(zx_get(request_logging, "raiseExceptions"))) {
      py_throw("AttributeError", "'NoneType' object has no attribute 'tb_frame'");
    }
  } else if (zx_equal(key, "createLock")) {
    zx_set(self, "lock", zx_null());
  } else if (zx_equal(key, "close")) {
    zx_set(self, "_closed", zx_bool(1));
  } else if (zx_equal(key, "setFormatter")) {
    zx_set(self, "formatter", arg);
  } else if (zx_equal(key, "format")) {
    Value formatter = zx_get(self, "formatter");
    if (!py_absent(formatter)) {
      return zx_method(formatter, "format", arg);
    }
    Value message = zx_method(arg, "getMessage");
    zx_set(arg, "message", message);
    return message;
  } else if (zx_equal(key, "addFilter") || zx_equal(key, "removeFilter")) {
    for (int i = 0; i < zx_length(filters); i++) {
      if (zx_equal(zx_get(filters, i), arg)) {
        if (zx_equal(key, "removeFilter")) {
          zxv_splice(filters, i, 1, zx_undefined());
        }
        return zx_null();
      }
    }
    if (zx_equal(key, "addFilter")) {
      zxv_append(filters, arg);
    }
  } else if (zx_equal(key, "filter")) {
    for (int i = 0; i < zx_length(filters); i++) {
      Value f = zx_get(filters, i);
      Value result = py_absent(zx_get(f, "filter")) ? zx_call(f, arg)
                                                    : zx_method(f, "filter", arg);
      if (!zx_truth(result)) {
        return zx_bool(0);
      }
    }
    return arg;
  }
  /* NullHandler has no output stream or lock. */
  return zx_null();
}

static Value null_handler(Value ctx, Value args) {
  (void)ctx;
  Value kw;
  size_t n = py_split_args(args, &kw);
  Value level = checked_level(py_arg(args, n, 0, kw, "level", zx(0)));
  Value self =
      zx_props("level", level, "filters", zx_array(), "name", zx_null(), "lock",
               zx_null(), "formatter", zx_null(), "_closed", zx_bool(0));
  const char *methods[] = {"acquire",      "addFilter",    "close",       "createLock",
                           "emit",         "filter",       "flush",       "format",
                           "get_name",     "handle",       "handleError", "release",
                           "removeFilter", "setFormatter", "setLevel",    "set_name"};
  for (size_t i = 0; i < sizeof(methods) / sizeof(*methods); i++) {
    zx_set(self, methods[i], zxv_bind(handler_method, zx_list(self, methods[i])));
  }
  return self;
}

static Value warning_message(Value ctx, Value args) {
  (void)ctx;
  return zx_props("message", zx_get(args, 0), "category", zx_get(args, 1), "filename",
                  zx_get(args, 2), "lineno", zx_get(args, 3), "file", zx_get(args, 4),
                  "line", zx_get(args, 5), "source", zx_get(args, 6));
}

static Value parse_url(Value ctx, Value args) {
  (void)ctx;
  Value u = zx_call(split_url, zx_get(args, 0)), path = zx_get(u, 2),
        query = zx_get(u, 3);
  return zx_props(
      "scheme", zx_get(u, 0), "netloc", zx_get(u, 1), "path", path, "query", query,
      "fragment", zx_get(u, 4), "request_uri",
      zx_join(zx_length(path) ? path : zx("/"), zx_length(query) ? "?" : "", query));
}

static void zx_module_init(void) {
  split_url = zx_import("ziran/python-urllib/urllib_parse.c", "urlsplit");
  join_url = zx_import("ziran/python-urllib/urllib_parse.c", "urljoin");
  quote_url = zx_import("ziran/python-urllib/urllib_parse.c", "quote");
  urlencode = zx_import("ziran/python-urllib/urllib_parse.c", "urlencode");
  quote_json = zx_import("ziran/python/json_strings.c", "encode_basestring_ascii");
  encode = zx_import("ziran/text/utf8.c", "encodeUtf8");
  decode = zx_import("ziran/text/utf8.c", "decodeUtf8");
  byte_count = zx_import("ziran/text/utf8.c", "byteLength");
  execute = zx_import("ziran/http/client.c", "http_execute_binary");
  encode_hex = zx_import("ziran/bytes/bytes.c", "zx_bytes_encode_hex");
  decode_hex = zx_import("ziran/bytes/bytes.c", "zx_bytes_decode_hex");
  zxv_export("Request", zxv_bind(request_ctor, zx_null()));
  zxv_export("PreparedRequest", zxv_bind(prepared_ctor, zx_null()));
  zxv_export("Response", zxv_bind(response_ctor, zx_null()));
  zx_value codes = status_codes();
  zxv_export("codes", codes);
  zxv_export("Session", zxv_bind(session_ctor, zx_null()));
  zxv_export("session", zxv_bind(session_ctor, zx_null()));
  Value api = zx_object();
  zx_set(api, "request", zxv_bind(dispatch, zx_list(zx_null(), zx_null())));
  zxv_export("request", zx_get(api, "request"));
  zx_set(api, "get", zxv_bind(dispatch, zx_list(zx_null(), "GET")));
  zxv_export("get", zx_get(api, "get"));
  zx_set(api, "head", zxv_bind(dispatch, zx_list(zx_null(), "HEAD")));
  zxv_export("head", zx_get(api, "head"));
  zx_set(api, "post", zxv_bind(dispatch, zx_list(zx_null(), "POST")));
  zxv_export("post", zx_get(api, "post"));
  zx_set(api, "put", zxv_bind(dispatch, zx_list(zx_null(), "PUT")));
  zxv_export("put", zx_get(api, "put"));
  zx_set(api, "patch", zxv_bind(dispatch, zx_list(zx_null(), "PATCH")));
  zxv_export("patch", zx_get(api, "patch"));
  zx_set(api, "delete", zxv_bind(dispatch, zx_list(zx_null(), "DELETE")));
  zxv_export("delete", zx_get(api, "delete"));
  zx_set(api, "options", zxv_bind(dispatch, zx_list(zx_null(), "OPTIONS")));
  zxv_export("options", zx_get(api, "options"));
  zxv_export("api", api);
  Value exceptions = zx_object();
  request_exception_types = exceptions;
  zx_set(exceptions, "ConnectTimeout", zxv_bind(exception, zx("ConnectTimeout")));
  zxv_export("ConnectTimeout", zx_get(exceptions, "ConnectTimeout"));
  zx_set(exceptions, "ConnectionError", zxv_bind(exception, zx("ConnectionError")));
  zxv_export("ConnectionError", zx_get(exceptions, "ConnectionError"));
  zx_set(exceptions, "DependencyWarning", zxv_bind(exception, zx("DependencyWarning")));
  zxv_export("DependencyWarning", zx_get(exceptions, "DependencyWarning"));
  zx_set(exceptions, "FileModeWarning", zxv_bind(exception, zx("FileModeWarning")));
  zxv_export("FileModeWarning", zx_get(exceptions, "FileModeWarning"));
  zx_set(exceptions, "HTTPError", zxv_bind(exception, zx("HTTPError")));
  zxv_export("HTTPError", zx_get(exceptions, "HTTPError"));
  zx_set(exceptions, "JSONDecodeError", zxv_bind(exception, zx("JSONDecodeError")));
  zxv_export("JSONDecodeError", zx_get(exceptions, "JSONDecodeError"));
  zx_set(exceptions, "ReadTimeout", zxv_bind(exception, zx("ReadTimeout")));
  zxv_export("ReadTimeout", zx_get(exceptions, "ReadTimeout"));
  zx_set(exceptions, "RequestException", zxv_bind(exception, zx("RequestException")));
  zxv_export("RequestException", zx_get(exceptions, "RequestException"));
  zx_set(exceptions, "RequestsDependencyWarning",
         zxv_bind(exception, zx("RequestsDependencyWarning")));
  zxv_export("RequestsDependencyWarning",
             zx_get(exceptions, "RequestsDependencyWarning"));
  zx_set(exceptions, "Timeout", zxv_bind(exception, zx("Timeout")));
  zxv_export("Timeout", zx_get(exceptions, "Timeout"));
  zx_set(exceptions, "TooManyRedirects", zxv_bind(exception, zx("TooManyRedirects")));
  zxv_export("TooManyRedirects", zx_get(exceptions, "TooManyRedirects"));
  zx_set(exceptions, "URLRequired", zxv_bind(exception, zx("URLRequired")));
  zxv_export("URLRequired", zx_get(exceptions, "URLRequired"));
  zx_set(exceptions, "InvalidURL", zxv_bind(exception, zx("InvalidURL")));
  zx_set(exceptions, "InvalidHeader", zxv_bind(exception, zx("InvalidHeader")));
  zx_set(exceptions, "MissingSchema", zxv_bind(exception, zx("MissingSchema")));
  zx_set(exceptions, "InvalidSchema", zxv_bind(exception, zx("InvalidSchema")));
  zx_set(exceptions, "SSLError", zxv_bind(exception, zx("SSLError")));
  zx_set(exceptions, "ProxyError", zxv_bind(exception, zx("ProxyError")));
  const char *extra_exceptions[] = {"InvalidJSONError",      "InvalidProxyURL",
                                    "ChunkedEncodingError",  "ContentDecodingError",
                                    "StreamConsumedError",   "RetryError",
                                    "UnrewindableBodyError", "RequestsWarning"};
  for (size_t i = 0; i < sizeof(extra_exceptions) / sizeof(*extra_exceptions); i++) {
    Value name = zx(extra_exceptions[i]);
    zx_set(exceptions, name, zxv_bind(exception, name));
  }
  Value types = zx_import("ziran/python/exceptions.c", "types");
  Value base_http_error = zxv_bind(exception, zx("BaseHTTPError"));
  zx_set(base_http_error, "kind", "BaseHTTPError");
  zx_set(base_http_error, "__name__", "HTTPError");
  zx_set(base_http_error, "__base__", zx_get(types, "Exception"));
  zx_set(base_http_error, "__bases__",
         py_tuple_from_array(zx_list(zx_get(types, "Exception"))));
  Value names = zxv_keys(exceptions);
  for (size_t i = 0; i < zx_length(names); i++) {
    Value name = zx_get(names, i), cls = zx_get(exceptions, name);
    zx_set(cls, "kind", name);
    zx_set(cls, "__name__", name);
    Value base = zx_get(exceptions, "RequestException"), second = zx_null();
    if (zx_equal(name, "RequestException")) {
      base = zx_get(types, "OSError");
    } else if (zx_equal(name, "ReadTimeout")) {
      base = zx_get(exceptions, "Timeout");
    } else if (zx_equal(name, "ConnectTimeout") || zx_equal(name, "SSLError") ||
               zx_equal(name, "ProxyError")) {
      base = zx_get(exceptions, "ConnectionError");
      if (zx_equal(name, "ConnectTimeout")) {
        second = zx_get(exceptions, "Timeout");
      }
    } else if (zx_equal(name, "JSONDecodeError")) {
      base = zx_get(exceptions, "InvalidJSONError");
      second = zx_get(types, "JSONDecodeError");
    } else if (zx_equal(name, "MissingSchema") || zx_equal(name, "InvalidSchema") ||
               zx_equal(name, "InvalidURL") || zx_equal(name, "InvalidHeader")) {
      second = zx_get(types, "ValueError");
    } else if (zx_equal(name, "InvalidProxyURL")) {
      base = zx_get(exceptions, "InvalidURL");
    } else if (zx_equal(name, "StreamConsumedError")) {
      second = zx_get(types, "TypeError");
    } else if (zx_equal(name, "ContentDecodingError")) {
      second = base_http_error;
    } else if (zx_equal(name, "FileModeWarning")) {
      base = zx_get(exceptions, "RequestsWarning");
      second = zx_get(types, "DeprecationWarning");
    } else if (zx_equal(name, "RequestsDependencyWarning")) {
      base = zx_get(exceptions, "RequestsWarning");
    } else if (zxv_ends_with(name, zx("Warning"))) {
      base = zx_get(types, "Warning");
    }
    zx_set(cls, "__base__", base);
    zx_set(
        cls, "__bases__",
        py_tuple_from_array(py_absent(second) ? zx_list(base) : zx_list(base, second)));
  }
  zx_set(exceptions, "BaseHTTPError", base_http_error);
  zx_set(exceptions, "CompatJSONDecodeError", zx_get(types, "JSONDecodeError"));
  zxv_type_source(
      "export declare const hooks: { default_hooks: (...args: any[]) => any; HOOKS: "
      "string[] };\n"
      "export declare const utils: { default_headers: (...args: any[]) => any; "
      "guess_json_utf: (...args: any[]) => any };\n"
      "export declare const structures: { CaseInsensitiveDict: (...args: any[]) => any "
      "};\n"
      "export declare const cookies: { cookiejar_from_dict: (...args: any[]) => any; "
      "RequestsCookieJar: (...args: any[]) => any };\n"
      "export declare const certs: { where: (...args: any[]) => string };\n"
      "export declare const auth: { HTTPBasicAuth: (...args: any[]) => any };\n"
      "export declare const adapters: { HTTPAdapter: (...args: any[]) => any; "
      "DEFAULT_POOLSIZE: number };\n"
      "export declare const sessions: { Session: (...args: any[]) => any; session: "
      "(...args: any[]) => any };\n"
      "export declare const models: { Request: (...args: any[]) => any; Response: "
      "(...args: any[]) => any; PreparedRequest: (...args: any[]) => any; "
      "DEFAULT_REDIRECT_LIMIT: number };\n"
      "export declare const warnings: { WarningMessage: (...args: any[]) => any };\n"
      "export declare const logging: { getLevelName: (...args: any[]) => any; "
      "NullHandler: (...args: any[]) => any; DEBUG: number; INFO: number; WARNING: "
      "number; ERROR: number; CRITICAL: number; raiseExceptions: boolean };\n");
  zxv_export("exceptions", exceptions);
  zxv_export("check_compatibility", zxv_bind(compatibility, zx_null()));
  zxv_export("NullHandler", zxv_bind(null_handler, zx_null()));
  request_logging =
      zx_props("getLevelName", zxv_bind(log_level, zx_null()), "NullHandler",
               zxv_bind(null_handler, zx_null()), "DEBUG", 10, "INFO", 20, "WARNING",
               30, "ERROR", 40, "CRITICAL", 50, "raiseExceptions", zx_bool(1));
  zxv_export("logging", request_logging);
  zxv_export("warnings",
             zx_props("WarningMessage", zxv_bind(warning_message, zx_null())));
  zxv_export("models", zx_props("Request", zxv_bind(request_ctor, zx_null()),
                                "Response", zxv_bind(response_ctor, zx_null()),
                                "PreparedRequest", zxv_bind(prepared_ctor, zx_null()),
                                "DEFAULT_REDIRECT_LIMIT", 30));
  zxv_export("sessions", zx_props("Session", zxv_bind(session_ctor, zx_null()),
                                  "session", zxv_bind(session_ctor, zx_null())));
  zxv_export("adapters", zx_props("HTTPAdapter", zxv_bind(adapter_ctor, zx_null()),
                                  "DEFAULT_POOLSIZE", 10));
  zxv_export("auth", zx_props("HTTPBasicAuth", zxv_bind(auth_ctor, zx_null())));
  zxv_export("compat", zx_props("urljoin", join_url, "urlsplit", split_url, "urlencode",
                                urlencode, "quote", quote_url));
  zxv_export("certs",
             zx_props("where", zxv_bind(certs_where, zx_import("ziran/http/client.c",
                                                               "http_ca_bundle"))));
  zxv_export("cookies", zx_props("cookiejar_from_dict", zxv_bind(dict_ctor, zx_bool(0)),
                                 "RequestsCookieJar", zxv_bind(dict_ctor, zx_bool(0))));
  zxv_export("structures",
             zx_props("CaseInsensitiveDict", zxv_bind(dict_ctor, zx_bool(1))));
  zxv_export("utils", zx_props("default_headers", zxv_bind(default_headers, zx_null()),
                               "guess_json_utf", zxv_bind(guess_json_utf, zx_null())));
  zxv_export("hooks", zx_props("default_hooks", zxv_bind(default_hooks, zx_null()),
                               "HOOKS", zx_list("response")));
  zxv_export("ssl", zx_props("CERT_NONE", 0, "CERT_OPTIONAL", 1, "CERT_REQUIRED", 2));
  zxv_export("status_codes", zx_props("codes", codes));
  /* Public version constants of the pinned Requests reference environment.
     These describe API compatibility, not host dependencies. */
  Value urllib3 = zx_props("__version__", "2.3.0", "exceptions",
                           zx_props("HTTPError", base_http_error), "util",
                           zx_props("parse_url", zxv_bind(parse_url, zx_null())));
  zxv_export("urllib3", urllib3);
  zxv_export("packages", zx_props("urllib3", urllib3));
  zxv_export("chardet_version", zx("5.2.0"));
  zxv_export("charset_normalizer_version", zx("3.4.2"));
}
