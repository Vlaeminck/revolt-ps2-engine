# Especificación Clean-Room de Formatos Re-Volt (Referencia Pública)

> **Nota legal:** Este documento se basa exclusivamente en la documentación pública de la comunidad de modding de Re-Volt (Re-Volt Wiki, Re-Volt I/O, especificación pública del complemento Blender). No contiene código ni extractos de código fuente propietario.

## 1. Convenciones Globales
- **Endianness:** Little-Endian (coincide nativamente con x86/x64 y PlayStation 2 EE MIPS R5900).
- **Sistema de coordenadas:** Mano derecha:
  - `+X`: Derecha
  - `+Y`: Abajo
  - `+Z`: Adelante
- **Tipos base:** `int32_t`, `uint32_t`, `int16_t`, `uint16_t`, `uint8_t`, `float` (IEEE-754 32-bit).
- **Colores de vértice:** Empaquetados en 32 bits (`BGRA` / `ARGB` según canal de color de vértice; validar mapeo de canales R/G/B/A en Fase 3 con fixtures sintéticos y prueba visual).

---

## 2. `.w` (World — Geometría de Pista)
Archivo binario que almacena toda la geometría visual estática de una pista dividida en cubos espaciales para *frustum culling*.

1. **Cabecera:** `int32_t mesh_count` (cantidad de mallas/cubos visuales).
2. **Array de `mesh_count` mallas:**
   - Esfera envolvente: `float bound_center[3]`, `float bound_radius`.
   - Caja envolvente (AABB): `float bbox_min[3]`, `float bbox_max[3]` (orden Xmin, Xmax, Ymin, Ymax, Zmin, Zmax).
   - Contadores: `int16_t poly_count`, `int16_t vert_count`.
   - **Array de `poly_count` polígonos:**
     - `int16_t type` (bitfield de flags: bit 0 = quad [4 vértices] vs triángulo [3 vértices], bit 1 = double-sided, bit 2 = translúcido, bit 7 = additive, bit 8 = textura animada, bit 9 = sin textura, bit 11 = envmap).
     - `int16_t tpage` (índice de página de textura: `0='a'`, `1='b'`, ..., `9='j'`, `-1`=sin textura).
     - `uint16_t vi[4]` (índices al array de vértices de la malla; en triángulos se usan `vi[0..2]`).
     - `uint32_t color[4]` (color por vértice para Gouraud shading).
     - `float uv[4][2]` (coordenadas de textura normalizadas `[0.0f..1.0f]` por esquina).
   - **Array de `vert_count` vértices:**
     - `float pos[3]` (`x, y, z`)
     - `float normal[3]` (`nx, ny, nz`)
3. **Bloque `BigCubes` (opcional según tamaño de archivo):** Agrupación jerárquica de cubos para culling rápido en dos niveles (`bigcube_count`, esfera/caja + lista de índices a mallas).
4. **Bloque `TexAnim` (opcional):** Animaciones de frames de textura (UVs por cuadro y duración).

---

## 3. `.prm` (Polygon Mesh — Carrocerías, Ruedas y Props)
Formato de malla única (idéntico al cuerpo interno de una malla de `.w`, pero **sin** `mesh_count` ni volúmenes envolventes de cabecera):
1. `int16_t poly_count`, `int16_t vert_count`.
2. `poly_count` polígonos (misma estructura `type`, `tpage`, `vi[4]`, `color[4]`, `uv[4][2]`).
3. `vert_count` vértices (`pos[3]`, `normal[3]`).

*Nota para PS2:* Al cargar un `.prm` calculamos su AABB y esfera envolvente en memoria una sola vez para culling rápido.

---

## 4. `.ncp` (Collision Polyhedra — Colisión Estática)
Almacena la geometría de colisión rígida de pistas y objetos estáticos con una grilla espacial de aceleración.

