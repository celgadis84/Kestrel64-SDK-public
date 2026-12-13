// kestrel64-sdk — road: the pseudo-3D "sprite scaler" of the 16-bit era (docs/ROAD.md).
//
// A track is a list of segments (curve, height, flags); the camera sits at a distance z along it
// with an x offset. Each frame the segments in front of the camera are projected near to far
// with a clip line (a hill crest hides what lies behind it), the curve accumulates as a lateral
// shift, and the result is drawn on the RDP with a few fill rectangles per screen line (no
// per-pixel CPU work): ground, rumble strips, road, lane marks, drawn colour by colour. Sky and
// two parallax layers (k64_raster) move with the curvature and with the horizon (hills).
// Roadside objects (trees, signs, cars) are sorted far to near by a counting sort, scaled by
// 1 / z, cut at their segment's clip line and sent to the RSP as k2d batches, one per run of
// the same atlas (texture loads: one per run).
//
//   k64_road_init(&rd, &cfg);                    // buffers + the geometry
//   k64_road_add(&rd, 20, 30, 20, 2.f, 0.f);     // enter / hold / leave segments, curve, hill
//   k64_road_finish(&rd);                        // colour bands, closes the loop
//   per frame, after k64_rdp_attach:
//   k64_road_draw(&rd, &cam);                    // sky + road + sprites
//
// The stages are public so a test can run them without the RDP: k64_road_project,
// k64_road_lines, k64_road_gather.
#pragma once
#include "raster.h"
#include "sprite.h"

#define K64_ROAD_MAXDRAW 128
#define K64_ROAD_MAXLINES 240
#define K64_ROAD_MAXRUNS 96

enum {
  K64_ROAD_ALT    = 1,   // second colour phase (set by k64_road_finish)
  K64_ROAD_LANES  = 2,   // lane marks on this segment (set by k64_road_finish)
  K64_ROAD_BRIDGE = 4,   // water on both sides, rails instead of rumble strips
  K64_ROAD_TUNNEL = 8,   // dark walls instead of grass (the caller darkens the sky as it likes)
};

typedef struct {
  float curve;     // lateral shift per segment, world units (positive: to the right)
  float y;         // world height at the segment's near edge
  u8 flags;        // K64_ROAD_*
} k64_road_seg_t;

// Sprite class: atlas index, source rectangle (<= 255 x 255, s + w, t + h <= 1023) and the width
// it covers in world units (the height follows the source aspect).
typedef struct { u8 atlas; u8 pad; u16 s, t, w, h; float ww; } k64_road_def_t;

// Object on the track: z along it (0 .. length), x in half road widths from the centre (+-1 =
// the road edge), class, K64_SPR_FLIPX in flags. Moving objects: the caller updates z.
typedef struct { float z, x; u16 def; u8 flags, hide; } k64_road_obj_t;

typedef struct {
  u16 ground[2], rumble[2], road[2], lane, water[2], rail, wall[2];   // RGBA5551
  u32 sky[4];            // gradient, RGBA8888, top to horizon
  u32 sky_n;
} k64_road_style_t;

typedef struct {
  u32 max_segs, max_objs;
  float seg_len;         // world units per segment (default 200)
  float road_w;          // half width (default 1000)
  float cam_h;           // camera height (default 750)
  float cam_depth;       // 1 / tan(fov / 2) (default 0.84)
  u32 draw;              // segments drawn, <= K64_ROAD_MAXDRAW (default 100)
  float rumble;          // rumble strip width, fraction of the road half width (default 0.16)
  u32 lanes;             // lanes across the road (default 3)
  const k64_road_def_t *defs;
  u32 ndefs;
  const k64_tex_t *atlas[4];       // sprite atlases (each fits TMEM, see k64_2d_sprites_begin)
  u32 natlas;
  const k64_raster_src_t *layer[2];  // background layers, bottom at the horizon (NULL: none)
  float layer_par[2];              // pixels per world unit of curve shift (parallax)
  k64_road_style_t style;
  int w, h;                        // surface
} k64_road_cfg_t;

