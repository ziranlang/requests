/* Encoding selection belongs to Requests; byte decoding is shared by bytes. */
static Value json_encoding(Value data) {
  size_t len = zx_length(data), sample = len < 4 ? len : 4;
  unsigned a = sample > 0 ? byte_at(data, 0) : 0, b = sample > 1 ? byte_at(data, 1) : 0,
           c = sample > 2 ? byte_at(data, 2) : 0, d = sample > 3 ? byte_at(data, 3) : 0;
  if (sample == 4 && ((a == 255 && b == 254 && c == 0 && d == 0) ||
                      (a == 0 && b == 0 && c == 254 && d == 255))) {
    return zx("utf-32");
  }
  if (sample >= 3 && a == 239 && b == 187 && c == 191) {
    return zx("utf-8-sig");
  }
  if (sample >= 2 && ((a == 255 && b == 254) || (a == 254 && b == 255))) {
    return zx("utf-16");
  }
  int nulls = 0;
  for (size_t i = 0; i < sample; i++) {
    nulls += byte_at(data, i) == 0;
  }
  if (!nulls) {
    return zx("utf-8");
  }
  if (nulls == 2) {
    if (sample >= 3 && a == 0 && c == 0) {
      return zx("utf-16-be");
    }
    if (sample == 4 && b == 0 && d == 0) {
      return zx("utf-16-le");
    }
  }
  if (nulls == 3) {
    if (sample >= 3 && a == 0 && b == 0 && c == 0) {
      return zx("utf-32-be");
    }
    if (sample == 4 && b == 0 && c == 0 && d == 0) {
      return zx("utf-32-le");
    }
  }
  return zx_null();
}

static Value guess_json_utf(Value context, Value args) {
  (void)context;
  return json_encoding(zx_get(args, 0));
}

static Value json_utf8(Value data, Value args) {
  (void)args;
  Value pending = zx_undefined();
  return read_utf8(data, 0, zx_length(data), &pending, 0, 1);
}

static Value resp_json_document(Value self) {
  Value data = zx_get(self, "content");
  if (!zx_truth(zx_get(self, "encoding")) && zx_length(data) > 3) {
    Value codec = json_encoding(data);
    if (zx_equal(codec, "utf-16") || zx_equal(codec, "utf-16-le") ||
        zx_equal(codec, "utf-16-be") || zx_equal(codec, "utf-32") ||
        zx_equal(codec, "utf-32-le") || zx_equal(codec, "utf-32-be")) {
      int width = zx_truth(zx_method(codec, "startsWith", "utf-16")) ? 2 : 4;
      int bom = zx_equal(codec, "utf-16") || zx_equal(codec, "utf-32");
      int little =
          bom ? byte_at(data, 0) == 255 : zx_truth(zx_method(codec, "endsWith", "-le"));
      ZxWideDecoded result = zx_bytes_decode_wide(
          bom ? zx_method(data, "slice", width) : data, width, little);
      if (strcmp(result.code, "ok") == 0) {
        return result.text;
      }
    } else if (!py_absent(codec)) {
      Value bytes = zx_equal(codec, "utf-8-sig") ? zx_method(data, "slice", 3) : data;
      Value result = zxv_protect(zxv_bind(json_utf8, bytes));
      if (zx_truth(zx_get(result, 0))) {
        return zx_get(result, 1);
      }
      Value error = zx_get(result, 1);
      if (!zx_equal(zx_get(error, "code"), "ERR_ENCODING_INVALID_ENCODED_DATA")) {
        zxv_throw(error);
      }
    }
  }
  /* Upstream retries through the response text policy only if detection or
   * Unicode decoding failed, never after a JSON grammar error. */
  return zx_get(self, "text");
}

static void resp_json_error(Value doc, ZxJsonDiagnostic diagnostic) {
  if (diagnostic.code != ZX_JSON_OK) {
    Value error = py_json_diagnostic(doc, diagnostic);
    zxv_throw(exception(zx("JSONDecodeError"),
                        zx_list(zx_get(error, "msg"), doc, zx_get(error, "pos"))));
  }
}

static Value json_callback(Value function, Value arguments) {
  if (zx_equal(zxv_typeof(function), "function")) {
    return zxv_call(function, arguments);
  }
  Value method = zx_get(function, "__call__");
  if (zx_equal(zxv_typeof(method), "function")) {
    return zxv_call(method, arguments);
  }
  py_throw_val("TypeError",
               zx_join("'", py_type_name(function), "' object is not callable"));
  return zx_undefined();
}

