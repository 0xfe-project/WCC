extern int printf(const char *, ...);

static const char *const names[] = {"dead table entry"};
static int dead(int i) { return printf("dead string %s %s", names[i], __func__); }

static int reached(void) { return 3; }
static int (*const table[])(void) = {reached};
static const char *const kept[] = {"live table entry"};
__attribute__((used)) static const char used[] = "used string";
static int zero;

int live(int i) { return table[i]() + (kept[i] != 0) + zero++; }
int main(void) { return live(0) + live(0) != 9; }
