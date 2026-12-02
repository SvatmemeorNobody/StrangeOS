 

int classify(int x) {
    switch (x) {
    case 0:
        return 10;
    case 1:
    case 2:
        return 20;
    case 100 ... 105:
        return 30;
    default:
        return 40;
    }
}

long lswitch(long x) {
    switch (x) {
    case 1L:
        return 1L;
    case 1000000000000L:
        return 2L;
    default:
        return 3L;
    }
}

int sparse(int x) {
    int r = 0;
    switch (x) {
    case 1: r = 1; break;
    case 1000: r = 2; break;
    case 1000000: r = 3; break;
    default: r = 4; break;
    }
    return r;
}

int main(void) {
    int t = 0;
    t += classify(0);
    t += classify(2);
    t += classify(102);
    t += classify(999);
    t += (int)lswitch(1000000000000L);
    t += sparse(1000);
    return t;
}
