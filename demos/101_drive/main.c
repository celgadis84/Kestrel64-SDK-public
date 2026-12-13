// Demo 101 — circuit race (showcase): six cars race three laps of a 1.2 km hill circuit with a
// covered section, a grandstand and a start gantry. Everything comes from the SDK kits: the
// track is a closed Catmull-Rom spline swept into road, kerbs, verges, armco and embankments
// (k64/geo.h), split into chunks drawn material by material behind a frustum test
// (k64/frustum.h); the cars drive on the same sweep as a collision mesh (k64/col/mesh.h) with the
// arcade model (k64/veh/arcade.h) or, for the player, the simulation model with tyres, engine and
// gearbox (k64/veh/sim.h) at the press of a button. Sky with time of day and weather
// (k64/fx/sky.h, weather.h; rain and gravel cut the grip), a lens flare (k64/fx/flare.h), head / tail /
// brake lights, street lamps with light pools on the asphalt, tyre smoke and wall sparks as glows
// (k64/fx/glow.h), skid marks, a chase camera (k64/cam/chase.h) plus bumper and TV cameras, and
// engine / tyre / wind / rain / crash sound mixed on the RSP (k64/audio.h). Three car classes in
// the spirit of Virtua Racing (stock, sports, formula) with their own top speeds: the setup picks
// course, laps, class, car, colour and level, the rivals are drawn at random from the same class.
//
// Controls: stick steers, A throttle, B brake (reverse when stopped), R handbrake, Z camera
// (chase / bumper / TV), D-pad down arcade / simulation model, C up / down gear (simulation), C left
// weather, C right automatic / manual gearbox, D-pad left / right time of day, START pause,
// L graphics options.
//
// Front end (../common/front.h): title screen "APEX CIRCUIT" over the attract race, main menu with
// arcade race (course, laps, class, car, colour, level, handling, gearbox, weather, time of day),
// championship (three circuits at different hours and weather, points 10 / 8 / 6 / 4 / 2 / 1,
// standings after each race), time attack (no rivals, best lap and session record) and result cards.
//
// Self-test (CPU): the collision sweep matches the track (ground and wall rays), arcade and
// simulation cars settle on the road and accelerate, a wall stops a car, the AI drives a whole lap
// on its own, the engine voice makes sound; on the first frame the road and the player car are on
// screen.
#include <k64/k64.h>
#include <k64/camera.h>
#include <k64/geo.h>
#include <k64/mat.h>
#include <k64/fx.h>
#include <k64/audio.h>
#include <k64/sfx.h>
#include "../common/showcase_music.h"

extern const u8 song[];   // demos/common/music/drive.mid
#include <k64/vehicle.h>
#include <k64/col/mesh.h>
#include "../common/showcase.h"
#include "../common/owncars.h"
#include "../common/front.h"
#include <k64/frustum.h>
#include <k64/lod.h>

#define W        320
#define H        240
#define UNIT     32.f                      // model units per metre (+-1024 m)
#define NEAR     1.f
#define FAR      500.f
#define FOG0     150
#define FOG1     480
#define NCAR     6
#define CLS_RALLY 3
#define NCLS     4                         // car classes
#ifndef START_COURSE
#define START_COURSE 0                     // course on the menu at boot (tests build the others)
#endif
static const int laps_opt[] = { 1, 2, 3, 5, 10 };
static int sel_laps = 2;
#define NLAPS    ((int)K64_ARRAY_LEN(laps_opt))
#define LAPS     (courses[sel_course].stage ? 1 : laps_opt[sel_laps])
#define MAXSEG   200
#define SEGLEN   13.f                      // target segment length, metres (courses of 2-2.5 km fit MAXSEG)
#define CSCALE   2.f                       // control points to metres: corners wide enough to drive at speed
#define CHUNK    4                         // segments per culling chunk (level: chunk pairs)
#define MAXCHUNK (MAXSEG / CHUNK + 1)
#define ROAD_W   7.5f                      // half widths: road, kerb, verge (armco)
#define KERB_W   8.7f
#define WALL_W   16.f
#define TUN_W    11.5f                     // tunnel half width, height
#define TUN_H    6.f
#define GROUND_Y -0.3f
#define NTREE    70
#define NPART    96
#define NSKID    256
#define NMTN     32
#define GRID     16                        // ground tiles per side
#define TILE     50.f
#ifndef START_HOUR
#define START_HOUR 16.5f
#endif
#ifndef START_CAM
#define START_CAM 0
#endif
#ifndef START_WX
#define START_WX -1
#endif

// audio
#define RATE     22050
#define FRAMES   1104                      // ~50 ms, multiple of 4
#define ENG_N    1024                      // engine loop (ENG_F firings)
#define ENG_F    16
#define SQ_N     32
#define NOISE_N  4096
#define HIT_N    5000
#define MAXREC   (K64_MIXER_VOICES * ((FRAMES + 127) / 128) * 5 + (FRAMES + 127) / 128 + 1)

extern u8 t_track[], t_kerb[], t_armco[], t_chequer[], t_grass[], t_concrete[], t_leaves[], t_crowd[], t_tyre[], t_wheel[], t_dirt[];

static k64_sky_t sky;
static k64_weather_t wx;
static k64_glow_t glow;
static k64_glow_batch_t glows;
static k64_flare_t flare;
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[16384] K64_ALIGN(16);

