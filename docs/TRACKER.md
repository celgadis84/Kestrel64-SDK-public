# Reproductor de módulos tracker

Reproductor genérico de módulos tracker para el SDK. Primera fuente: **Impulse Tracker** (IT 2.14 / 2.15).
El diseño (blob propio `K6T1`, canales virtuales, instrumentos con envolventes) deja sitio a XM / S3M / MOD:
solo hace falta un baker nuevo que rellene el mismo blob.

## Reparto de trabajo

| Parte | Quién | Qué |
|---|---|---|
| Baker | host (`tools/k64mod.py`) | IT -> blob `K6T1` (PCM s16 big-endian sin pérdida, patrones compactos, envolventes) |
| Secuenciador | CPU (`src/audio/tracker.c`) | patrones, efectos, envolventes, NNA, fadeout; un paso por tick del módulo |
| Mezcla | RSP (mixer de voces existente) | `k64_tracker_build` escribe registros `k64_mixrec_t`, `k64_kgfx_audio` los mezcla |

No se toca el ucode. El mixer RSP es bit-idéntico a `k64_mixer_run_cpu` (la demo 97 lo comprueba por buffer).

## Uso

```c
k64_tracker_init(&trk, &mixer, 0, K64_MIXER_VOICES, rate);
k64_tracker_play(&trk, blob);            // blob = .k64t horneado
...
n = k64_tracker_build(&trk, recs, MAXREC, buf, frames);   // por buffer de audio
k64_kgfx_audio(&list, recs); k64_kgfx_run(&list); k64_kgfx_wait();
```

CMake: `TRACKERS song=musica.it[:opciones]` en `k64_add_rom` (residente en ROM) o `.k64t` por `ROM_FILES`
(se lee a heap con `k64_pi_read`, útil para módulos grandes con RDRAM extendida).

Herramienta: `tools/k64mod.py info|bake [--stats]|check|synth`. Demo: `demos/97_tracker` (módulo sintético
`synth.it`, un patrón por efecto). Render en host con métricas: `tools/trackerhost/build.sh` (gcc en WSL),
validador de efectos `tools/trackerhost/validate_synth.py`.

## Formato K6T1 (big-endian)

- Cabecera de 192 bytes (velocidad, tempo, volúmenes globales, flags, tablas de órdenes y patrones).
- Muestras: registro de 40 bytes (longitud, bucles, sustain loop, C5 speed, vibrato automático, offset PCM).
- Instrumentos: cabecera de 16 bytes, teclado 120 x (nota, muestra), 3 envolventes de 83 bytes (volumen, pan, tono).
- Patrones dispersos: solo celdas con datos.

## Efectos IT

| Estado | Efectos |
|---|---|
| Soportados | A (velocidad), B (salto de orden), C (salto de fila), D (slide volumen), E/F (portamento, incl. fino/extrafino), G (tone portamento), H/U (vibrato, fino), I (tremor), J (arpegio), K, L, M (vol. canal), N (slide vol. canal), O (offset), Q (retrigger), R (trémolo), S3/S4 (ondas), S6 (retardo fila), S7x (NNA/DCT/DCA/envolventes), S8 (pan), SB (bucle de patrón), SC (corte de nota), SD (retardo de nota), SE (retardo de patrón), T (tempo), V/W (volumen global), X (pan), columna de volumen con memoria; NNA, DCT, DCA, envolventes de volumen/pan/tono, fadeout, bucle sustain, vibrato automático |
| Faltan | filtros resonantes (Z, envolvente de filtro), S9 sonido envolvente, Y (panbrello), P (slide de pan), instrumentos MIDI / plugins, muestras estéreo (se mezclan a mono), ping-pong exacto en sustain |

La mayoría están validados contra el módulo sintético (`validate_synth.py`: ALL OK). La rutina de
descompresión IT (`decompress_it`) no se ha probado con datos comprimidos reales.

## Medidas (mixer a 32 kHz, buffer de 1024 muestras = 32 ms)

Tracker module (Flightcastle, 17 canales, 19 muestras, tempo 111), emulador kestrel64, 60 s con RDRAM devkit:

| Parte | Media por buffer | Máx. | % del tiempo real |
|---|---|---|---|
| Secuenciador + registros (CPU) | 128 - 503 us | 764 us | 0,4 - 1,6 % |
| Mezcla RSP | 382 - 2674 us | 2879 us | 1,2 - 8,4 % |

Referencia CPU (`k64_mixer_run_cpu`) es mucho más cara que el RSP: usar siempre el RSP; el secuenciador
en CPU es barato y no escala con el número de muestras.
Tamaño: 1.465.240 B horneado (s16) frente a 772.338 B del `.it` original (muestras de 8 bit), 1,90x.
Robos de voz con 16 voces: 2-3 en el Flyby (subir `K64_MIXER_VOICES` a 20-24 lo elimina).

