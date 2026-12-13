// kestrel64-sdk — trigger volumes (k64/col/trigger.h): upright cylinder vs box, in the riding
// body's local space when there is one.
#include <k64/col/trigger.h>

bool k64_trigger_overlap(const k64_trigger_t *t, k64_vec3_t feet, float radius, float height) {
  k64_vec3_t p = t->kin ? k64_colkin_to_local(t->kin, feet) : feet;
  const k64_aabb_t *b = &t->box;
  if (p.y + height < b->lo.y || p.y > b->hi.y) return false;
  // circle (x, z, radius) vs rectangle: distance from the centre to the nearest point
  float dx = p.x < b->lo.x ? b->lo.x - p.x : p.x > b->hi.x ? p.x - b->hi.x : 0.f;
  float dz = p.z < b->lo.z ? b->lo.z - p.z : p.z > b->hi.z ? p.z - b->hi.z : 0.f;
  return dx * dx + dz * dz <= radius * radius;
}

u8 k64_trigger_update(k64_trigger_t *t, const k64_colmesh_mover_t *mv) {
  bool in = (!t->kin || t->kin->on) && k64_trigger_overlap(t, mv->pos, mv->radius, mv->height);
  u8 ev = in ? (t->inside ? K64_TRIG_STAY : K64_TRIG_ENTER) : (t->inside ? K64_TRIG_EXIT : K64_TRIG_OUT);
  t->inside = in;
  return ev;
}

u32 k64_trigger_update_all(k64_trigger_t *t, u32 n, const k64_colmesh_mover_t *mv,
                           void (*fn)(void *user, k64_trigger_t *t, u8 event), void *user) {
  u32 count = 0;
  for (u32 i = 0; i < n; i++) {
    u8 ev = k64_trigger_update(&t[i], mv);
    if (t[i].inside) count++;
    if (fn && (ev == K64_TRIG_ENTER || ev == K64_TRIG_EXIT)) fn(user, &t[i], ev);
  }
  return count;
}
