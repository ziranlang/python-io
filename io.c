#include "../python/py_common.h"
#include "../python/py_members.h"
#include "../python/py_case.h"
#include "../python/py_text.h"
#include <zx.h>

/* StringIO cursors count Unicode characters. BytesIO uses the same cursor
 * and overwrite rules with individual bytes instead of characters. */
static Value units(Value value, int binary) {
  if (binary) {
    value = py_contiguous_bytes(value);
    if (!py_is_bytes(value)) {
      py_throw_val("TypeError", zx_join("a bytes-like object is required, not '",
                                        py_type_name(value), "'"));
    }
    return zxv_new_bytes(value);
  }
  if (!zxv_is_string(value)) {
    py_throw_val("TypeError",
                 zx_join("string argument expected, got '", py_type_name(value), "'"));
  }
  return py_string_characters(zxv_to_string(value));
}

static Value buffer(Value self) {
  if (zx_truth(zx_get(self, "closed"))) {
    py_throw("ValueError", zx_truth(zx_get(self, "$binary"))
                               ? "I/O operation on closed file."
                               : "I/O operation on closed file");
  }
  return zx_get(self, "$data");
}

/* Keep a private compact snapshot for binary reads. A write or a writable
 * export needs the growable array shared by all views of this stream. */
static Value mutable_data(Value self, Value data) {
  if (!zxv_is_array(data)) {
    data = py_to_array(data);
    zx_set(self, "$data", data);
  }
  return data;
}

static double offset(Value v) {
  if (!zxv_is_number(v) || zx_number(v) != floor(zx_number(v))) {
    py_throw("TypeError", "an integer is required");
  }
  if (fabs(zx_number(v)) > 9007199254740991.0) {
    py_throw("OverflowError", "offset too large");
  }
  return zx_number(v);
}

static Value tell(Value self, Value args) {
  (void)args;
  buffer(self);
  return zx_get(self, "$pos");
}

static Value seek(Value self, Value args) {
  Value data = buffer(self);
  double delta = offset(zx_get(args, 0));
  double mode = zx_length(args) > 1 ? offset(zx_get(args, 1)) : 0;
  if (mode < 0 || mode > 2) {
    py_throw("ValueError", "invalid whence");
  }
  if (!mode && delta < 0) {
    py_throw("ValueError", "negative seek position");
  }
  if (mode && delta && !zx_truth(zx_get(self, "$binary"))) {
    py_throw("OSError", "nonzero relative seek on text stream");
  }
  double pos = delta + (mode == 2   ? zx_length(data)
                        : mode == 1 ? zx_number(zx_get(self, "$pos"))
                                    : 0);
  if (pos < 0) {
    pos = 0;
  }
  if (pos > 9007199254740991.0) {
    py_throw("OverflowError", "position too large");
  }
  zx_set(self, "$pos", pos);
  return zx(pos);
}

static Value value_of(Value self, Value data) {
  return zx_truth(zx_get(self, "$binary")) ? zxv_new_bytes(data)
                                           : py_join(zx(""), data);
}

static Value getvalue(Value self, Value args) {
  (void)args;
  return value_of(self, buffer(self));
}

static Value read_part(Value self, Value args, int line) {
  Value data = buffer(self);
  Value size = zx_get(args, 0);
  double count = py_absent(size) ? -1 : offset(size);
  double pos = zx_number(zx_get(self, "$pos"));
  double end = zx_length(data);
  if (count >= 0 && pos + count < end) {
    end = pos + count;
  }
  if (line) {
    Value newline = zx_truth(zx_get(self, "$binary")) ? zx(10) : zx("\n");
    for (double i = pos; i < end; i++) {
      if (zx_equal(zx_get(data, i), newline)) {
        end = i + 1;
        break;
      }
    }
  }
  if (end <= pos) {
    return value_of(self, zx_array());
  }
  zx_set(self, "$pos", end);
  if (!zxv_is_array(data)) {
    return zx_method(data, "slice", pos, end);
  }
  return value_of(self, zxv_range(data, pos, end - pos));
}

static Value read_stream(Value self, Value args) {
  return read_part(self, args, 0);
}

static Value readline_stream(Value self, Value args) {
  return read_part(self, args, 1);
}

