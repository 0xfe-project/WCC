int printf(const char *, ...);

enum { ROUNDS = 100000, BLOCK = 4096 };

static long fill(char *bytes, int n, int seed) {
  for (int i = 0; i < n; i += 512)
    bytes[i] = (char)(seed + i);
  return bytes[0] + bytes[n - 512];
}

static long falls_through(int n) {
  long sum = 0;
  for (int i = 0; i < ROUNDS; i++) {
    char block[n];
    sum += fill(block, n, i);
  }
  return sum;
}

static long continues_and_breaks(int n) {
  long sum = 0;
  for (int i = 0;; i++) {
    char outer[n];
    sum += fill(outer, n, i);
    if (i % 3 == 0)
      continue;
    for (int j = 0; j < 4; j++) {
      char inner[n];
      sum += fill(inner, n, j);
      if (j == 2)
        break;
    }
    sum += outer[0];
    if (i >= ROUNDS)
      break;
  }
  return sum;
}

static long jumps_back(int n) {
  long sum = 0;
  int i = 0;
again:;
  char block[n];
  sum += fill(block, n, i);
  if (++i < ROUNDS)
    goto again;
  return sum + block[0];
}

static long jumps_out_of_two(int n) {
  long sum = 0;
  for (int i = 0; i < ROUNDS; i++) {
    char kept[n];
    fill(kept, n, i);
    {
      char left[n];
      {
        char also_left[n];
        sum += fill(left, n, 1) + fill(also_left, n, 2);
        if (i & 1)
          goto next;
      }
      sum += left[0];
    }
  next:
    sum += kept[0];
  }
  return sum;
}

static long switches(int n) {
  long sum = 0;
  for (int i = 0; i < ROUNDS; i++) {
    switch (i % 4) {
    case 0: {
      char block[n];
      sum += fill(block, n, i);
      break;
    }
    case 1: {
      char block[n];
      if (fill(block, n, i) > 0)
        break;
      sum++;
    }
    default:
      sum += 2;
    }
  }
  return sum;
}

static long in_expressions(int n) {
  long sum = 0;
  int i = 0;
  while (({ char block[n]; fill(block, n, i); block[0] + 1000; }) && i < ROUNDS) {
    sum += ({ char block[n]; fill(block, n, i); block[512]; }) + ({ char block[n]; fill(block, n, 3); block[1024]; });
    i++;
  }
  return sum;
}

static long in_loop_header(int n) {
  long sum = 0;
  for (int i = 0; i < ROUNDS; i++)
    for (char block[n], *at = block; at < block + 2048; at += 1024) {
      *at = (char)i;
      sum += *at;
    }
  return sum;
}

int main(void) {
  volatile int n = BLOCK;
  printf("%ld\n", falls_through(n));
  printf("%ld\n", continues_and_breaks(n));
  printf("%ld\n", jumps_back(n));
  printf("%ld\n", jumps_out_of_two(n));
  printf("%ld\n", switches(n));
  printf("%ld\n", in_expressions(n));
  printf("%ld\n", in_loop_header(n));
  return 0;
}
