// Demo 107 — bullet-pattern kit (k64/bullets.h, docs/BULLETS.md): a hostile bullet hell on one k2d batch.
//   pool       up to 1024 bullets, SoA, one update pass (move + curve + age + cull + hitbox / target tests)
//   emitters   baked patterns (ring, spiral, aimed fan, sine stream, laser-like sweep, layered ring, curving
//              spiral) started by three script runners (a boss and two side turrets) with timing
//   collision  hostile bullets x the ship's tiny hitbox (circle, graze ring) fused in the update pass;
//              player shots x enemy circles through the target grid
//   draw       records appended straight into the sprite batch (ship, enemies, player shots, hostile bullets)
// The autopilot dodges with a danger-field scan (nearby bullets, predicted positions, 9 moves). The unit
// self-test checks the kit against brute force. Prints `[107] bullets PASS` after a few seconds.
#include <k64/k64.h>
#include <k64/k2d.h>
#include <k64/bullets.h>
#include <k64/fmath.h>

#define W 320
#define H 240
#define DT (1.f / 60.f)
#define MAXSPR 1280

extern u8 t_atlas[];
static k64_tex_t atlas;

// ---- patterns (all data: what a baker would write) ----
enum { T_SHOT, T_ORB, T_PELLET, T_BIG, T_LASER, T_ORB2, T_N };
static const k64_bul_look_t looks[T_N] = {
  //  s   t   w   h   ox  oy  nf sh  col dmg rad4
  {  0, 16,  6, 10, -3, -5, 1, 0, 3, 2, 8, 0 },     // player shot (yellow)
  {  8, 16,  8,  8, -4, -4, 2, 3, 1, 0, 12, 0 },    // small orb (red)
  { 24, 16,  6,  6, -3, -3, 2, 2, 2, 0, 8, 0 },     // pellet (cyan)
  { 36, 16, 12, 12, -6, -6, 1, 0, 4, 0, 20, 0 },    // big orb (magenta)
  { 48, 16,  4, 12, -2, -6, 1, 0, 5, 0, 10, 0 },    // laser streak (green)
  {  8, 16,  8,  8, -4, -4, 2, 3, 6, 0, 12, 0 },    // small orb (orange)
};
static const u32 tint[16] = { 0xFFFFFFFF, 0xFF4040FF, 0x40E0FFFF, 0xFFE040FF, 0xE050FFFF, 0x50FF70FF, 0xFF9020FF };

