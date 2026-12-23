# RE-VOLT PS2 ENGINE (Clean-Room Open-Source Native PS2 Port)

Motor 3D nativo escrito desde cero en **C99** para **PlayStation 2** (`ps2dev` / `PS2SDK` / `gsKit` / `libpad` / `audsrv`), empaquetado como imagen **`.ISO` (ISO-9660) arrancable desde Open PS2 Loader (OPL)** en hardware real (PS2 Slim SCPH-90001) y testeable en emuladores PS2 (**Play!** y **PCSX2**).

## Principios
- **100% Clean-Room / Open Source (MIT):** Todo el motor, los parsers (`.w`, `.prm`, `.ncp`, `.fin`, `.taz`, `parameters.txt`, `.inf`, `.bmp`/`.r2t`), el renderer 3D `gsKit` (`STQ` perspective-correct + clipper 5-planos + 24-bit Z-buffer + `PSMT8` CSM1 CLUT + skybox 6 caras) y la física RC están escritos desde cero.
- **Sin assets ni código con copyright:** Este repositorio contiene únicamente código fuente del motor, tests y herramientas de empaquetado. Para generar el `.ISO`, `tools/pack_iso.py` toma los archivos de datos de una copia legítima de Re-Volt (PC) provista localmente por el usuario (vía `ASSETS_DIR`).

## Estado Actual (`v0.7` — EE Turbo VU0 `COP2` + Outcode/Backface Pre-Clip + IA `.fan` Inteligente + VRAM LRU)
- **Aceleración Hardware Emotion Engine (`rv_render_ps2.c` + `rv_physics.c`):**
  - Transformación matricial de vértices en **VU0 Macro-Mode (`COP2` inline ASM: `lqc2`/`vmulax`/`vmadday`/`vmaddaz`/`vmaddw`/`sqc2`)** en hardware PS2.
  - **6-bit Cohen-Sutherland Frustum Outcodes** (rechazo/aceptación trivial en O(1)) + **Back-Face Culling en espacio de vista ANTES del clipper de 5 planos**, culling de skidmarks por frustum/distancia (128 máx.), *far-clip* adaptativo (`6500 u` con 5–8 autos) y **Car LOD en 3 niveles** (`<900 u` completo, `900–1900 u` body+ruedas, `>1900 u` body).
  - Física optimizada **`PH`**: caché *broad-phase* de `.fin` por auto (O(1) fuera de props) + física IA escalonada (120 Hz + casco ágil de 4 esquinas cuando van derechos, manteniendo 240 Hz completos para el jugador).
- **IA Inteligente en `.fan` (`fan_fob.c` + `rv_ai.c`):** corrección de los offsets reales `+4 racing_line` / `+8 start_dist`, seguimiento monotónico del grafo con margen de pista (`22%..78%`), protección contra saltos a calles paralelas, recuperación anti-atasco y **`POS 1/8`** exacto por `start_dist`.
- **Streaming Dinámico de Texturas en GS VRAM (`rv_vram.c` + pool LRU 20×256 + 4×128):** techo fijo de **`3,608 / 4,096 KB`** (`488 KB` libres siempre!), **`0 KB/frame` DMA y `0` desalojos** con hasta **8–10 autos simultáneos** + **Monitor `HW PROFILER`** en vivo (`Select` → `OFF / COMPACT / HW PROFILER`).
- **Catálogo completo (`~38.5 MB` `.ISO`, `1,224` nodos):** las **18 pistas jugables** y **34 autos seleccionables** completos con suspensión visual (`AXLE`/`SPRING`/`PIN`/`SPINNER`), antena RC flexible (`Aerial.m`), marcas 3D de derrape (`256` segs), personalidad Eléctrico vs *Glow*, volteo animado (`Triángulo`), impactos `1/Mass` y pickups `.fob` con 6 power-ups (`L2`).

## Cómo compilar y generar tu `.ISO` para OPL / Emuladores

1. **Verificar entorno (WSL2 `Ubuntu-PS2` + `ps2dev` + `xorriso` + `Pillow`):**
   ```powershell
   .\build.bat -CheckEnv
   ```
2. **Correr suite de tests en PC (formatos + física + regresión de colisiones):**
   ```powershell
   .\build.bat -Target host-test
   ```
3. **Compilar `SLHB_000.01`, empaquetar `dist\REVOLT_PS2.iso` y copiar a OPL (`C:\PS2SMB\DVD\`):**
   ```powershell
   .\build.bat -Target all -DeployOPL
   ```
4. **Probar en PCSX2** (requiere dump de BIOS de tu propia PS2) o **Play! 0.72** (sin BIOS):
   ```powershell
   .\build.bat -Target iso -RunPCSX2
   ```
5. **Indicar tu carpeta de assets de Re-Volt (PC) y elegir pistas/autos:**
   Pasá `ASSETS_DIR`, `TRACKS` y `CARS` al `Makefile`:
   ```bash
   make iso ASSETS_DIR=/ruta/a/tu/revolt TRACKS="nhood1,market2,muse2,garden1,ship1" CARS="rc,adeon,toyeca,cougar,mouse,volken"
   ```

## Controles DualShock 2
| Botón | Acción |
| :--- | :--- |
| **X / R2** | Acelerar |
| **Cuadrado** | Frenar / Reversa |
| **Stick Izquierdo / D-Pad** | Dirección |
| **Círculo** | Freno de mano / Derrape |
| **L2** | Disparar / usar Power-Up activo |
| **Triángulo** | Volteo manual animado (Flip 6-DOF / recuperar) |
| **R1** | Cambiar cámara (`CHASE` / `HOOD` / `HIGH`) |
| **L1 (mantener)** | Vista hacia atrás (`REAR VIEW`) |
| **Select** | Ciclar HUD Hardware (`OFF` → `COMPACT` → `HW PROFILER` EE/GS/VRAM/DMA) |
| **Start** | Volver al menú (pista, auto, modo `ARCADE`/`SIM` y grilla hasta `8 CARS`) |

## Documentación Técnica
- [docs/ROADMAP.md](docs/ROADMAP.md) — Roadmap completo hasta `v1.0`.
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — Presupuesto 32 MB EE RAM y 4 MB GS VRAM (`PSMCT16S` + `PSMZ24` + `PSMT8` CSM1).
- [docs/FORMATS.md](docs/FORMATS.md) — Especificación clean-room de formatos Re-Volt.
