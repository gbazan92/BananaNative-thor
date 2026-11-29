<p align="center"><img src="../android/images/logo.svg" alt="Banana Native logo" width="128"></p>

# Banana Native for AYN Thor Pro (unofficial fork)

An unofficial, personal fork of [Banana Native](https://git.eden-emu.dev/moceure/BananaNative), tuned and tested only
on the **AYN Thor Pro** (Adreno 740) with the Turnip GPU driver, for one game: *The Legend of Zelda: Ocarina of Time*
(`0400486024DEC000`).

> [!CAUTION]
> This is **not** the official Banana Native. It is not affiliated with or endorsed by the Banana Native developers,
> nxnative, Eden, AYN or Nintendo. Don't report problems with this build to the upstream project: use this
> repository's [issues](https://github.com/gbazan92/BananaNative-thor/issues). Read the [disclaimer](#disclaimer) before
> you install it.

## Who it is for

- **Device:** the AYN Thor **Pro** only. Other AYN Thor models and other phones are not tested: the app may not start
  there, or may run worse.
- **Game:** Ocarina of Time, version 2.0 (update `131072`). The APK contains only this game's profile, so other games
  don't run with it. For other games, use the [official app](https://git.eden-emu.dev/moceure/BananaNative/releases).
- **Testers:** it is experimental. Expect crashes, graphical glitches and heat.

## What is different from upstream

Changes for the Adreno 740 with Turnip, measured on the Thor Pro in Kokiri Forest:

- The translated pixel shaders' preambles are off by default on Turnip (`DM_VK_IR3_NOPREAMBLE`; `=0` turns them back
  on): about 3-4 ms less GPU time a frame in Kokiri Forest.
- The pipeline store keeps a pipeline whose blob Turnip did not take whole, so pipelines are not compiled again on
  every game start.
- Render pass planning for tiled GPUs (narrower barriers, `DONT_CARE` stores), an adaptive occlusion query cap, and
  task and mesh shader shuffles rewritten to shared memory on Turnip.
- A longer present wait on Turnip (200 ms), and a corrected GPU timestamp tick and GPU profiler (`DM_VK_GPUPROF`), so
  the measurements match the device.

