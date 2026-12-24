// kestrel64-sdk — fighting-game kit (include/k64/fight.h, docs/FIGHT.md).
// Integer only, deterministic: the match depends on the input words alone.
#include <k64/fight.h>

#define LEN K64_FIGHT_INLEN
#define M(d) (1u << (d))

const k64_fmotion_t k64_fight_motions[K64_FM_COUNT] = {
  [K64_FM_QCF] = { 3, 0, 9, 0, { M(2), M(3), M(6) }, { 2, 3, 6 } },
  [K64_FM_QCB] = { 3, 0, 9, 0, { M(2), M(1), M(4) }, { 2, 1, 4 } },
  [K64_FM_DP] = { 3, 0, 9, 0, { M(6), M(2), M(3) }, { 6, 2, 3 } },
  [K64_FM_RDP] = { 3, 0, 9, 0, { M(4), M(2), M(1) }, { 4, 2, 1 } },
  [K64_FM_HCF] = { 3, 0, 12, 0, { M(4), M(2), M(6) }, { 4, 2, 6 } },
  [K64_FM_HCB] = { 3, 0, 12, 0, { M(6), M(2), M(4) }, { 6, 2, 4 } },
  [K64_FM_CHARGE_BF] = { 2, 40, 10, 0, { M(1) | M(4) | M(7), M(6) | M(3) | M(9) }, { 4, 6 } },
  [K64_FM_CHARGE_DU] = { 2, 40, 10, 0, { M(1) | M(2) | M(3), M(7) | M(8) | M(9) }, { 2, 8 } },
  [K64_FM_DASH_F] = { 3, 0, 9, 0, { M(6), M(5), M(6) }, { 6, 5, 6 } },
  [K64_FM_DASH_B] = { 3, 0, 9, 0, { M(4), M(5), M(4) }, { 4, 5, 4 } },
  [K64_FM_QCF2] = { 6, 0, 10, 0, { M(2), M(3), M(6), M(2), M(3), M(6) }, { 2, 3, 6, 2, 3, 6 } },
  [K64_FM_QCB2] = { 6, 0, 10, 0, { M(2), M(1), M(4), M(2), M(1), M(4) }, { 2, 1, 4, 2, 1, 4 } },
};

// damage scaling by the hits already in the combo, /16
static const u8 scale[10] = { 16, 16, 14, 12, 10, 9, 8, 7, 6, 5 };

// ---------------------------------------------------------------- input
void k64_fight_in_push(k64_fin_t *in, u32 w, int face) {
  u32 fwd = face > 0 ? K64_FI_RIGHT : K64_FI_LEFT, back = face > 0 ? K64_FI_LEFT : K64_FI_RIGHT;
  u32 d = 2;
  if ((w & fwd) && !(w & back)) d = 3;
  else if ((w & back) && !(w & fwd)) d = 1;
  if ((w & K64_FI_UP) && !(w & K64_FI_DOWN)) d += 6;
  else if (!(w & K64_FI_DOWN) || (w & K64_FI_UP)) d += 3;
  in->head = (u8)((in->head + 1) & (LEN - 1));
  in->buf[in->head] = (u16)(d | (w & (K64_FB_ALL | K64_FB_SIDE)));
  if (in->fresh < 255) in->fresh++;
}

bool k64_fight_motion(const k64_fin_t *in, const k64_fmotion_t *mo, u32 t0, u32 grace) {
  u32 t = t0, lim = t0 + grace;
  for (int s = mo->n - 1; s >= 0; s--) {
    if (lim > LEN - 2) lim = LEN - 2;
    for (;; t++) {
      if (t > lim) return false;
      if ((mo->mask[s] >> (k64_fight_in_at(in, t) & 15)) & 1) break;
    }
    if (s == 0 && mo->charge) {
      u32 c = 0;
      while (t + c < LEN - 1 && ((mo->mask[0] >> (k64_fight_in_at(in, t + c) & 15)) & 1)) c++;
      if (c < mo->charge) return false;
    }
    lim = t + mo->window;
    t++;
  }
  return mo->n != 0;
}

// ---------------------------------------------------------------- helpers
static inline const k64_fframe_t *cur(const k64_fighter_t *f) { return &f->frames[f->run0 + f->fi]; }
static inline bool airborne(const k64_fighter_t *f) { return f->y > 0 || f->vy > 0; }

static void ev_add(k64_fight_t *m, u32 type, u32 who, u32 a, u32 b, s32 x, s32 y) {
  if (m->nev >= K64_FIGHT_EVENTS) return;
  k64_fev_t *e = &m->ev[m->nev++];
  e->type = (u8)type; e->who = (u8)who; e->a = (u8)(a > 255 ? 255 : a); e->b = (u8)b;
  e->x = (s16)x; e->y = (s16)y;
}

void k64_fight_box(const k64_fighter_t *f, const k64_fbox_t *b, s32 out[4]) {
  s32 px = f->x >> 8, py = f->y >> 8;
  if (f->face > 0) { out[0] = px + b->x0; out[2] = px + b->x1; }
  else { out[0] = px - b->x1; out[2] = px - b->x0; }
  out[1] = py + b->y0; out[3] = py + b->y1;
}

u32 k64_fight_boxes(const k64_fighter_t *f, u32 kind, s32 out[][4], u32 max) {
  const k64_fframe_t *fr = cur(f);
  if (kind == 2) {
    if (fr->push > 1 || !max) return 0;
    k64_fight_box(f, fr->push ? &f->ch->push_crouch : &f->ch->push_stand, out[0]);
    return 1;
  }
  u32 n = kind ? fr->nhit : fr->nhurt, b0 = kind ? fr->hit : fr->hurt;
  if (!kind && (fr->flags & K64_FFF_INVUL)) n = 0;
  if (n > max) n = max;
  for (u32 i = 0; i < n; i++) k64_fight_box(f, &f->boxes[b0 + i], out[i]);
  return n;
}

static void throw_release(k64_fight_t *m, k64_fighter_t *a);

static void spawn_shot(k64_fight_t *m, k64_fighter_t *f) {
  u32 s = (u32)(f - m->f);
  if (f->move < 0) return;
  const k64_fmove_t *mv = &f->moves[f->move];
  if (mv->shot >= f->ch->nshots) return;
  for (u32 i = 0; i < K64_FIGHT_SHOTS; i++) {
    k64_fshot_t *sh = &m->shot[i];
    if (sh->on) continue;
    const k64_fshotdef_t *d = &f->shots[mv->shot];
    sh->on = 1; sh->owner = (u8)s; sh->move = (u8)f->move; sh->hits = d->hits ? d->hits : 1;
    sh->t = 0; sh->cool = 0; sh->evaded = 0; sh->miss = 0; sh->def = d; sh->sprite = d->sprite;
    sh->x = f->x + f->face * d->ox * K64_FIGHT_ONE;
    sh->y = f->y + d->oy * K64_FIGHT_ONE;
    sh->vx = f->face * d->vx;
    ev_add(m, K64_FE_SHOT, s, i, 0, sh->x >> 8, sh->y >> 8);
    return;
  }
}

static void enter_frame(k64_fight_t *m, k64_fighter_t *f) {
  const k64_fframe_t *fr = cur(f);
  if (fr->flags & K64_FFF_SETVY) f->vy = fr->vy;
  if (fr->flags & K64_FFF_REHIT) f->hit_done = 0;
  if (fr->ev == K64_FEV_SHOT) spawn_shot(m, f);
  else if (fr->ev == K64_FEV_RELEASE) throw_release(m, f);
  else if (fr->ev >= K64_FEV_USER) ev_add(m, K64_FE_USER, (u32)(f - m->f), fr->ev, 0, f->x >> 8, f->y >> 8);
}

