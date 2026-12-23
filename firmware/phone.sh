#!/usr/bin/env bash
# Build and run helper. Profiles: board (real DevKitC), qemu, wokwi.
#   ./phone.sh build [board|qemu|wokwi]
#   ./phone.sh qemu               build + run in QEMU (keys from this terminal)
#   ./phone.sh stop               stop QEMU and its monitor (from another terminal)
#   ./phone.sh bridge [--tone HZ] PC audio for calls in QEMU (run it in a second terminal)
#   ./phone.sh test               QEMU against a scripted fake SIP server (test/sip_qemu_test.py)
#   ./phone.sh flash [port]       build + flash the real board + serial monitor
#   ./phone.sh monitor [PORT]     the board's console, without flashing
#   ./phone.sh menuconfig [profile]
# Settings come from sdkconfig.defaults, the profile's defaults, then sdkconfig.local
# (your Wi-Fi and SIP account). A build dir's sdkconfig is regenerated when any of them change.
set -euo pipefail
cd "$(dirname "$0")"
if [ "${1:-}" = bridge ]; then  # PC microphone/speakers for calls in QEMU; no ESP-IDF needed
    shift; exec python3 "$(dirname "$0")/tools/audio_bridge.py" "$@"
fi
if [ "${1:-}" = stop ]; then  # no ESP-IDF needed for this
    pkill -f "idf_monitor.py -p socket://localhost:5555" && echo "monitor stopped" || true
    pkill -f "qemu-system-xtensa .*$PWD/build-" && echo "QEMU stopped" || echo "QEMU was not running"
    exit 0
fi
export IDF_PATH="${IDF_PATH:-$HOME/esp/esp-idf}"
# shellcheck disable=SC1091
source "$IDF_PATH/export.sh" >/dev/null

profile_defaults() {
    local d="sdkconfig.defaults"
    case "$1" in
        board) ;;
        qemu) d="$d;sdkconfig.qemu.defaults" ;;
        wokwi)
            # The simulator only has its own access point: its Wi-Fi settings come last, so
            # they win over the home Wi-Fi (or an empty one) in sdkconfig.local.
            [ -f sdkconfig.local ] && d="$d;sdkconfig.local"
            echo "$d;sdkconfig.wokwi.defaults"; return ;;
        qemutest) echo "sdkconfig.defaults;sdkconfig.qemu.defaults;test/sdkconfig.test"; return ;;
        *) echo "unknown profile: $1" >&2; exit 2 ;;
    esac
    [ -f sdkconfig.local ] && d="$d;sdkconfig.local"
    echo "$d"
}

idf() {  # idf <profile> <idf.py args...>
    local p="$1"; shift
    local b="build-$p" defs
    defs="$(profile_defaults "$p")"
    mkdir -p "$b"
    # One build per build dir at a time: parallel runs corrupt each other's output.
    # Taken once per script run ("qemu" calls idf twice) and kept until the script ends.
    # Released again before anything long-running (QEMU, monitor) starts: see unlock.
    if [ -z "${lock:-}" ]; then
        exec {lock}>"$b/.phone.lock"
        if ! flock -n "$lock"; then
            echo "Another build in $b is running, waiting for it..." >&2
            flock "$lock"
        fi
    fi
    # Defaults only apply to a fresh sdkconfig, and new Kconfig options only show up after a
    # reconfigure: start over when a defaults file or a Kconfig file is newer than sdkconfig.
    local f stale=0
    IFS=';' read -ra files <<< "$defs"
    for f in "${files[@]}" main/Kconfig.projbuild components/*/Kconfig components/*/idf_component.yml; do
        if [ -f "$f" ] && [ -f "$b/sdkconfig" ] && [ "$f" -nt "$b/sdkconfig" ]; then stale=1; fi
    done
    if [ "$stale" = 1 ]; then
        rm -f "$b/sdkconfig"
        idf.py -B "$b" -D SDKCONFIG="$b/sdkconfig" -D SDKCONFIG_DEFAULTS="$defs" reconfigure >/dev/null
    fi
    idf.py -B "$b" -D SDKCONFIG="$b/sdkconfig" -D SDKCONFIG_DEFAULTS="$defs" "$@"
}

unlock() { if [ -n "${lock:-}" ]; then exec {lock}>&-; fi; lock=skip; }

cmd="${1:-build}"; shift || true
case "$cmd" in
    build) idf "${1:-board}" build ;;
    qemu)
        idf qemu build
        echo ">>> Quit: Ctrl+] or Ctrl+T then Ctrl+X. If the terminal swallows those: ./phone.sh stop" >&2
        unlock  # QEMU runs in the background and would otherwise keep the lock
        # Boots the merged flash image with the emulated OpenCores NIC on QEMU's user-mode
        # network (this computer is 10.0.2.2 from inside). Quit the monitor with Ctrl+].
        # UDP 4000 (RTP) is forwarded in, so the gateway can send call audio to this computer.
        idf qemu qemu --qemu-extra-args "-nic user,model=open_eth,hostfwd=udp::4000-:4000" monitor ;;
    test)
        idf qemutest build
        (cd build-qemutest && python -m esptool --chip=esp32s3 merge-bin --output=qemu_flash.bin \
            --pad-to-size=4MB @flash_args >/dev/null)
        [ -f build-qemutest/qemu_efuse.bin ] || python - <<'PY'
import os, sys
sys.path.insert(0, os.path.join(os.environ["IDF_PATH"], "tools"))
from idf_py_actions import qemu_ext
open("build-qemutest/qemu_efuse.bin", "wb").write(qemu_ext.QEMU_TARGETS["esp32s3"].default_efuse)
PY
        python3 test/sip_qemu_test.py build-qemutest "$(command -v qemu-system-xtensa)" ;;
    flash) idf board build; unlock; idf board flash monitor ${1:+-p "$1"} ;;
    monitor) unlock; idf board monitor ${1:+-p "$1"} ;;
    menuconfig) idf "${1:-board}" menuconfig ;;
    *) sed -n '2,12p' "$0"; exit 2 ;;
esac
