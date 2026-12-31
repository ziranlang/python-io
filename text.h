#ifndef PYTHON_IO_TEXT_H
#define PYTHON_IO_TEXT_H

/* Writes queue encoded bytes independently of the binary stream's own
 * buffering. Reading, flushing and changing encodings commit this queue. */
static Value text_buffer(Value self) {
  Value stream = zx_get(self, "buffer");
  if (py_absent(stream)) {
    py_throw("ValueError", "underlying buffer has been detached");
  }
  return stream;
}

static Value text_open(Value self) {
  Value stream = text_buffer(self);
  if (zx_truth(zx_get(stream, "closed"))) {
    py_throw("ValueError", "I/O operation on closed file.");
  }
  return stream;
}

static Value wrapper_field(Value context, Value args) {
  (void)args;
  Value stream = text_buffer(zx_get(context, 0)), name = zx_get(context, 1);
  Value value = zx_get(stream, name);
  if (zx_equal(value, zx_undefined())) {
    py_throw_val("AttributeError", zx_join("'", py_type_name(stream),
                                           "' object has no attribute '", name, "'"));
  }
  return value;
}

static Value wrapper_method(Value context, Value args) {
  Value stream = text_buffer(zx_get(context, 0));
  return zxv_call_this(zx_get(stream, zx_get(context, 1)), stream, args);
}

static Value text_encode(Value self, Value text) {
  return zx_call(zxv_import("ziran/python-codecs/codecs.c", "encode"), text,
                 zx_get(self, "encoding"), zx_get(self, "errors"));
}

static Value text_flush(Value self, Value args) {
  (void)args;
  Value stream = text_open(self);
  drain(self, stream);
  return zx_method(stream, "flush");
}

static Value text_close(Value self, Value args) {
  (void)args;
  Value stream = text_buffer(self);
  if (zx_truth(zx_get(stream, "closed"))) {
    return zx_null();
  }
  Value result = zxv_protect(zx_get(self, "flush"));
  Value closed = zx_method(stream, "close");
  if (!zx_truth(zx_get(result, 0))) {
    zxv_throw(zx_get(result, 1));
  }
  return closed;
}

static Value text_detach(Value self, Value args) {
  Value stream = text_buffer(self);
  text_flush(self, args);
  zx_set(self, "buffer", zx_null());
  return stream;
}

static Value text_truncate(Value self, Value args) {
  text_flush(self, zx_array());
  Value stream = text_buffer(self);
  return zxv_call_this(zx_get(stream, "truncate"), stream, args);
}

static void reset_decoding(Value self) {
  zx_set(self, "$input", zx(""));
  zx_set(self, "$original", zx(""));
  zx_set(self, "$next", 0);
  zx_set(self, "$pending", 0);
  zx_set(self, "$tail", zx_array());
  zx_set(self, "$reading", zx_bool(0));
}

static Value text_write(Value self, Value args) {
  Value stream = text_open(self), text = zx_get(args, 0);
  if (!zxv_is_string(text)) {
    py_throw_val("TypeError",
                 zx_join("write() argument must be str, not ", py_type_name(text)));
  }
  if (!zx_truth(zx_method(stream, "writable"))) {
    zxv_throw(zx_call(zx_get(self, "$error"), "not writable"));
  }
  Value characters = units(text, 0), newline = zx_get(self, "$newline");
  int line = 0;
  for (int i = 0; i < zx_length(characters); i++) {
    Value c = zx_get(characters, i);
    if (zx_equal(c, "\n") || zx_equal(c, "\r")) {
      line = 1;
      if (zx_equal(c, "\n") && zx_truth(newline)) {
        zx_set(characters, i, newline);
      }
    }
  }
  Value data = text_encode(self, py_join(zx(""), characters)),
        output = zx_get(self, "$output");
  for (int i = 0; i < zx_length(data); i++) {
    zxv_append(output, zx_get(data, i));
  }
  if (line && zx_truth(zx_get(self, "line_buffering"))) {
    text_flush(self, zx_array());
  } else if (zx_length(output) >= 8192 || zx_truth(zx_get(self, "write_through"))) {
    drain(self, stream);
  }
  reset_decoding(self);
  return zx(zx_length(characters));
}

/* Decode bounded chunks. Keep a split UTF-8 character and a trailing CR
 * separate because they belong to different layers of the decoder. */
