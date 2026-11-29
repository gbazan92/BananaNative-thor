# Handoff de desarrollo — F9 Cielo faltante y optimización de Render Passes (`f9-sky-and-rp`)

Este documento es el punto de partida para **Codex** (o el próximo agente) en la rama `f9-sky-and-rp` creada desde `thor` tras el cierre de F8.

---

## 1. Baseline verificado al cierre de F8 (`thor`)

- **Juego:** *The Legend of Zelda: Ocarina of Time* (Switch 2, `0400486024DEC000`, `v131072`), **Bosque Kokiri** (vista pesada ~4.550 draws a 960×540).
- **Dispositivo:** AYN Thor Pro (`adb -s 1a012141`, Adreno 740 @ 680 MHz), driver `Turnip_Gen8_V39-patched`.
- **Rama base:** `thor` (contiene F4–F8 mergeados con `--no-ff`, pusheada a `origin` local `/home/gdb/Projects/BananaNative-thor.git`).
- **Métricas verificadas en `171959.log` (build limpio final, `DM_VK_IR3_NOPREAMBLE=1` `[auto]` en Turnip, `DM_VK_POOL_FB_PERIOD=4`):**
  - **GPU busy:** **`48,4 / 49,8 ms`** p50/p90 (vs `55,0 ms` al inicio de F8; `47,58–48,65 ms` gprof en `154407`/`155207`).
  - **FPS:** **`19,7–20,0 fps`** en la vista más pesada de Bosque Kokiri (**`23,4 fps`** caminando).
  - **Estabilidad y almacén de pipelines:** `932` pipelines cargados del almacén, **0 compilaciones repetidas** entre reinicios (`f7c58a2` probado en `154407` vs `155207`: `200` vs `20` con `0` solapamiento), tick de timestamps estable en **`52,09 ns`** (sin picos de carga ni deriva), **0 artefactos visuales**.
- **`env` base limpio en la Thor** (`/storage/emulated/0/Android/data/dev.nxnative.android/files/env-0400486024DEC000.txt`):
  ```ini
  DM_VK_DRIVER=/storage/emulated/0/Android/data/dev.nxnative.android/files/drivers/Turnip_Gen8_V39-patched/libvulkan_freedreno.so
  TU_DEBUG=fp16
  FD_MESA_DEBUG=fp16
  DM_MEM_PSILOG=1
  ```
  (`DM_VK_IR3_NOPREAMBLE=1` ya lo aplica automáticamente `vka_auto.h` cuando `driver_id == 18`, y `DM_VK_SKIP_FS` quedó removido.)

---

## 2. Reglas operativas del fork (OBLIGATORIAS)

1. **Solo ramas, NUNCA `git worktree`.** Trabajar sobre `f9-sky-and-rp` (ya creada desde `thor`).
2. **Fork personal únicamente:** NUNCA crear PRs ni pushear a `upstream` ni a ningún remoto público. Solo se pushea a `origin` local (`/home/gdb/Projects/BananaNative-thor.git`) cuando el usuario lo pida.
3. **Commits:** Conventional Commits en inglés, **SIN** `Co-Authored-By` ni atribución de IA.
4. **Instalación y dispositivo:**
   - Compilar e instalar SIEMPRE vía `./thor/build-test.sh` (instala `dev.nxnative.android`).
   - **NUNCA** tocar `dev.bananative.android` ni borrar/sobrescribir partidas guardadas (`save/`).
   - **Flujo manual de pruebas in-game:** NO lanzar ni automatizar menús/gameplay de OoT por `adb`/`ctl.txt` (consume demasiada batería/recursos). Cuando necesites medir en la Thor, compila/instala y avisa al usuario; él abre el juego, se para en la vista y te avisa para que tomes lecturas/logs o comandos `ctl.txt`.
5. **Checks antes de commitear:**
   - Tests C relevantes en `dm/host/tests`: `make -C dm/host/tests build/t_android_...` (y `DM_VK_MEMU_LIB=/home/gdb/Projects/oot-work/dmsh_vk.lib ./dm/host/tests/build/t_android_memu` si se toca `vka_memu` / `vka_spvpatch`).
   - Suite Python completa: `python3 -m unittest dm/tools/tests/test_docs.py dm/tools/tests/test_env_switches.py dm/tools/tests/test_auto_defaults.py dm/tools/tests/test_vka_memu.py dm/tools/tests/test_advanced_settings.py`.
   - Recordar que `test_docs.py` exige `AGENTS.md <= 1500` palabras (está en `1498`) y verifica todos los links Markdown relativos; `test_advanced_settings.py` exige sincronía entre `docs/env_switches.tsv`, `docs/advanced_settings.tsv` y `vka_auto.h`.