static void set_anim(k64_fighter_t *f, u32 a, bool force) {
  if (a >= f->ch->nanims || !f->anims[a].nframes) a = K64_FA_IDLE;
  if (!force && f->move < 0 && f->anim == a) return;
  f->anim = (u8)a; f->move = -1;
  f->run0 = f->anims[a].frame0; f->runn = f->anims[a].nframes; f->loop = f->anims[a].loop;
  f->fi = 0; f->ft = 0;
}

// advances the frame run one tick; true when a one-shot run is over (it holds its last frame)
static bool advance(k64_fight_t *m, k64_fighter_t *f) {
  const k64_fframe_t *fr = cur(f);
  if (f->ft < 255) f->ft++;
  if (f->ft < fr->dur) return false;
  if (f->fi + 1 < f->runn) { f->fi++; f->ft = 0; enter_frame(m, f); return false; }
  if (f->loop) { f->fi = 0; f->ft = 0; enter_frame(m, f); return false; }
  return true;
}

static void to_idle(k64_fighter_t *f) {
  f->state = K64_FST_IDLE; f->vx = 0; f->miss = 0; f->evaded = 0;
  set_anim(f, K64_FA_IDLE, true);
}

static bool shot_live(const k64_fight_t *m, u32 side) {
  for (u32 i = 0; i < K64_FIGHT_SHOTS; i++)
    if (m->shot[i].on && m->shot[i].owner == side) return true;
  return false;
}

// tick (ticks ago) of a usable button event for the move, -1 none
static int button_tick(const k64_fin_t *in, const k64_fmove_t *mv) {
  u32 n = in->fresh < K64_FIGHT_BUFFER ? in->fresh : K64_FIGHT_BUFFER;
  for (u32 t = 0; t < n; t++) {
    u32 w = k64_fight_in_at(in, t), p = k64_fight_in_at(in, t + 1);
    u32 edge = w & ~p;
    if (mv->flags & K64_FMF_NEGEDGE) edge |= p & ~w;
    if (mv->flags & K64_FMF_ALLBTN) {
      // all held, one of them pressed within the last 3 ticks
      u32 p2 = k64_fight_in_at(in, t + 3);
      if ((w & mv->buttons) == mv->buttons && ((edge | (w & ~p2)) & mv->buttons)) return (int)t;
    } else if (edge & mv->buttons) return (int)t;
  }
  return -1;
}

static void start_move(k64_fight_t *m, k64_fighter_t *f, u32 i) {
  const k64_fmove_t *mv = &f->moves[i];
  u32 s = (u32)(f - m->f);
  f->move = (s16)i; f->run0 = mv->frame0; f->runn = mv->nframes; f->loop = 0; f->fi = 0; f->ft = 0;
  f->hit_done = 0; f->contact = 0; f->seq++;
  f->miss = 0; f->evaded = 0;
  f->in.fresh = 0;
  f->meter = (s16)(f->meter - mv->meter_cost);
  if (airborne(f)) f->air_used = 1;
  else {
    f->state = K64_FST_ATTACK; f->vx = 0;
    f->crouch = mv->stance == K64_FS_CROUCH;
  }
  if (mv->kind == K64_FK_SPECIAL) f->n_special++;
  else if (mv->kind == K64_FK_SUPER) f->n_super++;
  ev_add(m, K64_FE_WHIFF, s, i, mv->sfx, f->x >> 8, f->y >> 8);
  enter_frame(m, f);
}

// tries the move table in order; cancel = a move is running and made contact
static bool try_moves(k64_fight_t *m, k64_fighter_t *f, bool cancel) {
  u32 s = (u32)(f - m->f), d = k64_fight_in_at(&f->in, 0) & 15;
  u32 st = airborne(f) ? K64_FS_AIR : d <= 3 ? K64_FS_CROUCH : K64_FS_STAND;
  u32 cmask = cancel ? f->moves[f->move].cancel : 0;
  if (!f->in.fresh) return false;
  for (u32 i = 0; i < f->ch->nmoves; i++) {
    const k64_fmove_t *mv = &f->moves[i];
    if (cancel && (!((cmask >> mv->kind) & 1) || (int)i == f->move)) continue;
    if (mv->kind == K64_FK_NORMAL || mv->kind == K64_FK_THROW) { if (!(mv->stance & st)) continue; }
    else if (st == K64_FS_AIR ? !(mv->stance & K64_FS_AIR) : !(mv->stance & (K64_FS_STAND | K64_FS_CROUCH))) continue;
    if (mv->meter_cost > f->meter) continue;
    if (mv->shot != 0xFF && shot_live(m, s)) continue;
    int tb = button_tick(&f->in, mv);
    if (tb < 0) continue;
    if (mv->motion && (mv->motion >= K64_FM_COUNT || !k64_fight_motion(&f->in, &k64_fight_motions[mv->motion], (u32)tb, 8))) continue;
    start_move(m, f, i);
    return true;
  }
  return false;
}

static void jump_anim(k64_fighter_t *f) {
  set_anim(f, f->jdir > 0 ? K64_FA_JUMP_F : f->jdir < 0 ? K64_FA_JUMP_B : K64_FA_JUMP, false);
}

