"""PGO build for the GoodLuckOS ARMv7 port: generate -> collect -> merge -> use.

One command rebuilds everything from the current sources:

    python tools/goodluckos_pgo.py all --lab-root LAB --roms DIR --qemu QEMU_SYSTEM_X86_64 \\
        --profile-runtime NDK/.../libclang_rt.profile-arm-android.a

Training runs the two scripted routes under qemu-arm in the lab VM. `compare`
runs two builds A/B/B/A and requires identical machine-state and audio hashes.
`use --source TREE --profile FILE.profdata` builds another tree with an existing
profile and reports the functions that changed.
ROMs, profiles and logs stay under the work directory; never publish them.
"""

import argparse
import contextlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

from goodluckos_vm import add_lab_arguments, run_job

ROOT = Path(__file__).resolve().parents[1]
GAMES = {
    "db1": ("DynaBrothers1AOT", "db1.md", "games/db1/scenes/r36s-normal1-battle.input", 6200),
    "db2": ("DynaBrothers2AOT", "db2.md", "games/db2special/scenes/player-normal2.input", 9800),
}
PROGRAMS = [game[0] for game in GAMES.values()]
RUNTIME_PATH = "lib/arm-unknown-linux-gnueabihf/libclang_rt.profile.a"
WARNING = re.compile(r"(function control flow change.*?\(hash mismatch\)|function basic block count change.*?"
                     r"|no profile data available for function)\s+(\S+) Hash = \d+"
                     r"(?: up to (\d+) count discarded)?")


@contextlib.contextmanager
def lock(path):
    """Optional host-wide mutex (a directory) around builds and VM runs."""
    if not path:
        yield
        return
    while True:
        try:
            os.mkdir(path)
            break
        except FileExistsError:
            time.sleep(10)
    try:
        yield
    finally:
        os.rmdir(path)


def tool(args, name):
    found = shutil.which(name, path=str(args.llvm_bin) if args.llvm_bin else None)
    if not found:
        raise SystemExit(f"{name} not found; set --llvm-bin")
    return found


def logged(command, log, env=None):
    print("+", " ".join(map(str, command)), f"(log: {log})", flush=True)
    log.parent.mkdir(parents=True, exist_ok=True)
    with open(log, "wb") as handle:
        result = subprocess.run(command, stdout=handle, stderr=subprocess.STDOUT, env=env)
    if result.returncode:
        tail = log.read_text(errors="replace").splitlines()[-40:]
        raise SystemExit("\n".join(tail) + f"\nCommand failed with {result.returncode}; see {log}")


def setup(args):
    """Make the link-only resource directory with the ARM profile runtime."""
    source = args.profile_runtime
    if not source:
        roots = [os.getenv("ANDROID_NDK_HOME"), os.getenv("ANDROID_NDK_ROOT")]
        for sdk in (os.getenv("ANDROID_HOME"), os.path.expandvars("%LOCALAPPDATA%/Android/Sdk")):
            if sdk and Path(sdk, "ndk").is_dir():
                roots += sorted(Path(sdk, "ndk").iterdir(), reverse=True)
        for root in filter(None, roots):
            source = next(Path(root).rglob("libclang_rt.profile-arm-android.a"), None)
            if source:
                break
    target = args.work / "runtime" / RUNTIME_PATH
    if source:
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
    if not target.is_file():
        raise SystemExit("Pass --profile-runtime (the NDK's libclang_rt.profile-arm-android.a)")


