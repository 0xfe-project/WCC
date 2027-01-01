int printf(const char *, ...);

int main(void) {
  printf("%d %d\n", _Generic(L'x', int: 1, unsigned: 2), _Generic(L"x", int *: 1, unsigned *: 2, default: 0));
#ifdef __APPLE__
  printf("%d\n", _Generic((__WCHAR_TYPE__)0, int: 1, unsigned: 2));
  printf("%lld\n", (long long)__WCHAR_MAX__);
#endif
  return 0;
}