// ---------------------------------------------------------------- fighter
static void fighter_tick(k64_fight_t *m, u32 s) {
  k64_fighter_t *f = &m->f[s], *o = &m->f[s ^ 1];
  const k64_fchar_t *c = f->ch;
  u32 w = k64_fight_in_at(&f->in, 0), d = w & 15;
  bool end = advance(m, f);
  if (f->tinv) f->tinv--;
  switch (f->state) {
  case K64_FST_IDLE: {
    f->combo = 0; f->juggle = 0; f->air_used = 0;
    if (o->x != f->x) f->face = o->x > f->x ? 1 : -1;
    f->crouch = d <= 3;
    if (try_moves(m, f, false)) break;
    if (m->cfg.side_ticks && ((w & ~k64_fight_in_at(&f->in, 1)) & K64_FB_SIDE)) {
      // 3D sidestep: the axis turns around the opponent while it lasts (side_tick)
      f->sdir = (w & K64_FB_SIDE_IN) ? 1 : -1;
      f->state = K64_FST_SIDESTEP; f->st = m->cfg.side_ticks; f->vx = 0; f->crouch = 0; f->seq++;
      if (f->n_side < 0xFFFF) f->n_side++;
      set_anim(f, f->sdir > 0 ? K64_FA_SIDE_IN : K64_FA_SIDE_OUT, true);
      ev_add(m, K64_FE_SIDESTEP, s, f->sdir > 0, 0, f->x >> 8, 0);
      break;
    }
    if (d >= 7) {
      f->jdir = d == 9 ? 1 : d == 7 ? -1 : 0;
      f->state = K64_FST_PREJUMP; f->st = c->prejump; f->vx = 0; f->seq++;
      set_anim(f, K64_FA_LAND, true);
    } else if (d <= 3) {
      f->vx = 0;
      set_anim(f, K64_FA_CROUCH, false);
    } else if (d == 6 || d == 4) {
      u32 pd = k64_fight_in_at(&f->in, 1) & 15;
      bool fw = d == 6;
      if (pd != d && k64_fight_motion(&f->in, &k64_fight_motions[fw ? K64_FM_DASH_F : K64_FM_DASH_B], 0, 0)) {
        f->state = K64_FST_DASH; f->st = fw ? c->dash_tf : c->dash_tb;
        f->vx = fw ? f->face * c->dash_f : -f->face * c->dash_b;
        set_anim(f, fw ? K64_FA_DASH_F : K64_FA_DASH_B, true);
        ev_add(m, K64_FE_DASH, s, fw, 0, f->x >> 8, 0);
      } else {
        f->vx = fw ? f->face * c->walk_f : -f->face * c->walk_b;
        set_anim(f, fw ? K64_FA_WALK_F : K64_FA_WALK_B, false);
      }
    } else {
      f->vx = 0;
      set_anim(f, K64_FA_IDLE, false);
    }
    break;
  }
  case K64_FST_DASH:
    if (!f->st || !--f->st) to_idle(f);
    break;
  case K64_FST_PREJUMP:
    if (!f->st || !--f->st) {
      f->vy = c->jump_vy; f->vx = f->face * f->jdir * c->jump_vx;
      f->state = K64_FST_AIR; f->st = 0;
      jump_anim(f);
      ev_add(m, K64_FE_JUMP, s, 0, 0, f->x >> 8, 0);
    }
    break;
  case K64_FST_AIR:
    f->st++;
    if (f->move >= 0) { if (end) jump_anim(f); }
    else if (!f->air_used) try_moves(m, f, false);
    if (f->move < 0) {
      // the jump frames follow the arc
      u32 total = (u32)(2 * c->jump_vy / (c->gravity ? c->gravity : 1)) + 1;
      u32 k = f->st * f->runn / total;
      f->fi = (u16)(k >= f->runn ? f->runn - 1 : k); f->ft = 0;
    }
    break;
  case K64_FST_LAND:
    if (!f->st || !--f->st) to_idle(f);
    break;
  case K64_FST_ATTACK: {
    bool air = airborne(f);
    if (f->move < 0) { to_idle(f); break; }
    f->vx = f->face * cur(f)->vx;
    if (end && !air) { to_idle(f); break; }
    if (f->contact && !air && f->moves[f->move].cancel && !(cur(f)->flags & K64_FFF_NOCANCEL)) try_moves(m, f, true);
    break;
  }
  case K64_FST_BLOCKSTUN:
  case K64_FST_HITSTUN:
    f->vx = 0;
    if (!f->stun || !--f->stun) { to_idle(f); f->tinv = 8; }
    break;
  case K64_FST_LAUNCH:
    break;
  case K64_FST_DOWN:
    f->vx = 0;
    if (!f->ko && (!f->st || !--f->st)) { f->state = K64_FST_WAKE; set_anim(f, K64_FA_WAKE, true); }
    break;
  case K64_FST_WAKE:
    if (end) { to_idle(f); f->tinv = 10; }
    break;
  case K64_FST_THROW:
    f->vx = 0;
    if (end) {
      if (o->state == K64_FST_THROWN) throw_release(m, f);
      to_idle(f);
    }
    break;
  case K64_FST_THROWN:
    f->x = o->x + o->face * o->ch->throw_x * K64_FIGHT_ONE; f->y = 0; f->vx = f->vy = f->kb = 0;
    f->face = (s8)-o->face;
    if (f->st < o->ch->tech_ticks && (w & (K64_FB_LP | K64_FB_LK)) == (K64_FB_LP | K64_FB_LK)
        && ((w & ~k64_fight_in_at(&f->in, 2)) & (K64_FB_LP | K64_FB_LK))) {
      // throw tech: both pushed apart
      f->state = K64_FST_BLOCKSTUN; f->stun = 14; f->kb = o->face * 900; f->kbhit = 0;
      set_anim(f, K64_FA_BLOCK_ST, true);
      o->state = K64_FST_BLOCKSTUN; o->stun = 14; o->kb = -o->face * 900; o->kbhit = 0;
      set_anim(o, K64_FA_BLOCK_ST, true);
      ev_add(m, K64_FE_TECH, s, 0, 0, (f->x + o->x) >> 9, 50);
    }
    f->st++;
    break;
  case K64_FST_SIDESTEP:
    f->vx = 0;
    if (!f->st || !--f->st) to_idle(f);
    break;
  case K64_FST_RINGOUT:
    break;
  default:
    f->vx = 0;
    break;
  }
  // physics
  if (f->state == K64_FST_RINGOUT) {
    // over the edge: falls to the floor outside the ring and stays there
    s32 floor = -(s32)m->cfg.ring_drop * K64_FIGHT_ONE;
    if (f->y > floor || f->vy > 0) {
      f->x += f->vx; f->y += f->vy; f->vy -= c->gravity;
      if (f->y <= floor && f->vy <= 0) {
        f->y = floor; f->vx = f->vy = 0;
        set_anim(f, K64_FA_DOWN, true);
        ev_add(m, K64_FE_KNOCKDOWN, s, 0, 0, f->x >> 8, floor >> 8);
      }
    }
  } else if (f->state != K64_FST_THROWN) {
    f->x += f->vx + f->kb;
    if (f->kb) {
      f->kb = f->kb * 7 / 8;
      if (f->kb > -24 && f->kb < 24) f->kb = 0;
    }
    if (airborne(f)) {
      f->y += f->vy; f->vy -= c->gravity;
      if (f->y <= 0) {
        f->y = 0; f->vy = 0;
        if (f->state == K64_FST_AIR || (f->state == K64_FST_ATTACK && f->fi + 1 >= f->runn)) {
          f->st = (u16)(c->land + (f->state == K64_FST_ATTACK ? 6 : 0));
          f->state = K64_FST_LAND; f->vx = 0;
          set_anim(f, K64_FA_LAND, true);
          ev_add(m, K64_FE_LAND, s, 0, 0, f->x >> 8, 0);
        } else if (f->state == K64_FST_LAUNCH) {
          f->state = K64_FST_DOWN; f->st = c->down_ticks; f->vx = 0; f->kb = 0;
          set_anim(f, K64_FA_DOWN, true);
          ev_add(m, K64_FE_KNOCKDOWN, s, 0, 0, f->x >> 8, 0);
        }
      }
    }
  }
}

// ---------------------------------------------------------------- hits
static bool overlap(const s32 a[4], const s32 b[4]) { return a[0] < b[2] && b[0] < a[2] && a[1] < b[3] && b[1] < a[3]; }

static bool hittable(const k64_fighter_t *v, const k64_fmove_t *mv) {
  if (v->ko || v->state == K64_FST_DOWN || v->state == K64_FST_WAKE || v->state == K64_FST_THROWN || v->state == K64_FST_WIN) return false;
  const k64_fframe_t *fr = cur(v);
  if (fr->flags & K64_FFF_INVUL) return false;
  if (v->state == K64_FST_LAUNCH && v->juggle + (mv->juggle ? mv->juggle : 1) > K64_FIGHT_JUGGLE) return false;
  if (mv->kind == K64_FK_THROW) {
    if (airborne(v) || v->tinv || (fr->flags & K64_FFF_NOTHROW)) return false;
    if (v->state != K64_FST_IDLE && v->state != K64_FST_DASH && v->state != K64_FST_LAND) return false;
  }
  return true;
}

// box against the victim's hurt boxes: contact point (centre of the overlap)
static bool hurt_test(const k64_fighter_t *v, const s32 hb[4], s32 *cx, s32 *cy) {
  const k64_fframe_t *fr = cur(v);
  for (u32 i = 0; i < fr->nhurt; i++) {
    s32 b[4];
    k64_fight_box(v, &v->boxes[fr->hurt + i], b);
    if (!overlap(hb, b)) continue;
    s32 x0 = hb[0] > b[0] ? hb[0] : b[0], x1 = hb[2] < b[2] ? hb[2] : b[2];
    s32 y0 = hb[1] > b[1] ? hb[1] : b[1], y1 = hb[3] < b[3] ? hb[3] : b[3];
    *cx = (x0 + x1) >> 1; *cy = (y0 + y1) >> 1;
    return true;
  }
  return false;
}

