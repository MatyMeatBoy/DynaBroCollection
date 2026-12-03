## Notes

DynaBroCollection is a native recompilation of *Dyna Brothers* and *Dyna Brothers 2 Special* for the Mega Drive. It does not emulate the console: the game code was translated ahead of time into a native aarch64 program.

The port includes no game data. Copy your own Japanese cartridge dumps to `ports/dynabrocollection/roms/`. Any file name works, as plain `.md`, `.bin` or `.gen`, interleaved `.smd`, a dump with a 512-byte copier header, or a `.zip` holding any of them. On first launch the port finds the dump, converts it if needed, checks its CRC32 and saves it as `db1.md` or `db2.md`. Only after the copy is verified does it delete the original. A `.zip` holding both games is kept until the second game has taken its dump. If no supported version is found, nothing is deleted and the screen lists the files it saw with their CRC32.

| Game | Version | Size | CRC32 |
| --- | --- | --- | --- |
| Dyna Brothers | Japan (original) | 1 MiB | `360C1B20` |
| Dyna Brothers | Japan, partial English patches | 1 MiB | `C1E5C0DA`, `2740C64E`, `3BE23E09`, `950A8FC3`, `38B20F8F` |
| Dyna Brothers 2 Special | Japan (original) | 2.5 MiB | `BA3554BC` |
| Dyna Brothers 2 Special | Japan, partial English gameplay prompts | 2.5 MiB | `493C1036` |

Both games were released only in Japan; there are no other regions or revisions.

Both games start with a partial English translation. Saves, settings and achievements stay in `ports/dynabrocollection/user/`.

On panels with more than one refresh rate, such as the R36H (77 Hz and 59.94 Hz), the game plays on the mode closest to 60 Hz and switches back when you quit. This removes judder and tearing.

Hold SELECT for two seconds in game to open Extras: level selection, a game guide, achievements and, in Dyna Brothers, the optional SMOOTH MOVEMENT fix (off by default).

Thanks to CSK Research Institute for the original games, to Tybis for the English translation base of Dyna Brothers and its RetroAchievements set, and to the authors of GenesisRecomp, SDL and rcheevos.

## Controls

| Button | Action |
| --- | --- |
| D-pad | Move the cursor |
| B (bottom) | Camera control |
| A (right) | Cancel |
| R2, or X in battle | Accept |
| START | Skip the intro, menus, pause |
| SELECT (hold 2 s) | Extras |
| SELECT + START | Quit |

## Compile

Source and build guide: <https://github.com/MatyMeatBoy/DynaBroCollection> (branch `work/dynabrothers`, `platform/r36s/README.md`). The game modules are generated from your own dumps with `python tools/build.py`, then built for aarch64 with Clang and an Ubuntu 20.04 sysroot:

```sh
cmake -S . -B build/r36s/game -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=platform/r36s/aarch64-focal.cmake \
  -DCMAKE_BUILD_TYPE=Release -DDYNA_LAUNCHER_UI=OFF -DDYNA_R36S=ON
cmake --build build/r36s/game --target DynaBrothers1AOT DynaBrothers2AOT
bash platform/r36s/build-drm-refresh.sh
python tools/package_portmaster.py build/r36s/stage out/portmaster
```