#define V(x, y, z) ((k64_vec3_t){ x, y, z })
static float sat(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }
static float absf(float v) { return v < 0.f ? -v : v; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float minf2(float a, float b) { return a < b ? a : b; }
static float maxf2(float a, float b) { return a > b ? a : b; }
static u32 rgba(float r, float g, float b, float a) {
  return (u32)(sat(r) * 255.f) << 24 | (u32)(sat(g) * 255.f) << 16 | (u32)(sat(b) * 255.f) << 8 | (u32)(sat(a) * 255.f);
}
static k64_vec3_t add(k64_vec3_t a, k64_vec3_t b) { return V(a.x + b.x, a.y + b.y, a.z + b.z); }
static k64_vec3_t sub(k64_vec3_t a, k64_vec3_t b) { return V(a.x - b.x, a.y - b.y, a.z - b.z); }
static k64_vec3_t mul(k64_vec3_t a, float k) { return V(a.x * k, a.y * k, a.z * k); }
static float dot(k64_vec3_t a, k64_vec3_t b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static float wrap_pi(float a) {
  while (a > K64_PI) a -= 2.f * K64_PI;
  while (a < -K64_PI) a += 2.f * K64_PI;
  return a;
}
static float frac(float v) { return v - k64_floorf(v); }
// Road texture coordinates over len metres from s0: the asphalt (make_textures.py) repeats every
// ROAD_TILE metres both ways, 4 times across; the gravel keeps one stretch across and 12 m along.
// Far quads (up to a chunk long) repeat 4x larger: texture coordinates stay within s10.5.
#define ROAD_TILE 3.75f
static void road_uv(float s0, float len, bool gravel, bool far, float uv[4][2]) {
  float tu = gravel || far ? 1.f : 2.f * ROAD_W / ROAD_TILE, tl = gravel ? 12.f : far ? 2.f * ROAD_W : ROAD_TILE;
  float v0 = frac(s0 / tl), v1 = v0 + len / tl;
  uv[0][0] = 0;  uv[0][1] = v0; uv[1][0] = tu; uv[1][1] = v0;
  uv[2][0] = tu; uv[2][1] = v1; uv[3][0] = 0;  uv[3][1] = v1;
}
static u32 rng = 0x13579BDu;
static float rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (float)(rng & 0xFFFF) / 65536.f; }
static float yaw_of(k64_vec3_t f) { return k64_atan2f(f.x, -f.z); }

// car classes: AI cornering (lateral m/s2) and braking (m/s2) for the speed caps, brakes, engine pitch
static const struct { const char *name; float alat, dec, brake, pitch; } cls_info[NCLS] = {
  { "STOCK", 10.f, 11.f, 18.f, 1.f }, { "SPORTS", 12.f, 13.f, 22.f, 1.2f }, { "FORMULA", 16.f, 17.f, 30.f, 1.6f },
  { "RALLY", 11.f, 12.f, 20.f, 1.35f }
};

// ---- materials and geometry pools --------------------------------------------------------------
enum { M_TRACK, M_KERB, M_GRASS, M_ARMCO, M_CONC, M_CHEQ, M_SOLID, M_LEAVES, M_CROWD, M_POOL, M_COUNT };
static const u16 mat_cap[M_COUNT] = { 340, 440, 1250, 620, 520, 24, 1700, 2 * NTREE, 8, 64 };
static k64_tex_t tex[M_COUNT], tyre_tex, wheel_tex, dirt_tex;
static k64_mat_t mats[M_COUNT], mtn_mat, ground_mat, tyre_mat, hub_mat;
static k64_decal_t skids, shadows;        // skid marks (ring, fade after 30 s), blob shadows (per frame)
static k64_geo_t geo[M_COUNT];
#define POOL_Q 5200
static k64_vtx_t *pool_v;                // POOL_Q quads, texture zone (too big for bank 0)
static u32 pool_used;

static void geo_new(k64_geo_t *g, u32 cap) {
  K64_ASSERT(pool_used + cap <= POOL_Q);
  k64_geo_init(g, pool_v + pool_used * 4, cap, UNIT);
  pool_used += cap;
}

// Quad p0..p3 (any winding) turned so its face looks along `face`; uv per corner (repeats) or
// NULL, colour per quad (NULL: the geo colour).
static void quad(k64_geo_t *g, k64_vec3_t p0, k64_vec3_t p1, k64_vec3_t p2, k64_vec3_t p3, const float uv[4][2],
                 const u8 *col, k64_vec3_t face) {
  k64_vec3_t p[4] = { p0, p1, p2, p3 };
  float u[4][2] = { { 0, 1 }, { 1, 1 }, { 1, 0 }, { 0, 0 } };
  if (uv) for (int i = 0; i < 4; i++) { u[i][0] = uv[i][0]; u[i][1] = uv[i][1]; }
  k64_vec3_t n = k64_vec3_cross(sub(p1, p0), sub(p3, p0));
  if (dot(n, face) < 0.f) {   // mirror the corner order (and the uvs with it)
    k64_vec3_t t = p[1]; p[1] = p[3]; p[3] = t;
    for (int k = 0; k < 2; k++) { float s = u[1][k]; u[1][k] = u[3][k]; u[3][k] = s; }
  }
  u8 c[4][4];
  if (col) for (int i = 0; i < 4; i++) { c[i][0] = col[0]; c[i][1] = col[1]; c[i][2] = col[2]; c[i][3] = 255; }
  k64_geo_quad_ex(g, p, u, col ? (const u8(*)[4])c : 0, 0);
}

// ---- track -------------------------------------------------------------------------------------
// Courses: control points (x, height, z); the start line is on the first one and the cars leave
// it towards the second (the reversed course runs the points backwards from the same line).
static const float hill_pts[][3] = {
  { 0, 0, 120 },    { 0, 0, 20 },     { 2, 0.5f, -60 }, { 22, 1.5f, -128 }, { 80, 3.5f, -168 }, { 150, 6, -160 },
  { 198, 8, -112 }, { 210, 8.5f, -40 }, { 172, 6.5f, 8 }, { 122, 4, 32 },  { 108, 3, 90 },     { 148, 2, 150 },
  { 196, 1, 206 },  { 182, 0, 268 },  { 112, 0, 292 },  { 42, 0, 262 },   { 4, 0, 200 },
};
// Ardenne GP: a hilly forest circuit after the classic Belgian layout at about 1/5 scale: the
// hairpin after the line, down to the dip and the steep climb in an S, the long straight to a
// chicane, a second hairpin, the double left, the valley, the fast left back up and the slow
// chicane before the line.
static const float ard_pts[][3] = {
  { 0, 1.5f, 60 },   { 0, 1.5f, -20 },  { 2, 2, -75 },     { 28, 2, -110 },   { 56, 1.5f, -84 },  { 56, 0.8f, -30 },
  { 54, 0, 25 },     { 70, 4, 52 },     { 92, 8, 64 },     { 160, 10, 82 },   { 228, 11, 100 },   { 252, 11, 124 },
  { 248, 10.5f, 150 }, { 266, 10, 176 }, { 300, 9, 200 },  { 312, 8, 242 },   { 280, 7, 262 },    { 220, 5.5f, 252 },
  { 180, 4, 282 },   { 150, 3, 320 },   { 110, 2, 320 },   { 70, 1.5f, 300 }, { 40, 2, 250 },     { 20, 2.5f, 190 },
  { 8, 2, 140 },     { -6, 1.8f, 120 }, { 4, 1.6f, 100 },
};
// Forest stage: a gravel special stage of bends and crests, run once.
static const float stage_pts[][3] = {
  { 0, 2, 60 },     { 0, 2, -20 },    { 10, 3, -70 },   { 40, 5, -95 },   { 80, 6, -90 },   { 100, 5, -60 },
  { 90, 4, -25 },   { 110, 3, 5 },    { 150, 4, 0 },    { 180, 6, -30 },  { 220, 8, -40 },  { 250, 8, -10 },
  { 245, 7, 35 },   { 210, 6, 60 },   { 215, 5, 100 },  { 250, 4, 130 },  { 240, 3, 175 },  { 195, 3, 190 },
  { 160, 4, 160 },  { 120, 5, 150 },  { 85, 4, 180 },   { 50, 3, 200 },   { 20, 2, 170 },   { -5, 2, 130 },
};
#define MAXCTRL 32
typedef struct {
  const char *name;
  const float (*pts)[3];
  int n;
  bool rev;
  float tun_x, tun_z, tun_r;   // covered section: segments within tun_r of this point
  bool dirt, stage;            // gravel surface; one run alone against the clock in sectors
} course_t;
static const course_t courses[] = {
  { "HILL RING", hill_pts, (int)K64_ARRAY_LEN(hill_pts), false, 147.f, 283.f, 30.f, false, false },
  { "HILL RING REV", hill_pts, (int)K64_ARRAY_LEN(hill_pts), true, 147.f, 283.f, 30.f, false, false },
  { "ARDENNE GP", ard_pts, (int)K64_ARRAY_LEN(ard_pts), false, 0.f, 0.f, 0.f, false, false },
  { "FOREST STAGE", stage_pts, (int)K64_ARRAY_LEN(stage_pts), false, 0.f, 0.f, 0.f, true, true },
};
#define NCOURSE ((int)K64_ARRAY_LEN(courses))
static int sel_course = START_COURSE;
// grip on the course's surface by class: rally cars are made for gravel
static float surf_k(int cls) {
  static const float gravel[NCLS] = { 0.7f, 0.65f, 0.55f, 1.f };
  return courses[sel_course].dirt ? gravel[cls] : 1.f;
}

static int nseg;
static float seg_len, track_len;
static k64_vec3_t cc[MAXSEG], tt[MAXSEG], rr[MAXSEG];   // centre, direction, right
static float ss[MAXSEG], vmax_c[NCLS][MAXSEG];                  // distance from the start, AI speed cap
static bool tun[MAXSEG];

static k64_vec3_t ctrl_p(int i) {
  const course_t *co = &courses[sel_course];
  i = (i % co->n + co->n) % co->n;
  if (co->rev) i = (co->n - i) % co->n;
  return mul(V(co->pts[i][0], co->pts[i][1], co->pts[i][2]), CSCALE);
}
static k64_vec3_t catmull(int i, float t) {
  k64_vec3_t p0 = ctrl_p(i - 1), p1 = ctrl_p(i), p2 = ctrl_p(i + 1), p3 = ctrl_p(i + 2);
  float t2 = t * t, t3 = t2 * t;
  k64_vec3_t r;
  r.x = 0.5f * (2.f * p1.x + (-p0.x + p2.x) * t + (2.f * p0.x - 5.f * p1.x + 4.f * p2.x - p3.x) * t2 + (-p0.x + 3.f * p1.x - 3.f * p2.x + p3.x) * t3);
  r.y = 0.5f * (2.f * p1.y + (-p0.y + p2.y) * t + (2.f * p0.y - 5.f * p1.y + 4.f * p2.y - p3.y) * t2 + (-p0.y + 3.f * p1.y - 3.f * p2.y + p3.y) * t3);
  r.z = 0.5f * (2.f * p1.z + (-p0.z + p2.z) * t + (2.f * p0.z - 5.f * p1.z + 4.f * p2.z - p3.z) * t2 + (-p0.z + 3.f * p1.z - 3.f * p2.z + p3.z) * t3);
  return r;
}

// Samples the spline densely, then places nseg centres evenly by arc length.
#define SUB 32
static void build_spline(void) {
  static k64_vec3_t smp[MAXCTRL * SUB + 1];
  static float acc[MAXCTRL * SUB + 1];
  const course_t *co = &courses[sel_course];
  int n = co->n * SUB;
  acc[0] = 0.f;
  for (int i = 0; i <= n; i++) {
    smp[i] = catmull(i / SUB, (float)(i % SUB) / SUB);
    if (i) acc[i] = acc[i - 1] + k64_vec3_len(sub(smp[i], smp[i - 1]));
  }
  track_len = acc[n];
  nseg = (int)(track_len / SEGLEN);
  if (nseg > MAXSEG) nseg = MAXSEG;
  seg_len = track_len / (float)nseg;
  int k = 0;
  for (int i = 0; i < nseg; i++) {
    float s = (float)i * seg_len;
    while (k < n - 1 && acc[k + 1] < s) k++;
    float f = (s - acc[k]) / (acc[k + 1] - acc[k] + 1e-6f);
    cc[i] = add(smp[k], mul(sub(smp[k + 1], smp[k]), f));
    ss[i] = s;
  }
  for (int i = 0; i < nseg; i++) {
    k64_vec3_t d = sub(cc[(i + 1) % nseg], cc[(i + nseg - 1) % nseg]);
    d.y = 0.f;
    tt[i] = k64_vec3_normalize(d);
    rr[i] = V(-tt[i].z, 0, tt[i].x);
    float dx = cc[i].x - co->tun_x * CSCALE, dz = cc[i].z - co->tun_z * CSCALE;
    tun[i] = dx * dx + dz * dz < co->tun_r * co->tun_r * CSCALE * CSCALE;
  }
  // AI speed: what the curvature allows, then braking distance backwards round the loop
  for (int i = 0; i < nseg; i++) {
    float a0 = yaw_of(tt[(i + nseg - 1) % nseg]), a1 = yaw_of(tt[(i + 1) % nseg]);
    float k = absf(wrap_pi(a1 - a0)) / (2.f * seg_len) + 1e-4f;
    for (int c = 0; c < NCLS; c++) vmax_c[c][i] = clampf(k64_sqrtf(cls_info[c].alat * surf_k(c) / k), 12.f, 100.f);
  }
  for (int c = 0; c < NCLS; c++)
    for (int pass = 0; pass < 2; pass++)
      for (int i = nseg - 1; i >= 0; i--) {
        float nx = vmax_c[c][(i + 1) % nseg], lim = k64_sqrtf(nx * nx + 2.f * cls_info[c].dec * surf_k(c) * seg_len);
        if (vmax_c[c][i] > lim) vmax_c[c][i] = lim;
      }
}

static k64_vec3_t lat(int i, float x, float y) { return add(cc[i], add(mul(rr[i], x), V(0, y, 0))); }
static int segi(int i) { return (i % nseg + nseg) % nseg; }

// collision sweep
#define MAXCTRI (MAXSEG * 8)
static k64_vec3_t *cverts;               // MAXCTRI * 3, heap
static u16 *cidx;
static u32 ntri;
static k64_colmesh_t mesh;
#define COLMEM (160 * 1024)
static u8 *colmem;
static u32 col_need;

static void ctri(k64_vec3_t a, k64_vec3_t b, k64_vec3_t c) {
  if (ntri >= MAXCTRI) return;
  u32 v = ntri * 3;
  cverts[v] = a; cverts[v + 1] = b; cverts[v + 2] = c;
  cidx[v] = (u16)v; cidx[v + 1] = (u16)(v + 1); cidx[v + 2] = (u16)(v + 2);
  ntri++;
}
// Collision quad turned to face `face` (the mesh is one-sided).
static void cquad(k64_vec3_t a, k64_vec3_t b, k64_vec3_t c, k64_vec3_t d, k64_vec3_t face) {
  if (dot(k64_vec3_cross(sub(b, a), sub(d, a)), face) < 0.f) { k64_vec3_t t = b; b = d; d = t; }
  ctri(a, b, c);
  ctri(a, c, d);
}

// chunks: per material quad ranges, bounds
static u16 chunk_q[3][M_COUNT][MAXCHUNK + 1];   // [0] common, [1] near-only, [2] far-only starts
static u8 chunk_far[MAXCHUNK];                  // level of each chunk this frame (k64_lod_pick)
// A chunk is near while a 1 m detail at its closest point covers 3.5 pixels or more.
static const k64_lod_t chunk_lod = { 2, { 3.5f }, 0.15f, 1.f };
static u32 chunk_far_n;
static k64_vec3_t chunk_lo[MAXCHUNK], chunk_hi[MAXCHUNK];
static int nchunk;
static k64_vec3_t lamp_head[MAXSEG / 4 + 1];
static int nlamp;
static k64_vec3_t tree_at[NTREE];
static int tree_seg[NTREE], ntree;

static void grow(int c, k64_vec3_t p) {
  if (p.x < chunk_lo[c].x) chunk_lo[c].x = p.x;
  if (p.y < chunk_lo[c].y) chunk_lo[c].y = p.y;
  if (p.z < chunk_lo[c].z) chunk_lo[c].z = p.z;
  if (p.x > chunk_hi[c].x) chunk_hi[c].x = p.x;
  if (p.y > chunk_hi[c].y) chunk_hi[c].y = p.y;
  if (p.z > chunk_hi[c].z) chunk_hi[c].z = p.z;
}

static const u8 dark[3] = { 120, 120, 128 }, tun_lit[3] = { 150, 145, 135 };

// One segment from centre i to i + 1. Pass 0: what every level draws (the covered section) and
// the collision; pass 1: road, kerbs, verges, armco and embankments of the near level.
static void build_segment(int i, int pass) {
  int j = segi(i + 1);
  float k0 = frac(ss[i] / 4.f), k1 = k0 + seg_len / 4.f;
  k64_vec3_t up = V(0, 1, 0);
  bool t = tun[i];
  const u8 *col = t ? dark : 0;
  float ukb[4][2] = { { 0, k0 }, { 1, k0 }, { 1, k1 }, { 0, k1 } };
  if (pass == 1) {
    // road: tiled asphalt (road_uv)
    float uv[4][2];
    road_uv(ss[i], seg_len, courses[sel_course].dirt, false, uv);
    quad(&geo[M_TRACK], lat(i, -ROAD_W, 0), lat(i, ROAD_W, 0), lat(j, ROAD_W, 0), lat(j, -ROAD_W, 0), uv, col, up);
    if (!courses[sel_course].dirt) {
      // markings: edge lines 0.2 m wide, a 0.15 m centre dash over the first half of the segment
      static const u8 paint[3] = { 225, 225, 220 }, paint_t[3] = { 150, 150, 150 };
      const u8 *pc = t ? paint_t : paint;
      for (int s = -1; s <= 1; s += 2) {
        float a = (float)s, e0 = a * (ROAD_W - 0.8f), e1 = a * (ROAD_W - 0.6f);
        quad(&geo[M_SOLID], lat(i, e0, 0.02f), lat(i, e1, 0.02f), lat(j, e1, 0.02f), lat(j, e0, 0.02f), 0, pc, up);
      }
      k64_vec3_t m0 = lat(i, -0.075f, 0.02f), m1 = lat(i, 0.075f, 0.02f);
      k64_vec3_t m2 = mul(add(m1, lat(j, 0.075f, 0.02f)), 0.5f), m3 = mul(add(m0, lat(j, -0.075f, 0.02f)), 0.5f);
      quad(&geo[M_SOLID], m0, m1, m2, m3, 0, pc, up);
    }
    for (int s = -1; s <= 1; s += 2) {
      float a = (float)s;
      quad(&geo[M_KERB], lat(i, a * ROAD_W, 0.02f), lat(i, a * KERB_W, 0.02f), lat(j, a * KERB_W, 0.02f),
           lat(j, a * ROAD_W, 0.02f), ukb, col, up);
      if (t) continue;
      float ug[4][2] = { { 0, k0 }, { (WALL_W - KERB_W) / 4.f, k0 }, { (WALL_W - KERB_W) / 4.f, k1 }, { 0, k1 } };
      quad(&geo[M_GRASS], lat(i, a * KERB_W, 0), lat(i, a * WALL_W, 0), lat(j, a * WALL_W, 0), lat(j, a * KERB_W, 0), ug, 0, up);
      float ua[4][2] = { { k0, 1 }, { k1, 1 }, { k1, 0 }, { k0, 0 } };
      quad(&geo[M_ARMCO], lat(i, a * WALL_W, 0), lat(j, a * WALL_W, 0), lat(j, a * WALL_W, 1.f), lat(i, a * WALL_W, 1.f),
           ua, 0, mul(rr[i], -a));
      // embankment down to the ground
      float hi = cc[i].y - GROUND_Y, hj = cc[j].y - GROUND_Y;
      float ue[4][2] = { { 0, hi / 4.f }, { seg_len / 4.f, hj / 4.f }, { seg_len / 4.f, 0 }, { 0, 0 } };
      quad(&geo[M_GRASS], V(lat(i, a * WALL_W, 0).x, GROUND_Y, lat(i, a * WALL_W, 0).z),
           V(lat(j, a * WALL_W, 0).x, GROUND_Y, lat(j, a * WALL_W, 0).z), lat(j, a * WALL_W, 0), lat(i, a * WALL_W, 0), ue, 0,
           mul(rr[i], a));
    }
    return;
  }
  for (int s = -1; s <= 1; s += 2) {
    float a = (float)s;
    k64_vec3_t in = mul(rr[i], -a), out = mul(rr[i], a);
    if (!t) {
      cquad(lat(i, a * WALL_W, -1.f), lat(j, a * WALL_W, -1.f), lat(j, a * WALL_W, 1.2f), lat(i, a * WALL_W, 1.2f), in);
      continue;
    }
    float ug[4][2] = { { 0, k0 }, { (TUN_W - KERB_W) / 4.f, k0 }, { (TUN_W - KERB_W) / 4.f, k1 }, { 0, k1 } };
    quad(&geo[M_CONC], lat(i, a * KERB_W, 0), lat(i, a * TUN_W, 0), lat(j, a * TUN_W, 0), lat(j, a * KERB_W, 0), ug, col, up);
    float uw[4][2] = { { k0, TUN_H / 4.f }, { k1, TUN_H / 4.f }, { k1, 0 }, { k0, 0 } };
    quad(&geo[M_CONC], lat(i, a * TUN_W, 0), lat(j, a * TUN_W, 0), lat(j, a * TUN_W, TUN_H), lat(i, a * TUN_W, TUN_H),
         uw, tun_lit, in);
    quad(&geo[M_CONC], lat(i, a * (TUN_W + 2.f), GROUND_Y), lat(j, a * (TUN_W + 2.f), GROUND_Y),
         lat(j, a * (TUN_W + 2.f), TUN_H + 0.6f), lat(i, a * (TUN_W + 2.f), TUN_H + 0.6f), uw, 0, out);
    cquad(lat(i, a * TUN_W, -1.f), lat(j, a * TUN_W, -1.f), lat(j, a * TUN_W, TUN_H), lat(i, a * TUN_W, TUN_H), in);
  }
  if (t) {
    // ceiling, grass roof, portals at the ends
    float uc[4][2] = { { 0, k0 }, { 5, k0 }, { 5, k1 }, { 0, k1 } };
    quad(&geo[M_CONC], lat(i, -TUN_W, TUN_H), lat(i, TUN_W, TUN_H), lat(j, TUN_W, TUN_H), lat(j, -TUN_W, TUN_H), uc, dark,
         V(0, -1, 0));
    quad(&geo[M_GRASS], lat(i, -TUN_W - 2.f, TUN_H + 0.6f), lat(i, TUN_W + 2.f, TUN_H + 0.6f), lat(j, TUN_W + 2.f, TUN_H + 0.6f),
         lat(j, -TUN_W - 2.f, TUN_H + 0.6f), uc, 0, up);
    for (int e = 0; e < 2; e++) {
      int at = e ? j : i;
      if (tun[segi(e ? i + 1 : i - 1)]) continue;
      k64_vec3_t face = mul(tt[at], e ? 1.f : -1.f);
      float up2[4][2] = { { 0, 0.5f }, { 6, 0.5f }, { 6, 0 }, { 0, 0 } };
      quad(&geo[M_CONC], lat(at, -TUN_W - 2.f, TUN_H - 0.6f), lat(at, TUN_W + 2.f, TUN_H - 0.6f),
           lat(at, TUN_W + 2.f, TUN_H + 1.2f), lat(at, -TUN_W - 2.f, TUN_H + 1.2f), up2, 0, face);
      for (int s = -1; s <= 1; s += 2)
        quad(&geo[M_CONC], lat(at, (float)s * TUN_W, GROUND_Y), lat(at, (float)s * (TUN_W + 2.f), GROUND_Y),
             lat(at, (float)s * (TUN_W + 2.f), TUN_H), lat(at, (float)s * TUN_W, TUN_H), up2, 0, face);
    }
  }
  // ground under the whole width (walls stop the cars before its edges)
  cquad(lat(i, -WALL_W - 1.f, 0), lat(i, WALL_W + 1.f, 0), lat(j, WALL_W + 1.f, 0), lat(j, -WALL_W - 1.f, 0), up);
}

// Far level of segments i .. i + n (n = 2 only on open track): road, and outside the covered
// section verges, armco and embankments, one quad each per side over the run; no kerbs (the
// verge starts at the road edge).
static void build_far(int i, int n) {
  int j = segi(i + n);
  float len = seg_len * (float)n;
  float k0 = frac(ss[i] / 4.f), k1 = k0 + len / 4.f;
  k64_vec3_t up = V(0, 1, 0);
  bool t = tun[i];
  float uv[4][2];
  road_uv(ss[i], len, courses[sel_course].dirt, true, uv);
  quad(&geo[M_TRACK], lat(i, -ROAD_W, 0), lat(i, ROAD_W, 0), lat(j, ROAD_W, 0), lat(j, -ROAD_W, 0), uv, t ? dark : 0, up);
  if (t) return;
  for (int s = -1; s <= 1; s += 2) {
    float a = (float)s;
    float ug[4][2] = { { 0, k0 }, { (WALL_W - ROAD_W) / 4.f, k0 }, { (WALL_W - ROAD_W) / 4.f, k1 }, { 0, k1 } };
    quad(&geo[M_GRASS], lat(i, a * ROAD_W, 0), lat(i, a * WALL_W, 0), lat(j, a * WALL_W, 0), lat(j, a * ROAD_W, 0), ug, 0, up);
    float ua[4][2] = { { k0, 1 }, { k1, 1 }, { k1, 0 }, { k0, 0 } };
    quad(&geo[M_ARMCO], lat(i, a * WALL_W, 0), lat(j, a * WALL_W, 0), lat(j, a * WALL_W, 1.f), lat(i, a * WALL_W, 1.f),
         ua, 0, mul(rr[i], -a));
    float hi = cc[i].y - GROUND_Y, hj = cc[j].y - GROUND_Y;
    float ue[4][2] = { { 0, hi / 4.f }, { len / 4.f, hj / 4.f }, { len / 4.f, 0 }, { 0, 0 } };
    quad(&geo[M_GRASS], V(lat(i, a * WALL_W, 0).x, GROUND_Y, lat(i, a * WALL_W, 0).z),
         V(lat(j, a * WALL_W, 0).x, GROUND_Y, lat(j, a * WALL_W, 0).z), lat(j, a * WALL_W, 0), lat(i, a * WALL_W, 0), ue, 0,
         mul(rr[i], a));
  }
}

// Street lamp on side s (+1 right): pole behind the armco and light pool (pass 0), arm over the
// verge (pass 1, near level only).
static void build_lamp(int i, float s, int pass) {
  k64_geo_t *g = &geo[M_SOLID];
  k64_geo_color(g, 90, 94, 100);
  k64_vec3_t b = lat(i, s * (WALL_W + 1.2f), 0.f);
  k64_geo_place_basis(g, b, rr[i], V(0, 1, 0), mul(tt[i], -1.f));
  if (pass == 1) {
    float a0 = s > 0.f ? -4.f : 0.f, a1 = s > 0.f ? 0.f : 4.f;
    k64_geo_box(g, V(a0, 8.4f, -0.08f), V(a1, 8.6f, 0.08f), 0, 0, K64_GEO_ALL);
    k64_geo_place(g, V(0, 0, 0), 0.f);
    return;
  }
  k64_geo_box(g, V(-0.12f, GROUND_Y - cc[i].y, -0.12f), V(0.12f, 8.6f, 0.12f), 0, 0, K64_GEO_SIDES);
  k64_geo_place(g, V(0, 0, 0), 0.f);
  k64_vec3_t head = lat(i, s * (WALL_W - 2.8f), 8.3f);
  lamp_head[nlamp++] = head;
  // pool on the road under it, following the segment's slope
  int j = segi(i + 1);
  float dy = cc[j].y - cc[i].y, cx = s * (WALL_W - 6.f);
  k64_vec3_t p[4];
  for (int k = 0; k < 4; k++) {
    float a = (k == 0 || k == 3) ? -5.f : 5.f, f = (k < 2) ? -5.f : 5.f;   // across, along
    p[k] = add(lat(i, cx + a, 0.08f + dy * (0.5f + f / seg_len)), mul(tt[i], seg_len * 0.5f + f));
  }
  quad(&geo[M_POOL], p[0], p[1], p[2], p[3], 0, 0, V(0, 1, 0));
}

// Grandstand left of the start straight: stepped terraces with a crowd, posts and a roof.
static void build_stand(int i) {
  k64_geo_t *g = &geo[M_CONC], *sg = &geo[M_SOLID];
  k64_vec3_t o = lat(i, -WALL_W - 3.f, 0.f);
  k64_vec3_t ax = mul(rr[i], -1.f), az = mul(tt[i], -1.f);   // x away from the track, z back down the straight
  k64_vec3_t ay = k64_vec3_cross(ax, az);   // up (az x ax pointed down: the stand was built upside down under the ground)
  k64_geo_place_basis(g, o, ax, ay, az);
  k64_geo_place_basis(sg, o, ax, ay, az);
  for (int r = 0; r < 5; r++) {
    float x0 = (float)r * 2.5f, h = 1.f + (float)r * 1.1f;
    k64_geo_box(g, V(x0, GROUND_Y - cc[i].y, -24.f), V(x0 + 2.5f, h, 24.f), 2.f, 2.f, K64_GEO_PY | K64_GEO_NX | K64_GEO_PZ | K64_GEO_NZ);
    // the crowd: one cut-out strip per terrace (4 spectators per 7.8 m of texture)
    k64_vec3_t c0 = add(o, add(mul(ax, x0 + 0.9f), mul(ay, h))), up = mul(ay, 1.f);
    k64_vec3_t za = mul(az, -24.f), zb = mul(az, 24.f);
    float u0 = (float)r * 0.37f, u1 = u0 + 48.f / 7.8f;
    float uc[4][2] = { { u0, 1 }, { u1, 1 }, { u1, 0 }, { u0, 0 } };
    quad(&geo[M_CROWD], add(c0, za), add(c0, zb), add(add(c0, zb), up), add(add(c0, za), up), uc, 0, mul(ax, -1.f));
  }
  k64_geo_box(g, V(12.5f, GROUND_Y - cc[i].y, -24.f), V(13.f, 7.f, 24.f), 2.f, 2.f, K64_GEO_SIDES);   // back wall
  k64_geo_color(sg, 70, 76, 86);
  for (int k = 0; k < 4; k++) {
    float z = -23.f + (float)k * 15.3f;
    k64_geo_box(sg, V(0.2f, 1.f, z), V(0.5f, 10.f, z + 0.3f), 0, 0, K64_GEO_SIDES);
  }
  k64_geo_color(sg, 200, 205, 215);
  k64_geo_box(sg, V(-1.5f, 10.f, -25.f), V(13.5f, 10.4f, 25.f), 0, 0, K64_GEO_ALL);
  k64_geo_place(g, V(0, 0, 0), 0.f);
  k64_geo_place(sg, V(0, 0, 0), 0.f);
}

// Start / finish: chequered line across the road, gantry over it.
static void build_gantry(int i) {
  k64_geo_t *g = &geo[M_CHEQ], *sg = &geo[M_SOLID];
  float uv[4][2] = { { 0, 0 }, { 6, 0 }, { 6, 1 }, { 0, 1 } };
  k64_vec3_t a = lat(i, -ROAD_W, 0.04f), b = lat(i, ROAD_W, 0.04f);
  k64_vec3_t f = mul(tt[i], 2.f);
  quad(g, a, b, add(b, f), add(a, f), uv, 0, V(0, 1, 0));
  float ub[4][2] = { { 0, 0 }, { 14, 0 }, { 14, 1 }, { 0, 1 } };
  for (int s = -1; s <= 1; s += 2) {   // banner both faces
    k64_vec3_t o = mul(tt[i], (float)s * 0.3f);
    quad(g, add(lat(i, -WALL_W, 6.f), o), add(lat(i, WALL_W, 6.f), o), add(lat(i, WALL_W, 7.4f), o),
         add(lat(i, -WALL_W, 7.4f), o), ub, 0, mul(tt[i], (float)s));
  }
  k64_geo_color(sg, 210, 40, 40);
  k64_geo_place_basis(sg, cc[i], rr[i], V(0, 1, 0), mul(tt[i], -1.f));
  for (int s = -1; s <= 1; s += 2)
    k64_geo_box(sg, V((float)s * WALL_W - 0.3f, GROUND_Y - cc[i].y, -0.3f), V((float)s * WALL_W + 0.3f, 7.6f, 0.3f), 0, 0,
                K64_GEO_SIDES | K64_GEO_PY);
  k64_geo_color(sg, 40, 40, 46);
  k64_geo_box(sg, V(-WALL_W, 7.4f, -0.3f), V(WALL_W, 7.7f, 0.3f), 0, 0, K64_GEO_ALL);
  k64_geo_place(sg, V(0, 0, 0), 0.f);
}

static float tree_s[NTREE];
// Tree: leaves (pass 0), trunk of 5 sides (pass 1, near) or 3 (pass 2, far).
static void build_tree(int k, int pass) {
  k64_vec3_t p = tree_at[k];
  float s = tree_s[k];
  if (pass == 0) {
    k64_geo_cross(&geo[M_LEAVES], V(p.x, GROUND_Y + 1.2f * s, p.z), 6.f * s, 8.f * s);
    return;
  }
  k64_geo_color(&geo[M_SOLID], 90, 64, 44);
  k64_geo_cyl(&geo[M_SOLID], V(p.x, GROUND_Y, p.z), 0.35f * s, 0.25f * s, 2.f * s, pass == 1 ? 5 : 3, 0, 0, false);
}

static void place_trees(void) {
  ntree = 0;
  for (int tries = 0; tries < 2000 && ntree < NTREE; tries++) {
    int i = (int)(rnd() * (float)nseg) % nseg;
    float side = rnd() < 0.5f ? -1.f : 1.f, d = 22.f + rnd() * 26.f;
    k64_vec3_t p = add(cc[i], mul(rr[i], side * d));
    bool ok = !tun[i];
    for (int k = 0; k < nseg && ok; k++) {
      float dx = p.x - cc[k].x, dz = p.z - cc[k].z;
      if (dx * dx + dz * dz < 20.f * 20.f) ok = false;
    }
    if (i < 12 || i > nseg - 3) ok = false;   // keep the grandstand side clear
    if (!ok) continue;
    tree_at[ntree] = V(p.x, GROUND_Y, p.z);
    tree_seg[ntree++] = i;
  }
}

static int stand_seg = 6;

static void build_track(void) {
  build_spline();
  place_trees();
  for (int k = 0; k < ntree; k++) tree_s[k] = 0.8f + 0.5f * rnd();
  nchunk = (nseg + CHUNK - 1) / CHUNK;
  ntri = 0;
  nlamp = 0;
  // per chunk and material: common quads, near-only quads, far-only quads
  for (int c = 0; c < nchunk; c++) {
    int i0 = c * CHUNK, i1 = i0 + CHUNK < nseg ? i0 + CHUNK : nseg;
    chunk_lo[c] = V(1e9f, 1e9f, 1e9f);
    chunk_hi[c] = V(-1e9f, -1e9f, -1e9f);
    for (int pass = 0; pass < 3; pass++) {
      for (int m = 0; m < M_COUNT; m++) chunk_q[pass][m][c] = (u16)geo[m].nq;
      for (int i = i0; i < i1; i++) {
        bool lamp = (i & 3) == 2 && !tun[i];
        if (pass < 2) {
          build_segment(i, pass);
          if (lamp) build_lamp(i, (i & 4) ? 1.f : -1.f, pass);
        } else {
          int n = i + 1 < i1 && !tun[i] && !tun[i + 1] ? 2 : 1;
          build_far(i, n);
          i += n - 1;
        }
        if (pass) continue;
        if (i == 0) build_gantry(i);
        if (i == stand_seg) build_stand(i);
        for (int k = 0; k < 2; k++) {
          int j = k ? segi(i + 1) : i;
          grow(c, lat(j, -WALL_W - 16.f, GROUND_Y));
          grow(c, lat(j, WALL_W + 16.f, GROUND_Y));
          grow(c, lat(j, 0, 12.f));
        }
      }
      for (int k = 0; k < ntree; k++)
        if (tree_seg[k] / CHUNK == c) {
          build_tree(k, pass);
          grow(c, add(tree_at[k], V(-5, 0, -5)));
          grow(c, add(tree_at[k], V(5, 12, 5)));
        }
    }
  }
  for (int m = 0; m < M_COUNT; m++) chunk_q[0][m][nchunk] = (u16)geo[m].nq;
  col_need = k64_colmesh_mem_size(cverts, cidx, (u16)ntri, 8.f);
}

// ---- HUD minimap: centre and scale of the course ------------------------------------------------
static k64_vec3_t map_c;
static float map_s;

static void build_map(void) {
  k64_vec3_t lo = V(1e9f, 1e9f, 1e9f), hi = V(-1e9f, -1e9f, -1e9f);
  for (int i = 0; i < nseg; i++) {
    if (cc[i].x < lo.x) lo.x = cc[i].x;
    if (cc[i].y < lo.y) lo.y = cc[i].y;
    if (cc[i].z < lo.z) lo.z = cc[i].z;
    if (cc[i].x > hi.x) hi.x = cc[i].x;
    if (cc[i].y > hi.y) hi.y = cc[i].y;
    if (cc[i].z > hi.z) hi.z = cc[i].z;
  }
  float ex = hi.x - lo.x, ez = hi.z - lo.z;
  map_c = V((lo.x + hi.x) * 0.5f, lo.y, (lo.z + hi.z) * 0.5f);
  map_s = 70.f / (ex > ez ? ex : ez);
}

// New course: track geometry, collision and the minimap built again (the list is done). On gravel
// the road takes the dirt texture and the kerbs the grass.
static bool course_build(void) {
  bool dirt = courses[sel_course].dirt;
  k64_mat_init(&mats[M_TRACK], dirt ? &dirt_tex : &tex[M_TRACK], K64_MAT_FOG | K64_MAT_WRAP);
  k64_mat_init(&mats[M_KERB], dirt ? &tex[M_GRASS] : &tex[M_KERB], K64_MAT_FOG | K64_MAT_WRAP);
  for (int m = 0; m < M_COUNT; m++) { geo[m].nq = 0; geo[m].full = false; }
  build_track();
  bool ok = col_need <= COLMEM && k64_colmesh_build(&mesh, cverts, cidx, (u16)ntri, 8.f, colmem, COLMEM);
  k64_dcache_writeback(pool_v, POOL_Q * 4 * sizeof(k64_vtx_t));
  build_map();
  return ok;
}

// ---- backdrop: mountains (around the eye) and the ground -----------------------------------------
static k64_geo_t mtn_g, ground_g;
static k64_vtx_t mtn_v[4 * NMTN * 2] K64_ALIGN(16), ground_v[4 * GRID * GRID] K64_ALIGN(16);
static u8 mtn_base[4 * NMTN * 2][3];
static k64_geo_cells_t mtn_cells;   // 2 segments per cell: only the ones in view go to the RSP

static void build_backdrop(void) {
  k64_geo_init(&mtn_g, mtn_v, NMTN * 2, UNIT);
  float hgt[NMTN + 1];
  for (int i = 0; i < NMTN; i++) hgt[i] = 40.f + 70.f * rnd() * rnd() + 25.f * (1.f + k64_sinf((float)i * 0.9f));
  hgt[NMTN] = hgt[0];
  const float R = 440.f, R2 = 470.f;
  for (int layer = 0; layer < 2; layer++) {
    float rad = layer ? R : R2, hk = layer ? 0.7f : 1.15f;
    for (int i = 0; i < NMTN; i++) {
      float a0 = 2.f * K64_PI * (float)i / NMTN + (float)layer * 0.1f, a1 = a0 + 2.f * K64_PI / NMTN;
      int i1 = i + 1;
      float h0 = hgt[(i + layer * 7) % NMTN] * hk, h1 = hgt[(i1 + layer * 7) % NMTN] * hk;
      k64_vec3_t b0 = V(k64_cosf(a0) * rad, -30.f, k64_sinf(a0) * rad), b1 = V(k64_cosf(a1) * rad, -30.f, k64_sinf(a1) * rad);
      k64_vec3_t t0 = V(b0.x, h0, b0.z), t1 = V(b1.x, h1, b1.z);
      u32 q = mtn_g.nq;
      quad(&mtn_g, b0, b1, t1, t0, 0, 0, mul(add(b0, b1), -1.f));
      for (int k = 0; k < 4; k++) {
        k64_vtx_t *v = &mtn_v[q * 4 + k];
        bool top = v->y > 0;
        u8 *c = mtn_base[q * 4 + k];
        if (layer) { c[0] = top ? 96 : 50; c[1] = top ? 112 : 70; c[2] = top ? 104 : 60; }
        else { c[0] = top ? 150 : 70; c[1] = top ? 156 : 84; c[2] = top ? 172 : 100; }
      }
    }
  }
  k64_geo_cells_init(&mtn_cells, mtn_v, mtn_g.nq, 2);
  k64_geo_init(&ground_g, ground_v, GRID * GRID, UNIT);
  k64_geo_tex(&ground_g, 32, 32);
  float o = -TILE * GRID * 0.5f + 100.f;
  for (int z = 0; z < GRID; z++)
    for (int x = 0; x < GRID; x++) {
      float x0 = o + (float)x * TILE, z0 = o + (float)z * TILE - 40.f;
      k64_geo_quad(&ground_g, V(x0, GROUND_Y, z0 + TILE), V(x0 + TILE, GROUND_Y, z0 + TILE), V(x0 + TILE, GROUND_Y, z0),
                   V(x0, GROUND_Y, z0), 6.f, 6.f);
    }
  k64_dcache_writeback(ground_v, sizeof ground_v);
}

// mountain colours from the sky's light (unlit material)
static void mtn_colors(void) {
  float k[3];
  for (int c = 0; c < 3; c++) k[c] = clampf(((float)sky.key[c] * 0.6f + (float)sky.amb[c]) / 230.f, 0.05f, 1.2f);
  for (u32 i = 0; i < mtn_g.nq * 4; i++) {
    mtn_v[i].r = k64_f2u8_sat((float)mtn_base[i][0] * k[0]);
    mtn_v[i].g = k64_f2u8_sat((float)mtn_base[i][1] * k[1]);
    mtn_v[i].b = k64_f2u8_sat((float)mtn_base[i][2] * k[2]);
    mtn_v[i].a = 255;
  }
  k64_dcache_writeback(mtn_v, sizeof mtn_v);
}

// ---- cars ----------------------------------------------------------------------------------------
// Four classes in the spirit of Virtua Racing: stock cars, sports cars, formula cars and rally
// hatchbacks, each with its own top speed. The names are made up; the shapes only hint at
// well-known road cars.
enum { SH_SEDAN, SH_COUPE, SH_WEDGE, SH_F40, SH_GT, SH_FORMULA, SH_HATCH };
typedef struct {
  const char *name;
  u8 cls, shape;
  float top, engine, grip, steer;   // top speed (m/s), engine (m/s2), lateral grip, steering lock
  float tx, wz, wr, fw, rw;         // wheels: half track, axle z (+-), radius, tyre width front / rear
  float lx, hy, hz, ty, tz;         // lamps: half spacing, head light height / z (hy 0: none), tail
} car_def_t;
static const car_def_t defs[] = {
  { "THUNDER 88", 0, SH_SEDAN, 62.f, 10.f, 9.f, 0.55f, 0.82f, 1.4f, 0.33f, 0.24f, 0.26f, 0.62f, 0.6f, 2.42f, 0.7f, -2.4f },
  { "STORMHAWK", 0, SH_COUPE, 60.f, 10.5f, 9.3f, 0.55f, 0.8f, 1.3f, 0.33f, 0.24f, 0.24f, 0.55f, 0.62f, 2.28f, 0.66f, -2.18f },
  { "BIG IRON", 0, SH_SEDAN, 65.f, 9.6f, 8.7f, 0.55f, 0.82f, 1.4f, 0.33f, 0.24f, 0.26f, 0.62f, 0.6f, 2.42f, 0.7f, -2.4f },
  { "CUNEO LP", 1, SH_WEDGE, 82.f, 12.6f, 10.5f, 0.5f, 0.84f, 1.3f, 0.33f, 0.26f, 0.32f, 0.6f, 0.46f, 2.08f, 0.7f, -2.08f },
  { "SAETTA 40", 1, SH_F40, 88.f, 12.f, 10.4f, 0.5f, 0.84f, 1.3f, 0.33f, 0.26f, 0.32f, 0.6f, 0.54f, 2.12f, 0.74f, -2.22f },
  { "FALKE GT", 1, SH_GT, 84.f, 12.8f, 11.f, 0.5f, 0.8f, 1.3f, 0.33f, 0.25f, 0.3f, 0.55f, 0.62f, 2.0f, 0.7f, -2.12f },
  { "VOLPE FK1", 2, SH_FORMULA, 92.f, 17.f, 14.f, 0.45f, 0.86f, 1.6f, 0.34f, 0.32f, 0.42f, 0.f, 0.f, 0.f, 0.36f, -1.98f },
  { "ARGENTO FK1", 2, SH_FORMULA, 94.f, 16.5f, 13.8f, 0.45f, 0.86f, 1.6f, 0.34f, 0.32f, 0.42f, 0.f, 0.f, 0.f, 0.36f, -1.98f },
  { "COMETA FK1", 2, SH_FORMULA, 90.f, 17.5f, 14.4f, 0.45f, 0.86f, 1.6f, 0.34f, 0.32f, 0.42f, 0.f, 0.f, 0.f, 0.36f, -1.98f },
  { "STRADA HF4", 3, SH_HATCH, 68.f, 12.5f, 10.f, 0.62f, 0.8f, 1.22f, 0.34f, 0.24f, 0.24f, 0.56f, 0.62f, 1.98f, 0.74f, -1.96f },
  { "KOBRA RS", 3, SH_HATCH, 70.f, 12.f, 9.8f, 0.6f, 0.8f, 1.22f, 0.34f, 0.24f, 0.24f, 0.56f, 0.62f, 1.98f, 0.74f, -1.96f },
  { "TAIGA 4WD", 3, SH_HATCH, 66.f, 13.f, 10.3f, 0.64f, 0.8f, 1.22f, 0.34f, 0.24f, 0.24f, 0.56f, 0.62f, 1.98f, 0.74f, -1.96f },
};
#define NDEF ((int)K64_ARRAY_LEN(defs))

// Side profiles, back to front (metres, origin on the ground between the axles, +x forward).
static const k64_geo_prof_t sedan[] = {   // stock car: boxy saloon
  { -2.45f, 0.28f, 0.76f, 0.80f, 0.90f }, { -2.15f, 0.22f, 0.86f, 0.88f, 0.92f }, { -1.15f, 0.22f, 0.88f, 0.90f, 0.88f },
  { -0.55f, 0.22f, 0.90f, 1.32f, 0.70f }, { 0.45f, 0.22f, 0.90f, 1.32f, 0.70f },  { 1.15f, 0.22f, 0.86f, 0.90f, 0.90f },
  { 2.25f, 0.24f, 0.74f, 0.76f, 0.92f },  { 2.50f, 0.30f, 0.52f, 0.56f, 0.90f },
};
static const k64_geo_prof_t coupe[] = {
  { -2.15f, 0.30f, 0.70f, 0.74f, 0.80f }, { -1.90f, 0.24f, 0.80f, 0.84f, 0.82f }, { -1.00f, 0.24f, 0.84f, 0.88f, 0.78f },
  { -0.30f, 0.24f, 0.86f, 1.22f, 0.62f }, { 0.35f, 0.24f, 0.86f, 1.22f, 0.62f },  { 1.10f, 0.24f, 0.80f, 0.84f, 0.80f },
  { 2.05f, 0.26f, 0.66f, 0.70f, 0.84f },  { 2.30f, 0.30f, 0.50f, 0.54f, 0.80f },
};
static const k64_geo_prof_t wedge[] = {   // low wedge, cab forward
  { -2.10f, 0.26f, 0.78f, 0.80f, 0.92f }, { -1.55f, 0.22f, 0.84f, 0.88f, 0.88f }, { -0.85f, 0.22f, 0.84f, 1.08f, 0.62f },
  { -0.05f, 0.22f, 0.80f, 1.10f, 0.60f }, { 0.75f, 0.22f, 0.70f, 0.72f, 0.88f },  { 2.15f, 0.24f, 0.42f, 0.45f, 0.86f },
};
static const k64_geo_prof_t f40[] = {     // long and low, clear engine cover, full width wing
  { -2.25f, 0.26f, 0.84f, 0.86f, 0.90f }, { -1.45f, 0.22f, 0.86f, 0.92f, 0.82f }, { -0.65f, 0.22f, 0.84f, 1.12f, 0.62f },
  { 0.25f, 0.22f, 0.80f, 1.13f, 0.60f },  { 0.95f, 0.22f, 0.70f, 0.72f, 0.88f },  { 2.20f, 0.24f, 0.48f, 0.50f, 0.86f },
};
static const k64_geo_prof_t gt[] = {      // rounded fastback, short nose, tail wing
  { -2.15f, 0.30f, 0.74f, 0.78f, 0.82f }, { -1.75f, 0.24f, 0.82f, 0.90f, 0.78f }, { -0.85f, 0.24f, 0.86f, 1.14f, 0.60f },
  { -0.15f, 0.24f, 0.86f, 1.26f, 0.58f }, { 0.50f, 0.24f, 0.84f, 1.22f, 0.60f },  { 1.15f, 0.24f, 0.76f, 0.80f, 0.82f },
  { 2.10f, 0.28f, 0.58f, 0.62f, 0.80f },
};
static const k64_geo_prof_t hatch[] = {   // rally hatchback: short, tall, upright tailgate
  { -1.95f, 0.30f, 0.80f, 0.86f, 0.86f }, { -1.85f, 0.26f, 0.86f, 1.34f, 0.68f }, { 0.10f, 0.26f, 0.88f, 1.40f, 0.68f },
  { 0.85f, 0.26f, 0.86f, 0.94f, 0.86f },  { 1.85f, 0.28f, 0.74f, 0.78f, 0.88f },  { 2.00f, 0.32f, 0.54f, 0.58f, 0.86f },
};
static const k64_geo_prof_t formula[] = { // monocoque: engine cover, air box, cockpit, nose
  { -1.95f, 0.12f, 0.46f, 0.50f, 0.20f }, { -0.90f, 0.10f, 0.56f, 0.62f, 0.24f }, { -0.15f, 0.10f, 0.58f, 0.84f, 0.16f },
  { 0.20f, 0.10f, 0.58f, 0.64f, 0.26f },  { 0.95f, 0.12f, 0.52f, 0.56f, 0.26f },  { 2.35f, 0.16f, 0.30f, 0.32f, 0.10f },
};

// The player's colours (menu row COLOUR); rivals get a random one (rival_col).
static const u8 palette[][3] = { { 220, 36, 36 },   { 30, 90, 220 },   { 250, 200, 30 }, { 235, 235, 240 }, { 30, 150, 80 },
                                 { 160, 50, 170 },  { 250, 120, 20 },  { 44, 44, 50 },   { 90, 200, 230 },  { 170, 170, 178 },
                                 { 240, 90, 160 },  { 150, 220, 40 },  { 20, 150, 150 }, { 200, 160, 70 },  { 120, 20, 30 },
                                 { 20, 30, 90 } };
#define NPAL ((int)K64_ARRAY_LEN(palette))
static u8 car_col[NCAR][3];
#define PAINT_Q 96
#define GLASS_Q 24
static k64_geo_t paint_g[NCAR], glass_g[NCAR], wheel_g, hub_g, beam_g, wheel6_g, hub6_g, wheel4_g;
static u32 paint_far[NCAR];              // quads of the far body (hull and silhouette pieces)
static k64_vtx_t *paint_v, *glass_v;     // NCAR x PAINT_Q / GLASS_Q quads (heap)
static k64_vtx_t wheel_v[4 * 12] K64_ALIGN(16), hub_v[4 * 12] K64_ALIGN(16), beam_v[4] K64_ALIGN(16);
static k64_vtx_t wheel6_v[4 * 6] K64_ALIGN(16), hub6_v[4 * 6] K64_ALIGN(16), wheel4_v[4 * 4] K64_ALIGN(16);
// Levels of detail by the car's size on screen (radius 2.6 m round its middle): 0 full, 1 six-sided
// wheels, 2 far body (no details) and four-sided wheels without hubs, 3 far body without wheels.
static const k64_lod_t car_lod = { 4, { 42.f, 18.f, 7.f }, 0.15f, 1.f };
static u32 car_lod_cur[NCAR], lod_hist[4];

static void box(k64_geo_t *g, float x0, float y0, float z0, float x1, float y1, float z1, u32 faces) {
  k64_geo_box(g, V(x0, y0, z0), V(x1, y1, z1), 0, 0, faces);
}
// Wing: plane x0..x1, y0..y1, half span hw, on two uprights at +-pz from py0 to py1. The plane
// is part of the far body (pass 0), the uprights are detail (pass 1).
static void wing(k64_geo_t *g, int pass, float x0, float x1, float y0, float y1, float hw, float pz, float py0, float py1) {
  if (pass == 0) { box(g, x0, y0, -hw, x1, y1, hw, K64_GEO_ALL); return; }
  for (int s = -1; s <= 1; s += 2)
    box(g, x0 + 0.04f, py0, (float)s * pz - 0.025f, x1 - 0.04f, py1, (float)s * pz + 0.025f, K64_GEO_SIDES);
}

// Body and windows of car slot k as model `def` in the slot's colour. Pass 0 builds the hull and
// the pieces that make the silhouette, pass 1 the small details; the far levels of detail draw
// only the first paint_far[k] quads.
static void build_car(int k, int def) {
  const car_def_t *d = &defs[def];
  k64_geo_t *g = &paint_g[k], *gl = &glass_g[k];
  k64_geo_init(g, paint_v + k * PAINT_Q * 4, PAINT_Q, UNIT);
  k64_geo_init(gl, glass_v + k * GLASS_Q * 4, GLASS_Q, UNIT);
  k64_geo_color(g, car_col[k][0], car_col[k][1], car_col[k][2]);
  k64_geo_color(gl, 30, 38, 50);
  for (int pass = 0; pass < 2; pass++) {
    if (pass == 1) paint_far[k] = g->nq;
    switch (d->shape) {
    case SH_SEDAN:   // spoiler lip, number panels on the roof and doors
      if (pass == 0) {
        k64_geo_hull(g, gl, sedan, K64_ARRAY_LEN(sedan), 0.95f, (1u << 2) | (1u << 4), (1u << 2) | (1u << 3) | (1u << 4));
        break;
      }
      k64_geo_color(g, 240, 240, 240);
      box(g, -0.45f, 1.32f, -0.45f, 0.35f, 1.36f, 0.45f, K64_GEO_PY);
      box(g, -0.6f, 0.4f, 0.95f, 0.3f, 0.8f, 0.99f, K64_GEO_PZ);
      box(g, -0.6f, 0.4f, -0.99f, 0.3f, 0.8f, -0.95f, K64_GEO_NZ);
      k64_geo_color(g, 30, 30, 34);
      box(g, -2.45f, 0.8f, -0.88f, -2.3f, 0.93f, 0.88f, K64_GEO_ALL);
      break;
    case SH_COUPE:   // rear wing on two struts
      if (pass == 0) {
        k64_geo_hull(g, gl, coupe, K64_ARRAY_LEN(coupe), 0.86f, (1u << 2) | (1u << 4), (1u << 2) | (1u << 3) | (1u << 4));
        k64_geo_color(g, 30, 30, 34);
        box(g, -2.15f, 0.95f, -0.8f, -1.85f, 1.0f, 0.8f, K64_GEO_ALL);
        break;
      }
      k64_geo_color(g, 30, 30, 34);
      box(g, -2.05f, 0.72f, -0.5f, -1.98f, 0.95f, -0.42f, K64_GEO_SIDES);
      box(g, -2.05f, 0.72f, 0.42f, -1.98f, 0.95f, 0.5f, K64_GEO_SIDES);
      break;
    case SH_WEDGE:   // side intakes, high wing
      if (pass == 0) k64_geo_hull(g, gl, wedge, K64_ARRAY_LEN(wedge), 0.96f, 1u << 3, (1u << 2) | (1u << 3));
      k64_geo_color(g, 30, 30, 34);
      if (pass == 1) {
        box(g, -1.4f, 0.55f, 0.96f, -0.9f, 0.8f, 1.0f, K64_GEO_PZ);
        box(g, -1.4f, 0.55f, -1.0f, -0.9f, 0.8f, -0.96f, K64_GEO_NZ);
      }
      wing(g, pass, -2.05f, -1.65f, 1.12f, 1.16f, 0.88f, 0.5f, 0.84f, 1.12f);
      break;
    case SH_F40:     // full width wing in the body colour
      if (pass == 0) k64_geo_hull(g, gl, f40, K64_ARRAY_LEN(f40), 0.94f, (1u << 1) | (1u << 3), (1u << 2) | (1u << 3));
      wing(g, pass, -2.25f, -1.95f, 1.0f, 1.05f, 0.94f, 0.915f, 0.84f, 1.0f);
      break;
    case SH_GT:      // tail wing
      if (pass == 0) k64_geo_hull(g, gl, gt, K64_ARRAY_LEN(gt), 0.9f, (1u << 2) | (1u << 4), (1u << 2) | (1u << 3) | (1u << 4));
      k64_geo_color(g, 30, 30, 34);
      wing(g, pass, -2.1f, -1.7f, 0.95f, 1.0f, 0.78f, 0.4f, 0.84f, 0.95f);
      break;
    case SH_HATCH:   // roof scoop and spoiler, light pod, door number panels, mud flaps
      if (pass == 0) {
        k64_geo_hull(g, gl, hatch, K64_ARRAY_LEN(hatch), 0.88f, (1u << 0) | (1u << 2), (1u << 0) | (1u << 1) | (1u << 2));
        k64_geo_color(g, 30, 30, 34);
        box(g, -1.9f, 1.34f, -0.62f, -1.6f, 1.40f, 0.62f, K64_GEO_ALL);
        break;
      }
      k64_geo_color(g, 30, 30, 34);
      box(g, -0.6f, 1.40f, -0.18f, -0.2f, 1.50f, 0.18f, K64_GEO_ALL);
      box(g, 1.98f, 0.62f, -0.5f, 2.06f, 0.74f, 0.5f, K64_GEO_ALL);
      for (int sd = -1; sd <= 1; sd += 2) box(g, -1.6f, 0.06f, (float)sd * 0.86f - 0.12f, -1.56f, 0.3f, (float)sd * 0.86f + 0.12f, K64_GEO_SIDES);
      k64_geo_color(g, 240, 240, 240);
      box(g, -0.7f, 0.42f, 0.88f, 0.2f, 0.8f, 0.92f, K64_GEO_PZ);
      box(g, -0.7f, 0.42f, -0.92f, 0.2f, 0.8f, -0.88f, K64_GEO_NZ);
      k64_geo_color(g, 250, 240, 170);
      for (int sd = -1; sd <= 1; sd += 2) box(g, 2.06f, 0.64f, (float)sd * 0.3f - 0.1f, 2.08f, 0.72f, (float)sd * 0.3f + 0.1f, K64_GEO_PX);
      break;
    default:         // formula: open wheels, side pods, driver, front and rear wings
      if (pass == 0) {
        k64_geo_color(gl, 16, 16, 18);
        k64_geo_hull(g, gl, formula, K64_ARRAY_LEN(formula), 0.3f, 1u << 3, 0);
        box(g, -0.9f, 0.12f, 0.28f, 0.55f, 0.46f, 0.7f, K64_GEO_ALL);
        box(g, -0.9f, 0.12f, -0.7f, 0.55f, 0.46f, -0.28f, K64_GEO_ALL);
        k64_geo_color(g, 250, 220, 40);
        box(g, 0.3f, 0.5f, -0.12f, 0.58f, 0.78f, 0.12f, K64_GEO_ALL);
      }
      k64_geo_color(g, 30, 30, 34);
      wing(g, pass, 2.2f, 2.6f, 0.07f, 0.11f, 0.95f, 0.925f, 0.04f, 0.22f);
      wing(g, pass, -2.25f, -1.9f, 0.88f, 0.94f, 0.55f, 0.525f, 0.5f, 0.98f);
      if (pass == 1) {
        box(g, -2.2f, 0.78f, -0.52f, -2.0f, 0.82f, 0.52f, K64_GEO_ALL);
        box(g, -2.0f, 0.46f, -0.03f, -1.95f, 0.88f, 0.03f, K64_GEO_SIDES);
      }
      break;
    }
  }
  k64_dcache_writeback(g->v, PAINT_Q * 4 * sizeof(k64_vtx_t));
  k64_dcache_writeback(gl->v, GLASS_Q * 4 * sizeof(k64_vtx_t));
}

// ---- car models ----------------------------------------------------------------------------------
// The demo's own cars (make_cars.py: lofted bodies, a shared detail atlas, paint and glass split
// off the near mesh so quality mode gives them the sky reflection) wear every closed-wheel class.
// The formula class drives the built cars. The class still picks the physics. A model is normalised by its wheels (x by the half
// wheelbase, y by the wheel radius, z by the half track) and keeps its proportions: it is scaled
// uniformly to fit the car's footprint, and the wheels are drawn on the model's own axles,
// following the physics' wheels (suspension, steering, roll).
extern const u8 own_cars_rom[], own_cars_rom_end[];   // ROM; owncars_load copies the blob to the heap
static owncars_t own_cars;
#define CC_NONE 0xFF   // the built car
#define CC_F1 OWNCAR_FORMULA
#define CC_F2 OWNCAR_FORMULA
static const u8 cc_style[NDEF] = {   // as defs[]: stock (3), sports (3), formula (3), rally (3)
  OWNCAR_SALOON, OWNCAR_COUPE, OWNCAR_ESTATE, OWNCAR_SUPER, OWNCAR_SUPER, OWNCAR_COUPE, CC_F1, CC_F2, CC_F1,
  OWNCAR_HATCH, OWNCAR_HATCH, OWNCAR_ESTATE,
};
static owncar_t occ[NCAR];
static bool cc_on[NCAR];

static void cc_init(void) {
  owncars_load(&own_cars, own_cars_rom, own_cars_rom_end);
  for (int k = 0; k < NCAR; k++) owncar_alloc(&own_cars, &occ[k]);
}

// Car slot k as model `def`, paint job / colour `col`; the built car when the class has no model.
// One scale fits 3.2 wz x 2.1 (tx + tyre / 2).
static void cc_build(int k, int def, int col) {
  const car_def_t *d = &defs[def];
  cc_on[k] = false;
  if (cc_style[def] == CC_NONE) return;
  owncar_build(&own_cars, &occ[k], cc_style[def], col, 3.2f * d->wz, 2.1f * (d->tx + d->fw * 0.5f), UNIT, car_col[k]);
  cc_on[k] = true;
}

static void build_cars(void) {
  // one wheel: tyre round local y (the axle), hub disc on the outer face (+y); scaled per car
  k64_geo_init(&wheel_g, wheel_v, 12, UNIT);
  k64_geo_tex(&wheel_g, 32, 32);
  k64_geo_cyl(&wheel_g, V(0, -0.12f, 0), 0.33f, 0.33f, 0.24f, 10, 4.f, 0.f, false);
  k64_geo_init(&hub_g, hub_v, 12, UNIT);
  k64_geo_tex(&hub_g, 32, 32);
  k64_geo_disc(&hub_g, V(0, 0.12f, 0), 0.33f, 10, true);
  k64_dcache_writeback(wheel_v, sizeof wheel_v);
  k64_dcache_writeback(hub_v, sizeof hub_v);
  // cheaper wheels for the far levels
  k64_geo_init(&wheel6_g, wheel6_v, 6, UNIT);
  k64_geo_tex(&wheel6_g, 32, 32);
  k64_geo_cyl(&wheel6_g, V(0, -0.12f, 0), 0.33f, 0.33f, 0.24f, 6, 4.f, 0.f, false);
  k64_geo_init(&hub6_g, hub6_v, 6, UNIT);
  k64_geo_tex(&hub6_g, 32, 32);
  k64_geo_disc(&hub6_g, V(0, 0.12f, 0), 0.33f, 6, true);
  k64_geo_init(&wheel4_g, wheel4_v, 4, UNIT);
  k64_geo_tex(&wheel4_g, 32, 32);
  k64_geo_cyl(&wheel4_g, V(0, -0.12f, 0), 0.33f, 0.33f, 0.24f, 4, 2.f, 0.f, false);
  k64_dcache_writeback(wheel6_v, sizeof wheel6_v);
  k64_dcache_writeback(hub6_v, sizeof hub6_v);
  k64_dcache_writeback(wheel4_v, sizeof wheel4_v);
  // headlight beam on the road ahead (car space: x forward, z right)
  k64_geo_init(&beam_g, beam_v, 1, UNIT);
  k64_geo_tex(&beam_g, 32, 32);
  quad(&beam_g, V(2.f, 0.06f, -1.6f), V(2.f, 0.06f, 1.6f), V(17.f, 0.06f, 4.5f), V(17.f, 0.06f, -4.5f), 0, 0, V(0, 1, 0));
}

typedef struct {
  k64_veh_arcade_t a;
  k64_veh_sim_t s;
  bool sim;                                // player only: the simulation model drives
  k64_veh_input_t in;
  k64_veh_result_t res;
  int seg, lap, lap_max, place;
  float lap_start, best, total, last;
  float split[3];                          // stage: race time at the two sector lines and the finish
  int nsplit;
  float line, skill;                       // AI: lateral offset, speed factor
  int def;                                 // defs[] entry
  float pow;                               // engine and top speed factor (level)
  float stuck_t, flip_t;
  bool done;
  // pose for drawing / fx (car_pose)
  k64_vec3_t org, rt, up, fw, wheel[4];
  float speed, steer;
  k64_decal_trail_t skid_tr[2];
  float rpm;
  int gear;
} car_t;
static car_t car[NCAR];

static void car_pose(car_t *c) {
  float wr;
  if (c->sim) {
    c->rt = c->s.right; c->up = c->s.up; c->fw = c->s.fwd;
    for (int i = 0; i < 4; i++) c->wheel[i] = k64_veh_sim_wheel_pos(&c->s, i);
    wr = c->s.wheel_r;
    c->speed = dot(c->s.vel, c->fw);
    c->steer = c->s.steer;
  } else {
    c->rt = c->a.right; c->up = c->a.up; c->fw = c->a.fwd;
    for (int i = 0; i < 4; i++) c->wheel[i] = k64_veh_arcade_wheel_pos(&c->a, i);
    wr = c->a.wheel_r;
    c->speed = dot(c->a.vel, c->fw);
    c->steer = c->a.steer;
  }
  k64_vec3_t m = mul(add(add(c->wheel[0], c->wheel[1]), add(c->wheel[2], c->wheel[3])), 0.25f);
  c->org = sub(m, mul(c->up, wr));
}

static k64_vec3_t car_pos(const car_t *c) { return c->sim ? c->s.pos : c->a.pos; }
static k64_vec3_t car_pt(const car_t *c, float x, float y, float z) {   // car space: x right, y up, z forward
  return k64_veh_to_world(c->org, c->rt, c->up, c->fw, V(x, y, z));
}

static float wet_k;

// Arcade tuning from the car's model: wheel mounts, engine, and drag set so that the terminal speed
// is the model's top speed (engine (1 - v / max) = v (roll + drag v) at v = top, max = 1.25 top).
static void car_tune(car_t *c) {
  const car_def_t *d = &defs[c->def];
  k64_veh_arcade_t *a = &c->a;
  float top = d->top * c->pow;
  for (int i = 0; i < 4; i++) a->wheel[i] = V((i & 1) ? d->tx : -d->tx, 0.f, i < 2 ? d->wz : -d->wz);
  a->wheel_r = d->wr;
  a->wheelbase = 2.f * d->wz;
  a->steer_max = d->steer;
  a->engine = d->engine * c->pow;
  a->brake = cls_info[d->cls].brake;
  a->max_speed = 1.25f * top;
  a->roll_drag = 0.02f;
  float dr = (a->engine * 0.2f / top - a->roll_drag) / top;
  a->drag = dr > 0.f ? dr : 0.f;
  a->grip = d->grip * (1.f - 0.35f * wet_k) * surf_k(d->cls);
  c->s.mu = 1.1f * (1.f - 0.3f * wet_k) * surf_k(d->cls);
}

static void car_place(car_t *c, int seg, float side, bool sim) {
  k64_vec3_t p = lat(seg, side, 1.0f);
  float yaw = yaw_of(tt[seg]);
  c->sim = sim;
  k64_veh_arcade_init(&c->a, p, yaw);
  c->a.ray = k64_colmesh_hit_ray;
  c->a.push = k64_colmesh_sphere_push;
  c->a.user = &mesh;
  k64_veh_sim_init(&c->s, add(p, V(0, 0.3f, 0)), yaw);
  c->s.ray = k64_colmesh_hit_ray;
  c->s.push = k64_colmesh_sphere_push;
  c->s.user = &mesh;
  c->seg = seg;
  c->stuck_t = c->flip_t = 0.f;
  c->skid_tr[0].on = c->skid_tr[1].on = false;
  car_tune(c);
  car_pose(c);
}

// Switch the player between the two models, keeping position, heading and speed.
static void car_switch(car_t *c) {
  k64_vec3_t vel = c->sim ? c->s.vel : c->a.vel;
  float yaw = yaw_of(c->fw);
  k64_vec3_t p = add(c->org, V(0, 0.75f, 0));
  if (c->sim) {
    k64_veh_arcade_init(&c->a, p, yaw);
    c->a.ray = k64_colmesh_hit_ray; c->a.push = k64_colmesh_sphere_push; c->a.user = &mesh;
    c->a.vel = vel;
  } else {
    k64_veh_sim_init(&c->s, add(p, V(0, 0.2f, 0)), yaw);
    c->s.ray = k64_colmesh_hit_ray; c->s.push = k64_colmesh_sphere_push; c->s.user = &mesh;
    c->s.vel = vel;
  }
  c->sim = !c->sim;
  car_tune(c);
  car_pose(c);
}

// Follows the car along the centre line; crossing segment 0 forwards counts a lap.
static void track_follow(car_t *c, float race_t) {
  k64_vec3_t p = c->org;
  for (int k = 0; k < 6; k++) {
    int n = segi(c->seg + 1);
    if (dot(sub(p, cc[n]), tt[n]) < 0.f) break;
    c->seg = n;
    if (courses[sel_course].stage && c->lap == 1 && c->nsplit < 2 && n == (c->nsplit + 1) * nseg / 3)
      c->split[c->nsplit++] = race_t;
    if (n == 0) {
      c->lap++;
      if (c->lap > c->lap_max) {
        if (c->lap_max >= 1) {
          c->last = race_t - c->lap_start;
          if (c->last < c->best) c->best = c->last;
        }
        c->lap_max = c->lap;
        c->lap_start = race_t;
        if (c->lap > LAPS && !c->done) {
          c->done = true;
          c->total = race_t;
          if (c->nsplit == 2) c->split[c->nsplit++] = race_t;
        }
      }
    }
  }
  for (int k = 0; k < 6; k++) {
    if (dot(sub(p, cc[c->seg]), tt[c->seg]) >= 0.f) break;
    if (c->seg == 0) c->lap--;
    c->seg = segi(c->seg - 1);
  }
}

static float lateral(const car_t *c) { return dot(sub(c->org, cc[c->seg]), rr[c->seg]); }

// AI: aim at the line a speed-dependent distance ahead, hold the segment speed caps.
static void car_ai(car_t *c, k64_veh_input_t *in) {
  float sp = c->speed;
  int ahead = 1 + (int)((9.f + 0.55f * (sp > 0.f ? sp : 0.f)) / seg_len);
  int j = segi(c->seg + ahead);
  float bend = wrap_pi(yaw_of(tt[segi(j + 2)]) - yaw_of(tt[j]));
  float off = clampf(c->line - bend * 12.f, -6.f, 6.f);   // cut to the inside of the bend
  k64_vec3_t aim = lat(j, off, 0.f);
  float want = k64_atan2f(aim.x - c->org.x, -(aim.z - c->org.z));
  float diff = wrap_pi(want - yaw_of(c->fw));
  in->steer = clampf(diff * 2.2f, -1.f, 1.f);
  const car_def_t *d = &defs[c->def];
  const float *vm = vmax_c[d->cls];
  float vt = vm[c->seg];
  for (int k = 1; k <= 3; k++) if (vm[segi(c->seg + k)] < vt) vt = vm[segi(c->seg + k)];
  if (vt > 0.97f * d->top * c->pow) vt = 0.97f * d->top * c->pow;
  vt *= c->skill * (1.f - 0.18f * wet_k);
  in->throttle = sp < vt ? 1.f : sp < vt + 1.f ? 0.3f : 0.f;
  in->brake = sp > vt + 2.5f ? 1.f : 0.f;
  in->handbrake = false;
  in->shift = 0;
}

static void car_step(car_t *c, const k64_veh_input_t *in, float dt) {
  c->in = *in;
  if (c->sim) k64_veh_sim_update(&c->s, in, dt, &c->res);
  else k64_veh_arcade_update(&c->a, in, dt, &c->res);
  car_pose(c);
  // engine: the simulation's own, a five-speed fake for the arcade car
  if (c->sim) { c->rpm = c->s.rpm; c->gear = c->s.gear_i; }
  else {
    static const float lo[6] = { 0, 11, 19, 27, 34, 41 };
    float v = absf(c->speed) * 52.f / (defs[c->def].top * c->pow);   // gears spread over the top speed
    int g = 0;
    while (g < 5 && v > lo[g + 1]) g++;
    float hi = g < 5 ? lo[g + 1] : 52.f;
    c->gear = c->speed < -0.5f ? 0 : g + 1;
    c->rpm = 1200.f + 6000.f * sat((v - lo[g]) / (hi - lo[g])) * (g ? 0.8f : 1.f) + (g ? 1200.f : 0.f);
    if (in->throttle > 0.f && v < 3.f) c->rpm += 2500.f * in->throttle;
  }
}

// Back on the track when stuck, upside down or thrown out.
static bool car_rescue(car_t *c, float dt, bool racing) {
  c->flip_t = c->up.y < 0.3f ? c->flip_t + dt : 0.f;
  c->stuck_t = (racing && absf(c->speed) < 1.5f) ? c->stuck_t + dt : 0.f;
  float la = lateral(c);
  bool out = absf(la) > WALL_W + 2.f || c->org.y < cc[c->seg].y - 4.f;
  if (c->flip_t > 1.5f || c->stuck_t > 4.f || out) {
    car_place(c, c->seg, clampf(la, -5.5f, 5.5f), c->sim);
    return true;
  }
  return false;
}

// ---- fx: particles, skid marks -------------------------------------------------------------------
static k64_part_t part_buf[NPART];
static k64_part_pool_t parts;            // k64/fx/part.h: sparks (ballistic), smoke (drag, rise, grow)
static void part_add(k64_vec3_t p, k64_vec3_t v, float life, float size, u32 rgb, u32 sprite) {
  k64_part_add(&parts, p, v, life, size, rgb, sprite, 0);
}
static void part_update(float dt) { k64_part_update(&parts, dt); }

static float wheel_roll[NCAR];

static void car_fx(car_t *c, int k, float dt) {
  float slip = absf(c->res.slip);
  bool hard_brake = c->in.brake > 0.5f && absf(c->speed) > 12.f;
  for (int w = 0; w < 2; w++) {
    k64_vec3_t g = sub(c->wheel[2 + w], mul(c->up, 0.33f));
    bool on = c->res.wheels >= 3 && (slip > 3.5f || (c->in.handbrake && absf(c->speed) > 5.f) || hard_brake);
    k64_decal_trail(&skids, &c->skid_tr[w], g, c->up, 0.13f, 0x12121296u, on);
    if (on && rnd() < 0.5f) {
      float lum = 0.75f;
      part_add(add(g, V(0, 0.3f, 0)), add(mul(c->fw, c->speed * 0.2f), V(rnd() - 0.5f, 1.f, rnd() - 0.5f)), 1.6f,
               0.9f + rnd() * 0.6f, rgba(lum, lum, lum, 1), K64_GLOW_SOFT);
    }
    // dust off the gravel, thicker with speed and slides
    if (courses[sel_course].dirt && c->res.wheels >= 3 && absf(c->speed) > 6.f &&
        rnd() < 0.18f * sat(absf(c->speed) / 25.f) + (slip > 3.f ? 0.25f : 0.f))
      part_add(add(g, V(0, 0.25f, 0)), add(mul(c->fw, c->speed * 0.25f), V((rnd() - 0.5f) * 2.f, 0.8f + rnd(), (rnd() - 0.5f) * 2.f)),
               1.5f, 1.2f + rnd() * 0.8f, rgba(0.62f, 0.5f, 0.36f, 1), K64_GLOW_SOFT);
    // spray off wet tyres
    if (wet_k > 0.3f && absf(c->speed) > 12.f && rnd() < wet_k * 0.35f && k < 3)
      part_add(add(g, V(0, 0.2f, 0)), add(mul(c->fw, c->speed * 0.6f), V(0, 1.2f, 0)), 0.7f, 1.0f, rgba(0.7f, 0.72f, 0.75f, 1),
               K64_GLOW_SOFT);
  }
  if (c->res.impact > 3.f) {
    k64_vec3_t p = car_pt(c, 0, 0.5f, 1.8f);
    for (int s = 0; s < 6; s++)
      part_add(p, V((rnd() - 0.5f) * 8.f, 2.f + rnd() * 4.f, (rnd() - 0.5f) * 8.f), 0.5f, 0.35f, rgba(1, 0.8f, 0.3f, 1),
               K64_GLOW_STAR);
  }
  // wheels roll with the car (radians, wrapped)
  wheel_roll[k] += c->speed / defs[c->def].wr * dt;
  if (wheel_roll[k] > 6.2831853f) wheel_roll[k] -= 6.2831853f;
  if (wheel_roll[k] < 0.f) wheel_roll[k] += 6.2831853f;
}

// ---- scene state ---------------------------------------------------------------------------------
enum { RACE_COUNT, RACE_ON, RACE_DONE, RACE_OVER };   // over: the result card is up
enum { PLAY_ATTRACT, PLAY_ARCADE, PLAY_CHAMP, PLAY_TIME };
static int race_state, play_kind, cam_mode = START_CAM, wx_sel = START_WX, hit_pending;
static float race_t, count_t, done_t, lamp_k, car_k, hit_vol, hour = START_HOUR;
static bool autopilot = true, manual;
static int ncar = NCAR;                   // cars on track: the stage is run alone
static float stage_best[NCOURSE][NCLS][3];   // best run's sector times (0: none yet)
static int hud_split;
static float hud_split_t, hud_split_d;
static bool hud_split_has;
static const char *const cam_names[3] = { "CHASE", "BUMPER", "TV" };

static void race_restart(void) {
  for (int k = 0; k < NCAR; k++) {
    car_t *c = &car[k];
    float line = c->line, skill = c->skill, pow = c->pow;
    int def = c->def;
    bool sim = k == 0 && c->sim;
    *c = (car_t){ 0 };
    c->line = line;
    c->skill = skill;
    c->def = def;
    c->pow = pow;
    c->best = 1e9f;
    // two by two on the grid behind the line
    int seg = segi(-2 - (k / 2) * 2);
    car_place(c, seg, courses[sel_course].stage ? 0.f : (k & 1) ? 3.f : -3.f, sim);
  }
  hud_split = 0;
  hud_split_t = 0.f;
  race_state = RACE_COUNT;
  count_t = 3.f;
  race_t = 0.f;
  done_t = 0.f;
  k64_decal_reset(&skids);
}

// ---- rivals: random cars of the player's class ----------------------------------------------------
static const char *const diff_names[3] = { "EASY", "NORMAL", "HARD" };
static const float diff_skill[3][2] = { { 0.84f, 0.9f }, { 0.9f, 0.96f }, { 0.96f, 1.02f } };
static const float diff_pow[3] = { 0.97f, 1.f, 1.05f };
static int sel_cls, sel_car, sel_col, sel_diff = 1;

static int cls_cars(int cls, int *list) {
  int n = 0;
  for (int i = 0; i < NDEF; i++)
    if (defs[i].cls == cls) list[n++] = i;
  return n;
}

// A rival's paint: random hue, strong saturation; one in five a white / grey / black. Hues
// closer than 1/12 turn to an earlier rival's are drawn again (8 tries).
static float rival_h[NCAR];   // hue of each rival (-1: white / grey / black)
static void rival_col(int k) {
  u8 *o = car_col[k];
  if (rnd() < 0.2f) {
    rival_h[k] = -1.f;
    u8 v = (u8)(30 + (int)(rnd() * 3.f) % 3 * 100);
    o[0] = o[1] = o[2] = v;
    o[2] = (u8)(v + 6);
    return;
  }
  float h = 0.f;
  for (int t = 0; t < 8; t++) {
    h = rnd();
    bool near = false;
    for (int j = 1; j < k; j++) {
      float d = absf(h - rival_h[j]);
      if (d < 1.f / 12.f || d > 11.f / 12.f) near = true;
    }
    if (!near) break;
  }
  rival_h[k] = h;
  float sat = 0.70f + 0.28f * rnd(), val = 0.62f + 0.33f * rnd(), f = h * 6.f;
  int i = (int)f % 6;
  f -= (float)(int)f;
  float p = val * (1.f - sat), q = val * (1.f - sat * f), t = val * (1.f - sat * (1.f - f)), r, g, b;
  switch (i) {
    case 0: r = val; g = t; b = p; break;
    case 1: r = q; g = val; b = p; break;
    case 2: r = p; g = val; b = t; break;
    case 3: r = p; g = q; b = val; break;
    case 4: r = t; g = p; b = val; break;
    default: r = val; g = p; b = q; break;
  }
  o[0] = (u8)(r * 255.f);
  o[1] = (u8)(g * 255.f);
  o[2] = (u8)(b * 255.f);
}

// Player car from the selection, rivals drawn at random, cars built and put on the grid.
static void race_setup(void) {
  int list[NDEF], n = cls_cars(sel_cls, list);
  sel_car %= n;
  ncar = courses[sel_course].stage || play_kind == PLAY_TIME ? 1 : NCAR;
  for (int k = 0; k < NCAR; k++) {
    car_t *c = &car[k];
    int col = sel_col;
    if (k == 0) {
      c->def = list[sel_car];
      c->pow = 1.f;
      c->skill = 0.97f;   // autopilot
    } else {
      c->def = list[(int)(rnd() * (float)n) % n];
      c->pow = diff_pow[sel_diff];
      c->skill = diff_skill[sel_diff][0] + (diff_skill[sel_diff][1] - diff_skill[sel_diff][0]) * rnd();
      col = k;   // paint job of the textured (non-paged) models
    }
    if (k == 0) for (int i = 0; i < 3; i++) car_col[k][i] = palette[col][i];
    else rival_col(k);
    build_car(k, c->def);
    cc_build(k, c->def, col);
  }
  race_restart();
}

// ---- front end ---------------------------------------------------------------------------------
// Title over the attract race (the autopilot drives six cars), main menu, arcade race, championship
// (three races on different circuits, hours and weather, points 10 / 8 / 6 / 4 / 2 / 1), time
// attack (alone on the circuit), driving options, result cards and the pause menu.
extern const u8 f_title[], f_menu[];
static k64_font_t font_title, font_menu;

enum { ACT_ARCADE = FE_USER, ACT_CHAMP, ACT_TIME, ACT_STANDINGS, ACT_NEXT, ACT_CHAMPION, ACT_DONE, ACT_CONTROLS,
       ACT_CREDITS };
enum { PAGE_MAIN, PAGE_ARCADE, PAGE_CHAMP, PAGE_TIME, PAGE_DRIVE, PAGE_DRIVE_CH, PAGE_COUNT };

static const struct { int course; float hour; int wx; } calendar[] = {
  { 0, 14.f, K64_WX_CLEAR }, { 2, 19.5f, K64_WX_CLOUDY }, { 1, 22.5f, K64_WX_RAIN },
};
#define NRACE ((int)K64_ARRAY_LEN(calendar))
static const int pts_table[NCAR] = { 10, 8, 6, 4, 2, 1 };
static const struct { const char *name; float h; } hours[] = {
  { "DAWN", 6.5f }, { "MORNING", 9.f }, { "NOON", 12.5f }, { "AFTERNOON", 16.5f }, { "DUSK", 19.5f }, { "NIGHT", 23.f },
};
#define NHOUR ((int)K64_ARRAY_LEN(hours))
static const char *const nth[NCAR + 1] = { "", "1st", "2nd", "3rd", "4th", "5th", "6th" };
static const char *const lap_names[] = { "1", "2", "3", "5", "10" };
static const char *const handling_names[] = { "ARCADE", "SIMULATION" };
static const char *const gear_names[] = { "AUTOMATIC", "MANUAL" };
static const char *const colour_names[NPAL] = { "RED", "BLUE", "YELLOW", "WHITE", "GREEN", "PURPLE", "ORANGE", "BLACK",
                                                "SKY", "SILVER", "PINK", "LIME", "TEAL", "GOLD", "MAROON", "NAVY" };

static int champ_no, champ_pts[NCAR], saved_course = -1;
static int fe_sim, fe_gear, fe_wx = START_WX + 1, fe_hour = 3;   // handling, gearbox, weather (0 random), hour
static float ta_best[NCOURSE][NCLS];                              // time attack: best of the session (0: none)
static int pv_course, pv_cls, pv_car, pv_col, pv_diff;           // choices the attract race shows
static char card_text[420];

static const char *course_name(int v) { return courses[v].name; }
static bool laps_on(void) { return !courses[sel_course].stage; }
static const char *cls_name(int v) { return cls_info[v].name; }
static int car_count(void) {
  int l[NDEF];
  return cls_cars(sel_cls, l);
}
static const char *car_name(int v) {
  int l[NDEF], n = cls_cars(sel_cls, l);
  return defs[l[v % n]].name;
}
static const char *colour_name(int v) { return colour_names[v]; }
static const char *wx_name(int v) { return v ? k64_wx_names[v - 1] : "RANDOM"; }
static const char *hour_name(int v) { return hours[v].name; }

static const fe_item_t main_items[] = {
  { "ARCADE RACE", .act = FE_PAGE(PAGE_ARCADE), .help = "One race, six cars, your own setup" },
  { "CHAMPIONSHIP", .act = FE_PAGE(PAGE_CHAMP), .help = "Three circuits, points for all" },
  { "TIME ATTACK", .act = FE_PAGE(PAGE_TIME), .help = "Alone on the circuit, against time" },
  { "OPTIONS", .act = FE_OPTIONS, .help = "Graphics and effects" },
  { "CONTROLS", .act = ACT_CONTROLS, .help = "Pad layout" },
  { "CREDITS", .act = ACT_CREDITS },
};
static const fe_item_t arcade_items[] = {
  { "COURSE", .name = course_name, .n = NCOURSE, .val = &sel_course, .help = "Stages are run once, alone" },
  { "LAPS", .opts = lap_names, .n = NLAPS, .val = &sel_laps, .on = laps_on },
  { "CLASS", .name = cls_name, .n = NCLS, .val = &sel_cls, .help = "The rivals drive the same class" },
  { "CAR", .name = car_name, .count = car_count, .val = &sel_car },
  { "COLOUR", .name = colour_name, .n = NPAL, .val = &sel_col },
  { "LEVEL", .opts = diff_names, .n = 3, .val = &sel_diff, .help = "Speed and power of the rivals" },
  { "DRIVING", .act = FE_PAGE(PAGE_DRIVE), .help = "Handling, gearbox, sky" },
  { "START RACE", .act = ACT_ARCADE },
  { "BACK", .act = FE_BACK },
};
static const fe_item_t champ_items[] = {
  { "LAPS", .opts = lap_names, .n = NLAPS, .val = &sel_laps, .help = "Laps in each race" },
  { "CLASS", .name = cls_name, .n = NCLS, .val = &sel_cls, .help = "The rivals drive the same class" },
  { "CAR", .name = car_name, .count = car_count, .val = &sel_car },
  { "COLOUR", .name = colour_name, .n = NPAL, .val = &sel_col },
  { "LEVEL", .opts = diff_names, .n = 3, .val = &sel_diff, .help = "Speed and power of the rivals" },
  { "DRIVING", .act = FE_PAGE(PAGE_DRIVE_CH), .help = "Handling and gearbox" },
  { "START CHAMPIONSHIP", .act = ACT_CHAMP },
  { "BACK", .act = FE_BACK },
};
static const fe_item_t time_items[] = {
  { "COURSE", .name = course_name, .n = NCOURSE, .val = &sel_course, .help = "Stages are run once, alone" },
  { "LAPS", .opts = lap_names, .n = NLAPS, .val = &sel_laps, .on = laps_on },
  { "CLASS", .name = cls_name, .n = NCLS, .val = &sel_cls },
  { "CAR", .name = car_name, .count = car_count, .val = &sel_car },
  { "COLOUR", .name = colour_name, .n = NPAL, .val = &sel_col },
  { "DRIVING", .act = FE_PAGE(PAGE_DRIVE), .help = "Handling, gearbox, sky" },
  { "START RUN", .act = ACT_TIME },
  { "BACK", .act = FE_BACK },
};
static const fe_item_t drive_items[] = {
  { "HANDLING", .opts = handling_names, .n = 2, .val = &fe_sim, .help = "Grip model (D-pad down in game)" },
  { "GEARBOX", .opts = gear_names, .n = 2, .val = &fe_gear, .help = "Manual: C up / down shift" },
  { "WEATHER", .name = wx_name, .n = K64_WX_COUNT + 1, .val = &fe_wx, .help = "Rain, snow and gravel cut the grip" },
  { "TIME OF DAY", .name = hour_name, .n = NHOUR, .val = &fe_hour },
  { "BACK", .act = FE_BACK },
};
static const fe_item_t drive_ch_items[] = {
  { "HANDLING", .opts = handling_names, .n = 2, .val = &fe_sim, .help = "Grip model (D-pad down in game)" },
  { "GEARBOX", .opts = gear_names, .n = 2, .val = &fe_gear, .help = "Manual: C up / down shift" },
  { "BACK", .act = FE_BACK },
};
static const fe_page_t pages[PAGE_COUNT] = {
  { "MAIN MENU", main_items, 6 },     { "ARCADE RACE", arcade_items, 9 },    { "CHAMPIONSHIP", champ_items, 8 },
  { "TIME ATTACK", time_items, 8 },   { "DRIVING", drive_items, 5 },         { "DRIVING", drive_ch_items, 3 },
};

static void set_world(float h, int sel) {   // sel: a K64_WX_ type, or -1 for random
  hour = h;
  wx_sel = sel;
  wx.random = sel < 0;
  if (sel >= 0) k64_weather_set(&wx, (u32)sel, true);
}

// The player's car repainted at once (palettes re-tinted); the rivals stay.
static void recolor_player(void) {
  for (int i = 0; i < 3; i++) car_col[0][i] = palette[sel_col][i];
  if (!cc_on[0] || !owncar_recolor(&own_cars, &occ[0], car_col[0])) {
    build_car(0, car[0].def);
    cc_build(0, car[0].def, sel_col);
  }
}

static void pv_store(void) {
  pv_course = sel_course; pv_cls = sel_cls; pv_car = sel_car; pv_col = sel_col; pv_diff = sel_diff;
}

// Behind the menus the attract race shows what the setup pages choose.
static void preview_sync(void) {
  if (play_kind != PLAY_ATTRACT) return;
  int l[NDEF];
  sel_car %= cls_cars(sel_cls, l);
  if (sel_course != pv_course) {
    course_build();
    race_setup();
  } else if (sel_cls != pv_cls || sel_car != pv_car || sel_diff != pv_diff) race_setup();
  else if (sel_col != pv_col) recolor_player();
  pv_store();
}

// The attract race behind the title: six cars on the autopilot, the menu's car and circuit.
static void attract_start(void) {
  if (saved_course >= 0) {
    sel_course = saved_course;
    saved_course = -1;
    course_build();
  }
  play_kind = PLAY_ATTRACT;
  autopilot = true;
  manual = false;
  car[0].sim = false;
  set_world(START_HOUR, START_WX);
  race_setup();
  pv_store();
}

// An arcade race or a time attack with the menu's choices: rivals drawn again, player on the grid.
static void race_begin(int kind) {
  play_kind = kind;
  autopilot = false;
  manual = fe_gear != 0;
  car[0].sim = fe_sim != 0;
  set_world(hours[fe_hour].h, fe_wx - 1);
  race_setup();
  fe_play();
}

// The calendar's race: circuit, hour and weather; the rivals and the points stay.
static void champ_race(void) {
  if (sel_course != calendar[champ_no].course) {
    sel_course = calendar[champ_no].course;
    course_build();
  }
  set_world(calendar[champ_no].hour, calendar[champ_no].wx);
  race_restart();
}

static void champ_begin(void) {
  saved_course = sel_course;
  sel_course = calendar[0].course;
  course_build();
  champ_no = 0;
  for (int k = 0; k < NCAR; k++) champ_pts[k] = 0;
  play_kind = PLAY_CHAMP;
  autopilot = false;
  manual = fe_gear != 0;
  car[0].sim = fe_sim != 0;
  set_world(calendar[0].hour, calendar[0].wx);
  race_setup();
  fe_play();
}

static int fmt_time(char *o, u32 n, float t) {
  int s = (int)t;
  return k64_snprintf(o, n, "%d:%02d.%02d", s / 60, s % 60, (int)((t - (float)s) * 100.f));
}

static void slot_name(char *b, u32 n, int k) {
  if (k) k64_snprintf(b, n, "#%d %s", k + 1, defs[car[k].def].name);
  else k64_snprintf(b, n, "YOU  %s", defs[car[0].def].name);
}

static void rank_race(int *ord) {   // grid slots in finishing order
  for (int i = 0; i < ncar; i++) ord[i] = i;
  for (int i = 1; i < ncar; i++)
    for (int j = i; j > 0 && car[ord[j]].place < car[ord[j - 1]].place; j--) {
      int t = ord[j];
      ord[j] = ord[j - 1];
      ord[j - 1] = t;
    }
}

static void rank_points(int *ord) {   // grid slots by championship points
  for (int i = 0; i < NCAR; i++) ord[i] = i;
  for (int i = 1; i < NCAR; i++)
    for (int j = i; j > 0 && champ_pts[ord[j]] > champ_pts[ord[j - 1]]; j--) {
      int t = ord[j];
      ord[j] = ord[j - 1];
      ord[j - 1] = t;
    }
}

// The player has finished: positions (rivals still running count by progress), best lap, record.
static void race_over(void) {
  char *o = card_text, *e = card_text + sizeof card_text;
  const car_t *p = &car[0];
  static char head[32];
  if (play_kind == PLAY_TIME) {
    bool stage = courses[sel_course].stage;
    float *rec = &ta_best[sel_course][defs[p->def].cls], t = stage ? p->total : p->best;
    bool fresh = t < 1e8f && (*rec <= 0.f || t < *rec);
    if (fresh) *rec = t;
    o += k64_snprintf(o, (u32)(e - o), "%s  /  %s\n\nTotal time   ", courses[sel_course].name, defs[p->def].name);
    o += fmt_time(o, (u32)(e - o), p->total);
    if (!stage) {
      o += k64_snprintf(o, (u32)(e - o), "\nBest lap       ");
      o += fmt_time(o, (u32)(e - o), p->best);
    }
    if (fresh) o += k64_snprintf(o, (u32)(e - o), "\n\n\x02NEW RECORD\x01");
    else if (*rec > 0.f) {
      o += k64_snprintf(o, (u32)(e - o), "\n\nRecord   ");
      o += fmt_time(o, (u32)(e - o), *rec);
    }
    fe_card("TIME ATTACK", card_text, ACT_DONE, ACT_DONE);
    return;
  }
  int ord[NCAR];
  rank_race(ord);
  bool champ = play_kind == PLAY_CHAMP;
  for (int i = 0; i < ncar; i++) {
    int k = ord[i];
    char who[40];
    slot_name(who, sizeof who, k);
    o += k64_snprintf(o, (u32)(e - o), "%s%d  %s   ", k ? "" : "\x02", i + 1, who);
    if (car[k].done) o += fmt_time(o, (u32)(e - o), car[k].total);
    else o += k64_snprintf(o, (u32)(e - o), "--");
    if (champ) {
      champ_pts[k] += pts_table[i];
      o += k64_snprintf(o, (u32)(e - o), "   +%d", pts_table[i]);
    }
    o += k64_snprintf(o, (u32)(e - o), "%s\n", k ? "" : "\x01");
  }
  if (p->best < 1e8f) {
    o += k64_snprintf(o, (u32)(e - o), "\nBest lap  ");
    o += fmt_time(o, (u32)(e - o), p->best);
  }
  if (champ) {
    k64_snprintf(head, sizeof head, "RACE %d OF %d", champ_no + 1, NRACE);
    fe_card(head, card_text, ACT_STANDINGS, ACT_STANDINGS);
  } else {
    k64_snprintf(head, sizeof head, "FINISHED %s", nth[p->place]);
    fe_card(head, card_text, ACT_DONE, ACT_DONE);
  }
}

// Called every frame: the finished race gets its card after a few seconds, the attract race starts over.
static void race_end_check(void) {
  if (race_state != RACE_DONE || done_t < 4.f) return;
  if (play_kind == PLAY_ATTRACT) {
    race_restart();
    return;
  }
  race_state = RACE_OVER;
  race_over();
}

static void standings(bool final) {
  char *o = card_text, *e = card_text + sizeof card_text;
  int ord[NCAR];
  rank_points(ord);
  o += k64_snprintf(o, (u32)(e - o), "After race %d of %d\n\n", champ_no + 1, NRACE);
  for (int i = 0; i < NCAR; i++) {
    int k = ord[i];
    char who[40];
    slot_name(who, sizeof who, k);
    o += k64_snprintf(o, (u32)(e - o), "%s%d  %s   %d pts%s\n", k ? "" : "\x02", i + 1, who, champ_pts[k], k ? "" : "\x01");
  }
  fe_card(final ? "FINAL STANDINGS" : "STANDINGS", card_text, final ? ACT_CHAMPION : ACT_NEXT, final ? ACT_CHAMPION : ACT_NEXT);
}

static void champion_card(void) {
  int ord[NCAR], me = 0;
  rank_points(ord);
  while (ord[me] != 0) me++;
  char who[40];
  slot_name(who, sizeof who, ord[0]);
  k64_snprintf(card_text, sizeof card_text, "%s%s%s takes the championship with %d points.\n\nYour result: %s with %d points.",
               ord[0] ? "" : "\x02", who, ord[0] ? "" : "\x01", champ_pts[ord[0]], nth[me + 1], champ_pts[0]);
  fe_card(ord[0] ? "CHAMPIONSHIP OVER" : "CHAMPION", card_text, ACT_DONE, ACT_DONE);
}

static void front_action(int act) {
  switch (act) {
  case ACT_ARCADE: race_begin(PLAY_ARCADE); break;
  case ACT_TIME: race_begin(PLAY_TIME); break;
  case ACT_CHAMP: champ_begin(); break;
  case ACT_STANDINGS: standings(champ_no == NRACE - 1); break;
  case ACT_NEXT:
    champ_no++;
    champ_race();
    fe_play();
    break;
  case ACT_CHAMPION: champion_card(); break;
  case ACT_DONE:
    attract_start();
    fe_page(PAGE_MAIN);
    break;
  case ACT_CONTROLS:
    fe_card("CONTROLS", "Stick: steer     A: throttle     B: brake, reverse\nR: handbrake     Z: camera\n"
            "D-pad down: arcade / simulation     C up / down: gear\nC right: automatic / manual     C left: weather\n"
            "D-pad left / right: time of day\nSTART: pause     L: graphics options", FE_NONE, FE_NONE);
    break;
  case ACT_CREDITS:
    fe_card("CREDITS", "A kestrel64-sdk showcase. Circuits swept from splines, car models baked offline, arcade and "
            "simulation vehicle models, sky, weather and engine sound from the SDK kits.", FE_NONE, FE_NONE);
    break;
  case FE_RESTART:
    if (play_kind == PLAY_CHAMP) champ_race();
    else race_restart();
    break;
  case FE_QUIT: attract_start(); break;
  }
}

static void front_init(void) {
  K64_ASSERT(k64_font_from_blob(&font_title, f_title) && k64_font_from_blob(&font_menu, f_menu));
  fe_init(&(fe_cfg_t){ .title = "APEX CIRCUIT", .tag = "GRAND PRIX RACING", .big = &font_title, .body = &font_menu,
                       .pages = pages, .npages = PAGE_COUNT, .accent = 0xE8452CFF, .w = W, .h = H });
}

static float progress(const car_t *c) {
  if (c->done) return 1e6f - c->total;
  float f = dot(sub(c->org, cc[c->seg]), tt[c->seg]) / seg_len;
  return (float)(c->lap * nseg + c->seg) + f - (c->seg > nseg / 2 && c->lap == 0 ? (float)nseg : 0.f);
}

static void scene_update(float dt, const k64_pad_t *pad) {
  if (race_state == RACE_COUNT) {
    count_t -= dt;
    if (count_t <= 0.f) race_state = RACE_ON;
  } else race_t += dt;
  if (race_state == RACE_DONE) done_t += dt;
  bool go = race_state != RACE_COUNT;
  for (int k = 0; k < ncar; k++) {
    car_t *c = &car[k];
    k64_veh_input_t in = { 0 };
    if (k == 0 && !autopilot && !c->done) {
      float st = clampf((float)pad->x / 70.f, -1.f, 1.f);
      in.steer = absf(st) < 0.08f ? 0.f : st;
      in.throttle = (pad->held & K64_PAD_A) ? 1.f : 0.f;
      in.brake = (pad->held & K64_PAD_B) ? 1.f : 0.f;
      in.handbrake = (pad->held & K64_PAD_R) != 0;
      in.shift = (pad->pressed & K64_PAD_CUP) ? 1 : (pad->pressed & K64_PAD_CDOWN) ? -1 : 0;
    } else car_ai(c, &in);
    if (!go) { in.throttle = 0.f; in.brake = 0.f; in.handbrake = true; }   // brake at a stop would reverse
    if (c->done && k) { in.throttle *= 0.5f; }
    c->s.automatic = !manual;
    car_tune(c);
    car_step(c, &in, dt);
    track_follow(c, race_t);
    if (car_rescue(c, dt, go && !c->done)) track_follow(c, race_t);
    if (k == 0 && c->res.impact > 3.f) { hit_pending = 1; hit_vol = sat(c->res.impact / 15.f); }
  }
  // car against car (arcade bodies; the simulated player is pushed by the walls only)
  for (int i = 0; i < ncar; i++)
    for (int j = i + 1; j < ncar; j++) {
      if (car[i].sim || car[j].sim) continue;
      k64_vec3_t d = sub(car[i].a.pos, car[j].a.pos);
      if (dot(d, d) > 25.f) continue;
      float imp = k64_veh_arcade_collide(&car[i].a, &car[j].a);
      if (imp > 2.f && (i == 0 || j == 0)) { hit_pending = 1; hit_vol = sat(imp / 12.f); }
    }
  if (race_state == RACE_ON && car[0].done) race_state = RACE_DONE;
  // stage: the player's sector times against the best run on this course and class
  hud_split_t -= dt;
  if (courses[sel_course].stage && car[0].nsplit > hud_split) {
    int sct = hud_split = car[0].nsplit, cl = defs[car[0].def].cls;
    float *best = stage_best[sel_course][cl];
    hud_split_has = best[sct - 1] > 0.f;
    hud_split_d = car[0].split[sct - 1] - best[sct - 1];
    hud_split_t = 4.f;
    if (sct == 3 && (best[2] <= 0.f || car[0].split[2] < best[2]))
      for (int i = 0; i < 3; i++) best[i] = car[0].split[i];
  }
  for (int i = 0; i < ncar; i++) {
    int place = 1;
    float pi = progress(&car[i]);
    for (int j = 0; j < ncar; j++)
      if (j != i && progress(&car[j]) > pi) place++;
    car[i].place = place;
  }
}

// Effects the list reads (particles, skid trails, blob shadows): written after the wait for the
// previous list, never while it is in flight.
static void scene_fx(float dt) {
  for (int k = 0; k < ncar; k++) car_fx(&car[k], k, dt);
  part_update(dt);
  k64_decal_update(&skids, dt);
  {   // blob shadows under the cars, fainter at night and in fog
    u32 a = (u32)((40.f + 110.f * sky.day) * (1.f - wx.cur.fog * 0.5f));
    k64_decal_reset(&shadows);
    for (int k = 0; k < ncar; k++) {
      const car_def_t *d = &defs[car[k].def];
      k64_decal_add(&shadows, car[k].org, car[k].up, car[k].fw, d->tx + 0.25f, d->wz + 1.f, a);
    }
  }
}

static void build_glows(k64_vec3_t eye) {
  k64_glow_batch_clear(&glows);
  float lum = 0.3f + 0.7f * sky.day;
  k64_part_glows(&parts, &glows, &glow, lum);
  // street lamps; the covered section's ceiling lights are always on
  for (int i = 0; i < nlamp && lamp_k > 0.01f; i++) {
    k64_vec3_t d = sub(lamp_head[i], eye);
    if (dot(d, d) > 260.f * 260.f) continue;
    k64_glow_add(&glows, &glow, lamp_head[i], 1.6f, rgba(1, 0.85f, 0.55f, lamp_k), K64_GLOW_SOFT);
  }
  for (int i = 0; i < nseg; i++)
    if (tun[i]) {
      k64_vec3_t d = sub(cc[i], eye);
      if (dot(d, d) > 200.f * 200.f) continue;
      k64_glow_add(&glows, &glow, lat(i, -4.f, TUN_H - 0.25f), 0.9f, rgba(1, 0.95f, 0.8f, 0.8f), K64_GLOW_SOFT);
      k64_glow_add(&glows, &glow, lat(i, 4.f, TUN_H - 0.25f), 0.9f, rgba(1, 0.95f, 0.8f, 0.8f), K64_GLOW_SOFT);
    }
  // cars: headlights, tail lights (brighter on the brake)
  for (int k = 0; k < ncar; k++) {
    car_t *c = &car[k];
    bool brake = c->in.brake > 0.1f && c->speed > 0.5f;
    float tail = brake ? 1.f : car_k * 0.7f;
    const car_def_t *d = &defs[c->def];
    if (car_k > 0.01f && d->hy > 0.f)
      for (int s = -1; s <= 1; s += 2) {
        k64_glow_add(&glows, &glow, car_pt(c, d->lx * (float)s, d->hy, d->hz), 0.5f, rgba(1, 1, 0.9f, car_k), K64_GLOW_SOFT);
        if (k == 0 || cam_mode == 2)
          k64_glow_add(&glows, &glow, car_pt(c, d->lx * (float)s, d->hy, d->hz + 0.12f), 1.6f, rgba(0.9f, 0.9f, 0.8f, car_k * 0.3f),
                       K64_GLOW_STAR);
      }
    if (tail > 0.05f)
      for (int s = -1; s <= 1; s += 2)
        k64_glow_add(&glows, &glow, car_pt(c, d->lx * (float)s, d->ty, d->tz), brake ? 0.55f : 0.35f, rgba(1, 0.08f, 0.04f, tail),
                     K64_GLOW_SOFT);
  }
}

// light pool colours (additive)
static void pool_colors(void) {
  k64_geo_t *g = &geo[M_POOL];
  float k = lamp_k * 0.85f;
  for (u32 i = 0; i < g->nq * 4; i++) {
    g->v[i].r = (u8)(255.f * k); g->v[i].g = (u8)(200.f * k); g->v[i].b = (u8)(130.f * k);
  }
  k64_dcache_writeback(g->v, g->nq * 4 * sizeof(k64_vtx_t));
  float b = car_k * 0.8f;
  for (int i = 0; i < 4; i++) { beam_v[i].r = (u8)(240.f * b); beam_v[i].g = (u8)(235.f * b); beam_v[i].b = (u8)(210.f * b); }
  k64_dcache_writeback(beam_v, sizeof beam_v);
}

// ---- drawing -----------------------------------------------------------------------------------
static k64_mtxfx_t mtx_sky, mtx_mtn, mtx_world, mtx_car[NCAR], mtx_wheel[NCAR][4] K64_ALIGN(16);
static k64_kgfx_lights_t lt_world, lt_car[NCAR] K64_ALIGN(16);
static k64_kgfx_texgen_t tg_car[NCAR];   // reflection map coordinates per car (quality mode)
static k64_mat4_t view_mx;               // world -> view, for the texgen blocks
static k64_mat_t paint_env, glass_env;
static u32 drawn_q;

static void basis(k64_mat4_t *m, k64_vec3_t o, k64_vec3_t ax, k64_vec3_t ay, k64_vec3_t az) {
  k64_mat4_identity(m);
  m->m[0][0] = ax.x; m->m[0][1] = ax.y; m->m[0][2] = ax.z;
  m->m[1][0] = ay.x; m->m[1][1] = ay.y; m->m[1][2] = ay.z;
  m->m[2][0] = az.x; m->m[2][1] = az.y; m->m[2][2] = az.z;
  m->m[3][0] = o.x; m->m[3][1] = o.y; m->m[3][2] = o.z;
}
// viewproj x model x (1 / UNIT) to fixed point
static void mvp_fixed(k64_mtxfx_t *out, const k64_mat4_t *viewproj, const k64_mat4_t *model) {
  k64_mat4_t sc, m, mvp;
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&m, model, &sc);
  k64_mat4_mul(&mvp, viewproj, &m);
  k64_mtx_to_fixed(out, &mvp);
}

