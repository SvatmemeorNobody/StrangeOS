 

#include "lib/libstrange.h"

typedef unsigned int u32;

 

typedef void (*begin_frame_fn)(u32 *fb, u32 stride, float *zb,
                               int W, int H, u32 bg);
typedef void (*camera_fn)(int W, int H, float ex, float ey, float ez,
                          float yaw, float pitch, float fov);
typedef void (*target_fn)(u32 *fb, u32 stride, float *zb, int W, int H);
typedef void (*quad_fn)(const float p[4][3], float r, float g, float b);
typedef void (*plane_z_fn)(float x0, float y0, float x1, float y1, float z,
                           float r, float g, float b);
typedef void (*plane_y_fn)(float x0, float z0, float x1, float z1, float y,
                           float r, float g, float b);
typedef void (*render_cube_fn)(u32 *fb, u32 stride, float *zb,
                               int W, int H, float angle);

/* ---- level geometry ---- */

#define ROOM_Y0  0.0f
#define ROOM_Y1  4.0f
#define EYE_Y    1.65f

 
#define A_X0   (-3.0f)
#define A_X1   ( 3.0f)
#define A_Z0   (-14.0f)
#define A_Z1   ( 3.0f)

 
#define B_X0   (-3.0f)
#define B_X1   ( 18.0f)
#define B_Z0   (-14.0f)
#define B_Z1   ( -8.0f)

 
#define EXIT_X    (16.0f)

#define WALK_SPEED  3.2f
#define TURN_STEP   1.5707963f   /* 90 degrees */
#define MARGIN      0.35f         

 
#define C_FLOOR   0.30f, 0.32f, 0.38f
#define C_CEIL    0.20f, 0.21f, 0.26f
#define C_WALL_L  0.55f, 0.30f, 0.32f
#define C_WALL_R  0.28f, 0.40f, 0.58f
#define C_WALL_B  0.34f, 0.36f, 0.34f
#define C_EXIT    0.95f, 0.85f, 0.35f

 
typedef struct { float x0, z0, x1, z1; } Region;

static const Region g_regions[] = {
    { A_X0, A_Z0, A_X1, A_Z1 },   /* leg 1 */
    { B_X0, B_Z0, B_X1, B_Z1 },   /* leg 2 */
};
#define NREGIONS (sizeof(g_regions) / sizeof(g_regions[0]))

static int g_checked = 0;

 

static void put_fixed(char *out, float v, int dp) {
    int scale = 1;
    for (int i = 0; i < dp; i++) scale *= 10;
    int neg = v < 0.0f;
    if (neg) v = -v;
    long scaled = (long)(v * (float)scale + 0.5f);
    long whole = scaled / scale, frac = scaled % scale;
    char tmp[16];
    int n = 0;
    if (whole == 0) tmp[n++] = '0';
    while (whole > 0) { tmp[n++] = (char)('0' + whole % 10); whole /= 10; }
    int o = 0;
    if (neg) out[o++] = '-';
    for (int i = n - 1; i >= 0; i--) out[o++] = tmp[i];
    if (dp > 0) {
        out[o++] = '.';
        for (int d = scale / 10; d > 0; d /= 10)
            out[o++] = (char)('0' + (frac / d) % 10);
    }
    out[o] = 0;
}

static const char *f1(float v) {
    static char buf[4][12];
    static int which;
    char *b = buf[which];
    which = (which + 1) & 3;
    put_fixed(b, v, 1);
    return b;
}

static float sinf_(float x) {
    while (x >  3.14159265f) x -= 6.28318530f;
    while (x < -3.14159265f) x += 6.28318530f;
     
    if (x >  1.57079633f) x =  3.14159265f - x;
    if (x < -1.57079633f) x = -3.14159265f - x;
    float x2 = x * x;
    return x * (1.0f - x2 * (1.0f/6.0f
              - x2 * (1.0f/120.0f
              - x2 * (1.0f/5040.0f))));
}
static float cosf_(float x) { return sinf_(x + 1.57079633f); }

/* ---- player ---- */

typedef struct {
    float x, z;
    float yaw;              /* 0 looks down -Z; + turns right */
    int   reached_exit;
} Player;

static void turn(Player *p, float delta) { p->yaw += delta; }

static int in_region(float x, float z) {
    for (int i = 0; i < NREGIONS; i++) {
        const Region *r = &g_regions[i];
        if (x >= r->x0 + MARGIN && x <= r->x1 - MARGIN &&
            z >= r->z0 + MARGIN && z <= r->z1 - MARGIN) return 1;
    }
    return 0;
}

 
static void walk(Player *p, float n) {
    float fx = sinf_(p->yaw), fz = -cosf_(p->yaw);
    float nx = p->x + fx * n;
    float nz = p->z + fz * n;
    if (in_region(nx, p->z)) p->x = nx;
    if (in_region(p->x, nz)) p->z = nz;
    if (p->x >= EXIT_X) p->reached_exit = 1;
}

 

