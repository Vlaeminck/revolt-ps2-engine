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
| **Sprint 1** | `v0.2` | ✅ Completado | Colisionadores `.ncp` sólidos en instancias `.fin` en espacio local `R^T` (62 props en 5 pistas), casco de chasis 5-puntos, `roll`/`pitch` real sobre pendientes y cámara persecución anti-pared. Verificado `60 FPS` en `Play! 0.72` y tests `60/60 + 22/22 + 146/146`. | `3.1–5.8 MB` EE Arena / `2.9–3.0 MB` GS VRAM |
| **Sprint 2** | `v0.4` | ⏳ Próximo | Empaquetado completo (**19 pistas + 34 autos**, ~65 MB `.ISO`), culling jerárquico con `BigCubes` (`.w`), menú paginado con estadísticas de autos y ajuste de 60 FPS en PS2 Slim real. | Misma RAM/VRAM por carrera |
| **Sprint 3** | `v0.6` | ⏳ Planificado | Conversión `.wav → PS2 ADPCM` y reproducción por hardware en SPU2 (24 canales con pitch dinámico por RPM, derrapes, choques y UI). | `~500 KB` SPU2 RAM |
| **Sprint 4** | `v0.8` | ⏳ Planificado | Parser `.fan` para IA, 4–6 autos simultáneos, colisión auto-contra-auto, semáforo `3-2-1-GO!`, HUD de posición y resultados de carrera. | `+260 KB` VRAM / `+250 KB` EE |
| **Sprint 5** | `v0.9` | ⏳ Planificado | Parser `.fob`, carga de `models/*.m`, armas/pickups clásicos y partículas 2D en GS. | `+65 KB` VRAM / `+400 KB` EE |
| **Sprint 6** | `v1.0` | ⏳ Planificado | Guardado de récords en Memory Card (`mc0:/REVOLTPS2/`), modo Reversed/Mirrored, vibración DualShock 2 (`padSetActDirect`) y soporte PAL/NTSC automático. | `< 64 KB` |