// Chunk ranges of material m: common + near-only for near chunks, common + far-only for far
// ones; adjacent ranges are merged into one draw.
static void draw_chunks(k64_kgfx_list_t *l, int m, const u8 *vis) {
  const k64_geo_t *g = &geo[m];
  bool bound = false;
  u32 a = 0, b = 0;   // pending run
  for (int c = 0; c <= nchunk; c++) {
    u32 r[2][2], nr = 0;
    if (c == nchunk) {
      r[0][0] = r[0][1] = ~0u;   // flush
      nr = 1;
    } else if (vis[c]) {
      u32 q0 = chunk_q[0][m][c], qc = chunk_q[1][m][c], qn = chunk_q[2][m][c], q1 = chunk_q[0][m][c + 1];
      r[0][0] = q0;
      r[0][1] = chunk_far[c] ? qc : qn;
      r[1][0] = qn;
      r[1][1] = q1;
      nr = chunk_far[c] ? 2 : 1;
    }
    for (u32 k = 0; k < nr; k++) {
      if (r[k][0] == b && b > a) { b = r[k][1]; continue; }
      if (r[k][1] == r[k][0] && c < nchunk) continue;
      if (b > a) {
        if (!bound) { k64_mat_bind(l, &mats[m]); bound = true; }
        k64_geo_draw(l, g->v + a * 4, b - a);
        drawn_q += b - a;
      }
      a = r[k][0];
      b = r[k][1];
    }
  }
}
// Car k: body and glass, then the wheels (front ones steered) unless lod 3.
static void draw_car(k64_kgfx_list_t *l, int k, const k64_mat4_t *viewproj, u32 lod, bool refl, const k64_kgfx_light_t *lt,
                     const u8 *amb) {
  car_t *c = &car[k];
  k64_mat4_t model;
  basis(&model, c->org, c->fw, c->up, c->rt);
  mvp_fixed(&mtx_car[k], viewproj, &model);
  k64_kgfx_mtx(l, &mtx_car[k]);
  k64_kgfx_lights_set(&lt_car[k], lt, 2, amb[0], amb[1], amb[2], &model);
  k64_kgfx_lights(l, &lt_car[k]);
  // quality: the body and the glass reflect the sky, the sun and the lamps (sphere map)
  if (refl) {
    k64_mat4_t mv;
    k64_mat4_mul(&mv, &view_mx, &model);
    k64_kgfx_texgen_set(&tg_car[k], &mv, SC_ENV, SC_ENV);
    k64_kgfx_texgen(l, &tg_car[k]);
  }
  if (cc_on[k]) {
    k64_mat_bind(l, occ[k].textured ? &occ[k].mat : refl ? &paint_env : &mats[M_SOLID]);
    k64_kgfx_call(l, occ[k].list[lod >= 1]);
    drawn_q += occ[k].tris[lod >= 1] / 2u;
    if (occ[k].split && lod == 0) {   // own model, near: paint and glass (sky reflection in quality mode)
      if (refl && !occ[k].npages) k64_mat_bind(l, &paint_env);   // (paged: own pages, baked shine)
      k64_kgfx_call(l, occ[k].list[OWNCAR_PAINT]);
      if (refl && !occ[k].npages) k64_mat_bind(l, &glass_env);
      k64_kgfx_call(l, occ[k].list[OWNCAR_GLASS]);
      if (refl && occ[k].npages) owncar_shine_draw(l, &occ[k]);   // the sky over the pages (tg_car: 32 x 32)
      drawn_q += (occ[k].tris[OWNCAR_PAINT] + occ[k].tris[OWNCAR_GLASS]) / 2u;
    }
  } else
  {
    k64_mat_bind(l, refl ? &paint_env : &mats[M_SOLID]);
    u32 body_q = lod >= 2 ? paint_far[k] : paint_g[k].nq;
    k64_geo_draw(l, paint_g[k].v, body_q);
    if (refl) k64_mat_bind(l, &glass_env);
    k64_geo_draw(l, glass_g[k].v, glass_g[k].nq);
    drawn_q += body_q + glass_g[k].nq;
  }
  if (lod >= 3) return;
  for (int w = 0; w < 4; w++) {
    float st = w < 2 ? c->steer : 0.f, cs = k64_cosf(st), sn = k64_sinf(st);
    k64_vec3_t wf = add(mul(c->fw, cs), mul(c->rt, sn));
    k64_vec3_t side = (w & 1) ? c->rt : mul(c->rt, -1.f);
    // the axle turns with the steering: square to the wheel heading, or the wheel shears
    k64_vec3_t axle = sub(mul(c->rt, cs), mul(c->fw, sn)), out = (w & 1) ? axle : mul(axle, -1.f);
    k64_vec3_t wz = k64_vec3_cross(wf, out);
    // roll about the axle: the top of the tyre goes forward (the left wheels' axle points the other way)
    float r = (w & 1) ? wheel_roll[k] : -wheel_roll[k], rc = k64_cosf(r), rs = k64_sinf(r);
    k64_vec3_t rx = add(mul(wf, rc), mul(wz, rs)), rz = sub(mul(wz, rc), mul(wf, rs));
    k64_mat4_t wm;
    const car_def_t *d = &defs[c->def];
    k64_vec3_t at = c->wheel[w];
    float wr = d->wr;
    if (cc_on[k]) {   // the model's axles, track and wheel size
      k64_vec3_t f = mul(c->fw, w < 2 ? occ[k].hw - d->wz : d->wz - occ[k].hw);
      at = add(at, add(f, add(mul(side, occ[k].tx - d->tx), mul(c->up, occ[k].wr - d->wr))));
      wr = occ[k].wr;
    }
    float sr = wr / 0.33f, sw = (w < 2 ? d->fw : d->rw) / 0.24f * wr / d->wr;   // the unit wheel scaled to the tyres
    basis(&wm, at, mul(rx, sr), mul(out, sw), mul(rz, sr));
    mvp_fixed(&mtx_wheel[k][w], viewproj, &wm);
  }
  if (cc_on[k] && lod < 2) {   // the model's own wheel; far away the cheap built one
    k64_mat_bind(l, occ[k].textured ? &occ[k].mat : &mats[M_SOLID]);
    for (int w = 0; w < 4; w++) { k64_kgfx_mtx(l, &mtx_wheel[k][w]); k64_kgfx_call(l, occ[k].list[OWNCAR_WHEEL]); }
    drawn_q += 4u * occ[k].tris[OWNCAR_WHEEL] / 2u;
    return;
  }
  const k64_geo_t *wg = lod == 0 ? &wheel_g : lod == 1 ? &wheel6_g : &wheel4_g;
  const k64_geo_t *hg = lod == 0 ? &hub_g : lod == 1 ? &hub6_g : 0;
  k64_mat_bind(l, &tyre_mat);
  for (int w = 0; w < 4; w++) { k64_kgfx_mtx(l, &mtx_wheel[k][w]); k64_geo_draw(l, wg->v, wg->nq); }
  drawn_q += 4 * wg->nq;
  if (!hg) return;
  k64_mat_bind(l, &hub_mat);
  for (int w = 0; w < 4; w++) { k64_kgfx_mtx(l, &mtx_wheel[k][w]); k64_geo_draw(l, hg->v, hg->nq); }
  drawn_q += 4 * hg->nq;
}