static bool strike_test(const k64_fighter_t *a, const k64_fighter_t *v, s32 *cx, s32 *cy) {
  if (a->move < 0 || a->hit_done) return false;
  const k64_fframe_t *fr = cur(a);
  if (!fr->nhit || !hittable(v, &a->moves[a->move])) return false;
  for (u32 i = 0; i < fr->nhit; i++) {
    s32 hb[4];
    k64_fight_box(a, &a->boxes[fr->hit + i], hb);
    if (hurt_test(v, hb, cx, cy)) return true;
  }
  return false;
}

static void add_meter(k64_fighter_t *f, int n) {
  int v = f->meter + n;
  f->meter = (s16)(v > f->ch->meter_max ? f->ch->meter_max : v);
}

static void take_damage(k64_fight_t *m, k64_fighter_t *v, int dmg, s32 cx, s32 cy) {
  v->health = (s16)(v->health - dmg);
  if (v->health <= 0) {
    v->health = 0;
    if (!v->ko) ev_add(m, K64_FE_KO, (u32)(v - m->f), 0, 0, cx, cy);
    v->ko = 1;
  }
}

static void launch(k64_fighter_t *v, const k64_fmove_t *mv, int dir, bool vair) {
  v->state = K64_FST_LAUNCH;
  v->vx = dir * (mv->launch_vx ? mv->launch_vx : 420);
  v->vy = mv->launch_vy ? mv->launch_vy : vair ? 1000 : 1100;
  v->kb = 0;
  v->juggle = (u8)(v->juggle + (mv->juggle ? mv->juggle : 1));
  if (v->y < 0) v->y = 0;
  set_anim(v, K64_FA_FALL, true);
}

static void apply_hit(k64_fight_t *m, u32 as, const k64_fmove_t *mv, s32 cx, s32 cy, int dir, bool shot) {
  k64_fighter_t *a = &m->f[as], *v = &m->f[as ^ 1];
  u32 vs = as ^ 1, d = k64_fight_in_at(&v->in, 0) & 15;
  bool vair = airborne(v) || v->state == K64_FST_LAUNCH;
  if (mv->kind == K64_FK_THROW && !shot) {
    a->state = K64_FST_THROW; a->contact = 1; a->hit_done = 1;
    v->state = K64_FST_THROWN; v->st = 0; v->vx = v->kb = 0;
    set_anim(v, K64_FA_THROWN, true);
    ev_add(m, K64_FE_THROW, vs, 0, 0, cx, cy);
    return;
  }
  bool cr = d <= 3;
  bool blk = !vair && ((v->state == K64_FST_IDLE && (d == 4 || d == 1)) || v->state == K64_FST_BLOCKSTUN);
  if ((mv->flags & K64_FMF_LOW) && !cr) blk = false;
  if ((mv->flags & K64_FMF_HIGH) && cr) blk = false;
  if (v->state == K64_FST_THROW && m->f[as].state == K64_FST_THROWN) to_idle(a);   // a projectile frees the thrown one
  if (!shot) { a->hit_done = 1; a->contact = blk ? 2 : 1; }
  if (blk) {
    v->state = K64_FST_BLOCKSTUN; v->stun = mv->blockstun; v->crouch = cr;
    v->vx = 0; v->kb = dir * mv->push_block; v->kbhit = !shot;
    set_anim(v, cr ? K64_FA_BLOCK_CR : K64_FA_BLOCK_ST, true);
    a->n_block++;
    add_meter(a, mv->meter_gain / 2); add_meter(v, mv->meter_gain / 4);
    m->hitstop = (u8)(mv->hitstop * 3 / 4);
    ev_add(m, K64_FE_BLOCK, vs, mv->chip, m->hitstop, cx, cy);
    if (mv->chip) take_damage(m, v, v->health > mv->chip ? mv->chip : v->health - 1, cx, cy);   // chip never kills
    return;
  }
  int dmg = (mv->damage * 4 * scale[v->combo > 9 ? 9 : v->combo]) >> 4;
  if (dmg < 1) dmg = 1;
  if (v->combo < 255) v->combo++;
  if (v->combo > a->max_combo) a->max_combo = v->combo;
  a->n_hit++;
  add_meter(a, mv->meter_gain); add_meter(v, mv->meter_gain / 2);
  m->hitstop = mv->hitstop;
  ev_add(m, K64_FE_HIT, vs, (u32)dmg / 4, mv->hitstop, cx, cy);
  take_damage(m, v, dmg, cx, cy);
  bool knock = (mv->flags & (K64_FMF_KNOCKDOWN | K64_FMF_LAUNCH)) || (!shot && (cur(a)->flags & K64_FFF_KNOCK));
  if (vair || knock || v->ko) launch(v, mv, dir, vair);
  else {
    v->state = K64_FST_HITSTUN; v->stun = mv->hitstun;
    v->vx = 0; v->kb = dir * mv->push_hit; v->kbhit = !shot;
    set_anim(v, v->crouch ? K64_FA_HIT_CR : K64_FA_HIT_ST, true);
  }
}

static void throw_release(k64_fight_t *m, k64_fighter_t *a) {
  u32 as = (u32)(a - m->f);
  k64_fighter_t *v = &m->f[as ^ 1];
  if (v->state != K64_FST_THROWN || a->move < 0) return;
  const k64_fmove_t *mv = &a->moves[a->move];
  int dmg = (mv->damage * 4 * scale[v->combo > 9 ? 9 : v->combo]) >> 4;
  if (v->combo < 255) v->combo++;
  a->n_throw++; a->n_hit++;
  add_meter(a, mv->meter_gain);
  m->hitstop = mv->hitstop;
  ev_add(m, K64_FE_HIT, as ^ 1, (u32)dmg / 4, mv->hitstop, v->x >> 8, 50);
  take_damage(m, v, dmg, v->x >> 8, 50);
  v->y = 0;
  launch(v, mv, a->face, false);
}

// ---------------------------------------------------------------- 3D axis
static u32 isqrt(u32 v) {
  u32 r = 0, b = 1u << 30;
  while (b > v) b >>= 2;
  for (; b; b >>= 2) {
    if (v >= r + b) { v -= r + b; r = (r >> 1) + b; }
    else r >>= 1;
  }
  return r;
}

void k64_fight_world(const k64_fight_t *m, s32 x, s32 *wx, s32 *wz) {
  *wx = (s32)(((s64)x * m->dx + (s64)m->lat * m->dz) >> 14);
  *wz = (s32)(((s64)x * m->dz - (s64)m->lat * m->dx) >> 14);
}

// half length of the line inside the ring (the line is kept off the rim)
static void ring_half(k64_fight_t *m) {
  if (!m->cfg.ring) { m->half = m->cfg.half; return; }
  s32 r = m->cfg.ring, mx = (r - 40) * K64_FIGHT_ONE;
  if (m->lat > mx) m->lat = mx;
  else if (m->lat < -mx) m->lat = -mx;
  s32 l = m->lat >> 8;
  m->half = (s16)isqrt((u32)(r * r - l * l));
}

