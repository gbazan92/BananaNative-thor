# CLAUDE.md

Lee primero [AGENTS.md](AGENTS.md) y [odd/tasks/f8-handoff.md](odd/tasks/f8-handoff.md) antes de tocar código o ejecutar pruebas.

## Reglas del fork personal (`BananaNative-thor`)

- **Flujo Git:** Trabaja siempre en **ramas de git** creadas desde `thor` (por ejemplo, `git checkout -b f8-compute-and-rp thor`). **Nunca** uses `git worktree`.
- **Remotos:** **Nunca** abras Pull Requests ni hagas push a `upstream` ni a ningún remoto público. Haz push únicamente al remoto local `origin`.
- **Compilación e instalación en AYN Thor:** Usa siempre `./thor/build-test.sh` (compila e instala solo `dev.nxnative.android`). **Nunca** toques `dev.bananative.android` ni borres o sobrescribas carpetas de partidas (`saves`).
- **Archivo `env` limpio:** Tras cualquier prueba o ajuste temporal en `/sdcard/Android/data/dev.nxnative.android/files/env-0400486024DEC000.txt`, restáuralo a las 5 líneas base con `Turnip_Gen8_V39-patched`:
  ```ini
  DM_VK_DRIVER=/data/user/0/dev.nxnative.android/files/gpu_drivers/Turnip_Gen8_V39-patched
  TU_DEBUG=fp16
  FD_MESA_DEBUG=fp16
  DM_VK_SKIP_FS=47eb514f6d5e9faf
  DM_MEM_PSILOG=1
  ```
- **Pruebas en dispositivo (ahorro de tokens):** No automatices menús con `ctl.txt`. Después de instalar un APK nuevo con `./thor/build-test.sh`, pídele al usuario que abra el juego y entre al Bosque Kokiri (o a la escena objetivo), y una vez adentro mide en vivo por `ctl.txt` (`env DM_VK_GPUPROF=1`, `env DM_VK_GPUPROF_MEMU=1`, y restaura `env DM_VK_GPUPROF_MEMU=0` + `env DM_VK_GPUPROF=120`) sin cerrar su partida salvo que toque reinstalar APK o capturar un arranque frío (`DM_VK_PSO_STATS=1`).
- **Cierre / handoff:** Antes de terminar la sesión o quedarte sin cuota, actualiza la sección `## Estado actual de F8` en [odd/tasks/f8-handoff.md](odd/tasks/f8-handoff.md) con rama, commits, mediciones, archivos modificados y próximos pasos para que Antigravity pueda retomar sin reexplorar.