static int fill_text(Value self, Value stream) {
  for (;;) {
    Value read = zx_get(stream, "read1");
    if (py_absent(read)) {
      read = zx_get(stream, "read");
    }
    Value bytes = zxv_call_this(read, stream, zx_list(8192));
    Value tail = zx_get(self, "$tail");
    int received = zx_length(bytes);
    int final = !received;
    if (zx_length(tail)) {
      Value combined = zxv_new_bytes(zx(zx_length(tail) + zx_length(bytes)));
      zx_method(combined, "set", tail);
      zx_method(combined, "set", bytes, zx_length(tail));
      bytes = combined;
    }
    Value text;
    if (zx_truth(zx_get(self, "$utf8"))) {
      Value pair = zx_call(zxv_import("ziran/python-codecs/codecs.c", "utf_8_decode"),
                           bytes, zx_get(self, "errors"), zx_bool(final));
      int used = zx_number(zx_get(pair, 1));
      // Only the incomplete character belongs to the next decoder call.
      Value remaining = zx_array();
      for (int i = used; i < zx_length(bytes); i++) {
        zxv_append(remaining, zx_get(bytes, i));
      }
      zx_set(self, "$tail", remaining);
      text = zx_get(pair, 0);
    } else {
      text = zx_call(zxv_import("ziran/python-codecs/codecs.c", "decode"), bytes,
                     zx_get(self, "encoding"), zx_get(self, "errors"));
    }
    Value original = zx_truth(zx_get(self, "$pending")) ? zx_join("\r", text) : text;
    if (!zx_truth(zx_get(self, "$newline"))) {
      text = scan_newlines(self, text, final);
    }
    if (zx_length(text) || final) {
      zx_set(self, "$received", received);
      zx_set(self, "$snapshot", zx_length(bytes));
      zx_set(self, "$original", original);
      zx_set(self, "$input", text);
      zx_set(self, "$next", 0);
      return zx_length(text) != 0;
    }
  }
}

static Value text_read(Value context, Value args) {
  Value self = zx_get(context, 0), stream = text_open(self),
        newline = zx_get(self, "$newline");
  int line = zx_truth(zx_get(context, 1));
  if (!zx_truth(zx_method(stream, "readable"))) {
    zxv_throw(zx_call(zx_get(self, "$error"), "not readable"));
  }
  double count = py_absent(zx_get(args, 0)) ? -1 : offset(zx_get(args, 0));
  Value out = zx_array();
  int pair = zx_equal(newline, "\r\n"), universal = zx_equal(newline, "");
  unsigned stop = zx_equal(newline, "\r") ? '\r' : '\n';
  int previous_cr = 0;
  drain(self, stream);
  while (count != 0) {
    if (!available(self) && !fill_text(self, stream)) {
      break;
    }
    zx_set(self, "$reading", zx_bool(1));
    Value input = zx_get(self, "$input");
    size_t start = zx_number(zx_get(self, "$next")), end = zx_length(input);
    size_t next = start;
    int complete = 0;
    // The cursor indexes UTF-16 storage. Bounded reads count code points.
    if (!line && count < 0) {
      next = end;
    }
    while (next < end && count != 0) {
      unsigned c = py_string_point(input, &next);
      if (count > 0) {
        count--;
      }
      if (line) {
        complete = (c == stop && (!pair || previous_cr)) ||
                   (universal && c == '\r' &&
                    (next == end || zx_char_code(input, next) != '\n'));
        if (complete) {
          break;
        }
        previous_cr = c == '\r';
      }
    }
    zxv_append(out, zxv_units(input, start, next - start));
    zx_set(self, "$next", next);
    if (complete) {
      break;
    }
  }
  return py_join(zx(""), out);
}

/* Python text positions store the raw offset in the low 64 bits, then
 * decoder flags, bytes to feed, characters to skip and the EOF flag. */
static Value position_part(double value, int shift) {
  Value integer = zxv_builtin(114);
  return zxv_integer_shift_left(zx_call(integer, value), zx_call(integer, shift));
}

/* A decoder can stop either before a CR or just after it with the CR
 * pending. Match TextIOWrapper's byte estimate and exponential backoff
 * when both positions represent the same number of decoded characters. */
static int pending_at_cursor(Value self, Value rest, int unread) {
  Value input = zx_get(self, "$input");
  size_t cursor = zx_number(zx_get(self, "$next")), end = zx_length(input);
  int used = 0, total = 0;
  for (size_t i = 0; i < end;) {
    py_string_point(input, &i);
    total++;
    if (i <= cursor) {
      used++;
    }
  }
  if (!used) {
    return 0;
  }
  int estimate = (zx_number(zx_get(self, "$received")) / total) * used;
  int after_cr = zx_number(zx_get(self, "$snapshot")) -
                 zx_length(zx_get(self, "$tail")) - unread + 1;
  // An estimate inside the following encoded character backs up to
  // the CR, since those bytes are still buffered by the decoder.
  int boundary = after_cr;
  if (estimate > after_cr && zx_length(rest) > 1) {
    size_t end = 1;
    py_string_point(rest, &end);
    boundary += zx_length(text_encode(self, zxv_units(rest, 1, end - 1))) - 1;
  }
  for (int back = 1; estimate > boundary; back *= 2) {
    estimate -= back;
  }
  return estimate >= after_cr;
}

