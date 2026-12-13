// Demo 34 — model animation clips: several clips per model, cross-fade blending and joint
// matrices for attaching props (k64/model.h). Self-test, CPU only.
// clips.glb comes from make_clips.py (committed): a root / arm / hand chain, clip "idle"
// (arm 0 -> 40 -> 0 deg over 30 frames) and clip "wave" (arm 80 deg, hand 30 deg, 15 frames).
#include <k64/k64.h>
#include <k64/model.h>

extern u8 clips[];

static u32 fails;
#define CHECK(c, ...)                              \
  do {                                             \
    if (!(c)) {                                    \
      fails++;                                     \
      k64_printf("[34_modelclips] FAIL " __VA_ARGS__); \
      k64_printf("\n");                            \
    }                                              \
  } while (0)

static bool near(float a, float b, float eps) { return k64_fabsf(a - b) <= eps; }
// Prints a float with 3 decimals (the debug printf has no %f).
#define F3(f) ((int)((f) * 1000.f))

// Rotation about Z of joint j, in degrees, from its matrix's X axis.
static float joint_deg(const k64_model_t *m, u32 j) {
  const k64_mat4_t *J = k64_model_joint(m, j);
  return k64_atan2f(J->m[0][1], J->m[0][0]) * (180.f / K64_PI);
}

int main(void) {
  static k64_model_t m;
  K64_ASSERT(k64_model_load(&m, clips));

  // Table: names, frame counts, joint names.
  CHECK(k64_model_clip_count(&m) == 2, "clip count %u", k64_model_clip_count(&m));
  int idle = k64_model_clip_find(&m, "idle"), wave = k64_model_clip_find(&m, "wave");
  CHECK(idle == 0 && wave == 1, "clip find %d %d", idle, wave);
  CHECK(k64_model_clip_find(&m, "nope") == -1, "clip find missing");
  CHECK(k64_model_clip_frames(&m, 0) == 30 && k64_model_clip_frames(&m, 1) == 15, "frames %u %u",
        k64_model_clip_frames(&m, 0), k64_model_clip_frames(&m, 1));
  CHECK(m.hdr->nframes == 30, "header nframes = clip 0");
  int arm = k64_model_joint_find(&m, "arm"), hand = k64_model_joint_find(&m, "hand");
  CHECK(k64_model_joint_find(&m, "root") == 0 && arm == 1 && hand == 2, "joint find %d %d", arm, hand);
  CHECK(k64_model_joint_find(&m, "nope") == -1, "joint find missing");

  // k64_model_pose is clip 0; one pose per clip lands on the baked angles.
  k64_model_pose(&m, 7.25f);
  k64_mat4_t ref[3];
  for (int j = 0; j < 3; j++) ref[j] = *k64_model_joint(&m, j);
  k64_model_pose_clip(&m, 0, 7.25f);
  CHECK(__builtin_memcmp(ref, m.joint, sizeof ref) == 0, "pose == pose_clip(0)");
  k64_model_pose_clip(&m, idle, 0.f);
  CHECK(near(joint_deg(&m, arm), 0.f, 0.3f), "idle f0 arm %d", F3(joint_deg(&m, arm)));
  k64_model_pose_clip(&m, idle, 15.f);
  CHECK(near(joint_deg(&m, arm), 40.f, 0.3f), "idle f15 arm %d", F3(joint_deg(&m, arm)));
  k64_model_pose_clip(&m, idle, 30.f);                      // wraps to frame 0
  CHECK(near(joint_deg(&m, arm), 0.f, 0.3f), "idle wraps %d", F3(joint_deg(&m, arm)));
  k64_model_pose_clip(&m, wave, 3.f);
  CHECK(near(joint_deg(&m, arm), 80.f, 0.3f), "wave arm %d", F3(joint_deg(&m, arm)));
  CHECK(near(joint_deg(&m, hand), 110.f, 0.3f), "wave hand (arm + hand) %d", F3(joint_deg(&m, hand)));

  // Blend: weight 0 / 1 are the clips themselves, 0.5 of 0 and 80 deg is 40 deg (nlerp is
  // exact at the midpoint), the hand picks up half of its 30 deg on top.
  k64_model_pose_clip(&m, idle, 0.f);
  for (int j = 0; j < 3; j++) ref[j] = *k64_model_joint(&m, j);
  k64_model_pose_blend(&m, idle, 0.f, wave, 0.f, 0.f);
  for (int j = 0; j < 3; j++)
    for (int c = 0; c < 4; c++)
      for (int r = 0; r < 4; r++)
        CHECK(near(m.joint[j].m[c][r], ref[j].m[c][r], 1e-4f), "blend w=0 joint %d", j);
  k64_model_pose_clip(&m, wave, 0.f);
  for (int j = 0; j < 3; j++) ref[j] = *k64_model_joint(&m, j);
  k64_model_pose_blend(&m, idle, 0.f, wave, 0.f, 1.f);
  for (int j = 0; j < 3; j++)
    for (int c = 0; c < 4; c++)
      for (int r = 0; r < 4; r++)
        CHECK(near(m.joint[j].m[c][r], ref[j].m[c][r], 1e-4f), "blend w=1 joint %d", j);
  k64_model_pose_blend(&m, idle, 0.f, wave, 0.f, 0.5f);
  CHECK(near(joint_deg(&m, arm), 40.f, 0.3f), "blend .5 arm %d", F3(joint_deg(&m, arm)));
  CHECK(near(joint_deg(&m, hand), 55.f, 0.3f), "blend .5 hand %d", F3(joint_deg(&m, hand)));

  // Attach: the hand's origin sits one bone length from the arm's, along the arm's Y axis.
  const k64_mat4_t *A = k64_model_joint(&m, arm), *H = k64_model_joint(&m, hand);
  float dx = H->m[3][0] - A->m[3][0], dy = H->m[3][1] - A->m[3][1], dz = H->m[3][2] - A->m[3][2];
  float len = k64_sqrtf(dx * dx + dy * dy + dz * dz), ylen = k64_sqrtf(A->m[1][0] * A->m[1][0] + A->m[1][1] * A->m[1][1]);
  CHECK(near(len, ylen, 1e-3f * ylen), "hand offset %d vs %d", F3(len), F3(ylen));
  CHECK(near(dx * A->m[1][0] + dy * A->m[1][1], len * ylen, 1e-3f * len * ylen), "hand along arm Y");

  k64_printf("[34_modelclips] self-test %s (%u failures)\n", fails ? "FAIL" : "PASS", fails);
  for (;;) {}
}