## Muestras VADPCM (`bake --adpcm`)

`k64mod.py bake in.it out.k64t --adpcm` (o `TRACKERS name=song.it:--adpcm`) codifica cada muestra como VADPCM
(`K6A1`, 9 B por 16 muestras, 4 predictores) en vez de PCM s16: 3,5x menos RAM de muestras. El PCM sigue siendo
el formato por defecto y su salida no cambia (demo 97 bit-exacta). Reglas del baker: el inicio del bucle se alinea a
16 muestras (silencio antes del ataque), la longitud del bucle se hace multiplo de 16 repitiendo el bucle (corto) o
recortandolo (>= 512 muestras, error de afinacion < 0,5 %); ping-pong ya desplegado; un bucle sustain sin bucle normal
pasa a ser el bucle; con ambos, el bucle sustain se pierde (la nota sigue en el bucle normal tras el key off). El
offset de muestra (Oxx) no se aplica en muestras ADPCM.

El reproductor necesita un conjunto de decodificadores (`k64_tracker_dec_t`, ~8,7 KB cada uno: anillo de 4096
muestras decodificadas del mezclador): `k64_tracker_adpcm(&trk, decs, n)` tras `k64_tracker_init`, `n` = voces + 4
(un decodificador que sono en una lista no se puede reiniciar en la misma lista, asi que una voz que acaba y se
reutiliza en la misma lista toma otro). Sin decodificador libre la nota se pierde (`stats.nodec`). Demo
`98_tracker_adpcm` (el modulo de la 97): RSP == CPU en 1472 de 1472 buffers; SNR contra la version PCM 33 dB.
Modulo real de 15 canales (471 KB de IT/S3M): `.k64t` 876 KB (PCM) -> 184 KB (ADPCM, muestras largas a media
tasa) + 8 KB x (voces + 4) de decodificadores. Coste medido con 16 voces de tracker + 16 de efectos (kestrel64,
buffer de 2048 muestras = 64 ms, 16 voces tracker activas hasta ~15): CPU 1,2 - 1,4 ms (2 %), mezcla RSP 4,7 - 5,6 ms
(8 %) frente a ~2 ms con PCM (el decodificador ADPCM cuesta).

### Voces del mezclador

`K64_MIXER_VOICES` es de compilacion (CMake `-DK64_MIXER_VOICES=n` o `k64_library(lib MIXER_VOICES n)`, toda la
build debe coincidir); el tracker reparte `[first, first + nvoices)` y el resto queda para efectos. Con 32 voces en
un modulo de 15 canales (NNA con colas) hubo 0 robos de voz con 16 de tracker; con 8, 84 robos en 50 s. El coste
RSP es por voz activa (~0,3 ms por voz y buffer de 64 ms), no por voz disponible.

## Importar .mod / .s3m / .xm

`k64mod.py bake song.mod|song.s3m|song.xm out.k64t` (y `info` / `check`) acepta tambien ProTracker, ScreamTracker 3 y FastTracker II:
`tools/k64mod_import.py` (codigo propio a partir de las descripciones publicas de los formatos) lee el modulo y lo convierte al mismo
modelo en memoria que un .it, asi que el blob K6T1 y el reproductor no cambian. Conversion: notas reubicadas a notas IT (C-2 de MOD,
C-4 de S3M y de XM = C-5 IT), arrastre / afinacion relativa de la muestra a su C5 speed, efectos mapeados al juego IT (MOD y XM: 0xy a J,
1 a F, 2 a E, 3 a G, 4 a H, 5 a L, 6 a K, 7 a R, 8 a X, 9 a O, A a D, B, D a C en binario, F a A / T, Exy a S o F / E / D finos, Q; XM tambien
G a V (x2), H a W, P, R a Q, T a I, K a note off, X1 / X2 a F / E extrafinos), columna de volumen de XM, envolventes de volumen / panning,
sustain, bucle, fadeout y mapa de teclas de los instrumentos XM; MOD / S3M en modo muestras con deslizamientos Amiga y efectos viejos.
Sin equivalente (se descartan): filtro E0x, invert loop EFx, Lxx / Yxy de XM, memorias de efecto distintas de IT. Muestras 8 bit a s16 (<< 8,
exacto), XM en delta decodificado, S3M estereo a mono. Test con modulos sinteticos generados por el propio test (sin datos de terceros):
`tools/test/test_k64mod_import.py`.

## Pendiente (TODO)

- Muestras s8 / ADPCM leídas por el mixer RSP (el mixer solo lee s16 hoy; el baker guarda s16 y dobla el tamaño).
- ~~Bakers XM, S3M y MOD sobre el mismo blob~~: hecho, ver "Importar .mod / .s3m / .xm".
- Probar `decompress_it` con muestras IT comprimidas reales.
- Más voces por defecto (20-24) o robo más inteligente.
- Filtros IT (Z / envolvente de filtro), panbrello, estéreo real.
