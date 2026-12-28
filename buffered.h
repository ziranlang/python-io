#ifndef PYTHON_IO_BUFFERED_H
#define PYTHON_IO_BUFFERED_H

/* The logical position precedes any read-ahead and includes pending writes.
 * Reconcile it with the raw stream when changing direction or seeking. */
static Value attached(Value self) {
  Value raw = zx_get(self, "raw");
  if (py_absent(raw)) {
    py_throw("ValueError", "raw stream has been detached");
  }
  return raw;
}

static Value buffered_closed(Value self, Value args) {
  (void)args;
  return zx_get(attached(self), "closed");
}

static Value working_raw(Value self, const char *operation) {
  Value raw = attached(self);
  if (zx_truth(zx_get(raw, "closed"))) {
    py_throw_val("ValueError", zx_join(operation, " of closed file"));
  }
  return raw;
}

static int available(Value self) {
  return (int)zx_length(zx_get(self, "$input")) - (int)zx_number(zx_get(self, "$next"));
}

static void rewind_input(Value self, Value raw) {
  int unread = available(self);
  if (unread) {
    zx_method(raw, "seek", -unread, 1);
  }
  zx_set(self, "$input", zx_array());
  zx_set(self, "$next", 0);
}

static void drain(Value self, Value raw) {
  Value output = zx_get(self, "$output");
  while (zx_length(output)) {
    Value count = zx_method(raw, "write", zxv_new_bytes(output));
    if (py_absent(count)) {
      py_throw("BlockingIOError", "write could not complete without blocking");
    }
    int sent = offset(count);
    if (sent <= 0 || sent > zx_length(output)) {
      py_throw("OSError", "raw write() returned invalid length");
    }
    output = zxv_range(output, sent, zx_length(output) - sent);
    zx_set(self, "$output", output);
  }
}

static Value buffered_flush(Value self, Value args) {
  (void)args;
  Value raw = working_raw(self, "flush");
  if (zx_truth(zx_get(self, "$writing"))) {
    drain(self, raw);
    rewind_input(self, raw);
    return zx_null();
  }
  return zx_method(raw, "flush");
}

static Value buffered_close(Value self, Value args) {
  (void)args;
  Value raw = attached(self);
  if (!zx_truth(zx_get(raw, "closed"))) {
    Value result = zxv_protect(zx_get(self, "flush"));
    Value closed = zx_method(raw, "close");
    if (!zx_truth(zx_get(result, 0))) {
      zxv_throw(zx_get(result, 1));
    }
    return closed;
  }
  return zx_null();
}

static Value buffered_detach(Value self, Value args) {
  (void)args;
  Value raw = attached(self);
  zx_method(self, "flush");
  zx_set(self, "raw", zx_null());
  return raw;
}

static Value buffered_tell(Value self, Value args) {
  (void)args;
  Value raw = working_raw(self, "tell");
  return zx(zx_number(zx_method(raw, "tell")) - available(self) +
            zx_length(zx_get(self, "$output")));
}

static Value buffered_seek(Value self, Value args) {
  Value raw = working_raw(self, "seek");
  double pos = offset(zx_get(args, 0));
  double origin = zx_length(args) > 1 ? offset(zx_get(args, 1)) : 0;
  drain(self, raw);
  if (origin == 1) {
    pos -= available(self);
  }
  Value result = zx_method(raw, "seek", pos, origin);
  zx_set(self, "$input", zx_array());
  zx_set(self, "$next", 0);
  return result;
}

static Value buffered_truncate(Value self, Value args) {
  Value raw = working_raw(self, "truncate");
  buffered_flush(self, zx_array());
  return zxv_call_this(zx_get(raw, "truncate"), raw, args);
}

static Value buffered_write(Value self, Value args) {
  Value raw = working_raw(self, "write");
  Value data = units(zx_get(args, 0), 1);
  rewind_input(self, raw);
  int size = zx_number(zx_get(self, "$size"));
  Value output = zx_get(self, "$output");
  if (zx_length(output) + zx_length(data) > size) {
    drain(self, raw);
    output = zx_get(self, "$output");
  }
  for (int i = 0; i < zx_length(data); i++) {
    zxv_append(output, zx_get(data, i));
  }
  if (zx_length(output) > size) {
    drain(self, raw);
  }
  return zx(zx_length(data));
}

static int refill(Value self, Value raw, double size) {
  Value input = zx_method(raw, "read", size);
  if (py_absent(input)) {
    return -1;
  }
  if (!py_is_bytes(input) || zx_length(input) > size) {
    py_throw("OSError", "raw read() returned invalid data");
  }
  zx_set(self, "$input", py_to_array(input));
  zx_set(self, "$next", 0);
  return zx_length(input);
}

static Value buffered_peek(Value self, Value args) {
  (void)args;
  Value raw = working_raw(self, "peek");
  drain(self, raw);
  if (!available(self)) {
    refill(self, raw, zx_number(zx_get(self, "$size")));
  }
  return zxv_new_bytes(zxv_range(zx_get(self, "$input"),
                                 zx_number(zx_get(self, "$next")), available(self)));
}