static void draw(const k64_mat4_t *viewproj, k64_vec3_t eye, int fog0, int fog1, bool audio_on, k64_mixrec_t *recs) {
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  if (audio_on) k64_kgfx_audio(&l, recs);
  k64_kgfx_viewport(&l, &vp);
  drawn_q = 0;
  k64_kgfx_light_t lt[2] = {
    { sky.key_dir, sky.key[0], sky.key[1], sky.key[2] },
    { sky.fill_dir, sky.fill[0], sky.fill[1], sky.fill[2] },
  };
  // sky and mountains around the eye (no depth), mountains hazed up to a cap
  k64_mat4_t place, m;
  k64_mat4_identity(&place);
  place.m[0][0] = place.m[1][1] = place.m[2][2] = 1.f / UNIT;
  place.m[3][0] = eye.x; place.m[3][2] = eye.z;
  k64_mat4_mul(&m, viewproj, &place);
  k64_mtx_to_fixed(&mtx_sky, &m);
  k64_sky_stars_scale(&sky, &m, &vp);
  k64_kgfx_mtx(&l, &mtx_sky);
  k64_sky_draw(&l, &sky);
  place.m[3][1] = eye.y * 0.15f;
  k64_mat4_mul(&m, viewproj, &place);
  k64_mtx_to_fixed(&mtx_mtn, &m);
  k64_kgfx_mtx(&l, &mtx_mtn);
  k64_kgfx_fog_max(&l, fog0, fog1, (u32)(150.f * (1.f - 0.6f * wx.cur.fog)) + 60u);
  k64_mat_bind(&l, &mtn_mat);
  {
    k64_frustum_t fm;
    k64_frustum_from_matrix(&fm, &m);
    k64_geo_cells_draw(&l, mtn_v, mtn_g.nq, &mtn_cells, &fm, K64_FRUSTUM_SIDES);
  }
  // world: ground tiles (no depth), then the track chunks material by material
  k64_kgfx_fog(&l, fog0, fog1);
  k64_mat4_t id;
  k64_mat4_identity(&id);
  mvp_fixed(&mtx_world, viewproj, &id);
  k64_kgfx_mtx(&l, &mtx_world);
  k64_kgfx_lights_set(&lt_world, lt, 2, sky.amb[0], sky.amb[1], sky.amb[2], &id);
  k64_kgfx_lights(&l, &lt_world);
  k64_frustum_t f;
  k64_frustum_from_matrix(&f, viewproj);
  k64_mat_bind(&l, &ground_mat);
  for (u32 q = 0; q < ground_g.nq;) {
    // runs of visible tiles
    u32 a = q;
    while (q < ground_g.nq) {
      const k64_vtx_t *v = &ground_v[q * 4];
      k64_vec3_t lo = V((float)v[0].x / UNIT, GROUND_Y, (float)v[2].z / UNIT), hi = V((float)v[2].x / UNIT, GROUND_Y + 0.1f, (float)v[0].z / UNIT);
      if (!k64_frustum_aabb(&f, lo, hi)) break;
      q++;
    }
    if (q > a) { k64_geo_draw(&l, ground_v + a * 4, q - a); drawn_q += q - a; }
    else q++;
  }
  u8 vis[MAXCHUNK];
  chunk_far_n = 0;
  for (int c = 0; c < nchunk; c++) {
    vis[c] = (u8)k64_frustum_aabb(&f, chunk_lo[c], chunk_hi[c]);
    // level by the point closest to the eye of the chunk pair (2 x CHUNK segments: the level
    // granularity stays that of the former 8-segment chunks while culling goes by 4)
    int c2 = (c ^ 1) < nchunk ? c ^ 1 : c;
    k64_vec3_t lo = V(minf2(chunk_lo[c].x, chunk_lo[c2].x), minf2(chunk_lo[c].y, chunk_lo[c2].y), minf2(chunk_lo[c].z, chunk_lo[c2].z));
    k64_vec3_t hi = V(maxf2(chunk_hi[c].x, chunk_hi[c2].x), maxf2(chunk_hi[c].y, chunk_hi[c2].y), maxf2(chunk_hi[c].z, chunk_hi[c2].z));
    k64_vec3_t p = V(clampf(eye.x, lo.x, hi.x), clampf(eye.y, lo.y, hi.y), clampf(eye.z, lo.z, hi.z));
    chunk_far[c] = (u8)k64_lod_pick(&chunk_lod, chunk_far[c], k64_lod_px(viewproj, p, 1.f, H));
    chunk_far_n += vis[c] && chunk_far[c];
  }
  for (int i = 0; i < M_POOL; i++) draw_chunks(&l, i, vis);
  // cars: body, then wheels (front ones steered)
  for (int k = 0; k < ncar; k++) {
    car_t *c = &car[k];
    // the matrix is also used by the headlight beam, which can be in view when the body is not
    k64_mat4_t model;
    basis(&model, c->org, c->fw, c->up, c->rt);
    mvp_fixed(&mtx_car[k], viewproj, &model);
    if (!k64_frustum_sphere(&f, add(c->org, V(0, 0.7f, 0)), 3.f)) continue;
    u32 lod = car_lod_cur[k] = k64_lod_pick(&car_lod, car_lod_cur[k], k64_lod_px(viewproj, add(c->org, V(0, 0.7f, 0)), 2.6f, H));
    lod_hist[lod]++;
    draw_car(&l, k, viewproj, lod, sc_on(SC_REFLECT) && lod < 2, lt, sky.amb);
  }
  // translucent: skid marks, light pools, glows, rain (no fog: it would replace the alpha)
  k64_kgfx_fog_off(&l);
  k64_kgfx_mtx(&l, &mtx_world);
  k64_decal_draw(&l, &skids);
  k64_decal_draw(&l, &shadows);
  if (lamp_k > 0.01f) draw_chunks(&l, M_POOL, vis);
  if (car_k > 0.01f)
    for (int k = 0; k < ncar; k++) {
      if (defs[car[k].def].hy <= 0.f || !k64_frustum_sphere(&f, car_pt(&car[k], 0, 0, 9.f), 10.f)) continue;
      k64_kgfx_mtx(&l, &mtx_car[k]);
      k64_mat_bind(&l, &mats[M_POOL]);
      k64_geo_draw(&l, beam_v, 1);
    }
  // glows and rain take model units: viewproj x (1 / UNIT)
  k64_mat4_identity(&place);
  place.m[0][0] = place.m[1][1] = place.m[2][2] = 1.f / UNIT;
  k64_mat4_mul(&m, viewproj, &place);
  k64_kgfx_mtx(&l, &mtx_world);
  k64_glow_draw(&l, &glow, &glows, &m, &vp, true);
  k64_weather_draw(&l, &wx, &glow, &m, &vp);
  k64_kgfx_end(&l);
  k64_dcache_writeback(&mtx_sky, sizeof mtx_sky);
  k64_dcache_writeback(&mtx_mtn, sizeof mtx_mtn);
  k64_dcache_writeback(&mtx_world, sizeof mtx_world);
  k64_dcache_writeback(mtx_car, sizeof mtx_car);
  k64_dcache_writeback(mtx_wheel, sizeof mtx_wheel);
  k64_dcache_writeback(&lt_world, sizeof lt_world);
  k64_dcache_writeback(lt_car, sizeof lt_car);
  k64_dcache_writeback(tg_car, sizeof tg_car);
  k64_kgfx_run(&l);
}

