# Arquitectura del Motor — RE-VOLT PS2 ENGINE

## 1. Hardware Objetivo y Restricciones

- **Consola:** PlayStation 2 Slim (ej. SCPH-90001), arrancando `.ISO` desde **Open PS2 Loader (OPL)** vía SMB (`cdrom0:\`).
- **CPU (Emotion Engine — MIPS R5900 @ 294.912 MHz):**
  - FPU hardware exclusivamente **single-precision (`float` de 32 bits)**. `double` se emula por software y está **prohibido** en todos los hot paths (`render/`, `physics/`, `math/`). Usar siempre sufijo `f` en literales (`1.0f`) y funciones `sinf`, `cosf`, `sqrtf`, `fabsf`, `atan2f`.
  - Alineación de memoria estricta de **16 bytes** (`__attribute__((aligned(16)))`) para vectores/matrices SIMD/VU0 y **64 bytes** (`__attribute__((aligned(64)))`) para buffers de transferencia DMA (línea de caché D-cache del EE = 64 bytes).
- **RAM Principal (EE):** **32 MB** totales (~28–29 MB utilizables tras kernel + PS2SDK + stacks).
- **VRAM (Graphics Synthesizer):** **4.0 MB** exactos (`4,194,304` bytes) compartidos entre Framebuffers, Z-Buffer, texturas y tablas CLUT.
- **IOP (I/O Processor):** Maneja lectura CDVD (`cdrom0:`), DualShock 2 (`sio2man` + `padman`) y audio SPU2 (`audsrv`).

---

## 2. Presupuesto de Memoria Principal (32 MB EE RAM)

El motor utiliza **arenas de memoria estáticas / preasignadas** (`permanent_arena` + `level_arena`) para garantizar **cero `malloc`/`free` dentro del bucle de 60 FPS** y eliminar fragmentación al cambiar de pista o auto.

| Arena / Región | Presupuesto | Referencia medida en assets reales (`nhood1` + `rc`) |
| :--- | :---: | :--- |
| Kernel PS2 + PS2SDK + binario `.ELF` + stacks | ~3.0 MB | Ejecutable `SLHB_000.01` + IRX embebidos/cargados. |
| `level_arena` — Geometría de pista (`.w`) | ~2.5 MB | `Nhood1.w` = **832 KB** en disco; expandido a buffers alineados. |
| `level_arena` — Colisiones (`.ncp` + Lookup Grid) | ~1.0 MB | `nhood1.ncp` = **363 KB** en disco. |
| `level_arena` — Vehículos (`.prm` cuerpo + ruedas) | ~0.5 MB | `rc`: `body.prm` (10.6 KB) + 4 ruedas (51 KB) ≈ **62 KB/auto**. |
| `level_arena` — Caché RAM de texturas `PSMT8` + CLUT | ~2.0 MB | 10 páginas pista + auto + skybox + HUD ≈ **~1.0–1.5 MB**. |
| Buffers DMA / `gsKit` double-buffered GIF packets | ~2.0 MB | Dos colas alternadas (CPU llena N mientras DMA envía N-1). |
| Audio SFX / motor (`audsrv` / SPU2) | ~1.5 MB | Efectos cortos (motor, choque, UI). |
| Estado de juego, física y margen de seguridad | ~2.5 MB | Estructuras fijas. |
| **Total estimado / Margen libre** | **~15.0 MB / ~17.0 MB libres** | Amplio margen para pistas grandes y futuros oponentes. |

---

## 3. Presupuesto de VRAM del Graphics Synthesizer (4.0 MB exactos)

### Decisión de Framebuffer y Z-Buffer (`640×448` NTSC, 60 FPS)
- **2× Framebuffers `GS_PSM_CT16S`** (16-bit con dithering por hardware del GS):
  `2 × 640 × 448 × 2 B = 1,146,880 B` (**~1.09 MB**)
- **1× Z-Buffer `GS_PSMZ_24`** (24-bit en almacenamiento de 32-bit, alta precisión contra Z-fighting en pistas amplias):
  `640 × 448 × 4 B = 1,146,880 B` (**~1.09 MB**)
- **VRAM libre fija para texturas + CLUTs:** **`1,900,544 B` (~1.81 MB)**

### Estrategia de Texturas: CLUT 8-bit (`GS_PSM_T8`) sin Thrashing por Cuadro
Cada página de Re-Volt es un `.bmp` de `256×256` 24-bit (`196 KB` en disco). Cuantizada a **8-bit indexado (`PSMT8`)** con paleta `RGBA32` de 256 entradas (`GS_PSM_CT32`, alpha GS en rango `0..128`, color-key `#000000` → alpha `0`):
- **1 página 256×256 `PSMT8` + CLUT:** `65,536 + 1,024 = 66,560 B` (**~65 KB**).
- **10 páginas de pista (`a..j`):** `10 × 65 KB = 650 KB`.
- **1 textura de auto (`256×256`):** `65 KB` (hasta 4 autos = `260 KB`).
- **6 caras de skybox (`128×128` `PSMT8`):** `6 × (16 KB + 1 KB) = 102 KB`.
- **Fuente HUD + FX (`256×256` `PSMT8`):** `65 KB`.
- **Total residente simultáneo en VRAM:** **~882 KB – 1.08 MB** (sobre `1.81 MB` disponibles → **~730 KB de holgura**).

**Impacto de rendimiento:** Durante el gameplay no se transfiere ninguna textura por DMA por cuadro; el renderer solo ordena/agrupa draw calls por `tpage` para reducir cambios de registro `TEX0` y maximizar la caché interna de texturas del GS. Para pistas custom con >16 páginas se mantendrá un mecanismo LRU de respaldo.

---

## 4. Fronteras Modulares (Preparado para `/teamwork`)

```text
src/
├── common/     # Sin dependencias PS2. Tipos, RV_ALIGN(16), rv_math (float32), rv_arena.
├── platform/   # API estable platform.h -> backends ps2/ (gsKit, libpad, cdrom0:, audsrv) y host/.
├── formats/    # 100% C99 portable (compila igual en PC host y PS2 EE). Solo recibe buffers/streams.
├── render/     # Consume structs de formats/ y emite primitivas vía platform/ps2 + gsKit.
├── physics/    # 100% C99 portable. Consume ncp_collision + params_car; testable en host.
└── game/       # Orquesta estados (Boot -> Menú -> Carrera/Contrarreloj -> Debug HUD).
```

### Reglas de Dependencia
1. `formats/` y `physics/` **nunca** incluyen headers de `PS2SDK` ni `gsKit`; deben compilar limpio con `gcc -std=c99 -Wall -Wextra -Werror` en PC.
2. Todo acceso a disco pasa por `platform/vfs.h` (`cdrom0:\...;1` en PS2, filesystem normal en Host), manejando nombres cortos ISO-9660 y mayúsculas/minúsculas de forma transparente.
3. El empaquetado `.ISO` siempre incluye `SYSTEM.CNF` apuntando a `cdrom0:\SLHB_000.01;1` (compatible con OPL SMB/USB/HDD y PCSX2).
