#ifndef PYTHON_IO_NEWLINES_H
#define PYTHON_IO_NEWLINES_H

/* Delay a trailing CR until the next chunk establishes whether it belongs
 * to a CRLF pair. The decoder's state uses its low bit for that pending CR. */
static Value newline_kinds(int seen) {
  Value kinds = zx_array();
  if (seen & 1) {
    zxv_append(kinds, zx("\r"));
  }
  if (seen & 2) {
    zxv_append(kinds, zx("\n"));
  }
  if (seen & 4) {
    zxv_append(kinds, zx("\r\n"));
  }
  if (!zx_length(kinds)) {
    return zx_null();
  }
  return zx_length(kinds) == 1 ? zx_get(kinds, 0) : py_tuple_from_array(kinds);
}

static Value scan_newlines(Value self, Value text, int final) {
  if (!zxv_is_string(text)) {
    py_throw_val("TypeError", zx_join("decoder should return a string result, not '",
                                      py_type_name(text), "'"));
  }
  if (zx_truth(zx_get(self, "$pending"))) {
    text = zx_join("\r", text);
  }
  int n = zx_length(text), translate = zx_truth(zx_get(self, "$translate"));
  int pending = n && !final && zx_char_code(text, n - 1) == '\r';
  zx_set(self, "$pending", pending);
  n -= pending;
  int seen = zx_number(zx_get(self, "$seen")), first = 0;
  Value parts = zx_array();
  for (int i = 0; i < n; i++) {
    int c = zx_char_code(text, i);
    if (c == '\n') {
      seen |= 2;
    } else if (c == '\r') {
      int pair = i + 1 < n && zx_char_code(text, i + 1) == '\n';
      seen |= pair ? 4 : 1;
      if (translate) {
        zxv_append(parts, zxv_units(text, first, i - first));
        zxv_append(parts, zx("\n"));
        first = i + 1 + pair;
      }
      i += pair;
    }
  }
  zx_set(self, "$seen", seen);
  zx_set(self, "newlines", newline_kinds(seen));
  if (!first) {
    return pending ? zxv_units(text, 0, n) : text;
  }
  zxv_append(parts, zxv_units(text, first, n - first));
  return py_join(zx(""), parts);
}

static Value newline_decode(Value self, Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  Value input = py_require_arg(args, n, 0, kw, "input");
  Value final = py_arg(args, n, 1, kw, "final", zx_bool(0));
  Value decoder = zx_get(self, "$decoder");
  if (!py_absent(decoder)) {
    input = zx_method(decoder, "decode", input, final);
  }
  return scan_newlines(self, input, zx_truth(final));
}

static Value newline_state(Value self, Value args) {
  (void)args;
  Value decoder = zx_get(self, "$decoder"), bytes = zxv_new_bytes(zx(0));
  double flags = 0;
  if (!py_absent(decoder)) {
    Value state = zx_method(decoder, "getstate");
    bytes = zx_get(state, 0);
    flags = offset(zx_get(state, 1));
  }
  return py_tuple_from_array(
      zx_list(bytes, flags * 2 + zx_number(zx_get(self, "$pending"))));
}

static Value newline_restore(Value self, Value args) {
  Value state = zx_get(args, 0), decoder = zx_get(self, "$decoder");
  if (!zxv_is_array(state) || !zx_truth(zx_get(state, "$tuple")) ||
      zx_length(state) != 2) {
    py_throw("TypeError", "state must be a 2-tuple");
  }
  double flags = offset(zx_get(state, 1));
  zx_set(self, "$pending", fmod(flags, 2) != 0);
  if (py_absent(decoder)) {
    return zx_null();
  }
  return zx_method(decoder, "setstate",
                   py_tuple_from_array(zx_list(zx_get(state, 0), floor(flags / 2))));
}

static Value newline_reset(Value self, Value args) {
  (void)args;
  zx_set(self, "$pending", 0);
  zx_set(self, "$seen", 0);
  zx_set(self, "newlines", zx_null());
  Value decoder = zx_get(self, "$decoder");
  return py_absent(decoder) ? zx_null() : zx_method(decoder, "reset");
}

static Value newline_decoder(Value context, Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  Value decoder = py_require_arg(args, n, 0, kw, "decoder");
  Value translate = py_require_arg(args, n, 1, kw, "translate");
  Value self =
      zx_props("$type", zx_get(context, "type"), "$decoder", decoder, "$translate",
               translate, "$pending", 0, "$seen", 0, "newlines", zx_null());
  zx_set(self, "decode", zxv_bind(newline_decode, self));
  zx_set(self, "getstate", zxv_bind(newline_state, self));
  zx_set(self, "setstate", zxv_bind(newline_restore, self));
  zx_set(self, "reset", zxv_bind(newline_reset, self));
  return self;
}
#endif
