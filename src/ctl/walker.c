// kestrel64-sdk — generic 3D character walker (see k64/ctl/walker.h).
#include <k64/ctl/walker.h>

void k64_walker_params_default(k64_walker_params_t *p) {
  p->speed = 4.5f;
  p->accel = 30.f;
  p->decel = 40.f;
  p->air_accel = 12.f;
  p->gravity = 22.f;
  p->jump_speed = 7.5f;
  p->max_fall = 30.f;
  p->coyote = 0.1f;
  p->fall_mul = 1.f;
  p->ledge_reach = 0.f;
}

void k64_walker_init(k64_walker_t *w, k64_vec3_t feet, float radius, float height) {
  *w = (k64_walker_t){ 0 };
  k64_walker_params_default(&w->p);
  k64_colmesh_mover_init(&w->mv, feet, radius, height);
  w->mv.step = 0.35f;
  w->mv.snap = 0.4f;
  w->ground_n = (k64_vec3_t){ 0.f, 1.f, 0.f };
}

void k64_walker_slope_deg(k64_walker_t *w, float deg) { w->mv.slope_cos = k64_cosf(deg * (K64_PI / 180.f)); }

void k64_walker_place(k64_walker_t *w, k64_vec3_t feet) {
  w->mv.pos = feet;
  w->mv.ride = -1;
  w->vel = (k64_vec3_t){ 0 };
  w->ground = false;
  w->_coyote = 0.f;
  w->ledge = false;
  w->_regrab = 0.f;
}

static float approach(float cur, float goal, float step) {
  if (cur < goal) return cur + step < goal ? cur + step : goal;
  return cur - step > goal ? cur - step : goal;
}

static bool headroom(k64_colmesh_t *m, k64_vec3_t p, float len) {
  k64_col_hit_t hit;
  return !k64_colmesh_ray(m, p, (k64_vec3_t){ p.x, p.y + len, p.z }, &hit);
}

void k64_walker_update(k64_walker_t *w, k64_colmesh_t *mesh, const k64_walker_input_t *in, float dt) {
  const k64_walker_params_t *p = &w->p;
  bool was_ground = w->ground;
  w->events = 0;
  if (w->_regrab > 0.f) w->_regrab -= dt;
  if (w->ledge) {                         // hanging: nothing moves until climb / let go
    w->vel = (k64_vec3_t){ 0 };
    if (in->up) {
      k64_vec3_t top = k64_vec3_sub(w->ledge_pos, k64_vec3_scale(w->wall_n, w->mv.radius));
      top.y += 0.02f;
      if (headroom(mesh, top, w->mv.height)) {
        w->mv.pos = top;
        w->ledge = false;
        w->ground = true;
        w->events |= K64_WALKER_EV_CLIMB;
      }
    } else if (in->down) {
      w->ledge = false;
      w->_regrab = 0.3f;
    }
    return;
  }
  // horizontal: toward the wish (accel) or to rest (decel)
  float gx = in->move_x * p->speed, gz = in->move_z * p->speed;
  bool wish = in->move_x * in->move_x + in->move_z * in->move_z > 0.0004f;
  float a = was_ground ? (wish ? p->accel : p->decel) : p->air_accel, st = a * dt;
  float dx = gx - w->vel.x, dz = gz - w->vel.z, dl = k64_sqrtf(dx * dx + dz * dz);
  if (dl <= st || dl < 1e-5f) {
    w->vel.x = gx;
    w->vel.z = gz;
  } else {
    w->vel.x += dx / dl * st;
    w->vel.z += dz / dl * st;
  }
  // vertical: coyote, jump, gravity
  w->_coyote = was_ground ? p->coyote : (w->_coyote > dt ? w->_coyote - dt : 0.f);
  bool jumped = false;
  if (in->jump && (was_ground || w->_coyote > 0.f)) {
    w->vel.y = p->jump_speed;
    w->_coyote = 0.f;
    jumped = true;
    w->events |= K64_WALKER_EV_JUMP;
  } else if (was_ground && w->vel.y < 0.f) {
    w->vel.y = 0.f;
  }
  w->vel.y -= p->gravity * (w->vel.y < 0.f ? p->fall_mul : 1.f) * dt;
  if (w->vel.y < -p->max_fall) w->vel.y = -p->max_fall;
  // move + contacts
  k64_colmesh_result_t r;
  k64_vec3_t delta = k64_vec3_scale(w->vel, dt);
  k64_colmesh_move(mesh, &w->mv, delta, was_ground && !jumped, &r);
  w->ground = r.ground && w->vel.y <= 0.f + 1e-3f;
  w->wall = r.wall;
  if (r.ground) w->ground_n = r.ground_n;
  if (r.wall) {
    w->wall_n = r.wall_n;
    float d = w->vel.x * r.wall_n.x + w->vel.z * r.wall_n.z;
    if (d < 0.f) {                          // drop the velocity into the wall: slide along it
      w->vel.x -= d * r.wall_n.x;
      w->vel.z -= d * r.wall_n.z;
    }
    w->events |= K64_WALKER_EV_WALL;
  }
  if (r.ceiling && w->vel.y > 0.f) w->vel.y = 0.f;
  if (p->ledge_reach > 0.f && r.wall && w->vel.y <= 0.f && !w->ground && w->_regrab <= 0.f &&
      in->move_x * r.wall_n.x + in->move_z * r.wall_n.z < -0.3f) {     // ledge: ray down next to the wall near the head
    k64_vec3_t q = k64_vec3_sub(w->mv.pos, k64_vec3_scale(r.wall_n, w->mv.radius + 0.1f));
    float head = w->mv.pos.y + w->mv.height, reach = p->ledge_reach;
    k64_col_hit_t hit;
    if (k64_colmesh_ray(mesh, (k64_vec3_t){ q.x, head + reach, q.z }, (k64_vec3_t){ q.x, head - reach, q.z }, &hit) &&
        hit.normal.y >= w->mv.slope_cos &&
        headroom(mesh, (k64_vec3_t){ hit.pos.x, hit.pos.y + 0.02f, hit.pos.z }, w->mv.height)) {
      w->mv.pos.y = hit.pos.y - w->mv.height;
      w->ledge = true;
      w->ledge_pos = hit.pos;
      w->vel = (k64_vec3_t){ 0 };
      w->events |= K64_WALKER_EV_GRAB;
      return;
    }
  }
  if (w->ground) {
    if (!was_ground) w->events |= K64_WALKER_EV_LAND;
    w->vel.y = 0.f;
  }
  // tiny values: the VR4300 traps on subnormals
  if (k64_fabsf(w->vel.x) < 1e-6f) w->vel.x = 0.f;
  if (k64_fabsf(w->vel.z) < 1e-6f) w->vel.z = 0.f;
}
