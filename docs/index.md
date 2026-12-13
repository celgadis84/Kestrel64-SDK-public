# kestrel64-sdk

Bare-metal Nintendo 64 SDK: own RSP microcode (kgfx), direct RDP, a C library
(`include/k64/`) and Python asset tools (`tools/`). This site is built from the repo itself
(`tools/build_docs.sh`): the guides below are `docs/*.md`, the
[API reference](api/index.md) is generated from the headers.

## Start

- [Getting started](GETTING-STARTED.md)
- [API reference](api/index.md) — every public header, module by module
- [Demos](demos/index.md) — what each demo shows and self-tests (their README files)
- [Roadmap](ROADMAP.md)

## Graphics

- [kgfx — RSP geometry microcode](KGFX.md) · [RSP residency](RSP-RESIDENCY.md) · [kgfx XBUS output](XBUS.md)
- [RDP modes](RDP-MODES.md) · [RDP stream optimisation](RDP-STREAM.md) · [Engine materials](MATERIAL.md) · [Emboss bump mapping](EMBOSS.md) · [Palette lighting](PALLIGHT.md)
- [Models, animation, billboards](MODELS.md) · [Megatextures](MEGATEX.md) ·
  [High-resolution textures](TEXTURE-HQ.md) · [Worlds in sectors](WORLD.md) · [BSP levels](BSP.md) · [Scaling road](ROAD.md) · [Menus and HUD](UI.md) · [Dialogue text box](TEXTBOX.md)
- [Fonts](FONTS.md) · [SDF fonts and shapes](SDF.md) · [SDF 3D meshing](SDF3D.md)
- [Post-processing](POST.md) · [Split-screen](SPLIT.md) · [Boot logo](LOGO.md) · [Video](VIDEO.md)

## Effects

- [Particles](PART.md) · [Particles and billboards](PARTICLES.md) · [Ribbons](RIBBON.md) ·
  [Decals](DECAL.md)
- [Planar reflections](MIRROR.md) · [Projected shadows](SHADOW.md)

## Gameplay kits

- [Camera kit](CAMERA.md) · [Collision kits](COLLISION.md) · [Character controller](CONTROLLER.md) · [Baked levels](LEVEL.md) · [2D physics](PHYSICS2D.md) · [3D props physics](PHYSICS3D.md) · [Vehicle kits](VEHICLE.md) · [Top-down shooter](TOPDOWN.md) · [3D platformer](PLATFORMER3D.md)  · [Bullet patterns](BULLETS.md) · [Fighting kit](FIGHT.md)

## Audio and data

- [Audio](AUDIO.md) · [Music](MUSIC.md) · [Audio review](AUDIO-REVIEW.md)
- [Packed assets (.k64z)](PACK.md) · [Controller paks](PAK.md)

## System

- [Threads and scheduling](SCHEDULER.md) ·
  [Emulator notes](EMULATOR-NOTES.md) · [Performance HUD (fps, cpu / rsp / rdp)](PERFHUD.md)

## Compat and comparisons

- [Porting libdragon games](PORTING-LIBDRAGON.md) · [tiny3d compat plan](COMPAT-PLAN.md) · [tiny3d A/B](TINY3D-AB.md) ·
  [Geometry stress A/B](STRESS-AB.md)

## Plans

- [Work plan](WORKPLAN.md) · [Videos](VIDEOS.md)
