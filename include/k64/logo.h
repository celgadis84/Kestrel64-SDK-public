// kestrel64-sdk — the Kestrel64 boot logo (src/logo, docs/LOGO.md).
//
// k64_add_rom links a boot logo into every ROM and crt0 plays it before main() through
// k64_logo_play (opt out per ROM with NO_LOGO, or for the whole build with -DK64_LOGO=OFF).
// Two variants:
//   2D (default)  relief lit per pixel by the RDP, ~5 s, ~21 KB of ROM (src/logo/logo2d.c)
//   3D            a coin with the same relief, reflections and a mirror floor (kgfx), ~6 s, ~29 KB
//                 of ROM (src/logo/logo3d.c); per ROM k64_add_rom(... LOGO3D), for the whole
//                 build -DK64_LOGO_3D=ON
// Each takes the display, RDP, RSP and AI (START, A or B skips) and gives every memory zone
// back when it returns.
#pragma once

// Called by the runtime before main (blocking): the variant linked into the ROM. Not linked
// into NO_LOGO ROMs.
void k64_logo_play(void);
// The 2D logo (object library k64_logo2d), callable directly (demos/00_boot_logo_2d).
void k64_logo2d_play(void);
// The 3D logo (object library k64_logo3d), callable directly (demos/00_boot_logo_3d).
void k64_logo3d_play(void);
