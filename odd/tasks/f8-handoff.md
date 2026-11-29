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

## 3. Estado actual de F8 — CERRADA y mergeada en `thor` (2026-11-28)

- **Rama:** `f8-compute-and-rp` (creada desde `thor` `ec4fb6a`, sin worktrees), mergeada con `--no-ff` en `thor` y pusheada a `origin` (`/home/gdb/Projects/BananaNative-thor.git`).
- **Cambios cerrados e incluidos en `thor`:**
  1. `91868ed` — `dm/gfx/vk_android/vka_gprof_arm.h`, `vka_gprof.c`, `t_android_gprof_arm.c`: corrige el perfilador `DM_VK_GPUPROF=1`, que armaba a mitad de cuadro y subestimaba la GPU (`42 ms` vs `52,6 ms` reales en `=120`; el `41,33 ms` de F7 estaba subestimado).
  2. `9146442` + fix final de `vka_tstick.h` / `vka_exec.c` / `t_android_tstick.c`:
     - Corrige el tick de timestamps de Adreno/Turnip (antes se medía en los menús y daba `92,97 ns` frente a los `52,08 ns` reales, inflando los tiempos GPU `1,79×`).
     - Añade filtro de plausibilidad `vktk_plausible()` (`[0,2×, 4,0×]` sobre `timestampPeriod`, rechazando picos `30.000–52.000 ns` en pantallas de carga), ventana deslizante de `16` muestras con retención de la mejor mediana `best` (evita deriva en sesiones largas o pausas de 60 s), y `_Atomic double` en `g_ts_ns` / `g_sq_ns` (corrige data race entre hilo de replay y hilo de completion).
  3. `f7c58a2` — `dm/gfx/vk_android/vka_pso.c`, `vka_pstore.h`, `t_android_pstore.c`: corrige el bug de aciertos parciales del pipeline store en Turnip probando primero con `VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT`; si el driver rechaza, compila desde caché vacío y guarda el blob completo. Validado en vivo (`154407.log` vs `155207.log`): **0 solapamiento** de recompilaciones entre arranques (`200` vs `20`, `0` pipelines recompilados dos veces).
  4. `962fab7` + reactivación `[auto]` en `vka_auto.h` / `vka_ir3opt.h` / `vka_dev.c`: `DM_VK_IR3_NOPREAMBLE=1` habilitado por defecto en Turnip (`driverID == 18`, opt-out con `DM_VK_IR3_NOPREAMBLE=0`). Los FS traducidos tienen preámbulos `ir3` de `250–680` instr (`0 early-preamble`) que serializan cada draw pequeño (~300 px); desactivarlos ahorra **−3,3 a −4,0 ms de GPU** y, con `f7c58a2`, no produce trabas repetidas entre arranques.
- **Métricas finales verificadas en dispositivo (AYN Thor Pro, `1a012141`, Adreno 740 @ 680 MHz, `Turnip_Gen8_V39-patched`, Bosque Kokiri, logs en `/home/gdb/Projects/oot-work/logs_f8/`):**
  - `154407.log` / `155207.log` (cámara pesada, ~4.550 draws, `nopreamble` activo): GPU `47,58–48,65 ms` gprof, `19,4–19,9 fps`, `0` recompilaciones repetidas entre reinicios.
  - `171959.log` (build limpio final caminando por Bosque Kokiri): **GPU busy `48,4 / 49,8 ms` p50/p90** (vs `55,0 ms` base F8), **`19,7–20,0 fps`** en vista pesada (**`23,4 fps`** caminando), tick **`52,09 ns`**, **`932`** pipelines cargados del almacén, **0 artefactos visuales**.
- **Hallazgos y experimentos A/B cerrados o revertidos en F8 (NO repetir):**
  - `#88/#93` de compute del juego era un único paso del perfilador con ~100–130 dispatches; `50d3050c` real cuesta solo `0,41 ms` y `DM_VK_DISPATCH_ORDER=1` solo suma `+1,5%` (las barreras entre dispatches no son el cuello).
  - `DM_VK_POOL_FB=0` (`143403.log`) ahorra `~2,5–3,5 ms` GPU, pero tanto `DM_VK_POOL_FB_SUBGROUP` (`b539627`, revertido en `5558740`) como el sentinel `VKA_PFB_GATE` (`fb[32768]`, revertido tras `160525.log`) ahorraron **`0,0 ms`** GPU → el costo es **estático del compilador/GPU** (registros/waves y `writes_memory`/LRZ).
  - Subir `DM_VK_POOL_FB_PERIOD` a `16` rompió texturas y generó artefactos RGB en `160525.log`: bajo `low_ram_img_cache_max_mb = 1280` (imágenes hasta `1.683 MiB`), `vka_tex_prune_locked()` desaloja texturas sin uso desde **9 frames**; mantener `DM_VK_POOL_FB_PERIOD <= 4`.
  - `DM_VK_POOL_SET_KEEP=1` vs `0` (`154407.log`): `48,65` vs `48,73 ms` (`0,0 ms` GPU) → descartado y revertido.
  - `DM_VK_CHUNK_PASS=600` vs `0` (`154407.log`): `48,65 ms` (`19,4 fps`, latencia `80,5 ms`) vs `49,04 ms` (`18,5 fps`, latencia `83,3 ms`) → conservar `600`.
  - `DM_VK_PUSH_DELTA=1` vs `0` (`154407.log`): escribe solo `15%` de descriptores (`-85%`), ahorra `-0,7 ms` CPU (`28,0 -> 27,3 ms`), neutro en GPU (`48,81 ms`).
  - **Cielo faltante:** confirmado en `154407.log` que sigue sin aparecer aun quitando `DM_VK_SKIP_FS=47eb514f6d5e9faf` y con Speedhack off; pasa a **Prioridad 1 de F9**.
- **Continuación:** ver [f9-handoff.md](f9-handoff.md) y rama `f9-sky-and-rp`.
- **Release pública `v0.1.0-thor` (preparada 2026-11-29, sin commit ni publicar):** rama `release-0.1.0-thor` desde `thor` (`d8a47eb`). Archivos: `.github/README.md` (portada del fork en GitHub, con disclaimer), `thor/release-notes/v0.1.0-thor.md`, `thor/RELEASING.md` (pasos de build, tag y publicación). Release titulada `thor-pro` (tag `v0.1.0-thor`); 30 fps estables en interiores y mazmorras según prueba del usuario. APK en `android/app/out/release/banananative-thor-pro-0.1.0.apk` (`dev.nxnative.android`, `0.1.0-thor`, clave debug de `~/.config/.android/debug.keystore`, SHA-256 `d6ea8642…a3fd93`). Pendiente del usuario: hacer público `gbazan92/BananaNative-thor` y ajustar la regla de "no push a remotos públicos" antes de publicar.
