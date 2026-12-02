 

struct Point { int x; int y; };

struct Big { char buf[40]; int n; };

struct Small { char a; char b; };

struct Point mkpoint(int x, int y) {
    struct Point p;
    p.x = x;
    p.y = y;
    return p;
}

int sum(struct Point p) { return p.x + p.y; }

struct Big mkbig(int n) {
    struct Big b;
    int i;
    for (i = 0; i < 40; i++)
        b.buf[i] = (char)(i + n);
    b.n = n;
    return b;
}

int bign(struct Big b) { return b.buf[3] + b.n; }

struct Small mksmall(char a, char b) {
    struct Small s;
    s.a = a;
    s.b = b;
    return s;
}

int smalln(struct Small s) { return s.a + s.b; }

int memcopyish(struct Point a, struct Point b) {
    struct Point c;
    c.x = a.x + b.x;
    c.y = a.y + b.y;
    return c.x * c.y;
}

int main(void) {
    struct Point p = mkpoint(3, 4);
    struct Big b = mkbig(7);
    struct Small s = mksmall(2, 5);
    int t = sum(p) + bign(b) + smalln(s) + memcopyish(p, p);
    return t + p.x + p.y + b.n;
}