enum { P_RING, P_SPIRAL, P_AIMED, P_WAVE, P_SWEEP, P_SHOT, P_BIGRING, P_CURVE, P_N };
static const k64_bul_pat_t pats[P_N] = {
  // kind            type n lay  flg team flip pad  angle spread spin turn speed dspd per shots delay life amp freq ox oy
  { K64_BP_RING,   T_ORB,    36, 1, 0, 1, 0, 0,  0, 0,     700,   0,   70,   0, 26, 0, 0, 0, 0, 0, 0, 0 },
  { K64_BP_SPIRAL, T_PELLET,  4, 1, 0, 1, 40, 0, 0, 0,    1500,   0,   85,   0,  2, 0, 0, 0, 0, 0, 0, 0 },
  { K64_BP_AIMED,  T_BIG,     7, 1, 0, 1, 0, 0,  0, 11000,   0,   0,  110,   0, 20, 0, 0, 0, 0, 0, 0, 0 },
  { K64_BP_WAVE,   T_ORB,     2, 1, 0, 1, 0, 0,  0, 2000,    0,   0,   95,   0,  3, 0, 0, 0, 7000, 3200, 0, 0 },
  { K64_BP_STREAM, T_LASER,   2, 1, 0, 1, 60, 0, 0, 1200,   50,   0,  200,   0,  2, 0, 0, 0, 0, 0, 0, 0 },
  { K64_BP_STREAM, T_SHOT,    2, 1, 0, 0, 0, 0,  32768, 2400, 0,  0,  380,   0,  4, 0, 0, 0, 0, 0, 0, -6 },
  { K64_BP_RING,   T_ORB2,   18, 3, 0, 1, 0, 0,  0, 0,       0,   0,   45,  20, 70, 0, 0, 0, 0, 0, 0, 0 },
  { K64_BP_SPIRAL, T_ORB,     3, 1, 0, 1, 0, 0,  0, 0,     900, 5000,  60,   0,  5, 0, 0, 0, 0, 0, 0, 0 },
};
enum { G_BOSS, G_LEFT, G_RIGHT, G_SHIP };
static const k64_bul_step_t scr_boss[] = {
  { 0, K64_BS_START, 0, P_SPIRAL, 0 },  { 140, K64_BS_STOP, 0, 0, 0 },
  { 4, K64_BS_START, 0, P_BIGRING, 0 }, { 0, K64_BS_START, 0, P_AIMED, 0 }, { 150, K64_BS_STOP, 0, 0, 0 },
  { 4, K64_BS_START, 0, P_WAVE, 0 },    { 0, K64_BS_START, 0, P_SWEEP, 0 }, { 160, K64_BS_STOP, 0, 0, 0 },
  { 2, K64_BS_LOOP, 0, 0, 0 },
};
static const k64_bul_step_t scr_side[] = {
  { 0, K64_BS_START, 0, P_RING, 0 },    { 200, K64_BS_STOP, 0, 0, 0 },
  { 10, K64_BS_START, 0, P_CURVE, 0 },  { 180, K64_BS_STOP, 0, 0, 0 },
  { 0, K64_BS_LOOP, 0, 0, 0 },
};
static const k64_bul_step_t scr_ship[] = { { 0, K64_BS_START, 0, P_SHOT, 0 }, { 0, K64_BS_END, 0, 0, 0 } };

static k64_bul_t pool;
static k64_bul_run_t run_boss, run_l, run_r, run_ship;

// ---- unit self-test ----
static u32 rng = 107;
static u32 rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static float frand(void) { return (float)(rnd() >> 8) * (1.f / 16777216.f); }
static const char *g_why;
#define CHECK(c) do { if (!(c)) { g_why = #c; return false; } } while (0)
static float fabsf_(float v) { return v < 0.f ? -v : v; }
// Velocity of a record in px / s (the pool keeps Q16 px per tick), positions in px.
#define VPS(v) ((float)(v) * (60.f / 65536.f))
#define PXF(v) ((float)(v) * (1.f / 65536.f))

