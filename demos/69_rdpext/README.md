# 69 — RDP commands from another producer

k64_rdp_ext_begin / k64_rdp_ext_end. Self-test: the CPU fills band 0 of a small image, then reserves room in the RDP ring and lets the RSP DMA engine write a SYNC_PIPE + fill colour + band 1 rectangle there from DMEM (as an RSP task would), then fills band 2 itself through the state helpers after k64_rdp_forget. Repeated with the reservation at every cursor position near the end of a ring block (so it also starts a new block) and with fewer words used than reserved.

## Build and run

`ninja -C build` builds `build/demos/69_rdpext/69_rdpext.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
