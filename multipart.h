#include "../http/multipart.h"

/* Requests tuple/file normalization stays here. The shared writer only sees
 * UTF-8 header fields and opaque payloads. */
static void multipart_part(ZxMultipart *out, const char *boundary, Value name,
                           Value filename, Value type, Value headers, Value data) {
  char *key = py_cstr(text_of(name), NULL),
       *file = py_absent(filename) ? NULL : py_cstr(text_of(filename), NULL),
       *mime = py_absent(type) ? NULL : py_cstr(text_of(type), NULL);
  zx_multipart_begin(out, boundary, key, file, mime);
  free(key);
  free(file);
  free(mime);
  Value entries = py_absent(headers) ? zx_array() : py_map_entries(headers);
  for (size_t i = 0; i < zx_length(entries); i++) {
    Value pair = zx_get(entries, i), k = zx_get(pair, 0), v = zx_get(pair, 1),
          low = lower(k);
    if (py_absent(v) || zx_equal(low, "content-disposition") ||
        zx_equal(low, "content-type") || zx_equal(low, "content-location")) {
      continue;
    }
    key = py_cstr(k, NULL);
    char *value = py_cstr(text_of(v), NULL);
    zx_multipart_header(out, key, value);
    free(key);
    free(value);
  }
  size_t length;
  void *bytes = py_is_bytes(data) ? (void *)py_bytes_data(data, &length)
                                  : (void *)py_cstr(text_of(data), &length);
  zx_multipart_body(out, bytes, length);
  free(bytes);
}

static Value multipart_body(Value data, Value files, Value *content_type) {
  if (zxv_is_string(data) || py_is_bytes(data)) {
    py_throw("ValueError", "Data must not be a string.");
  }
  Value boundary = zxv_random_id();
  char *token = py_cstr(boundary, NULL);
  ZxMultipart out = {0};
  Value entries = py_absent(data)      ? zx_array()
                  : zxv_is_array(data) ? data
                                       : py_map_entries(data);
  for (size_t i = 0; i < zx_length(entries); i++) {
    Value pair = zx_get(entries, i), name = zx_get(pair, 0), v = zx_get(pair, 1),
          values = zxv_is_array(v) ? v : zx_list(v);
    for (size_t j = 0; j < zx_length(values); j++) {
      Value item = zx_get(values, j);
      if (!py_absent(item)) {
        multipart_part(&out, token, name, zx_null(), zx_null(), zx_null(), item);
      }
    }
  }
  entries = zxv_is_array(files) ? files : py_map_entries(files);
  for (size_t i = 0; i < zx_length(entries); i++) {
    Value pair = zx_get(entries, i), name = zx_get(pair, 0), v = zx_get(pair, 1),
          filename = name, type = zx_null(), headers = zx_null();
    if (zxv_is_array(v)) {
      size_t n = zx_length(v);
      if (n < 2 || n > 4) {
        free(token);
        free(out.data);
        py_throw("ValueError", "File tuple must have 2, 3 or 4 elements");
      }
      filename = zx_get(v, 0);
      type = zx_get(v, 2);
      headers = zx_get(v, 3);
      v = zx_get(v, 1);
    } else if (!py_absent(v) && !py_absent(zx_get(v, "read"))) {
      Value path = zx_get(v, "name");
      if (!py_absent(path)) {
        filename = zx_method(path, "slice",
                             zx_number(zx_method(path, "lastIndexOf", "/")) + 1);
      }
    }
    if (!py_absent(v)) {
      if (!py_absent(zx_get(v, "read"))) {
        v = zx_method(v, "read");
      }
      if (!(py_is_bytes(v) || zxv_is_string(v))) {
        free(token);
        free(out.data);
        py_throw("TypeError", "File content must be bytes or text");
      }
      multipart_part(&out, token, name, filename, type, headers, v);
    }
  }
  zx_multipart_end(&out, token);
  free(token);
  if (out.failed) {
    free(out.data);
    py_throw("MemoryError", "Cannot encode multipart body");
  }
  Value result = py_make_bytes(out.data, out.length);
  free(out.data);
  *content_type = zx_join("multipart/form-data; boundary=", boundary);
  return result;
}
