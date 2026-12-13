// kestrel64-sdk — K64V source on the SD card: k64_sd_pread / k64_sd_pread_async hooks.
#include <k64/video.h>
#include <k64/sd.h>

static bool sd_read(void *ctx, void *dst, u32 pos, u32 len) {
  return k64_sd_pread((k64_sdfile_t *)ctx, dst, pos, len) == len;
}

static bool sd_read_async(void *ctx, void *dst, u32 pos, u32 len) {
  return k64_sd_pread_async((k64_sdfile_t *)ctx, dst, pos, len);
}

void k64_video_use_sd(k64_video_t *v, void *sdfile) {
  v->read = sd_read;
  v->read_async = sd_read_async;
  v->read_ctx = sdfile;
}
