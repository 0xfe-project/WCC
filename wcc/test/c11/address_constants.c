int printf(const char *, ...);

struct Record {
  char tag;
  int value;
  char text[5];
};

static int table[2][3] = {{1, 2, 3}, {4, 5, 6}};
static struct {
  int k;
  int v[3];
} rows[2] = {{1, {2, 3, 4}}, {5, {6, 7, 8}}};

static int *row = table[1];
static int *element = &table[1][2];
static int *through_deref = *(table + 1) + 1;
static int *member_array = rows[1].v;
static int *member_element = &rows[1].v[2];
static char *in_string = &"hello"[1];

static long distance = &table[1][2] - &table[0][1];
static _Bool is_object = &table[1];
static _Bool is_null = !&table;
static int compares = &table[1][0] != 0 && &table[0][1] > &table[0][0];

static char up_to_text[(unsigned long)&((struct Record *)0)->text];
static char up_to_value[(unsigned long)&((struct Record *)0)->value];

int main(void) {
  printf("%d %d %d %d %d %s\n", *row, *element, *through_deref, *member_array, *member_element, in_string);
  printf("%d %d %d %d\n", (int)distance, is_object, is_null, compares);
  printf("%d %d\n", (int)sizeof up_to_text, (int)sizeof up_to_value);
  return 0;
}
