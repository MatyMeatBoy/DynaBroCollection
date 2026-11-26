# RetroAchievements

Official RetroAchievements sets, separate from the local achievements
(`docs/db1-achievement-contracts.md`, `docs/db2-achievement-contracts.md`) and
from the RecompLauncher channel (`docs/recomp-achievements.md`).

Ported from ReKHCoM's client (`port/achievements/ra_client.c`). Softcore only.

## Build

`-DDYNA_RETROACHIEVEMENTS=ON` (default OFF). It compiles the unmodified
rcheevos v12.5.0 in `third_party/rcheevos` with every external symbol renamed
to `dyna_*` by `third_party/rcheevos/dyna_rc_prefix.h`. The RecompAchievements
SDK links its own modified rcheevos runtime into the same executables, and the
renaming keeps the two apart. After updating rcheevos, regenerate the header
with `python tools/gen_rc_prefix.py`.

Windows has the HTTPS transport (WinHTTP, limited to retroachievements.org).
Other builds compute the hash and stay offline, and their status says so.

## Sign-in

The game reads `retroachievements.ini` from the profile folder (the folder
that holds `dynabrothers-video.ini`):

```
enabled=1
username=YOUR_NAME
password=YOUR_PASSWORD
submit=1
```

- The password is used once, exchanged for a token, and then removed from the
  file.
- The token is kept in `retroachievements.auth`, DPAPI-encrypted for the
  Windows user (a 0600 file on other systems).
- `submit=0` evaluates and shows unlocks without sending them, for validating
  a set.

## Identification and memory

- **Game:** MD5 of the original cartridge (`RC_CONSOLE_MEGA_DRIVE`, whole
  file). It is computed in `entry()` before the translation is applied.
  - DB1 JP: `909e835620e1ee74862b759a3bf81ff6`
  - DB2 Special: `53f0bcf292f2b7a01d11b2061abb92e7`
- **Memory:** Genesis Plus GX layout. RA 0x000000-0x00FFFF is 68K work RAM
  with byte pairs swapped (RA address `a` is 68K byte `$FF0000 + (a ^ 1)`).
  RA 0x010000-0x01FFFF is cartridge RAM by `address & 0xFFFF`.
  `tests/ra_session_test.c` covers the mapping.
- **When it stops:** RetroAchievements stops for the session on diagnostic
  replays, scripted input, and the DB2 cheat code ($FF04C2 = "UHYo").
  `rc_client_reset` runs when a save is loaded.
- **Notices:** they use the local achievement toast (`dyna_achievement_ui_notify`).

## Offline first

The first time a set is fetched, it is cached in `ra-cache/` in the profile
(`achievementsets-<hash>.json`, `startsession-<game>.json`, `badges/*.png`).
`tools/ra_card_link.py` can also fill this cache from a PC.

With no network:

- The session signs in from the saved token and loads the cached set.
- Unlocks pop at once. They are recorded in `retroachievements_unlocked.txt`,
  so they stay unlocked and never pop twice.
- They also wait in `retroachievements_pending.txt` until the server accepts
  them, with their real age.

The startsession reply that rc_client sees is always the server's unlocks
(live or cached) plus this device's own. `DYNA_RA_OFFLINE=1` simulates no
network for tests.

## Transport

- **Windows:** WinHTTP.
- **Linux:** OpenSSL (`libssl.so.3`, else `1.1`), opened at run time
  (`games/dyna_ra_https_linux.inc`, from ReKHCoM). Certificates are always
  verified against `assets/ra/cacert.pem` or the system bundle. Without
  OpenSSL it stays offline.
- **Hosts:** requests go only to retroachievements.org hosts.

## Handheld card (GA36 / R36S)

Run `python tools/ra_card_link.py F:/` (or the SD's
`Vincular-RetroAchievements-Dyna.bat`) on a PC with internet. The account
comes from, in order:

1. `ports/dynabrocollection/retroachievements_cuenta.txt` (`usuario=` /
   `contrasena=`). The password is removed after use.
2. The token already on the card.
3. ReKHCoM's linked account on the same card.

The tool then:

- caches both sets, your unlocks and every badge;
- sends the unlocks the console queued.

## Validation

- **Byte order:** the DB1 "Normal NN" triggers read the 16-bit value at RA
  `0x30` in 44510..48876. The reference route asserts `$FF0030 = $B3A6`
  (46022) at stage 1. That value is in range only with the `a ^ 1` swap.
- **Sets:** both sets load by hash with a real account: Dyna Brothers (game
  5362, 77 achievements) and Dyna Brothers 2 Special.
- **"Warning: Unknown Emulator":** RetroAchievements adds this achievement
  for clients it does not recognize (it blocks hardcore, not softcore).

## Not validated yet

- An official trigger firing during real play.
- Android transport (offline only).
