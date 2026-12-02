#include "lib/libstrange.h"

 

typedef struct { double re, im; } C;
typedef struct { double t, z; } Sample;

static C c(double re, double im) { C r = {re, im}; return r; }
static C cadd(C a, C b) { return c(a.re + b.re, a.im + b.im); }
static C csub(C a, C b) { return c(a.re - b.re, a.im - b.im); }
static C cscale(C a, double k) { return c(a.re*k, a.im*k); }
static double cabs2(C a) { return a.re*a.re + a.im*a.im; }

static double my_abs(double x) { return x < 0 ? -x : x; }

static double my_sqrt(double x) {
    if (x <= 0.0) return 0.0;
    double g = x > 1.0 ? x : 1.0;
    for (int i = 0; i < 50; i++) g = 0.5 * (g + x / g);
    return g;
}

static double my_ln(double x) {
    if (x <= 0.0) return -1e30;
    int k = 0;
    while (x > 2.0) { x *= 0.5; k++; }
    while (x < 0.5) { x *= 2.0; k--; }
    double y = (x - 1.0) / (x + 1.0);
    double y2 = y * y;
    double term = y, sum = 0.0;
    for (int i = 1; i < 80; i += 2) { sum += term / (double)i; term *= y2; }
    return 2.0 * sum + (double)k * 0.69314718055994530942;
}

static double my_exp(double x) {
    int k = (int)(x / 0.69314718055994530942 + (x >= 0 ? 0.5 : -0.5));
    double r = x - (double)k * 0.69314718055994530942;
    double term = 1.0, sum = 1.0;
    for (int i = 1; i < 40; i++) { term *= r / (double)i; sum += term; }
    if (k >= 0) { for (int i = 0; i < k; i++) sum *= 2.0; }
    else        { for (int i = 0; i < -k; i++) sum *= 0.5; }
    return sum;
}

static void my_sincos(double x, double *so, double *co) {
    const double pi = 3.14159265358979323846;
    const double two_pi = 6.28318530717958647692;
    x = x - two_pi * (double)((int)(x / two_pi));
    if (x > pi) x -= two_pi;
    if (x < -pi) x += two_pi;
    double x2 = x * x;
    double st = x, ss = x;
    for (int i = 3; i < 32; i += 2) { st *= -x2 / (double)(i * (i - 1)); ss += st; }
    double ct = 1.0, cs = 1.0;
    for (int i = 2; i < 32; i += 2) { ct *= -x2 / (double)(i * (i - 1)); cs += ct; }
    *so = ss; *co = cs;
}

static C c_pow_n_neg_s(int n, double t) {
    double ln_n = my_ln((double)n);
    double a = my_exp(-0.5 * ln_n);
    double theta = -t * ln_n;
    double s, co; my_sincos(theta, &s, &co);
    return c(a * co, a * s);
}

/* eta, euler speedup thing */
static C eta(double t) {
    const int N = 32;
    C sum = c(0, 0);
    for (int k = 0; k <= N; k++) {
        C dk = c(0, 0);
        double b = 1.0;
        for (int j = 0; j <= k; j++) {
            C aj = c_pow_n_neg_s(j + 1, t);
            if (j % 2 == 1) aj = c(-aj.re, -aj.im);
            dk = cadd(dk, cscale(aj, b));
            b = b * (double)(k - j) / (double)(j + 1);
        }
        double coef = 1.0;
        for (int i = 0; i <= k; i++) coef *= 0.5;
        sum = cadd(sum, cscale(dk, coef));
    }
    return sum;
}

static C zeta(double t) {
    C e = eta(t);
    const double ln2 = 0.69314718055994530942;
    const double mag = 1.41421356237309504880;
    double th = -t * ln2;
    double s, co; my_sincos(th, &s, &co);
    C two_pow = c(mag * co, mag * s);
    C denom = csub(c(1.0, 0.0), two_pow);
    double d2 = cabs2(denom);
    if (d2 < 1e-30) return c(0, 0);
    return c((e.re*denom.re + e.im*denom.im) / d2,
             (e.im*denom.re - e.re*denom.im) / d2);
}