// Per segment projection (camera space: x right, y up, z ahead; screen pixels).
typedef struct {
  float cx1, cy1, cz1, cx2, cy2, cz2;   // road centre at the near (1) and far (2) edge
  float sx1, sy1, sw1, sx2, sy2, sw2;   // screen: centre x, y, half road width
  s16 clip;                              // screen y from which down things of this segment are hidden
  u8 vis, valid;                         // vis: road drawn; valid: the near edge is in front of the camera
} k64_road_proj_t;

typedef struct { s16 xc, hw; u8 cls; } k64_road_line_t;   // road centre / half width on a screen line; class bits

typedef struct { float z, x, y; } k64_road_cam_t;       // z along the track, x in half road widths, y: extra height

typedef struct {
  u32 proj_us, lines_us, gather_us, emit_us, sprites_us, bg_us;
  u32 rects, nspr, nruns, nvis, texloads;
} k64_road_stats_t;

typedef struct {
  k64_road_cfg_t c;
  k64_road_seg_t *seg;
  u32 nseg;
  float length;                   // track length (nseg * seg_len)
  k64_road_obj_t *obj;
  u32 nobj;
  // frame data
  k64_road_proj_t proj[K64_ROAD_MAXDRAW];
  k64_road_line_t line[K64_ROAD_MAXLINES];
  s16 top;                        // first (highest) road line drawn, h when nothing
  u32 base;                       // base segment index
  float base_pct;
  u16 order[1024];                // sorted object indices, far to near
  u16 bucket[K64_ROAD_MAXDRAW + 1];
  struct { u8 atlas; u16 count; u32 off; } run[K64_ROAD_MAXRUNS];
  u32 nrun, nsorted;
  u8 *pool;                       // batches (header + records per run)
  u32 pool_size;
  float bg_x;                     // accumulated curvature for the parallax layers
  k64_road_stats_t st;
  k64_raster_t rs;
  k64_raster_line_t ln[K64_ROAD_MAXLINES];
  float last_y;                   // builder state
} k64_road_t;

// Allocates the buffers (K64_ZONE_HEAP / TEX) and copies the configuration.
void k64_road_init(k64_road_t *r, const k64_road_cfg_t *cfg);
// Appends enter + hold + leave segments: the curve eases in over `enter`, holds, eases out over
// `leave`; the height changes by `dy` over the whole section (ease in / out). Returns false when
// the segment table is full.
bool k64_road_add(k64_road_t *r, u32 enter, u32 hold, u32 leave, float curve, float dy);
// Sets the flags of segments [first, first + n) (K64_ROAD_BRIDGE ...).
void k64_road_flags(k64_road_t *r, u32 first, u32 n, u8 flags);
// Closes the track (the last height must equal the first) and sets ALT / LANES by segment index.
void k64_road_finish(k64_road_t *r);

// Height of the road at track position z (interpolated).
float k64_road_height(const k64_road_t *r, float z);
// Curve of the segment at z.
float k64_road_curve(const k64_road_t *r, float z);

// Projects the segments in front of the camera near to far (fills proj[] and the clip lines,
// sets base / top). Returns the number of visible segments.
u32 k64_road_project(k64_road_t *r, const k64_road_cam_t *cam);
// The per-line table (centre, half width, class) from proj[]; each screen line once (no overdraw).
void k64_road_lines(k64_road_t *r);
// Sorts the objects in view far to near and builds the atlas runs (r->run[], r->order[]).
// Returns the number of sprites kept.
u32 k64_road_gather(k64_road_t *r, const k64_road_cam_t *cam);
// Sorts, projects and draws everything: sky, layers, road, sprites. Fills r->st. The RDP must be
// attached; the RSP idle.
void k64_road_draw(k64_road_t *r, const k64_road_cam_t *cam);

// Screen rectangle of an object (the sprite record k64_road_gather would build) for tests:
// returns false when culled. dst_x, dst_y: top-left corner; scale 8.8; rows: source rows kept.
bool k64_road_object_rect(const k64_road_t *r, const k64_road_obj_t *o, const k64_road_cam_t *cam,
                          int *dst_x, int *dst_y, u32 *scale, u32 *rows);
