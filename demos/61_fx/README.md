# 61 — Fx kit

fx kit: day-night cycle, weather, lens flare and night lights over the demo city.

The sky (k64/fx/sky.h) runs through the 24 hours: horizon / zenith gradient, a sun halo that turns orange at dawn and dusk, stars at night, and the lights it gives the world (sun or moon key light, sky fill, ambient, fog colour). The weather (k64/fx/weather.h) glides between clear, cloudy, fog, rain, storm (lightning) and snow, at random or fixed: overcast greys the sky and dims the sun, fog pulls the fog ramp in, rain and snow fall as particles around the camera. Looking towards the sun gives a lens flare (k64/fx/flare.h) that hides behind buildings. At night (or in fog / rain) the cars light up: white headlights with a beam pool on the road, red tail lights; street lamps glow and light a pool under them (k64/fx/glow.h: additive camera-facing glows + additive ground decals). On a wet road the lights leave streaks.

Controls: stick orbits / zooms the camera, L / R scrub the time. START opens the menu: up / down pick a line, left / right change it (time cycle or fixed, hour, cycle speed, weather random or a fixed preset).

Self-test (CPU): noon sky is blue, midnight sky is dark with stars, the sun is up at noon and down at midnight, the flare finds the sun in the screen centre when looking at it, a storm set at once has full rain and pulls the fog in; the first frame's top row is not black.

## Build and run

`ninja -C build` builds `build/demos/61_fx/61_fx.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