def build(args, mode, directory, extra=(), targets=PROGRAMS, clean=False):
    lab = Path(args.lab_root) if args.lab_root else None
    sysroot = args.sysroot or (lab and lab / "local/goodluckos/sysroot")
    include = args.sdl_include or (lab and lab / "build/r36s/sdl2/include")
    library = args.sdl_library or (lab and next((lab / "local/goodluckos/a33/usr/lib").glob("libSDL2-2.0.so.0.*"), None))
    if not (sysroot and include and library):
        raise SystemExit("Set --lab-root, or --sysroot, --sdl-include and --sdl-library")
    env = dict(os.environ, DYNA_GOODLUCKOS_SYSROOT=Path(sysroot).as_posix())
    if args.llvm_bin:
        env["PATH"] = f"{args.llvm_bin}{os.pathsep}{env['PATH']}"
    source = args.source.resolve()
    if not (source / "cmake/DynaPgo.cmake").is_file():
        # A tree without the PGO support: load ours after its CMakeLists has defined every target.
        hook = args.work / "pgo-inject.cmake"
        args.work.mkdir(parents=True, exist_ok=True)
        support = (ROOT / "cmake/DynaPgo.cmake").as_posix()
        print(f'cmake_language(DEFER CALL include "{support}")', file=open(hook, "w"), flush=True)
        extra = [*extra, f"-DCMAKE_PROJECT_DynaBrothersRecomp_INCLUDE={hook.as_posix()}"]
    configure = ["cmake", "-G", "Ninja", "-S", source, "-B", directory,
                 f"-DCMAKE_TOOLCHAIN_FILE={(source / 'platform/goodluckos/armv7-focal.cmake').as_posix()}",
                 "-DCMAKE_BUILD_TYPE=Release", "-DDYNA_LAUNCHER_UI=OFF", "-DDYNA_R36S=ON",
                 f"-DSDL2_DIR={(source / 'platform/goodluckos').as_posix()}",
                 f"-DDYNA_GOODLUCKOS_SDL2_INCLUDE={Path(include).as_posix()}",
                 f"-DDYNA_GOODLUCKOS_SDL2_LIBRARY={Path(library).as_posix()}",
                 f"-DDYNA_PGO={mode}", *extra, *args.cmake_arg]
    with lock(args.lock):
        logged(configure, directory.parent / f"{directory.name}-configure.log", env)
        command = ["cmake", "--build", directory, "--parallel", str(args.jobs),
                   "--target", *targets, *(["--clean-first"] if clean else [])]
        logged(command, directory.parent / f"{directory.name}-build.log", env)


def gen(args):
    setup(args)
    build(args, "GENERATE", args.work / "gen",
          [f"-DDYNA_PGO_RESOURCE_DIR={(args.work / 'runtime').as_posix()}"])


def stage_files(args, game, directories):
    """Lab VM files for one game: each build's executable, the cartridge, the route and assets."""
    program, rom, tape, _ = GAMES[game]
    if not args.roms or not (args.roms / rom).is_file():
        raise SystemExit(f"--roms must be a directory holding {rom}")
    files = {f"game/{rom}": args.roms / rom, f"game/{Path(tape).name}": ROOT / tape}
    for label, directory in directories.items():
        # Both legs keep the program name; the assets sit beside it.
        files[f"game/{label}{program}"] = directory / program
    assets = next(iter(directories.values())) / "assets"
    for path in sorted(assets.rglob("*")):
        if path.is_file() and "manuals" not in path.parts:
            files[f"game/assets/{path.relative_to(assets).as_posix()}"] = path
    return files


def leg(tag, game, executable, environment=""):
    _, rom, tape, frames = GAMES[game]
    return (f"B=/usr/bin/busybox\ncd /lab/game\n$B mkdir -p /tmp/user-{tag}\necho LEG_START {tag}\n"
            f"GENESIS_USER_DIR=/tmp/user-{tag} GENESIS_NO_VSYNC=1 {environment} ../qemu-arm -cpu cortex-a7 "
            f"-L /firmware -E LD_LIBRARY_PATH=/lab/sim ./{executable} --no-launcher --widescreen off "
            f"--window-size 640x480 --measure-runtime {frames} --runtime-uncapped "
            f"--input-script ./{Path(tape).name} ./{rom} > /tmp/out/{tag}.log 2>&1\n"
            f"echo $? > /tmp/out/{tag}.exit\necho LEG_EXIT {tag}\n")


def result(directory, tag, game):
    status = (directory / f"{tag}.exit").read_text().strip()
    log = (directory / f"{tag}.log").read_text(errors="replace")
    line = re.search(r"^GENESISRECOMP_BENCHMARK (\{.*\})", log, re.M)
    if status != "0" or not line:
        raise SystemExit(f"{tag} failed with exit {status}; see {directory / (tag + '.log')}")
    data = json.loads(line[1])
    if not data["complete"] or data["frames"] != GAMES[game][3]:
        raise SystemExit(f"{tag} stopped early at frame {data['frames']}")
    return data


