# Handoff de desarrollo — Rama `f7-memu-opt` (2026-11-27)

## 1. Estado exacto del repositorio y de la AYN Thor

- **Repo:** `/home/gdb/Projects/BananaNative-thor` (backup local `origin` en `/home/gdb/Projects/BananaNative-thor.git`; **NO** crear PRs ni pushear a remotos públicos; **NO** usar worktrees, solo ramas git; **NO** tocar `dev.bananative.android` ni borrar saves; compilar e instalar siempre con `./thor/build-test.sh`).
- **Rama estable `thor` (`39a95d2`, pusheada a `origin`):**
  - Incluye `F4` (`DM_VK_MESH_EMU_SHUFFLE_LDS=1` en Turnip), `F5` (`vka_fplan.h`, `DM_VK_FPLAN=7`) y **`F6` (`7b666e4`, merge `39a95d2`)**:
    - `DM_VK_OQ_MAX_FRAME=128` automático en Turnip (`vka_auto.h`, live, con histéresis de 30 frames `<= max/2`) + `DM_VK_OQ_PRECISE` (live).
    - `g_pfb_map` en `DEVICE_LOCAL` (`vka_tex.c`) + `DM_VK_POOL_FB_PERIOD=4` (live, throttle estacionario cuando `g_ntreg` y `g_pfb_wants` no cambian).
  - **Resultado real medido de F6 en Bosque Kokiri (cámara pesada fija, ~4.400 draws, 680 MHz, thermal 0):**
    - Base (`OCCLUSION=1`, `POOL_FB=1`): **13,0 fps** | GPU busy **74,2 / 128,2 ms** | Latencia 131,4 ms | Render passes 54,81 ms.
    - Con F6 (`DM_VK_OCCLUSION=0` / `DM_VK_OQ_MAX_FRAME=128` + `POOL_FB=1`): **18,1 fps (+39,2%)** | GPU busy **53,2 / 54,5 ms (-21,0 ms)** | Latencia 87,6 ms | Render passes 33,99 ms.
    - Con `POOL_FB=0` adicional: **18,5–18,7 fps** | GPU busy **51,4–52,0 ms** (en F6 mantenemos `POOL_FB=1` para conservar lightmaps de la casa de Link, pero con `DEVICE_LOCAL` + `PERIOD=4` que ahorra -1,7 ms latencia / -1,0 ms grabación).
    - Probado y descartado: `DM_VK_OQ_PRECISE=0` **no** ahorra nada en Turnip (52,8 ms vs 52,9 ms en escena de 500 queries; Turnip emite `ZPASS_DONE` por tile igual).
    - Probado y descartado (revertido): `fp16-fs-opt` (`RelaxedPrecision` en FS) empeoró +28 ms (74,2 → 101,1 ms) porque los FS traducidos de Ryujinx fuerzan 200–256 `cov.f32f16` desde UBO/SSBO de 32 bits y suben registros de 32 (6 waves) a 36 (2 waves).
- **Rama actual `f7-memu-opt` (creada desde `thor` `39a95d2`, cambios WIP commiteados y pusheados a `origin/f7-memu-opt`):**
  - `dm/gfx/vk_android/vka_memu_spv.c`:
    1. Búsqueda binaria de `emu_main` reemplazada de 17 pasos desenrollados fijos (18 cargas globales secuenciales por thread incluso cuando `!istask` o `nt <= 1`) a `if (istask) { while (rem > 1) ... }` con `OpPhi`, evitando cargas a `arena` cuando `!istask` y reduciendo de 18 a `ceil(log2(nt))+1` cuando `istask`.
    2. Carga de `payload` envuelta en `if (istask)` para no leer `arena[0]` cuando `!istask`.
    3. `DecNoContraction` omitido en **task shaders** (`if (!L.task)`), ya que no escriben `gl_Position`.
  - `dm/gfx/vk_android/vka_pso.c`:
    - `DM_VK_PSO_STATS=1` extendido para capturar y loguear `pso stats` también en **pipelines compute** (`vkCreateComputePipelines`, incluyendo todos los shaders `vka_memu` y compute del juego).
  - **Validación ya pasada en `f7-memu-opt`:**
    - `t_android_memu` con ASan/UBSan + `spirv-val --target-env vulkan1.3` sobre fixtures **y los 520 shaders reales de OoT** (`/home/gdb/Projects/oot-work/dmsh_vk.lib`: 20 task, 500 mesh, 15 flat pixel, 54 `shuffle_lds` / 1.388 shuffles): **0 refused, 0 failed (`t_android_memu: ok`)**.
    - `./thor/build-test.sh` compiló e instaló limpio el APK de `f7-memu-opt` en la Thor.
