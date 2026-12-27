#ifndef PYTHON_IO_BASE_H
#define PYTHON_IO_BASE_H

/* IOBase supplies operations in terms of the stream's public hooks. An
 * unimplemented primitive has a different failure in each stream family. */
static Value base_close(Value self, Value args) {
  (void)args;
  if (!zx_truth(zx_get(self, "closed"))) {
    zx_method(self, "flush");
    zx_set(self, "closed", zx_bool(1));
  }
  return zx_null();
}

static Value base_tell(Value self, Value args) {
  (void)args;
  return zx_method(self, "seek", 0, 1);
}

static Value no_capability(Value self, Value args) {
  (void)self;
  (void)args;
  return zx_bool(0);
}

static Value missing_primitive(Value context, Value args) {
  Value operation = zx_get(context, 1);
  if (zx_truth(zx_get(context, 2)) && zx_equal(operation, "write") &&
      !zxv_is_string(zx_get(args, 0))) {
    py_throw_val("TypeError", zx_join("write() argument 1 must be str, not ",
                                      py_type_name(zx_get(args, 0))));
  }
  zxv_throw(zx_call(zx_get(context, 0), operation));
}

static Value abstract_raw(Value self, Value args) {
  (void)self;
  (void)args;
  py_throw("NotImplementedError", "");
}

static Value base_readline(Value self, Value args) {
  Value size = zx_get(args, 0), bytes = zx_array();
  double limit = py_absent(size) ? -1 : offset(size);
  while (limit < 0 || zx_length(bytes) < limit) {
    if (py_absent(zx_get(self, "read"))) {
      py_throw("AttributeError", "'IOBase' object has no attribute 'read'");
    }
    Value piece = zx_method(self, "read", 1);
    if (!py_is_bytes(piece)) {
      py_throw_val("OSError",
                   zx_join("read() should have returned a bytes object, not '",
                           py_type_name(piece), "'"));
    }
    if (!zx_length(piece)) {
      break;
    }
    for (int i = 0; i < zx_length(piece); i++) {
      zxv_append(bytes, zx_get(piece, i));
    }
    if (zx_equal(zx_get(piece, zx_length(piece) - 1), 10)) {
      break;
    }
  }
  return zxv_new_bytes(bytes);
}

static Value base_readlines(Value self, Value args) {
  Value hint = zx_get(args, 0), lines = zx_array();
  double limit = py_absent(hint) ? -1 : offset(hint), count = 0;
  while (limit <= 0 || count <= limit) {
    Value line = zx_method(self, "readline");
    if (!zx_length(line)) {
      break;
    }
    zxv_append(lines, line);
    count += zx_length(line);
  }
  return lines;
}

static Value raw_readall(Value self, Value args) {
  (void)args;
  Value bytes = zx_array();
  for (;;) {
    Value chunk = zx_method(self, "read", 8192);
    if (py_absent(chunk) && !zx_length(bytes)) {
      return zx_null();
    }
    if (py_absent(chunk) || !zx_length(chunk)) {
      break;
    }
    if (!py_is_bytes(chunk)) {
      py_throw("TypeError", "read() should return bytes");
    }
    for (int i = 0; i < zx_length(chunk); i++) {
      zxv_append(bytes, zx_get(chunk, i));
    }
  }
  return zxv_new_bytes(bytes);
}

static Value raw_read(Value self, Value args) {
  Value size = zx_get(args, 0);
  double n = py_absent(size) ? -1 : offset(size);
  if (n < 0) {
    return zx_method(self, "readall");
  }
  Value target = zxv_call1(zxv_import("ziran/python/buffers.c", "bytearray"), zx(n));
  Value read = zx_method(self, "readinto", target);
  if (py_absent(read)) {
    return zx_null();
  }
  double count = offset(read);
  if (count < 0 || count > n) {
    py_throw("OSError", "readinto() returned invalid length");
  }
  return zxv_new_bytes(zxv_range(zx_get(target, "$data"), 0, count));
}

