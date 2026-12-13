// Demo 109 — fighting-game kit (k64/fight.h). Two CPU fighters (art/gen.py: original characters,
// procedural) fight a best-of-three on a four layer stage: the kit runs the inputs, the moves, the
// hits and the rounds; this file only draws f->sprite at the fighter's position, the projectiles,
// the sparks from the event list and two life bars.
// First a headless match (no drawing, twice: it must give the same hash), which prints the counters,
// the microseconds per tick and PASS; then matches on screen for ever.
#include <k64/k64.h>
#include <k64/bsprite.h>
#include <k64/fight.h>
#include <k64/heap.h>
#include <k64/pi.h>
#include <k64/timer.h>

#define W 320
#define H 240
#define GROUND 204

extern u8 kiro[], kiro_end[], bront[], bront_end[];   // ROM_SHEETS: read into the heap (too big for bank 0)
extern u8 fx[];
extern u8 kiro_ft[], bront_ft[];
extern u8 l_far[], l_mid[], l_near[], l_floor[];

// fx frames (art/fx.json)
enum { FX_HIT = 0, FX_LHIT = 4, FX_BLOCK = 7, FX_DUST = 10, FX_SHADOW = 14 };

static k64_bspr_sheet_t sh[2], sh_fx;
static k64_tex_t tex[4];
static k64_raster_src_t lay[4];
static k64_raster_line_t ln[H];
static k64_raster_span_t sp[16];
static k64_raster_t rs;
static k64_k2d_blit_t recs[256] K64_ALIGN(16);
static u64 rlist[8192] K64_ALIGN(16);

static const u32 SKY[] = { 0x1c1848ff, 0x4a2a78ff, 0xa84a78ff, 0xf08a58ff, 0xffd890ff };

static k64_fight_t m;
static k64_fai_t ai[2];

// sparks and dust: one fx frame run each
typedef struct { u8 on, f0, n, t; s16 x, y; } part_t;
static part_t part[12];
static int shake;

static void spawn(u32 f0, u32 n, int x, int y) {
  for (u32 i = 0; i < K64_ARRAY_LEN(part); i++)
    if (!part[i].on) { part[i] = (part_t){ 1, (u8)f0, (u8)n, 0, (s16)x, (s16)y }; return; }
}

static void events(void) {
  for (u32 i = 0; i < m.nev; i++) {
    const k64_fev_t *e = &m.ev[i];
    switch (e->type) {
      case K64_FE_HIT: if (e->b >= 9) { spawn(FX_HIT, 4, e->x, e->y); shake = 8; } else spawn(FX_LHIT, 3, e->x, e->y); break;
      case K64_FE_BLOCK: spawn(FX_BLOCK, 3, e->x, e->y); break;
      case K64_FE_SHOT_END: spawn(FX_LHIT, 3, e->x, e->y); break;
      case K64_FE_LAND: case K64_FE_DASH: spawn(FX_DUST, 4, e->x, 6); break;
      case K64_FE_KNOCKDOWN: spawn(FX_DUST, 4, e->x, 6); shake = 6; break;
      default: break;
    }
  }
  for (u32 i = 0; i < K64_ARRAY_LEN(part); i++)
    if (part[i].on && ++part[i].t >= part[i].n * 3) part[i].on = 0;
  if (shake) shake--;
}

static void layer(int i, int top, int h, int sx) {
  for (int y = 0; y < h; y++) { ln[y].sx = (s16)(sx & 511); ln[y].sy = (s16)y; ln[y].pal = 0; ln[y].skip = 0; }
  k64_raster_layer(&rs, &lay[i], ln, top, top + h, 255);
}

static void bar(int x0, int x1, int y, int h, u32 rgba) {
  if (x1 <= x0) return;
  k64_raster_band(sp, (u32)h, x0, x1);
  k64_raster_window(&rs, sp, y, y + h, rgba, false);
}

