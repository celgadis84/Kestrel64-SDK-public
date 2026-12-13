# Performance HUD

`k64/perfhud.h`: a frame-rate line for any program. Frames per second, frame time and how the
frame splits between the CPU, the RSP and the RDP, averaged over a short window. It costs a few
COP0 Count reads per frame and one short text line.

## Use

```c
k64_perfhud_enable(true);                      // or build with -DK64_PERFHUD=1

// around the places the CPU waits (optional, gives the cpu figure and the waits):
u32 t = k64_perfhud_wait_begin();
k64_rsp_wait(...);
k64_perfhud_wait_end(t, K64_PERFHUD_WAIT_RSP); // RSP, RDP, VI or OTHER
k64_perfhud_rsp_poll(true);                    // RSP busy time from SP_STATUS looks

// once per shown frame:
static char line[48];
if (k64_perfhud_frame(500)) k64_perfhud_format(line, sizeof line);
k64_perfhud_draw_fb_box(fb, 8, 8, 0, 0xFFC1, 1, line);   // CPU, 8x8 font, over the finished picture
```

The line reads `20.7 fps 48.2ms c23 r12 d25`: frames per second, ms per frame, then cpu, rsp and
rdp ms per frame. `k64_perfhud_stats()` gives the numbers, including the waits by kind, for a
custom line.

## Figures

- **cpu**: frame time minus the waits reported with `k64_perfhud_wait_end`.
- **rsp**: time the RSP was running, from `SP_STATUS` looks (`k64_perfhud_rsp_poll`). A halt seen
  at the end of a wait counts as running until then, one seen in passing counts half-way. It is 0
  if the program never polls.
- **rdp**: frame time x `DPC_PIPEBUSY / DPC_CLOCK`. The 24-bit counters wrap in about 0.27 s, so
  `k64_perfhud_frame` samples them every frame.

## Drawing

- `k64_perfhud_draw_fb` / `k64_perfhud_draw_fb_box` write the text with the SDK's 8x8 font
  straight into a 16-bit surface and write the rows back from the data cache. Call them after
  the frame's RDP work is done.
- To draw through the RSP instead, give the line to `k64_font_draw` between `k64_font_target`
  calls, as the last thing in the frame's list.
