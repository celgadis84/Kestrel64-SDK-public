// kestrel64-sdk — bullet-pattern kit (include/k64/bullets.h, docs/BULLETS.md).
// Fixed point (Q16 px, Q16 px / tick velocities), one dense set per team, unsigned-range culls, a sin LUT at spawn.
#include <k64/bullets.h>
#include <k64/fmath.h>

#define TURN_RAD (6.28318531f / 65536.f)     // radians per angle unit
#define NONE 0xFFFFu
#define W1 ((256u << 16) | 1024u)            // scale 1:1, step 1024 (word 1 of every record)
#define TQ 524288.f                          // turn: Q19 radians per tick

// ---- sin LUT: 2048 steps over the circle (+1 to close it), Q15, linear interpolation ----
static s16 sin_tab[2049];
static bool sin_ready;

static void sin_init(void) {
  if (sin_ready) return;
  for (u32 i = 0; i <= 2048; i++) {
    s32 v = (s32)(k64_sinf((float)i * (6.28318531f / 2048.f)) * 32767.f + (i < 1024 ? 0.5f : -0.5f));
    sin_tab[i] = (s16)v;
  }
  sin_ready = true;
}

static inline s32 sin15(u32 a) {                     // a: turns / 65536 (any u32, low 16 bits used)
  a &= 0xFFFFu;
  u32 i = a >> 5, f = a & 31u;
  s32 s0 = sin_tab[i], s1 = sin_tab[i + 1];
  return s0 + (((s1 - s0) * (s32)f) >> 5);
}

static inline float a_sin(float a) { return k64_sinf(a * TURN_RAD); }

void k64_bul_reset_stats(k64_bul_t *p) { p->hits = p->grazes = p->culled = p->spawned = p->dropped = p->hits2 = p->grazes2 = 0; }

void k64_bul_reset(k64_bul_t *p) {
  p->n = 0; p->set[0].n = 0; p->set[1].n = 0;
  for (u32 i = 0; i < K64_BUL_EMITS; i++) p->em[i].pat = NONE;
  for (u32 i = 0; i < K64_BUL_GROUPS; i++) p->grp[i].on = false;
  p->nt = 0; p->nnodes = 0;
}

static inline s32 fx(float v) { return (s32)(v * K64_BUL_FX); }

void k64_bul_init(k64_bul_t *p, const k64_bul_pat_t *pats, float x0, float y0, float x1, float y1) {
  sin_init();
  p->pats = pats;
  // the target-grid tables cover -256 .. 576 px: the cull rectangle is clamped inside (bullets die there)
  if (x0 < -250.f) x0 = -250.f;
  if (y0 < -250.f) y0 = -250.f;
  if (x1 > 570.f) x1 = 570.f;
  if (y1 > 570.f) y1 = 570.f;
  p->cx0 = fx(x0); p->cy0 = fx(y0);
  p->cw = (u32)(fx(x1) - fx(x0)); p->ch = (u32)(fx(y1) - fx(y0));
  p->look = 0; p->ntypes = 0;
  p->tx = (x0 + x1) * 0.5f; p->ty = y1;
  p->tick = 0; p->dt = 1.f / 60.f;
  p->hx = p->hy = 0; p->hr8 = p->gr8 = 0; p->hg = 0; p->hlim = 0;
  p->hx2 = p->hy2 = 0; p->hr82 = p->gr82 = 0; p->hg2 = 0; p->hlim2 = 0; p->tgt2 = 0; p->tx2 = p->ty2 = 0.f;
  for (s32 i = 0; i < 32; i++) {
    s32 c = i - 8;                                    // Q16 >> 21 = 32 px cells
    s32 cx = c < 0 ? 0 : c >= K64_BUL_GRID_W ? K64_BUL_GRID_W - 1 : c;
    s32 cy = c < 0 ? 0 : c >= K64_BUL_GRID_H ? K64_BUL_GRID_H - 1 : c;
    p->ctab[i] = (u8)cx; p->rtab[i] = (u8)(cy * K64_BUL_GRID_W);
  }
  k64_bul_reset(p);
  k64_bul_targets_begin(p);
  k64_bul_reset_stats(p);
}

