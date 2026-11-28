# Handoff de desarrollo — F8 Compute del juego y Render Passes (`thor`)

## 1. Cierre de F7 (`f7-memu-opt` mergeada en `thor`)

- **Rama base:** `thor` (merge `--no-ff` de `f7-memu-opt` sobre `39a95d2`, pusheada a `origin` `/home/gdb/Projects/BananaNative-thor.git`).
- **Cambios incluidos en `f7-memu-opt`:**
  - `dm/gfx/vk_android/vka_memu_spv.c`, `vka_memu_spv.h`, `vka_memu.c`:
    1. Búsqueda binaria dinámica (`while (rem > 1)` con `OpPhi`) en `emu_main` + carga de payload protegida por `if (istask)`.
    2. `DecNoContraction` omitido en task shaders (`if (!L.task)`) y acotado en mesh shaders mediante `mark_pos_nocontraction()` (slice hacia atrás desde `K_POS`, manejando `OpImageSampleExplicitLod` `op == 88 && len == 7 && x[5] == 2`) para permitir fusión `mad.f32` fuera de posición.
    3. `vka_memu_shuffle_lds()` con ruta single-subgroup (`sg_min` en `32x1x1` = `128 B/fila`, `nrows = 4`, scratch `+512 B`, omite `SubgroupId`/`SubgroupSize`), inlining de leaf helpers de 1 bloque, batching `pend[]`/`deferred[]`, y tracking `unbarriered[SHUF_MAX_ROWS]` + `sctx_load_row()` para reutilizar filas ya sincronizadas con `OpLoad` directo y 0 barreras extra.
  - `dm/gfx/vk_android/vka_pso.c`: `DM_VK_PSO_STATS=1` captura también pipelines compute (`vkCreateComputePipelines`).
  - `dm/host/tests/t_android_memu.c`: tests unitarios de `sg_min=64`, inlining + batching, `NoContraction` selectivo y reuso post-barrera.
- **Validación y métricas F7:**
  - `t_android_memu` (ASan/UBSan + `spirv-val --target-env vulkan1.3` sobre `/home/gdb/Projects/oot-work/dmsh_vk.lib`, 520 módulos): `20 task and 500 mesh modules converted ... 54 shuffle_lds (1388 shuffles); 0 refused, 0 failed`.
  - Reducción de `OpControlBarrier` (`opcode 224`) verificada en `.slds.spv`: `eb021183bf9b0092` `47 -> 21`, `4c7d6be5a7717c8d` `46 -> 20`, `65a079a285d693a0` `47 -> 21`, `edeefae4c37b0257` `-> 6`, `99280b7b8aae78df` `-> 4`.
  - Medición en vivo del usuario en **Bosque Kokiri** (`/home/gdb/Projects/oot-work/logs_f7/0400486024DEC000-20261128-104415.log`): sin fallos visuales, **19.0–19.4 fps** (`51.8–52.6 ms`), GPU busy **41.33 ms**, render passes `27.89 ms` (`78.0x`), `memu-mesh:0` `8.83 ms` (`55.6x`), `memu-task:0` `0.88 ms` (`24.8x`), `a6475cd6f4d826ae` `3.41 ms` (`1.0x`), todos los 8 shaders con shuffle usando `+512 B`, `0` errores `[RED]` de shaders/Vulkan.

---

## 2. Mapa y prioridades para F8 (crear rama `f8-compute-and-rp` desde `thor`)

Ver contexto arquitectónico completo en [thor-render-arch.md](thor-render-arch.md) y baseline previo en [f7-handoff.md](f7-handoff.md).

### Prioridad 1 — Game Compute (`vka_draw.c:3278` / `:3534`: `2.73–8.75 ms/frame`)
1. **Dispatch `#88` (`50d3050cfa7cded5`):** ⚠️ **atribución corregida en F8 (ver sección 3): `#88/#93` es UN paso del perfilador con ~100–130 dispatches de muchos shaders, no el costo de `50d3050c`.** Texto original: `3.51 ms` en cámara pesada (`223810.log`, `117` dispatches, `58,985` words, `0` subgroup ops, `953` stores a `Function` vars).
   - `PSO_STATS` en Turnip Gen8 (`0400486024DEC000-20261128-092610.log`): `17,010` instr, `48` regs, `4` waves, `STP=0`/`LDP=0`, **`81` búsquedas binarias `gmem_map` (`pack_64_2x32_split`)** repartidas en `61` llamadas `u2p` sobre `60` bases distintas en `dmsh_vk.lib`.
   - Investigar caché/coalescencia o tabla rápida para lookups repetidos de `gmem_map` (beneficia también a otros compute) y revisar barreras redundantes entre sus `117` dispatches.
