# Planar reflections (`k64/fx/mirror.h`, `src/fx/mirror.c`)

Render to texture for floors, still water and mirrors. Demo: `demos/65_mirror`.

## How

1. **Reflection pass.** `k64_mirror_begin` builds the mirrored camera, `viewproj x R` with R
   the reflection about the plane n . p = d (`k64_mirror_reflect`: I - 2 n n^T, translation
   2 d n), attaches the reflection image (frame size >> `shift`, RGBA16, own z-buffer) and
   clears it. The caller draws what stands above the plane with `m.viewproj` and viewport
   `m.vp`, culling `K64_KGFX_CULL_FRONT` (the mirror flips the winding). Lights stay as they
   are: the reflection shows the object lit as it is.
2. **Layer.** `k64_mirror_draw` lays that image on the plane's convex polygon in the frame.
   A point of the plane is its own mirror image, so both cameras put it on the same screen
   position: the texel under a frame pixel is its screen position >> shift. That is linear in
   screen space, so the triangles are drawn without perspective correction (`inv_w` = 1) and
   the mapping is exact, with no per-pixel projective divide and no tessellation of the plane.
   The polygon is cut at the near plane in clip space, projected, then clipped to a grid of
   screen tiles of 32 x 32 reflection texels: per tile one TMEM load (48 x 33 texels with the
   bilinear neighbour, 3168 bytes) and a fan of CPU triangles (`k64_rdp_tri`, a few per tile).
3. **Fresnel.** Alpha per tile vertex, Schlick: f0 + (f90 - f0) (1 - |n . v|)^5, with the world
   position of each clipped vertex recovered exactly (p/w and 1/w are carried through the
   screen-space clipping). Combine: colour = reflection x tint (shade), alpha = shade alpha;
   blender pixel x a + memory x (1 - a).
4. **Occlusion.** The layer is z-tested, not written, at the plane's depth minus `zbias`
   (24 / 32767 by default): whatever stands on the plane hides its reflection, and the layer
   can be drawn after the whole scene.

## Numbers (kestrel64 RDP clocks, 320x240, demo 65 scene)

| | reflection pass | layer | layer triangles |
|---|---|---|---|
| 160x120 (shift 1) | 86k | 255k | 32 |
| 80x60 (shift 2) | 85k | 201k | 14 |

The layer costs as much as the floor itself: ~48k pixels translucent with z compare and
texture (about 5 clocks / pixel in the model), plus the tile loads (~3k each). The reflection
pass is cheap because the image is small and only the objects are drawn.

## Limits / not done

- Geometry crossing the plane is not clipped in the reflection pass (keep it above the plane;
  a user clip plane would need kgfx support).
- One plane per image; convex polygons of up to 8 corners (split concave floors).
- No ripple or blur of the reflection: the distortion kit (`fx/distort.h`, `k64_distort_grid`)
  can be run on the reflection image before the layer.

## Test

`demos/65_mirror`: the demo 53 scene. Modes (A, also every 192 frames): off, polished
(160x120, f0 0.35, f90 0.95), water (blue tint, f0 0.3), low res (80x60). HUD and `[65]` log:
pass / layer / frame RDP clocks, layer triangles. Frame-0 self-test: the reflection matrix is
an involution and maps a point at height h above the plane to h below; a gradient written into
the reflection image and laid at alpha 1 on a plane covering the screen comes back at every
pixel within its bilinear neighbourhood (`worst 0`): `[65] self-test ...: OK`.