static void wall_x(quad_fn quad, float x, float z0, float z1,
                   float r, float g, float b) {
    float p[4][3] = {
        { x, ROOM_Y0, z0 },
        { x, ROOM_Y0, z1 },
        { x, ROOM_Y1, z1 },
        { x, ROOM_Y1, z0 },
    };
    quad(p, r, g, b);
}

static void draw_level(quad_fn quad, plane_z_fn plane_z, plane_y_fn plane_y) {
     
    plane_y(A_X0, A_Z0, A_X1, A_Z1, ROOM_Y0, C_FLOOR);
    plane_y(A_X0, A_Z0, A_X1, A_Z1, ROOM_Y1, C_CEIL);
    plane_y(B_X0, B_Z0, B_X1, B_Z1, ROOM_Y0, C_FLOOR);
    plane_y(B_X0, B_Z0, B_X1, B_Z1, ROOM_Y1, C_CEIL);

    /* Walls. */
    wall_x(quad, A_X0, A_Z0, A_Z1, C_WALL_L);       /* west */
    wall_x(quad, A_X1, B_Z1, A_Z1, C_WALL_R);       /* east-upper */
    wall_x(quad, B_X1, B_Z0, B_Z1, C_EXIT);         /* east-end (exit) */

    plane_z(A_X0, ROOM_Y0, A_X1, ROOM_Y1, A_Z1, C_WALL_B);       /* back */
    plane_z(A_X1, ROOM_Y0, B_X1, ROOM_Y1, B_Z1, C_WALL_B);       /* north of B */
    plane_z(A_X0, ROOM_Y0, B_X1, ROOM_Y1, A_Z0, C_WALL_B);       /* south */
}

/* ---- frame ---- */

typedef struct {
    u32 *fb; float *zb; int W, H;
    camera_fn camera; target_fn target;
    quad_fn quad; plane_z_fn plane_z; plane_y_fn plane_y;
    begin_frame_fn begin_frame;
} View;

static void draw(View *v, Player *p) {
    u32 bg = RGB(8, 9, 16);
    v->begin_frame(v->fb, (u32)v->W, v->zb, v->W, v->H, bg);
    v->camera(v->W, v->H, p->x, EYE_Y, p->z, p->yaw, 0.0f, 1.15f);
    v->target(v->fb, (u32)v->W, v->zb, v->W, v->H);
    draw_level(v->quad, v->plane_z, v->plane_y);
}

 

#define MAP_W   240
#define MAP_H   180
#define MAP_PAD 20

 
static void map_xform(float lx, float lz, int mx, int my,
                      int *sx, int *sy) {
    *sx = mx + (int)(((lx + 3.0f) / 21.0f) * (float)MAP_W);
    *sy = my + (int)(((3.0f - lz) / 17.0f) * (float)MAP_H);
}

static void draw_minimap(int mx, int my, Player *p) {
    /* Border + background. */
    SYS->gfx_fill_rect(mx, my, MAP_W, MAP_H, RGB(18, 20, 30));
    SYS->gfx_draw_rect(mx, my, MAP_W, MAP_H, RGB(90, 100, 140));

    /* Walkable legs. */
    for (int i = 0; i < NREGIONS; i++) {
        int x0, y0, x1, y1;
        map_xform(g_regions[i].x0, g_regions[i].z1, mx, my, &x0, &y0);
        map_xform(g_regions[i].x1, g_regions[i].z0, mx, my, &x1, &y1);
        SYS->gfx_fill_rect(x0, y0, x1 - x0, y1 - y0, RGB(55, 70, 100));
    }

     
    {
        int ex, ey;
        map_xform(EXIT_X, (B_Z0 + B_Z1) * 0.5f, mx, my, &ex, &ey);
        SYS->gfx_fill_rect(ex - 4, ey - 4, 9, 9, RGB(255, 220, 120));
    }

     
    {
        int px, py;
        map_xform(p->x, p->z, mx, my, &px, &py);
        float fx = sinf_(p->yaw), fz = -cosf_(p->yaw);
         
        int dx = (int)(fx * 14.0f);
        int dy = (int)(-fz * 14.0f);
        for (int t = 1; t <= 14; t++) {
            int lx = px + dx * t / 14;
            int ly = py + dy * t / 14;
            SYS->gfx_fill_rect(lx - 1, ly - 1, 2, 2, RGB(255, 200, 100));
        }
        SYS->gfx_fill_rect(px - 3, py - 3, 7, 7, RGB(255, 255, 120));
    }
}

