 

int g_int = 42;
int g_neg = -7;
long g_long = 1234567890123L;
unsigned g_uns = 4000000000u;
short g_short = -300;
char g_char = 'x';

int add3(int a, int b, int c) { return a + b + c; }

long lmul(long a, long b) { return a * b; }

unsigned udiv(unsigned a, unsigned b) { return a / b; }

int ldiv(int a, int b) { return a / b; }

int lmod(int a, int b) { return a % b; }

long ldivl(long a, long b) { return a / b; }

int shifts(int x) {
    int r = x << 3;
    r = r >> 1;
    r = r | 5;
    r = r & 0x3f;
    r = r ^ 0x11;
    r = -r;
    r = ~r;
    r = r + 1;
    r = r - 2;
    r = r * 3;
    return r;
}

int cmps(int a, int b) {
    int r = 0;
    if (a < b) r += 1;
    if (a <= b) r += 2;
    if (a > b) r += 4;
    if (a >= b) r += 8;
    if (a == b) r += 16;
    if (a != b) r += 32;
    return r;
}

int bools(int a, int b) {
    int r = 0;
    if (a && b) r += 1;
    if (a || b) r += 2;
    if (!a) r += 4;
    if (a > 0 && b > 0) r += 8;
    return r;
}

int main(void) {
    int x = add3(1, 2, 3);
    long y = lmul(1000000007L, 3L);
    unsigned z = udiv(4000000000u, 7u);
    int s = shifts(x);
    int c = cmps(x, 3);
    int d = ldiv(100, 7);
    int e = lmod(100, 7);
    long f = ldivl(100000000000L, 7L);
    int g = bools(x, 0);
    return (int)(x + s + c + d + e + g + z + y + g_int + g_neg + g_short + g_char + f);
}