def collect(args):
    profiles = args.work / "profiles"
    if profiles.exists():
        shutil.rmtree(profiles)
    profiles.mkdir(parents=True)
    for game in args.games:
        program = GAMES[game][0]
        files = stage_files(args, game, {"": args.work / "gen"})
        job = leg(game, game, program, f"LLVM_PROFILE_FILE=/tmp/out/{game}.profraw")
        with lock(args.lock):
            output = run_job(args, f"collect-{game}", job, files, args.work / "collect")
        result(output, game, game)
        shutil.copyfile(output / f"{game}.profraw", profiles / f"{game}.profraw")


def profile_counts(text):
    """{function name: sum of its counters} from llvm-profdata's text format."""
    counts = {}
    for block in re.split(r"\n\s*\n", text):
        lines = [line for line in block.splitlines() if line and not line.startswith(("#", ":"))]
        if len(lines) < 4:
            continue
        number = int(lines[2])
        counts[lines[0]] = counts.get(lines[0], 0) + sum(int(value) for value in lines[3:3 + number])
    return counts


def merge(args):
    raw = args.profraw or sorted((args.work / "profiles").glob("*.profraw"))
    if not raw:
        raise SystemExit("No .profraw files; run collect or pass --profraw")
    profdata = tool(args, "llvm-profdata")
    merged = args.work / "merged.profdata"
    args.work.mkdir(parents=True, exist_ok=True)
    subprocess.run([profdata, "merge", "-o", merged, *raw], check=True)
    text_file = args.work / "merged.proftext"
    subprocess.run([profdata, "merge", "--text", "-o", text_file, merged], check=True)
    text = text_file.read_text(encoding="utf-8")
    if args.strip_paths:
        # For data gathered without -static-func-full-module-prefix=false.
        text = re.sub(r"(?m)^[^#:\n][^\n]*[\\/]([^\\/\n]+[;:][^\\/\n]+)$", r"\1", text)
        text_file.write_text(text, encoding="utf-8", newline="\n")
        subprocess.run([profdata, "merge", "-o", merged, text_file], check=True)
    counts = profile_counts(text)
    summary = {"profraw": [str(path) for path in raw], "functions": len(counts),
               "executed_functions": sum(1 for value in counts.values() if value),
               "total_count": sum(counts.values())}
    (args.work / "profile-summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    text_file.unlink()
    print(json.dumps(summary, indent=2))


def report(args, log):
    """Summarize how much of the profile the current sources could not use."""
    found = {"mismatch": {}, "missing": {}}
    for kind, name, discarded in WARNING.findall(log.read_text(errors="replace")):
        group = found["missing" if kind.startswith("no profile") else "mismatch"]
        group[name] = max(group.get(name, 0), int(discarded or 0))
    summary = json.loads(((args.profile.parent if args.profile else args.work) / "profile-summary.json").read_text())
    discarded = sum(found["mismatch"].values())
    data = {"changed_functions": len(found["mismatch"]), "functions_without_data": len(found["missing"]),
            "discarded_count": discarded,
            "discarded_percent": 100.0 * discarded / max(1, summary["total_count"]),
            "changed": dict(sorted(found["mismatch"].items(), key=lambda item: -item[1])),
            "without_data": sorted(found["missing"])}
    (args.work / "use-report.json").write_text(json.dumps(data, indent=2) + "\n")
    print(f"PGO coverage: {data['changed_functions']} changed functions "
          f"({data['discarded_percent']:.2f}% of profile counts discarded), "
          f"{data['functions_without_data']} functions without data; see {args.work / 'use-report.json'}")
    if data["discarded_percent"] > args.max_discarded:
        raise SystemExit("The profile is stale for these sources: run the 'all' command again")


def use(args):
    merged = (args.profile or args.work / "merged.profdata").resolve()
    directory = args.work / "use"
    build(args, "USE", directory, [f"-DDYNA_PGO_PROFILE={merged.resolve().as_posix()}"],
          targets=[*PROGRAMS, "DynaBroCollection"], clean=True)
    report(args, args.work / "use-build.log")


def compare(args):
    """A/B/B/A in the VM; any state or audio hash difference is an error."""
    builds = {"A-": args.a.resolve(), "B-": args.b.resolve()}
    summary = {}
    for game in args.games:
        program = GAMES[game][0]
        files = stage_files(args, game, builds)
        order = [f"{side}{index}" for index, side in enumerate("ABBA", 1)]
        job = "".join(leg(f"{game}-{tag}", game, f"{tag[0]}-{program}") for tag in order)
        with lock(args.lock):
            output = run_job(args, f"compare-{game}", job, files, args.work / "compare")
        legs = {tag: result(output, f"{game}-{tag}", game) for tag in order}
        hashes = {(data["state_fnv1a64"], data["audio_state_fnv1a64"]) for data in legs.values()}
        entry = {"identical_hashes": len(hashes) == 1, "hashes": sorted(hashes), "legs": legs}
        for key in ("seconds", "cpu_seconds"):
            a = (legs["A1"][key] + legs["A4"][key]) / 2
            b = (legs["B2"][key] + legs["B3"][key]) / 2
            entry[key] = {"A": a, "B": b, "B_vs_A_percent": 100.0 * (b - a) / a,
                          "speedup": a / b}
        summary[game] = entry
        (args.work / "compare" / f"{game}.json").write_text(json.dumps(entry, indent=2) + "\n")
        print(game, json.dumps({key: entry[key] for key in
                                ("identical_hashes", "hashes", "seconds", "cpu_seconds")}), flush=True)
    if not all(entry["identical_hashes"] for entry in summary.values()):
        raise SystemExit("State or audio hashes differ between the builds")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("step", choices=("all", "setup", "gen", "collect", "merge", "use", "compare"))
    parser.add_argument("a", nargs="?", type=Path, help="compare: reference build directory")
    parser.add_argument("b", nargs="?", type=Path, help="compare: candidate build directory")
    parser.add_argument("--source", type=Path, default=ROOT, help="Source tree to build")
    parser.add_argument("--profile", type=Path,
                        help="use: an existing .profdata (with its profile-summary.json beside it)")
    parser.add_argument("--work", type=Path, default=ROOT / "build/goodluckos-pgo")
    parser.add_argument("--roms", type=Path, help="Directory with db1.md and db2.md")
    parser.add_argument("--games", nargs="+", choices=GAMES, default=list(GAMES))
    parser.add_argument("--sysroot", type=Path, default=os.getenv("DYNA_GOODLUCKOS_SYSROOT"))
    parser.add_argument("--sdl-include", type=Path)
    parser.add_argument("--sdl-library", type=Path)
    parser.add_argument("--profile-runtime", type=Path, default=os.getenv("DYNA_ARM_PROFILE_RUNTIME"))
    parser.add_argument("--llvm-bin", type=Path, help="Directory of clang and llvm-profdata (default: PATH)")
    parser.add_argument("--cmake-arg", action="append", default=[], help="Extra configure argument")
    parser.add_argument("--jobs", "-j", type=int, default=2)
    parser.add_argument("--lock", type=Path, help="Directory used as a mutex around heavy steps")
    parser.add_argument("--profraw", type=Path, nargs="+", help="merge: raw profiles from elsewhere")
    parser.add_argument("--strip-paths", action="store_true",
                        help="merge: rename file-local functions to the source basename")
    parser.add_argument("--max-discarded", type=float, default=5.0,
                        help="use: fail above this percentage of discarded profile counts")
    add_lab_arguments(parser)
    args = parser.parse_args()
    args.work = args.work.resolve()
    if args.step == "compare" and not (args.a and args.b):
        parser.error("compare needs two build directories")
    if args.step == "all":
        for step in (gen, collect, merge, use):
            step(args)
    else:
        {"setup": setup, "gen": gen, "collect": collect, "merge": merge, "use": use,
         "compare": compare}[args.step](args)


if __name__ == "__main__":
    sys.exit(main())
