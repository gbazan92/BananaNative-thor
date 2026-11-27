# Arquitectura de renderizado en la AYN Thor

Documento de trabajo del fork local de Banana Native para jugar Ocarina of Time en una AYN Thor. Reúne el diagnóstico, el diseño destino y el plan por fases. Todos los números salen de los registros del juego del 20, 22 y 25 de noviembre de 2026.

Versión visual del mismo contenido: https://claude.ai/artifact/FaXnDc6XDYGZ4bVZysgUmY (privada).

## Contexto

| Dato | Valor |
|---|---|
| Equipo | AYN Thor, Snapdragon 8 Gen 2, Adreno 740, 11 GiB de RAM, serie adb `1a012141` |
| Juego | The Legend of Zelda: Ocarina of Time (Switch 2), título `0400486024DEC000`, actualización v131072 |
| Base | Banana Native `v0.3.53-preview` (commit `7ba48a0`), la misma versión que la app oficial instalada |
| Directorio de trabajo | `~/Projects/BananaNative-thor`, rama `thor` (clon directo del fork local; `upstream` apunta al repo oficial) |
| Respaldo del fork | Repositorio bare local `~/Projects/BananaNative-thor.git`, rama `thor` (ver [Fork local](#fork-local)) |
| App de prueba | `dev.nxnative.android`. La app oficial `dev.bananative.android` no se toca. |

Reglas del proyecto: es algo personal, no se publica nada (ni PR ni repositorio remoto), no se borran partidas guardadas y no se toca la app oficial.

## Diagnóstico

### En qué se va un cuadro

Cuadro 5881 en el Bosque Kokiri con el driver Turnip T30, medido con `DM_VK_GPUPROF=120`:

| Parte | Tiempo de GPU | Qué es |
|---|---|---|
| Pasadas de render | 64,5 ms (115 pasadas) | El dibujado del juego a 960×540. Las tres más pesadas: 17,8, 11,7 y 8,5 ms con 600, 508 y 265 dibujos. |
| Emulación de mesh shaders | 27,1 ms | Lo que el perfilador llama "pasos sin nada registrado": despachos de cómputo y barreras en `vka_memu_draw.inc:110/111`. |
| Cómputo del juego | 11,7 ms | 22 despachos. |
| Limpiezas y copias | 0,4 ms | |
| **Total** | **103,7 ms** | 11,2 fps. El presupuesto para 30 fps es 33,3 ms. |

La CPU arma el cuadro en 27 ms y después espera unos 59 ms a la GPU: el límite es 100% la GPU.

Turnip no expone mesh shaders (`[vk] mesh shading (NVN2 task and mesh programs): not on this device`), así que la app ejecuta los dibujos de mesh del juego como cómputo antes de cada pasada. En una ventana de estadísticas eso fueron unos 25.000 dibujos en unos 3.200 lotes, 1.500 pasadas de render partidas y 11.136 barreras de cómputo.

### Por qué la Switch 2 no tiene el problema de la caché

```mermaid
flowchart LR
  subgraph S2["Switch 2"]
    A1["shader del juego<br/>binario NVIDIA"] -->|"viene compilado para esta GPU"| B1["GPU de Switch 2"]
  end
  subgraph TH["AYN Thor"]
    A2["shader del juego<br/>binario NVIDIA"] --> T["traductor<br/>una vez por juego"]
    T --> L["librería SPIR-V<br/>en el pack"]
    L --> C["compilador del driver<br/>EN EJECUCIÓN"]
    C --> P["código Adreno<br/>un pipeline"]
    P --> K["caché de pipelines<br/>un bloque, sin límite"]
  end
```

- **CPU:** casi nativo de verdad. El código del juego es ARM64 y la Thor también.
- **GPU:** no es nativo. La Adreno es otra arquitectura, así que cada shader pasa por el compilador del driver en el teléfono. Con TurnipZ 0.4.0 en frío eso tardó entre 0,05 y 2,9 s por pipeline.
- **Memoria:** la Switch 2 le reserva al juego alrededor de 9 GB de sus 12 GB, sin nada más corriendo (dato publicado, no verificado acá). En la Thor los 11 GiB se comparten con Android, el driver y la traducción.

### El problema de la caché de pipelines

La caché vive en `$DM_TEMP/vk_pipelines-<driver>-fp0.bin`: un solo bloque por driver que se lee entero al arrancar.

- **Crece en cada sesión.** TurnipZ 0.3.0 pasó por 66, 83, 114 y 153 MB en cuatro sesiones.
- **El driver carga en memoria todo lo que tiene el bloque** al crear la caché (`vkCreatePipelineCache`).
- **Es opaca para la app.** No se puede recortar entrada por entrada; solo se puede usar entera o tirarla.

Nuestro tope `DM_VK_PCACHE_MAX_MB` (80 MiB en equipos de 12 GB o menos, archivo `vka_pccap.h`) deja dos salidas malas:

| Situación | Resultado | Evidencia |
|---|---|---|
| Caché más grande que el tope | Se descarta y todo se recompila: una sesión de tirones | TurnipZ 0.4.0 en frío, 3 fps en la carga |
| Caché cargada entera (sin tope) | +153 MB en el driver y lmkd cierra el juego | 25/11 16:09:37, el juego ocupaba 5,2 GB |

### Otros hallazgos del 25/11

- **TurnipZ 0.4.0** (Mesa 27.0-devel): primera sesión sin caché y un cuelgue de GPU (`[RED] vk: GPU hang`) durante la carga de la partida. El driver no da detalles del fallo (no tiene `VK_EXT_device_fault`).
- **T30:** dibujó una franja negra casi vertical con bordes escalonados en uno de cada varios cuadros, sin registrar ningún error. Los escalones sugieren una columna de mosaicos (tiles) sin escribir; es una sospecha de bug del driver, no está confirmada.
- **Cierre de apps en segundo plano** (`BackgroundTrim`): en cada arranque le pide a 161 paquetes que cierren, pero casi no libera memoria en el momento.

## Inventario

### Tenemos (funciona)

- **CPU nativa:** el código ARM64 del juego corre directo.
- **Traducción de shaders por adelantado:** una librería SPIR-V por juego, con actualizaciones parciales (`android/SHADERS.md`).
- **Librerías de pipelines (GPL):** pipelines enlazados rápido al momento; los optimizados se arman en segundo plano (`vka_pso.c`).
- **Carga de drivers propios:** libadrenotools, un driver por sesión (`vka_driver.c`). Cargarlo tarda milisegundos, así que no es una palanca de velocidad.
- **Perfilador de GPU:** `DM_VK_GPUPROF`, `DM_VK_GPUPROF_SPLIT`, `DM_VK_PSO_STATS`.
- **Captura y reproducción de cuadros:** `DM_NVN_CAPTURE` + `nxreplay` en el teléfono (`dm/gfx/vk_android/vka_replay.c`, `android/TESTING.md`). Todavía no lo usamos.

### Débil

- **Caché de pipelines:** un bloque entero por driver (ver arriba).
- **Mesh shaders emulados con cómputo:** 27 de 104 ms por cuadro.
- **Límites de memoria por separado:** el tope de texturas, la reserva de imágenes, los hilos de compilación y el tope de caché tienen cada uno su límite, y ninguno ve el total.
- **Cambio de driver:** cada driver nuevo arranca sin caché.
- **Cierre de apps en segundo plano:** libera poco.

### Falta

- Almacén de shaders con lectura a demanda.
- Precompilador que arme lo más usado antes de jugar.
- Control de memoria único.
- Gestor de drivers: perfiles por driver y prueba de calificación.
- Diagnóstico de cuelgues y fallas gráficas.
- Banco de pruebas reproducible.

## Diseño destino

```mermaid
flowchart TB
  subgraph LA["Launcher (Java)"]
    ENV["ajustes → entorno"]
    DM["gestor de drivers (NUEVO)"]
    GCU["código del juego<br/>librería SPIR-V"]
    PRE["precompilador (NUEVO)"]
  end
  subgraph PI["Pipelines (host nativo)"]
    ST["almacén de shaders (NUEVO)<br/>índice + entradas + LRU"]
    GPL["enlazador GPL"]
    GATE["compilaciones en segundo plano"]
  end
  subgraph RE["Replay NVN → Vulkan"]
    CMD["replay de comandos"]
    TEX["caché de texturas + reserva de imágenes"]
    PROF["perfilador GPU"]
    MESH["mesh por cómputo (REHACER)"]
  end
  GOV["control de memoria (NUEVO)<br/>MemAvailable + PSI"]
  BENCH["banco de pruebas (NUEVO)<br/>captura + nxreplay"]

  DM -->|"un almacén por driver"| ST
  GCU -->|"módulos"| GPL
  PRE -->|"baja prioridad"| GATE
  GPL --> ST
  CMD -->|"necesita el pipeline K"| ST
  GOV -->|"hilos"| GATE
  GOV -->|"arena"| MESH
  GOV -.->|"presupuesto"| TEX
  GOV -.->|"lo cargado"| ST
  BENCH -->|"reproduce cuadros"| CMD
```

### Almacén de shaders (la pieza central)

Reemplaza el bloque único por una entrada por pipeline:

```mermaid
flowchart TB
  D["un dibujo necesita el pipeline K<br/>K = shaders + estado + versión del driver"] -->|"busca K"| I["índice<br/>clave → posición, ~1 MB"]
  I --> E["entradas<br/>una por pipeline, con LRU"]
  E -->|"lee 1 entrada"| B["caché chica → arma el pipeline → libera"]
  B --> M["en memoria queda solo lo que está en pantalla"]
```

- **Clave:** el hash del pipeline que ya usa `vka_pso.c` más un identificador de la versión exacta del driver (`driverVersion` + `pipelineCacheUUID`).
- **Entrada:** el resultado de `vkGetPipelineCacheData` sobre una caché creada para ese único pipeline. Así obtenemos una porción por pipeline, que es lo que el bloque actual no permite.
- **Guardado:** un archivo de entradas al que solo se agrega al final, más un índice aparte que se mapea en memoria. Se escribe con archivo temporal y renombre, para que un cierre a mitad de camino no lo rompa.
- **Desalojo:** LRU por presupuesto de disco. La fecha de uso se anota en el índice.
- **Migración:** la primera vez se importa el bloque viejo y se reparte en entradas.
- **Alternativa a verificar:** si las versiones de Turnip traen la caché en disco de Mesa (`MESA_SHADER_CACHE_DIR`), parte de esto viene hecho para Turnip. La app hoy no la configura en ningún lado.

**Riesgo principal:** crear y destruir una caché por pipeline tiene un costo propio. Hay que medirlo en F0/F1 antes de dar el diseño por bueno.

## Plan

Cada fase se mide antes de empezar la siguiente.

| Fase | Qué | Listo cuando |
|---|---|---|
| F0 | **Banco de pruebas.** Capturar un cuadro del Bosque Kokiri con `DM_NVN_CAPTURE` y reproducirlo con `nxreplay --warm` en T30, TurnipZ 0.3.0, TurnipZ 0.4.0 y Qualcomm 840. Registrar el tiempo de GPU por paso y si la imagen coincide con la del juego. | La misma captura da el mismo tiempo de GPU, con menos de 5% de diferencia, en tres corridas. |
| F1 | **Almacén de shaders.** Cambia `vka_pso.c` (carga y guardado de la caché) y se elimina `vka_pccap.h`. | La memoria al arrancar no crece con el tamaño del almacén, y la segunda sesión no tiene tirones de compilación. |
| F2 | **Control de memoria único.** Un presupuesto con MemAvailable y PSI al que le piden permiso la caché de texturas, la reserva de imágenes, los hilos de compilación, lo cargado del almacén y la arena de mesh. | Cinco cargas de zona seguidas sin que lmkd cierre el juego. |
| F3 | **Precompilador y gestor de drivers.** Al cambiar el driver, la versión o la librería, compilar en segundo plano lo más usado (la lista de precalentamiento ordenada por uso). Cada driver tiene un archivo de peculiaridades y un aprobado o desaprobado con el cuadro de F0. | La primera sesión con un driver recién instalado no tiene tirones de compilación. |
| F4 | **Trabajo de GPU por cuadro.** Menos pasos y barreras en la emulación de mallas, y la vegetación calculada una sola vez (la reutilización entre cuadros se descartó el 26/11 porque la salida depende de la cámara). Además: partir menos pasadas, probar opciones de `TU_DEBUG` (por ejemplo `sysmem` para la franja negra) y hacer un fork de Turnip solo para un defecto que se reproduzca en el replay. | El tiempo de GPU del cuadro de F0 baja al menos lo que hoy ocupa el tramo de mesh (27 ms). |
| F5 | **Planificador de cuadro para GPU por tiles.** Los juegos de Switch 2 están hechos para una GPU que dibuja directo a memoria; la Adreno carga cada adjunto a su memoria de tiles, dibuja y lo vuelve a guardar en cada pasada. El replay arma el cuadro entero antes de enviarlo y decide con esa vista: no cargar ni guardar los adjuntos que nadie lee después (`DONT_CARE`; hoy se usa en un solo lugar, `vka_draw.c:353`), profundidad y adjuntos intermedios transitorios (memoria perezosa), unir pasadas seguidas sobre los mismos adjuntos, sacar barreras de adentro de las pasadas y juntar toda la emulación de mallas del cuadro en menos tandas. Primer paso: medir qué parte del tiempo de pasadas es carga y guardado de tiles. | El tiempo de GPU de las pasadas baja en una medición dentro de la misma sesión (interruptor en vivo encendido y apagado), sin diferencias en la imagen. |

## Límites

F1 a F3 eliminan los tirones y los cierres, pero no hacen más rápida la GPU. Los 64,5 ms de pasadas de render son el dibujado propio del juego. Solo F4, F5 (el tráfico de carga y guardado de tiles de esas pasadas), un mejor compilador del driver o bajar la calidad lo acortan. Puede que 30 fps en el Bosque Kokiri no sean alcanzables en una Adreno 740.

## Preguntas abiertas

1. ¿El hardware de la Adreno 740 soporta mesh shading? Turnip dice que no. Un registro con el Qualcomm 840 mostraría si ese driver lo expone.
2. ¿Las versiones de Turnip instaladas traen la caché en disco de Mesa?
3. ¿Cuánto cuesta crear una caché chica por pipeline? Es el riesgo de F1.
4. ¿Cuál fue la causa del cuelgue con TurnipZ 0.4.0? ¿Es del driver o de nuestros cambios de mesh (`DM_VK_MESH_EMU_COND`, `_RT`, `_TRIM`)? Prueba pendiente: la misma sesión con esos tres apagados.

## Nuestros cambios sobre upstream

| Área | Archivos | Qué hace | Ajuste |
|---|---|---|---|
| Reserva de imágenes | `vka_imgmem.c`, `vka_imres.h`, `game.tsv`, `game.py`, `profile.h`, `profile_rt.h` | Reserva memoria de imágenes temprano y la conserva, para que una carga de zona no le pida 1,5 GB al driver en 3 s | `DM_VK_IMGMEM_RESERVE_MB`, `_BIG_MB`, `_PACE_MS`; claves de perfil `low_ram_img_reserve_mb` (1280) y `low_ram_img_reserve_big_mb` (320) |
| Tope de caché | `vka_pccap.h`, `vka_pso.c` | No lee una caché de más de 80 MiB en equipos de 12 GB o menos | `DM_VK_PCACHE_MAX_MB` |
| Registro de presión de memoria | `vka_psilog.h`, `vka_mem.c` | Línea `[mem] psi:` con stalls PSI, refaults, reclaim y el pool de kgsl | `DM_MEM_PSILOG` |
| Emulación de mesh | `vka_exec.c`, `vka_memu.c/.h`, `vka_memu_draw.inc`, `vka_memu_spv.c/.h` | Agrupa más dibujos de mesh por lote (pasa condiciones de render y cambios de destino) y guarda solo las salidas que lee el pixel shader | `DM_VK_MESH_EMU_COND`, `_RT`, `_TRIM` (activados por defecto) |
| Límite de texturas | `vka_texlimit.h` | En equipos de 8 a 12 GB, la caché de texturas deja libres al menos 1536 MiB aunque el sistema no esté bajo presión, para no llevar imágenes viejas a la próxima carga de zona | `DM_VK_IMG_RESERVE_MB` (0 = adaptativo) |
| Launcher | `BackgroundTrim.java`, `GameActivity.java`, `AndroidManifest.xml` | Cierra los procesos en segundo plano de otras apps antes de arrancar el juego | Permisos `KILL_BACKGROUND_PROCESSES` y `QUERY_ALL_PACKAGES` |
| Presentación en Turnip | `vka_present.c`, `vka_auto.h` | En Turnip el espera de gate sube de 30 a 200 ms (evita presentar frames repetidos/a medio escribir cuando el cuadro supera 30 ms) y desactiva `DM_VK_PRESENT_ORDER` por defecto si `V.tl_host` está activo | `DM_VK_PRESENT_GATE_WAIT` (200 en Turnip), `DM_VK_PRESENT_ORDER` |
| Tests | `t_android_imres.c`, `t_android_pccap.c`, `t_android_psilog.c`, `t_android_memu.c`, `t_android_texlimit.c`, `t_android_auto.c`, `Makefile`, `test_game_profile.py` | Pruebas de host de lo anterior | |
| Documentación generada | `docs/env_switches.tsv`, `docs/advanced_settings.tsv`, `docs/agents/game-patches.md` | Regeneradas con `dm/tools/env_switches.py`, `advanced_switches.py` y `docs_patches.py` | |

## Cómo compilar, instalar y probar

Script seguro (siempre compila la app de prueba `dev.nxnative.android`, solo OoT, e instala con `-r` conservando partidas):

```sh
~/Projects/BananaNative-thor/thor/build-test.sh            # compila e instala en 1a012141
~/Projects/BananaNative-thor/thor/build-test.sh --no-install
```

Tests:

```sh
cd ~/Projects/BananaNative-thor
for t in test_docs test_env_switches test_advanced_settings test_game_profile test_auto_defaults test_android_common_host; do
  python3 -m unittest -q dm.tools.tests.$t
done
# test_env_switches falla también en upstream: sus docs nombran 5 variables que ya no existen
make -C dm/host/tests build/t_android_auto build/t_android_imres build/t_android_psilog build/t_android_pccap \
  build/t_android_memu build/t_android_texlimit && dm/host/tests/build/t_android_auto
```

Configuración por juego en el equipo, que se lee al arrancar el juego. Una línea `DM_VK_DRIVER=` tiene prioridad sobre el driver elegido en el launcher:

```
/sdcard/Android/data/dev.nxnative.android/files/env-0400486024DEC000.txt
```

Registros: `/sdcard/Android/data/dev.nxnative.android/files/logs/0400486024DEC000-<fecha>-<hora>.log`.
Cachés de pipelines: `/sdcard/Android/data/dev.nxnative.android/files/temp/0400486024DEC000/vk_pipelines-<driver>-fp0.bin`.

Drivers instalados: Mesa v26.0.0 R8, Qualcomm 837.6, Qualcomm 840, v863.1, TurnipZ 0.3.0, TurnipZ 0.4.0, Turnip T30 (Mr Purple) y Turnip Gen8 V39 patched.

## Fork local

El fork vive solo en esta máquina, sin servidor remoto, para que nadie lo pueda borrar.

| Pieza | Ubicación |
|---|---|
| Directorio de trabajo (fork) | `~/Projects/BananaNative-thor` (rama `thor`) |
| Respaldo del fork (bare) | `~/Projects/BananaNative-thor.git` (`origin` del clon de arriba) |
| Upstream oficial (referencia) | `~/Projects/BananaNative` y remoto `upstream` = `https://git.eden-emu.dev/moceure/BananaNative.git` |
| Datos fuera de git | `~/Projects/oot-work` (`.nup`, backups de partidas, shaders extraídos, drivers, `nxreplay`) |

Flujo para traer una versión nueva de upstream:

```sh
cd ~/Projects/BananaNative-thor
git fetch upstream --tags
git rebase <tag nuevo>      # resolver conflictos; las tablas de docs se regeneran
git push origin thor --force-with-lease
```

Un solo disco no es un respaldo. Conviene copiar `~/Projects/BananaNative-thor.git` a otro disco o a un pendrive cada tanto, por ejemplo con `git clone --mirror` o `git bundle create`.
