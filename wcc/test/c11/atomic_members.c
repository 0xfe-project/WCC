int main(void) { return 0; }
int printf(const char *, ...);
int pthread_create(void **, const void *, void *(*)(void *), void *);
int pthread_join(void *, void **);

enum { THREADS = 4, ROUNDS = 200000 };

static struct {
  int unrelated;
  _Atomic int stepped;
  _Atomic long added;
  _Atomic double halves;
} shared;

static void *count(void *unused) {
  for (int i = 0; i < ROUNDS; i++) {
    shared.stepped++;
    shared.added += 3;
    shared.halves -= 0.5;
  }
  return unused;
}

int main(void) {
  void *threads[THREADS];
  for (int i = 0; i < THREADS; i++)
    if (pthread_create(&threads[i], 0, count, 0))
      return 1;
  for (int i = 0; i < THREADS; i++)
    pthread_join(threads[i], 0);
  printf("%d %ld %f\n", shared.stepped, shared.added, shared.halves);
  return 0;
}