// sidesteps: the stepper circles the opponent, so the axis turns around the opponent's position; every x
// is re-based to the new line (x = 0 stays its closest point to the ring centre). A strike / projectile
// of the opponent that is not a tracking move loses the distance stepped (`miss`).
static void side_tick(k64_fight_t *m) {
  for (u32 s = 0; s < 2; s++) {
    k64_fighter_t *f = &m->f[s], *o = &m->f[s ^ 1];
    if (f->state != K64_FST_SIDESTEP) continue;
    s32 v = f->sdir * (s32)m->cfg.side_speed * 16;    // 1/256 px per tick towards +P
    s32 d = f->x - o->x, ad = d < 0 ? -d : d;
    if (ad < 24 * K64_FIGHT_ONE) ad = 24 * K64_FIGHT_ONE;
    s32 k = (v << 14) / ad;                           // turn this tick, Q14 rad
    if (d < 0) k = -k;
    s64 px = (s64)o->x * m->dx + (s64)m->lat * m->dz;   // the pivot on the floor, Q14 * 1/256 px
    s64 pz = (s64)o->x * m->dz - (s64)m->lat * m->dx;
    s32 nx = m->dx + (s32)(((s64)m->dz * k) >> 14);      // D + k * P
    s32 nz = m->dz - (s32)(((s64)m->dx * k) >> 14);
    s32 len = (s32)isqrt((u32)(nx * nx + nz * nz));
    if (!len) continue;
    nx = nx * 16384 / len; nz = nz * 16384 / len;
    m->dx = (s16)nx; m->dz = (s16)nz;
    s32 xo = (s32)((px * nx + pz * nz) >> 28);
    m->lat = (s32)((px * nz - pz * nx) >> 28);
    s32 delta = xo - o->x;
    f->x += delta; o->x += delta;
    for (u32 i = 0; i < K64_FIGHT_SHOTS; i++) {
      k64_fshot_t *sh = &m->shot[i];
      if (!sh->on) continue;
      sh->x += delta;
      if (sh->owner != s) {
        s32 ms = sh->miss + v / 16;
        sh->miss = (s16)(ms > 32000 ? 32000 : ms < -32000 ? -32000 : ms);
      }
    }
    if (o->move >= 0 && !(o->moves[o->move].flags & K64_FMF_TRACK)) {
      s32 ms = o->miss + v / 16;
      o->miss = (s16)(ms > 32000 ? 32000 : ms < -32000 ? -32000 : ms);
    }
  }
}

// a strike that connects in line space misses when the victim stepped far enough off it
static bool evaded(k64_fight_t *m, u32 as, s32 cx, s32 cy) {
  k64_fighter_t *a = &m->f[as], *v = &m->f[as ^ 1];
  s32 ms = (a->miss < 0 ? -a->miss : a->miss) >> 4;
  if (!m->cfg.side_ticks || ms <= m->cfg.side_width) return false;
  if (!a->evaded) {
    a->evaded = 1;
    if (v->n_evade < 0xFFFF) v->n_evade++;
    ev_add(m, K64_FE_EVADE, as ^ 1, 0, 0, cx, cy);
  }
  return true;
}

static void shots_tick(k64_fight_t *m) {
  s32 lim = (m->half + 48) * K64_FIGHT_ONE;
  for (u32 i = 0; i < K64_FIGHT_SHOTS; i++) {
    k64_fshot_t *sh = &m->shot[i];
    if (!sh->on) continue;
    const k64_fshotdef_t *d = sh->def;
    sh->t++; sh->x += sh->vx;
    if (sh->cool) sh->cool--;
    sh->sprite = (u16)(d->sprite + (sh->t / (d->rate ? d->rate : 1)) % (d->nframes ? d->nframes : 1));
    s32 px = sh->x >> 8, py = sh->y >> 8;
    if (sh->t > (u32)d->life * 4 || sh->x > lim || sh->x < -lim) { sh->on = 0; continue; }
    s32 hb[4] = { px - d->hw, py - d->hh, px + d->hw, py + d->hh };
    // clash with a projectile of the other side
    for (u32 j = i + 1; j < K64_FIGHT_SHOTS; j++) {
      k64_fshot_t *o = &m->shot[j];
      if (!o->on || o->owner == sh->owner) continue;
      s32 ob[4] = { (o->x >> 8) - o->def->hw, (o->y >> 8) - o->def->hh, (o->x >> 8) + o->def->hw, (o->y >> 8) + o->def->hh };
      if (!overlap(hb, ob)) continue;
      sh->on = o->on = 0;
      ev_add(m, K64_FE_SHOT_END, sh->owner, 1, 0, (px + (o->x >> 8)) >> 1, py);
      break;
    }
    if (!sh->on || sh->cool) continue;
    k64_fighter_t *a = &m->f[sh->owner], *v = &m->f[sh->owner ^ 1];
    const k64_fmove_t *mv = &a->moves[sh->move];
    s32 cx, cy;
    if (!hittable(v, mv) || !hurt_test(v, hb, &cx, &cy)) continue;
    if (m->cfg.side_ticks && (sh->miss < 0 ? -sh->miss : sh->miss) >> 4 > m->cfg.side_width + d->hw) {
      if (!sh->evaded) {
        sh->evaded = 1;
        if (v->n_evade < 0xFFFF) v->n_evade++;
        ev_add(m, K64_FE_EVADE, sh->owner ^ 1u, 1, 0, cx, cy);
      }
      continue;
    }
    apply_hit(m, sh->owner, mv, cx, cy, sh->vx >= 0 ? 1 : -1, true);
    sh->cool = 8;
    if (!--sh->hits) { sh->on = 0; ev_add(m, K64_FE_SHOT_END, sh->owner, 0, 0, cx, cy); }
  }
}

// walls, push boxes, largest separation
static void resolve(k64_fight_t *m) {
  k64_fighter_t *a = &m->f[0], *b = &m->f[1];
  s32 lim = (m->half - 14) * K64_FIGHT_ONE;
  for (u32 pass = 0; pass < 2; pass++) {
    for (u32 s = 0; s < 2; s++) {
      k64_fighter_t *f = &m->f[s], *o = &m->f[s ^ 1];
      s32 over = f->x > lim ? f->x - lim : f->x < -lim ? f->x + lim : 0;
      if (!over || f->state == K64_FST_RINGOUT) continue;
      if (m->cfg.ring_out && f->state == K64_FST_LAUNCH && !f->ko && m->phase == K64_FP_FIGHT) {
        // launched over the edge: ring out (the round is lost as a knockout)
        f->state = K64_FST_RINGOUT; f->ko = 1; f->kb = 0;
        if ((over > 0) != (f->vx > 0) || !f->vx) f->vx = over > 0 ? 300 : -300;
        ev_add(m, K64_FE_RINGOUT, s, 0, 0, f->x >> 8, f->y >> 8);
        continue;
      }
      f->x -= over;
      // corner pushback: the wall takes the victim's pushback, the attacker slides back instead
      if (!pass && f->kbhit && f->kb && (f->state == K64_FST_HITSTUN || f->state == K64_FST_BLOCKSTUN) && !airborne(o)
          && o->state != K64_FST_THROWN) o->x -= over;
    }
    if (pass || a->state == K64_FST_RINGOUT || b->state == K64_FST_RINGOUT) break;
    s32 pa[1][4], pb[1][4];
    if (k64_fight_boxes(a, 2, pa, 1) && k64_fight_boxes(b, 2, pb, 1) && overlap(pa[0], pb[0])
        && a->state != K64_FST_THROWN && b->state != K64_FST_THROWN) {
      bool aleft = a->x < b->x || (a->x == b->x && a->face > 0);
      s32 pen = (aleft ? pa[0][2] - pb[0][0] : pb[0][2] - pa[0][0]) * K64_FIGHT_ONE;
      s32 h = pen / 2;
      if (h > 3 * K64_FIGHT_ONE) h = 3 * K64_FIGHT_ONE;   // soft: at most 3 px per tick each
      if (aleft) { a->x -= h; b->x += h; } else { a->x += h; b->x -= h; }
      // a fighter on the wall does not move: the other takes it all
      if (a->x > lim) { b->x -= a->x - lim; } else if (a->x < -lim) { b->x -= a->x + lim; }
      if (b->x > lim) { a->x -= b->x - lim; } else if (b->x < -lim) { a->x -= b->x + lim; }
    }
    s32 sep = a->x - b->x, mx = m->cfg.maxsep * K64_FIGHT_ONE;
    if (sep > mx) { a->x -= (sep - mx) / 2; b->x += (sep - mx) / 2; }
    else if (sep < -mx) { a->x += (-sep - mx) / 2; b->x -= (-sep - mx) / 2; }
  }
}

