 

typedef unsigned long long u64;
typedef int i32;
typedef unsigned int u32;

 

static float sqrtf_(float x) {
     
    if (x <= 0.0f) return 0.0f;
    float g = x > 1.0f ? x * 0.5f : (x + 1.0f) * 0.5f;
    for (int i = 0; i < 12; i++) g = 0.5f * (g + x / g);
    return g;
}

static float cosf_(float x) {
     
    while (x > 3.14159265f) x -= 6.28318530f;
    while (x < -3.14159265f) x += 6.28318530f;
    float x2 = x * x;
    return 1.0f - x2 * 0.5f + x2 * x2 * (1.0f/24.0f) - x2*x2*x2 * (1.0f/720.0f);
}
static float sinf_(float x) {
    while (x > 3.14159265f) x -= 6.28318530f;
    while (x < -3.14159265f) x += 6.28318530f;
    float x2 = x * x;
    return x - x * x2 * (1.0f/6.0f) + x * x2 * x2 * (1.0f/120.0f)
             - x * x2 * x2 * x2 * (1.0f/5040.0f);
}
static float tanf_(float x) {
     
    float c = cosf_(x);
    if (c > -1e-6f && c < 1e-6f) c = (c < 0.0f) ? -1e-6f : 1e-6f;
    return sinf_(x) / c;
}

 

typedef struct { float m[4][4]; } Mat4;

static Mat4 mat4_identity(void) {
    Mat4 r;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            r.m[i][j] = (i == j) ? 1.0f : 0.0f;
    return r;
}

static Mat4 mat4_mul(Mat4 a, Mat4 b) {
    Mat4 r;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float s = 0.0f;
            for (int k = 0; k < 4; k++) s += a.m[i][k] * b.m[k][j];
            r.m[i][j] = s;
        }
    return r;
}

 
static void mat4_apply(Mat4 m, float *x, float *y, float *z, float *w) {
    float nx = x[0]*m.m[0][0] + y[0]*m.m[1][0] + z[0]*m.m[2][0] + w[0]*m.m[3][0];
    float ny = x[0]*m.m[0][1] + y[0]*m.m[1][1] + z[0]*m.m[2][1] + w[0]*m.m[3][1];
    float nz = x[0]*m.m[0][2] + y[0]*m.m[1][2] + z[0]*m.m[2][2] + w[0]*m.m[3][2];
    float nw = x[0]*m.m[0][3] + y[0]*m.m[1][3] + z[0]*m.m[2][3] + w[0]*m.m[3][3];
    *x = nx; *y = ny; *z = nz; *w = nw;
}

 
static Mat4 mat4_rot(float ry, float rx) {
    Mat4 r = mat4_identity();
    float cy = cosf_(ry), sy = sinf_(ry);
    float cx = cosf_(rx), sx = sinf_(rx);
    /* Y rotation */
    r.m[0][0] =  cy; r.m[0][2] = -sy;
    r.m[2][0] =  sy; r.m[2][2] =  cy;
    /* X rotation */
    Mat4 x = mat4_identity();
    x.m[1][1] = cx; x.m[1][2] = -sx;
    x.m[2][1] = sx; x.m[2][2] =  cx;
    return mat4_mul(x, r);
}

 
static Mat4 mat4_perspective(float fov, float aspect, float znear, float zfar) {
    Mat4 r;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) r.m[i][j] = 0.0f;
    float f = 1.0f / tanf_(fov * 0.5f);
    r.m[0][0] = f / aspect;
    r.m[1][1] = f;
    r.m[2][2] = (zfar + znear) / (znear - zfar);
    r.m[2][3] = -1.0f;
    r.m[3][2] = (2.0f * zfar * znear) / (znear - zfar);
    return r;
}

/* Translate by (tx,ty,tz). */
static Mat4 mat4_translate(float tx, float ty, float tz) {
    Mat4 r = mat4_identity();
    r.m[0][3] = tx; r.m[1][3] = ty; r.m[2][3] = tz;
    return r;
}

 

typedef struct {
    float x[3], y[3], z[3];   /* screen x, screen y, 1/w */
    float r[3], g[3], b[3];   /* vertex colour, interpolated */
} Tri;

 
 