static double hardy_Z(double t) {
    if (t < 1.0) t = 1.0;
    const double pi = 3.14159265358979323846;
    double theta = (t / 2.0) * my_ln(t / (2.0 * pi)) - t / 2.0 - pi / 8.0;
    C z = zeta(t);
    double s, co; my_sincos(theta, &s, &co);
    return co * z.re - s * z.im;
}

static void print_fixed12_3(double x) {
    // base12 frac 3 digits
    static const char digs[] = "0123456789AB";
    if (x < 0) { SYS->puts("-"); x = -x; }
    int whole = (int)x;
    int frac = (int)((x - (double)whole) * 1728.0 + 0.5); /* 12^3 */
    if (frac >= 1728) { whole++; frac -= 1728; }
    printf("%d", whole);
    SYS->puts(".");
    char buf[2] = {0, 0};
    buf[0] = digs[(frac / 144) % 12];
    SYS->puts(buf);
    buf[0] = digs[(frac / 12) % 12];
    SYS->puts(buf);
    buf[0] = digs[frac % 12];
    SYS->puts(buf);
}

/* draw stuff */
static void draw_line(int x0,int y0,int x1,int y1,uint32_t col) {
    int dx = x1-x0; if (dx < 0) dx = -dx;
    int dy = y1-y0; if (dy < 0) dy = -dy;
    int sx = x0<x1 ? 1 : -1;
    int sy = y0<y1 ? 1 : -1;
    int err = dx - dy;
    for (;;) {
        SYS->gfx_fill_rect(x0, y0, 1, 1, col);
        if (x0 == x1 && y0 == y1) break;
        int e2 = err * 2;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx)  { err += dx; y0 += sy; }
    }
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

static int map_x(double t, double t0, double t1, int x0, int x1) {
    double u = (t - t0) / (t1 - t0);
    return x0 + (int)(u * (double)(x1 - x0));
}
static int map_y(double z, double zmin, double zmax, int y0, int y1) {
    /* screen y goes down */
    double u = (z - zmin) / (zmax - zmin);
    int y = y1 - (int)(u * (double)(y1 - y0));
    return clampi(y, y0, y1);
}

/* where segment hits z=0 */
static double collide_axis(double tA, double zA, double tB, double zB) {
    double dz = zB - zA;
    if (my_abs(dz) < 1e-18) return (tA + tB) * 0.5;
    double u = (0.0 - zA) / dz; /* 0..1 along segment */
    if (u < 0.0) u = 0.0;
    if (u > 1.0) u = 1.0;
    return tA + u * (tB - tA);
}