static Value buffered_read(Value context, Value args) {
  Value self = zx_get(context, 0);
  int once = zx_number(zx_get(context, 1));
  Value raw = working_raw(self, once ? "read1" : "read");
  double count = py_absent(zx_get(args, 0)) ? -1 : offset(zx_get(args, 0));
  int size = zx_number(zx_get(self, "$size"));
  if (once && count < 0) {
    count = size;
  } else if (count < -1) {
    py_throw("ValueError", "read length must be non-negative or -1");
  }
  Value result = zx_array();
  drain(self, raw);
  while (count < 0 || zx_length(result) < count) {
    if (!available(self)) {
      double left = count - zx_length(result);
      double request = once ? left : left >= size ? left - fmod(left, size) : size;
      /* readinto1 may read ahead, but must issue at most one raw read. */
      if (once == 2 && request < size) {
        request = size;
      }
      int n = refill(self, raw, request);
      if (n < 0 && !once && !zx_length(result)) {
        return zx_null();
      }
      if (n <= 0) {
        break;
      }
    }
    Value bytes = zx_get(self, "$input");
    int pos = zx_number(zx_get(self, "$next"));
    while (pos < zx_length(bytes) && (count < 0 || zx_length(result) < count)) {
      zxv_append(result, zx_get(bytes, pos++));
    }
    zx_set(self, "$next", pos);
    if (once) {
      break;
    }
  }
  return zxv_new_bytes(result);
}

static Value raw_field(Value context, Value args) {
  (void)args;
  Value raw = attached(zx_get(context, 0)), key = zx_get(context, 1);
  Value value = zx_get(raw, key);
  if (zx_equal(value, zx_undefined())) {
    py_throw_val("AttributeError", zx_join("'", py_type_name(raw),
                                           "' object has no attribute '", key, "'"));
  }
  return value;
}

static Value raw_method(Value context, Value args) {
  Value raw = attached(zx_get(context, 0));
  return zxv_call_this(zx_get(raw, zx_get(context, 1)), raw, args);
}

static Value make_buffered(Value context, Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  Value raw = py_require_arg(args, n, 0, kw, "raw");
  double size = offset(py_arg(args, n, 1, kw, "buffer_size", zx(8192)));
  Value type = zx_get(context, "type"), error = zx_get(context, "error");
  int reading = !zx_equal(zx_get(type, "__name__"), "BufferedWriter");
  int writing = !zx_equal(zx_get(type, "__name__"), "BufferedReader");
  if (reading && writing && !zx_truth(zx_method(raw, "seekable"))) {
    zxv_throw(zx_call(error, "File or stream is not seekable."));
  }
  if (reading && !zx_truth(zx_method(raw, "readable"))) {
    zxv_throw(zx_call(error, "File or stream is not readable."));
  }
  if (writing && !zx_truth(zx_method(raw, "writable"))) {
    zxv_throw(zx_call(error, "File or stream is not writable."));
  }
  if (size <= 0) {
    py_throw("ValueError", "buffer size must be strictly positive");
  }
  Value self = zx_props("$type", type, "raw", raw, "$binary", zx_bool(1), "$size", size,
                        "$writing", zx_bool(writing), "$output", zx_array(), "$input",
                        zx_array(), "$next", 0);
  zxv_define_property(self, zx("closed"),
                      zx_props("get", zxv_bind(buffered_closed, self)));
  const char *fields[] = {"name", "mode"};
  for (int i = 0; i < 2; i++) {
    zxv_define_property(self, zx(fields[i]),
                        zx_props("get", zxv_bind(raw_field, zx_list(self, fields[i]))));
  }
  const char *methods[] = {"fileno", "isatty", "seekable", "readable", "writable"};
  for (int i = 0; i < 5; i++) {
    Value method = zxv_bind(raw_method, zx_list(self, methods[i]));
    if ((i == 3 && !reading) || (i == 4 && !writing)) {
      method = zxv_bind(no_capability, self);
    }
    zx_set(self, methods[i], method);
  }
  zx_set(self, "flush", zxv_bind(buffered_flush, self));
  zx_set(self, "close", zxv_bind(buffered_close, self));
  zx_set(self, "__enter__", zxv_bind(enter_stream, self));
  zx_set(self, "__exit__", zxv_bind(buffered_close, self));
  zx_set(self, "detach", zxv_bind(buffered_detach, self));
  zx_set(self, "seek", zxv_bind(buffered_seek, self));
  zx_set(self, "tell", zxv_bind(buffered_tell, self));
  zx_set(self, "readline", zxv_bind(base_readline, self));
  zx_set(self, "readlines", zxv_bind(base_readlines, self));
  zx_set(self, "writelines", zxv_bind(writelines, self));
  zx_set(self, "readinto", zxv_bind(buffered_into, zx_list(self, "readinto")));
  Value single = reading ? zxv_bind(buffered_read, zx_list(self, 2)) : zx_undefined();
  zx_set(self, "readinto1",
         zxv_bind(buffered_into, zx_list(self, "readinto1", single)));
  if (reading) {
    zx_set(self, "read", zxv_bind(buffered_read, zx_list(self, 0)));
    zx_set(self, "read1", zxv_bind(buffered_read, zx_list(self, 1)));
    zx_set(self, "peek", zxv_bind(buffered_peek, self));
  } else {
    zx_set(self, "read", zxv_bind(missing_primitive, zx_list(error, "read")));
    zx_set(self, "read1", zxv_bind(missing_primitive, zx_list(error, "read1")));
  }
  if (writing) {
    zx_set(self, "truncate", zxv_bind(buffered_truncate, self));
    zx_set(self, "write", zxv_bind(buffered_write, self));
  } else {
    zx_set(self, "truncate", zxv_bind(missing_primitive, zx_list(error, "truncate")));
    zx_set(self, "write", zxv_bind(missing_primitive, zx_list(error, "write")));
  }
  return self;
}