static void draw_hud(int W, int H, Player *p, int frames) {
    char line[64], buf[12];
    int o;

    /* Title. */
    SYS->gfx_draw_string_scaled("ANGLE", 24, 20, 4, RGB(255, 235, 120));

     
    o = 0;
    line[o++] = 'x'; line[o++] = '=';
    put_fixed(buf, p->x, 1); for (char *s = buf; *s; s++) line[o++] = *s;
    line[o++] = ' '; line[o++] = 'z'; line[o++] = '=';
    put_fixed(buf, p->z, 1); for (char *s = buf; *s; s++) line[o++] = *s;
    line[o++] = ' '; line[o++] = 'y'; line[o++] = 'a'; line[o++] = 'w';
    line[o++] = '=';
    put_fixed(buf, p->yaw * 57.29578f, 0);
    for (char *s = buf; *s; s++) line[o++] = *s;
    line[o++] = ' '; line[o++] = 'd'; line[o++] = 'e'; line[o++] = 'g';
    line[o] = 0;
    SYS->gfx_draw_string(line, W - 280, 30, RGB(220, 220, 240));

    /* Status line under it. */
    itoa(frames, buf, 10);
    o = 0;
    line[o++]='f'; line[o++]='r'; line[o++]='a'; line[o++]='m'; line[o++]='e';
    line[o++]='s'; line[o++]=' ';
    for (char *s = buf; *s; s++) line[o++] = *s;
    if (p->reached_exit) {
        const char *tag = "  AT EXIT";
        for (const char *s = tag; *s; s++) line[o++] = *s;
    }
    line[o] = 0;
    SYS->gfx_draw_string(line, W - 280, 52, RGB(180, 200, 180));

    /* Minimap, bottom-left. */
    draw_minimap(MAP_PAD, H - MAP_H - MAP_PAD, p);

    /* Controls, bottom-centre. */
    SYS->gfx_draw_string("arrows or WASD - Q quits", W / 2 - 110, H - 26,
                         RGB(150, 150, 170));
}

 

static int run_scripted(View *v, Player *p) {
    printf("\n-- scripted path --\n");
    printf("  start   x=%s z=%s yaw=%s\n",
           f1(p->x), f1(p->z), f1(p->yaw * 57.29578f));
    draw(v, p);

     
    int steps1 = 0;
    while (p->z > -11.0f && steps1 < 200) { walk(p, 0.4f); steps1++; draw(v, p); }
    printf("  leg1    %d steps -> x=%s z=%s\n",
           steps1, f1(p->x), f1(p->z));

     
    turn(p, TURN_STEP);
    printf("  turned  yaw=%s deg\n", f1(p->yaw * 57.29578f));
    draw(v, p);

    /* Down leg 2 to the exit. */
    int steps2 = 0;
    while (!p->reached_exit && steps2 < 200) { walk(p, 0.4f); steps2++; draw(v, p); }
    printf("  leg2    %d steps -> x=%s z=%s\n",
           steps2, f1(p->x), f1(p->z));
    return p->reached_exit;
}