void _start(void) {
    const double T0 = 10.0, T1 = 50.0;
    const int W = SYS->gfx_width();
    const int H = SYS->gfx_height();
    const int gx0 = 60, gx1 = W - 30;
    const int gy0 = 60, gy1 = H - 80;
    const uint32_t bg = 0xFF101018;
    const uint32_t axis = 0xFF808080;
    const uint32_t curve = 0xFF40D0FF;
    const uint32_t hit = 0xFFFF4040;
    const uint32_t txt = 0xFFE8E8E8;

    SYS->gfx_fill_rect(0, 0, W, H, bg);
    SYS->gfx_draw_string_scaled("Riemann Z(t) - collision zeros", 60, 16, 2, txt);
    SYS->gfx_draw_string("approximation by line-axis collision (not a proof of RH)", 60, 40, 0xFFAAAAAA);

    // sample
    enum { NS = 900 };
    static Sample S[NS];
    double zmin = 1e30, zmax = -1e30;
    for (int i = 0; i < NS; i++) {
        double t = T0 + (T1 - T0) * (double)i / (double)(NS - 1);
        double z = hardy_Z(t);
        S[i].t = t; S[i].z = z;
        if (z < zmin) zmin = z;
        if (z > zmax) zmax = z;
    }
    if (zmax - zmin < 1e-9) { zmax = zmin + 1.0; }
    // lil pad
    double pad = (zmax - zmin) * 0.1;
    zmin -= pad; zmax += pad;

    // axis
    int y0ax = map_y(0.0, zmin, zmax, gy0, gy1);
    SYS->gfx_fill_rect(gx0, y0ax, gx1 - gx0, 1, axis);
    SYS->gfx_draw_string("Z=0", 20, y0ax - 4, axis);
    // box
    SYS->gfx_draw_rect(gx0, gy0, gx1 - gx0, gy1 - gy0, 0xFF505060);

    // curve
    for (int i = 1; i < NS; i++) {
        int xA = map_x(S[i-1].t, T0, T1, gx0, gx1);
        int yA = map_y(S[i-1].z, zmin, zmax, gy0, gy1);
        int xB = map_x(S[i].t,   T0, T1, gx0, gx1);
        int yB = map_y(S[i].z,   zmin, zmax, gy0, gy1);
        draw_line(xA, yA, xB, yB, curve);
    }

    // find hits
    SYS->puts("Riemann zeta zeros - collision method\n");
    SYS->puts("approximate intersection of Z(t) segment with Z=0\n");
    SYS->puts("fractions shown in base 12 (3 digits)\n\n");

    int found = 0;
    int label_y = gy1 + 12;
    for (int i = 1; i < NS && found < 12; i++) {
        double a = S[i-1].z, b = S[i].z;
        if ((a <= 0.0 && b >= 0.0) || (a >= 0.0 && b <= 0.0)) {
            
            double tcol = collide_axis(S[i-1].t, a, S[i].t, b);
            // make it a bit better
            double lo = S[i-1].t, hi = S[i].t;
            double flo = a, fhi = b;
            for (int r = 0; r < 40; r++) {
                double denom = (fhi - flo);
                double mid = (my_abs(denom) > 1e-18) ? (lo + (hi - lo) * (0.0 - flo) / denom) : ((lo + hi) * 0.5);
                if (mid <= lo || mid >= hi) mid = (lo + hi) * 0.5;
                double fm = hardy_Z(mid);
                if ((flo <= 0.0 && fm >= 0.0) || (flo >= 0.0 && fm <= 0.0)) { hi = mid; fhi = fm; }
                else { lo = mid; flo = fm; }
            }
            double tzero = (lo + hi) * 0.5;

            int xz = map_x(tzero, T0, T1, gx0, gx1);
            int xc = map_x(tcol, T0, T1, gx0, gx1);
            // mark hit
            SYS->gfx_fill_rect(xz - 1, y0ax - 10, 3, 21, hit);
            SYS->gfx_fill_circle(xz, y0ax, 4, hit);
            // highlight hit seg
            int xA = map_x(S[i-1].t, T0, T1, gx0, gx1);
            int yA = map_y(S[i-1].z, zmin, zmax, gy0, gy1);
            int xB = map_x(S[i].t,   T0, T1, gx0, gx1);
            int yB = map_y(S[i].z,   zmin, zmax, gy0, gy1);
            draw_line(xA, yA, xB, yB, 0xFFFFFF00);

            // white=raw red=refined
            SYS->gfx_fill_rect(xc - 1, y0ax - 6, 3, 13, 0xFFFFFFFF);

            SYS->puts("collision[");
            printf("%d", found);
            SYS->puts("] raw=");
            print_fixed12_3(tcol);
            SYS->puts(" refined=");
            print_fixed12_3(tzero);
            C zv = zeta(tzero);
            SYS->puts("  |zeta|~");
            print_fixed12_3(my_sqrt(cabs2(zv)));
            SYS->puts("\n");

            // label
            if (label_y < H - 16) {
                SYS->gfx_draw_string("t=", xz - 10, y0ax + 14 + (found % 2) * 12, hit);
                char idx[2] = {(char)('0' + (found % 10)), 0};
                SYS->gfx_draw_string(idx, xz + 12, y0ax + 14 + (found % 2) * 12, hit);
            }
            found++;
        }
    }

    SYS->puts("\nfound=");
    printf("%d", found);
    SYS->puts(" collisions in t=[10,50]\n");
    SYS->puts("zeta:done\n");

    SYS->gfx_draw_string("red = axis collision, yellow = colliding segment", 60, H - 28, 0xFFCCCCCC);
    SYS->gfx_draw_string("press any key to exit", 60, H - 14, 0xFF888888);
    SYS->gfx_present();

    // wait key or auto exit
    for (int i = 0; i < 300; i++) { /* ~4.8s */
        EFI_INPUT_KEY k;
        if (SYS->read_key(&k) == 0) break;
        SYS->delay(16);
    }
    SYS->prog_exit();
}
