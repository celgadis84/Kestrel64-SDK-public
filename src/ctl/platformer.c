// kestrel64-sdk — platformer character controller (k64/ctl/platformer.h).
// Jump from height + time to apex (the projectile formulas: g = 2h/t^2, v0 = 2h/t), heavier fall,
// cut on release, coyote / buffer timers; the state machine is the controller's, the collision the
// kits'. Own code.
#include <k64/k64.h>
#include <k64/ctl/platformer.h>

void k64_plat_params_2d(k64_plat_params_t *p) {
  *p = (k64_plat_params_t){
    .run_speed = 110.f, .run_accel = 900.f, .run_decel = 1100.f, .turn_accel = 1600.f,
    .air_accel = 600.f, .air_decel = 300.f,
    .jump_height = 52.f, .jump_time = 0.36f, .fall_mul = 1.6f, .cut_mul = 0.45f, .max_fall = 420.f,
    .coyote = 0.1f, .buffer = 0.12f, .air_jumps = 0,
    .wall_slide = 60.f, .wall_jump_speed = 130.f, .wall_jump_mul = 0.9f, .wall_lock = 0.18f,
    .ledge_reach = 6.f, .climb_speed = 70.f, .crouch_mul = 0.5f, .crouch_speed_mul = 0.45f,
  };
}

void k64_plat_params_3d(k64_plat_params_t *p) {
  *p = (k64_plat_params_t){
    .run_speed = 6.f, .run_accel = 40.f, .run_decel = 50.f, .turn_accel = 70.f,
    .air_accel = 20.f, .air_decel = 8.f,
    .jump_height = 2.2f, .jump_time = 0.4f, .fall_mul = 1.5f, .cut_mul = 0.45f, .max_fall = 25.f,
    .coyote = 0.1f, .buffer = 0.12f, .air_jumps = 0,
    .wall_slide = 3.f, .wall_jump_speed = 6.f, .wall_jump_mul = 0.9f, .wall_lock = 0.2f,
    .ledge_reach = 0.35f, .climb_speed = 3.f, .crouch_mul = 0.55f, .crouch_speed_mul = 0.4f,
  };
}

void k64_plat_init(k64_plat_t *c, const k64_plat_params_t *p) {
  __builtin_memset(c, 0, sizeof *c);
  c->p = p;
  c->state = K64_PLAT_AIR;
  c->facing = 1;
}

float k64_plat_gravity(const k64_plat_params_t *p) { return 2.f * p->jump_height / (p->jump_time * p->jump_time); }
float k64_plat_jump_speed(const k64_plat_params_t *p) { return 2.f * p->jump_height / p->jump_time; }

float k64_plat_height(const k64_plat_t *c, float h) { return c->crouch ? h * c->p->crouch_mul : h; }

// Moves (vx, vz) toward (tx, tz) by at most step.
static void approach(float *vx, float *vz, float tx, float tz, float step) {
  float dx = tx - *vx, dz = tz - *vz, l2 = dx * dx + dz * dz;
  if (l2 <= step * step) { *vx = tx; *vz = tz; return; }
  float s = step * k64_rsqrtf(l2);
  *vx += dx * s;
  *vz += dz * s;
}

static void launch(k64_plat_t *c, float vy, u16 ev) {
  c->vel.y = vy;
  c->state = K64_PLAT_AIR;
  c->buffer_t = c->coyote_t = c->wall_t = 0.f;
  c->rising = true;
  c->events |= ev;
}

