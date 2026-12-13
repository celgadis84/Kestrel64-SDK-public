# 45 — RDP triangle timing sweep

RDP triangle timing sweep (docs/RDP-MODES.md, "Triangle timing sweep (demo 45)").

Purpose: measure what the RDP itself spends on small triangles, on real hardware and in the emulator, to calibrate the emulator's timing model. No RSP and no CPU in the loop: for every cell (config x size) the whole batch of N triangles is built in an RDRAM buffer first, then ONE DPC_START/END hands it to the RDP and the CPU only waits for the SYNC_FULL interrupt. Around the batch it reads DPC_CLOCK, DPC_PIPEBUSY, DPC_BUFBUSY and DPC_TMEM (deltas) and the CPU count.

Rows (configs): FILL 16bpp; 1-cycle shade (no Z); 1-cycle shade + Z; 1-cycle shade + Z + IM_RD + AA; 1-cycle texture (32x32 RGBA16 in TMEM, bilinear, perspective) + Z; 2-cycle shade + Z; 32bpp 1-cycle shade + Z. 320x240, Z buffer 16 bpp. Columns (sizes), right triangles WxH (W = width of the first line, shrinking to 0, area W*H/2, flat top, vertical left edge, so even a 1-line triangle has pixels): zero (3 vertices on one line: command parsed, no scanline), 2x1, 64x1, 2x2, 4x4, 8x8, 16x16, 32x32, 64x64, and the thin / wide spans 2x16, 64x16, 2x64. Each cell: N triangles (chosen for >= ~20k GCLK), positions spread over the screen on a grid, x shifted by 0.25 px steps, Z decreasing per triangle so every pixel passes the Z test.

Output: ISViewer lines "[45] cfg,size,N,clk,pipe,buf,clk_per_tri_x10,clk_per_line_x10,tmem,us" and paged tables on screen (L/R or D-pad left/right = page, START = run again).

## Build and run

`ninja -C build` builds `build/demos/45_tritiming/45_tritiming.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