1. **Cabecera:** `uint16_t poly_count`.
2. **Array de `poly_count` poliedros de colisión:**
   - `uint32_t type` (flags: bit 0 = quad vs triángulo, bit 1 = double-sided).
   - `uint32_t material` (índice de superficie física: asfalto, pasto, hielo, arena, mármol, rebote, etc.).
   - **5 planos** (`Plane[5]`, cada plano = `float normal[3], float dist`):
     - `plane[0]`: Plano de la cara principal (`dot(n, p) + d = 0`).
     - `plane[1..3]` (triángulo) o `plane[1..4]` (quad): Planos laterales perpendiculares a cada arista para test rápido de inclusión punto-en-polígono.
   - **Caja envolvente (AABB):** `float bbox[6]` (`xmin, xmax, ymin, ymax, zmin, zmax`).
3. **Lookup Grid espacial (al final del archivo, presente en `.ncp` de pistas):**
   - `float x_start`, `float z_start` (origen de la grilla en plano horizontal XZ).
   - `float x_size`, `float z_size` (cantidad de celdas en X y Z, guardadas como floats/enteros según cabecera de grilla).
   - `float grid_size` (tamaño de cada celda en unidades Re-Volt).
   - Para cada celda `(ix, iz)`: `uint32_t count` seguido de `count` índices `uint32_t` apuntando al array de poliedros.

---

## 5. Archivos de Texto (`parameters.txt` y `<track>.inf`)
- **Sintaxis:** Pares `CLAVE valor` separados por espacios/tabs, bloques anidados con `{` y `}`, comentarios con `;` hasta fin de línea y cadenas entre comillas `"..."`.
- **`parameters.txt` (por auto):**
  - Identidad y visuales: `Name`, `MODEL 0..N` (rutas a `body.prm`, `wheelfl.prm`, etc.), `TPAGE` (textura `car.bmp`).
  - Física de chasis: `SteerRate`, `SteerMod`, `EngineRate`, `TopSpeed`, `DownForceMod`, `CoM`, `Weapon`, `BODY { Mass, Inertia, Gravity, Hardness, Resistance, AngRes, ResMod, Grip, StaticFriction, KineticFriction }`.
  - 4 bloques `WHEEL 0..3`: `ModelNum`, `Offset1`, `Offset2`, `IsPresent`, `IsPowered`, `IsTurnable`, `SteerRatio`, `EngineRatio`, `Radius`, `Mass`, `Gravity`, `MaxPos`, `SkidWidth`, `ToeIn`, `AxleFriction`, `Grip`, `StaticFriction`, `KineticFriction`.
  - 4 bloques `SPRING 0..3`: `ModelNum`, `Offset`, `Length`, `Stiffness`, `Damping`, `Restitution`.
- **`<track>.inf` (por pista):**
  - `NAME`, `STARTPOS x y z`, `STARTROT float` (`0.0..1.0` en vueltas completas), `STARTGRID`, `FARCLIP`, `FOGSTART`, `FOGCOLOR r g b`, `VERTFOGSTART`, `VERTFOGCOLOR`, `WORLDRGBPER`, `MODELRGBPER`.

---

## 6. Texturas (`.bmp` / `.bmq`)
- BMP sin compresión 24-bit BGR (`256×256` → `196,664 B`; mipmaps `.bmq` `128×128` → `49,208 B`).
- **Color-key:** Píxeles RGB `(0, 0, 0)` representan transparencia en polígonos con cutout/transparencia.
- **Pipeline PS2:** La herramienta `tools/rv_texconv.py` (y/o el loader en tiempo de carga) cuantiza cada página a un formato propio liviano **`.r2t`** (cabecera 16 bytes + paleta 256×RGBA32 adaptada al rango alpha `0..128` del GS + índices 8-bit `PSMT8` alineados a 16 bytes) listo para carga directa a VRAM sin coste de CPU en la PS2.

---

## 7. Plan de Verificación Clean-Room (Fase 3)
1. **Fixtures sintéticos (commitables en `tests/fixtures/`):** Pequeños `.w`, `.prm`, `.ncp`, `.inf`, `parameters.txt` y `.bmp` generados por script con valores conocidos para validar cada campo, byte offset, flags, casos límite y errores de lectura.
2. **Validación opcional sobre assets del usuario:** Test CLI en PC que lee `levels/nhood1` y `cars/rc` desde una ruta externa y verifica que `bytes_read == file_size`, cero overflows, rangos válidos de índices `vi`/`tpage` y lookup grid coherente.
