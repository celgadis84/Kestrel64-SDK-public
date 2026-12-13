# 17 — Time base and polled deadline timers

time base and polled deadline timers: a self-test (Count wrap, one-shot, periodic phase, overruns, ordering, callbacks that stop/start timers), then three periodic timers driving on-screen counters from the main loop.

## Build and run

`ninja -C build` builds `build/demos/17_timers/17_timers.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