static Value buffered_type(const char *name, Value base, Value error) {
  Value context = zx_props("error", error), type = zxv_bind(make_buffered, context);
  zx_set(context, "type", type);
  zx_set(type, "__name__", name);
  zx_set(type, "__module__", "_io");
  zx_set(type, "__base__", base);
  return type;
}

/* A pair has independent cursors. In particular, flushing its writer must
 * never rewind or discard bytes already peeked from its reader. */
static Value pair_closed(Value writer, Value args) {
  (void)args;
  return zx_get(writer, "closed");
}

static Value pair_isatty(Value streams, Value args) {
  (void)args;
  Value tty = zx_method(zx_get(streams, 1), "isatty");
  return zx_truth(tty) ? tty : zx_method(zx_get(streams, 0), "isatty");
}

static Value pair_close(Value streams, Value args) {
  (void)args;
  Value result = zxv_protect(zx_get(zx_get(streams, 1), "close"));
  Value closed = zx_method(zx_get(streams, 0), "close");
  if (!zx_truth(zx_get(result, 0))) {
    zxv_throw(zx_get(result, 1));
  }
  return closed;
}

static Value make_pair(Value context, Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  if (!py_absent(kw) && zx_length(zxv_keys(kw))) {
    py_throw("TypeError", "BufferedRWPair() takes no keyword arguments");
  }
  if (n < 2 || n > 3) {
    py_throw_val("TypeError",
                 zx_join("BufferedRWPair expected ", n < 2 ? "at least 2" : "at most 3",
                         " arguments, got ", zx_text(zx(n))));
  }
  Value size = n == 3 ? zx_get(args, 2) : zx(8192);
  Value reader = zx_call(zx_get(context, "reader"), zx_get(args, 0), size);
  Value writer = zx_call(zx_get(context, "writer"), zx_get(args, 1), size);
  Value streams = zx_list(reader, writer);
  Value self = zx_props("$type", zx_get(context, "type"), "$binary", zx_bool(1));
  zxv_define_property(self, zx("closed"),
                      zx_props("get", zxv_bind(pair_closed, writer)));
  const char *reads[] = {"peek",      "read",     "read1",     "readinto",
                         "readinto1", "readline", "readlines", "readable"};
  const char *writes[] = {"write", "writelines", "writable", "flush"};
  for (size_t i = 0; i < sizeof(reads) / sizeof(reads[0]); i++) {
    zx_set(self, reads[i], zx_get(reader, reads[i]));
  }
  for (size_t i = 0; i < sizeof(writes) / sizeof(writes[0]); i++) {
    zx_set(self, writes[i], zx_get(writer, writes[i]));
  }
  Value error = zx_get(context, "error");
  zx_set(self, "seekable", zxv_bind(no_capability, self));
  zx_set(self, "seek", zxv_bind(missing_primitive, zx_list(error, "seek")));
  zx_set(self, "tell", zxv_bind(base_tell, self));
  zx_set(self, "truncate", zxv_bind(missing_primitive, zx_list(error, "truncate")));
  zx_set(self, "fileno", zxv_bind(unsupported_method, zx_list(error, "fileno")));
  zx_set(self, "detach", zxv_bind(unsupported_method, zx_list(error, "detach")));
  zx_set(self, "isatty", zxv_bind(pair_isatty, streams));
  zx_set(self, "close", zxv_bind(pair_close, streams));
  zx_set(self, "__enter__", zxv_bind(enter_stream, self));
  zx_set(self, "__exit__", zxv_bind(pair_close, streams));
  return self;
}

static Value pair_type(Value base, Value error, Value reader, Value writer) {
  Value context = zx_props("error", error, "reader", reader, "writer", writer);
  Value type = zxv_bind(make_pair, context);
  zx_set(context, "type", type);
  zx_set(type, "__name__", "BufferedRWPair");
  zx_set(type, "__module__", "_io");
  zx_set(type, "__base__", base);
  return type;
}
#endif