static u32 chan(float v) {
    if (v <= 0.0f) return 0;
    if (v >= 1.0f) return 255;
    return (u32)(v * 255.0f);
}

static void tri_raster(u32 *fb, u32 stride, float *zb,
                       int W, int H, const Tri *t) {
     
    float minx = t->x[0], maxx = t->x[0];
    float miny = t->y[0], maxy = t->y[0];
    for (int i = 1; i < 3; i++) {
        if (t->x[i] < minx) minx = t->x[i];
        if (t->x[i] > maxx) maxx = t->x[i];
        if (t->y[i] < miny) miny = t->y[i];
        if (t->y[i] > maxy) maxy = t->y[i];
    }
    if (maxx < 0.0f || maxy < 0.0f || minx >= (float)W || miny >= (float)H) return;
    if (minx < 0.0f) minx = 0.0f;
    if (miny < 0.0f) miny = 0.0f;
    if (maxx >= (float)W) maxx = (float)W - 1.0f;
    if (maxy >= (float)H) maxy = (float)H - 1.0f;

     
    float area = (t->x[1]-t->x[0])*(t->y[2]-t->y[0])
               - (t->x[2]-t->x[0])*(t->y[1]-t->y[0]);
    if (area > -1e-9f && area < 1e-9f) return;   /* degenerate */
    float inv = 1.0f / area;

    int x0 = (int)minx, x1 = (int)maxx;
    int y0 = (int)miny, y1 = (int)maxy;

    for (int py = y0; py <= y1; py++) {
        for (int px = x0; px <= x1; px++) {
            float fx = (float)px + 0.5f, fy = (float)py + 0.5f;
             
            float w0 = ((t->x[1]-fx)*(t->y[2]-fy) - (t->x[2]-fx)*(t->y[1]-fy)) * inv;
            float w1 = ((t->x[2]-fx)*(t->y[0]-fy) - (t->x[0]-fx)*(t->y[2]-fy)) * inv;
            float w2 = 1.0f - w0 - w1;
            if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;

             
            float iz = w0*t->z[0] + w1*t->z[1] + w2*t->z[2];
            int idx = py * (int)stride + px;
            if (iz <= zb[idx]) continue;          /* occluded */

            float r = w0*t->r[0] + w1*t->r[1] + w2*t->r[2];
            float g = w0*t->g[0] + w1*t->g[1] + w2*t->g[2];
            float b = w0*t->b[0] + w1*t->b[1] + w2*t->b[2];

            zb[idx] = iz;
             
            fb[idx] = 0xFF000000u
                    | (chan(r) << 16) | (chan(g) << 8) | chan(b);
        }
    }
}

 

static const float CUBE[8][3] = {
    {-1,-1,-1}, { 1,-1,-1}, { 1, 1,-1}, {-1, 1,-1},
    {-1,-1, 1}, { 1,-1, 1}, { 1, 1, 1}, {-1, 1, 1},
};
 
static const int CUBE_FACES[12][3] = {
    {0,1,2},{0,2,3},   /* back  */
    {5,4,7},{5,7,6},   /* front */
    {4,0,3},{4,3,7},   /* left  */
    {1,5,6},{1,6,2},   /* right */
    {3,2,6},{3,6,7},   /* top   */
    {4,5,1},{4,1,0},   /* bottom*/
};

 
static const float LIGHT[3] = { 0.4f, 0.6f, -0.7f };  /* toward viewer-ish */

