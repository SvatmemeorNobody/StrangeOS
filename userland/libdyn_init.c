 

typedef unsigned long long u64;

void host_note(const char *msg);

 
static char g_a[8] = "AAAA";
static char g_b[8] = "BBBB";
static char g_c[8] = "CCCC";
static char g_d[8] = "DDDD";
static char g_e[8] = "EEEE";

 
const char *g_table[5] = { g_a, g_b, g_c, g_d, g_e };

 
u64 g_init_ran = 0;
 
u64 g_init_saw_ptr = 0;

static void ctor(void) {
    g_init_ran++;
     
    g_init_saw_ptr = (u64)(unsigned long)g_table[0];
    host_note("libdyn_init: constructor ran");
}

 
__attribute__((section(".init_array"), used))
static void (*g_ctor_entry)(void) = ctor;

const char *dyn_init_a(void) { return g_a; }
const char *dyn_init_b(void) { return g_b; }
const char *dyn_init_c(void) { return g_c; }
const char *dyn_init_d(void) { return g_d; }
const char *dyn_init_e(void) { return g_e; }

 
u64 dyn_init_saw(void) { return g_init_saw_ptr; }
u64 dyn_init_ran(void) { return g_init_ran; }
u64 dyn_init_table0(void) { return (u64)(unsigned long)g_table[0]; }
u64 dyn_init_table4(void) { return (u64)(unsigned long)g_table[4]; }
 
const char *const *dyn_init_table(void) { return g_table; }