static Value json_number(Value kw, Value args) {
  Value raw = zx_get(args, 0);
  int integer = zx_truth(zx_get(args, 1));
  Value callback = opt(kw, integer ? "parse_int" : "parse_float", zx_null());
  if (!py_absent(callback)) {
    return json_callback(callback, zx_list(raw));
  }
  double number = zx_number(raw);
  return zx(integer && number == 0 ? 0 : number);
}

static Value json_constant(Value kw, Value args) {
  Value name = zx_get(args, 0), callback = opt(kw, "parse_constant", zx_null());
  if (!py_absent(callback)) {
    return json_callback(callback, zx_list(name));
  }
  return zx(zx_equal(name, "NaN")        ? NAN
            : zx_equal(name, "Infinity") ? INFINITY
                                         : -INFINITY);
}

static Value json_object(Value kw, Value args) {
  Value pairs = zx_get(args, 0), hook = opt(kw, "object_pairs_hook", zx_null());
  if (!py_absent(hook)) {
    for (size_t i = 0; i < zx_length(pairs); i++) {
      py_tuple_from_array(zx_get(pairs, i));
    }
    return json_callback(hook, zx_list(pairs));
  }
  Value object = zxv_new_map(pairs);
  hook = opt(kw, "object_hook", zx_null());
  return py_absent(hook) ? object : json_callback(hook, zx_list(object));
}

static Value resp_json_decode(Value context, Value args) {
  (void)args;
  Value doc = zx_get(context, 0), kw = zx_get(context, 1);
  if (zx_length(doc) && zx_char_code(doc, 0) == 65279) {
    resp_json_error(doc, zx_json_scan_error(ZX_JSON_VALUE, 0));
  }
  Value cls = opt(kw, "cls", zx_null());
  if (!py_absent(cls)) {
    Value options = zx_object(), keys = zxv_keys(kw);
    for (size_t i = 0; i < zx_length(keys); i++) {
      Value key = zx_get(keys, i);
      if (!zx_equal(key, "cls")) {
        zx_set(options, key, zx_get(kw, key));
      }
    }
    Value decoder = json_callback(cls, zx_list(zx_props("$keywords", options)));
    return json_callback(zx_get(decoder, "decode"), zx_list(doc));
  }
  Value keys = py_absent(kw) ? zx_array() : zxv_keys(kw);
  for (size_t i = 0; i < zx_length(keys); i++) {
    Value key = zx_get(keys, i);
    if (!zx_equal(key, "cls") && !zx_equal(key, "object_hook") &&
        !zx_equal(key, "object_pairs_hook") && !zx_equal(key, "parse_int") &&
        !zx_equal(key, "parse_float") && !zx_equal(key, "parse_constant") &&
        !zx_equal(key, "strict")) {
      py_throw_val("TypeError", zx_join("JSONDecoder.__init__() got an unexpected "
                                        "keyword argument '",
                                        key, "'"));
    }
  }
  Value numeric = zx_object();
  const char *names[] = {"parse_float", "parse_int", "parse_constant"};
  for (int i = 0; i < 3; i++) {
    Value callback = opt(kw, names[i], zx_null());
    zx_set(numeric, names[i], py_truth(callback) ? callback : zx_null());
  }
  ZxJsonReadOptions options = zx_json_read_defaults();
  options.allow_controls =
      !py_truth(zx_truth(zx_method(keys, "includes", "strict")) ? zx_get(kw, "strict")
                                                                : zx_bool(1));
  options.on_number = zxv_bind(json_number, numeric);
  options.literal_names = zx_list(zx("NaN"), zx("Infinity"), zx("-Infinity"));
  options.on_literal = zxv_bind(json_constant, numeric);
  if (!py_absent(opt(kw, "object_hook", zx_null())) ||
      !py_absent(opt(kw, "object_pairs_hook", zx_null()))) {
    options.on_object = zxv_bind(json_object, kw);
  }
  ZxJsonRead result = zx_json_read(doc, &options);
  resp_json_error(doc, result.diagnostic);
  return result.value;
}

