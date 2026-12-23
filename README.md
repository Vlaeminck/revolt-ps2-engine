# RE-VOLT PS2 ENGINE (Clean-Room Open-Source Native PS2 Port)

Motor 3D nativo escrito desde cero en **C99** para **PlayStation 2** (`ps2dev` / `PS2SDK` / `gsKit` / `libpad` / `audsrv`), empaquetado como imagen **`.ISO` (ISO-9660) arrancable desde Open PS2 Loader (OPL)** en hardware real (PS2 Slim SCPH-90001) y testeable en emuladores PS2 (**Play!** y **PCSX2**).

## Principios
- **100% Clean-Room / Open Source (MIT):** Todo el motor, los parsers (`.w`, `.prm`, `.ncp`, `.fin`, `.taz`, `parameters.txt`, `.inf`, `.bmp`/`.r2t`), el renderer 3D `gsKit` (`STQ` perspective-correct + clipper 5-planos + 24-bit Z-buffer + `PSMT8` CSM1 CLUT + skybox 6 caras) y la física RC están escritos desde cero.
- **Sin assets ni código con copyright:** Este repositorio contiene únicamente código fuente del motor, tests y herramientas de empaquetado. Para generar el `.ISO`, `tools/pack_iso.py` toma los archivos de datos de una copia legítima de Re-Volt (PC) provista localmente por el usuario (vía `ASSETS_DIR`).

## Estado Actual (`v0.5` — Esencia de Re-Volt: Antenas, Suspensión Visual, Derrapes, Personalidad, Power-Ups y 2 Autos IA)
- **Catálogo completo empaquetado (`~38.5 MB` `.ISO`, `1,224` nodos):** las **18 pistas jugables** (13 de carrera + *Stunt Arena* + 4 *Battle Arenas*) y los **34 autos seleccionables**, con caché de texturas `build/r2t_cache/` y cuantización multi-core en `tools/pack_iso.py`.
- **Autos visualmente completos (`RC Bandit` y los 34 autos):** brazos/ejes (`AXLE`), resortes helicoidales comprimibles (`SPRING`), pines (`PIN`), `SPINNER` animado (*Bertha Ballistics*, *Panga*, *Clockwork*) y **antena RC flexible con física de péndulo-resorte** (`Aerial.m` + `Aerialt.m`).
- **Marcas dinámicas de derrape 3D (*Skidmarks*):** buffer circular de `256` segmentos en GS con intensidad progresiva según giro/frenado/derrape y color por superficie (asfalto, tierra, pasto, hielo).
- **Personalidad real por auto (`Class 0` Eléctrico vs `Class 1` Glow + `Under*`/tracción/peso):** entrega instantánea en eléctricos vs curva de RPM *spool* en motores *Glow*, sobreviraje vivo en RWD (*Pest Control*) vs neutro 4WD (*Toyeca*), volteo manual **animado** (`Triángulo`) e impulsos 6-DOF escalados por **`1 / Mass`** e `I^-1`.
- **Pickups `.fob` (`oid=30`), 6 Power-Ups y 2 Autos IA (`.fan`):** rayos flotantes giratorios con ruleta y disparo en **`L2`** (Batería Turbo, Cohete Firework, Globo de Agua, Mancha de Aceite, Onda de Choque y Estrella Escudo) + **2 rivales IA** simultáneos corriendo con el **mismo motor 6-DOF**, colisión elástica auto-contra-auto y toggle `OPPONENTS : < 2 AI | SOLO >`.
- **Rendimiento & Presupuesto Hardware PS2:** 640×448 NTSC a **60.0 FPS**, culling jerárquico `BigCubes` en 2 niveles (-69% meshes), dentro de **4 MB GS VRAM** (`≤ 3.19 MB` con 3 autos simultáneos!) y **32 MB EE RAM** (`2.1–5.8 MB` por pista).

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
| **Select** | Mostrar / ocultar Debug HUD (FPS, RAM, VRAM, Tris, POS) |
| **Start** | Volver al menú (pista, auto, modo `ARCADE`/`SIM` y `2 AI`/`SOLO`) |

## Documentación Técnica
- [docs/ROADMAP.md](docs/ROADMAP.md) — Roadmap completo hasta `v1.0`.
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — Presupuesto 32 MB EE RAM y 4 MB GS VRAM (`PSMCT16S` + `PSMZ24` + `PSMT8` CSM1).
- [docs/FORMATS.md](docs/FORMATS.md) — Especificación clean-room de formatos Re-Volt.
