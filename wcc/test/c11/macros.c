int printf(const char *, ...);

#define CONCAT3(a, b, c) a##b##c
#define WIDE_NAME(x) L###x
#define TEXT(...) #__VA_ARGS__
#define EXPANDED_TEXT(...) TEXT(__VA_ARGS__)
#define NULL_POINTER ((void *)0)
#define CHECKED(x) ((x) ? "holds" : #x)
#define NOTHING
#define CALL() callee
#define SPACED(x) a x b
#define PASTED_OBJECT 4 ## 2
#define HASHES # ## #
#define OPTIONAL(x, ...) x __VA_OPT__(+ __VA_ARGS__)

int CONCAT3(, , alone) = 1;
int CONCAT3(first, , last) = 2;
int CONCAT3(, middle, ) = 3;

int before_directive; NOTHING
#define AFTER_NOTHING 4

int main(void) {
  printf("%d %d %d %d\n", alone, firstlast, middle, AFTER_NOTHING);
  printf("[%s] [%s]\n", EXPANDED_TEXT(CONCAT3(, , )), EXPANDED_TEXT(CONCAT3(8, , 9)));
  printf("%d\n", (int)sizeof(WIDE_NAME(ab)));

  int *p = 0;
  printf("%s %s\n", CHECKED(p != NULL_POINTER), CHECKED(p == NULL_POINTER));

  printf("[%s]\n", TEXT(a
b   c /* d */ e));
  printf("[%s] [%s]\n", TEXT("q\n" '\0' \\), TEXT('"' "\\"));
  printf("[%s] [%s] [%s]\n", EXPANDED_TEXT(SPACED(1)), EXPANDED_TEXT(SPACED( 1 )),
         EXPANDED_TEXT(a NOTHING b));
  printf("[%s]\n", EXPANDED_TEXT(-CALL()-NOTHING-));
  printf("%d %d\n", OPTIONAL(1), OPTIONAL(1, 2));
  printf("%d [%s]\n", PASTED_OBJECT, EXPANDED_TEXT(HASHES));
  return 0;
}
