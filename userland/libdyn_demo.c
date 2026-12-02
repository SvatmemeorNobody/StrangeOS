 

typedef unsigned long long u64;

 
u64 dyn_bind(const char *name);

 
u64 g_dyn_counter = 0;
static char g_dyn_tag[8] = "DYNLIB";

 
extern void host_note(const char *msg);

 
extern unsigned long long dyn_base_mix(unsigned long long, unsigned long long);
extern unsigned long long dyn_base_mul(unsigned long long, unsigned long long);
extern unsigned long long dyn_base_calls(unsigned long long);

int dyn_add(int a, int b) { return a + b; }
int dyn_mul(int a, int b) { return a * b; }

 
void dyn_ping(void) { host_note("libdyn_demo: ping"); }

 
int dyn_score(int n) {
    g_dyn_counter += (u64)n;
    dyn_ping();
    return (int)g_dyn_counter;
}

const char *dyn_tag(void) { return g_dyn_tag; }

 
int dyn_via_base(int a, int b) {
    int r = (int)dyn_base_mix((u64)a, (u64)b) + (int)dyn_base_mul((u64)a, (u64)b);
    dyn_base_calls(3);
    return r;
}