void k64_bul_looks(k64_bul_t *p, const k64_bul_look_t *look, u32 n) {
  if (n > K64_BUL_TYPES) n = K64_BUL_TYPES;
  p->look = look; p->ntypes = n;
  for (u32 i = 0; i < n; i++) {
    const k64_bul_look_t *l = &look[i];
    p->rad8[i] = (u32)l->rad4 * 64u;                  // rad4 = px * 4 -> Q8
    k64_bul_tmpl_t *t = &p->tmpl[i];
    u32 nf = l->nframes ? l->nframes : 1;
    for (u32 f = 0; f < 4; f++) {
      u32 fr = f % nf;
      u32 s = ((u32)l->s + fr * l->w) & 0x3FFu, tt = (u32)l->t & 0x3FFu;
      u32 w2 = ((s | ((u32)(l->color & 15) << 10)) << 16) | tt;
      u32 w3 = ((u32)l->w << 7 << 16) | ((u32)l->h << 7);
      t->w23[f] = ((u64)w2 << 32) | w3;
    }
    t->oxs = (s32)((u32)(s32)l->ox << 16);
    t->oy = l->oy;
    t->shift = nf > 1 ? l->anim_shift : 15;
  }
}

void k64_bul_set_target(k64_bul_t *p, float x, float y) { p->tx = x; p->ty = y; }
void k64_bul_set_hitbox(k64_bul_t *p, float x, float y, float r, float graze_r) {
  p->hx = fx(x); p->hy = fx(y);
  if (r < 0.f) { p->hr8 = p->gr8 = 0; p->hg = 0; p->hlim = 0; return; }
  p->hr8 = (u32)(r * 256.f); p->gr8 = (u32)(graze_r * 256.f);
  float m = (r > graze_r ? r : graze_r) + 8.f;        // bullet radius <= 8
  p->hg = fx(m); p->hlim = (u32)p->hg * 2u;
}

void k64_bul_set_target2(k64_bul_t *p, float x, float y, bool on) { p->tx2 = x; p->ty2 = y; p->tgt2 = on; }
void k64_bul_set_hitbox2(k64_bul_t *p, float x, float y, float r, float graze_r) {
  p->hx2 = fx(x); p->hy2 = fx(y);
  if (r < 0.f) { p->hr82 = p->gr82 = 0; p->hg2 = 0; p->hlim2 = 0; return; }
  p->hr82 = (u32)(r * 256.f); p->gr82 = (u32)(graze_r * 256.f);
  float m = (r > graze_r ? r : graze_r) + 8.f;
  p->hg2 = fx(m); p->hlim2 = (u32)p->hg2 * 2u;
}

void k64_bul_group_move(k64_bul_t *p, u32 g, float x, float y) {
  if (g >= K64_BUL_GROUPS) return;
  p->grp[g].x = x; p->grp[g].y = y; p->grp[g].on = true;
}

// Spawns from precomputed fixed-point values (vx, vy: Q16 px / tick).
static inline bool add_raw(k64_bul_t *p, s32 x, s32 y, s32 vx, s32 vy, s32 turn, u32 type, u32 team, u32 life) {
  if (p->n >= K64_BUL_CAP) { p->dropped++; return false; }
  k64_bul_set_t *s = &p->set[team ? 1 : 0];
  if (s->n >= K64_BUL_CAP) { p->dropped++; return false; }
  k64_bul_rec_t *b = &s->b[s->n++];
  p->n++;
  b->x = x; b->y = y; b->vx = vx; b->vy = vy;
  b->birth = (u16)p->tick; b->die = (u16)(p->tick + (life ? life : NONE));
  b->turn = (s16)(turn > 32767 ? 32767 : turn < -32767 ? -32767 : turn);
  b->type = (u8)type; b->flags = 0;
  p->spawned++;
  return true;
}

static inline s32 turn_q(const k64_bul_t *p, float turn) { return (s32)(turn * TURN_RAD * p->dt * TQ); }
static inline s32 speed_q(const k64_bul_t *p, float speed) { return (s32)(speed * p->dt * K64_BUL_FX); }

static inline bool add_ang(k64_bul_t *p, s32 x, s32 y, u32 ang, s32 spq, s32 tq, u32 type, u32 team, u32 life) {
  s32 vx = (s32)(((s64)sin15(ang) * spq) >> 15);
  s32 vy = (s32)(((s64)sin15(ang + 16384u) * spq) >> 15);
  return add_raw(p, x, y, vx, vy, tq, type, team, life);
}

bool k64_bul_add(k64_bul_t *p, float x, float y, u16 angle, float speed, u8 type, u8 team, float turn, u16 life) {
  return add_ang(p, fx(x), fx(y), angle, speed_q(p, speed), turn_q(p, turn), type, team, life);
}