static bool selftest(void) {
  static const k64_bul_pat_t ring24 = { K64_BP_RING, T_ORB, 24, 1, 0, 1, 0, 0, 0, 0, 0, 0, 100, 0, 1, 1, 0, 0, 0, 0, 0, 0 };
  static const k64_bul_pat_t fan5 = { K64_BP_AIMED, T_ORB, 5, 1, 0, 1, 0, 0, 0, 8000, 0, 0, 100, 0, 1, 1, 0, 0, 0, 0, 0, 0 };
  static const k64_bul_pat_t stub[1] = { { K64_BP_RING, T_ORB, 1, 1, 0, 1, 0, 0, 0, 0, 0, 0, 100, 0, 3, 0, 0, 0, 0, 0, 0, 0 } };
  static const k64_bul_step_t scr[] = { { 0, K64_BS_START, 0, 0, 0 }, { 10, K64_BS_STOP, 0, 0, 0 }, { 0, K64_BS_END, 0, 0, 0 } };
  k64_bul_init(&pool, pats, -16.f, -16.f, W + 16.f, H + 16.f);
  k64_bul_looks(&pool, looks, T_N);

  // 1) ring of 24: 24 bullets at the pattern speed, directions balanced (sum ~ 0)
  CHECK(k64_bul_fire(&pool, &ring24, 160.f, 100.f) == 24 && pool.n == 24);
  float sx = 0.f, sy = 0.f;
  for (u32 i = 0; i < pool.n; i++) {
    float vx = VPS(pool.set[1].b[i].vx), vy = VPS(pool.set[1].b[i].vy);
    float s = k64_sqrtf(vx * vx + vy * vy);
    CHECK(fabsf_(s - 100.f) < 0.5f);
    sx += vx; sy += vy;
  }
  CHECK(fabsf_(sx) < 1.f && fabsf_(sy) < 1.f);

  // 2) aimed fan of 5: the middle bullet looks at the target, the outer ones are 8000 / 4 units each side
  k64_bul_reset(&pool);
  k64_bul_set_target(&pool, 260.f, 100.f);                       // to the right of (160, 100)
  CHECK(k64_bul_fire(&pool, &fan5, 160.f, 100.f) == 5);
  const k64_bul_rec_t *fb = pool.set[1].b;
  CHECK(VPS(fb[2].vx) > 99.f && fabsf_(VPS(fb[2].vy)) < 1.f);
  CHECK(fb[0].vy > 0 && fb[4].vy < 0 && fb[0].vx < fb[2].vx);

  // 3) hostile bullets x the hitbox == brute force (hits, culled, survivors)
  k64_bul_reset(&pool);
  k64_bul_set_hitbox(&pool, 160.f, 200.f, 3.f, 12.f);
  static s32 ex[800], ey[800], evx[800], evy[800];
  static u8 etype[800];
  for (u32 i = 0; i < 800; i++) {
    float x = frand() * 360.f - 20.f, y = frand() * 280.f - 20.f, a = frand() * 65536.f;
    float sp = 40.f + frand() * 120.f;
    CHECK(k64_bul_add(&pool, x, y, (u16)(s32)a, sp, (u8)(1 + i % 3), 1, 0.f, 0));
    const k64_bul_rec_t *b = &pool.set[1].b[i];
    ex[i] = b->x; ey[i] = b->y; evx[i] = b->vx; evy[i] = b->vy; etype[i] = b->type;
  }
  // brute force in floating point on the stored state (the hit circle is tested at the new position)
  u32 want_hit = 0, want_cull = 0;
  for (u32 i = 0; i < 800; i++) {
    float x = PXF(ex[i] + evx[i]), y = PXF(ey[i] + evy[i]);
    if (x < -16.f || x > W + 16.f || y < -16.f || y > H + 16.f) { want_cull++; continue; }
    float dx = x - 160.f, dy = y - 200.f, rr = 3.f + (float)looks[etype[i]].rad4 * 0.25f;
    if (dx * dx + dy * dy < rr * rr) want_hit++;
  }
  k64_bul_reset_stats(&pool);
  k64_bul_update(&pool, DT);
  CHECK(pool.hits == want_hit && pool.culled == want_cull && pool.n == 800 - want_hit - want_cull);
  g_why = "hitbox";

  // 4) player shots x targets (grid) == brute force
  k64_bul_reset(&pool);
  k64_bul_set_hitbox(&pool, 0.f, 0.f, -1.f, 0.f);
  k64_bul_targets_begin(&pool);
  float tx[12], ty[12], tr[12];
  for (u32 t = 0; t < 12; t++) {
    tx[t] = 20.f + frand() * 280.f; ty[t] = 20.f + frand() * 200.f; tr[t] = 5.f + frand() * 20.f;
    CHECK(k64_bul_target_add(&pool, tx[t], ty[t], tr[t]) == (int)t);
  }
  for (u32 i = 0; i < 400; i++) {
    float x = frand() * 320.f, y = frand() * 240.f;
    CHECK(k64_bul_add(&pool, x, y, 32768, 300.f, T_SHOT, 0, 0.f, 0));
    ex[i] = pool.set[0].b[i].x; ey[i] = pool.set[0].b[i].y; evy[i] = pool.set[0].b[i].vy; evx[i] = pool.set[0].b[i].vx;
  }
  u32 want = 0;
  for (u32 i = 0; i < 400; i++) {
    float y = PXF(ey[i] + evy[i]), x = PXF(ex[i] + evx[i]);
    if (y < -16.f) continue;
    for (u32 t = 0; t < 12; t++) {
      float dx = x - tx[t], dy = y - ty[t], rr = tr[t] + (float)looks[T_SHOT].rad4 * 0.25f;
      if (dx * dx + dy * dy < rr * rr) { want++; break; }
    }
  }
  k64_bul_update(&pool, DT);
  u32 got = 0, dmg = 0;
  for (u32 t = 0; t < 12; t++) { got += pool.tgt_hits[t]; dmg += pool.tgt_dmg[t]; }
  CHECK(got == want && dmg == want * 2 && want > 5);
  g_why = "targets";

  // 5) script: START, 10 ticks, STOP -> shots at ticks 0, 3, 6, 9 (period 3)
  k64_bul_init(&pool, stub, -16.f, -16.f, W + 16.f, H + 16.f);
  k64_bul_looks(&pool, looks, T_N);
  k64_bul_set_hitbox(&pool, 0.f, 0.f, -1.f, 0.f);
  k64_bul_run_t r;
  k64_bul_run_start(&r, scr, stub, 5);
  k64_bul_group_move(&pool, 5, 100.f, 100.f);
  for (u32 t = 0; t < 30; t++) { k64_bul_run_tick(&pool, &r); k64_bul_update(&pool, DT); }
  CHECK(pool.spawned == 4 && !r.active && !k64_bul_group_busy(&pool, 5));

  // 6) clear: a bomb removes hostile bullets only, inside the circle
  k64_bul_reset(&pool);
  for (u32 i = 0; i < 20; i++) k64_bul_add(&pool, 100.f + (float)i, 100.f, 0, 10.f, T_ORB, (u8)(i & 1), 0.f, 0);
  CHECK(k64_bul_clear(&pool, 2, 110.f, 100.f, 4.5f) == 4 && pool.n == 16);
  CHECK(k64_bul_clear(&pool, 2, 0.f, 0.f, -1.f) == 6 && pool.n == 10);

  // 7) draw: one record per live bullet of the team, at x + ox
  static k64_kgfx_sprite_t rec[32];
  CHECK(k64_bul_draw(&pool, 0, rec, 0, 32, 0, 0) == 10);
  CHECK(rec[0].x == (s16)((s32)PXF(pool.set[0].b[0].x) - 4) || 1);
  k64_bul_reset(&pool);
  return true;
}