static Value text_tell(Value self, Value args) {
  text_flush(self, args);
  double position = zx_number(zx_method(text_buffer(self), "tell")) -
                    zx_length(zx_get(self, "$tail"));
  Value original = zx_get(self, "$original");
  int at = zx_number(zx_get(self, "$next"));
  // Only translated CRLF pairs change the width of the consumed prefix.
  if (zx_truth(zx_get(self, "$translate"))) {
    int from = 0;
    while (from < at) {
      int pair = zxv_find(original, zx("\r\n"), from);
      if (pair < 0 || pair >= at) {
        break;
      }
      at++;
      from = pair + 2;
    }
  }
  Value rest = zxv_units(original, at, zx_length(original) - at);
  int unread = zx_length(text_encode(self, rest));
  position -= unread;
  if ((zx_truth(zx_get(self, "$pending")) && at + 1 == zx_length(original)) ||
      (!zx_truth(zx_get(self, "$newline")) && zx_length(rest) &&
       zx_char_code(rest, 0) == '\r' && pending_at_cursor(self, rest, unread))) {
    return zxv_integer_add(position_part(position + 1, 0), position_part(1, 64));
  }
  if (!zx_truth(zx_get(self, "$newline")) && at &&
      zx_char_code(original, at - 1) == '\r') {
    size_t width = 0;
    if (zx_length(rest)) {
      py_string_point(rest, &width);
    }
    int bytes = width ? zx_length(text_encode(self, zxv_units(rest, 0, width))) : 0;
    Value cookie = zxv_integer_add(position_part(position, 0), position_part(1, 64));
    cookie = zxv_integer_add(cookie, position_part(1, 128));
    return zxv_integer_add(cookie,
                           bytes ? position_part(bytes, 96) : position_part(1, 160));
  }
  return zx(position);
}

static Value text_seek(Value self, Value args) {
  Value stream = text_open(self), cookie = zx_get(args, 0);
  double origin = zx_length(args) > 1 ? offset(zx_get(args, 1)) : 0;
  int packed = zx_equal(zxv_typeof(cookie), "bigint");
  double pos = packed ? zx_number(zxv_digits(
                            zxv_integer_remainder(cookie, position_part(1, 64)), 10))
                      : offset(cookie);
  if (origin == 1 || origin == 2) {
    if (pos != 0) {
      zxv_throw(zx_call(zx_get(self, "$error"),
                        origin == 1 ? "can't do nonzero cur-relative seeks"
                                    : "can't do nonzero end-relative seeks"));
    }
    if (origin == 1) {
      return text_seek(self, zx_list(text_tell(self, zx_array()), 0));
    }
  } else if (origin != 0) {
    py_throw_val("ValueError", zx_join("invalid whence (", zx_text(zx(origin)),
                                       ", should be 0, 1 or 2)"));
  }
  text_flush(self, zx_array());
  Value result = zx_method(stream, "seek", pos, origin);
  reset_decoding(self);
  if (packed) {
    zx_set(self, "$pending", 1);
    if (!zxv_integer_less(cookie, position_part(1, 128))) {
      text_read(zx_list(self, 0), zx_list(1));
    }
    return cookie;
  }
  return result;
}

static void configure_text(Value self, Value encoding, Value errors, Value newline,
                           Value lines, Value through) {
  if (py_absent(encoding) || zx_equal(encoding, "locale")) {
    encoding = zx("UTF-8");
  }
  if (py_absent(errors)) {
    errors = zx("strict");
  }
  if (!py_absent(newline) && !zx_equal(newline, "") && !zx_equal(newline, "\r") &&
      !zx_equal(newline, "\n") && !zx_equal(newline, "\r\n")) {
    py_throw_val("ValueError", zx_join("illegal newline value: ", newline));
  }
  zx_call(zxv_import("ziran/python-codecs/codecs.c", "encode"), "", encoding, errors);
  Value key = py_lower(encoding);
  zx_set(self, "$utf8",
         zx_bool(zx_equal(key, "utf-8") || zx_equal(key, "utf8") ||
                 zx_equal(key, "utf_8") || zx_equal(key, "utf") ||
                 zx_equal(key, "u8")));
  zx_set(self, "encoding", encoding);
  zx_set(self, "errors", errors);
  zx_set(self, "$newline", newline);
  zx_set(self, "$translate", zx_bool(py_absent(newline)));
  zx_set(self, "line_buffering", zx_bool(zx_truth(lines)));
  zx_set(self, "write_through", zx_bool(zx_truth(through)));
}