static Value resp_json(Value self, Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  if (!py_absent(kw) && zx_truth(zx_method(zxv_keys(kw), "includes", "self"))) {
    py_throw("TypeError", "Response.json() got multiple values for argument 'self'");
  }
  if (n) {
    char message[80];
    snprintf(message, sizeof message,
             "Response.json() takes 1 positional argument but %.0f were given",
             (double)n + 1);
    py_throw("TypeError", message);
  }
  Value doc = resp_json_document(self);
  Value result = zxv_protect(zxv_bind(resp_json_decode, zx_list(doc, kw)));
  if (zx_truth(zx_get(result, 0))) {
    return zx_get(result, 1);
  }
  Value error = zx_get(result, 1);
  if (zx_equal(zx_get(error, "kind"), "JSONDecodeError")) {
    zxv_throw(exception(
        zx("JSONDecodeError"),
        zx_list(zx_get(error, "msg"), zx_get(error, "doc"), zx_get(error, "pos"))));
  }
  zxv_throw(error);
  return zx_undefined();
}

static Value resp_raise(Value self, Value args) {
  (void)args;
  Value code = zx_get(self, "status_code");
  if (zx_number(code) >= 400 && zx_number(code) < 600) {
    Value message =
        zx_join(code, zx_number(code) < 500 ? " Client Error: " : " Server Error: ",
                zx_get(self, "reason"), " for url: ", zx_get(self, "url"));
    zxv_throw(zx_props("kind", "HTTPError", "$type",
                       zx_get(request_exception_types, "HTTPError"), "message", message,
                       "response", self, "request", zx_get(self, "request"), "args",
                       py_tuple_from_array(zx_list(message))));
  }
  return zx_null();
}

static Value resp_close(Value self, Value args) {
  (void)args;
  Value raw = zx_get(self, "raw");
  if (!zx_truth(zx_get(self, "_content_consumed"))) {
    Value close = py_absent(raw) ? zx_undefined() : zx_get(raw, "close");
    if (zx_equal(close, zx_undefined())) {
      py_throw_val("AttributeError", zx_join("'", py_type_name(raw),
                                             "' object has no attribute 'close'"));
    }
    json_callback(close, zx_array());
  }
  Value release = py_absent(raw) ? zx_null() : zx_get(raw, "release_conn");
  if (!py_absent(release)) {
    json_callback(release, zx_array());
  }
  return zx_null();
}

/* Requests iterator state owns policy; byte decoding stays in bytes. */
static Value resp_chunk_self(Value self, Value args) {
  (void)args;
  return self;
}

static Value resp_chunk_decode(Value self, Value data, int final) {
  Value codec = zx_get(self, "_encoding");
  if (py_absent(codec)) {
    return data;
  }
  if (zx_equal(codec, "utf-8") || zx_equal(codec, "utf8") || zx_equal(codec, "utf_8")) {
    Value pending = zx_get(self, "_pending");
    Value decoded = read_utf8(data, 0, zx_length(data), &pending, !final, 0);
    zx_set(self, "_pending", pending);
    return decoded;
  }
  if (zx_equal(codec, "latin-1") || zx_equal(codec, "latin1") ||
      zx_equal(codec, "iso-8859-1") || zx_equal(codec, "iso8859-1") ||
      zx_equal(codec, "ascii") || zx_equal(codec, "us-ascii")) {
    double invalid;
    return zx_bytes_decode_single(
        data, zx_equal(codec, "ascii") || zx_equal(codec, "us-ascii"), 1, &invalid);
  }
  py_throw("NotImplementedError", "Response character encoding is unavailable");
  return zx_undefined();
}