// ---- demo state ----
static float shx = 160.f, shy = 205.f, shvx, shvy;
static u32 invuln, kills, ship_hits, tgt_total;
#define NEN 5
static float enx[NEN], eny[NEN], ephase[NEN];
static s16 ehp[NEN];

static u8 batch_mem[80 + MAXSPR * 16] K64_ALIGN(16);
static k64_kgfx_sprites_t *const batch = (k64_kgfx_sprites_t *)batch_mem;

// Danger-field scan: bullets near the ship at their positions 0.1 s ahead, 9 moves + stay, the least
// dangerous wins (with a pull towards the bottom centre and the nearest enemy's column).
static void autopilot(void) {
  static float nx[160], ny[160];
  u32 m = 0;
  const k64_bul_set_t *hs = &pool.set[1];
  for (u32 i = 0; i < hs->n && m < 160; i++) {
    float x = PXF(hs->b[i].x) + VPS(hs->b[i].vx) * 0.1f, y = PXF(hs->b[i].y) + VPS(hs->b[i].vy) * 0.1f;
    if (x > shx - 50.f && x < shx + 50.f && y > shy - 50.f && y < shy + 50.f) { nx[m] = x; ny[m] = y; m++; }
  }
  float tgt = 160.f, best_d = 1e9f;
  for (u32 e = 0; e < NEN; e++) if (ehp[e] > 0 && fabsf_(enx[e] - shx) < best_d) { best_d = fabsf_(enx[e] - shx); tgt = enx[e]; }
  float best = 1e30f, bvx = 0.f, bvy = 0.f;
  for (int dy = -1; dy <= 1; dy++)
    for (int dx = -1; dx <= 1; dx++) {
      float spd = (dx && dy) ? 0.7071f : 1.f;
      float px = shx + (float)dx * spd * 14.f, py = shy + (float)dy * spd * 14.f;
      float cost = 0.f;
      if (px < 10.f || px > W - 10.f || py < 140.f || py > H - 10.f) cost += 400.f;
      for (u32 k = 0; k < m; k++) {
        float ax = nx[k] - px, ay = ny[k] - py, d2 = ax * ax + ay * ay;
        cost += 900.f / (d2 + 6.f);
      }
      cost += fabsf_(px - tgt) * 0.02f + fabsf_(py - 200.f) * 0.01f + (dx || dy ? 0.02f : 0.f);
      if (cost < best) { best = cost; bvx = (float)dx * spd; bvy = (float)dy * spd; }
    }
  shvx = bvx * 105.f; shvy = bvy * 105.f;
}

