 

int g1 = 1;
int g2 = 2;
int *gp = &g1;
char *msg = "a string literal";
int arr[4] = {9, 8, 7, 6};
static int sg = 5;
int tent;
int zero_init;

const char *const cmsg = "constant";

int *retptr(void) { return &g2; }

int main(void) {
    int local = g1 + g2 + sg + tent + zero_init;
    const char *p = msg;
    int *q = retptr();
    return local + arr[2] + *gp + p[0] + *q + cmsg[0];
}