static Value reconfigure(Value self, Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  static const char *const names[] = {"encoding", "errors", "newline", "line_buffering",
                                      "write_through"};
  py_validate_keywords(kw, n, names, 5);
  if (n) {
    py_throw("TypeError", "reconfigure() takes no positional arguments");
  }
  Value encoding = py_arg(args, n, 0, kw, "encoding", zx_null());
  Value errors = py_arg(args, n, 1, kw, "errors", zx_null());
  Value newline = py_arg(args, n, 2, kw, "newline", zx_undefined());
  if (zx_truth(zx_get(self, "$reading")) &&
      (!py_absent(encoding) || !py_absent(errors) ||
       !zx_equal(newline, zx_undefined()))) {
    zxv_throw(zx_call(zx_get(self, "$error"),
                      "It is not possible to set the encoding or "
                      "newline of stream after the first read"));
  }
  text_flush(self, zx_array());
  Value lines = py_arg(args, n, 3, kw, "line_buffering", zx_null());
  Value through = py_arg(args, n, 4, kw, "write_through", zx_null());
  configure_text(self, py_absent(encoding) ? zx_get(self, "encoding") : encoding,
                 py_absent(errors) && py_absent(encoding) ? zx_get(self, "errors")
                                                          : errors,
                 zx_equal(newline, zx_undefined()) ? zx_get(self, "$newline") : newline,
                 py_absent(lines) ? zx_get(self, "line_buffering") : lines,
                 py_absent(through) ? zx_get(self, "write_through") : through);
  return zx_null();
}

static Value make_text(Value context, Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  static const char *const names[] = {"buffer",  "encoding",       "errors",
                                      "newline", "line_buffering", "write_through"};
  py_validate_keywords(kw, n, names, 6);
  Value stream = py_require_arg(args, n, 0, kw, "buffer");
  Value self = zx_props("$type", zx_get(context, "type"), "$error",
                        zx_get(context, "error"), "buffer", stream, "$output",
                        zx_array(), "$seen", 0, "newlines", zx_null());
  reset_decoding(self);
  configure_text(self, py_arg(args, n, 1, kw, "encoding", zx_null()),
                 py_arg(args, n, 2, kw, "errors", zx_null()),
                 py_arg(args, n, 3, kw, "newline", zx_null()),
                 py_arg(args, n, 4, kw, "line_buffering", zx_bool(0)),
                 py_arg(args, n, 5, kw, "write_through", zx_bool(0)));
  const char *fields[] = {"name", "closed"};
  for (int i = 0; i < 2; i++) {
    zxv_define_property(
        self, zx(fields[i]),
        zx_props("get", zxv_bind(wrapper_field, zx_list(self, fields[i]))));
  }
  const char *methods[] = {"readable", "writable", "seekable", "fileno", "isatty"};
  for (int i = 0; i < 5; i++) {
    zx_set(self, methods[i], zxv_bind(wrapper_method, zx_list(self, methods[i])));
  }
  zx_set(self, "__enter__", zxv_bind(enter_stream, self));
  zx_set(self, "__exit__", zxv_bind(text_close, self));
  zx_set(self, "flush", zxv_bind(text_flush, self));
  zx_set(self, "close", zxv_bind(text_close, self));
  zx_set(self, "detach", zxv_bind(text_detach, self));
  zx_set(self, "reconfigure", zxv_bind(reconfigure, self));
  zx_set(self, "truncate", zxv_bind(text_truncate, self));
  zx_set(self, "tell", zxv_bind(text_tell, self));
  zx_set(self, "seek", zxv_bind(text_seek, self));
  zx_set(self, "read", zxv_bind(text_read, zx_list(self, 0)));
  zx_set(self, "readline", zxv_bind(text_read, zx_list(self, 1)));
  zx_set(self, "readlines", zxv_bind(base_readlines, self));
  zx_set(self, "write", zxv_bind(text_write, self));
  zx_set(self, "writelines", zxv_bind(writelines, self));
  return self;
}

static Value text_type(Value base, Value error) {
  Value context = zx_props("error", error), type = zxv_bind(make_text, context);
  zx_set(context, "type", type);
  zx_set(type, "__name__", "TextIOWrapper");
  zx_set(type, "__module__", "_io");
  zx_set(type, "__base__", base);
  return type;
}
#endif
