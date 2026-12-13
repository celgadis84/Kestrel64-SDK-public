# 71 — Voxel terrain (canvas renderer)

Comanche-style voxel terrain with the SDK's `k64/voxel.h`: the CPU ray-casts a 256x256 wrapping height map into a 160x120
RGBA5551 canvas (A: 320x240) and the RDP scales it up to the screen (bilinear blit). Depth
outer, columns inner (one depth line reads neighbouring map cells, so the D$ keeps up), a
y-buffer per column, front to back, 16 pre-fogged palettes. The map is procedural (value
noise) with slope shading baked into a colour index (u16 cell = height << 8 | index):
`k64_voxel_pack`, `k64_voxel_ramp`, `k64_voxel_fog`; drawn by `k64_voxel_render` and
`k64_voxel_blit`. The picture hash (a6c29017) is the same as before the renderer moved into
the SDK.

Self-test at start: a fixed view renders twice to the same hash, shows sky and terrain, and
the sky is only drawn above the y-buffer. kestrel64: ~16.5 ms of CPU per 160x120 frame
(~25-30k map samples), the RDP blit ~2.3 ms. Stick steers, Z climbs.

## Build and run

`ninja -C build` builds `build/demos/71_voxel/71_voxel.z64`.
