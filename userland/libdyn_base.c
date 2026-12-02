 

typedef unsigned long long u64;

 
void host_note(const char *msg);

 
u64 dyn_base_mix(u64 a, u64 b);
u64 dyn_base_mul(u64 a, u64 b);

static char g_base_tag[12] = "BASE";

 
u64 g_base_calls = 0;

const char *dyn_base_tag(void) { return g_base_tag; }

u64 dyn_base_add(u64 a, u64 b) { return a + b; }
u64 dyn_base_mul(u64 a, u64 b) { return a * b; }
u64 dyn_base_mix(u64 a, u64 b) { return a * 3 + b * 5; }

 
u64 dyn_base_calls(u64 n) {
    g_base_calls += n;
    host_note("libdyn_base: called");
    return g_base_calls;
}