2. **`#147` (`66c383579c983d46` / `5473fbd870e70a60`, `2.26–2.34 ms`, `2040` wg):** filtros separables; revisar tamaño de workgroup, barreras o spills.
3. **`#78` (`510c344f1b4e4e55`, `1.11–1.41 ms`, `77,497` words):** ya usa `MOD_SHUFFLE_LDS`; inspeccionar `PSO_STATS` y oportunidades de bajada de barreras o memoria.

### Prioridad 2 — Render Passes (`vka_draw.c:489`: `27.89–33.99 ms/frame`, ~65% del frame GPU)
- En `104415.log`: `#139` (`600` draws) **11.47 ms**, `#137` (`499` draws) **5.90 ms**, `#92` (`480x270`) `1.02 ms`. En `223810.log`: `#197` (`9.89 ms`), `#195` (`5.45 ms`), `#193` (`3.98 ms`), depth prepass (`2.92 ms`).
- **KGSL bottlenecks conocidos (`223810.log`):** `UCHE_BUSY` = **101.6%** de `RBBM_ALWAYS`, `HLSQ_BUSY` = **96.7%**, `SP_NON_EXEC` = **41.9%** (`/sys/class/kgsl/kgsl-3d0/perfcounter` escribible por `shell` para `DM_VK_KGSL_PERF`). Separar lecturas UCHE (TP vs SP vs VFD vs VPC) y presión de HLSQ (const loads / wave launches).
- **Spills en Vertex Shaders skinned:** `41dde7fc` (`46 STP / 112 LDP`), `b1f06157` (`61 STP / 119 LDP`), `1e85a147` (`82 STP / 130 LDP`, `48` regs, `4` waves, `2078 SY`).
- **Costo residual de `vka_spv_pool_fb` (`+14 cat6` por píxel en `1e4d2630`, ~`1.5 ms`):** evaluar deduplicación (`subgroupElect()`/`subgroupBroadcastFirst`) o fast-path cuando todos los recursos ya están materializados.
- **Render pass splits de `vka_memu`:** `5.0` splits/frame (`wait/event 5.0`, `draw past render condition 3.0`).

### Ya descartado (NO repetir)
- Drivers Qualcomm `v863.1` / `837.6`, `DM_VK_VRS=1`, `TU_DEBUG=fp16,sysmem`, `DM_VK_INSTANCE=1`, `DM_VK_OQ_PRECISE=0`, `DM_VK_EVENT_WAIT=0`, `RelaxedPrecision` en runtime en FS (`fp16-fs-opt`, empeoró `+28 ms` por `cov.f32f16` y caída `6 -> 2` waves).

### Activos locales y entorno de prueba
- Dispositivo: AYN Thor Pro (`adb -s 1a012141`, Adreno 740 @ 680 MHz), driver `Turnip_Gen8_V39-patched`.
- Artefactos en `/home/gdb/Projects/oot-work/`:
  - `dmsh_vk.lib` (biblioteca actual de shaders de OoT para `DM_VK_MEMU_LIB` / análisis estático).
  - `logs_f7/0400486024DEC000-20261128-092242.log` (baseline Slot 1 pre-F7 GPUPROF), `092610.log` (baseline `PSO_STATS`), `104415.log` (F7 en Bosque Kokiri).
  - `isa_f7/` (3.981 volcados ISA/NIR de `DM_VK_PSO_ISA`).

---

## 3. Estado actual de F8 (actualizar al pausar o terminar)