k64_vec3_t k64_plat_step(k64_plat_t *c, const k64_plat_input_t *in, float dt) {
  const k64_plat_params_t *p = c->p;
  float v0 = k64_plat_jump_speed(p), mx = in->move_x, mz = in->move_z;
  c->events = 0;
  if (c->state == K64_PLAT_GROUND) {
    c->coyote_t = p->coyote;
    c->air_left = p->air_jumps;
  } else {
    c->coyote_t -= dt;
  }
  c->buffer_t = in->jump ? p->buffer + 1e-4f : c->buffer_t - dt;
  c->lock_t -= dt;
  c->regrab_t -= dt;
  c->wall_t -= dt;
  if (mx > 0.3f) c->facing = 1;
  else if (mx < -0.3f) c->facing = -1;

  // ladders: enter by pushing up (or down from the air), leave by jumping or walking out
  if (p->climb_speed > 0.f && in->ladder && c->state != K64_PLAT_LADDER && c->state != K64_PLAT_LEDGE &&
      (in->up || (in->down && c->state != K64_PLAT_GROUND))) {
    c->state = K64_PLAT_LADDER;
    c->rising = false;
    c->crouch = false;
  }
  if (c->state == K64_PLAT_LADDER) {
    if (!in->ladder) {
      c->state = K64_PLAT_AIR;
      if (c->vel.y > 0.f) c->vel.y = 0.f;   // off the top: no fling
    } else if (c->buffer_t > 0.f) {
      c->vel.x = mx * p->run_speed;
      c->vel.z = mz * p->run_speed;
      launch(c, v0 * 0.75f, K64_PLAT_EV_JUMP);
      return k64_vec3_scale(c->vel, dt);
    } else {
      float s = p->climb_speed;
      c->vel = (k64_vec3_t){ mx * s * 0.5f, ((in->up ? 1.f : 0.f) - (in->down ? 1.f : 0.f)) * s, mz * s * 0.5f };
      return k64_vec3_scale(c->vel, dt);
    }
  }

  // hanging: jump up, down lets go, up climbs (the adapter places the body on top)
  if (c->state == K64_PLAT_LEDGE) {
    c->vel = (k64_vec3_t){ 0.f, 0.f, 0.f };
    if (c->buffer_t > 0.f) {
      launch(c, v0, K64_PLAT_EV_JUMP);
      c->regrab_t = 0.3f;
      return k64_vec3_scale(c->vel, dt);
    }
    if (in->down) {
      c->state = K64_PLAT_AIR;
      c->regrab_t = 0.4f;
    } else if (in->up) {
      c->events |= K64_PLAT_EV_CLIMB;
    }
    return c->vel;
  }

  if (c->state == K64_PLAT_GROUND && in->down && p->crouch_mul > 0.f) c->crouch = true;

  // horizontal: accelerate toward the stick, brake harder when turning
  bool air = c->state != K64_PLAT_GROUND, has = mx * mx + mz * mz > 1e-4f;
  float spd = p->run_speed * (c->crouch ? p->crouch_speed_mul : 1.f);
  float tx = mx * spd, tz = mz * spd, a;
  if (!has) a = air ? p->air_decel : p->run_decel;
  else if (c->vel.x * tx + c->vel.z * tz < 0.f) a = air ? p->air_accel : p->turn_accel;
  else a = air ? p->air_accel : p->run_accel;
  if (c->lock_t > 0.f && p->wall_lock > 0.f) a *= 1.f - c->lock_t / p->wall_lock;
  approach(&c->vel.x, &c->vel.z, tx, tz, a * dt);

  // jumps: floor (or just left it), wall, air
  if (c->buffer_t > 0.f) {
    if (c->state == K64_PLAT_GROUND || c->coyote_t > 0.f) {
      launch(c, v0, K64_PLAT_EV_JUMP);
    } else if (p->wall_jump_speed > 0.f && (c->state == K64_PLAT_WALL || c->wall_t > 0.f)) {
      c->vel.x = c->wall_n.x * p->wall_jump_speed;
      c->vel.z = c->wall_n.z * p->wall_jump_speed;
      c->lock_t = p->wall_lock;
      if (c->wall_n.x > 0.1f) c->facing = 1;
      else if (c->wall_n.x < -0.1f) c->facing = -1;
      launch(c, v0 * p->wall_jump_mul, K64_PLAT_EV_WALL_JUMP);
    } else if (c->air_left) {
      c->air_left--;
      launch(c, v0, K64_PLAT_EV_AIR_JUMP);
    }
  }

  // vertical: cut the rise on release, heavier fall, terminal speed, wall slide
  if (c->rising && !in->jump_held && c->vel.y > 0.f) {
    c->vel.y *= p->cut_mul;
    c->rising = false;
  }
  if (c->vel.y <= 0.f) c->rising = false;
  float vy0 = c->vel.y;
  c->vel.y -= k64_plat_gravity(p) * (c->vel.y > 0.f ? 1.f : p->fall_mul) * dt;
  if (c->vel.y < -p->max_fall) c->vel.y = -p->max_fall;
  if (c->state == K64_PLAT_WALL && c->vel.y < -p->wall_slide) c->vel.y = -p->wall_slide;
  // trapezoid on y (exact under constant gravity: the apex is jump_height, not a step short)
  return (k64_vec3_t){ c->vel.x * dt, (vy0 + c->vel.y) * 0.5f * dt, c->vel.z * dt };
}

