// kestrel64-sdk — split-screen layouts (k64/split.h).
#include <k64/split.h>
#include <k64/rdp.h>

// Layout cells on a 2x2 grid of half-width / half-height units: x, y, width, height (0..2),
// one row per view, then the free panel (width 0 = none).
static const u8 cells[K64_SPLIT_COUNT][5][4] = {
  [K64_SPLIT_1]     = { { 0, 0, 2, 2 } },
  [K64_SPLIT_2H]    = { { 0, 0, 2, 1 }, { 0, 1, 2, 1 } },
  [K64_SPLIT_2V]    = { { 0, 0, 1, 2 }, { 1, 0, 1, 2 } },
  [K64_SPLIT_3GRID] = { { 0, 0, 1, 1 }, { 1, 0, 1, 1 }, { 0, 1, 1, 1 }, { 1, 1, 1, 1 } },
  [K64_SPLIT_3TOP]  = { { 0, 0, 2, 1 }, { 0, 1, 1, 1 }, { 1, 1, 1, 1 } },
  [K64_SPLIT_3LEFT] = { { 0, 0, 1, 2 }, { 1, 0, 1, 1 }, { 1, 1, 1, 1 } },
  [K64_SPLIT_4]     = { { 0, 0, 1, 1 }, { 1, 0, 1, 1 }, { 0, 1, 1, 1 }, { 1, 1, 1, 1 } },
};
static const u8 nviews[K64_SPLIT_COUNT] = { 1, 2, 2, 3, 3, 3, 4 };
static const char *const names[K64_SPLIT_COUNT] = {
  "1P", "2P TOP/BOTTOM", "2P LEFT/RIGHT", "3P GRID+PANEL", "3P BIG TOP", "3P BIG LEFT", "4P",
};

int k64_split_views(k64_split_mode_t mode) {
  K64_ASSERT((u32)mode < K64_SPLIT_COUNT);
  return nviews[mode];
}

k64_split_mode_t k64_split_for(int players) {
  return players <= 1 ? K64_SPLIT_1 : players == 2 ? K64_SPLIT_2H : players == 3 ? K64_SPLIT_3GRID : K64_SPLIT_4;
}

const char *k64_split_name(k64_split_mode_t mode) {
  return (u32)mode < K64_SPLIT_COUNT ? names[mode] : "?";
}

bool k64_split_rect(k64_split_mode_t mode, int i, u32 w, u32 h, k64_split_rect_t *r) {
  K64_ASSERT((u32)mode < K64_SPLIT_COUNT);
  if (i < 0 || i > 3 || i > nviews[mode]) return false;
  const u8 *c = cells[mode][i];
  if (!c[2]) return false;
  u32 hw = w / 2, hh = h / 2;   // odd sizes: the right / bottom cells take the extra pixel
  r->x0 = (s16)(c[0] * hw);
  r->y0 = (s16)(c[1] * hh);
  r->x1 = (s16)(c[0] + c[2] == 2 ? w : (c[0] + c[2]) * hw);
  r->y1 = (s16)(c[1] + c[3] == 2 ? h : (c[1] + c[3]) * hh);
  return true;
}

void k64_split_viewport(k64_viewport_t *vp, const k64_split_rect_t *r) {
  // s13.2: half extent and centre, times 4
  s16 hx = (s16)((r->x1 - r->x0) * 2), hy = (s16)((r->y1 - r->y0) * 2);
  s16 cx = (s16)((r->x0 + r->x1) * 2), cy = (s16)((r->y0 + r->y1) * 2);
  for (int i = 0; i < 8; i += 4) {
    vp->scale[i + 0] = hx; vp->scale[i + 1] = (s16)-hy; vp->scale[i + 2] = 0x3FFF; vp->scale[i + 3] = 1;
    vp->trans[i + 0] = cx; vp->trans[i + 1] = cy;       vp->trans[i + 2] = 0x3FFF; vp->trans[i + 3] = 0;
  }
}

void k64_split_scissor(const k64_split_rect_t *r) {
  k64_rdp_put(k64_rdpc_sync_pipe());
  k64_rdp_put(k64_split_scissor_cmd(r));
}

void k64_split_scissor_full(u32 w, u32 h) {
  k64_rdp_put(k64_rdpc_sync_pipe());
  k64_rdp_put(k64_rdpc_scissor(0, 0, w * 4, h * 4));
}

void k64_split_scissor_kgfx(k64_kgfx_list_t *l, u64 *cmds, const k64_split_rect_t *r) {
  cmds[0] = k64_rdpc_sync_pipe();   // triangles of the previous view are still in the pipe
  cmds[1] = k64_split_scissor_cmd(r);
  k64_dcache_writeback(cmds, 16);
  k64_kgfx_rdp(l, cmds, 16);
}

void k64_split_borders(k64_split_mode_t mode, u32 w, u32 h, u32 rgba) {
  int n = k64_split_views(mode);
  k64_split_rect_t r;
  k64_rdp_set_other_modes(K64_OM_1C_XLU);
  k64_rdp_set_combine(K64_CC_PRIM);
  k64_rdp_set_prim_color(rgba);
  // every inner edge of every cell (views and panel): a 2-pixel line centred on the seam
  for (int i = 0; i <= n; i++) {
    if (!k64_split_rect(mode, i, w, h, &r)) continue;
    if (r.x0 > 0) k64_rdp_fill_rect(r.x0 - 1, r.y0, r.x0 + 1, r.y1);
    if (r.y0 > 0) k64_rdp_fill_rect(r.x0, r.y0 - 1, r.x1, r.y0 + 1);
  }
}