// Co-driver call for the next bend 16..110 m ahead: direction and grade by radius (6 fast .. 1
// slow, then hairpin), as rally pace notes do.
static bool pace_note(const car_t *c, int *grade, int *dir, int *dist) {
  for (int k = 2; k < 14; k++) {
    int j = segi(c->seg + k);
    float a = wrap_pi(yaw_of(tt[segi(j + 3)]) - yaw_of(tt[j]));
    if (absf(a) < 0.26f) continue;
    float r = 3.f * seg_len / absf(a);
    static const float lim[6] = { 14.f, 22.f, 32.f, 45.f, 62.f, 80.f };
    int gr = 0;
    while (gr < 6 && r > lim[gr]) gr++;
    *grade = gr;
    *dir = a > 0.f ? 1 : -1;
    *dist = (int)((float)k * seg_len / 10.f + 0.5f) * 10;
    return true;
  }
  return false;
}

// ---- audio -------------------------------------------------------------------------------------
static s16 eng_s[ENG_N + 1] K64_ALIGN(16), sq_s[SQ_N + 1] K64_ALIGN(16), noise_s[NOISE_N + 1] K64_ALIGN(16),
    hit_s[HIT_N + 1] K64_ALIGN(16);
static k64_mixer_t mixer;
static k64_mixrec_t recs[MAXREC] K64_ALIGN(16);
static s16 test_buf[FRAMES * 2] K64_ALIGN(16);