/* All the views of a BytesIO share an exporter. Slicing or making another
 * view keeps its storage pinned even after the first view is released. */
static Value getbuffer(Value self, Value args) {
  if (zx_length(args)) {
    py_throw("TypeError", "getbuffer() takes no arguments");
  }
  Value data = mutable_data(self, buffer(self)), owner = zx_get(self, "$exporter");
  if (py_absent(owner)) {
    owner = zx_props("$buffer", zx_bool(1), "$exports", 0);
    zx_set(self, "$exporter", owner);
  }
  zx_set(owner, "$data", data);
  zx_set(owner, "$count", zx_length(data));
  return zxv_call1(zxv_import("ziran/python/buffers.c", "memoryview"), owner);
}

static void check_exports(Value self) {
  Value owner = zx_get(self, "$exporter");
  if (!py_absent(owner) && zx_truth(zx_get(owner, "$exports"))) {
    py_throw("BufferError", "Existing exports of data: object cannot be re-sized");
  }
}

static void one_argument(Value self, Value method, Value args) {
  if (zx_length(args) != 1) {
    py_throw_val("TypeError", zx_join(zx_get(zx_get(self, "$type"), "__name__"), ".",
                                      method, "() takes exactly one argument (",
                                      zx_text(zx(zx_length(args))), " given)"));
  }
}

static Value read1(Value self, Value args) {
  if (zx_length(args) > 1) {
    py_throw_val("TypeError", zx_join("read1 expected at most 1 argument, got ",
                                      zx_text(zx(zx_length(args)))));
  }
  return read_part(self, args, 0);
}

static Value writable_buffer(Value self, Value method, Value args) {
  one_argument(self, method, args);
  Value dest = zx_get(args, 0);
  py_check_readinto(dest, method, 0);
  return dest;
}

static Value readinto(Value context, Value args) {
  Value self = zx_get(context, 0), method = zx_get(context, 1);
  Value dest = writable_buffer(self, method, args);
  Value data = buffer(self), out = zx_get(dest, "$data");
  double pos = zx_number(zx_get(self, "$pos"));
  int start = zx_number(zx_get(dest, "$start")),
      count = zx_number(zx_get(dest, "$count"));
  if (zx_equal(out, data)) {
    data = py_to_array(data);
  }
  int copied = 0;
  while (copied < count && pos + copied < zx_length(data)) {
    zx_set(out, start + copied, zx_get(data, pos + copied));
    copied++;
  }
  zx_set(self, "$pos", pos + copied);
  return zx(copied);
}

static Value write_stream(Value self, Value args) {
  Value data = buffer(self);
  check_exports(self);
  int binary = zx_truth(zx_get(self, "$binary"));
  Value input = units(zx_get(args, 0), binary);
  double pos = zx_number(zx_get(self, "$pos"));
  if (!zx_length(input)) {
    return zx(0);
  }
  if (pos + zx_length(input) > 2147483647) {
    py_throw("OverflowError", "stream is too large");
  }
  data = mutable_data(self, data);
  Value zero = binary ? zx(0) : zxv_char(0);
  for (double i = zx_length(data); i < pos; i++) {
    zx_set(data, i, zero);
  }
  for (int i = 0; i < zx_length(input); i++) {
    zx_set(data, pos + i, zx_get(input, i));
  }
  zx_set(self, "$pos", pos + zx_length(input));
  return zx(zx_length(input));
}

static void write_line(Value self, Value line, int bytes_io) {
  /* BytesIO writes directly to storage. IOBase calls the public write hook. */
  if (bytes_io) {
    write_stream(self, zx_list(line));
    return;
  }
  if (py_absent(zx_get(self, "write"))) {
    py_throw("AttributeError", "'IOBase' object has no attribute 'write'");
  }
  zx_method(self, "write", line);
}

