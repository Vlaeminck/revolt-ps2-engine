# RE-VOLT PS2 ENGINE (Clean-Room Open-Source Native PS2 Port)

Motor 3D nativo escrito desde cero en **C99** para **PlayStation 2** (`ps2dev` / `PS2SDK` / `gsKit` / `libpad` / `audsrv`), empaquetado como imagen **`.ISO` (ISO-9660) arrancable desde Open PS2 Loader (OPL)** en hardware real (PS2 Slim SCPH-90001) y testeable en emuladores PS2 (**Play!** y **PCSX2**).

## Principios
- **100% Clean-Room / Open Source (MIT):** Todo el motor, los parsers (`.w`, `.prm`, `.ncp`, `.fin`, `.taz`, `parameters.txt`, `.inf`, `.bmp`/`.r2t`), el renderer 3D `gsKit` (`STQ` perspective-correct + clipper 5-planos + 24-bit Z-buffer + `PSMT8` CSM1 CLUT + skybox 6 caras) y la física RC están escritos desde cero.
- **Sin assets ni código con copyright:** Este repositorio contiene únicamente código fuente del motor, tests y herramientas de empaquetado. Para generar el `.ISO`, `tools/pack_iso.py` toma los archivos de datos de una copia legítima de Re-Volt (PC) provista localmente por el usuario (vía `ASSETS_DIR`).

## Estado Actual (`v0.3` — Física 6-DOF + Sprint 1 Completado)
- Arranque nativo ISO-9660 (`SYSTEM.CNF` → `SLHB_000.01;1`) compatible con **OPL** (sin `SifIopReset`) y **Play! 0.72** (lector raw-sector ISO-9660 con fallback RPC).
- Gráficos 640×448 NTSC a **60.0 FPS** (`PSMCT16S` + `PSMZ24` + `PSMT8` cuantizado Median-Cut con color-key Alpha Test), dentro del presupuesto estricto de **4 MB GS VRAM** (`~3.0 MB` usados) y **32 MB EE RAM** (`~3.2–5.8 MB` por pista).
- **Motor de física rígida 6-DOF a 240 Hz (4 sub-steps/frame):** matriz ortonormal 3×3 sin *gimbal lock*, `BODY.Inertia`/`CoM`/`ResMod`, 4 raycasts independientes en el eje local `car->down` con resortes `SPRING { Stiffness, Damping }`, gravedad pura (`2200 u/s²`), peralte completo en el tubo curvo (`67°`), casco rígido de 8 puntos (mundo `.ncp` + instancias `.fin`), tabla completa de 27 materiales (`0..26`) y diferenciación real por auto desde `parameters.txt`.
- Modo Contrarreloj con checkpoints `.taz`, audio SPU2 vía `audsrv` y controles DualShock 2 analógicos/digitales.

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
| **Cuadrado / L2** | Frenar / Reversa |
| **Stick Izquierdo / D-Pad** | Dirección |
| **Círculo** | Freno de mano / Derrape |
| **Triángulo** | Voltear auto manualmente (Flip en el lugar / recuperar) |
| **R1** | Cambiar cámara (`CHASE` / `HOOD` / `HIGH`) |
| **L1 (mantener)** | Vista hacia atrás (`REAR VIEW`) |
| **Select** | Mostrar / ocultar Debug HUD (FPS, RAM, VRAM, Tris, POS) |
| **Start** | Volver al menú (pista, auto y modo `ARCADE` / `SIMULATION`) |

## Documentación Técnica
- [docs/ROADMAP.md](docs/ROADMAP.md) — Roadmap completo hasta `v1.0`.
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — Presupuesto 32 MB EE RAM y 4 MB GS VRAM (`PSMCT16S` + `PSMZ24` + `PSMT8` CSM1).
- [docs/FORMATS.md](docs/FORMATS.md) — Especificación clean-room de formatos Re-Volt.