static void make_sounds(void) {
  // engine: a car four-stroke (k64/sfx.h: exhaust pulses, a touch of roughness)
  k64_sfx_engine_t e = { .fires = ENG_F, .res = 2.8f, .decay = 0.35f, .rough = 0.08f, .tone = 0.55f,
                         .sub = 0.3f, .seed = 0xCA5, .amp = 14000 };
  k64_sfx_engine(eng_s, ENG_N, &e);
  for (int i = 0; i < SQ_N; i++) {    // squeal: triangle
    float u = (float)i / SQ_N;
    sq_s[i] = (s16)((u < 0.5f ? 4.f * u - 1.f : 3.f - 4.f * u) * 12000.f);
  }
  sq_s[SQ_N] = sq_s[0];
  float lp = 0.f;
  for (int i = 0; i < NOISE_N; i++) {
    lp += (rnd() * 2.f - 1.f - lp) * 0.3f;
    noise_s[i] = (s16)clampf(lp * 42000.f, -30000.f, 30000.f);
  }
  noise_s[NOISE_N] = noise_s[0];
  lp = 0.f;
  for (int i = 0; i < HIT_N; i++) {   // crash: low thump plus decaying noise
    float env = 1.f - (float)i / HIT_N;
    lp += (rnd() * 2.f - 1.f - lp) * 0.25f;
    float thump = k64_sinf((float)i * 0.035f) * k64_exp2f(-(float)i * 0.0021640f);
    hit_s[i] = (s16)clampf((lp * env * env * 1.6f + thump) * 22000.f, -30000.f, 30000.f);
  }
  hit_s[HIT_N] = 0;
  k64_dcache_writeback(sq_s, sizeof sq_s);
  k64_dcache_writeback(noise_s, sizeof noise_s);
  k64_dcache_writeback(hit_s, sizeof hit_s);
}