// ---------------------------------------------------------------- match
bool k64_fight_char_ok(const void *blob, u32 size) {
  const k64_fchar_t *c = (const k64_fchar_t *)blob;
  if (size < K64_FIGHT_CHAR_SIZE || c->magic != K64_FIGHT_MAGIC || c->version != 1) return false;
  if (c->nanims < K64_FA_BASE || !c->nframes) return false;
  if (c->o_moves + c->nmoves * K64_FIGHT_MOVE_SIZE > size || c->o_frames + c->nframes * K64_FIGHT_FRAME_SIZE > size) return false;
  if (c->o_boxes + c->nboxes * 8u > size || c->o_shots + c->nshots * K64_FIGHT_SHOT_SIZE > size || c->o_anims + c->nanims * 4u > size) return false;
  return true;
}

static void reset_round(k64_fight_t *m) {
  for (u32 s = 0; s < 2; s++) {
    k64_fighter_t *f = &m->f[s];
    f->x = (s ? m->cfg.start : -m->cfg.start) * K64_FIGHT_ONE;
    f->y = f->vx = f->vy = f->kb = 0;
    f->face = s ? -1 : 1;
    f->health = f->trail = (s16)f->ch->health;
    f->stun = f->st = 0;
    f->hit_done = f->contact = f->air_used = f->juggle = f->combo = f->tinv = f->ko = f->kbhit = f->crouch = 0;
    for (u32 i = 0; i < LEN; i++) f->in.buf[i] = 5;
    f->in.head = 0; f->in.fresh = 0;
    f->move = 0;   // forces the idle run
    to_idle(f);
    f->sprite = cur(f)->sprite; f->ox = cur(f)->ox; f->oy = cur(f)->oy;
  }
  for (u32 i = 0; i < K64_FIGHT_SHOTS; i++) m->shot[i].on = 0;
  m->dx = 16384; m->dz = 0; m->lat = 0;
  ring_half(m);
  m->timer = (s32)m->cfg.round_secs * m->cfg.count_ticks;
  m->hitstop = 0;
}

static void set_phase(k64_fight_t *m, u32 p) {
  m->phase = (u8)p; m->pt = 0;
  ev_add(m, K64_FE_PHASE, 0, p, 0, 0, 0);
}

void k64_fight_init(k64_fight_t *m, const void *char0, const void *char1, const k64_fight_cfg_t *cfg) {
  u8 *z = (u8 *)m;
  for (u32 i = 0; i < sizeof *m; i++) z[i] = 0;
  if (cfg) m->cfg = *cfg;
  if (!m->cfg.half) m->cfg.half = 240;
  if (!m->cfg.maxsep) m->cfg.maxsep = 260;
  if (!m->cfg.start) m->cfg.start = 60;
  if (!m->cfg.round_secs) m->cfg.round_secs = 99;
  if (!m->cfg.count_ticks) m->cfg.count_ticks = 60;
  if (!m->cfg.rounds) m->cfg.rounds = 2;
  if (!m->cfg.intro_ticks) m->cfg.intro_ticks = 90;
  if (!m->cfg.ko_ticks) m->cfg.ko_ticks = 200;
  if (m->cfg.side_ticks) {
    if (!m->cfg.side_speed) m->cfg.side_speed = 36;
    if (!m->cfg.side_width) m->cfg.side_width = 12;
  }
  if (m->cfg.ring_out && !m->cfg.ring_drop) m->cfg.ring_drop = 40;
  for (u32 s = 0; s < 2; s++) {
    k64_fighter_t *f = &m->f[s];
    const u8 *b = (const u8 *)(s ? char1 : char0);
    f->ch = (const k64_fchar_t *)b;
    f->moves = (const k64_fmove_t *)(b + f->ch->o_moves);
    f->frames = (const k64_fframe_t *)(b + f->ch->o_frames);
    f->boxes = (const k64_fbox_t *)(b + f->ch->o_boxes);
    f->shots = (const k64_fshotdef_t *)(b + f->ch->o_shots);
    f->anims = (const k64_fanim_t *)(b + f->ch->o_anims);
  }
  m->round = 1; m->winner = -1;
  reset_round(m);
  set_phase(m, K64_FP_INTRO);
}

u32 k64_fight_clock(const k64_fight_t *m) {
  return m->timer <= 0 ? 0 : (u32)(m->timer + m->cfg.count_ticks - 1) / m->cfg.count_ticks;
}

void k64_fight_tick(k64_fight_t *m, u32 in0, u32 in1) {
  bool live = m->phase == K64_FP_FIGHT;
  m->nev = 0; m->tick++;
  if (m->pt < 0xFFFF) m->pt++;
  k64_fight_in_push(&m->f[0].in, live ? in0 : 0, m->f[0].face);
  k64_fight_in_push(&m->f[1].in, live ? in1 : 0, m->f[1].face);
  if (m->hitstop) { m->hitstop--; return; }
  if (m->phase == K64_FP_KO && m->pt < 50 && (m->pt & 1)) return;   // the knockout plays at half speed

  fighter_tick(m, 0);
  fighter_tick(m, 1);
  if (m->cfg.side_ticks) side_tick(m);
  if (m->cfg.ring) ring_half(m);
  resolve(m);
  shots_tick(m);
  // strikes: both tested before either applies (trades)
  s32 cx[2], cy[2];
  bool h0 = strike_test(&m->f[0], &m->f[1], &cx[0], &cy[0]) && !evaded(m, 0, cx[0], cy[0]);
  bool h1 = strike_test(&m->f[1], &m->f[0], &cx[1], &cy[1]) && !evaded(m, 1, cx[1], cy[1]);
  if (h0 && h1) {   // a strike beats a throw
    bool t0 = m->f[0].moves[m->f[0].move].kind == K64_FK_THROW, t1 = m->f[1].moves[m->f[1].move].kind == K64_FK_THROW;
    if (t0) h0 = false;
    if (t1 && !t0) h1 = false;
  }
  const k64_fmove_t *mv0 = h0 ? &m->f[0].moves[m->f[0].move] : 0, *mv1 = h1 ? &m->f[1].moves[m->f[1].move] : 0;
  int dir0 = m->f[1].x != m->f[0].x ? (m->f[1].x > m->f[0].x ? 1 : -1) : m->f[0].face;
  if (h0) apply_hit(m, 0, mv0, cx[0], cy[0], dir0, false);
  if (h1) apply_hit(m, 1, mv1, cx[1], cy[1], -dir0, false);

  for (u32 s = 0; s < 2; s++) {
    k64_fighter_t *f = &m->f[s];
    const k64_fframe_t *fr = cur(f);
    f->sprite = fr->sprite; f->ox = fr->ox; f->oy = fr->oy;
    if (f->trail > f->health && f->state != K64_FST_HITSTUN && f->state != K64_FST_LAUNCH && f->state != K64_FST_THROWN)
      f->trail = (s16)(f->trail - 6 < f->health ? f->health : f->trail - 6);
  }

  if (m->phase == K64_FP_INTRO) {
    if (m->pt >= m->cfg.intro_ticks) set_phase(m, K64_FP_FIGHT);
  } else if (m->phase == K64_FP_FIGHT) {
    m->timer--;
    bool k0 = m->f[0].ko, k1 = m->f[1].ko;
    if (k0 || k1) {
      m->winner = (s8)(k0 && k1 ? -1 : k0 ? 1 : 0);
      set_phase(m, K64_FP_KO);
    } else if (m->timer <= 0) {
      m->winner = (s8)(m->f[0].health == m->f[1].health ? -1 : m->f[0].health > m->f[1].health ? 0 : 1);
      set_phase(m, K64_FP_TIMEUP);
    }
    if (m->phase != K64_FP_FIGHT) {
      if (m->winner != 1) m->f[0].wins++;
      if (m->winner != 0) m->f[1].wins++;
    }
  } else if (m->phase == K64_FP_KO || m->phase == K64_FP_TIMEUP) {
    if (m->winner >= 0 && m->pt >= 70) {
      k64_fighter_t *wf = &m->f[m->winner];
      if (wf->state == K64_FST_IDLE) { wf->state = K64_FST_WIN; wf->vx = 0; set_anim(wf, K64_FA_WIN, true); }
    }
    if (m->pt >= m->cfg.ko_ticks) {
      if (m->f[0].wins >= m->cfg.rounds || m->f[1].wins >= m->cfg.rounds) set_phase(m, K64_FP_OVER);
      else { m->round++; reset_round(m); set_phase(m, K64_FP_INTRO); }
    }
  }
}