Measured on the AYN Thor Pro with Turnip Gen8 V39 (patched) and the [recommended settings](#recommended-settings):

| Scene | Frame rate | GPU time a frame |
|---|---|---|
| Indoor areas and dungeons | 30 fps, stable | — |
| Kokiri Forest, heaviest view | about 20 fps | 48-50 ms |
| Kokiri Forest, walking | about 23 fps | — |

## What you need

- An AYN Thor Pro.
- Your own dump of Ocarina of Time 2.0, made from your own console, as a folder (or a `.nup` file of one): `base/` and
  `updates/<version>/`, each with `exefs/` and `romfs/`. XCI and encrypted (retail) NSP files don't work.
- A Windows PC or a Mac to prepare the game: this build can't prepare it on the device.
- The **Turnip Gen8 V39 (patched)** GPU driver, as a zip with `meta.json`. It is **not** included.

## Install and set up

1. **Install the APK** from [Releases](https://github.com/gbazan92/BananaNative-thor/releases) and allow **All files
   access**. Its package is `dev.nxnative.android`, so it installs next to the official app (`dev.bananative.android`)
   without touching it. If another build with the package `dev.nxnative.android` is installed (an upstream test
   build), back up its saves and uninstall it first: the two are signed with different keys.
2. **Prepare the game on a computer** with this repository at the same tag as the APK: a pack made by another version
   may not match it. Get the repository from here, then follow the upstream
   [PC or Mac guide](../docs/guides/pc-mac-packing.md) from its step 2:
   ```sh
   git clone --branch v0.1.0-thor https://github.com/gbazan92/BananaNative-thor.git
   ```
3. **Copy the game folder and its pack** (`0400486024DEC000-work/android-pack`) to the device, next to each other, and
   tap **Add game** in the app.
4. **Install the GPU driver:** in the game's menu, **GPU driver** › **Install a driver zip (with meta.json)**, pick the
   Turnip Gen8 V39 (patched) zip, and select it.
5. **Add the extra environment:** in the game's settings, **Advanced** › **Extra environment**:
   ```ini
   TU_DEBUG=fp16
   FD_MESA_DEBUG=fp16
   ```

## Recommended settings

| Setting | Value | Why |
|---|---|---|
| GPU driver | Turnip Gen8 V39 (patched) | The only driver this fork is tested with. The Thor's own Qualcomm driver (`0x802a4035`) crashed in a burst of pipeline compiles. |
| Extra environment | `TU_DEBUG=fp16`, `FD_MESA_DEBUG=fp16` | Used in every measurement above. |
| Resolution | Performance (the default) | The game profile's choice for every phone. |
| Full vegetation | Off (the default) | The game profile's choice for every phone. |
| Hold 60 fps, Speedhack, Unlocked frame rate | On (the default on Turnip) | The game profile's choice for Turnip. |

Leave every other setting at the app's default.

## Known issues

- The sky is missing in Kokiri Forest, also with Speedhack off. It is under investigation.
- No updates inside the app: check [Releases](https://github.com/gbazan92/BananaNative-thor/releases) for new
  versions.
- The game can't be prepared on the device (see [What you need](#what-you-need)).

## Reporting problems

Open an [issue](https://github.com/gbazan92/BananaNative-thor/issues) with the device model, the app version, the GPU
driver, what you did and what happened, and the game's log (the game's ⋯ button › **Storage** › **Share log**). Never
attach or link game files, packs, keys or anything from your dump: issues that ask for games or link to them are
closed.

## Disclaimer

- **No warranty.** This software is provided "as is", without warranty of any kind, express or implied (see sections
  15 and 16 of the GPL-3.0, and the MIT [LICENSE](../LICENSE) for nxnative's files). You use it entirely at your own
  risk.
- **No liability.** To the maximum extent permitted by applicable law, the author of this fork is not liable for any
  damage or loss that comes from using it, including damage to your device, overheating, loss of data or saves, or any
  claim from third parties.
- **No game content.** This repository and its APK contain no Nintendo code, firmware, BIOS, keys or game files, and
  decrypt nothing. They don't explain how to obtain games and don't help with it.
- **Your own dump, your responsibility.** Use only a dump of a game you own, made by you from your own console. You
  alone are responsible for following the laws of your country. What you prepare (dumps and packs) stays on your own
  devices: don't share it.
- **Not affiliated.** Not affiliated with, endorsed by or sponsored by Nintendo, the Banana Native developers,
  nxnative, Eden or AYN. Nintendo Switch, Nintendo Switch 2, The Legend of Zelda and Ocarina of Time are trademarks of
  Nintendo; AYN Thor is a product name of its manufacturer. They are named here only to say what this software runs
  on.
- **Free, always.** No payments, donations or paid builds. Nobody connected to this fork will ask you for money, keys,
  game files or account details.
- **Only from here.** Download the APK only from this repository's
  [Releases](https://github.com/gbazan92/BananaNative-thor/releases) and check its SHA-256: a copy from anywhere else
  may be modified.

Nothing in this disclaimer limits rights that the law of your country does not allow to be limited.

## Licence, source and credits

The Android app is **GPL-3.0-or-later** as a whole; nxnative's own files keep their MIT licence ([LICENSE](../LICENSE)),
and third-party code keeps its own. See [android/NOTICE.md](../android/NOTICE.md) and the upstream
[credits](../README.md#licence-and-credits). Each release of this fork is built from its tagged commit in this
repository, which is the source code of that APK.

Built on [Banana Native](https://git.eden-emu.dev/moceure/BananaNative) by moceure and its contributors, and on
[nxnative](https://github.com/seedds/nxnative) by seedds. The rest of the documentation (the
[upstream README](../README.md) and `docs/`) is upstream's: where it talks about the official app, its releases or its
updater, it doesn't apply to this fork.