enum { V_ENG, V_ENG2, V_AI1, V_AI2, V_SQUEAL, V_WIND, V_RAIN, V_HIT };
static u32 wave_step(float hz, int n) { return (u32)(hz * (float)n / (float)RATE * 65536.f); }
static u32 eng_step(float hz) { return k64_sfx_engine_step(hz, ENG_N, ENG_F, RATE); }
static float eng_hz = 40.f;               // player engine pitch, eased

static void audio_start(void) {
  k64_voice_t *v = mixer.v;
  k64_voice_play(&v[V_ENG], eng_s, ENG_N, 0, eng_step(40.f), 0, 0);
  k64_voice_play(&v[V_ENG2], eng_s, ENG_N, ENG_N / 2, eng_step(20.f), 0, 0);
  k64_voice_play(&v[V_AI1], eng_s, ENG_N, ENG_N / 4, eng_step(50.f), 0, 0);
  k64_voice_play(&v[V_AI2], eng_s, ENG_N, 3 * ENG_N / 4, eng_step(55.f), 0, 0);
  k64_voice_play(&v[V_SQUEAL], sq_s, SQ_N, 0, wave_step(760.f, SQ_N), 0, 0);
  k64_voice_play(&v[V_WIND], noise_s, NOISE_N, 0, 0x8000, 0, 0);
  k64_voice_play(&v[V_RAIN], noise_s, NOISE_N, 0, 0x18000, 0, 0);
}

static void audio_update(k64_vec3_t eye, k64_vec3_t right) {
  k64_voice_t *v = mixer.v;
  const car_t *p = &car[0];
  float asp = absf(p->speed), thr = p->in.throttle;
  float hz = (18.f + p->rpm * (1.f / 60.f) * 1.5f) * cls_info[defs[p->def].cls].pitch;
  eng_hz += (hz - eng_hz) * 0.35f;
  v[V_ENG].step = eng_step(eng_hz);
  v[V_ENG2].step = eng_step(eng_hz * 0.5f);   // crank rumble an octave down
  s16 ev = (s16)(3000.f + 3500.f * thr + 50.f * asp), ev2 = (s16)(1200.f + 1800.f * thr);
  k64_voice_volume(&v[V_ENG], ev, ev, FRAMES);
  k64_voice_volume(&v[V_ENG2], ev2, ev2, FRAMES);
  // the two nearest AI cars, panned from the camera
  int near[2] = { 1, 2 };
  float nd[2] = { 1e9f, 1e9f };
  for (int k = 1; k < ncar; k++) {
    k64_vec3_t d = sub(car[k].org, eye);
    float dd = dot(d, d);
    if (dd < nd[0]) { nd[1] = nd[0]; near[1] = near[0]; nd[0] = dd; near[0] = k; }
    else if (dd < nd[1]) { nd[1] = dd; near[1] = k; }
  }
  for (int n = 0; n < 2; n++) {
    const car_t *c = &car[near[n]];
    k64_vec3_t d = sub(c->org, eye);
    float dist = k64_sqrtf(dot(d, d) + 1e-4f);
    float pan = clampf(dot(d, right) / dist, -1.f, 1.f);
    float vol = ncar > 1 ? 5000.f / (1.f + dist / 10.f) * (0.5f + c->in.throttle * 0.5f) : 0.f;
    v[V_AI1 + n].step = eng_step((18.f + c->rpm * (1.5f / 60.f)) * cls_info[defs[c->def].cls].pitch);
    k64_voice_volume(&v[V_AI1 + n], (s16)(vol * (1.f - pan) * 0.7f), (s16)(vol * (1.f + pan) * 0.7f), FRAMES);
  }
  float slip = absf(p->res.slip);
  float sq = p->res.wheels >= 2 ? sat((slip - 2.5f) / 6.f) : 0.f;
  if (p->in.brake > 0.5f && asp > 12.f && !p->sim) sq = sq > 0.5f ? sq : 0.5f;
  v[V_SQUEAL].step = wave_step(700.f + slip * 15.f + 60.f * k64_sinf(race_t * 23.f), SQ_N);
  k64_voice_volume(&v[V_SQUEAL], (s16)(sq * 5000.f), (s16)(sq * 5000.f), FRAMES);
  s16 wv = (s16)clampf(asp * asp * 3.f, 0.f, 6000.f);
  v[V_WIND].step = 0x6000 + (u32)(asp * 400.f);
  k64_voice_volume(&v[V_WIND], wv, wv, FRAMES);
  s16 rv = (s16)(wx.cur.rain * 5000.f);
  k64_voice_volume(&v[V_RAIN], rv, rv, FRAMES);
  if (hit_pending) {
    s16 hv = (s16)(6000.f + 12000.f * hit_vol);
    k64_voice_play(&v[V_HIT], hit_s, HIT_N, K64_NO_LOOP, 0x10000, hv, hv);
    hit_pending = 0;
  }
}

// ---- self-test ---------------------------------------------------------------------------------
static u32 fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; k64_printf("[101] FAIL " __VA_ARGS__); } } while (0)

static void run(car_t *c, float thr, float brk, float steer, int frames) {
  k64_veh_input_t in = { thr, brk, steer, false, 0 };
  for (int i = 0; i < frames; i++) { car_step(c, &in, 1.f / 30); track_follow(c, 0.f); }
}

static void selftest_cpu(bool built) {
  CHECK(built, "colmesh build (needs %u bytes, %u tris)\n", col_need, ntri);
  for (int m = 0; m < M_COUNT; m++) CHECK(!geo[m].full, "geo %d full (%u)\n", m, geo[m].cap);
  CHECK(nseg > 120 && track_len > 1000.f, "track %d segs %d m\n", nseg, (int)track_len);
  // the sweep: a ray down hits the road at the centre line height, one across hits the armco
  int s = 5;   // on the start straight of every course
  k64_col_hit_t hit;
  bool h = k64_colmesh_ray(&mesh, lat(s, 2.f, 5.f), lat(s, 2.f, -5.f), &hit);
  CHECK(h && absf(hit.pos.y - cc[s].y) < 0.15f, "ground ray hit %d y %d cm (want %d)\n", h, (int)(hit.pos.y * 100),
        (int)(cc[s].y * 100));
  h = k64_colmesh_ray(&mesh, lat(s, 0.f, 0.5f), lat(s, 20.f, 0.5f), &hit);
  float d = h ? dot(sub(hit.pos, cc[s]), rr[s]) : 0.f;
  CHECK(h && absf(d - WALL_W) < 0.3f, "wall ray hit %d at %d cm\n", h, (int)(d * 100));
  // every model fits its geometry, the far body is the hull and more
  for (int i = 0; i < NDEF; i++) {
    build_car(0, i);
    CHECK(!paint_g[0].full && !glass_g[0].full, "car %s geometry full\n", defs[i].name);
    CHECK(paint_far[0] > 20 && paint_far[0] < paint_g[0].nq, "car %s far body %u of %u quads\n", defs[i].name,
          paint_far[0], paint_g[0].nq);
  }
  CHECK(!wheel6_g.full && !hub6_g.full && !wheel4_g.full, "far wheels geometry full\n");
  // chunk ranges in order; the far level of the track has fewer quads than the near one
  u32 nearq = 0, farq = 0;
  for (int m = 0; m < M_COUNT; m++)
    for (int c = 0; c < nchunk; c++) {
      CHECK(chunk_q[0][m][c] <= chunk_q[1][m][c] && chunk_q[1][m][c] <= chunk_q[2][m][c] &&
            chunk_q[2][m][c] <= chunk_q[0][m][c + 1], "chunk %d mat %d ranges\n", c, m);
      nearq += chunk_q[2][m][c] - chunk_q[0][m][c];
      farq += chunk_q[1][m][c] - chunk_q[0][m][c] + chunk_q[0][m][c + 1] - chunk_q[2][m][c];
    }
  CHECK(farq * 10 < nearq * 7, "far track %u quads, near %u\n", farq, nearq);
  k64_printf("[101] track lod: near %u quads, far %u\n", nearq, farq);
  // level of detail: thresholds, hysteresis both ways, clamp of a new object
  CHECK(k64_lod_pick(&car_lod, 9, 100.f) == 0 && k64_lod_pick(&car_lod, 9, 30.f) == 1 &&
        k64_lod_pick(&car_lod, 9, 10.f) == 2 && k64_lod_pick(&car_lod, 9, 2.f) == 3, "lod pick\n");
  CHECK(k64_lod_pick(&car_lod, 0, 40.f) == 0 && k64_lod_pick(&car_lod, 0, 35.f) == 1 &&
        k64_lod_pick(&car_lod, 1, 44.f) == 1 && k64_lod_pick(&car_lod, 1, 49.f) == 0, "lod hysteresis\n");
  // arcade: settles on four wheels, accelerates
  car_t t = { 0 };
  t.best = 1e9f;
  t.pow = 1.f;
  int flat = segi(-(int)(96.f / seg_len));   // 96 m before the line: level on every course
  car_place(&t, flat, 0.f, false);
  run(&t, 0.f, 0.f, 0.f, 60);
  CHECK(t.res.wheels == 4 && k64_vec3_len(t.a.vel) < 0.3f, "arcade settle wheels %d vel %d cm/s\n", t.res.wheels,
        (int)(k64_vec3_len(t.a.vel) * 100));
  run(&t, 1.f, 0.f, 0.f, 90);
  CHECK(t.speed > 14.f, "arcade 3 s: %d m/s\n", (int)t.speed);
  // simulation: settles, accelerates through the gears
  car_place(&t, flat, 0.f, true);
  t.s.automatic = true;
  run(&t, 0.f, 0.f, 0.f, 60);
  CHECK(t.res.wheels == 4 && k64_vec3_len(t.s.vel) < 0.3f && t.up.y > 0.98f, "sim settle wheels %d vel %d cm/s\n",
        t.res.wheels, (int)(k64_vec3_len(t.s.vel) * 100));
  run(&t, 1.f, 0.f, 0.f, 150);
  CHECK(t.speed > 15.f * surf_k(defs[t.def].cls) && t.gear >= 2, "sim 5 s: %d m/s gear %d\n", (int)t.speed, t.gear);
  // wall: driving square into the armco stops the car with an impact
  car_place(&t, 30, 8.f, false);
  float yaw = yaw_of(rr[30]);
  k64_veh_arcade_init(&t.a, lat(30, 8.f, 1.f), yaw);
  t.a.ray = k64_colmesh_hit_ray; t.a.push = k64_colmesh_sphere_push; t.a.user = &mesh;
  float imp = 0.f;
  for (int i = 0; i < 90; i++) {
    k64_veh_input_t in = { 1.f, 0.f, 0.f, false, 0 };
    car_step(&t, &in, 1.f / 30);
    if (t.res.impact > imp) imp = t.res.impact;
  }
  float la = dot(sub(t.org, cc[30]), rr[30]);
  CHECK(la < WALL_W && imp > 1.f, "wall: lateral %d cm impact %d\n", (int)(la * 100), (int)(imp * 10));
  // AI: a whole lap on its own for each class, the faster classes lapping quicker
  float lap_s[NCLS];
  for (int cl = 0; cl < NCLS; cl++) {
    t.def = 0;
    while (defs[t.def].cls != cl) t.def++;
    car_place(&t, segi(-2), 0.f, false);
    t.line = 0.f; t.skill = 0.95f; t.lap = 0; t.lap_max = 0; t.best = 1e9f;
    float tt_ = 0.f, vtop = 0.f;
    int rescues = 0;
    while (t.lap_max < 2 && tt_ < 140.f) {
      k64_veh_input_t in;
      car_ai(&t, &in);
      car_step(&t, &in, 1.f / 30);
      track_follow(&t, tt_);
      if (car_rescue(&t, 1.f / 30, true)) rescues++;
      if (t.speed > vtop) vtop = t.speed;
      tt_ += 1.f / 30;
    }
    CHECK(t.lap_max >= 2 && rescues == 0, "AI %s lap %d seg %d after %d s, rescues %d\n", cls_info[cl].name, t.lap_max,
          t.seg, (int)tt_, rescues);
    lap_s[cl] = t.best;
    k64_printf("[101] AI %s %s lap %d.%d s, top %d km/h (%d m)\n", cls_info[cl].name, defs[t.def].name, (int)t.best,
               (int)((t.best - (float)(int)t.best) * 10), (int)(vtop * 3.6f), (int)track_len);
  }
  CHECK(lap_s[2] < lap_s[1] && lap_s[1] < lap_s[0], "class lap order %d %d %d\n", (int)lap_s[0], (int)lap_s[1],
        (int)lap_s[2]);
  // engine voice makes sound (CPU mixer, same records as the RSP)
  audio_start();
  k64_voice_volume(&mixer.v[V_ENG], 8000, 8000, 0);
  u32 n = k64_mixer_build(&mixer, recs, MAXREC, test_buf, FRAMES);
  k64_mixer_run_cpu(recs);
  k64_dcache_invalidate(test_buf, sizeof test_buf);
  float e = 0.f;
  for (int i = 0; i < FRAMES * 2; i += 2) e += absf((float)test_buf[i]);
  e /= FRAMES;
  CHECK(n > 0 && e > 1000.f, "audio recs %u level %d\n", n, (int)e);
  for (int i = 0; i < K64_MIXER_VOICES; i++) mixer.v[i].on = false;
}

