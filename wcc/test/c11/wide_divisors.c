int printf(const char *, ...);

#define DIVIDE(name, type, divisor)                                                      \
  __attribute__((noinline)) static void name(type *p) {                                  \
    unsigned long long x = *p;                                                           \
    printf(#type " / " #divisor ": %llx %llx\n", x / (divisor), x % (divisor));          \
  }

DIVIDE(byte_by_7360295674890676661, unsigned char, 7360295674890676661ull)
DIVIDE(word_by_7360295674890676661, unsigned, 7360295674890676661ull)
DIVIDE(word_by_152298216576673, unsigned, 152298216576673ull)
DIVIDE(word_by_4294967297, unsigned, 4294967297ull)
DIVIDE(word_by_4294967295, unsigned, 4294967295ull)
DIVIDE(word_by_4294967291, unsigned, 4294967291ull)
DIVIDE(word_by_2147483659, unsigned, 2147483659ull)
DIVIDE(word_by_2147483647, unsigned, 2147483647ull)
DIVIDE(wide_by_7360295674890676661, unsigned long long, 7360295674890676661ull)

int main(void) {
  unsigned long long wide[] = {0, 1, 7360295674890676660ull, 7360295674890676661ull, ~0ull};
  unsigned words[] = {0, 1, 29, 2147483647, 2147483658, 2147483659, 4294967290, 4294967291, 4294967294, 4294967295};
  unsigned char bytes[] = {1, 29, 255};
  for (int i = 0; i < 3; i++) byte_by_7360295674890676661(&bytes[i]);
  for (int i = 0; i < 5; i++) wide_by_7360295674890676661(&wide[i]);
  for (int i = 0; i < 10; i++) {
    word_by_7360295674890676661(&words[i]);
    word_by_152298216576673(&words[i]);
    word_by_4294967297(&words[i]);
    word_by_4294967295(&words[i]);
    word_by_4294967291(&words[i]);
    word_by_2147483659(&words[i]);
    word_by_2147483647(&words[i]);
  }
  return 0;
}