// Angle (turns / 65536, float) from (x, y) to the target.
static float aim_angle(const k64_bul_t *p, float x, float y) {
  float tx = p->tx, ty = p->ty;
  if (p->tgt2) {                                      // coop: the nearer ship
    float d1 = (tx - x) * (tx - x) + (ty - y) * (ty - y), d2 = (p->tx2 - x) * (p->tx2 - x) + (p->ty2 - y) * (p->ty2 - y);
    if (d2 < d1) tx = p->tx2, ty = p->ty2;
  }
  float a = k64_atan2f(tx - x, ty - y) * (1.f / TURN_RAD);
  return a;
}

// One shot of `pat` from (x, y); e holds the phase / sweep state.
static u32 shoot(k64_bul_t *p, const k64_bul_pat_t *pat, k64_bul_emit_t *e, float x, float y) {
  u32 n = pat->n ? pat->n : 1, added = 0;
  float base = (float)pat->angle + e->spin;
  if (pat->kind == K64_BP_AIMED || (pat->flags & K64_BPF_AIM)) base += aim_angle(p, x, y);
  if (pat->kind == K64_BP_WAVE) base += (float)pat->amp * a_sin(e->phase);
  float step, a0;
  float spread = (float)pat->spread;
  if (pat->kind == K64_BP_SPIRAL || (pat->kind == K64_BP_RING && pat->spread == 0)) {
    step = 65536.f / (float)n; a0 = base;
  } else if (n > 1) {
    step = spread / (float)(n - 1); a0 = base - spread * 0.5f;
  } else { step = 0.f; a0 = base; }
  u32 nl = pat->layers ? pat->layers : 1;
  const s32 xq = fx(x), yq = fx(y), tq = turn_q(p, (float)pat->turn);
  const u32 type = pat->type, team = pat->team, life = pat->life;
  for (u32 l = 0; l < nl; l++) {
    s32 spq = speed_q(p, (float)pat->speed + (float)l * (float)pat->dspeed);
    for (u32 i = 0; i < n; i++) {
      float a = a0 + step * (float)i;
      if (add_ang(p, xq, yq, (u32)((s32)a & 0xFFFF), spq, tq, type, team, life)) added++;
    }
  }
  e->spin += e->dir < 0 ? -(float)pat->spin : (float)pat->spin;
  if (pat->flip && ++e->flip_n >= (s16)pat->flip) { e->flip_n = 0; e->dir = (s16)(e->dir < 0 ? 1 : -1); }
  e->phase += (float)pat->freq;
  return added;
}

u32 k64_bul_fire(k64_bul_t *p, const k64_bul_pat_t *pat, float x, float y) {
  k64_bul_emit_t e = { 0 };
  return shoot(p, pat, &e, x + pat->ox, y + pat->oy);
}

int k64_bul_start(k64_bul_t *p, u32 pat, u32 group) {
  if (group >= K64_BUL_GROUPS) return -1;
  for (u32 i = 0; i < K64_BUL_EMITS; i++) {
    k64_bul_emit_t *e = &p->em[i];
    if (e->pat != NONE) continue;
    const k64_bul_pat_t *pt = &p->pats[pat];
    e->pat = (u16)pat; e->group = (u8)group; e->shots_done = 0;
    e->timer = pt->delay; e->shots_left = pt->shots ? pt->shots : NONE;
    e->phase = 0.f; e->spin = 0.f; e->flip_n = 0; e->dir = 0;
    return (int)i;
  }
  return -1;
}

u32 k64_bul_stop(k64_bul_t *p, u32 group) {
  u32 n = 0;
  for (u32 i = 0; i < K64_BUL_EMITS; i++)
    if (p->em[i].pat != NONE && p->em[i].group == group) { p->em[i].pat = NONE; n++; }
  return n;
}

bool k64_bul_group_busy(const k64_bul_t *p, u32 group) {
  for (u32 i = 0; i < K64_BUL_EMITS; i++)
    if (p->em[i].pat != NONE && p->em[i].group == group) return true;
  return false;
}

void k64_bul_run_start(k64_bul_run_t *r, const k64_bul_step_t *steps, const k64_bul_pat_t *pats, u32 group) {
  r->steps = steps; r->pats = pats; r->pc = 0; r->wait = steps[0].delay;
  r->group = (u8)group; r->active = 1; r->mark_a = r->mark_b = 0; r->mark_n = 0;
}