static void check_frame(const k64_surface_t *fb) {
  int road = 0, red = 0;
  const u16 *px = (const u16 *)fb->pixels;
  for (int y = 200; y < 236; y += 4)
    for (int x = 20; x < 300; x += 8) {
      u16 p = px[y * fb->width + x];
      int r = (p >> 11) & 31, g = (p >> 6) & 31, b = (p >> 1) & 31;
      if (absf((float)(r - g)) < 4 && absf((float)(g - b)) < 5 && r > 4 && r < 26) road++;
    }
  for (int y = 120; y < 220; y++)
    for (int x = 110; x < 210; x++) {
      u16 p = px[y * fb->width + x];
      int r = (p >> 11) & 31, g = (p >> 6) & 31, b = (p >> 1) & 31;
      if (r > 14 && r > g * 2 + 2 && r > b * 2 + 2) red++;
    }
  CHECK(road > 60, "road samples %d\n", road);
  CHECK(red > 30, "player car pixels %d\n", red);   // red panels of a textured model at chase distance
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 3 });   // showcase "Buffers" row: double / triple
  k64_rdp_init();
  k64_text_init();
  front_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  k64_viewport_set(&vp, W, H);
  k64_viewport_wnorm(&vp, NEAR, FAR);
  k64_dcache_writeback(&vp, sizeof vp);

  pool_v = k64_mem_alloc(K64_ZONE_TEX, POOL_Q * 4 * sizeof(k64_vtx_t), 16);
  cverts = k64_mem_alloc(K64_ZONE_HEAP, MAXCTRI * 3 * sizeof(k64_vec3_t), 16);
  cidx = k64_mem_alloc(K64_ZONE_HEAP, MAXCTRI * 3 * sizeof(u16), 16);
  colmem = k64_mem_alloc(K64_ZONE_HEAP, COLMEM, 16);
  paint_v = k64_mem_alloc(K64_ZONE_HEAP, NCAR * PAINT_Q * 4 * sizeof(k64_vtx_t), 16);
  glass_v = k64_mem_alloc(K64_ZONE_HEAP, NCAR * GLASS_Q * 4 * sizeof(k64_vtx_t), 16);
  K64_ASSERT(pool_v && cverts && cidx && colmem && paint_v && glass_v);
  cc_init();
  k64_sky_init(&sky, UNIT, 300.f, 200);
  k64_weather_init(&wx, UNIT, 400, 0xD21BEu);
  k64_glow_init(&glow, UNIT);
  k64_glow_batch_init(&glows, 320);
  k64_part_init(&parts, part_buf, NPART);
  u8 *blob[M_COUNT] = { t_track, t_kerb, t_grass, t_armco, t_concrete, t_chequer, 0, t_leaves, t_crowd, 0 };
  for (int i = 0; i < M_COUNT; i++) {
    u32 flags = K64_MAT_FOG | K64_MAT_WRAP;
    if (i == M_ARMCO) flags |= K64_MAT_TWO;
    if (i == M_LEAVES) flags |= K64_MAT_CUTOUT | K64_MAT_TWO;
    if (i == M_CROWD) flags |= K64_MAT_CUTOUT;
    if (blob[i]) K64_ASSERT(k64_tex_from_blob(&tex[i], blob[i]));
    if (i == M_POOL) k64_mat_init(&mats[i], &glow.pool, K64_MAT_ADD | K64_MAT_UNLIT);
    else k64_mat_init(&mats[i], blob[i] ? &tex[i] : 0, blob[i] ? flags : K64_MAT_FOG);
    geo_new(&geo[i], mat_cap[i]);
    k64_geo_tex(&geo[i], 32, 32);
    k64_geo_color(&geo[i], 255, 255, 255);
  }
  k64_geo_tex(&geo[M_CROWD], 64, 16);
  K64_ASSERT(k64_tex_from_blob(&tyre_tex, t_tyre));
  K64_ASSERT(k64_tex_from_blob(&wheel_tex, t_wheel));
  k64_mat_init(&tyre_mat, &tyre_tex, K64_MAT_FOG | K64_MAT_WRAP);
  k64_mat_init(&hub_mat, &wheel_tex, K64_MAT_FOG);
  k64_mat_init(&mtn_mat, 0, K64_MAT_UNLIT | K64_MAT_NOZ | K64_MAT_FOG);
  k64_mat_init(&ground_mat, &tex[M_GRASS], K64_MAT_NOZ | K64_MAT_FOG | K64_MAT_WRAP);
  k64_decal_init(&skids, NSKID, UNIT, 30.f, 0);
  k64_decal_init(&shadows, NCAR, UNIT, 0.f, 0);
  sc_init(SC_FX_ALL, W, H);
  sc.ov_y = 56;   // below the speed / rpm block
  sc_env_mat(&paint_env, K64_MAT_FOG, 0x585858);
  sc_env_mat(&glass_env, K64_MAT_FOG, 0xB0B0B0);
  owncar_shine_init(false);
  K64_ASSERT(k64_tex_from_blob(&dirt_tex, t_dirt));
  bool built = course_build();
  build_backdrop();
  build_cars();
  u32 quads = 0;
  for (int m = 0; m < M_COUNT; m++) quads += geo[m].nq;
  k64_printf("[101] track %d segs %d m, %d chunks, %u quads, %u col tris (%u bytes), %d lamps %d trees\n", nseg,
             (int)track_len, nchunk, quads, ntri, col_need, nlamp, ntree);
  static const float line[NCAR] = { 0.f, -2.f, 2.f, -1.f, 1.5f, 0.f };
  for (int k = 0; k < NCAR; k++) car[k].line = line[k];
  make_sounds();
  selftest_cpu(built);
  k64_printf("[101] self-test cpu: %u failures / %u checks\n", fails, checks);
  attract_start();
  k64_audio_init(RATE, FRAMES);
  audio_start();
  scm_init(&mixer, V_HIT + 1, K64_MIXER_VOICES - (V_HIT + 1), k64_audio_rate());   // music above the effects
  scm_play(song);

  k64_cam_chase_t chase;
  k64_cam_chase_init(&chase);
  chase.dist = 7.5f;   // the whole car in the lower half, road ahead visible
  chase.height = 2.f;
  chase.look_ahead = 2.5f;
  float dt = 1.f / 30;
  u32 cpu_us = 0, rsp_us = 0;
  k64_view_t view = { 0 };
  k64_mat4_t viewproj, prev_vp;
  const k64_surface_t *prev_fb = 0;   // frame in flight on the RSP / RDP
  u16 *prev_tgt = 0;
  s16 *prev_abuf = 0;
  float prev_flare = 0.f;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    sc_frame();
    dt = sc.dt;
    const k64_pad_t *pad = sc_pad(&k64_pads[0]);   // L: graphics options
    front_action(fe_update(&pad));
    preview_sync();
    u32 t0 = k64_count();
    if ((pad->held & K64_PAD_RIGHT)) hour += 2.f * dt;
    if ((pad->held & K64_PAD_LEFT)) hour -= 2.f * dt;
    hour += 0.01f * dt;
    while (hour >= 24.f) hour -= 24.f;
    while (hour < 0.f) hour += 24.f;
    sc_world(&hour, &wx);   // L menu: fixed hour / weather choice
    if (pad->pressed & K64_PAD_Z) cam_mode = (cam_mode + 1) % 3;
    if (pad->pressed & K64_PAD_DOWN) car_switch(&car[0]);
    if (pad->pressed & K64_PAD_CRIGHT) manual = !manual;
    if (pad->pressed & K64_PAD_CLEFT) {
      wx_sel = wx_sel + 1 >= K64_WX_COUNT ? -1 : wx_sel + 1;
      wx.random = wx_sel < 0;
      if (wx_sel >= 0) k64_weather_set(&wx, (u32)wx_sel, false);
    }

    // Pipelined frame: the car physics, the camera and the weather only touch CPU state, so they
    // run while the RSP / RDP still draw the previous frame. Then wait for that list, finish its
    // frame (post, flare, HUD, show) and build what this frame's list reads (particles, skids,
    // shadows, sky, glows, audio) before kicking it.
    wet_k = wx.cur.wet;
    if (fe_state() != FE_PAUSE) scene_update(dt, pad);
    race_end_check();
    car_t *p = &car[0];
    if (cam_mode == 0) {
      k64_cam_chase_update(&chase, add(p->org, V(0, 0.6f, 0)), yaw_of(p->fw), absf(p->speed), dt, &view);
    } else if (cam_mode == 1) {
      view.eye = car_pt(p, 0.f, 1.15f, 0.3f);
      view.at = add(view.eye, add(mul(p->fw, 10.f), mul(p->up, -0.4f)));
      view.up = p->up;
      view.fov = 62.f * K64_PI / 180.f;
    } else {
      // TV: a trackside post every 12 segments, the one just ahead of or behind the car
      int j = ((p->seg + 6) / 12) * 12 % nseg;
      float side = (j / 12) & 1 ? 1.f : -1.f;
      view.eye = lat(j, side * (WALL_W + 5.f), 5.f);
      view.at = add(p->org, V(0, 0.8f, 0));
      view.up = V(0, 1, 0);
      k64_vec3_t d = sub(view.at, view.eye);
      float dist = k64_sqrtf(dot(d, d));
      view.fov = clampf(30.f / (dist + 1.f), 0.12f, 1.1f);   // zoom in on far cars
    }
    float floor_y = cc[p->seg].y + 0.8f;
    if (view.eye.y < floor_y) view.eye.y = floor_y;
    float flare_str = sat(sky.sun.y * 4.f) * (1.f - wx.cur.overcast) * (tun[p->seg] && cam_mode != 2 ? 0.f : 1.f);
    k64_mat4_t proj, vmx;
    k64_mat4_perspective(&proj, view.fov, (float)W / H, NEAR, FAR);
    k64_view_matrix(&view, &vmx);
    k64_mat4_mul(&viewproj, &proj, &vmx);
    view_mx = vmx;

    k64_weather_update(&wx, dt, view.eye);
    u32 t1 = k64_count();
    if (prev_fb) {
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - t1);     // RSP / RDP time not hidden behind the CPU
      if (prev_abuf) k64_audio_submit(prev_abuf);
      k64_tex_tmem_forget();
      k64_rmode_forget();
      if (st) k64_printf("[101] kgfx status %x\n", st);
      if (frame == 1) {   // the first scene, before the post chain
        k64_surface_t scr = *prev_fb;
        scr.pixels = prev_tgt;
        k64_rdp_wait_idle();
        k64_dcache_invalidate(prev_tgt, prev_fb->stride * prev_fb->height);
        if (sky.day > 0.6f && cam_mode == 0) check_frame(&scr);   // colour thresholds are for daylight
        else k64_printf("[101] frame check skipped (night / camera)\n");
        k64_printf("[101] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
      }
      sc_post(prev_fb);
      if (sc_on(SC_FLARE)) k64_flare_draw(&flare, &glow, prev_flare, W, H);
      k64_tex_tmem_forget();
      // HUD: rpm bar, minimap
      int hh = (int)hour, mm = (int)((hour - (float)hh) * 60.f);
      bool hud = fe_state() == FE_PLAY || fe_state() == FE_PAUSE;
      if (hud) {
        k64_rdp_set_other_modes(K64_OM_1C_XLU);
        k64_rdp_set_combine(K64_CC_PRIM);
        k64_rdp_set_prim_color(0x00000080);
        k64_rdp_fill_rect(228, 44, 312, 52);
        float rk = sat(p->rpm / 8000.f);
        k64_rdp_set_prim_color(rk > 0.85f ? 0xFF3020E0 : 0x40E060E0);
        k64_rdp_fill_rect(229, 45, 229 + (int)(rk * 82.f), 51);
        const float ms = map_s, mx = 262.f, mz = 166.f;
        k64_rdp_set_prim_color(0xC0C0C0B0);
        for (int i = 0; i < nseg; i += 3) {
          int x = (int)(mx + (cc[i].x - map_c.x) * ms), y = (int)(mz + (cc[i].z - map_c.z) * ms);
          k64_rdp_fill_rect(x, y, x + 2, y + 2);
        }
        for (int k = ncar - 1; k >= 0; k--) {
          int x = (int)(mx + (car[k].org.x - map_c.x) * ms), y = (int)(mz + (car[k].org.z - map_c.z) * ms);
          k64_rdp_set_prim_color((u32)car_col[k][0] << 24 | (u32)car_col[k][1] << 16 | (u32)car_col[k][2] << 8 | 0xFF);
          k64_rdp_fill_rect(x - 2, y - 2, x + 2, y + 2);
        }
        k64_rmode_forget();
        float lt = race_state == RACE_COUNT || p->lap_max < 1 ? 0.f : race_t - p->lap_start;
        int lt_s = (int)lt, lt_c = (int)((lt - (float)lt_s) * 100.f);
        int lap = p->lap_max < 1 ? 1 : p->lap_max > LAPS ? LAPS : p->lap_max;
        bool stage = courses[sel_course].stage;
        if (stage) {
          float st = p->done ? p->total : race_t;
          int sts = (int)st;
          k64_text_printf(8, 20, 0xFFE040FF, "STAGE  %d:%02d.%02d", sts / 60, sts % 60, (int)((st - (float)sts) * 100.f));
          for (int i = 0; i < p->nsplit; i++) {
            int t = (int)p->split[i];
            k64_text_printf(8 + i * 80, 32, 0xC0E0FFFF, "%c%d %d:%02d.%d", i < 2 ? 'S' : 'F', i + 1, t / 60, t % 60,
                            (int)((p->split[i] - (float)t) * 10.f));
          }
          if (hud_split_t > 0.f && hud_split_has) {
            float d = absf(hud_split_d);
            int di = (int)d;
            k64_text_printf(8, 44, hud_split_d <= 0.f ? 0x60FF80FF : 0xFF6050FF, "%c%d.%02d", hud_split_d <= 0.f ? '-' : '+', di,
                            (int)((d - (float)di) * 100.f));
          }
          int gr, dir, dist;
          if (!p->done && pace_note(p, &gr, &dir, &dist)) {
            static const char *const gname[7] = { "HAIRPIN", "1", "2", "3", "4", "5", "6" };
            k64_rdp_set_other_modes(K64_OM_1C_XLU);
            k64_rdp_set_combine(K64_CC_PRIM);
            k64_rdp_set_prim_color(gr <= 2 ? 0x802010C0 : 0x00000090);
            k64_rdp_fill_rect(116, 16, 204, 42);
            k64_rmode_forget();
            k64_text_printf(122, 20, 0xFFFFFFFF, "%s %s %s", dir < 0 ? "<<" : "  ", gr ? (dir < 0 ? "LEFT" : "RIGHT") : gname[0],
                            dir > 0 ? ">>" : "");
            if (gr) k64_text_printf(122, 30, 0xFFE040FF, "%s  %d m", gname[gr], dist);
            else k64_text_printf(122, 30, 0xFFE040FF, "%s  %d m", dir < 0 ? "LEFT" : "RIGHT", dist);
          }
        } else
          k64_text_printf(8, 20, 0xFFE040FF, "LAP %d/%d  %s/%d  %d:%02d.%02d", lap, LAPS, nth[p->place], NCAR, lt_s / 60, lt_s % 60, lt_c);
        if (!stage && p->best < 1e8f) {
          int bs = (int)p->best;
          k64_text_printf(8, 32, 0xC0E0FFFF, "BEST %d:%02d.%02d", bs / 60, bs % 60, (int)((p->best - (float)bs) * 100.f));
        }
        k64_text_printf(228, 20, 0xFFE040FF, "%3d km/h", (int)(absf(p->speed) * 3.6f + 0.5f));
        k64_text_printf(228, 32, 0xFFFFFFFF, "%c %s", p->gear == 0 ? 'R' : (char)('0' + p->gear),
                        p->sim ? (manual ? "SIM MT" : "SIM AT") : "ARCADE");
        if (race_state == RACE_COUNT)
          k64_text_printf(156, 96, 0xFFFFFFFF, "%d", (int)count_t + 1);
        else if (race_t < 1.2f)
          k64_text_printf(148, 96, 0x60FF80FF, "GO!");
        if (race_state == RACE_DONE) {
          int ts = (int)p->total;
          if (courses[sel_course].stage)
            k64_text_printf(96, 90, 0xFFFFFFFF, "STAGE TIME  %d:%02d.%02d", ts / 60, ts % 60, (int)((p->total - (float)ts) * 100.f));
          else
            k64_text_printf(96, 90, 0xFFFFFFFF, "FINISH  %s  %d:%02d.%02d", nth[p->place], ts / 60, ts % 60,
                            (int)((p->total - (float)ts) * 100.f));
        }
          k64_text_printf(8, 196, 0xC0E0FFFF, "%s  %s  %s", defs[p->def].name, cls_info[defs[p->def].cls].name,
                          diff_names[sel_diff]);
      }
      if (sc.show_fps) k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  101 drive  %s", fails ? "FAIL" : "PASS");
      if (sc.show_fps) {
        k64_text_printf(8, 208, 0xFFE040FF, "%02d:%02d %s%s  %s", hh, mm, k64_wx_names[wx.type], wx.random ? " (rnd)" : "",
                        cam_names[cam_mode]);
        k64_text_printf(8, 220, 0xFFE040FF, "q %4u cpu %5u us rsp %5u us", drawn_q, cpu_us, rsp_us);
      }
      sc.cpu_us = cpu_us;
      sc.rsp_us = rsp_us;
      fe_draw();
      sc_overlay();
      k64_rdp_wait_idle();
      k64_display_show(prev_fb);
    }
    k64_pad_poll_end();
    u32 t2 = k64_count();
    // the previous frame's depth is in zbuf: test the sun against it before the clear
    if (prev_fb && sc_on(SC_FLARE)) k64_flare_update(&flare, &prev_vp, sky.sun, zbuf, W, H, dt);
    scene_fx(dt);
    k64_sky_wind(&sky, dt);
    k64_sky_update(&sky, hour, &wx.cur);
    float night = 1.f - sky.day;
    lamp_k = sat(night * 1.6f - 0.2f + wx.cur.fog * 0.4f);
    car_k = sat(night * 2.f - 0.3f + wx.cur.fog * 0.8f + wx.cur.rain * 0.8f);
    if (sc_on(SC_REFLECT)) sc_env_update(&vmx, &sky, lamp_k);
    sc.mblur = sat((absf(p->speed) - 15.f) / 50.f) * 0.6f;   // streaks grow with speed
    int fog0, fog1;
    k64_weather_fog(&wx, FOG0, FOG1, &fog0, &fog1);
    mtn_colors();
    pool_colors();
    build_glows(view.eye);
    s16 *abuf = k64_audio_next();
    if (abuf) {
      k64_vec3_t right = V(vmx.m[0][0], vmx.m[1][0], vmx.m[2][0]);   // view matrix row 0
      audio_update(view.eye, right);
      scm_build(recs, MAXREC, abuf, FRAMES, sc.music);
    }

    const k64_surface_t *fb = k64_display_acquire();
    u16 *tgt = sc_target(fb);
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, tgt, zbuf);
    k64_rdp_clear(k64_rgba16(sky.fog[0], sky.fog[1], sky.fog[2], 255) * 0x10001u, true);
    k64_rdp_set_fog_color(k64_sky_fog_rgba(&sky));
    draw(&viewproj, view.eye, fog0, fog1, abuf != 0, recs);   // kicked; finished next frame
    cpu_us = K64_US(t1 - t0) + K64_US(k64_count() - t2);
    prev_fb = fb;
    prev_tgt = tgt;
    prev_abuf = abuf;
    prev_vp = viewproj;
    prev_flare = flare_str;
    if ((frame & 63) == 63) {   // lod: cars drawn at each level over the last 64 frames
      k64_printf("[101] frame %u lap %d seg %d place %d speed %d wheels %d %s q %u cpu %u us rsp %u us post %u us fps %d lod %u/%u/%u/%u far %u\n",
                 frame, p->lap_max, p->seg, p->place, (int)p->speed, p->res.wheels, k64_wx_names[wx.type], drawn_q,
                 cpu_us, rsp_us, sc.post_us, (int)sc.fps, lod_hist[0], lod_hist[1], lod_hist[2], lod_hist[3], chunk_far_n);
      for (int i = 0; i < 4; i++) lod_hist[i] = 0;
    }
  }
}
