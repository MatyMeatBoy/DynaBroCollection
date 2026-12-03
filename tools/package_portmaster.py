"""Build the PortMaster-New folder and zip for the aarch64 handheld port.

Usage: package_portmaster.py <stage> <out dir> [--strip llvm-strip] [--screenshot png]

<stage> is the R36S install prefix (DynaBrothers1AOT, DynaBrothers2AOT, assets/,
licenses/, THIRD_PARTY_NOTICES.md). The bundled SDL libraries are left out:
PortMaster ports use the CFW's SDL2. Output: <out>/dynabrocollection/ (PR layout:
launchers and metadata next to the game folder) and <out>/dynabrocollection.zip.
"""
import argparse
import io
import shutil
import subprocess
import tarfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PM = ROOT / "platform/r36s/portmaster"
NAME = "dynabrocollection"
LAUNCHERS = ("Dyna Brothers.sh", "Dyna Brothers 2 Special.sh")
PROGRAMS = ("DynaBrothers1AOT", "DynaBrothers2AOT")
NOTICE_LINK = "[upstream-pins.json](docs/research/upstream-pins.json)"
NOTICE_REPO = "[upstream-pins.json](https://github.com/MatyMeatBoy/DynaBroCollection/blob/work/dynabrothers/docs/research/upstream-pins.json)"


def lf(path):
    return path.read_bytes().replace(b"\r\n", b"\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("stage", type=Path)
    ap.add_argument("out", type=Path)
    ap.add_argument("--strip", default="llvm-strip")
    ap.add_argument("--screenshot", type=Path)
    a = ap.parse_args()
    port = a.out / NAME
    game = port / NAME
    if port.exists():
        shutil.rmtree(port)
    (game / "tools").mkdir(parents=True)
    (game / "roms").mkdir()

    for name in LAUNCHERS + ("README.md", "port.json", "gameinfo.xml"):
        (port / name).write_bytes(lf(PM / name))
    shot = a.screenshot or a.stage / "screenshot.png"
    shutil.copy2(shot, port / "screenshot.png")
    shutil.copy2(PM / "cover.png", port / "cover.png")

    for name in PROGRAMS:
        shutil.copy2(a.stage / name, game / name)
        subprocess.run([a.strip, "--strip-unneeded", str(game / name)], check=True)
    (game / "tools/prepare_rom.py").write_bytes(lf(ROOT / "platform/r36s/prepare_rom.py"))
    shutil.copytree(a.stage / "licenses", game / "licenses")
    notices = (a.stage / "THIRD_PARTY_NOTICES.md").read_text(encoding="utf-8")
    (game / "THIRD_PARTY_NOTICES.md").write_text(notices.replace(NOTICE_LINK, NOTICE_REPO), encoding="utf-8", newline="\n")
    (game / "roms/README.txt").write_text(
        "Copy your own cartridge dumps here. See README.md in the port folder for the supported versions.\n",
        encoding="ascii", newline="\n")

    # Hundreds of guide images and badges: one archive, unpacked on first launch.
    with tarfile.open(game / "assets.tar.gz", "w:gz") as tar:
        for path in sorted((a.stage / "assets").rglob("*")):
            info = tar.gettarinfo(str(path), arcname=path.relative_to(a.stage).as_posix())
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            if path.is_file():
                with path.open("rb") as f:
                    tar.addfile(info, f)
            else:
                tar.addfile(info)

    executable = set(LAUNCHERS) | {f"{NAME}/{p}" for p in PROGRAMS} | {f"{NAME}/tools/prepare_rom.py"}
    zpath = a.out / f"{NAME}.zip"
    zpath.unlink(missing_ok=True)
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        for path in sorted(port.rglob("*")):
            rel = path.relative_to(port).as_posix()
            if path.is_dir():
                continue
            # Installed layout: metadata and the images live inside the game folder.
            if rel in ("README.md", "port.json", "gameinfo.xml", "screenshot.png", "cover.png"):
                rel = f"{NAME}/{rel}"
            info = zipfile.ZipInfo.from_file(path, rel)
            info.create_system = 3
            info.external_attr = (0o100755 if rel in executable else 0o100644) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            with path.open("rb") as f:
                z.writestr(info, f.read())
    print(port)
    print(zpath)


if __name__ == "__main__":
    main()