void k64_plat_contact(k64_plat_t *c, const k64_plat_input_t *in, const k64_plat_contact_t *k) {
  const k64_plat_params_t *p = c->p;
  if (c->state == K64_PLAT_LEDGE) return;
  if (c->state == K64_PLAT_LADDER) {
    if (k->ground && in->down) {               // climbed down onto a floor
      c->state = K64_PLAT_GROUND;
      c->vel.y = 0.f;
    }
    return;
  }
  bool was_ground = c->state == K64_PLAT_GROUND;
  if (k->ceiling && c->vel.y > 0.f) {
    c->vel.y = 0.f;
    c->rising = false;
    c->events |= K64_PLAT_EV_BONK;
  }
  if (k->ground && c->vel.y <= 0.f) {
    c->vel.y = 0.f;
    c->state = K64_PLAT_GROUND;
    c->rising = false;
    if (!was_ground) c->events |= K64_PLAT_EV_LAND;
  } else if (was_ground) {
    c->state = K64_PLAT_AIR;                   // walked off an edge (coyote time runs)
  }
  if (k->wall) {
    c->wall_n = k->wall_n;
    float into = c->vel.x * k->wall_n.x + c->vel.z * k->wall_n.z;
    if (into < 0.f) {
      c->vel.x -= k->wall_n.x * into;
      c->vel.z -= k->wall_n.z * into;
    }
  }
  if (c->state != K64_PLAT_GROUND) {
    float push = in->move_x * c->wall_n.x + in->move_z * c->wall_n.z;
    if (k->wall) c->wall_t = p->coyote > 0.05f ? p->coyote : 0.05f;
    c->state = k->wall && p->wall_slide > 0.f && c->vel.y <= 0.f && push < -0.3f ? K64_PLAT_WALL : K64_PLAT_AIR;
  }
}

// ---- tilemap adapter (y down) ---------------------------------------------------------------------

static s32 floor_i(float v) {
  s32 i = (s32)v;
  return v < (float)i ? i - 1 : i;
}

// True when the box (bottom centre x, feet; hw, h) touches no SOLID tile.
static bool box_free(const k64_tile2d_map_t *m, float x, float feet, float hw, float h) {
  float ts = m->tile_size, e = 0.01f;
  s32 x0 = floor_i((x - hw + e) / ts), x1 = floor_i((x + hw - e) / ts);
  s32 y0 = floor_i((feet - h + e) / ts), y1 = floor_i((feet - e) / ts);
  for (s32 ty = y0; ty <= y1; ty++)
    for (s32 tx = x0; tx <= x1; tx++)
      if (k64_tile2d_kind(m, tx, ty) == K64_TILE_SOLID) return false;
  return true;
}