- **Rama activa:** `f8-compute-and-rp` (desde `thor` `ec4fb6a`, sin worktrees). APK de esta rama instalado en la Thor con `./thor/build-test.sh` (2026-11-28 ~11:45).
- **Último commit:** `9146442 fix(vk): measure the timestamp tick over the session's shortest windows` (antes: `91868ed fix(gprof)…`, `55b29d8 docs(f8)…`). APK con ambos arreglos instalado (2026-11-28 ~12:05). No pusheado a `origin`.
- **Archivos tocados:** `dm/gfx/vk_android/vka_gprof_arm.h` (nuevo, regla pura), `dm/gfx/vk_android/vka_gprof.c` (`vka_gp_sub_begin`), `dm/host/tests/t_android_gprof_arm.c` (nuevo) + `Makefile`, `docs/reference/frame-rate.md` (entrada "A GPU profile that started in the middle of a frame"), `docs/env_switches.tsv`, `docs/agents/symptoms.md`, `dm/games/0400486024DEC000/README.md`.
- **Hallazgos verificados (2026-11-28, análisis de `logs_f7/...104415.log` y `dmsh_vk.lib`):**
  1. **`#88/#93` mal atribuido:** es un solo paso del perfilador (cierra en `vka_draw.c:3278` = `vka_disp_settle`) con **~100–130 dispatches** de muchos shaders. Censo (`dispatches up to frame 3600`): 147 dispatches/cuadro; `d8417253d976c110` 28,4/cuadro (1 wg, 271 instr), `e7798c202c2c1c44` 17/cuadro (1024 wg), `b9c1a507c34d6890` 7,9 (2 wg), **`50d3050cfa7cded5` 6,4/cuadro (2 wg, workgroup 64x1x1)**, casi todos desde `main+0x12412d0`. Barreras del juego fuera de pasadas: **41 compute→compute/cuadro** (+32 fusionadas). El costo por shader **no se conoce todavía**. `#150/#154` igual: 15–17 dispatches, los blur `66c38357`/`5473fbd8` (3 taps, 8x16, 1020 wg c/u, 51 instr) son solo 4 de ellos.
  2. **`50d3050c` por dentro:** 61 llamadas al helper raw de **128 bits** (`%76`) que `cache_raw_loads` no toma y `replay_raw_loads` solo aplica a VS; 9 a la función de caché; NIR final: 80 `load_global_offset`, 913 `load_ssbo`, 1094 bloques. Cada acceso: chequeo de la entrada guardada → pista del chunk de 2 MiB → si falla, búsqueda de 13 pasos.
  3. **`DM_VK_GPUPROF=1` medía de menos** (bug corregido en `91868ed`): armaba a mitad de cuadro. Mismo lugar: `=1` → 42 ms / 189 timestamps; `=120` → **52,6 ms / 292 timestamps**; "GPU busy" del pace = 54 ms en ambos. **El "GPU 41,33 ms" de F7 es una subestimación; la GPU real en la vista pesada es ~52–54 ms/cuadro.**
  4. **Pantalla a 60 Hz:** el panel principal de la Thor soporta **120 Hz** (modo 2) pero corre a 60 por el voto del ajuste de usuario "frecuencia máxima = 60" (`dumpsys display`). Con FIFO a 60 Hz e intervalo 2, todo cuadro entre 33,4 y 50 ms se muestra a **20 fps**: cuando bajemos la GPU de 50 ms, la mejora quedará escondida en 20 fps salvo que el panel corra a 120 Hz (la app no puede pisar ese ajuste del usuario).
