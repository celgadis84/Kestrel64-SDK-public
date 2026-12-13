# 59 — City kit

city kit (k64/col/city.h) + actor hash (k64/col/hash.h): a 6x6 block town of box buildings over a flat ground plane. Eight arcade cars (k64/veh/arcade.h) drive the road grid on the right lane, picking a random turn at each crossing and braking for the car ahead; pedestrians walk around the blocks and get knocked over by cars. The spatial hash, rebuilt every frame, gives car-car and car-pedestrian pairs; buildings are pushed out by the sector grid. The chase camera follows car 0.

Stick: steer car 0 (A gas, B brake, R handbrake; hands off = autopilot). L: follow next car.

## Build and run

`ninja -C build` builds `build/demos/59_city/59_city.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