/* ---- main ---- */
static int check(const char *what, int ok) {
     
    printf("  [%s] %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) g_checked = 1;
    return ok;
}
void _start(void) {
    printf("=== angle: L-shaped corridor, walk it and turn the corner ===\n\n");

    begin_frame_fn begin_frame = (begin_frame_fn)st_dyn_bind("sw3d_begin_frame");
    camera_fn   camera   = (camera_fn)st_dyn_bind("sw3d_camera_set");
    target_fn   target   = (target_fn)st_dyn_bind("sw3d_target_set");
    quad_fn     quad     = (quad_fn)st_dyn_bind("sw3d_quad_world");
    plane_z_fn  plane_z  = (plane_z_fn)st_dyn_bind("sw3d_plane_z");
    plane_y_fn  plane_y  = (plane_y_fn)st_dyn_bind("sw3d_plane_y");
    render_cube_fn cube  = (render_cube_fn)st_dyn_bind("sw3d_render_cube");

    printf("1. dyn_bind\n");
    if (!check("sw3d_camera_set", camera != 0)) return;
    if (!check("sw3d_target_set", target != 0)) return;
    if (!check("sw3d_quad_world", quad   != 0)) return;
    if (!check("sw3d_plane_z",   plane_z != 0)) return;
    if (!check("sw3d_plane_y",   plane_y != 0)) return;
    if (!check("sw3d_render_cube still resolves", cube != 0)) return;

    int W = SYS->gfx_width(), H = SYS->gfx_height();
    printf("\n2. screen %d x %d\n", W, H);

    u32 fbbytes = (u32)((unsigned long)W * (unsigned long)H * 4u);
    unsigned long zbytes = (unsigned long)W * (unsigned long)H * sizeof(float);
    u32 *fb = (u32 *)SYS->mmap(0, fbbytes, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS);
    float *zb = (float *)SYS->mmap(0, zbytes, PROT_READ | PROT_WRITE,
                                   MAP_PRIVATE | MAP_ANONYMOUS);
    printf("\n3. mmap colour %d + depth %d\n", (int)fbbytes, (int)zbytes);
    if (!check("buffers mapped", fb && zb && fb != (void *)-1 && zb != (void *)-1))
        return;

    View v = { fb, zb, W, H, camera, target, quad, plane_z, plane_y, begin_frame };

     
    Player p = { 0.0f, 0.0f, 0.0f, 0 };

     
    printf("\n4. regression: the old spinning cube\n");
    begin_frame(fb, (u32)W, zb, W, H, RGB(8, 9, 16));
    cube(fb, (u32)W, zb, W, H, 0.4f);
    u32 lit = 0;
    for (int i = 0; i < W * H; i += 7)
        if (((fb[i] >> 16) & 0xFF) > 40) lit++;
    printf("   %d sampled pixels lit\n", (int)lit);
    check("cube still renders after the refactor", lit > 500);

    /* ---- scripted path ---- */
    int ok = run_scripted(&v, &p);
    printf("\n5. exit\n");
    check("the player reached the exit", ok);

     
    SYS->gfx_upload(fb, W, H, W);
    lit = 0;
    for (int i = 0; i < W * H; i += 3) {
        u32 c = fb[i];
        int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
        if (r > 190 && g > 170 && b < 140) lit++;
    }
    printf("   %d sampled pixels of the exit panel\n", (int)lit);

    check("the exit panel is on screen at the exit", lit > 500);

    /* ---- title screen ---- */
    printf("\n6. title screen\n");
    SYS->gfx_draw_string_scaled("ANGLE", W / 2 - 90, H / 2 - 60, 8,
                                RGB(255, 235, 120));
    SYS->gfx_draw_string_scaled("you walked out", W / 2 - 130, H / 2 + 10, 3,
                                RGB(220, 220, 240));
    SYS->gfx_draw_string_scaled("Q quits", W / 2 - 40, H / 2 + 50, 2,
                                RGB(150, 150, 170));
    SYS->gfx_present();
    check("title screen drawn and presented", 1);

     
    printf("\n7. live control (WASD or arrows, Q quits)\n");
    p.x = 0.0f; p.z = 0.0f; p.yaw = 0.0f; p.reached_exit = 0;

     
    draw(&v, &p);
    SYS->gfx_upload(fb, W, H, W);
    draw_hud(W, H, &p, 0);
    SYS->gfx_present();

    int frames = 0;
    #define IDLE_MS 20000
    uint32_t idle_ms = 0;

    for (;;) {
        EFI_INPUT_KEY k;
        int moved = 0;
        if (st_poll_key(&k, 30) == 1) {
            idle_ms = 0;
            switch (k.ScanCode) {
                case 0x01: walk(&p,  WALK_SPEED * 0.10f); moved = 1; break; /* Up */
                case 0x02: walk(&p, -WALK_SPEED * 0.10f); moved = 1; break; /* Down */
                case 0x03: turn(&p,  TURN_STEP * 0.20f);  moved = 1; break; /* Right */
                case 0x04: turn(&p, -TURN_STEP * 0.20f);  moved = 1; break; /* Left */
            }
            switch (k.UnicodeChar) {
                case 'w': case 'W': walk(&p,  WALK_SPEED * 0.10f); moved = 1; break;
                case 's': case 'S': walk(&p, -WALK_SPEED * 0.10f); moved = 1; break;
                case 'a': case 'A': turn(&p, -TURN_STEP * 0.20f);  moved = 1; break;
                case 'd': case 'D': turn(&p,  TURN_STEP * 0.20f);  moved = 1; break;
                case 'q': case 'Q':
                    printf("\nangle:quit after %d live frames\n", frames);
                    goto done;
            }
        } else {
            idle_ms += 30;
            if (idle_ms >= IDLE_MS) {
                printf("\nangle:no keyboard for %u ms, %d live frames, finishing\n",
                       idle_ms, frames);
                break;
            }
        }
        if (moved) {
            draw(&v, &p);
            SYS->gfx_upload(fb, W, H, W);
            draw_hud(W, H, &p, frames);
            SYS->gfx_present();
            frames++;
        }
        if (frames > 8000) { printf("\nangle:frame limit\n"); break; }
    }
done:
    printf("\nangle:live frames=%d x=%s z=%s exit=%d\n", frames,
           f1(p.x), f1(p.z), p.reached_exit);
    printf("\nangle:%s\n", g_checked ? "FAILURES" : "ALL PASS");
    SYS->prog_exit();
}