static void draw(void) {
  // camera: the middle of the two fighters, inside the stage
  int cx = (m.f[0].x + m.f[1].x) / (2 * K64_FIGHT_ONE);
  int lim = m.cfg.half - W / 2 + 16;
  if (cx < -lim) cx = -lim;
  if (cx > lim) cx = lim;
  int sy = shake ? ((shake & 1) ? shake / 2 : -(shake / 2)) : 0;
  int scr = cx + 1024, g = GROUND + sy;

  k64_raster_gradient(&rs, 0, 150, SKY, 5);
  layer(0, 34 + sy, 110, scr / 4);
  layer(1, 66 + sy, 104, scr / 2);
  // floor: every line scrolls a little faster than the one above (the ground line moves 1:1)
  for (int y = 0; y < 72; y++) {
    int k = 150 + (y * 106) / 34;                   // 256 at the ground line
    ln[y].sx = (s16)(((scr * k) >> 8) & 511); ln[y].sy = (s16)y; ln[y].pal = 0; ln[y].skip = 0;
  }
  k64_raster_layer(&rs, &lay[3], ln, 168 + sy, H, 255);
  layer(2, 138 + sy, 40, (scr * 170) >> 8);

  for (int s = 0; s < 2; s++) {
    const k64_fighter_t *f = &m.f[s];
    int x = W / 2 + f->x / K64_FIGHT_ONE - cx;
    k64_bspr_draw_a(&rs, &sh_fx, FX_SHADOW, x - sh_fx.fr[FX_SHADOW].cw / 2, g - 5, 0, 0, 120);
  }
  // the one who attacks draws on top
  int first = m.f[0].state == K64_FST_ATTACK ? 1 : 0;
  for (int k = 0; k < 2; k++) {
    int s = k ? !first : first;
    const k64_fighter_t *f = &m.f[s];
    const k64_bspr_sheet_t *b = &sh[s];
    int x = W / 2 + f->x / K64_FIGHT_ONE - cx, y = f->y / K64_FIGHT_ONE;
    int cw = b->fr[f->sprite].cw, ch = b->fr[f->sprite].ch;
    k64_bspr_draw(&rs, b, f->sprite, x + f->face * f->ox - cw / 2, g - y - f->oy - ch, 0, f->face < 0 ? K64_BSPR_FLIP_H : 0);
  }
  for (u32 i = 0; i < K64_FIGHT_SHOTS; i++) {
    const k64_fshot_t *s = &m.shot[i];
    if (!s->on) continue;
    const k64_bspr_sheet_t *b = &sh[s->owner];
    int x = W / 2 + s->x / K64_FIGHT_ONE - cx, y = s->y / K64_FIGHT_ONE;
    k64_bspr_draw(&rs, b, s->sprite, x - b->fr[s->sprite].cw / 2, g - y - b->fr[s->sprite].ch / 2, 0, s->vx < 0 ? K64_BSPR_FLIP_H : 0);
  }
  for (u32 i = 0; i < K64_ARRAY_LEN(part); i++) {
    if (!part[i].on) continue;
    u32 f = part[i].f0 + part[i].t / 3;
    k64_bspr_draw(&rs, &sh_fx, f, W / 2 + part[i].x - cx - sh_fx.fr[f].cw / 2, g - part[i].y - sh_fx.fr[f].ch / 2, 0, 0);
  }
  // life bars (red trail under the yellow), meter, round pips
  for (int s = 0; s < 2; s++) {
    const k64_fighter_t *f = &m.f[s];
    int full = f->ch->health, w = 120;
    int hp = f->health > 0 ? f->health * w / full : 0, tr = f->trail > 0 ? f->trail * w / full : 0;
    int mt = f->meter * 60 / f->ch->meter_max;
    bar(s ? 180 : 18, s ? 302 : 140, 15, 10, 0x181028ff);
    if (s) { bar(181, 181 + tr, 16, 8, 0xd02020ff); bar(181, 181 + hp, 16, 8, 0xffd030ff); bar(241, 241 + mt, 222, 5, 0x40c8ffff); }
    else { bar(139 - tr, 139, 16, 8, 0xd02020ff); bar(139 - hp, 139, 16, 8, 0xffd030ff); bar(19, 19 + mt, 222, 5, 0x40c8ffff); }
    for (int i = 0; i < f->wins; i++) bar(s ? 181 + i * 9 : 133 - i * 9, s ? 187 + i * 9 : 139 - i * 9, 28, 5, 0xff5030ff);
  }
  u32 c = k64_fight_clock(&m);
  bar(148, 172, 13, 14, 0x181028ff);
  bar(150, 150 + (int)(c * 20 / 99), 15, 10, 0xf0f0ffff);
}

static void begin(const k64_surface_t *fb) {
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
  k64_raster_begin(&rs);
}

static void src(k64_raster_src_t *s, k64_tex_t *t, const void *blob) {
  k64_tex_from_blob(t, blob);
  if (!k64_raster_src_tex(s, t)) k64_panic("109: layer not CI8 / aligned");
}

