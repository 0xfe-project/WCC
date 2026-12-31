int only_zero;
static int also_zero;
int *zeros(int i) { return i ? &also_zero : &only_zero; }
int main(void) { return *zeros(0) + *zeros(1); }