static Value write_lines(Value self, Value args, int bytes_io) {
  one_argument(self, zx("writelines"), args);
  buffer(self);
  Value items = zx_get(args, 0);
  if (!py_absent(items) &&
      zx_equal(zxv_typeof(zx_get(items, "__iter__")), "function")) {
    items = zxv_method0(items, "__iter__");
  }
  if (!py_absent(items) && zx_equal(zxv_typeof(zx_get(items, "next")), "function")) {
    for (;;) {
      Value step = zxv_method0(items, "next");
      if (zx_truth(zx_get(step, "done"))) {
        return zx_null();
      }
      write_line(self, zx_get(step, "value"), bytes_io);
    }
  }
  Value lines = py_to_array(items);
  for (int i = 0; i < zx_length(lines); i++) {
    write_line(self, zx_get(lines, i), bytes_io);
  }
  return zx_null();
}

static Value writelines(Value self, Value args) {
  return write_lines(self, args, 0);
}

static Value bytes_writelines(Value self, Value args) {
  return write_lines(self, args, 1);
}

static Value truncate_stream(Value self, Value args) {
  Value data = buffer(self), size = zx_get(args, 0);
  check_exports(self);
  double n = py_absent(size) ? zx_number(zx_get(self, "$pos")) : offset(size);
  if (n < 0) {
    py_throw("ValueError", "negative size value");
  }
  if (n < zx_length(data)) {
    zx_set(self, "$data",
           zxv_is_array(data) ? zxv_range(data, 0, n) : zx_method(data, "slice", 0, n));
  }
  return zx(n);
}

static Value close_stream(Value self, Value args) {
  (void)args;
  check_exports(self);
  zx_set(self, "$exporter", zx_null());
  zx_set(self, "closed", zx_bool(1));
  zx_set(self, "$data", zx_null());
  return zx_null();
}

static Value enter_stream(Value self, Value args) {
  (void)args;
  buffer(self);
  return self;
}

static Value flush_stream(Value self, Value args) {
  (void)args;
  buffer(self);
  return zx_null();
}

static Value can(Value self, Value args) {
  (void)args;
  buffer(self);
  return zx_bool(1);
}

static Value is_terminal(Value self, Value args) {
  (void)args;
  buffer(self);
  return zx_bool(0);
}

static Value next_line(Value self, Value args) {
  (void)args;
  Value line = read_part(self, zx_array(), 1);
  if (!zx_length(line)) {
    py_throw("StopIteration", "");
  }
  return line;
}

static Value readlines_stream(Value self, Value args) {
  double hint = py_absent(zx_get(args, 0)) ? -1 : offset(zx_get(args, 0)), read = 0;
  Value lines = zx_array();
  while (hint <= 0 || read < hint) {
    Value line = read_part(self, zx_array(), 1);
    if (!zx_length(line)) {
      break;
    }
    read += zx_length(line);
    zx_set(lines, zx_length(lines), line);
  }
  return lines;
}

static Value text_field(Value context, Value args) {
  (void)args;
  buffer(zx_get(context, 0));
  return zx_get(context, 1);
}

static Value unsupported_method(Value context, Value args) {
  if (zx_length(args)) {
    py_throw_val("TypeError", zx_join(zx_get(context, 1), "() takes no arguments"));
  }
  zxv_throw(zx_call(zx_get(context, 0), zx_get(context, 1)));
}

#include "base.h"

/* Class calls like BytesIO.read(stream, n) invoke the descriptor's original
 * implementation, even if the instance or a subclass overrides read. */
static Value explicit_stream_method(Value member, Value args) {
  Value self = py_member_receiver(member, args);
  Value inner = zx_get(self, "$inner");
  if (!py_absent(inner)) {
    self = inner;
  }
  Value name = zx_get(member, "__name__");
  Value context = self;
  if (zx_equal(name, "readinto") || zx_equal(name, "readinto1")) {
    context = zx_list(self, name);
  } else if (zx_equal(name, "fileno") || zx_equal(name, "detach")) {
    context = zx_list(zx_get(member, "error"), name);
  }
  return zxv_call2(zx_get(member, "operation"), context,
                   zxv_range(args, 1, zx_length(args) - 1));
}

