#!/bin/bash

XDG_DATA_HOME=${XDG_DATA_HOME:-$HOME/.local/share}

if [ -d "/opt/system/Tools/PortMaster/" ]; then
  controlfolder="/opt/system/Tools/PortMaster"
elif [ -d "/opt/tools/PortMaster/" ]; then
  controlfolder="/opt/tools/PortMaster"
elif [ -d "$XDG_DATA_HOME/PortMaster/" ]; then
  controlfolder="$XDG_DATA_HOME/PortMaster"
else
  controlfolder="/roms/ports/PortMaster"
fi

source $controlfolder/control.txt
[ -f "${controlfolder}/mod_${CFW_NAME}.txt" ] && source "${controlfolder}/mod_${CFW_NAME}.txt"
get_controls

GAME=1
BINARY="DynaBrothers${GAME}AOT"
GAMEDIR="/$directory/ports/dynabrocollection"
cd "$GAMEDIR"
> "$GAMEDIR/log.txt" && exec > >(tee "$GAMEDIR/log.txt") 2>&1

# First launch: unpack the guide images and achievement badges.
if [ -f "assets.tar.gz" ]; then
  pm_message "Unpacking game assets, please wait..."
  if gunzip -c "assets.tar.gz" | tar --no-same-owner -xf -; then
    rm -f "assets.tar.gz"
  else
    pm_message "Could not unpack assets.tar.gz. Check the free space, then launch again."
    sleep 5
    pm_finish
    exit 1
  fi
fi

# Find, convert and verify the player's cartridge dump (see README.md).
if ! message=$(python3 "$GAMEDIR/tools/prepare_rom.py" "$GAME" "$GAMEDIR/roms" 2>&1); then
  echo "$message"
  pm_message "$message"
  sleep 8
  pm_finish
  exit 1
fi
[ -n "$message" ] && echo "$message"

export GENESIS_USER_DIR="$GAMEDIR/user"
mkdir -p "$GENESIS_USER_DIR"
export SDL_GAMECONTROLLERCONFIG="$sdl_controllerconfig"
# R36H: ALSA buffers under 21 ms underrun; keep the engine queue at its 20 ms minimum.
export SDL_AUDIO_DEVICE_SAMPLE_FRAMES=512
export GENESIS_AUDIO_DEVICE_SAMPLES=512
export GENESIS_AUDIO_TARGET_MS=20

# R36H panel (77 Hz and 59.94 Hz modes): play fullscreen on the mode closest to 60 Hz.
export GENESIS_FULLSCREEN_HZ=59.92

$GPTOKEYB "$BINARY" &
pm_platform_helper "$GAMEDIR/$BINARY"
./"$BINARY" --no-launcher --fullscreen --widescreen off "$GAMEDIR/roms/db${GAME}.md"

pm_finish