- **Pruebas:** `t_android_gprof_arm` RED (2 fallos) → GREEN; `t_android_tstick` RED (`93.006 ns`, igual que el dispositivo) → GREEN, con los casos viejos intactos; host Android 45/49 (fallan los 4 de siempre: `av`, `texown`, `layerreq`, `quad_ind`); `test_docs` y `test_env_switches` OK; `gentle-ai review assess` = medium, `review_due=false` (`under_budget`).
- **Medición 1 (2026-11-28 11:52, `logs_f8/0400486024DEC000-20261128-115056.log`, vista más pesada que F7: 4.594 draws, 17,5 fps):** ⚠️ esa sesión tomó el tick en los menús (`92.97 ns` contra el real `52.08`): todos sus tiempos absolutos van ×0,56 (los de F7 ×0,925, tick `56.32`). Corregido en `9146442`. Reales: GPU ~55 ms (pasadas ~35,5, mesh emulado ~7,9, compute del juego ~8,8). `DM_VK_DISPATCH_ORDER=1` (barrera tras cada dispatch) solo +1,5% de GPU: **las barreras entre dispatches no son el costo**. Costo real por shader de compute (ORDER=1, ×0,56): `a6475cd6` (memu) 1,49 ms, `510c344f` 1,31, `9e6b00b0` 0,66, `9ed48d10` 0,64, `1bba09ec` 0,61, `e7798c20` 17x 0,55, `6e28359a` (1 wg 16x16) 0,43, `c109d8aa` 0,43, **`50d3050c` 5x 0,41** (descartado como prioridad), `92247831` 0,40. Compute del juego = cola larga sin objetivo grande. **Paso más caro del cuadro: la tanda de 600 draws `#196/#202` (pasada principal 960x540, 19,2 ms crudos ≈ 10,8 reales; par más usado `d13b90bd/b789801d`, FS 2031 instr, 24 regs, 8 waves)**; luego `#194/#200` (≈5,2 reales, `1e4d2630`) y `#192/#198` (≈3,5).
- **Medición 2 (12:02, `logs_f8/...-120139.log`, tick ya correcto: GPU 55,1 ms perfilado = 55,0 ms del pace):** split por draw: `9b1e86f3/1e4d2630` (541 draws, ~314 píxeles c/u) 13,3% de las pasadas; prepass `ab00a715/00ce4088` (viewport 240x135, 1.284 draws, 922k vértices, 0 fragmentos) 7,1%; cola larga. A/B real con `DM_VK_SKIP_FS`: sin `1e4d2630` pasadas 36,2 → 32,9 ms (−3,3 ms ≈ 6 µs/draw); sin `00ce4088` pasadas −1,7 ms pero GPU total igual. Pstats: 8,47 M invocaciones de fragmento/cuadro, 17,3% de primitivas rechazadas, 153 draws enteramente fuera de vista.
- **Causa sistémica encontrada: preámbulo de ir3 por draw.** Los FS traducidos tienen preámbulos de 250–680 instr. (`1e4d2630`: 422 = 42 `ldc`, 29 `sam/isam` de prefetch, 51 `stc`, desempaquetado de handles, 3 `resinfo`) + 17 rangos UBO (100 vec4) por draw. Experimentos de sesión completa (cold compile, `MESA_SHADER_CACHE_DISABLE=true`, `DM_VK_PSTORE=0`, `DM_VK_PCACHE=0`, `DM_VK_PSO_STATS=1`, `DM_VK_PREPARE=0`): **`IR3_SHADER_DEBUG=nopreamble` → GPU 51,9 ms (−3,2), pasadas 32,8 (−3,4), 18,5 fps (+6%)** (`-121123.log`); `nopreamble,nouboopt` → 58,9 ms (peor; `-121639.log`).
- **Implementado (sin commitear al momento de escribir):** `vka_ir3opt.h` + `vka_ir3_env` en `vka_dev.c` (antes de `vkCreateDevice`) y en `vka_readiness.c` (antes del dispositivo temporal, que es el primero del proceso): agrega `nopreamble` a `IR3_SHADER_DEBUG` si `driverID == 18` (Turnip), conserva flags del jugador, `DM_VK_IR3_NOPREAMBLE=0` lo desactiva; regla `[auto]` en `vka_auto.h`; tests `t_android_ir3opt` (RED→GREEN) y `t_android_auto` (9 reglas); docs `rendering.md` "A shader preamble paid once a draw on Turnip", `env_switches.tsv`, `advanced_settings.tsv`, `android/README.md`, nota del juego.
- **Cielo sin textura:** lo causa el speedhack del `env` base `DM_VK_SKIP_FS=47eb514f6d5e9faf` (capa "tipo cielo" del perfil, `game.tsv:62-67`). En la vista pesada del bosque dibujarlo cuesta 0 ms medibles (58,6 contra 59,1–59,5). Decisión del usuario si sacarlo del `env` base.
- **Pendientes abiertos:** (1) la medición del tick puede leer ×1000 durante cargas (52.325 ns) y se corrige sola al jugar; mientras tanto los timestamps de segmento del juego quedan escalados mal: evaluar un límite de plausibilidad. (2) `advanced_switches.py --check` falla por etiquetas `owner` de otros switches (previo). (3) Verificador independiente pendiente para `9146442` (Risk ítem 3: timestamps que lee el juego).
- **Próximo paso exacto:** validar el APK con `nopreamble` por defecto con el `env` base (almacén caliente, sin `PSO_STATS`): log `ir3: IR3_SHADER_DEBUG=nopreamble`, pipelines recompilados en el juego, y GPU ~52 ms en la vista pesada (contra 55,0). Después: atacar el preámbulo en origen (traductor: desempaquetado de handles/pool_fb por draw) y el prepass 240x135 de 922k vértices.
