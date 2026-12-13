# 58 — Vehicle kits

vehicle kits (k64/vehicle.h) on a static mesh (k64/col/mesh.h): rolling ground, a walled arena around a central block and a jump ramp. Two cars lap it by themselves: a red arcade car (Ridge Racer style, k64/veh/arcade.h) and a blue simulation car (Gran Turismo style, k64/veh/sim.h: tyres, engine, gearbox). The chase camera (k64/cam/chase.h) follows one.

Stick: steer the followed car (A gas, B brake, R handbrake; hands off = autopilot). L: switch car.

## Build and run

`ninja -C build` builds `build/demos/58_vehicle/58_vehicle.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
