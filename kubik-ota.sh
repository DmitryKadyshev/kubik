#!/usr/bin/env bash
# Build Tess, verify the USB package and send only a signed application over Wi-Fi.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT"
case "${1:-}" in
  --ota)
    shift
    DEVICE="${1:?Usage: bash kubik-ota.sh --ota IP [--no-build] [--key PATH]}"
    shift
    BUILD=1
    KEY=()
    while (($#)); do
      case "$1" in
        --no-build) BUILD=0; shift ;;
        --key) KEY=(--key "${2:?Missing key path}"); shift 2 ;;
        *) echo "Unknown argument: $1" >&2; exit 2 ;;
      esac
    done
    if ((BUILD)); then
      command -v idf.py >/dev/null || { echo "Source the ESP-IDF v5.5.1 export.sh first" >&2; exit 1; }
      idf.py -C firmware -B "$ROOT/firmware/build" -DKUBIK_CHARACTER=TESS build
      python3 tools/package-firmware.py --character TESS
    fi
    echo "On Kubik: Settings > Display > Firmware. Enter the displayed code."
    exec python3 tools/ota-update.py update --device "$DEVICE" "${KEY[@]}"
    ;;
  --build-only)
    idf.py -C firmware -B "$ROOT/firmware/build" -DKUBIK_CHARACTER=TESS build
    exec python3 tools/package-firmware.py --character TESS
    ;;
  *)
    exec python3 tools/ota-update.py "$@"
    ;;
esac
