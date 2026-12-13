// kestrel64-sdk — SDF 3D meshing (docs/SDF3D.md). An SDF scene (spheres, boxes, capsules,
// planes; union / subtraction / intersection, optionally smooth for the clay look) is
// evaluated on a grid and turned into triangles (surface nets) by its own RSP microcode,
// ksdf, run as a separate RSP task between kgfx tasks. The output is a vertex buffer plus a
// kgfx sub-list (VTX + TRI2, ending in RET) that a normal list draws with k64_kgfx_call under
// the model matrix of k64_sdf3_model. k64_sdf3_run_cpu is the bit-exact CPU reference.
//
// Grid space: Q6 fixed point, 64 units per cell, at most K64_SDF3_MAXCELLS cells per axis.
// Field values are clamped to +-K64_SDF3_CLAMP (3 cells); grid border points are forced
// outside so the surface always closes. One vertex per surface cell, 4 per quad (no sharing).
#pragma once
#include <k64/hw.h>
#include <k64/fmath.h>
#include <k64/kgfx.h>

#define K64_SDF3_MAXCELLS 32
#define K64_SDF3_MAXPRIM  32
#define K64_SDF3_CLAMP    192
#define K64_SDF3_ROW      40           // field row pitch in values (33 points padded to 40)

typedef enum { K64_SDF3_SPHERE, K64_SDF3_BOX, K64_SDF3_CAPSULE, K64_SDF3_PLANE } k64_sdf3_type_t;
typedef enum { K64_SDF3_UNION, K64_SDF3_SUB, K64_SDF3_INTER } k64_sdf3_op_t;

// RSP record, 64 bytes. h[0..7]: centre (or capsule start / point on plane) xyz, radius,
// smooth k, -2^(15-kk), 2^(kk-2), capsule length. h[8..15]: direction / plane normal xyz
// (Q15), box half extents xyz, R22, raymarch cull radius (ksdfr: skipped for a group whose
// points are all further than it from the centre; < 0 never). h[16..23]: world->local rotation R00..R21 (Q15).
// h[24..31]: type, op, AABB in grid points x0 x1 y0 y1 z0 z1 (culling).
typedef struct { s16 h[32]; } K64_ALIGN(16) k64_sdf3_prim_t;

typedef struct {
  u32 nx, ny, nz;                     // cells per axis (points = cells + 1)
  u32 max_quads;
  k64_vec3_t origin;                  // world position of grid point (0, 0, 0)
  float cell;                         // world size of one cell
  u32 nprim;
  k64_sdf3_prim_t *prims;             // K64_SDF3_MAXPRIM records
  s16 *field;                         // (nz + 1) x (ny + 1) rows of K64_SDF3_ROW values
  k64_vtx_t *scratch;                 // 2 x 32 rows of 32 vertices (previous layer)
  k64_vtx_t *vbuf;                    // 4 vertices per quad
  u64 *list;                          // kgfx sub-list: per 8 quads VTX + 8 TRI2, then RET
  u32 color;                          // RGBA of every vertex
  s16 uvscale;                        // s, t = grid position (Q6) x uvscale, saturated
  u32 quads;                          // result of the last run
  bool overflow;                      // max_quads reached, the mesh is incomplete
} k64_sdf3_t;

// Allocates the buffers (k64_mem_alloc, level lifetime). Cells <= K64_SDF3_MAXCELLS per axis.
void k64_sdf3_init(k64_sdf3_t *s, u32 nx, u32 ny, u32 nz, u32 max_quads, k64_vec3_t origin, float cell);
void k64_sdf3_clear(k64_sdf3_t *s);                       // removes every primitive
// Primitives in world units, applied in order to the field (empty at the start). smooth = 0
// is a hard operation; otherwise the blend width, rounded down to a power of two of grid
// units (4..128 = 1/16..2 cells). Return false when the table is full.
bool k64_sdf3_sphere(k64_sdf3_t *s, k64_sdf3_op_t op, float smooth, k64_vec3_t c, float r);
// rot: local->world rotation (only the 3x3 part is used), NULL = axis aligned. round: rounding radius.
bool k64_sdf3_box(k64_sdf3_t *s, k64_sdf3_op_t op, float smooth, k64_vec3_t c, k64_vec3_t half,
                  const k64_mat4_t *rot, float round);
bool k64_sdf3_capsule(k64_sdf3_t *s, k64_sdf3_op_t op, float smooth, k64_vec3_t a, k64_vec3_t b, float r);
bool k64_sdf3_plane(k64_sdf3_t *s, k64_sdf3_op_t op, float smooth, k64_vec3_t n, float d);  // n.p = d, n unit

void k64_sdf3_run(k64_sdf3_t *s);        // RSP, asynchronous (loads ksdf over kgfx)
u32  k64_sdf3_wait(k64_sdf3_t *s);       // waits, fills quads / overflow, returns quads
void k64_sdf3_run_cpu(k64_sdf3_t *s);    // same output on the CPU (bit exact), synchronous
// Grid -> world: translate(origin) x scale(cell / 64). Load viewproj x this with k64_kgfx_mtx
// (and give it to k64_kgfx_lights_set for lighting).
void k64_sdf3_model(const k64_sdf3_t *s, k64_mat4_t *m);

// ---- raymarcher (microcode ksdfr) ------------------------------------------------------------
// The same primitive table rendered by sphere tracing into a small RGBA5551 image (8 rays per
// vector op) that the RDP scales up (k64_2d_blit with K64_BLIT_FILTER): effects, backgrounds,
// few primitives. Fixed step count per ray; lit by the directional derivative towards the
// light (one extra evaluation), fogged into the sky colour, which is also what a ray that
// reaches `far` returns. Ray positions are clamped to +-12000 grid units (~187 cells).
// A scene only for the raymarcher needs no grid: k64_sdf3_init_scene allocates just the table.
void k64_sdf3_init_scene(k64_sdf3_t *s, k64_vec3_t origin, float cell);

typedef struct {
  k64_vec3_t eye, target, up;          // world
  float fov;                           // vertical, radians (up to ~90 degrees)
  k64_vec3_t light;                    // unit direction towards the light, world
  float far;                           // world distance where a ray stops (full fog)
  u32 color, sky;                      // RGBA8888 surface / sky colour (alpha ignored)
  u8 ambient;                          // 0..255
  u8 steps;                            // marching steps per ray (1..255)
} k64_sdf3_cam_t;

// Image w x h (w a multiple of 8, <= 160), rows [y0, y1) of it are rendered (spread a
// frame over several runs with partial ranges). out: KSEG0, 8-byte aligned, w * h u16.
void k64_sdf3_ray_run(const k64_sdf3_t *s, const k64_sdf3_cam_t *c, u16 *out, u32 w, u32 h, u32 y0, u32 y1);
void k64_sdf3_ray_wait(void);
void k64_sdf3_ray_cpu(const k64_sdf3_t *s, const k64_sdf3_cam_t *c, u16 *out, u32 w, u32 h, u32 y0, u32 y1);