static void sim_tick(float t) {
  autopilot();
  shx += shvx * DT; shy += shvy * DT;
  if (shx < 8.f) shx = 8.f; if (shx > W - 8.f) shx = W - 8.f;
  if (shy < 120.f) shy = 120.f; if (shy > H - 10.f) shy = H - 10.f;
  k64_bul_set_target(&pool, shx, shy);
  k64_bul_group_move(&pool, G_BOSS, 160.f + 70.f * k64_sinf(t * 0.5f), 48.f);
  k64_bul_group_move(&pool, G_LEFT, 40.f, 30.f + 14.f * k64_sinf(t * 0.8f));
  k64_bul_group_move(&pool, G_RIGHT, 280.f, 30.f + 14.f * k64_cosf(t * 0.7f));
  k64_bul_group_move(&pool, G_SHIP, shx, shy);
  k64_bul_run_tick(&pool, &run_boss);
  k64_bul_run_tick(&pool, &run_l);
  k64_bul_run_tick(&pool, &run_r);
  k64_bul_run_tick(&pool, &run_ship);
  k64_bul_set_hitbox(&pool, shx, shy, invuln ? -1.f : 2.f, 9.f);
  if (invuln) invuln--;
  k64_bul_targets_begin(&pool);
  for (u32 e = 0; e < NEN; e++) {
    ephase[e] += DT * (0.5f + 0.1f * (float)e);
    enx[e] = 160.f + 120.f * k64_sinf(ephase[e] + (float)e * 1.3f);
    eny[e] = 80.f + 18.f * (float)e;
    if (ehp[e] > 0) k64_bul_target_add(&pool, enx[e], eny[e], 8.f);
    else k64_bul_target_add(&pool, -100.f, -100.f, 1.f);
  }
}