void k64_bul_run_tick(k64_bul_t *p, k64_bul_run_t *r) {
  if (!r->active) return;
  if (r->wait) { r->wait--; return; }
  for (u32 guard = 0; guard < 32; guard++) {
    const k64_bul_step_t *s = &r->steps[r->pc];
    switch (s->op) {
      case K64_BS_END: r->active = 0; return;
      case K64_BS_START: k64_bul_start(p, (u32)s->a, r->group); r->pc++; break;
      case K64_BS_STOP: k64_bul_stop(p, r->group); r->pc++; break;
      case K64_BS_JOIN: if (k64_bul_group_busy(p, r->group)) return; r->pc++; break;
      case K64_BS_LOOP: r->pc = (u16)s->a; break;
      case K64_BS_SET: r->mark_a = s->a; r->mark_b = s->b; r->mark_n++; r->pc++; break;
      default: r->pc++; break;
    }
    r->wait = r->steps[r->pc].delay;
    if (r->wait) { r->wait--; return; }
  }
}

void k64_bul_targets_begin(k64_bul_t *p) {
  p->nt = 0; p->nnodes = 0;
  for (u32 i = 0; i < K64_BUL_GRID_H * K64_BUL_GRID_W; i++) p->gh[i] = 0;
  for (u32 i = 0; i < K64_BUL_TARGETS; i++) p->tgt_dmg[i] = p->tgt_hits[i] = 0;
  p->tbx0 = p->tby0 = 0; p->tbw = p->tbh = 0;         // empty box: the range test never passes
}

static inline s32 cell_x(float v) {
  s32 c = (s32)(v * (1.f / 32.f)); if (v < 0.f) c = 0;
  return c < 0 ? 0 : c >= K64_BUL_GRID_W ? K64_BUL_GRID_W - 1 : c;
}
static inline s32 cell_y(float v) {
  s32 c = (s32)(v * (1.f / 32.f)); if (v < 0.f) c = 0;
  return c < 0 ? 0 : c >= K64_BUL_GRID_H ? K64_BUL_GRID_H - 1 : c;
}

int k64_bul_target_add(k64_bul_t *p, float x, float y, float r) {
  if (p->nt >= K64_BUL_TARGETS) return -1;
  u32 t = p->nt++;
  p->tgx[t] = fx(x); p->tgy[t] = fx(y); p->tgr8[t] = (u32)(r * 256.f);
  float rm = r + 8.f;                                  // bullet radius <= 8: anything farther cannot touch
  s32 bx0 = fx(x - rm), by0 = fx(y - rm), bx1 = fx(x + rm), by1 = fx(y + rm);
  if (t == 0) { p->tbx0 = bx0; p->tby0 = by0; p->tbw = (u32)(bx1 - bx0); p->tbh = (u32)(by1 - by0); }
  else {
    s32 ox1 = p->tbx0 + (s32)p->tbw, oy1 = p->tby0 + (s32)p->tbh;
    if (bx0 < p->tbx0) p->tbx0 = bx0;
    if (by0 < p->tby0) p->tby0 = by0;
    if (bx1 < ox1) bx1 = ox1;
    if (by1 < oy1) by1 = oy1;
    p->tbw = (u32)(bx1 - p->tbx0); p->tbh = (u32)(by1 - p->tby0);
  }
  r += 4.f;                                            // largest player bullet radius
  s32 x0 = cell_x(x - r), x1 = cell_x(x + r), y0 = cell_y(y - r), y1 = cell_y(y + r);
  for (s32 cy = y0; cy <= y1; cy++)
    for (s32 cx = x0; cx <= x1; cx++) {
      if (p->nnodes >= K64_BUL_NODES) return (int)t;
      u32 nd = p->nnodes++;
      p->node_tgt[nd] = (u8)t;
      u32 gi = (u32)cy * K64_BUL_GRID_W + (u32)cx;
      p->node_next[nd] = p->gh[gi];
      p->gh[gi] = (u16)(nd + 1);
    }
  return (int)t;
}

// A dt change rescales the per-tick velocities and turn rates.
static void rescale(k64_bul_t *p, float dt) {
  float r = dt / p->dt;
  for (u32 t = 0; t < 2; t++) {
    k64_bul_set_t *s = &p->set[t];
    for (u32 i = 0; i < s->n; i++) {
      k64_bul_rec_t *b = &s->b[i];
      b->vx = (s32)((float)b->vx * r); b->vy = (s32)((float)b->vy * r); b->turn = (s16)((float)b->turn * r);
    }
  }
  p->dt = dt;
}

