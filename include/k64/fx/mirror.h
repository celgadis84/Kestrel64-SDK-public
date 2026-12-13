// kestrel64-sdk — fx kit: planar reflections (floors, still water, mirrors).
//
// Render to texture: the scene is drawn a second time from the camera mirrored in the plane,
// into a small colour image (screen size >> shift, its own z-buffer). Then that image is laid
// on the plane's polygon in the frame as a translucent layer: a point of the plane lands on the
// same screen position in both views (the mirrored camera maps the plane onto itself), so the
// texture coordinate of a frame pixel is just its screen position >> shift, linear in screen
// space: the triangles are drawn without perspective correction and are exact. The polygon is
// cut along a grid of screen tiles so each tile's texels fit TMEM (a load per tile), and its
// alpha is a Fresnel term (Schlick, per tile vertex): `f0` looking straight down, `f90` at
// grazing angles. The layer is z-tested (slightly in front of the plane) so whatever stands on
// the plane hides its reflection; it can be drawn after the whole scene.
//
//   k64_mirror_t m;
//   k64_mirror_init(&m, 320, 240, 1);                       // 160x120 reflection
//   per frame:
//   k64_mirror_begin(&m, &viewproj, (k64_vec3_t){ 0, 1, 0 }, -1.f, clear);   // plane y = -1
//   ... draw what stands above the plane with m.viewproj (and viewport m.vp), back faces
//       culled as K64_KGFX_CULL_FRONT (the mirror flips the winding); wait for it
//   ... draw the scene into the frame (attached with its z-buffer); wait for it
//   k64_mirror_draw(&m, &viewproj, eye, corners, 4, 0.25f, 0.9f, 255, 255, 255);
//   (or k64_mirror_emit into a kgfx list that is already open: the CPU does not wait for it)
//
// Not done: geometry crossing the plane is not clipped in the mirrored pass (keep it above),
// no ripple / blur of the reflection (the distortion kit can do it on the reflection image).
#pragma once
#include "../mat.h"
#include "../kgfx.h"
#include "../tex.h"

typedef struct {
  u32 sw, sh, shift;        // frame size, reflection = frame >> shift
  u16 *color, *z;           // reflection image and its z-buffer (w x h RGBA16)
  k64_tex_t tex;
  k64_viewport_t vp;        // viewport of the reflection pass (aligned for the RSP)
  k64_mat4_t viewproj;      // mirrored camera: viewproj x reflection
  k64_vec3_t n;             // plane n . p = d (unit n)
  float d;
  float zbias;              // depth bias of the layer, in 0..1 depth units
  u32 tris;                 // triangles drawn by the last k64_mirror_emit / k64_mirror_draw
  k64_viewport_t layer_vp;  // layer pass: screen position straight from the vertices
  k64_mtxfx_t layer_mtx;
  k64_vtx_t *vtx;           // layer geometry, RDP blocks and own list (k64_mirror_init)
  u64 *rdp, *list;
  u32 cap_tiles;
} k64_mirror_t;

// Reflection matrix about the plane n . p = d (n unit).
void k64_mirror_reflect(k64_mat4_t *out, k64_vec3_t n, float d);
// Allocates the reflection image and z-buffer (frame w x h >> shift, width a multiple of 16).
void k64_mirror_init(k64_mirror_t *m, u32 w, u32 h, u32 shift);
// Sets the mirrored camera and attaches + clears the reflection image (RDP; `clear` = two
// RGBA16 pixels as for k64_rdp_clear).
void k64_mirror_begin(k64_mirror_t *m, const k64_mat4_t *viewproj, k64_vec3_t n, float d, u32 clear);
// Lays the reflection on the convex polygon `poly` (n world-space corners on the plane) in the
// attached frame (its z-buffer attached too). The reflection pass must have finished (the RDP
// reads m->color). Tint r, g, b multiplies the reflection. Records the layer into the kgfx list
// `l`, so the RSP sets up its triangles and the CPU goes on. Replaces the list's viewport, matrix,
// geometry mode and RDP modes (set yours again after it). At most once per mirror per list: the
// vertices live in `m`, untouched until k64_kgfx_wait. After the wait, k64_tex_tmem_forget().
void k64_mirror_emit(k64_mirror_t *m, k64_kgfx_list_t *l, const k64_mat4_t *viewproj, k64_vec3_t eye,
                     const k64_vec3_t *poly, u32 n, float f0, float f90, u8 r, u8 g, u8 b);
// k64_mirror_emit in a list of its own, run and waited for: for a frame with no list open.
void k64_mirror_draw(k64_mirror_t *m, const k64_mat4_t *viewproj, k64_vec3_t eye, const k64_vec3_t *poly,
                     u32 n, float f0, float f90, u8 r, u8 g, u8 b);