Ver contexto histórico completo en [thor-render-arch.md](thor-render-arch.md) y el cierre de F8 en [f8-handoff.md](f8-handoff.md).

---

## 3. Prioridades para F9

### Prioridad 1 — Cielo faltante en Bosque Kokiri (bug visual abierto)

- **Qué sabemos con certeza:**
  - En `154407.log`, **incluso habiendo quitado `DM_VK_SKIP_FS=47eb514f6d5e9faf` y con Speedhack desactivado**, el cielo siguió sin aparecer en Bosque Kokiri. Por lo tanto, `DM_VK_SKIP_FS` **NO era la causa raíz** (dejar `DM_VK_SKIP_FS` fuera del `env` base).
- **Por dónde investigar primero:**
  1. Identificar el shader/draw del cielo en `dmsh_vk.lib` y en los logs de Bosque Kokiri (`47eb514f6d5e9faf` y cualquier otro FS/VS de skybox/skydome en la pasada principal). Verificar en runtime si los draws del cielo se están emitiendo, si se descartan por culling/depth (`depthClamp` / `depthClip` / `z = 1.0` o `0.0` reversed-Z), por una condición de render, o por una textura faltante/formato/placeholder.
  2. Revisar si el cielo usa un **cubemap**, **2D array**, textura comprimida o un handle de pool afectado por `vka_tex_prune_locked()` bajo `low_ram_img_cache_max_mb = 1280` (en Bosque Kokiri las imágenes llegan a `1.547–1.683 MiB` y el prune desaloja desde 9 frames sin uso).
  3. Revisar si algún parche SPIR-V (`vka_spvpatch.c`, `vka_spv_pool_fb`, `vka_spv_precise_depth`, `vka_spv_fout_*`, `vka_spv_img_retype`) o `TU_DEBUG=fp16` / `FD_MESA_DEBUG=fp16` altera las coordenadas, profundidad o muestreo del cielo. (Un A/B rápido en vivo pidiendo al usuario que mire al cielo sin `TU_DEBUG=fp16` o con `DM_VK_POOL_FB=0` acota esto enseguida.)

### Prioridad 2 — Recuperar el costo estático de `DM_VK_POOL_FB` (`~2,5 ms` GPU)

- **Qué sabemos con certeza:**
  - `143403.log` (`DM_VK_POOL_FB=0`) ahorró **`2,5–3,5 ms` GPU** en la misma vista (`~4.550` draws, mismos `~8,5 M` fragmentos).
  - **Dos intentos de bajar el tráfico dinámico ahorraron `0,0 ms` GPU:** `DM_VK_POOL_FB_SUBGROUP` (`b539627`) y `VKA_PFB_GATE` (`fb[32768]` sentinel, `160525.log`).
  - Eso prueba que los `~2,5 ms` son **costo estático de compilación / ejecución en Adreno**:
    1. `vka_spv_pool_fb` inyecta escrituras SSBO (`writes_memory: true`), lo que impide escribir LRZ / degrada Z temprano en ~30 módulos no-early como `fa998d0e` y `2de77582`.
    2. El código extra por sitio sube registros y reduce ocupación de waves (p. ej. `1e4d2630`, `185d371b`, `edce918b` en `32 regs = 6 waves`).
- **Primer paso concreto (antes de escribir código):**
  - Capturar `DM_VK_PSO_STATS=1` (o comparar ISA/NIR offline) A/B con `DM_VK_POOL_FB=0` vs `DM_VK_POOL_FB=1` sobre los FS más caros (`1e4d2630`, `b789801d`, `fa998d0e`, `2de77582`, `185d371b`, `edce918b`) para confirmar exactamente cuántos registros/waves y qué cambios de `writes_memory`/LRZ introduce el parche.
- **Restricción crítica descubierta en F8 (NO violar):**
  - Bajo `low_ram_img_cache_max_mb = 1280`, `vka_tex_prune_locked()` desaloja imágenes sin uso desde **9 frames** (`128` prunes caminando en Bosque Kokiri). Subir `DM_VK_POOL_FB_PERIOD` a `16` provocó texturas faltantes y glitches RGB (`160525.log`). **`DM_VK_POOL_FB_PERIOD` debe quedarse `<= 4`.**
  - Cualquier optimización de `POOL_FB` (p. ej., eliminar la instrumentación cuando el feedback ya confirmó todos los handles de un módulo/pipeline o usar una ruta de seguimiento fuera del FS) debe seguir marcando como usadas las texturas activas del pool antes de que el LRU las desaloje.