// ---- the update pass of one team: move, curve, life, cull, collision, swap-remove ----
#define ROTATE(b, vx, vy)                                                                  \
  do {                                                                                     \
    s32 a_ = (b)->turn;                                                                    \
    if (a_) {                                                                              \
      s32 c_ = 65536 - ((a_ * a_) >> 23);                                                  \
      s32 nvx = (s32)(((s64)(vx) * c_ + (((s64)(vy) * a_) >> 3)) >> 16);                   \
      s32 nvy = (s32)(((s64)(vy) * c_ - (((s64)(vx) * a_) >> 3)) >> 16);                   \
      (vx) = nvx; (vy) = nvy; (b)->vx = nvx; (b)->vy = nvy;                                \
    }                                                                                      \
  } while (0)

static void update_hostile(k64_bul_t *p, u32 nt) {
  k64_bul_set_t *set = &p->set[1];
  k64_bul_rec_t *a = set->b;
  u32 n = set->n;
  const s32 cx0 = p->cx0, cy0 = p->cy0, hx = p->hx, hy = p->hy, hg = p->hg;
  const u32 cw = p->cw, ch = p->ch, hlim = p->hlim;
  const s32 hx2 = p->hx2, hy2 = p->hy2, hg2 = p->hg2;
  const u32 hlim2 = p->hlim2;
  u32 culled = 0, hits = 0, grazes = 0, hits2 = 0, grazes2 = 0;
  u32 i = 0;
  while (i < n) {
    k64_bul_rec_t *b = &a[i];
    s32 vx = b->vx, vy = b->vy;
    ROTATE(b, vx, vy);
    s32 x = b->x + vx, y = b->y + vy;
    u32 out = ((u32)(x - cx0) > cw) | ((u32)(y - cy0) > ch);
    if (out | (b->die == nt)) {
      culled += out;
      a[i] = a[--n];                                   // the swapped-in bullet is not moved yet: same index again
      continue;
    }
    if (hlim2) {                                       // coop: second ship's hitbox
      s32 ex = x - hx2, ey = y - hy2;
      if ((u32)(ex + hg2) < hlim2 && (u32)(ey + hg2) < hlim2) {
        s32 ex8 = ex >> 8, ey8 = ey >> 8;
        u32 e2 = (u32)(ex8 * ex8 + ey8 * ey8);
        u32 r8 = p->rad8[b->type];
        u32 rr = p->hr82 + r8;
        if (e2 < rr * rr) { hits2++; a[i] = a[--n]; continue; }
        u32 gg = p->gr82 + r8;
        if (e2 < gg * gg && !(b->flags & 2u)) { b->flags |= 2u; grazes2++; }
      }
    }
    s32 dx = x - hx, dy = y - hy;
    if ((u32)(dx + hg) < hlim && (u32)(dy + hg) < hlim) {
      s32 dx8 = dx >> 8, dy8 = dy >> 8;
      u32 d2 = (u32)(dx8 * dx8 + dy8 * dy8);
      u32 r8 = p->rad8[b->type];
      u32 rr = p->hr8 + r8;
      if (d2 < rr * rr) { hits++; a[i] = a[--n]; continue; }
      u32 gg = p->gr8 + r8;
      if (d2 < gg * gg && !(b->flags & 1u)) { b->flags |= 1u; grazes++; }
    }
    b->x = x; b->y = y;
    i++;
  }
  set->n = n;
  p->culled += culled; p->hits += hits; p->grazes += grazes;
  p->hits2 += hits2; p->grazes2 += grazes2;
}

