"""Package an ARM hard-float port for the GoodLuckOS HOME partition."""

import argparse
import hashlib
from pathlib import Path
import re
import subprocess
import tempfile
import zipfile

from package_r36s import PROGRAMS, ROOT, put

DIAG_TAPES = (
    ("games/db1/scenes/r36s-normal1-battle.input", "db1-normal1.input"),
    ("games/db2special/scenes/player-normal2.input", "db2-normal2.input"),
)
# Fixed names of the drop-in executables compared by diag.cases.
DIAG_NAME = r"DynaBrothers[12](?!AOT$)[A-Za-z0-9_-]+"


def diag_tapes(folder):
    """Input tapes of the matrix, without screenshot writes inside the measured run."""
    for source, name in DIAG_TAPES:
        lines = (ROOT / source).read_text(encoding="utf-8").splitlines()
        tape = folder / name
        tape.write_text("".join(line + "\n" for line in lines
                                if not line.lstrip().upper().startswith("SCREENSHOT")),
                        encoding="utf-8", newline="\n")
        yield tape, name


ACCOUNT_TEMPLATE = ("# Cuenta de RetroAchievements para Dyna Brothers.\r\n"
    "# Escribe usuario y contrasena y abre Vincular-RetroAchievements-Dyna.bat en el PC.\r\n"
    "# La contrasena se borra de este archivo despues de usarla.\r\nusuario=\r\ncontrasena=\r\n")