static void stream_methods(Value self, Value error, int binary, int on_type) {
#define STREAM_METHOD(name, fn, context)                                               \
  do {                                                                                 \
    if (on_type) {                                                                     \
      Value member = zx_props("__objclass__", self, "__name__", name, "operation",     \
                              zxv_callback(fn), "error", error);                       \
      zx_set(self, name, zxv_bind(explicit_stream_method, member));                    \
    } else {                                                                           \
      zx_set(self, name, zxv_bind(fn, context));                                       \
    }                                                                                  \
  } while (0)
  STREAM_METHOD("getvalue", getvalue, self);
  STREAM_METHOD("read", read_stream, self);
  STREAM_METHOD("readline", readline_stream, self);
  STREAM_METHOD("write", write_stream, self);
  STREAM_METHOD("fileno", unsupported_method, zx_list(error, "fileno"));
  STREAM_METHOD("detach", unsupported_method, zx_list(error, "detach"));
  if (binary) {
    STREAM_METHOD("writelines", bytes_writelines, self);
    STREAM_METHOD("getbuffer", getbuffer, self);
    STREAM_METHOD("read1", read1, self);
    STREAM_METHOD("readinto", readinto, zx_list(self, "readinto"));
    STREAM_METHOD("readinto1", readinto, zx_list(self, "readinto1"));
  } else {
    STREAM_METHOD("writelines", writelines, self);
  }
  STREAM_METHOD("seek", seek, self);
  STREAM_METHOD("flush", flush_stream, self);
  STREAM_METHOD("readlines", readlines_stream, self);
  STREAM_METHOD("readable", can, self);
  STREAM_METHOD("writable", can, self);
  STREAM_METHOD("seekable", can, self);
  STREAM_METHOD("isatty", is_terminal, self);
  STREAM_METHOD("__iter__", enter_stream, self);
  STREAM_METHOD("__next__", next_line, self);
  STREAM_METHOD("tell", tell, self);
  STREAM_METHOD("truncate", truncate_stream, self);
  STREAM_METHOD("close", close_stream, self);
  STREAM_METHOD("__enter__", enter_stream, self);
  STREAM_METHOD("__exit__", base_exit, self);
#undef STREAM_METHOD
}

static Value stream(Value context, Value args) {
  Value binary = zx_get(context, 0), error = zx_get(context, 1);
  Value kw;
  size_t n = py_split_args(args, &kw);
  Value initial = py_arg(
      args, n, 0, kw, zx_truth(binary) ? "initial_bytes" : "initial_value", zx_null());
  if (n > 1 || (!py_absent(kw) && !py_absent(zx_get(kw, "newline")))) {
    py_throw("TypeError", "only default newline handling is supported");
  }
  Value data = py_absent(initial) ? zx_array() : units(initial, zx_truth(binary));
  Value self =
      zx_props("$data", data, "$binary", binary, "$pos", 0, "closed", zx_bool(0));
  zx_set(self, "$type", zx_get(context, 2));
  stream_methods(self, error, zx_truth(binary), 0);
  if (!zx_truth(binary)) {
    zx_set(self, "encoding", zx_null());
    zx_set(self, "errors", zx_null());
    zxv_define_property(
        self, zx("newlines"),
        zx_props("get", zxv_bind(text_field, zx_list(self, zx_null()))));
    zxv_define_property(
        self, zx("line_buffering"),
        zx_props("get", zxv_bind(text_field, zx_list(self, zx_bool(0)))));
  }
  if (zx_truth(binary)) {
    /* Consumers may batch reads only while these methods are unchanged. */
    zx_set(self, "$bufferMethods",
           zx_list(zx_get(self, "readinto"), zx_get(self, "read"), zx_get(self, "seek"),
                   zx_get(self, "tell")));
  }
  return self;
}

static Value open_code(Value unused, Value args) {
  (void)unused;
  if (!zx_length(args)) {
    py_throw("TypeError", "open_code() missing required argument 'path' (pos 1)");
  }
  if (zx_length(args) > 1) {
    py_throw_val("TypeError", zx_join("open_code() takes at most 1 argument (",
                                      zx_text(zx(zx_length(args))), " given)"));
  }
  Value path = zx_get(args, 0);
  if (!zxv_is_string(path)) {
    py_throw_val("TypeError",
                 zx_join("open_code() argument 'path' must be str, not ",
                         py_absent(path) ? zx("None") : py_type_name(path)));
  }
  return zx_call(zxv_import("ziran/python/builtin_io.c", "open"), path, "rb");
}

