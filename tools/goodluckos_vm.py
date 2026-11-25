"""Run ARMv7 programs with qemu-arm against the GoodLuckOS rootfs, inside an x86 lab VM.

The job script runs in /lab with $A set to the qemu-arm command line. Whatever it
leaves in /tmp/out comes back to the host through a raw disk.
"""

import gzip
import io
import os
from pathlib import Path
import stat
import subprocess
import sys
import tarfile

from r36s_vm.run import cpio, deb_payload

INIT = """#!/usr/bin/busybox sh
B=/usr/bin/busybox
export PATH=/usr/bin:/usr/sbin:/bin:/sbin
$B mount -t proc proc /proc
$B mount -t sysfs sysfs /sys
$B mount -t devtmpfs devtmpfs /dev
$B mkdir -p /firmware /tmp/out
depmod -a
modprobe virtio_pci || true
modprobe virtio_blk || true
modprobe ext4 || true
$B sleep 1
if $B mount -t ext4 -o ro,noload /dev/vda /firmware; then
 cd /lab
 export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy SDL_VIDEO_DRIVER=dummy SDL_AUDIO_DRIVER=dummy SDL_RENDER_DRIVER=software
 A="./qemu-arm -cpu cortex-a7 -L /firmware -E LD_LIBRARY_PATH=/lab/sim"
 . /lab/job.sh
 cd /tmp/out && $B tar -cf /dev/vdb . && echo VMRUN_OUTPUT_SAVED
 $B sync
fi
$B poweroff -f
"""
MODULES = {"virtio", "virtio_ring", "virtio_pci", "virtio_blk", "virtio_pci_modern_dev",
           "virtio_pci_legacy_dev", "ext4", "jbd2", "mbcache", "crc16", "crc32c_generic",
           "libcrc32c", "crc32c-intel", "crc32c_intel"}


def add_lab_arguments(parser):
    group = parser.add_argument_group("lab VM")
    group.add_argument("--lab-root", type=Path, default=os.getenv("DYNA_GOODLUCKOS_LAB_ROOT"),
                       help="Directory holding local/darkos-vm, local/goodluckos and build/goodluckos-sdl2-sim")
    group.add_argument("--qemu", type=Path, default=os.getenv("DYNA_QEMU_X86"),
                       help="qemu-system-x86_64 executable")
    group.add_argument("--accel", default="whpx", help="QEMU accelerator")
    group.add_argument("--vm-timeout", type=int, default=3600, help="Seconds per VM boot")


def run_job(args, name, job, files, workdir):
    """Boot once, run the shell text `job` with `files` {lab path: host path}; return the output dir."""
    if not args.lab_root or not args.qemu:
        raise SystemExit("The VM needs --lab-root and --qemu (or DYNA_GOODLUCKOS_LAB_ROOT, DYNA_QEMU_X86)")
    local = Path(args.lab_root) / "local"
    downloads = local / "darkos-vm"
    firmware = local / "goodluckos/a33/0.img"
    sdl = next((Path(args.lab_root) / "build/goodluckos-sdl2-sim").glob("libSDL2-2.0.so.0.*"))
    workdir.mkdir(parents=True, exist_ok=True)
    out_disk = workdir / f"{name}-out.img"
    with open(out_disk, "wb") as handle:
        handle.truncate(256 * 1024 * 1024)

    buffer = io.BytesIO()
    made = set()

    def mkdir(path):
        for part in [*reversed(Path(path).parents), Path(path)]:
            key = part.as_posix()
            if key != "." and key not in made:
                made.add(key)
                cpio(buffer, key, stat.S_IFDIR | 0o755)

    def add(path, data, mode=0o755):
        mkdir(Path(path).parent.as_posix())
        cpio(buffer, path, stat.S_IFREG | mode, data)

    add("lab/init", INIT.encode())
    add("lab/job.sh", job.replace("\r", "").encode())
    add("lab/sim/libSDL2-2.0.so.0", sdl.read_bytes())
    with tarfile.open(fileobj=deb_payload(downloads / "kernel-modules-amd64.deb")) as archive:
        for member in archive:
            path = Path(member.name)
            if member.isfile() and "modules" in path.parts and path.name.split(".ko")[0] in MODULES:
                add(Path("usr/lib", *path.parts[path.parts.index("modules"):]).as_posix(),
                    archive.extractfile(member).read(), 0o644)
    with tarfile.open(fileobj=deb_payload(downloads / "qemu-user-amd64.deb")) as package:
        member = next(m for m in package if m.isfile() and m.name.endswith("/qemu-arm"))
        add("lab/qemu-arm", package.extractfile(member).read())
    for destination, source in files.items():
        add("lab/" + destination, Path(source).read_bytes())
    cpio(buffer, "TRAILER!!!", 0)
    initrd = workdir / f"{name}.gz"
    # The installer initrd supplies the busybox userland; the second archive is overlaid on it.
    initrd.write_bytes((downloads / "installer-amd64-initrd.gz").read_bytes()
                       + gzip.compress(buffer.getvalue(), 1))
    del buffer
    command = [str(args.qemu), "-machine", "q35,pic=off", "-accel", args.accel, "-cpu", "max",
               "-m", "1024", "-smp", "2", "-display", "none", "-serial", "stdio", "-monitor", "none",
               "-nic", "none", "-no-reboot", "-kernel", str(downloads / "linux-amd64"),
               "-initrd", str(initrd),
               "-drive", f"file={firmware},format=raw,if=none,id=os,readonly=on",
               "-device", "virtio-blk-pci,drive=os",
               "-drive", f"file={out_disk},format=raw,if=none,id=out",
               "-device", "virtio-blk-pci,drive=out",
               "-append", "console=ttyS0 rootfstype=ramfs rdinit=/lab/init quiet panic=1"]
    log = workdir / f"{name}-vm.log"
    with open(log, "wb") as handle:
        subprocess.run(command, stdout=handle, stderr=subprocess.STDOUT, check=True,
                       timeout=args.vm_timeout)
    if b"VMRUN_OUTPUT_SAVED" not in log.read_bytes():
        raise SystemExit(f"The VM job did not save its output; see {log}")
    destination = workdir / f"{name}-out"
    destination.mkdir(exist_ok=True)
    with tarfile.open(out_disk, "r:") as archive:
        archive.extractall(destination, filter="data")
    out_disk.unlink()
    initrd.unlink()
    return destination


if __name__ == "__main__":
    sys.exit("Import this module from tools/goodluckos_pgo.py")