- **Estado de la AYN Thor (`1a012141`):**
  - `dev.nxnative.android` detenida (`force-stop`).
  - `/sdcard/Android/data/dev.nxnative.android/files/env-0400486024DEC000.txt` restaurado limpio (solo `DM_VK_DRIVER`, `TU_DEBUG=fp16`, `FD_MESA_DEBUG=fp16`, `DM_VK_SKIP_FS=47eb514f6d5e9faf`, `DM_MEM_PSILOG=1`).
  - Nota: `/sys/class/kgsl/kgsl-3d0/perfcounter` es escribible por `shell` (`echo 1 > ...`) cuando se quiera volver a activar `DM_VK_KGSL_PERF`.

---

## 2. Mapa de los ~52 ms restantes en Bosque Kokiri (18,1–19,3 fps)

Datos de `GPUPROF` + `KGSL` del log `0400486024DEC000-20261127-223810.log` (Bosque Kokiri) y `231749.log` (slot 1):

| Bloque | Tiempo Bosque Kokiri | Tiempo Slot 1 | Detalles clave y hallazgos |
|---|---:|---:|---|
| **Render passes (`vka_draw.c:489`)** | **33,99 ms (65%)** | 16,84 ms | `#197` (586 draws) **9,89 ms**, `#195` (600 draws, `1e4d2630` x114) **5,45 ms**, `#193` (496 draws) **3,98 ms**, depth prepass `#66/#68/#70` (1.650 draws) **2,92 ms**, `#216` 1,14 ms, `#183` (`5ad65c0e` 480×270) 1,04 ms. **KGSL:** `UCHE_BUSY` = **101,6%** de `RBBM_ALWAYS`, `HLSQ_BUSY` = **96,7%**, `SP_NON_EXEC` = **41,9%**. |
| **Game compute (`vka_draw.c:3278`/`:3534`)** | **8,75 ms (17%)** | 0,48 ms | `#88` (117 dispatches, `50d3050cfa7cded5` 58.985 words, 0 subgroup ops, 953 stores a `Function` vars) **3,51 ms**; `#147` (16 dispatches, `66c38357`/`5473fbd8` 2040 wg filtros separables) **2,26 ms**; `#78` (`510c344f1b4e4e55` 77.497 words, ya usa `MOD_SHUFFLE_LDS`) **1,11–1,41 ms**. |
| **Mesh compute (`vka_memu_draw.inc:122`/`:121`)** | **8,28 ms (16%)** | **11,16 ms (37,5%!)** | `#192` (`b55967ea` x14, `797ce7f5` x6) **2,52 ms**; `#206` (`a0abb7b1`, `013826b0`) **2,04 ms**; `#202` (`a6475cd6` x1) **1,01 ms** (y **4,803 ms** en slot 1!). `mesh draws through compute`: 10,8 batches/frame, **5,0 render pass splits/frame** (`wait/event 5.0`, `draw past render condition 3.0`). |

### Otros datos clave ya verificados (no repetir)
- `DM_VK_EVENT_WAIT=0`: solo +0,8 fps (+3%) en slot 1 (27,8 → 28,6 fps); la aparente caída de GPU busy de 48,2 → 34,1 ms era inflación de timestamps por la espera de gate, no trabajo GPU real. No desactivar por defecto.
- `DM_VK_INSTANCE=1`: solo +0,1–0,2 fps incluso con `OCCLUSION=0`.
- `PSO_STATS` en VS encontró spills fuertes en vertex shaders skinned: `41dde7fc` (46 STP / 112 LDP), `b1f06157` (61 STP / 119 LDP), `1e85a147` (82 STP / 130 LDP, 48 regs, 4 waves, 2078 SY).

---

## 3. Plan paso a paso para retomar mañana (en orden exacto)

### Paso 1: Medir `f7-memu-opt` actual + capturar `PSO_STATS` de compute/memu
1. Activar temporalmente `DM_VK_PSO_STATS=1` + `DM_VK_PCACHE=0` (o en una corrida corta) en la Thor con el APK ya instalado de `f7-memu-opt` para leer los **`pso stats` de `a6475cd6` (`eb021183bf9b0092`), `013826b0` (`4c7d6be5a7717c8d`), `b55967ea` (`f81c2abf8d1249a9`), `50d3050cfa7cded5`, `66c38357`, `5473fbd8` y `510c344f1b4e4e55`**:
   - Ver cuántos registros, waves, spills (`STP`/`LDP`), `NOPs` y `SY` stalls genera Turnip `ir3` para cada uno!
