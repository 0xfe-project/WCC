int printf(const char *, ...);

int main(void) {
  printf("%d %d %d\n", 'ab', 'RIFF', '\0a');
  printf("%d %d %d %d\n", 'a', '\377', '\'', '"');
  printf("%d %d %d\n", (int)u'é', (int)U'😀', (int)L'é');
  return 0;
}