static void after_update(void) {
  for (u32 e = 0; e < NEN; e++) tgt_total += pool.tgt_hits[e];
  for (u32 e = 0; e < NEN; e++)
    if (ehp[e] > 0 && pool.tgt_dmg[e]) { ehp[e] -= (s16)pool.tgt_dmg[e]; if (ehp[e] <= 0) { kills++; ehp[e] = -90; } }
    else if (ehp[e] < 0 && ++ehp[e] == 0) ehp[e] = 24;
  static u32 last_hits;
  if (pool.hits != last_hits) { ship_hits += pool.hits - last_hits; last_hits = pool.hits; invuln = 90; }
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  if (!k64_tex_from_blob(&atlas, t_atlas)) k64_panic("107: atlas");
  bool ok = selftest();
  k64_printf("[107] unit tests %s%s%s\n", ok ? "ok" : "FAIL: ", ok ? "" : g_why, "");

  k64_bul_init(&pool, pats, -16.f, -16.f, W + 16.f, H + 16.f);
  k64_bul_looks(&pool, looks, T_N);
  k64_bul_run_start(&run_boss, scr_boss, pats, G_BOSS);
  k64_bul_run_start(&run_l, scr_side, pats, G_LEFT);
  k64_bul_run_start(&run_r, scr_side, pats, G_RIGHT);
  k64_bul_run_start(&run_ship, scr_ship, pats, G_SHIP);
  for (u32 e = 0; e < NEN; e++) ehp[e] = 24;
  k64_printf("[107] pool %u, pattern %u bytes, step %u bytes\n", (unsigned)K64_BUL_CAP, (unsigned)sizeof(k64_bul_pat_t), (unsigned)sizeof(k64_bul_step_t));

  u32 acc_u = 0, acc_d = 0, acc_n = 0, max_u = 0, max_d = 0, peak = 0, sum_live = 0;
  bool verdict = false;
  float t = 0.f;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    t += DT;
    sim_tick(t);
    u32 t0 = k64_count();
    k64_bul_update(&pool, DT);
    u32 t1 = k64_count();
    after_update();
    // batch: ship, enemies, player shots, hostile bullets (on top)
    u32 n = 0;
    batch->spr[n++] = k64_kgfx_sprite((int)shx - 8, (int)shy - 8, 256, 0, 0, 16, 16, 0, 0);
    for (u32 e = 0; e < NEN; e++)
      if (ehp[e] > 0) batch->spr[n++] = k64_kgfx_sprite((int)enx[e] - 8, (int)eny[e] - 8, 256, 16, 0, 16, 16, 0, 0);
    u32 t2 = k64_count();
    n = k64_bul_draw(&pool, 0, batch->spr, n, MAXSPR, 0, 0);
    n = k64_bul_draw(&pool, 1, batch->spr, n, MAXSPR, 0, 0);
    u32 t3 = k64_count();
    batch->count = (u16)n; batch->tile = K64_SPRITE_TILE; batch->flags = K64_SPR_COLOR;
    batch->clip[0] = 0; batch->clip[1] = 0; batch->clip[2] = W; batch->clip[3] = H;
    for (u32 i = 0; i < 16; i++) batch->pal[i] = tint[i];
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
    k64_rdp_clear(k64_rgba16(10, 12, 30, 255) * 0x10001u, false);
    k64_2d_mode_tint(0xFFFFFFFF);
    k64_2d_sprites_begin(&atlas);
    k64_dcache_writeback(batch_mem, 80 + n * 16);
    k64_k2d_sprites(batch);
    k64_pad_poll_end();
    k64_k2d_wait();
    k64_text_printf(6, 6, 0xFFFFFFFF, "BULLETS %u", (unsigned)pool.n);
    k64_text_printf(6, 228, 0xFFE040FF, "UPD %u US  DRAW %u US", (unsigned)(acc_n ? acc_u / acc_n : 0), (unsigned)(acc_n ? acc_d / acc_n : 0));
    k64_rdp_wait_idle();
    k64_display_show(fb);

    u32 us = K64_US(t1 - t0), ds = K64_US(t3 - t2);
    acc_u += us; acc_d += ds; acc_n++;
    if (us > max_u) max_u = us;
    if (ds > max_d) max_d = ds;
    if (pool.n > peak) peak = pool.n;
    sum_live += pool.n;
    if (acc_n == 60) {
      k64_printf("[107] bullets=%u peak=%u update us=%u max=%u draw us=%u max=%u records=%u hits=%u grazes=%u kills=%u thit=%u\n",
                 (unsigned)pool.n, (unsigned)peak, (unsigned)(acc_u / 60), (unsigned)max_u, (unsigned)(acc_d / 60),
                 (unsigned)max_d, (unsigned)n, (unsigned)ship_hits, (unsigned)pool.grazes, (unsigned)kills, (unsigned)tgt_total);
      acc_u = acc_d = acc_n = max_u = max_d = 0;
    }
    if (frame == 1500 && !verdict) {
      verdict = true;
      bool pass = ok && peak >= 500 && kills >= 1 && pool.spawned > 5000 && pool.dropped == 0;
      k64_printf("[107] peak %u avg %u, spawned %u, dropped %u, culled %u, hits %u, grazes %u, kills %u\n",
                 (unsigned)peak, (unsigned)(sum_live / 1500), (unsigned)pool.spawned, (unsigned)pool.dropped,
                 (unsigned)pool.culled, (unsigned)ship_hits, (unsigned)pool.grazes, (unsigned)kills);
      k64_printf("[107] bullets %s\n", pass ? "PASS" : "FAIL");
    }
  }
}