void k64_plat_tile2d(k64_plat_t *c, const k64_tile2d_map_t *m, float *x, float *feet, float hw, float h,
                     const k64_plat_input_t *in, float dt) {
  const k64_plat_params_t *p = c->p;
  float ts = m->tile_size;
  k64_plat_input_t i = *in;
  if (c->state == K64_PLAT_GROUND && i.down && i.jump &&
      k64_tile2d_kind(m, floor_i(*x / ts), floor_i((*feet + 0.5f) / ts)) == K64_TILE_ONEWAY) {
    c->drop_t = 0.25f;                         // down + jump on a one-way platform: fall through
    i.jump = false;
  }
  c->drop_t -= dt;

  k64_vec3_t d = k64_plat_step(c, &i, dt);
  if (c->events & K64_PLAT_EV_CLIMB) {
    float s = c->wall_n.x > 0.f ? -1.f : 1.f, nx = c->ledge.x + s * (hw + 0.5f), nf = c->ledge.y;
    if (box_free(m, nx, nf, hw, h)) {
      *x = nx;
      *feet = nf;
      c->state = K64_PLAT_GROUND;
      c->vel = (k64_vec3_t){ 0.f, 0.f, 0.f };
    } else {
      c->events &= ~K64_PLAT_EV_CLIMB;         // no room on top: keep hanging
    }
    return;
  }
  if (c->state == K64_PLAT_LEDGE) return;

  float hc = k64_plat_height(c, h), cy = *feet - hc * 0.5f;
  k64_tile2d_result_t r;
  bool drop = c->drop_t > 0.f || c->state == K64_PLAT_LADDER;
  k64_tile2d_move(m, x, &cy, hw, hc * 0.5f, d.x, -d.y, drop, c->state == K64_PLAT_GROUND ? ts * 0.5f : 0.f, &r);
  *feet = cy + hc * 0.5f;
  k64_plat_contact_t k = { r.ground, r.ceiling, r.wall_l || r.wall_r,
                           { r.wall_l ? 1.f : r.wall_r ? -1.f : 0.f, 0.f, 0.f } };
  k64_plat_contact(c, &i, &k);

  if (c->crouch && (!i.down || c->state != K64_PLAT_GROUND) && box_free(m, *x, *feet, hw, h)) c->crouch = false;

  // ledge: falling against a wall with the stick into it, a tile top near the head
  if (p->ledge_reach > 0.f && k.wall && c->vel.y <= 0.f && c->regrab_t <= 0.f && !c->crouch &&
      (c->state == K64_PLAT_AIR || c->state == K64_PLAT_WALL)) {
    float s = r.wall_r ? 1.f : -1.f;
    if (i.move_x * s > 0.3f) {
      float top = *feet - h, reach = p->ledge_reach;
      s32 tx = floor_i((*x + s * (hw + 0.5f)) / ts);
      for (s32 ty = floor_i((top - reach) / ts); ty <= floor_i((top + reach) / ts); ty++) {
        float yt = ty * ts;
        if (yt < top - reach || yt > top + reach) continue;
        if (k64_tile2d_kind(m, tx, ty) != K64_TILE_SOLID || k64_tile2d_kind(m, tx, ty - 1) == K64_TILE_SOLID) continue;
        if (!box_free(m, *x, yt + h, hw, h)) continue;
        *feet = yt + h;
        c->ledge = (k64_vec3_t){ s > 0.f ? tx * ts : (tx + 1) * ts, yt, 0.f };
        c->state = K64_PLAT_LEDGE;
        c->vel = (k64_vec3_t){ 0.f, 0.f, 0.f };
        c->events |= K64_PLAT_EV_GRAB;
        break;
      }
    }
  }
}

// ---- mesh adapter (y up) --------------------------------------------------------------------------

// True when nothing is hit going straight up from p by len.
static bool headroom(k64_colmesh_t *m, k64_vec3_t p, float len) {
  k64_col_hit_t hit;
  return !k64_colmesh_ray(m, p, (k64_vec3_t){ p.x, p.y + len, p.z }, &hit);
}

// Path mode: puts the feet back on the lane at the nearest distance along the path.
static void lock(k64_plat_path_t *pl, k64_colmesh_mover_t *mv) {
  pl->s = k64_path_project(pl->path, mv->pos, pl->seg, NULL);
  pl->seg = (s16)k64_path_seg(pl->path, pl->s);
  k64_vec3_t w = k64_path_to_world(pl->path, (k64_vec3_t){ pl->s, mv->pos.y, pl->lane });
  mv->pos.x = w.x;
  mv->pos.z = w.z;
}

// Controller x (path space) -> world horizontal direction at the body.
static k64_vec3_t path_dir(const k64_plat_path_t *pl, float x) {
  k64_vec3_t t, n;
  k64_path_frame(pl->path, pl->s, &t, &n);
  return k64_vec3_scale(t, x);
}