// ---------------------------------------------------------------- CPU opponent
static u32 rnd(k64_fai_t *ai) {
  u32 x = ai->rng;
  x ^= x << 13; x ^= x >> 17; x ^= x << 5;
  return ai->rng = x;
}
static bool chance(k64_fai_t *ai, u32 pct) { return (rnd(ai) >> 8) % 100 < pct; }

static u32 rel2abs(u32 w, int face) {
  u32 d = (w & 15) - 1, col = d % 3, row = d / 3, out = w & (K64_FB_ALL | K64_FB_SIDE);
  if ((w & 15) == 0) return out;
  if (col == 2) out |= face > 0 ? K64_FI_RIGHT : K64_FI_LEFT;
  if (col == 0) out |= face > 0 ? K64_FI_LEFT : K64_FI_RIGHT;
  if (row == 2) out |= K64_FI_UP;
  if (row == 0) out |= K64_FI_DOWN;
  return out;
}

static void q_clear(k64_fai_t *ai) { ai->qn = ai->qi = ai->qt = 0; }
static void q_add(k64_fai_t *ai, u32 dir, u32 btn, u32 len) {
  if (ai->qn >= 16 || !len) return;
  ai->qdir[ai->qn] = (u8)dir; ai->qbtn[ai->qn] = (u16)btn; ai->qlen[ai->qn] = (u8)(len > 255 ? 255 : len);
  ai->qn++;
}

static u32 pick_button(k64_fai_t *ai, const k64_fmove_t *mv) {
  if (mv->flags & K64_FMF_ALLBTN) return mv->buttons;
  u32 bits[6], n = 0;
  for (u32 b = K64_FB_LP; b <= K64_FB_HK; b <<= 1)
    if (mv->buttons & b) bits[n++] = b;
  return n ? bits[rnd(ai) % n] : 0;
}

// queues the inputs of a move (motion + button)
static void q_move(k64_fai_t *ai, const k64_fighter_t *f, u32 mi) {
  const k64_fmove_t *mv = &f->moves[mi];
  u32 btn = pick_button(ai, mv);
  u32 base = (mv->stance & K64_FS_STAND) || (mv->stance & K64_FS_AIR) ? 5 : 2;
  q_clear(ai);
  if (mv->motion && mv->motion < K64_FM_COUNT) {
    const k64_fmotion_t *mo = &k64_fight_motions[mv->motion];
    for (u32 s = 0; s < mo->n; s++)
      q_add(ai, mo->seq[s], s + 1 == mo->n ? btn : 0, s == 0 && mo->charge ? mo->charge + 4u : 2);
  } else {
    q_add(ai, base, 0, 1);
    q_add(ai, base, btn, 2);
  }
  q_add(ai, base == 2 ? 2 : 5, 0, 1);
}

static u32 move_elapsed(const k64_fighter_t *f) {
  u32 t = f->ft;
  for (u32 i = 0; i < f->fi; i++) t += f->frames[f->run0 + i].dur;
  return t;
}

// a ground move that reaches `dist`, starts within `maxstart` ticks; best = most damage, else a random one
static int pick_move(k64_fai_t *ai, const k64_fight_t *m, u32 side, s32 dist, u32 maxstart, bool best, u32 kinds) {
  const k64_fighter_t *f = &m->f[side];
  int pick = -1; u32 top = 0;
  for (u32 i = 0; i < f->ch->nmoves; i++) {
    const k64_fmove_t *mv = &f->moves[i];
    if (!((kinds >> mv->kind) & 1) || !(mv->stance & (K64_FS_STAND | K64_FS_CROUCH))) continue;
    if (mv->meter_cost > f->meter || mv->startup > maxstart) continue;
    if (mv->shot != 0xFF && (shot_live(m, side) || dist < 60)) continue;
    if (mv->range + 10 < dist) continue;
    u32 sc = 1 + (best ? mv->damage * 4u + (rnd(ai) & 15) : (rnd(ai) & 63) + (mv->kind != K64_FK_NORMAL ? 6u * ai->level : 0));
    if ((mv->flags & K64_FMF_TRACK) && m->f[side ^ 1].state == K64_FST_SIDESTEP) sc += 1000;   // catches a sidestep
    if (sc > top) { top = sc; pick = (int)i; }
  }
  return pick;
}

static int find_move(const k64_fight_t *m, u32 side, u32 kind, u32 flag, bool shot, u32 stance) {
  const k64_fighter_t *f = &m->f[side];
  for (u32 i = 0; i < f->ch->nmoves; i++) {
    const k64_fmove_t *mv = &f->moves[i];
    if (mv->kind != kind || (flag && !(mv->flags & flag)) || (shot != (mv->shot != 0xFF)) || !(mv->stance & stance)) continue;
    if (mv->meter_cost > f->meter || (shot && shot_live(m, side))) continue;
    return (int)i;
  }
  return -1;
}

void k64_fight_ai_init(k64_fai_t *ai, u32 level, u32 seed) {
  u8 *z = (u8 *)ai;
  for (u32 i = 0; i < sizeof *ai; i++) z[i] = 0;
  ai->level = (u8)(level > 3 ? 3 : level);
  ai->rng = seed * 2654435761u + 0x9E3779B9u;
  if (!ai->rng) ai->rng = 1;
  ai->hold = 5;
}