// Reads a sheet kept in the ROM into the heap.
static void sheet_rom(k64_bspr_sheet_t *s, const u8 *rom, const u8 *end) {
  u32 size = (u32)(end - rom + 1) & ~1u;
  void *blob = k64_memalign(16, size);
  if (!blob) k64_panic("109: no memory for a sheet");
  k64_pi_read(blob, (u32)(uintptr_t)rom, size);
  if (!k64_bspr_sheet_init(s, blob)) k64_panic("109: bad .k64bs");
}

static void start(u32 seed) {
  k64_fight_init(&m, kiro_ft, bront_ft, NULL);
  k64_fight_ai_init(&ai[0], 3, seed);
  k64_fight_ai_init(&ai[1], 3, seed * 7 + 1);
}

static void step(void) {
  u32 a = k64_fight_ai(&m, 0, &ai[0]), b = k64_fight_ai(&m, 1, &ai[1]);
  k64_fight_tick(&m, a, b);
}

// One whole match without drawing: returns a hash of every tick's state.
static u32 headless(u32 seed, u32 *ticks, u32 *us) {
  start(seed);
  u32 h = 2166136261u, n = 0;
  u64 t0 = k64_time_us();
  while (m.phase != K64_FP_OVER && n < 60 * 400) {
    step();
    h = (h ^ (u32)m.f[0].x ^ ((u32)m.f[1].x << 7) ^ ((u32)m.f[0].health << 16) ^ (u32)m.f[1].health ^ m.f[0].sprite ^ ((u32)m.f[1].sprite << 9)) * 16777619u;
    n++;
  }
  *us = (u32)(k64_time_us() - t0);
  *ticks = n;
  return h;
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  sheet_rom(&sh[0], kiro, kiro_end);
  sheet_rom(&sh[1], bront, bront_end);
  if (!k64_bspr_sheet_init(&sh_fx, fx)) k64_panic("109: bad .k64bs");
  if (!k64_fight_char_ok(kiro_ft, 1 << 20) || !k64_fight_char_ok(bront_ft, 1 << 20)) k64_panic("109: bad .k64ft");
  src(&lay[0], &tex[0], l_far);
  src(&lay[1], &tex[1], l_mid);
  src(&lay[2], &tex[2], l_near);
  src(&lay[3], &tex[3], l_floor);
  k64_raster_init(&rs, recs, 256, rlist, 8192, 0, 0, W, H);

  u32 n1, n2, us1, us2;
  u32 h1 = headless(0x109, &n1, &us1);
  const k64_fighter_t *a = &m.f[0], *b = &m.f[1];
  u32 hits = a->n_hit + b->n_hit, blocks = a->n_block + b->n_block, specials = a->n_special + b->n_special;
  u32 supers = a->n_super + b->n_super, throws = a->n_throw + b->n_throw;
  u32 over = m.phase == K64_FP_OVER, rounds = m.round, w0 = a->wins, w1 = b->wins, mc = a->max_combo > b->max_combo ? a->max_combo : b->max_combo;
  u32 h2 = headless(0x109, &n2, &us2);
  k64_printf("[109] match: %u ticks, %u rounds (%u-%u), hits %u, blocks %u, specials %u, supers %u, throws %u, max combo %u\n",
             n1, rounds, w0, w1, hits, blocks, specials, supers, throws, mc);
  k64_printf("[109] update %u us/tick (2 fighters + 2 CPU opponents), hash %08x %s\n", us1 / (n1 ? n1 : 1), h1,
             h1 == h2 && n1 == n2 ? "repeatable" : "NOT repeatable");
  bool ok = over && hits > 0 && blocks > 0 && specials > 0 && h1 == h2 && n1 == n2;
  k64_printf("[109] fight %s\n", ok ? "PASS" : "FAIL");

  u32 seed = 1;
  start(seed);
  u64 t_cpu = 0;
  for (u32 t = 0;; t++) {
    const k64_surface_t *fb = k64_display_acquire();
    u64 t0 = k64_time_us();
    step();
    events();
    begin(fb);
    draw();
    t_cpu += k64_time_us() - t0;
    k64_raster_flush(&rs);
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if (t == 599) k64_printf("[109] on screen: cpu %u us per frame (tick + draw records)\n", (u32)(t_cpu / 600));
    if (m.phase == K64_FP_OVER && m.pt > 240) start(++seed);
  }
}