static Value buffered_into(Value context, Value args) {
  Value self = zx_get(context, 0), name = zx_get(context, 1);
  Value dest = writable_buffer(self, name, args);
  int count = zx_number(zx_get(dest, "$count"));
  Value read = zx_get(context, 2);
  if (py_absent(read)) {
    read = zx_get(self, zx_equal(name, "readinto1") ? "read1" : "read");
  }
  Value data = zx_call(read, count);
  if (py_absent(data)) {
    return zx_null();
  }
  if (!py_is_bytes(data) || zx_length(data) > count) {
    py_throw("ValueError", "read() returned invalid data");
  }
  Value out = zx_get(dest, "$data");
  int start = zx_number(zx_get(dest, "$start"));
  for (int i = 0; i < zx_length(data); i++) {
    zx_set(out, start + i, zx_get(data, i));
  }
  return zx(zx_length(data));
}

static Value base_stream(Value context, Value args) {
  (void)args;
  Value type = zx_get(context, "type"), error = zx_get(context, "error");
  Value name = zx_get(type, "__name__");
  int text = zx_equal(name, "TextIOBase"), buffered = zx_equal(name, "BufferedIOBase");
  Value self = zx_props("$type", type, "closed", zx_bool(0), "$binary", zx_bool(1));
  zx_set(self, "close", zxv_bind(base_close, self));
  zx_set(self, "__enter__", zxv_bind(enter_stream, self));
  zx_set(self, "__exit__", zxv_bind(base_close, self));
  zx_set(self, "flush", zxv_bind(flush_stream, self));
  zx_set(self, "isatty", zxv_bind(is_terminal, self));
  zx_set(self, "readable", zxv_bind(no_capability, self));
  zx_set(self, "writable", zxv_bind(no_capability, self));
  zx_set(self, "seekable", zxv_bind(no_capability, self));
  zx_set(self, "seek", zxv_bind(missing_primitive, zx_list(error, "seek")));
  zx_set(self, "tell", zxv_bind(base_tell, self));
  zx_set(self, "truncate", zxv_bind(missing_primitive, zx_list(error, "truncate")));
  zx_set(self, "fileno", zxv_bind(unsupported_method, zx_list(error, "fileno")));
  zx_set(self, "readline", zxv_bind(base_readline, self));
  zx_set(self, "readlines", zxv_bind(base_readlines, self));
  zx_set(self, "writelines", zxv_bind(writelines, self));
  if (zx_equal(name, "RawIOBase")) {
    zx_set(self, "read", zxv_bind(raw_read, self));
    zx_set(self, "readall", zxv_bind(raw_readall, self));
    zx_set(self, "readinto", zxv_bind(abstract_raw, self));
    zx_set(self, "write", zxv_bind(abstract_raw, self));
  }
  if (buffered || text) {
    zx_set(self, "detach", zxv_bind(unsupported_method, zx_list(error, "detach")));
    zx_set(self, "read", zxv_bind(missing_primitive, zx_list(error, "read")));
    zx_set(self, "write",
           zxv_bind(missing_primitive, zx_list(error, "write", zx_bool(text))));
  }
  if (buffered) {
    zx_set(self, "read1", zxv_bind(missing_primitive, zx_list(error, "read1")));
    zx_set(self, "readinto", zxv_bind(buffered_into, zx_list(self, "readinto")));
    zx_set(self, "readinto1", zxv_bind(buffered_into, zx_list(self, "readinto1")));
  }
  if (text) {
    zx_set(self, "readline", zxv_bind(missing_primitive, zx_list(error, "readline")));
    zx_set(self, "encoding", zx_null());
    zx_set(self, "errors", zx_null());
    zx_set(self, "newlines", zx_null());
  }
  return self;
}

static Value base_type(const char *name, Value parent, Value error) {
  Value context = zx_props("error", error), type = zxv_bind(base_stream, context);
  zx_set(context, "type", type);
  zx_set(type, "__name__", name);
  zx_set(type, "__module__", "io");
  if (!py_absent(parent)) {
    zx_set(type, "__base__", parent);
  }
  return type;
}
#endif
