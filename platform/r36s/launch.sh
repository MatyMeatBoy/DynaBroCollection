#!/bin/bash

set -u
game=$1
shift
case "$game" in
    1|2) ;;
    *) exit 2 ;;
esac
GAMEDIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd) || exit 1
cd "$GAMEDIR" || exit 1
ports=$(dirname -- "$GAMEDIR")
rom="$GAMEDIR/roms/db$game.md"
program="$GAMEDIR/DynaBrothers${game}AOT"

# PortMaster can supply the device's SDL mapping. Standalone installs also work
# with SDL's built-in mapping and the bundled controller database.
set +u
for controlfolder in /opt/system/Tools/PortMaster /opt/tools/PortMaster \
    "${XDG_DATA_HOME:-$HOME/.local/share}/PortMaster" "$ports/PortMaster" \
    /roms/ports/PortMaster /roms2/ports/PortMaster; do
    [ -r "$controlfolder/control.txt" ] || continue
    . "$controlfolder/control.txt"
    if command -v get_controls >/dev/null 2>&1; then
        get_controls
        if [ -z "${SDL_GAMECONTROLLERCONFIG:-}" ] && [ -n "${sdl_controllerconfig:-}" ]; then
            export SDL_GAMECONTROLLERCONFIG="$sdl_controllerconfig"
        fi
    fi
    break
done
set -u

profile=${DYNA_R36S_PROFILE_DIR:-"$GAMEDIR/user"}
mkdir -p "$profile" || exit 1
if [ "${DYNA_R36S_CONSOLE:-}" != 1 ]; then
    exec >"$profile/db$game-last-run.log" 2>&1
fi
if [ ! -r "$rom" ]; then
    message="Copy your supported cartridge dump to dynabrocollection/roms/db$game.md."
    if command -v pm_message >/dev/null 2>&1; then pm_message "$message"; fi
    printf '%s\n' "$message" >&2
    exit 5
fi

export GENESIS_USER_DIR="$profile"
export LD_LIBRARY_PATH="$GAMEDIR/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export SDL_VIDEO_DRIVER="${SDL_VIDEO_DRIVER:-kmsdrm}"
export SDL_AUDIO_DRIVER="${SDL_AUDIO_DRIVER:-alsa}"
# sdl2-compat ignores the game's 1024-frame request: SDL3 opened ALSA with a
# 512-frame buffer (10.7 ms) on the R36H and underran ~3 times a second. Ask
# for 512-frame periods (1024-frame, 21 ms buffer) and trim the bridge target
# from 50 ms to the engine minimum, 20 ms (0 underruns and 0 concealments in a
# 7000-frame DB1 battle), so total output latency drops (~61 -> ~41 ms).
export SDL_AUDIO_DEVICE_SAMPLE_FRAMES="${SDL_AUDIO_DEVICE_SAMPLE_FRAMES:-512}"
export GENESIS_AUDIO_TARGET_MS="${GENESIS_AUDIO_TARGET_MS:-20}"

if command -v pm_platform_helper >/dev/null 2>&1; then pm_platform_helper "$program"; fi

# Panels with several refresh modes (R36H: 77 Hz and 59.7 Hz) judder or tear a
# 59.92 Hz game at the higher rate. Switch to the nearest listed ~60 Hz mode for
# this session only and put the previous mode back on exit. DYNA_PANEL_HZ=off skips it.
refresh_tool="$GAMEDIR/tools/drm-refresh"
refresh_state="/tmp/dynabro-drm-mode.state"
refresh_run=""
if [ "$(id -u)" != 0 ] && command -v sudo >/dev/null 2>&1; then refresh_run="sudo -n"; fi
panel_hz=${DYNA_PANEL_HZ:-59.92}
if [ "$panel_hz" != off ] && [ -x "$refresh_tool" ]; then
    $refresh_run "$refresh_tool" set "$panel_hz" "$refresh_state" || true
fi

"$program" --no-launcher --fullscreen --widescreen off "$rom" "$@"
result=$?

if [ "$panel_hz" != off ] && [ -x "$refresh_tool" ]; then
    $refresh_run "$refresh_tool" restore "$refresh_state" || true
fi
if command -v pm_finish >/dev/null 2>&1; then pm_finish; fi
exit "$result"
