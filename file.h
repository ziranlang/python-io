#ifndef PYTHON_IO_FILE_H
#define PYTHON_IO_FILE_H

/* FileIO shares the open handle with the rest of the Python file API. */
static Value open_raw(Value context, Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  static const char *const names[] = {"file", "mode", "closefd", "opener"};
  py_validate_keywords(kw, n, names, 4);
  Value name = py_require_arg(args, n, 0, kw, "file");
  Value mode = py_arg(args, n, 1, kw, "mode", zx("r"));
  Value closefd = py_arg(args, n, 2, kw, "closefd", zx_bool(1));
  Value opener = py_arg(args, n, 3, kw, "opener", zx_null());
  if (!py_absent(opener)) {
    py_throw("NotImplementedError", "FileIO opener requires file descriptor access");
  }
  if (!zx_truth(closefd)) {
    py_throw("ValueError", "Cannot use closefd=False with file name");
  }
  if (!zxv_is_string(mode)) {
    py_throw("TypeError", "mode must be a string");
  }
  int binary = 0;
  for (int i = 0; i < zx_length(mode); i++) {
    int c = zx_char_code(mode, i);
    if (c == 't') {
      py_throw_val("ValueError", zx_join("invalid mode: ", mode));
    }
    binary |= c == 'b';
  }
  if (!binary) {
    mode = zx_join(mode, "b");
  }
  Value self = zx_call(zxv_import("ziran/python/builtin_io.c", "open"), name, mode);
  zx_set(self, "$type", zx_get(context, "type"));
  zx_set(self, "$binary", zx_bool(1));
  zx_set(self, "closefd", zx_bool(1));
  zx_set(self, "$raw", zx_bool(1));
  zx_set(self, "readinto", zxv_bind(buffered_into, zx_list(self, "readinto")));
  zx_set(self, "readall", zxv_bind(raw_readall, self));
  zx_set(self, "readlines", zxv_bind(base_readlines, self));
  zx_set(self, "writelines", zxv_bind(writelines, self));
  zx_set(self, "isatty", zxv_bind(is_terminal, self));
  return self;
}

static Value file_type(Value base) {
  Value context = zx_object(), type = zxv_bind(open_raw, context);
  zx_set(context, "type", type);
  zx_set(type, "__name__", "FileIO");
  zx_set(type, "__module__", "_io");
  zx_set(type, "__base__", base);
  return type;
}
#endif
