# RE-VOLT PS2 ENGINE — Roadmap hacia v1.0

Hoja de ruta por sprints verificables para el motor nativo open-source *clean-room* de Re-Volt en PlayStation 2 (`ps2dev` / `PS2SDK` / `gsKit` / `libpad` / `audsrv`).

```mermaid
flowchart LR
    MVP["v0.1 MVP ✅<br/>5 pistas, 6 autos, Skybox,<br/>instancias .fin, .taz, Play! OK"] --> S1
    S1["Sprint 1 (v0.2) ✅<br/>Colisiones .ncp de instancias,<br/>terreno inclinado (roll/pitch),<br/>chasis 5-puntos, cámara anti-pared"] --> S2
    S2["Sprint 2 (v0.4)<br/>Catálogo completo (19 pistas,<br/>34 autos) + BigCubes culling<br/>+ menú paginado y tuning 60 FPS"] --> S3
    S3["Sprint 3 (v0.6)<br/>Audio .wav original en<br/>SPU2 ADPCM (24 canales HW)<br/>+ derrape/motor/UI/choque"] --> S4
    S4["Sprint 4 (v0.8)<br/>Modo Carrera con IA (.fan)<br/>4-6 autos en pista, 3-2-1-GO,<br/>colisión auto-auto, posiciones"] --> S5
    S5["Sprint 5 (v0.9)<br/>Objetos .fob y Armas/Pickups<br/>(Turbo, Cohete, Bomba, Aceite,<br/>Rayo, Estrella) + partículas"] --> S6
    S6["Sprint 6 (v1.0 Final)<br/>Memory Card mc0: (récords),<br/>Reversed/Mirrored, vibración DS2,<br/>Release Open-Source"]
```

## Estado de Sprints

| Sprint | Versión | Estado | Entregables Clave | Presupuesto RAM / VRAM |
| :--- | :---: | :---: | :--- | :--- |
| **MVP Base** | `v0.1` | ✅ Completado | Arranque nativo ISO-9660 (`SLHB_000.01`), `gsKit` 640×448 `PSMCT16S` + `PSMZ24` + `PSMT8` CSM1, clipper 5-planos, 5 pistas, 6 autos, skybox 6 caras, instancias `.fin`, checkpoints `.taz`, DualShock 2 y audio `audsrv`. | `3.1–5.1 MB` EE Arena / `2.9–3.0 MB` GS VRAM |
| **Sprint 1** | `v0.2–v0.3.1` | ✅ Completado | Colisionadores `.ncp` en instancias `.fin`, física rígida 6-DOF a 240 Hz con raycasts locales `car->down` (peralte `67°` en tubo), 27 materiales reales (`0..26`), volteo manual (`Triángulo`), vista trasera (`L1`) y modos `ARCADE`/`SIMULATION`. | `3.1–5.8 MB` EE Arena / `2.9–3.0 MB` GS VRAM |
| **Sprint 2** | `v0.4` | ✅ Completado | Catálogo completo (**18 pistas jugables + 34 autos**, `38.02 MB` `.ISO`, caché paralelo `.r2t`), culling jerárquico `BigCubes` en 2 niveles (-69% meshes testeados), menú paginado (`L1`/`R1` ±5) con barras `SPD/ACC/WGT` y verificación `658/658`. | `2.1–5.8 MB` EE Arena / `2.7–3.0 MB` GS VRAM |
| **Esencia Re-Volt** | `v0.5` | ✅ Completado | Autos completos (`AXLE`/`SPRING`/`PIN`/`SPINNER` + antena RC flexible `Aerial.m`), marcas 3D de derrape (`256` segs), personalidad Eléctrico vs *Glow* + `Under*` (*Pest Control* vs *Toyeca*), volteo animado (`Triángulo`), impactos `1/Mass`, pickups `.fob` + 6 power-ups (`L2`) y 2 autos IA en `.fan` con colisión auto-vs-auto (`700/700` ISO OK). | `2.1–5.8 MB` EE Arena / `2.8–3.19 MB` GS VRAM (3 autos!) |
| **VRAM LRU + 8 Autos + Profiler** | `v0.6` | ✅ Completado | Caché Dinámico LRU en GS VRAM (20 slots `256×256` + 4 `128×128`, techo fijo **`3,608 / 4,096 KB`**, **`0 KB/f` DMA** para 8–10 autos y desalojo LRU automático para >10!), culling direccional de skybox + props + Car Distance LOD, carreras de hasta **8 autos (`1 + 7 AI`)** y **Monitor Hardware PS2 Real** en HUD (CPU EE `ms`/`%`, VRAM LRU, GIF `Os_Queue`). | `2.1–6.8 MB` EE Arena / **`3,608 KB` fijos** GS VRAM (8+ autos!) |
| **EE Turbo VU0 + IA `.fan`** | `v0.7` | ✅ Completado | Transformación 3D en **VU0 Macro-Mode (`COP2`)**, *outcodes* 6-planos + *back-face culling* pre-clip, culling de skidmarks, *far-clip* adaptativo, Car LOD 3 niveles, *broad-phase* `.fin` + física IA 120 Hz, y corrección total de offsets `.fan` (`+4/+8`) + IA monotónica + `POS 1/8` por `start_dist`. | `2.1–6.8 MB` EE Arena / **`3,608 KB` fijos** GS VRAM |
| **Sprint 3** | `v0.8` | ⏳ Próximo | Conversión `.wav → PS2 ADPCM` y reproducción por hardware en SPU2 (24 canales con pitch dinámico por RPM, derrapes, choques y UI). | `~500 KB` SPU2 RAM |
| **Sprint 4** | `v0.8` | ⏳ Planificado | Parser `.fan` para IA, 4–6 autos simultáneos, colisión auto-contra-auto, semáforo `3-2-1-GO!`, HUD de posición y resultados de carrera. | `+260 KB` VRAM / `+250 KB` EE |
| **Sprint 5** | `v0.9` | ⏳ Planificado | Parser `.fob`, carga de `models/*.m`, armas/pickups clásicos y partículas 2D en GS. | `+65 KB` VRAM / `+400 KB` EE |
| **Sprint 6** | `v1.0` | ⏳ Planificado | Guardado de récords en Memory Card (`mc0:/REVOLTPS2/`), modo Reversed/Mirrored, vibración DualShock 2 (`padSetActDirect`) y soporte PAL/NTSC automático. | `< 64 KB` |
