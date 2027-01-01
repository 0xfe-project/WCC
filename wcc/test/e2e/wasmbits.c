int flag = 0;

int pages_positive(void) { return __builtin_wasm_memory_size(0) > 0; }

int grow_one(void) {
  long before = __builtin_wasm_memory_size(0);
  long old = __builtin_wasm_memory_grow(0, 1);
  long after = __builtin_wasm_memory_size(0);
  return (old == before) + (after == before + 1);
}

int grow_zero_keeps_size(void) {
  long before = __builtin_wasm_memory_size(0);
  __builtin_wasm_memory_grow(0, 0);
  return __builtin_wasm_memory_size(0) == before;
}

int notify_without_waiters(void) { return __builtin_wasm_memory_atomic_notify(&flag, 1); }

int last_byte_of_first_page_writable(void) {
  char *p = (char *)0;
  p[65535] = 7;
  p[65535] = 0;
  return 1;
}
