# 54 — RDP timing for calibration

RDP timing for calibration (docs/RDP-MODES.md, "RDP timing ROM (demo 54)").

Replaces the 45_tritiming numbers for calibration: several batch sizes per cell (slope + intercept instead of one N), separate height and width sweeps, repeats, DPC_STATUS per batch, and the CSV written to the flashcart SD (RDPTIME.CSV) so nothing is transcribed from photos.

Every batch is built in RDRAM by the CPU and handed to the RDP with ONE DPC_START/END; the CPU only waits for the SYNC_FULL interrupt and reads DPC_CLOCK (and PIPEBUSY / BUFBUSY / TMEM) before and after. A batch is: setup (sync pipe, colour + Z image, scissor, modes) + N primitives + SYNC_FULL. N = 0 gives the base cost of the setup + SYNC_FULL. The colour and Z buffers are cleared (untimed) before every batch, so every batch draws the same pixels.

Configs (tags as in the 45 / emulator CSV): FILL (rectangles only: FILL triangles hang the RDP on HW), 1C, 1C+Z, 1C+Z+AA, 1C TEX+Z, 2C TEX+Z, 2C+Z, 32B 1C+Z (triangles), TEXRECT 1C and COPY (texture rectangles, 32x32 RGBA16 in TMEM, wrapped). 320x240, Z 16 bpp. Everything but 32B is drawn into the framebuffer that is shown next; 32B draws into an offscreen 32 bpp buffer. Triangles are right triangles WxH (first line W wide, shrinking to 0, vertical left edge, x shifted by 0.25 px steps, Z decreasing so every pixel passes); rectangles are WxH. Cells (W,H): height sweep H = 1..64 at W = 2, 16, 64 and width sweep W = 2..128 at H = 1, 16, 64 (33 distinct cells). Per cell: N = 0, n, 2n, 3n (n for ~20k clk), 5 repeats, interleaved.

Output, one row per batch: build,config,prim,W,H,N,rep,clk_delta,dpc_status_pre, dpc_status_post,clk_per_prim,pipe_delta,buf_delta,tmem_delta,cpu_us to RDPTIME.CSV (root of the SD, when there is one) and to ISViewer prefixed "T54,". Final line "T54,END,<rows>,<sd state>". The screen shows progress, then per config the intercept and the slope (clk per primitive, medians) of a few cells. START runs it again.

## Build and run

`ninja -C build` builds `build/demos/54_rdptiming/54_rdptiming.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
