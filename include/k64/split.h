// kestrel64-sdk — split-screen layouts for 1-4 local players.
//
//   static k64_viewport_t vp[4] K64_ALIGN(16);
//   static u64 scis[4][2] K64_ALIGN(16);
//   int n = k64_split_views(mode);
//   for (int i = 0; i < n; i++) {
//     k64_split_rect_t r;
//     k64_split_rect(mode, i, W, H, &r);
//     k64_split_viewport(&vp[i], &r);                  // then k64_viewport_wnorm if needed
//     k64_mat4_perspective(&proj, fov, k64_split_aspect(&r), near, far);
//     k64_split_scissor_kgfx(&l, scis[i], &r);         // clip this view's triangles
//     k64_kgfx_viewport(&l, &vp[i]);
//     ... draw the world for player i ...
//   }
//   if (k64_split_rect(mode, n, W, H, &r)) ...          // the free panel (map, scores)
//   k64_split_borders(mode, W, H, 0x000000FF);
//
// Every view gets its own viewport (NDC -> its rectangle) and RDP scissor; the kgfx guard
// band lets triangles spill past the rectangle and the scissor cuts them. Views are numbered
// player 1 first. Rectangles are pixels, x1/y1 exclusive, and do not overlap.
#pragma once
#include "hw.h"
#include "kgfx.h"
#include "rdp.h"

typedef enum {
  K64_SPLIT_1,          // one full-screen view
  K64_SPLIT_2H,         // two views stacked: P1 top, P2 bottom (wide, short views)
  K64_SPLIT_2V,         // two views side by side: P1 left, P2 right (tall, narrow views)
  K64_SPLIT_3GRID,      // 2x2 grid, P1 P2 on top, P3 bottom left; bottom right is a free panel
  K64_SPLIT_3TOP,       // P1 owns the top half, P2 P3 share the bottom half
  K64_SPLIT_3LEFT,      // P1 owns the left half, P2 P3 stack in the right half
  K64_SPLIT_4,          // 2x2 grid
  K64_SPLIT_COUNT
} k64_split_mode_t;

typedef struct { s16 x0, y0, x1, y1; } k64_split_rect_t;

// Number of player views of a layout (1..4).
int k64_split_views(k64_split_mode_t mode);
// Default layout for n players: 1, 2H, 3GRID, 4.
k64_split_mode_t k64_split_for(int players);
// Short name ("2P TOP/BOTTOM" ...), for menus.
const char *k64_split_name(k64_split_mode_t mode);
// Rectangle of view i on a w x h surface. i == k64_split_views(mode) asks for the free panel:
// true only for K64_SPLIT_3GRID. Out-of-range i returns false.
bool k64_split_rect(k64_split_mode_t mode, int i, u32 w, u32 h, k64_split_rect_t *r);
// Viewport mapping NDC onto the rectangle (W normalize factor 1: call k64_viewport_wnorm after).
void k64_split_viewport(k64_viewport_t *vp, const k64_split_rect_t *r);
K64_INLINE float k64_split_aspect(const k64_split_rect_t *r) {
  return (float)(r->x1 - r->x0) / (float)(r->y1 - r->y0);
}
// RDP scissor word for the rectangle.
K64_INLINE u64 k64_split_scissor_cmd(const k64_split_rect_t *r) {
  return k64_rdpc_scissor((u32)r->x0 * 4, (u32)r->y0 * 4, (u32)r->x1 * 4, (u32)r->y1 * 4);
}
// Scissor on the CPU's RDP stream (2D drawing, after the kgfx list has run). Restore the
// full screen with k64_split_scissor_full.
void k64_split_scissor(const k64_split_rect_t *r);
void k64_split_scissor_full(u32 w, u32 h);
// Scissor inside a kgfx list, in list order. `cmds` is 2 words of caller memory (8-byte
// aligned, KSEG0) that must stay untouched until the list has run: one per view and frame.
void k64_split_scissor_kgfx(k64_kgfx_list_t *l, u64 *cmds, const k64_split_rect_t *r);
// Divider lines between the views (and around the free panel), 2 pixels wide, opaque.
// Leaves the RDP in 1-cycle mode (k64_rmode_forget-style callers must re-set their mode).
void k64_split_borders(k64_split_mode_t mode, u32 w, u32 h, u32 rgba);
