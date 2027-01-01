int flag = 0;
long long wide = 0;

int wait32_mismatch(void) { return __builtin_wasm_memory_atomic_wait32(&flag, 1, 0); }

int wait32_timeout(void) { return __builtin_wasm_memory_atomic_wait32(&flag, 0, 1000000); }

int wait64_mismatch(void) { return __builtin_wasm_memory_atomic_wait64(&wide, 1, 0); }

int wait64_timeout(void) { return __builtin_wasm_memory_atomic_wait64(&wide, 0, 1000000); }

int notify_without_waiters(void) { return __builtin_wasm_memory_atomic_notify(&flag, 1); }