static Value resp_chunk_advance(Value self, Value args) {
  (void)args;
  if (zx_truth(zx_get(self, "_done"))) {
    return zx_props("done", zx_bool(1));
  }
  Value response = zx_get(self, "_response");
  for (;;) {
    Value data;
    int final = 0;
    if (zx_truth(zx_get(self, "_cached"))) {
      Value source = zx_get(self, "_data");
      double begin = zx_number(zx_get(self, "_offset")), length = zx_length(source);
      if (begin >= length) {
        final = 1;
        data = zxv_new_bytes(zx(0));
      } else {
        double size = zx_number(zx_get(self, "_size"));
        double end = size <= 0 || size > length - begin ? length : begin + size;
        data = zx_method(source, "slice", begin, end);
        zx_set(self, "_offset", end);
      }
    } else {
      Value raw = zx_get(response, "raw");
      if (!zx_truth(zx_get(self, "_started"))) {
        zx_set(self, "_started", zx_bool(1));
        if (!py_absent(raw) && !py_absent(zx_get(raw, "stream"))) {
          Value stream =
              zx_method(raw, "stream", zx_get(self, "_size"),
                        zx_props("$keywords", zx_props("decode_content", zx_bool(1))));
          if (!py_absent(zx_get(stream, "__iter__"))) {
            stream = zx_method(stream, "__iter__");
          }
          zx_set(self, "_stream", stream);
        }
      }
      Value stream = zx_get(self, "_stream");
      if (!py_absent(stream)) {
        Value step = zx_method(stream, "next");
        final = zx_truth(zx_get(step, "done"));
        data = final ? zxv_new_bytes(zx(0)) : zx_get(step, "value");
      } else {
        if (py_absent(raw) || py_absent(zx_get(raw, "read"))) {
          py_throw("NotImplementedError", "Response stream reader is unavailable");
        }
        data = zx_method(raw, "read", zx_get(self, "_size"));
        final = !zx_truth(data) || !zx_length(data);
      }
      if (final) {
        final = 1;
        data = zxv_new_bytes(zx(0));
        zx_set(response, "_content_consumed", zx_bool(1));
      }
    }
    if (final) {
      zx_set(self, "_done", zx_bool(1));
    }
    Value result = resp_chunk_decode(self, data, final);
    if ((!final && py_absent(zx_get(self, "_encoding"))) || zx_length(result)) {
      return zx_props("done", zx_bool(0), "value", result);
    }
    if (final) {
      return zx_props("done", zx_bool(1));
    }
  }
}

static Value resp_chunk_next(Value self, Value args) {
  (void)args;
  Value result = zxv_protect(zxv_bind(resp_chunk_advance, self));
  if (!zx_truth(zx_get(result, 0))) {
    zx_set(self, "_done", zx_bool(1));
    zxv_throw(zx_get(result, 1));
  }
  return zx_get(result, 1);
}

static Value resp_chunks(Value self, Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  Value size = py_arg(args, n, 0, kw, "chunk_size", zx(1));
  /* Lua nil is undefined at the value boundary. The argument list still
   * distinguishes an explicit None from the omitted chunk-size default. */
  if (zx_equal(zx_get(args, 0), zx_undefined()) &&
      (n > 0 || (py_absent(kw) && zx_length(args) > 0))) {
    size = zx_null();
  }
  int cached = zx_truth(zx_get(self, "_content_consumed"));
  Value data = zx_get(self, "_content");
  if (cached && zx_equal(zxv_typeof(data), "boolean")) {
    py_throw("StreamConsumedError", "");
  }
  if (!py_absent(size) && !zx_equal(zxv_typeof(size), "boolean") &&
      (!zxv_is_number(size) || !isfinite(zx_number(size)) ||
       floor(zx_number(size)) != zx_number(size))) {
    py_throw_val("TypeError",
                 zx_join("chunk_size must be an int, it is instead a <class '",
                         py_type_name(size), "'>."));
  }
  int unicode = zx_truth(py_arg(args, n, 1, kw, "decode_unicode", zx_bool(0)));
  Value codec = zx_get(self, "encoding");
  Value cursor = zx_props("_response", self, "_cached", zx_bool(cached), "_data", data,
                          "_size", size, "_offset", 0, "_done", zx_bool(0), "_encoding",
                          unicode && !py_absent(codec) ? lower(codec) : zx_null(),
                          "_pending", zx_undefined());
  zx_set(cursor, "next", zxv_bind(resp_chunk_next, cursor));
  zx_set(cursor, "__iter__", zxv_bind(resp_chunk_self, cursor));
  return cursor;
}

static Value resp_lines(Value self, Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  Value sep = py_arg(args, n, 2, kw, "delimiter", zx_null()),
        text = zx_get(self, "text"), out = zx_array();
  int unicode = zx_truth(py_arg(args, n, 1, kw, "decode_unicode", zx_bool(0))) &&
                !py_absent(zx_get(self, "encoding"));
  if (!zx_length(text)) {
    return out;
  }
  if (py_absent(sep)) {
    text =
        zx_method(zx_method(zx_method(zx_method(text, "split", "\r\n"), "join", "\n"),
                            "split", "\r"),
                  "join", "\n");
  }
  Value lines = zx_method(text, "split", py_absent(sep) ? zx("\n") : text_of(sep));
  size_t len = zx_length(lines);
  if (py_absent(sep) && len && zx_equal(zx_get(lines, len - 1), "")) {
    len--;
  }
  for (size_t i = 0; i < len; i++) {
    Value line = zx_get(lines, i);
    zx_method(out, "push", unicode ? line : bytes_of(line));
  }
  return out;
}

