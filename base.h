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
  Value data = zxv_call_this(read, self, zx_list(count));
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

static Value buffered_readinto(Value self, Value args) {
  return buffered_into(zx_list(self, "readinto"), args);
}

static Value buffered_readinto1(Value self, Value args) {
  return buffered_into(zx_list(self, "readinto1"), args);
}

static Value base_exit(Value self, Value args) {
  (void)args;
  zx_method(self, "close");
  return zx_null();
}

/* A Python subclass can wrap the C storage in a distinct instance. Use
 * that instance for hooks such as readinto, flush and close. Python calls
 * pass an explicit receiver through $fn, native consumers pass `this`. */
static Value invoke_stream(Value context, Value args) {
  Value storage = zx_get(context, 0), receiver = zx_get(args, 0);
  Value self = !py_absent(receiver) && zx_equal(zx_get(receiver, "$inner"), storage)
                   ? receiver
                   : storage;
  return zxv_call2(zx_get(context, 1), self, zxv_range(args, 1, zx_length(args) - 1));
}

static void stream_method(Value self, const char *name, Value operation, int length) {
  Value context = zx_list(self, operation);
  Value method = zxv_bind_receiver(invoke_stream, context, zx(name), zx(length));
  zx_set(method, "$fn", zxv_bind(invoke_stream, context));
  zx_set(self, name, method);
}

static Value base_stream(Value context, Value args) {
  (void)args;
  Value type = zx_get(context, "type"), error = zx_get(context, "error");
  Value name = zx_get(type, "__name__");
  int text = zx_equal(name, "TextIOBase"), buffered = zx_equal(name, "BufferedIOBase");
  Value self = zx_props("$type", type, "closed", zx_bool(0), "$binary", zx_bool(1));
  stream_method(self, "close", zxv_callback(base_close), 0);
  stream_method(self, "__enter__", zxv_callback(enter_stream), 0);
  stream_method(self, "__exit__", zxv_callback(base_exit), 3);
  zx_set(self, "flush", zxv_bind(flush_stream, self));
  zx_set(self, "isatty", zxv_bind(is_terminal, self));
  zx_set(self, "readable", zxv_bind(no_capability, self));
  zx_set(self, "writable", zxv_bind(no_capability, self));
  zx_set(self, "seekable", zxv_bind(no_capability, self));
  zx_set(self, "seek", zxv_bind(missing_primitive, zx_list(error, "seek")));
  stream_method(self, "tell", zxv_callback(base_tell), 0);
  zx_set(self, "truncate", zxv_bind(missing_primitive, zx_list(error, "truncate")));
  zx_set(self, "fileno", zxv_bind(unsupported_method, zx_list(error, "fileno")));
  stream_method(self, "readline", zxv_callback(base_readline), 1);
  stream_method(self, "readlines", zxv_callback(base_readlines), 1);
  stream_method(self, "writelines", zxv_callback(writelines), 1);
  if (zx_equal(name, "RawIOBase")) {
    stream_method(self, "read", zxv_callback(raw_read), 1);
    stream_method(self, "readall", zxv_callback(raw_readall), 0);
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
    stream_method(self, "readinto", zxv_callback(buffered_readinto), 1);
    stream_method(self, "readinto1", zxv_callback(buffered_readinto1), 1);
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
