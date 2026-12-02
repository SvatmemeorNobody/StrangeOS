 

int garr[8] = {1, 2, 3, 4, 5, 6, 7, 8};
char gstr[] = "hello, world";
int gzero[16];
int *gptr = garr + 2;

int sum_array(int *p, int n) {
    int i, s = 0;
    for (i = 0; i < n; i++)
        s += p[i];
    return s;
}

int *mid(int *p) { return p + 4; }

int deref(int **pp) { return **pp; }

int main(void) {
    int local[4];
    int i;
    for (i = 0; i < 4; i++)
        local[i] = i * 2;
    int *q = mid(local);
    int *r = &local[1];
    int s = sum_array(local, 4) + sum_array(garr, 8) + *q + *r + *gptr;
    for (i = 0; i < 16; i++)
        gzero[i] = i;
    int *lp = &gzero[2];
    return s + gzero[3] + gstr[0] + deref(&lp);
}