static Value parse_links(Value header) {
  Value out = zx_object();
  if (py_absent(header)) {
    return out;
  }
  Value links = zx_method(header, "split", ",");
  for (size_t i = 0; i < zx_length(links); i++) {
    Value fields = zx_method(zx_get(links, i), "split", ";"),
          url = zx_method(zx_get(fields, 0), "trim");
    if (zx_truth(zx_method(url, "startsWith", "<")) &&
        zx_truth(zx_method(url, "endsWith", ">"))) {
      url = zx_method(url, "slice", 1, -1);
    }
    Value link = zx_props("url", url);
    for (size_t j = 1; j < zx_length(fields); j++) {
      Value part = zx_method(zx_get(fields, j), "trim"),
            at = zx_method(part, "indexOf", "=");
      if (zx_number(at) < 1) {
        continue;
      }
      Value val = zx_method(zx_method(part, "slice", zx_number(at) + 1), "trim");
      if (zx_truth(zx_method(val, "startsWith", "\"")) &&
          zx_truth(zx_method(val, "endsWith", "\""))) {
        val = zx_method(val, "slice", 1, -1);
      }
      zx_set(link, zx_method(part, "slice", 0, at), val);
    }
    zx_set(out, opt(link, "rel", url), link);
  }
  return out;
}

static Value reason_for(int status) {
  switch (status) {
  case 200:
    return zx("OK");
  case 201:
    return zx("Created");
  case 202:
    return zx("Accepted");
  case 204:
    return zx("No Content");
  case 301:
    return zx("Moved Permanently");
  case 302:
    return zx("Found");
  case 303:
    return zx("See Other");
  case 304:
    return zx("Not Modified");
  case 307:
    return zx("Temporary Redirect");
  case 308:
    return zx("Permanent Redirect");
  case 400:
    return zx("Bad Request");
  case 401:
    return zx("Unauthorized");
  case 403:
    return zx("Forbidden");
  case 404:
    return zx("Not Found");
  case 405:
    return zx("Method Not Allowed");
  case 409:
    return zx("Conflict");
  case 418:
    return zx("I'm a Teapot");
  case 429:
    return zx("Too Many Requests");
  case 500:
    return zx("Internal Server Error");
  case 502:
    return zx("Bad Gateway");
  case 503:
    return zx("Service Unavailable");
  default:
    return zx("");
  }
}

static Value response_property(Value context, Value args) {
  (void)args;
  Value self = zx_get(context, 0);
  int mode = zx_number(zx_get(context, 1));
  if (mode == 5) {
    Value data = zx_get(self, "_content");
    if (zx_equal(data, zx_bool(0))) {
      if (zx_truth(zx_get(self, "_content_consumed"))) {
        py_throw("RuntimeError", "The content for this response was already consumed");
      }
      Value raw = zx_get(self, "raw");
      if (py_absent(raw) || zx_equal(zx_get(self, "status_code"), 0)) {
        data = zx_null();
      } else {
        Value cursor = resp_chunks(self, zx_list(10240)), chunks = zx_array();
        for (;;) {
          Value next = zx_method(cursor, "next");
          if (zx_truth(zx_get(next, "done"))) {
            break;
          }
          zx_method(chunks, "push", zx_get(next, "value"));
        }
        data = zx_call(zx_import("ziran/bytes/buffer.c", "zx_buffer_concat"), chunks);
      }
      zx_set(self, "_content", data);
    }
    zx_set(self, "_content_consumed", zx_bool(1));
    return data;
  }
  if (mode == 4) {
    Value data = zx_get(self, "content");
    if (py_absent(data) || !zx_length(data)) {
      return zx("");
    }
    Value codec = lower(opt(self, "encoding", zx("utf-8")));
    if (zx_equal(codec, "latin-1") || zx_equal(codec, "latin1") ||
        zx_equal(codec, "iso-8859-1") || zx_equal(codec, "iso8859-1") ||
        zx_equal(codec, "ascii") || zx_equal(codec, "us-ascii")) {
      double invalid;
      return zx_bytes_decode_single(
          data, zx_equal(codec, "ascii") || zx_equal(codec, "us-ascii"), 1, &invalid);
    }
    if (!zx_equal(codec, "utf-8") && !zx_equal(codec, "utf8") &&
        !zx_equal(codec, "utf_8")) {
      py_throw("NotImplementedError", "Response character encoding is unavailable");
    }
    Value pending = zx_undefined();
    return read_utf8(data, 0, zx_length(data), &pending, 0, 0);
  }
  if (mode == 3) {
    return parse_links(lookup(zx_get(self, "headers"), zx("link"), 1));
  }
  Value code = zx_get(self, "status_code");
  if (mode == 0 && py_absent(code)) {
    py_throw("TypeError", "status_code is None");
  }
  int status = zx_number(code);
  if (mode == 0) {
    return zx_bool(status < 400 || status >= 600);
  }
  int location = !py_absent(lookup(zx_get(self, "headers"), zx("location"), 1));
  int permanent = status == 301 || status == 308;
  return zx_bool(location && (mode == 2 ? permanent
                                        : (permanent || status == 302 ||
                                           status == 303 || status == 307)));
}