### Prioridad 3 — Siguientes palancas en Render Passes, VS y CPU

1. **Prepass `ab00a715/00ce4088`:** `1.284` draws, `922k` vértices, viewport `240×135`, `0` fragmentos (`7,1%` de las pasadas). Investigar si es posible reducir overhead por draw o por vértice sin romper culling/oclusión del juego.
2. **Spills en Vertex Shaders skinned:** `41dde7fc` (`46 STP / 112 LDP`), `b1f06157` (`61 STP / 119 LDP`), `1e85a147` (`82 STP / 130 LDP`, `48` regs, `4` waves, `2078 SY`). Inspeccionar qué origina los spills en el traductor/NIR (`isa_f7/`).
3. **`DM_VK_PUSH_DELTA=1`:** en `154407.log` escribió solo `15%` de los descriptores (`-85%`) y ahorró **`-0,7 ms` CPU** (`28,0 -> 27,3 ms`, GPU neutra en `48,81 ms`). Validar visualmente caminando en varias escenas antes de considerar activarlo por defecto.
4. **Compute residual (`vka_memu` y juego):** si se buscan ms adicionales tras Render Passes, `a6475cd6` (`~1,5 ms`) y `510c344f` (`~1,3 ms`) son los únicos dispatches individuales > 1 ms; el resto del compute del juego es cola larga (`<= 0,66 ms` c/u).

---

## 4. Ya descartado (NO repetir)

- **F8:**
  - `VKA_PFB_GATE` (sentinel `fb[32768]`): `0,0 ms` de ganancia GPU.
  - `DM_VK_POOL_FB_SUBGROUP` (`b539627`): `0,0 ms` de ganancia GPU.
  - `DM_VK_POOL_FB_PERIOD=16`: causa texturas faltantes y glitches RGB por desalojo LRU a `9+ frames`.
  - `DM_VK_POOL_SET_KEEP=1`: `0,0 ms` de ganancia GPU (`48,65` vs `48,73 ms`).
  - `DM_VK_CHUNK_PASS=0`: empeora FPS y latencia (`18,5 fps / 83,3 ms` vs `19,4 fps / 80,5 ms` con `600`).
  - `IR3_SHADER_DEBUG=nouboopt`: `+7 ms` más lento (`58,9 ms`).
  - Optimizar `50d3050c` o barreras entre dispatches de compute: `50d3050c` pesa solo `0,41 ms` y `DM_VK_DISPATCH_ORDER=1` solo suma `+1,5%`.
- **F5–F7:**
  - Drivers Qualcomm `v863.1` / `837.6`, `DM_VK_VRS=1`, `TU_DEBUG=fp16,sysmem`, `DM_VK_INSTANCE=1`, `DM_VK_OQ_PRECISE=0`, `DM_VK_EVENT_WAIT=0`, `RelaxedPrecision` en FS (`fp16-fs-opt`, `+28 ms` más lento por `cov.f32f16` y caída `6 -> 2` waves), `low_ram_app_pool_mb` (`SIGSEGV` al arrancar).

---

## 5. Activos locales de referencia

Todos viven en `/home/gdb/Projects/oot-work/`:
- `dmsh_vk.lib`: biblioteca actual de shaders de OoT para `DM_VK_MEMU_LIB` y análisis estático SPIR-V.
- `logs_f8/`: logs completos de F8 (`115056`, `120139`, `121123`, `121639`, `122816`, `140639`, `143403`, `144751`, `154407`, `155207`, `160525`, `171959`).
- `logs_f7/`: baselines pre-F7 y cierre F7 (`092242`, `092610`, `104415`).
- `isa_f7/`: 3.981 volcados ISA/NIR de `DM_VK_PSO_ISA`.

---

## 6. Estado actual de F9 (actualizar al pausar o terminar)

- **Rama activa:** `f9-sky-and-rp` (creada limpia desde `thor`).
- **Pendiente de inicio:** Prioridad 1 (cielo faltante) y Prioridad 2 (`PSO_STATS` A/B de `POOL_FB=0` vs `1`).
