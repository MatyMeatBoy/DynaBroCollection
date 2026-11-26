#!/bin/sh
set -eu

case "${1:-}" in
    1|2) game=$1; shift ;;
    *) exit 2 ;;
esac

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$here"
rom="$here/roms/db$game.md"
program="$here/DynaBrothers${game}AOT"
if [ "$game" = 1 ]; then
    if [ "${DYNA_GOODLUCKOS_REFERENCE:-0}" = 1 ]; then
        program="$here/DynaBrothers1Reference"
    elif [ "${DYNA_GOODLUCKOS_CANDIDATE:-0}" = 1 ]; then
        program="$here/DynaBrothers1Qualification"
    fi
fi
# The unattended diagnostic names the binary of each leg explicitly.
if [ -n "${DYNA_GOODLUCKOS_BINARY:-}" ]; then
    program="$here/$DYNA_GOODLUCKOS_BINARY"
fi
export GENESIS_USER_DIR="${DYNA_R36S_PROFILE_DIR:-$here/user}"
mkdir -p "$GENESIS_USER_DIR"
if [ "${DYNA_R36S_CONSOLE:-}" != 1 ]; then
    exec >"$GENESIS_USER_DIR/db$game-last-run.log" 2>&1
fi

if [ ! -r "$rom" ]; then
    printf 'Copy your cartridge dump to %s\n' "$rom" >&2
    exit 5
fi

# Normal menu launches use the RC switches below (DB1 also the grouped wait loops). Diagnostics set a
# profile directory or a binary name and keep full control of these switches.
# Set any of them to 0 to turn it off.
if [ -z "${DYNA_R36S_PROFILE_DIR:-}" ] && [ -z "${DYNA_GOODLUCKOS_BINARY:-}" ]; then
    if [ "$game" = 1 ]; then
        export DYNA_DB1_POLL_TAILS="${DYNA_DB1_POLL_TAILS:-1}"
        export DYNA_DB1_RAM_POLL_BATCHES="${DYNA_DB1_RAM_POLL_BATCHES:-1}"
        export DYNA_DB1_VDP_POLL_BATCHES="${DYNA_DB1_VDP_POLL_BATCHES:-1}"
    fi
    # Keep per-180-frame timing in RAM and print it at exit, so every normal
    # play session leaves FPS/phase evidence in db<game>-last-run.log.
    export GENESIS_HOST_TIMING_DUMP="${GENESIS_HOST_TIMING_DUMP:-1}"
    # RC 2026-11-26b. Each switch produced identical state, audio, image and
    # generated-WAV hashes in the ARMv7 VM on both reference routes. Set any
    # of them to 0 to turn it off.
    export DYNA_NATIVE_CHAIN="${DYNA_NATIVE_CHAIN:-1}"
    export GENESIS_VDP_FAST_PLANES="${GENESIS_VDP_FAST_PLANES:-1}"
    export GENESIS_VDP_FAST_SPRITES="${GENESIS_VDP_FAST_SPRITES:-1}"
    export GENESIS_VDP_FAST_EXPAND="${GENESIS_VDP_FAST_EXPAND:-1}"
    export GENESIS_AUDIO_ASYNC="${GENESIS_AUDIO_ASYNC:-1}"
    export DYNA_TITLE_ART_THREADS="${DYNA_TITLE_ART_THREADS:-1}"
    export DYNA_DB2_VDP_POLL_BATCHES="${DYNA_DB2_VDP_POLL_BATCHES:-1}"
    # The feedback replay hashes the whole machine every frame; off on the
    # handheld (GENESIS_REPLAY_RECORD=1 restores it for bug reports).
    export GENESIS_REPLAY_RECORD="${GENESIS_REPLAY_RECORD:-1}"
    # The GA36 panel (one ~55 Hz mode) blocks every present until its next
    # refresh; skip presenting late frames so the game keeps 59.92 Hz.
    export GENESIS_PRESENT_DROP="${GENESIS_PRESENT_DROP:-1}"
fi

# Keep the firmware's gamepad mapping even when appd skips login profiles.
if [ -z "${SDL_GAMECONTROLLERCONFIG:-}" ] && [ -r /etc/profile.d/sdl_controller.sh ]; then
    . /etc/profile.d/sdl_controller.sh
fi
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-kmsdrm}"
export SDL_AUDIODRIVER="${SDL_AUDIODRIVER:-alsa}"
if [ "${DYNA_GOODLUCKOS_VSYNC:-1}" = 0 ]; then
    export GENESIS_NO_VSYNC=1
fi
exec "$program" --no-launcher --fullscreen --widescreen off "$rom" "$@"
