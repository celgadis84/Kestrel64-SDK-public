# 104 — Open city

open city (showcase): a 5 x 5 grid of blocks cut by a ring and four avenues, with office towers of glass, brick and plastered blocks, a plaza with a fountain, two parks, street lamps and traffic lights at every inner crossing. Ten cars drive the grid on the right-hand lane (k64/vehicle.h arcade model), stop at red lights and behind each other, turn at random and get unstuck; eight pedestrians (demo 102's soldier rig) walk round the blocks and are knocked down by fast cars. The player walks (over-the-shoulder camera, k64/cam/tps.h) and can take any car (B): driving uses the chase camera (k64/cam/chase.h) pulled in by walls. Static collision is k64/col/city.h (boxes in a sector grid, flat ground), the moving actors meet in the spatial hash of k64/col/hash.h. At night the lamps light the streets (RSP point lights on the asphalt and pavements), headlights and windows glow.

Controls on foot: stick move (camera relative), C buttons orbit, B take the nearest car. Driving: stick steer, A throttle, Z brake / reverse, R handbrake, C-down horn, C-left / C-right paint colour (every car starts with a random one), B get out. C-up tapped: first-person view on / off (eyes on foot, hood camera when driving; held on foot it still tilts the orbit camera). A lens flare follows the sun when it is on screen (k64/fx/flare.h). D-pad left / right time of day, D-pad up weather, START autopilot (on at boot: walks to the car, drives a while, gets out, walks, again).

Self-test (CPU): city grid built, ground / pavement / wall rays, a car settles on its wheels and accelerates, hash pairs, traffic light cycle, chase camera pulled in by a wall, soldier clips and scale, engine sound; on the first frame the city is drawn.

## Build and run

`ninja -C build` builds `build/demos/104_city/104_city.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
