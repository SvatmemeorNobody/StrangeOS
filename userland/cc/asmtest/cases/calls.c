 

int many(int a, int b, int c, int d, int e, int f, int g, int h) {
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8;
}

int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

int deep(int n) {
    if (n == 0) return 0;
    return 1 + deep(n - 1);
}

long lmany(long a, long b, long c, long d, long e, long f, long g, long h, long i) {
    return a + b + c + d + e + f + g + h + i;
}

int main(void) {
    int r = many(1, 2, 3, 4, 5, 6, 7, 8);
    long l = lmany(1L, 2L, 3L, 4L, 5L, 6L, 7L, 8L, 9L);
    return r + fib(10) + deep(5) + (int)l;
}
