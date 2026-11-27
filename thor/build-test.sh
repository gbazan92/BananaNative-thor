#!/usr/bin/env bash
# Compila e instala SIEMPRE la app de prueba (dev.nxnative.android) solo con Ocarina of Time.
# Nunca toca la app oficial (dev.bananative.android) ni borra datos/partidas (usa adb install -r).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP_DIR="$ROOT/android/app"
APK="$APP_DIR/out/nxnative-android.apk"
SERIAL="${THOR_ADB_SERIAL:-1a012141}"
DO_INSTALL=1

for arg in "$@"; do
    case "$arg" in
        --no-install) DO_INSTALL=0 ;;
        --help|-h)
            echo "Uso: $0 [--no-install]"
            echo "  Compila dev.nxnative.android (solo 0400486024DEC000) y lo instala con -r en $SERIAL."
            exit 0
            ;;
        *)
            echo "Opción desconocida: $arg" >&2
            exit 2
            ;;
    esac
done

echo "[thor] Compilando Banana Native test (dev.nxnative.android, solo 0400486024DEC000)..."
(
    cd "$APP_DIR"
    ./gradlew --no-daemon -q \
        -PnxLive=false \
        -PnxPlay=false \
        -PnxGames=0400486024DEC000 \
        -PnxPackEngine=fake \
        apk
)

ls -lh "$APK"

if [ "$DO_INSTALL" -eq 1 ]; then
    echo "[thor] Instalando en AYN Thor ($SERIAL) conservando datos y partidas (-r)..."
    adb -s "$SERIAL" install -r "$APK"
    echo "[thor] Listo."
fi
