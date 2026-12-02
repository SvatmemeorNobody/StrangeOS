 

int loops(void) {
    int i, s = 0;
    for (i = 0; i < 10; i++) {
        if (i == 3) continue;
        if (i == 8) break;
        s += i;
    }
    int j = 0;
    while (j < 5) {
        s += j;
        j++;
    }
    int k = 0;
    do {
        s += k;
        k++;
    } while (k < 4);
    return s;
}

int nested(int n) {
    int i, j, s = 0;
    for (i = 0; i < n; i++) {
        for (j = 0; j < n; j++) {
            if (j == 3) continue;
            s += i * j;
        }
    }
    return s;
}

int main(void) { return loops() + nested(6); }