void sw3d_render_cube(u32 *fb, u32 stride, float *zb,
                      int W, int H, float angle) {
    float aspect = (float)W / (float)H;
    Mat4 proj  = mat4_perspective(1.1f, aspect, 0.1f, 100.0f);
    Mat4 view  = mat4_translate(0.0f, 0.0f, -4.0f);
    Mat4 model = mat4_rot(angle * 0.7f, angle);

     
    Mat4 mvp = mat4_mul(mat4_mul(view, model), proj);

    float cx = (float)W * 0.5f, cy = (float)H * 0.5f;
    float scale = (float)H * 0.32f;

    for (int f = 0; f < 12; f++) {
        int a = CUBE_FACES[f][0], b = CUBE_FACES[f][1], c = CUBE_FACES[f][2];

         
        float e1[3], e2[3];
        for (int k = 0; k < 3; k++) {
            e1[k] = CUBE[b][k] - CUBE[a][k];
            e2[k] = CUBE[c][k] - CUBE[a][k];
        }
        float n[3] = {
            e1[1]*e2[2] - e1[2]*e2[1],
            e1[2]*e2[0] - e1[0]*e2[2],
            e1[0]*e2[1] - e1[1]*e2[0],
        };
        float nl = sqrtf_(n[0]*n[0] + n[1]*n[1] + n[2]*n[2]);
        if (nl < 1e-6f) continue;
        for (int k = 0; k < 3; k++) n[k] /= nl;

         
        float ln = LIGHT[0]*n[0] + LIGHT[1]*n[1] + LIGHT[2]*n[2];
        float lam = ln > 0.0f ? ln : 0.0f;
        float shade = 0.25f + 0.75f * lam;      /* ambient + diffuse */

         
        static const float FACE_R[6] = {0.9f,0.9f,0.5f,0.5f,0.9f,0.5f};
        static const float FACE_G[6] = {0.3f,0.6f,0.9f,0.5f,0.5f,0.9f};
        static const float FACE_B[6] = {0.3f,0.9f,0.9f,0.9f,0.5f,0.3f};
        int fc = f / 2;

        Tri t;
        int idx[3] = {a, b, c};
        for (int k = 0; k < 3; k++) {
            float x = CUBE[idx[k]][0], y = CUBE[idx[k]][1], z = CUBE[idx[k]][2];
            float w = 1.0f;
            mat4_apply(mvp, &x, &y, &z, &w);

             
            if (w <= 0.01f) { t.z[0] = 0.0f; break; }

            float invw = 1.0f / w;
            t.x[k] = cx + x * invw * scale;
            t.y[k] = cy - y * invw * scale;
            t.z[k] = invw;
            t.r[k] = FACE_R[fc] * shade;
            t.g[k] = FACE_G[fc] * shade;
            t.b[k] = FACE_B[fc] * shade;
        }
        if (t.z[0] == 0.0f && t.z[1] == 0.0f && t.z[2] == 0.0f) continue;

        tri_raster(fb, stride, zb, W, H, &t);
    }
}

 
void sw3d_begin_frame(u32 *fb, u32 stride, float *zb, int W, int H, u32 bg) {
    (void)W;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < (int)stride; x++) {
            fb[y * (int)stride + x] = bg;
            zb[y * (int)stride + x] = 0.0f;
        }
}
/* ---- camera / target API ---- */
void sw3d_camera_set(int W, int H, float ex, float ey, float ez,
                     float yaw, float pitch, float fov);
void sw3d_target_set(u32 *fb, u32 stride, float *zb, int W, int H);
void sw3d_quad_world(const float p[4][3], float r, float g, float b);
 
void sw3d_plane_z(float x0, float y0, float x1, float y1, float z,
                  float r, float g, float b);
void sw3d_plane_y(float x0, float z0, float x1, float z1, float y,
                  float r, float g, float b);

/* ================================================================
 * A camera, and world-space quads.
 *
 * sw3d_render_cube above hardcodes a model matrix and a fixed camera 4 units
 * back, which is all a spinning cube on a black field needs. Anything you can
 * walk around in needs three things that are not there: a view transform from
 * eye and angles, geometry supplied in world coordinates, and near-plane
 * clipping so a wall you have walked past does not smear across the screen.
 *
 * The camera is module state rather than a parameter because this is a
 * renderer library and a program sets it once per frame; threading a 4x4
 * through every draw call would be ceremony. It is not reentrant, which for a
 * single-threaded .self is a property rather than a limitation.
 * ================================================================ */

 
typedef struct { float x, y, z, w; } V4;

static u32   *g_fb;
static u32    g_stride;
static float *g_zb;
static int    g_W, g_H;
static Mat4   g_viewproj;
static float  g_zoom;     /* pixels per unit at w == 1 */

