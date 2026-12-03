#!/usr/bin/env python3
"""Find, convert and verify the player's cartridge dump for DynaBroCollection.

Usage: prepare_rom.py <game 1|2> <roms folder>

Looks in the roms folder for .md/.bin/.gen/.smd files and .zip archives,
converts interleaved SMD dumps and dumps with a 512-byte copier header to a
plain image, checks its CRC32 against the versions the game accepts, writes
the game's image in that folder, verifies the written file and only then deletes the source.
Nothing is deleted when no accepted version is found. Exit codes: 0 ready,
1 nothing accepted (message on stdout), 2 usage error.
"""
import os
import sys
import zipfile
import zlib

GAMES = {
    1: {
        "name": "Dyna Brothers",
        "size": 0x100000,
        "crc": {
            0x360C1B20: "Japanese original",
            0xC1E5C0DA: "English translation (partial)",
            0x2740C64E: "English text repairs (partial)",
            0x3BE23E09: "English v0.2 map-label repairs (partial)",
            0x950A8FC3: "English previous text repairs (partial)",
            0x38B20F8F: "English speech repairs (partial)",
        },
    },
    2: {
        "name": "Dyna Brothers 2 Special",
        "size": 0x280000,
        "crc": {
            0xBA3554BC: "Japanese original",
            0x493C1036: "English gameplay prompts (partial)",
        },
    },
}
# Known dumps the port cannot run, with the reason shown to the player.
UNSUPPORTED = {
    0x47E0A64E: "Dyna Brothers 2 (Japan), the 1993 cartridge. Only the Special "
                "edition (Sega Channel / Virtual Console) is supported.",
}
EXTENSIONS = (".md", ".bin", ".gen", ".smd")
TARGET = {g: "db%d.%s" % (g, "md") for g in (1, 2)}


def deinterleave_smd(data):
    """SMD: 512-byte header, then 16 KiB blocks (odd bytes, then even bytes)."""
    body = data[512:]
    out = bytearray(len(body))
    for base in range(0, len(body), 0x4000):
        block = body[base:base + 0x4000]
        half = len(block) // 2
        out[base + 1:base + len(block):2] = block[:half]
        out[base:base + len(block):2] = block[half:half * 2]
    return bytes(out)


def candidates_from(data, name):
    """Yield (description, image) for every plausible reading of a dump."""
    yield name, data
    if len(data) > 512 and (len(data) - 512) % 0x4000 == 0:
        yield name + " (512-byte header removed)", data[512:]
        yield name + " (SMD de-interleaved)", deinterleave_smd(data)


def read_sources(folder, game):
    target = TARGET[game]
    for entry in sorted(os.listdir(folder)):
        path = os.path.join(folder, entry)
        low = entry.lower()
        if not os.path.isfile(path) or low in TARGET.values() or low.endswith(".tmp"):
            continue
        if low.endswith(EXTENSIONS):
            with open(path, "rb") as f:
                data = f.read()
            yield path, entry, data, False
        elif low.endswith(".zip"):
            try:
                with zipfile.ZipFile(path) as z:
                    roms = [(i.filename, z.read(i)) for i in z.infolist()
                            if i.filename.lower().endswith(EXTENSIONS) and i.file_size <= 0x800000]
            except (zipfile.BadZipFile, OSError) as e:
                print("Could not read %s: %s" % (entry, e))
                continue
            for member, data in roms:
                # A zip holding more than one dump is kept for the other game.
                yield path, entry + ":" + member, data, len(roms) > 1
    del target


def main():
    if len(sys.argv) != 3 or sys.argv[1] not in ("1", "2"):
        print(__doc__)
        return 2
    game, folder = int(sys.argv[1]), sys.argv[2]
    spec = GAMES[game]
    out = os.path.join(folder, TARGET[game])
    if os.path.isfile(out):
        with open(out, "rb") as f:
            crc = zlib.crc32(f.read()) & 0xFFFFFFFF
        if crc in spec["crc"]:
            return 0
        print("%s has CRC32 %08X, which is not a supported version." % (TARGET[game], crc))
        print("It was left as it is. Remove it and add a supported dump.")
        return 1
    seen = []
    for path, label, data, shared in read_sources(folder, game):
        for how, image in candidates_from(data, label):
            crc = zlib.crc32(image) & 0xFFFFFFFF
            if len(image) == spec["size"] and crc in spec["crc"]:
                tmp = out + ".tmp"
                with open(tmp, "wb") as f:
                    f.write(image)
                    f.flush()
                    os.fsync(f.fileno())
                with open(tmp, "rb") as f:
                    if zlib.crc32(f.read()) & 0xFFFFFFFF != crc:
                        os.remove(tmp)
                        print("Writing %s failed verification; nothing was deleted." % TARGET[game])
                        return 1
                os.replace(tmp, out)
                print("%s: %s (%s), CRC32 %08X." % (spec["name"], spec["crc"][crc], how, crc))
                if shared:
                    print("Kept %s: it also holds another dump." % os.path.basename(path))
                elif os.path.abspath(path) != os.path.abspath(out):
                    os.remove(path)
                    print("Removed the original %s to save space." % os.path.basename(path))
                return 0
        note = ""
        for _, image in candidates_from(data, label):
            known = UNSUPPORTED.get(zlib.crc32(image) & 0xFFFFFFFF)
            if known:
                note = " - not supported: " + known
                break
        seen.append("%s: %d bytes, CRC32 %08X%s" % (label, len(data), zlib.crc32(data) & 0xFFFFFFFF, note))
    print("No supported %s dump found in ports/dynabrocollection/roms/." % spec["name"])
    if seen:
        print("Files found (none matches a supported version):")
        for line in seen:
            print("  " + line)
    print("See README.md for the supported versions.")
    return 1


if __name__ == "__main__":
    sys.exit(main())