static Value text_encoding(Value unused, Value args) {
  (void)unused;
  if (!zx_length(args)) {
    py_throw("TypeError", "text_encoding expected at least 1 argument, got 0");
  }
  if (zx_length(args) > 2) {
    py_throw_val("TypeError",
                 zx_join("text_encoding expected at most 2 arguments, got ",
                         zx_text(zx(zx_length(args)))));
  }
  if (zx_length(args) == 2) {
    Value level = zx_get(args, 1);
    if (!py_absent(level) &&
        zx_equal(zxv_typeof(zx_get(level, "__index__")), "function")) {
      level = zx_method(level, "__index__");
    }
    if (py_is_float(level) ||
        (!zxv_is_number(level) && !zx_equal(zxv_typeof(level), "boolean") &&
         !zx_equal(zxv_typeof(level), "bigint"))) {
      py_throw_val("TypeError",
                   zx_join("'", py_type_name(level),
                           "' object cannot be interpreted as an integer"));
    }
    if (zx_equal(zxv_typeof(level), "bigint") || zx_number(level) > 2147483647 ||
        zx_number(level) < -2147483648.0) {
      py_throw("OverflowError", "Python int too large to convert to C int");
    }
  }
  Value encoding = zx_get(args, 0);
  return py_absent(encoding) ? zx("locale") : encoding;
}

#include "buffered.h"
#include "file.h"
#include "newlines.h"
#include "text.h"

static Value stream_type(int binary, Value error, Value base) {
  Value context = zx_list(zx_bool(binary), error);
  Value type = zxv_bind(stream, context);
  zx_set(context, 2, type);
  zx_set(type, "__name__", binary ? "BytesIO" : "StringIO");
  zx_set(type, "__module__", "_io");
  zx_set(type, "__base__", base);
  stream_methods(type, error, binary, 1);
  static const char *const methods[] = {NULL};
  static const char *const fields[] = {"closed", NULL};
  py_class_members(type, methods, fields);
  return type;
}

static void zx_module_init(void) {
  Value types = zxv_import("ziran/python/exceptions.c", "types");
  Value error = zxv_import("ziran/python/builtin_io.c", "_UnsupportedOperation");
  zxv_export("UnsupportedOperation", error);
  zxv_export("BlockingIOError", zx_get(types, "BlockingIOError"));
  zxv_export("DEFAULT_BUFFER_SIZE", zx(8192));
  zxv_export("open_code", zxv_bind(open_code, zx_null()));
  zxv_export("text_encoding", zxv_bind(text_encoding, zx_null()));
  zxv_export("open", zxv_import("ziran/python/builtin_io.c", "open"));
  Value base = base_type("IOBase", zx_null(), error);
  Value buffered = base_type("BufferedIOBase", base, error);
  Value text = base_type("TextIOBase", base, error);
  Value decoder = zx_object(), decoder_type = zxv_bind(newline_decoder, decoder);
  zx_set(decoder, "type", decoder_type);
  zx_set(decoder_type, "__name__", "IncrementalNewlineDecoder");
  zx_set(decoder_type, "__module__", "_io");
  zxv_export("IncrementalNewlineDecoder", decoder_type);
  zxv_export("IOBase", base);
  Value raw = base_type("RawIOBase", base, error);
  zxv_export("RawIOBase", raw);
  zxv_export("FileIO", file_type(raw));
  zxv_export("BufferedIOBase", buffered);
  Value reader = buffered_type("BufferedReader", buffered, error);
  Value writer = buffered_type("BufferedWriter", buffered, error);
  zxv_export("BufferedReader", reader);
  zxv_export("BufferedWriter", writer);
  zxv_export("BufferedRWPair", pair_type(buffered, error, reader, writer));
  zxv_export("BufferedRandom", buffered_type("BufferedRandom", buffered, error));
  zxv_export("TextIOBase", text);
  zxv_export("TextIOWrapper", text_type(text, error));
  zxv_export("StringIO", stream_type(0, error, text));
  zxv_export("BytesIO", stream_type(1, error, buffered));
  zxv_export("SEEK_SET", zx(0));
  zxv_export("SEEK_CUR", zx(1));
  zxv_export("SEEK_END", zx(2));
}