LINK_BAT = ("@echo off\r\n"
    "rem Vincula esta tarjeta con RetroAchievements para Dyna Brothers 1 y 2 desde el PC.\r\n"
    "python \"%~dp0ports\\dynabrocollection\\ra_card_link.py\" \"%~d0/\"\r\n"
    "if errorlevel 9009 echo No se encontro Python. Instala Python 3 desde python.org.\r\npause\r\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stage", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--readelf", default="llvm-readelf")
    parser.add_argument("--strip", default="llvm-strip", help="ARM-capable strip tool")
    diagnostics = parser.add_mutually_exclusive_group()
    diagnostics.add_argument("--device-diagnostics", action="store_true")
    diagnostics.add_argument("--device-qualification", action="store_true")
    parser.add_argument("--qualification-reference", type=Path,
                        help="Previous DB1 ARM hard-float executable for a matched device run")
    parser.add_argument("--qualification-candidate", type=Path,
                        help="Separate experimental DB1 executable used only by the device diagnostic")
    parser.add_argument("--compare-original", action="store_true",
                        help="Compare native Japanese, reference English and candidate English")
    parser.add_argument("--device-diag-total", action="store_true",
                        help="Add the unattended matrix entry (diag.sh, diag.cases, input tapes)")
    parser.add_argument("--diag-binary", action="append", default=[], metavar="NAME=PATH",
                        help="Extra executable, e.g. DynaBrothers1Candidate=PATH or DynaBrothers2PGO=PATH")
    parser.add_argument("--diag-screen", type=Path,
                        help="ARM DynaDiagScreen status program (platform/goodluckos/build-diag-screen.sh)")
    parser.add_argument("--diag-cases", type=Path, help="Replacement for the default diag.cases")
    args = parser.parse_args()
    if args.qualification_reference and not args.device_qualification:
        parser.error("--qualification-reference needs --device-qualification")
    if args.qualification_candidate and not args.qualification_reference:
        parser.error("--qualification-candidate needs --qualification-reference")
    if args.compare_original and not args.qualification_candidate:
        parser.error("--compare-original needs --qualification-candidate")
    if (args.diag_binary or args.diag_screen or args.diag_cases) and not args.device_diag_total:
        parser.error("--diag-binary, --diag-screen and --diag-cases need --device-diag-total")
    platform = ROOT / "platform/goodluckos"
    port = "ports/dynabrocollection"
    executables = [(args.stage / name, name) for name in PROGRAMS]
    if args.qualification_reference:
        executables.append((args.qualification_reference, "DynaBrothers1Reference"))
    if args.qualification_candidate:
        executables.append((args.qualification_candidate, "DynaBrothers1Qualification"))
    for item in args.diag_binary:
        name, separator, source = item.partition("=")
        if not separator or not source or not re.fullmatch(DIAG_NAME, name):
            parser.error(f"--diag-binary expects DynaBrothers<1|2><Variant>=PATH, got {item}")
        executables.append((Path(source), name))
    if args.diag_screen:
        executables.append((args.diag_screen, "DynaDiagScreen"))
    names = [name for _, name in executables]
    if len(names) != len(set(names)):
        parser.error("Each executable name can be packaged once")
    for binary, destination in executables:
        elf = subprocess.check_output(
            [args.readelf, "-h", "-l", "-A", str(binary)], text=True
        )
        if not all(re.search(pattern, elf) for pattern in (
            r"Class:\s+ELF32", r"Machine:\s+ARM\b", r"AAPCS VFP|VFP registers",
            r"\[Requesting program interpreter: /lib/ld-linux-armhf\.so\.3\]",
        )):
            parser.error(f"{destination} must be an ARM hard-float executable")

    entries = [(platform / name, name, name.endswith(".sh")) for name in ("launch.sh", "README.md")]
    entries.append((args.stage / "THIRD_PARTY_NOTICES.md", "THIRD_PARTY_NOTICES.md", False))
    entries.append((ROOT / "platform/r36s/collect-debug.sh", "debug/collect.sh", True))
    # RetroAchievements: link the card from a PC (account, sets, badges, queued unlocks).
    entries.append((ROOT / "tools/ra_card_link.py", "ra_card_link.py", False))
    if args.device_diagnostics:
        entries.append((platform / "profile.sh", "profile.sh", True))
        entries.append((platform / "profile-raster.sh", "profile-raster.sh", True))
    if args.device_qualification:
        entries.append((platform / "qualify.sh", "qualify.sh", True))
    if args.device_diagnostics or args.device_qualification:
        entries.append((ROOT / "games/db1/scenes/r36s-normal1-battle.input", "debug/normal1.input", False))
    if args.device_diag_total:
        entries.append((platform / "diag.sh", "diag.sh", True))
        entries.append((args.diag_cases or platform / "diag.cases", "diag.cases", False))
    for directory in ("assets", "licenses"):
        path = args.stage / directory
        if not path.is_dir():
            parser.error(f"Missing staged {directory}")
        for item in sorted(path.rglob("*")):
            if item.is_symlink() or item.suffix.lower() in {".bin", ".md", ".smd", ".gen", ".bps"}:
                parser.error(f"Unexpected staged entry {item}")
            if item.is_file():
                entries.append((item, item.relative_to(args.stage).as_posix(), False))

    with tempfile.TemporaryDirectory() as temp:
        for source, name in executables:
            if name == "DynaBrothers1Reference":
                entries.append((source, name, True))
                continue
            binary = Path(temp) / name
            subprocess.run([args.strip, "--strip-unneeded", "-o", str(binary), str(source)], check=True)
            entries.append((binary, name, True))
        if args.device_diag_total:
            for source, name in diag_tapes(Path(temp)):
                entries.append((source, f"debug/diag/{name}", False))
        with zipfile.ZipFile(args.output, "x", zipfile.ZIP_DEFLATED) as archive:
            put(archive, platform / "dynabrocollection.puppy",
                ".local/share/applications/dynabrocollection.puppy", text_file=True)
            if args.device_diagnostics:
                for name in ("dynabrocollection-profile.puppy", "dynabrocollection-raster.puppy"):
                    put(archive, platform / name, f".local/share/applications/{name}", text_file=True)
            if args.device_diag_total:
                name = "dynabrocollection-diag.puppy"
                put(archive, platform / name, f".local/share/applications/{name}", text_file=True)
            if args.device_qualification:
                name = "dynabrocollection-qualify.puppy"
                menu = platform / name
                if args.compare_original:
                    menu_text = menu.read_text(encoding="utf-8").replace(
                        "/qualify.sh\n", "/qualify.sh --compare-original\n"
                    )
                    menu = Path(temp) / name
                    menu.write_text(menu_text, encoding="utf-8")
                put(archive, menu, f".local/share/applications/{name}", text_file=True)
            archive.writestr(f"{port}/roms/", "")
            archive.writestr(f"{port}/retroachievements_cuenta.txt", ACCOUNT_TEMPLATE)
            archive.writestr("Vincular-RetroAchievements-Dyna.bat", LINK_BAT)
            for path, name, executable in entries:
                put(archive, path, f"{port}/{name}", executable=executable,
                    text_file=path.suffix in {".sh", ".md", ".input", ".cases"})
    digest = hashlib.sha256(args.output.read_bytes()).hexdigest()
    args.output.with_suffix(args.output.suffix + ".sha256").write_text(
        f"{digest}  {args.output.name}\n", encoding="ascii"
    )


if __name__ == "__main__":
    main()