static void update_player(k64_bul_t *p, u32 nt) {
  k64_bul_set_t *set = &p->set[0];
  k64_bul_rec_t *a = set->b;
  u32 n = set->n;
  const s32 cx0 = p->cx0, cy0 = p->cy0, bx0 = p->tbx0, by0 = p->tby0;
  const u32 cw = p->cw, ch = p->ch, bw = p->tbw, bh = p->tbh;
  u32 culled = 0;
  u32 i = 0;
  while (i < n) {
    k64_bul_rec_t *b = &a[i];
    s32 vx = b->vx, vy = b->vy;
    ROTATE(b, vx, vy);
    s32 x = b->x + vx, y = b->y + vy;
    u32 out = ((u32)(x - cx0) > cw) | ((u32)(y - cy0) > ch);
    if (out | (b->die == nt)) {
      culled += out;
      a[i] = a[--n];
      continue;
    }
    if ((u32)(x - bx0) < bw && (u32)(y - by0) < bh) {
      u32 nd = p->gh[p->rtab[(y >> 21) + 8] + p->ctab[(x >> 21) + 8]];
      u32 r8 = p->rad8[b->type];
      while (nd) {
        u32 t = p->node_tgt[nd - 1];
        s32 dx8 = (x - p->tgx[t]) >> 8, dy8 = (y - p->tgy[t]) >> 8;
        u32 rr = p->tgr8[t] + r8;
        if ((u32)(dx8 * dx8 + dy8 * dy8) < rr * rr) {
          p->tgt_dmg[t] = (u16)(p->tgt_dmg[t] + p->look[b->type].dmg);
          p->tgt_hits[t]++;
          goto dead;
        }
        nd = p->node_next[nd - 1];
      }
    }
    b->x = x; b->y = y;
    i++;
    continue;
  dead:
    a[i] = a[--n];
  }
  set->n = n;
  p->culled += culled;
}

void k64_bul_update(k64_bul_t *p, float dt) {
  if (dt != p->dt) rescale(p, dt);
  // emitters
  for (u32 i = 0; i < K64_BUL_EMITS; i++) {
    k64_bul_emit_t *e = &p->em[i];
    if (e->pat == NONE) continue;
    if (e->timer) { e->timer--; continue; }
    const k64_bul_pat_t *pt = &p->pats[e->pat];
    const k64_bul_group_t *g = &p->grp[e->group];
    shoot(p, pt, e, g->x + (float)pt->ox, g->y + (float)pt->oy);
    e->timer = pt->period > 1 ? (u16)(pt->period - 1) : 0;
    if (e->shots_left != NONE && --e->shots_left == 0) e->pat = NONE;
  }
  u32 nt = (u16)(p->tick + 1u);
  update_hostile(p, nt);
  update_player(p, nt);
  p->tick++;
  p->n = p->set[0].n + p->set[1].n;
}

u32 k64_bul_clear(k64_bul_t *p, u32 mask, float x, float y, float r) {
  u32 removed = 0;
  const s32 xq = fx(x), yq = fx(y);
  const u32 r8 = r < 0.f ? 0u : (u32)(r * 256.f);
  for (u32 t = 0; t < 2; t++) {
    if (!((mask >> t) & 1u)) continue;
    k64_bul_set_t *s = &p->set[t];
    if (r < 0.f) { removed += s->n; s->n = 0; continue; }
    u32 i = 0;
    while (i < s->n) {
      k64_bul_rec_t *b = &s->b[i];
      s32 dx8 = (b->x - xq) >> 8, dy8 = (b->y - yq) >> 8;
      if ((u64)((s64)dx8 * dx8 + (s64)dy8 * dy8) < (u64)r8 * r8) {
        s->b[i] = s->b[--s->n];
        removed++;
      } else i++;
    }
  }
  p->n = p->set[0].n + p->set[1].n;
  return removed;
}

// The record fill of one team: per bullet the type's template, the animation frame, the corner and four stores.
static inline void draw_set(const k64_bul_t *p, const k64_bul_set_t *s, u32 *o, u32 cnt, s32 ox, s32 oy) {
  const k64_bul_rec_t *b = s->b;
  const u32 tick = p->tick;
  const k64_bul_tmpl_t *tm = p->tmpl;
  const s32 oxq = ox << 16;
  for (; cnt; cnt--, b++, o += 4) {
    const k64_bul_tmpl_t *t = &tm[b->type];
    u32 f = ((tick - b->birth) & 0xFFFFu) >> t->shift;
    u32 px = ((u32)(b->x + t->oxs + oxq)) & 0xFFFF0000u;
    u32 py = (((u32)b->y >> 16) + (u32)(t->oy + oy)) & 0xFFFFu;
    o[0] = px | py;
    o[1] = W1;
    *(u64 *)(void *)(o + 2) = t->w23[f & 3u];
  }
}

u32 k64_bul_draw(const k64_bul_t *p, u8 team, k64_kgfx_sprite_t *out, u32 n, u32 max, int ox, int oy) {
  const k64_bul_set_t *s = &p->set[team ? 1 : 0];
  u32 cnt = s->n;
  if (n >= max) return n;
  if (cnt > max - n) cnt = max - n;
  u32 *o = (u32 *)(void *)out + n * 4u;
  draw_set(p, s, o, cnt, ox, oy);
  return n + cnt;
}