u32 k64_fight_ai(const k64_fight_t *m, u32 side, k64_fai_t *ai) {
  static const u8 P_BLOCK[4] = { 20, 45, 70, 90 }, P_AA[4] = { 5, 20, 45, 70 }, P_PUN[4] = { 15, 40, 65, 90 };
  static const u8 P_CONF[4] = { 0, 25, 55, 85 }, IDLE[4] = { 22, 14, 8, 3 }, P_SIDE[4] = { 10, 22, 34, 46 };
  const k64_fighter_t *me = &m->f[side], *op = &m->f[side ^ 1];
  u32 lv = ai->level;
  int mi;
  if (m->phase != K64_FP_FIGHT) { q_clear(ai); ai->hold_t = 0; return 0; }
  if (ai->qi < ai->qn) {
  play:
    if (me->state == K64_FST_HITSTUN || me->state == K64_FST_LAUNCH || me->state == K64_FST_BLOCKSTUN || me->state == K64_FST_THROWN
        || me->state == K64_FST_DOWN) {
      q_clear(ai);
      return 0;
    }
    u32 w = ai->qdir[ai->qi] | ai->qbtn[ai->qi];
    if (++ai->qt >= ai->qlen[ai->qi]) { ai->qi++; ai->qt = 0; }
    if (ai->qi >= ai->qn) { ai->hold = 5; ai->hold_t = (u8)(IDLE[lv] + (rnd(ai) & 7)); }
    return rel2abs(w, me->face);
  }
  s32 dist = (op->x > me->x ? op->x - me->x : me->x - op->x) >> 8;
  bool free = me->state == K64_FST_IDLE;
  const k64_fmove_t *om = op->move >= 0 ? &op->moves[op->move] : 0;
  bool opair = airborne(op);

  // hit confirm: cancel the normal that connected into a special / super
  if (me->state == K64_FST_ATTACK && me->contact && me->move >= 0 && ai->confirmed != (u8)(me->seq + 1)) {
    const k64_fmove_t *mv = &me->moves[me->move];
    ai->confirmed = (u8)(me->seq + 1);
    if ((mv->cancel & 6) && chance(ai, P_CONF[lv])) {
      mi = -1;
      if (me->contact == 1 && (mv->cancel & 4)) mi = pick_move(ai, m, side, dist, 99, true, 1u << K64_FK_SUPER);
      if (mi < 0 && (mv->cancel & 2)) mi = pick_move(ai, m, side, dist, 99, true, 1u << K64_FK_SPECIAL);
      if (mi >= 0) { q_move(ai, me, (u32)mi); goto play; }
    }
  }
  // threats: a move that can reach, a jump-in, a projectile close by
  bool shot_near = false;
  for (u32 i = 0; i < K64_FIGHT_SHOTS; i++) {
    const k64_fshot_t *sh = &m->shot[i];
    if (!sh->on || sh->owner == side) continue;
    s32 dx = (sh->x - me->x) >> 8;
    if ((dx > 0) != (sh->vx > 0) && dx > -80 && dx < 80) shot_near = true;
  }
  bool threat = shot_near || (om && !op->hit_done && (op->state == K64_FST_ATTACK || op->state == K64_FST_AIR) && dist < om->range + 34)
                || (op->state == K64_FST_AIR && dist < 90);
  if (threat && (free || me->state == K64_FST_BLOCKSTUN)) {
    u8 id = (u8)(shot_near && !om ? 0xFF : op->seq + 1);
    if (ai->seen != id) {
      ai->seen = id;
      ai->blocking = chance(ai, P_BLOCK[lv]);
      if (m->cfg.side_ticks && free && !opair) {
        // 3D: step off a linear strike that is still starting up, or off a projectile
        bool lin = om && op->state == K64_FST_ATTACK && !(om->flags & K64_FMF_TRACK) && om->shot == 0xFF
                   && move_elapsed(op) + 5 <= om->startup;
        if ((lin || (shot_near && !om)) && chance(ai, P_SIDE[lv])) {
          q_clear(ai);
          q_add(ai, 5, rnd(ai) & 256 ? K64_FB_SIDE_IN : K64_FB_SIDE_OUT, 2);
          q_add(ai, 5, 0, 1);
          goto play;
        }
      }
      if (opair && free && dist < 80 && chance(ai, P_AA[lv]) && (mi = find_move(m, side, K64_FK_SPECIAL, K64_FMF_ANTIAIR, false, K64_FS_STAND)) >= 0) {
        q_move(ai, me, (u32)mi);
        goto play;
      }
    }
    if (ai->blocking || me->state == K64_FST_BLOCKSTUN) {
      u32 d = 1;
      if (shot_near || opair || (om && (om->flags & K64_FMF_HIGH)) || lv == 0) d = 4;
      if (om && (om->flags & K64_FMF_LOW) && lv > 0) d = 1;
      return rel2abs(d, me->face);
    }
  }
  if (!free) return 0;
  // punish a move that missed or was blocked
  if (om && op->state == K64_FST_ATTACK && op->contact != 1 && ai->punished != (u8)(op->seq + 1)) {
    u32 el = move_elapsed(op), act = om->startup + om->active;
    if (el >= act) {
      ai->punished = (u8)(op->seq + 1);
      u32 left = act + om->recovery > el ? act + om->recovery - el : 0;
      if (chance(ai, P_PUN[lv]) && (mi = pick_move(ai, m, side, dist, left + 2, true, 7)) >= 0) {
        q_move(ai, me, (u32)mi);
        goto play;
      }
    }
  }
  if (ai->hold_t) { ai->hold_t--; return rel2abs(ai->hold, me->face); }

  // 3D: now and then circle the opponent
  if (m->cfg.side_ticks && dist < 170 && !opair && chance(ai, 5 + 2 * lv)) {
    q_clear(ai);
    q_add(ai, 5, rnd(ai) & 256 ? K64_FB_SIDE_IN : K64_FB_SIDE_OUT, 2);
    q_add(ai, 5, 0, 1);
    goto play;
  }
  // decide by distance
  u32 r = (rnd(ai) >> 8) % 100;
  int shot = find_move(m, side, K64_FK_SPECIAL, 0, true, K64_FS_STAND);
  ai->hold = 5; ai->hold_t = (u8)(IDLE[lv] + (rnd(ai) & 7));
  if (dist > 150) {
    if (r < 15 + 10 * lv && shot >= 0) { q_move(ai, me, (u32)shot); goto play; }
    else if (r < 62) { ai->hold = 6; ai->hold_t = (u8)(18 + (rnd(ai) & 15)); }
    else if (r < 74 + 4 * lv) { q_clear(ai); q_add(ai, 6, 0, 2); q_add(ai, 5, 0, 2); q_add(ai, 6, 0, 2); goto play; }
    else if (r < 86) { ai->hold = 9; ai->hold_t = 3; }
  } else if (dist > 72) {
    if (r < 10 + 8 * lv && shot >= 0) { q_move(ai, me, (u32)shot); goto play; }
    else if (r < 42) { ai->hold = 6; ai->hold_t = (u8)(8 + (rnd(ai) & 7)); }
    else if (r < 58 + 4 * lv) {
      if ((mi = pick_move(ai, m, side, dist, 99, false, 3)) >= 0) { q_move(ai, me, (u32)mi); goto play; }
      ai->hold = 6; ai->hold_t = 8;
    } else if (r < 74) {
      // jump in with an air normal
      mi = find_move(m, side, K64_FK_NORMAL, 0, false, K64_FS_AIR);
      u32 airt = (u32)(2 * me->ch->jump_vy / (me->ch->gravity ? me->ch->gravity : 1));
      q_clear(ai);
      q_add(ai, 9, 0, me->ch->prejump + 2u);
      if (mi >= 0) { q_add(ai, 5, 0, airt * 5 / 9); q_add(ai, 5, pick_button(ai, &me->moves[mi]), 2); }
      goto play;
    } else if (r < 84) { ai->hold = 4; ai->hold_t = (u8)(8 + (rnd(ai) & 7)); }
    else if (r < 92) { q_clear(ai); q_add(ai, 6, 0, 2); q_add(ai, 5, 0, 2); q_add(ai, 6, 0, 2); goto play; }
  } else {
    int thr = find_move(m, side, K64_FK_THROW, 0, false, K64_FS_STAND);
    if (r < 10 + 4 * lv && thr >= 0 && me->moves[thr].range + 10 >= dist && !opair) { q_move(ai, me, (u32)thr); goto play; }
    else if (r < 62 + 6 * lv) {
      if ((mi = pick_move(ai, m, side, dist, 99, false, me->meter >= me->ch->meter_max && lv > 0 ? 7 : 3)) >= 0) { q_move(ai, me, (u32)mi); goto play; }
      ai->hold = 6; ai->hold_t = 5;
    } else if (r < 84) { ai->hold = (u16)(r & 1 ? 4 : 1); ai->hold_t = (u8)(10 + (rnd(ai) & 15)); }
    else if (r < 92) { ai->hold = (u16)(r & 1 ? 7 : 8); ai->hold_t = 3; }
  }
  return rel2abs(ai->hold, me->face);
}
