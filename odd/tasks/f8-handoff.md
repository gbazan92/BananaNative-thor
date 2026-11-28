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
1. **Dispatch `#88` (`50d3050cfa7cded5`):** `3.51 ms` en cámara pesada (`223810.log`, `117` dispatches, `58,985` words, `0` subgroup ops, `953` stores a `Function` vars).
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

- **Rama activa:** *(pendiente: crear `f8-compute-and-rp` desde `thor`)*
- **Último commit:** —
- **Archivos tocados:** —
- **Pruebas y mediciones recientes:** —
- **Próximo paso exacto:** —