static Value make_response(Value code, Value url, Value headers, Value content,
                           Value reason) {
  Value h = mapping(headers, 1), type = lookup(h, zx("content-type"), 1),
        encoding = zx_null();
  Value data = py_absent(content) ? zx_null() : bytes_of(content);
  if (!py_absent(type)) {
    Value fields = zx_method(type, "split", ";");
    Value mime = lower(zx_get(fields, 0));
    if (zx_equal(mime, "application/json")) {
      encoding = zx("utf-8");
    } else if (zx_truth(zx_method(mime, "startsWith", "text/"))) {
      encoding = zx("ISO-8859-1");
    }
    for (size_t i = 1; i < zx_length(fields); i++) {
      Value param = zx_method(zx_get(fields, i), "trim");
      if (zx_truth(zx_method(lower(param), "startsWith", "charset="))) {
        encoding = zx_method(param, "slice", 8);
      }
    }
  }
  size_t length = py_absent(data) ? 0 : zx_length(data);
  Value apparent = length ? zx("ascii") : zx_null();
  for (size_t i = 0; i < length; i++) {
    if (zx_number(zx_get(data, i)) > 127) {
      apparent = zx("utf-8");
      break;
    }
  }
  Value obj = zx_props("status_code", code, "url", url, "headers", h, "reason", reason,
                       "encoding", encoding, "apparent_encoding", apparent, "_content",
                       py_absent(data) ? zx_bool(0) : data, "_content_consumed",
                       zx_bool(!py_absent(data)));
  const char *properties[] = {"ok",    "is_redirect", "is_permanent_redirect",
                              "links", "text",        "content"};
  for (int i = 0; i < 6; i++) {
    zxv_define_property(obj, zx(properties[i]),
                        zx_props("get", zxv_bind(response_property, zx_list(obj, i)),
                                 "enumerable", zx_bool(1)));
  }
  zx_set(obj, "history", zx_array());
  zx_set(obj, "next", zx_null());
  zx_set(obj, "request", zx_null());
  zx_set(obj, "raw", zx_null());
  zx_set(obj, "cookies", mapping(zx_null(), 0));
  zx_set(obj, "json", zxv_mark_json_function(zxv_bind(resp_json, obj)));
  BIND(obj, "close", resp_close);
  BIND(obj, "raise_for_status", resp_raise);
  BIND(obj, "iter_content", resp_chunks);
  BIND(obj, "iter_lines", resp_lines);
  return obj;
}

static Value response_ctor(Value ctx, Value args) {
  (void)ctx;
  Value kw;
  size_t n = py_split_args(args, &kw);
  Value code = py_arg(args, n, 0, kw, "status_code", zx_null());
  return make_response(
      code, py_arg(args, n, 1, kw, "url", zx_null()),
      py_arg(args, n, 2, kw, "headers", zx_object()),
      py_arg(args, n, 3, kw, "content", zx_null()),
      py_arg(args, n, 4, kw, "reason",
             py_absent(code) ? zx_null() : reason_for(zx_number(code))));
}
