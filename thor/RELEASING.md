# Releasing a test build of this fork

How a public test build of `BananaNative-thor` is made and published on
[github.com/gbazan92/BananaNative-thor](https://github.com/gbazan92/BananaNative-thor). The public landing page is
[`.github/README.md`](../.github/README.md) (GitHub shows it before the root `README.md`, which stays upstream's).

## 1. Build

From a clean `thor` (or a branch made from it), with the version of the release:

```sh
cd android/app
./gradlew --no-daemon -q -PnxLive=false -PnxPlay=false -PnxGames=0400486024DEC000 -PnxPackEngine=fake \
    -PnxVersion=0.1.0-thor apk
mkdir -p out/release
cp out/nxnative-android.apk out/release/banananative-thor-pro-0.1.0.apk
(cd out/release && sha256sum banananative-thor-pro-0.1.0.apk | tee banananative-thor-pro-0.1.0.apk.sha256)
```

Check the APK before it goes out:

```sh
BT=~/Android/Sdk/build-tools/37.0.0
$BT/aapt2 dump badging out/release/banananative-thor-pro-0.1.0.apk | head -1   # dev.nxnative.android, versionName 0.1.0-thor
$BT/apksigner verify --print-certs out/release/banananative-thor-pro-0.1.0.apk  # CN=Android Debug
unzip -l out/release/banananative-thor-pro-0.1.0.apk | grep -ciE '\.keys|\.nca|\.nsp|\.xci|romfs|exefs'   # 0
```

- **Never** build with `-PnxLive=true`: that is the official app (`dev.bananative.android`) and its key.
- `versionCode` stays at its default, 1, so `./thor/build-test.sh` keeps installing over a release build with `-r`.
  Raising it would make every later test build a downgrade.
- The APK is signed with this machine's debug key, `~/.config/.android/debug.keystore`. Back it up: with another key,
  testers would have to uninstall the app (and lose its data) to update.
- The build is debuggable (`debuggable !nxLive` in `android/app/build.gradle`), like every test build.

## 2. Notes

Write `thor/release-notes/v<version>.md` (copy the last one) with the APK's SHA-256, and update the measurements, the
changes and the known issues. Change the tag in `.github/README.md` (step 2 of "Install and set up") to the new one.

## 3. Commit and tag

```sh
git add .github/README.md thor/RELEASING.md thor/release-notes/
git commit -m "docs(release): prepare v0.1.0-thor"
git switch thor && git merge --no-ff release-0.1.0-thor
git tag -a v0.1.0-thor -m "v0.1.0-thor"
```

## 4. Before the first public release

- **Make the repository public** (GitHub › Settings › General › Danger Zone › Change visibility). Everything in the
  history becomes public: the commit author emails, and the device serial and local paths in `odd/` and `thor/`.
- **Actions:** the upstream workflows (`tests`, `lint-c`, `lint-python`, `fuzz`) start running on pushes. Turn them off
  in Settings › Actions if they are not wanted.
- **Issue templates** in `.github/ISSUE_TEMPLATE` are upstream's and still name the upstream project.
- **Agent rules:** `CLAUDE.md` and `odd/tasks/f9-handoff.md` say never to push to a public remote. Change them first if
  agents should push to `github-backup`.

## 5. Publish

```sh
git push github-backup thor v0.1.0-thor
gh release create v0.1.0-thor -R gbazan92/BananaNative-thor --prerelease \
    --title "thor-pro" \
    --notes-file thor/release-notes/v0.1.0-thor.md \
    android/app/out/release/banananative-thor-pro-0.1.0.apk
```

Never push to `upstream`, and never publish a release there.

## 6. After an upstream merge

Keep this fork's `.github/README.md` when it conflicts: upstream's copy is its own landing page.