void sw3d_camera_set(int W, int H, float ex, float ey, float ez,
                     float yaw, float pitch, float fov) {
    g_W = W; g_H = H;
    g_zoom = (float)H * 0.5f;

    Mat4 proj = mat4_perspective(fov, (float)W / (float)H, 0.05f, 400.0f);

     
    Mat4 ry = mat4_identity();
    float cy = cosf_(-yaw), sy = sinf_(-yaw);
    ry.m[0][0] =  cy; ry.m[0][2] = -sy;
    ry.m[2][0] =  sy; ry.m[2][2] =  cy;

    Mat4 rx = mat4_identity();
    float cp = cosf_(-pitch), sp = sinf_(-pitch);
    rx.m[1][1] =  cp; rx.m[1][2] = -sp;
    rx.m[2][1] =  sp; rx.m[2][2] =  cp;

     
    g_viewproj = mat4_mul(mat4_mul(mat4_mul(mat4_translate(-ex, -ey, -ez),
                                           ry), rx), proj);
}

 
void sw3d_target_set(u32 *fb, u32 stride, float *zb, int W, int H) {
    g_fb = fb; g_stride = stride; g_zb = zb; g_W = W; g_H = H;
}

 
static int clip_near(const V4 *in, int n, V4 *out) {
    const float eps = 0.02f;
    V4 tmp[8];
    int m = 0;
    for (int i = 0; i < n; i++) {
        V4 a = in[i];
        V4 b = in[(i + 1) % n];
        int ain = a.w >= eps, bin = b.w >= eps;
        if (ain) tmp[m++] = a;
        if (ain != bin && m < 8) {
            float t = (eps - a.w) / (b.w - a.w);
            V4 v;
            v.x = a.x + (b.x - a.x) * t;
            v.y = a.y + (b.y - a.y) * t;
            v.z = a.z + (b.z - a.z) * t;
            v.w = eps;
            tmp[m++] = v;
        }
        if (m >= 8) break;
    }
    for (int i = 0; i < m; i++) out[i] = tmp[i];
    return m;
}

 
void sw3d_quad_world(const float p[4][3], float r, float g, float b) {
    if (!g_fb) return;

    V4 clip[4], poly[8];
    for (int i = 0; i < 4; i++) {
        float x = p[i][0], y = p[i][1], z = p[i][2], w = 1.0f;
        mat4_apply(g_viewproj, &x, &y, &z, &w);
        clip[i].x = x; clip[i].y = y; clip[i].z = z; clip[i].w = w;
    }

    int n = clip_near(clip, 4, poly);
    if (n < 3) return;

     
    float sx[4], sy[4], sz[4];
    float cx = (float)g_W * 0.5f, cy = (float)g_H * 0.5f;
    for (int i = 0; i < n; i++) {
        float iw = 1.0f / poly[i].w;
        sx[i] = cx + poly[i].x * iw * g_zoom;
        sy[i] = cy - poly[i].y * iw * g_zoom;
        sz[i] = iw;
    }

    for (int k = 1; k + 1 < n; k++) {
        Tri f;
        const int idx[3] = { 0, k, k + 1 };
        for (int i = 0; i < 3; i++) {
            int j = idx[i];
            f.x[i] = sx[j]; f.y[i] = sy[j]; f.z[i] = sz[j];
            f.r[i] = r; f.g[i] = g; f.b[i] = b;
        }
        tri_raster(g_fb, g_stride, g_zb, g_W, g_H, &f);
    }
}

 
void sw3d_plane_z(float x0, float y0, float x1, float y1, float z,
                  float r, float g, float b) {
    float p[4][3] = {
        { x0, y0, z }, { x1, y0, z }, { x1, y1, z }, { x0, y1, z },
    };
    sw3d_quad_world(p, r, g, b);
}

 
void sw3d_plane_y(float x0, float z0, float x1, float z1, float y,
                  float r, float g, float b) {
    float p[4][3] = {
        { x0, y, z0 }, { x1, y, z0 }, { x1, y, z1 }, { x0, y, z1 },
    };
    sw3d_quad_world(p, r, g, b);
}
