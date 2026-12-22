#!/usr/bin/env python3
"""Generate a bootable PS2 ISO-9660 image (SYSTEM.CNF + SLHB_000.01 + staged files) for OPL & PCSX2."""

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path


def write_system_cnf(iso_root: Path, elf_name: str, vmode: str = "NTSC") -> None:
    content = f"BOOT2 = cdrom0:\\{elf_name};1\r\nVER = 1.00\r\nVMODE = {vmode}\r\n"
    (iso_root / "SYSTEM.CNF").write_bytes(content.encode("ascii"))


def main() -> int:
    parser = argparse.ArgumentParser(description="Build bootable PS2 ISO-9660 via xorriso")
    parser.add_argument("--elf", required=True, help="Path to compiled PS2 ELF")
    parser.add_argument("--elf-name", default="SLHB_000.01", help="ISO root ELF filename")
    parser.add_argument("--iso-root", required=True, help="Staging directory for ISO contents")
    parser.add_argument("--out-iso", required=True, help="Output .iso path")
    parser.add_argument("--vol-id", default="REVOLT_PS2", help="ISO-9660 Volume ID")
    parser.add_argument("--phase2-test", action="store_true", help="Include TEST.TXT for Phase 2 check")
    args = parser.parse_args()

    elf_path = Path(args.elf)
    if not elf_path.is_file():
        print(f"[ERROR] ELF not found: {elf_path}", file=sys.stderr)
        return 1

    iso_root = Path(args.iso_root)
    iso_root.mkdir(parents=True, exist_ok=True)
    out_iso = Path(args.out_iso)
    out_iso.parent.mkdir(parents=True, exist_ok=True)

    shutil.copy2(elf_path, iso_root / args.elf_name)
    write_system_cnf(iso_root, args.elf_name)

    if args.phase2_test:
        (iso_root / "TEST.TXT").write_bytes(b"HELLO FROM CDROM0! OPL/PS2 VFS OK\r\n")

    if out_iso.exists():
        out_iso.unlink()

    cmd = [
        "xorriso",
        "-as", "mkisofs",
        "-iso-level", "2",
        "-V", args.vol_id,
        "-o", str(out_iso),
        str(iso_root),
    ]
    print("[ISO] Running:", " ".join(cmd))
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        print(res.stdout)
        print(res.stderr, file=sys.stderr)
        return res.returncode

    size_kb = out_iso.stat().st_size / 1024.0
    print(f"[ISO] Created {out_iso} ({size_kb:.1f} KB)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