static void mesh_tick(k64_plat_t *c, k64_colmesh_t *m, k64_colmesh_mover_t *mv, float stand_h,
                      const k64_plat_input_t *in, float dt, k64_plat_path_t *pl) {
  const k64_plat_params_t *p = c->p;
  k64_plat_input_t li;
  if (pl) {                                // along the path only: x = s
    li = *in;
    li.move_z = 0.f;
    in = &li;
  }
  mv->height = k64_plat_height(c, stand_h);
  k64_vec3_t d = k64_plat_step(c, in, dt);
  if (c->events & K64_PLAT_EV_CLIMB) {
    k64_vec3_t wn = pl ? path_dir(pl, c->wall_n.x) : c->wall_n;
    k64_vec3_t top = k64_vec3_sub(c->ledge, k64_vec3_scale(wn, mv->radius));
    top.y += 0.02f;
    if (headroom(m, top, stand_h)) {
      mv->pos = top;
      if (pl) lock(pl, mv);
      c->state = K64_PLAT_GROUND;
      c->vel = (k64_vec3_t){ 0.f, 0.f, 0.f };
    } else {
      c->events &= ~K64_PLAT_EV_CLIMB;
    }
    return;
  }
  if (c->state == K64_PLAT_LEDGE) return;

  if (pl) {                                // d.x is a distance along the path: aim at that point
    k64_vec3_t to = k64_path_to_world(pl->path, (k64_vec3_t){ pl->s + d.x, 0.f, pl->lane });
    d = (k64_vec3_t){ to.x - mv->pos.x, d.y, to.z - mv->pos.z };
  }
  k64_colmesh_result_t r;
  k64_colmesh_move(m, mv, d, c->state == K64_PLAT_GROUND, &r);
  k64_plat_contact_t k = { r.ground, r.ceiling, r.wall, r.wall_n };
  if (pl) {
    lock(pl, mv);
    // walls in path space: only the ones across the path count, as +-x
    k64_vec3_t t, n;
    k64_path_frame(pl->path, pl->s, &t, &n);
    float wx = r.wall_n.x * t.x + r.wall_n.z * t.z;
    k.wall = r.wall && (wx > 0.3f || wx < -0.3f);
    k.wall_n = (k64_vec3_t){ wx > 0.f ? 1.f : -1.f, 0.f, 0.f };
  }
  k64_plat_contact(c, in, &k);

  if (c->crouch && (!in->down || c->state != K64_PLAT_GROUND) &&
      headroom(m, (k64_vec3_t){ mv->pos.x, mv->pos.y + mv->height, mv->pos.z }, stand_h - mv->height)) {
    c->crouch = false;
    mv->height = stand_h;
  }

  // ledge: two rays next to the wall, down onto a walkable top near the head, then up for room
  if (p->ledge_reach > 0.f && k.wall && c->vel.y <= 0.f && c->regrab_t <= 0.f && !c->crouch &&
      (c->state == K64_PLAT_AIR || c->state == K64_PLAT_WALL) &&
      in->move_x * k.wall_n.x + in->move_z * k.wall_n.z < -0.3f) {
    k64_vec3_t q = k64_vec3_sub(mv->pos, k64_vec3_scale(r.wall_n, mv->radius + 0.1f));
    float head = mv->pos.y + stand_h, reach = p->ledge_reach;
    k64_col_hit_t hit;
    if (k64_colmesh_ray(m, (k64_vec3_t){ q.x, head + reach, q.z }, (k64_vec3_t){ q.x, head - reach, q.z }, &hit) &&
        hit.normal.y >= mv->slope_cos &&
        headroom(m, (k64_vec3_t){ hit.pos.x, hit.pos.y + 0.02f, hit.pos.z }, stand_h)) {
      mv->pos.y = hit.pos.y - stand_h;
      c->ledge = hit.pos;
      c->state = K64_PLAT_LEDGE;
      c->vel = (k64_vec3_t){ 0.f, 0.f, 0.f };
      c->events |= K64_PLAT_EV_GRAB;
    }
  }
}

void k64_plat_mesh(k64_plat_t *c, k64_colmesh_t *m, k64_colmesh_mover_t *mv, float stand_h, const k64_plat_input_t *in,
                   float dt) {
  mesh_tick(c, m, mv, stand_h, in, dt, NULL);
}

void k64_plat_path_init(k64_plat_path_t *pl, const k64_path_t *path, k64_colmesh_mover_t *mv, float lane) {
  pl->path = path;
  pl->lane = lane;
  pl->seg = -1;
  lock(pl, mv);
}

void k64_plat_mesh_path(k64_plat_t *c, k64_colmesh_t *m, k64_colmesh_mover_t *mv, float stand_h, k64_plat_path_t *pl,
                        const k64_plat_input_t *in, float dt) {
  mesh_tick(c, m, mv, stand_h, in, dt, pl);
}
