// Verify -ffunction-sections -fdata-sections allows --gc-sections to strip
// unreachable functions and unreachable static/global data.
int live_data = 42;
int dead_data[4096] = { 1, 2, 3, 4 };
static int dead_static_data[4096] = { 9, 8, 7, 6 };

int dead_helper_fn(int x) {
  return x + dead_data[0] + dead_static_data[0];
}

int live_helper_fn(int x) {
  return x + live_data;
}

int (*volatile live)(int) = live_helper_fn;

int main(void) {
  return live(0) == 42 ? 0 : 1;
}