2. Medir con `DM_VK_GPUPROF=1` cuánto bajó `vka_memu_draw.inc:122` con la búsqueda binaria dinámica + skip de payload + sin `NoContraction` en task shaders (comparar vs `11,16 ms` en slot 1 y `8,28 ms` en Bosque Kokiri).

### Paso 2: Completar optimizaciones de `f7-memu-opt` (alto ROI sobre los 8–11 ms de `vka_memu`)
1. **Agrupar `OpControlBarrier` en `vka_memu_shuffle_lds` (`vka_memu_spv.c:876-944`):**
   - `a6475cd6` y `013826b0` tienen **32 `OpGroupNonUniformShuffle` seguidos en el mismo bloque** (`L8090–L8613`), cada uno con un valor distinto (`uniq_vals=33`).
   - Hoy `vka_memu_shuffle_lds` tiene solo 2 filas de LDS (`rows[2]`) y emite **1 `OpControlBarrier(Subgroup)` por CADA shuffle (33 barreras seguidas)**.
   - Además, en shaders con `local_size = 32x1x1` (como `a6475cd6`, `013826b0`, `a0abb7b1`), **todo el workgroup cabe en 1 solo subgroup de 64 lanes** (`SubgroupId == 0` siempre; `sg_base0 = 0`). Verificar con `DM_VK_PSO_ISA` qué código `ir3` genera Turnip para `OpControlBarrier(Subgroup, Subgroup, WorkgroupMemory)` — si genera `(sy) bar` o fences caros, agrupar shuffles independientes de un mismo bloque (escribir N valores en N filas de LDS → **1 sola barrera** → leer N valores) o usar un buffer de más filas cuando hay headroom de shared memory puede recortar las 33 barreras a ~2–4!
2. **`DecNoContraction` selectivo en mesh shaders (`vka_memu_spv.c:325-335`):**
   - Hoy TODOS los ops FP del mesh shader (943 en `a6475cd6`, 1.044 en `013826b0`, 445 en `a0abb7b1`) llevan `DecNoContraction`, impidiendo que Turnip fusione `mul + add → mad.f32` en normales, UVs, skinning y culling.
   - Restringir `DecNoContraction` solo al cono SSA (y variables `Function`/`Private` alcanzables) que alimenta `K_POS` (`gl_Position`, `BIPosition`), igual que `vka_spv_precise_depth` en `vka_spvpatch.c`. Verificar en `DM_VK_PSO_STATS` que bajen las instrucciones/registros y que no haya z-fighting en follaje del Bosque Kokiri.
3. **Investigar los 5 render pass splits/frame de `vka_memu` (`wait/event 5.0` y `draw past render condition 3.0`):**
   - Ver qué `OP_WAIT_EVENT` / `OP_SIGNAL_EVENT` o `memu_spec_ok` (los `5 atomics` de `a6475cd6`) están partiendo pasadas 5 veces por frame en Bosque Kokiri.
4. Validar en Bosque Kokiri, documentar en `odd/tasks/thor-render-arch.md`, mergear `f7-memu-opt` en `thor` y pushear a `origin`.

### Paso 3: Atacar los `34 ms` de render passes + `8,75 ms` de game compute (`F8`)
1. **Con los `PSO_STATS` de compute (`50d3050c`, `66c38357`/`5473fbd8`, `510c344f`):** ver si `#88` (`3,51 ms`, 117 dispatches) tiene barreras innecesarias entre dispatches, spills, o subgrupos mal dimensionados.
2. **Con `DM_VK_PSO_STATS` + `DM_VK_KGSL_PERF` en `#197` (`9,89 ms`), `#195` (`5,45 ms`), `#193` (`3,98 ms`):**
   - Por qué `UCHE_BUSY` está al **101,6%** y `HLSQ_BUSY` al **96,7%**: medir contadores de `UCHE` (lecturas por etapa: TP vs SP vs VFD vs VPC) y `HLSQ` (const loads / wave launches) para separar si el cuello es ancho de banda de texturas/SSBOs, sobrecarga de constantes/bindings (3.800 draws con push descriptors + driver segments), o spills de vertex shaders (`41dde7fc`/`1e85a147` con 46–82 `STP` y 112–130 `LDP`!).
   - Revisar si el costo residual de `vka_spv_pool_fb` (`+14 cat6` cargas por pixel en `1e4d2630`, ~1,5 ms) puede reducirse en shader (por ejemplo, deduplicar por `subgroupElect()` / `subgroupBroadcastFirst` o saltar cargas del bitmap en draws cuyos recursos ya están todos materializados o con `subgroupBallot` — evaluar viabilidad exacta sobre el SPIR-V de `1e4d2630`).
