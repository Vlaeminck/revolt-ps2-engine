#!/usr/bin/env python3
"""
Clean-room Re-Volt PS2 ISO Packager:
Takes user-provided Re-Volt PC assets directory (--assets), validates selected tracks & cars,
converts 24-bit BMP texture pages to PS2-ready PSMT8 .r2t (CSM1 swizzled CLUT), stages
clean ISO-9660 paths + ASSETS.TXT + SYSTEM.CNF + SLHB_000.01, and builds a bootable OPL/PCSX2 .ISO.
"""

import argparse
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

from rv_texconv import convert_bmp_to_r2t


def find_ci(directory: Path, filename_lower: str) -> Path | None:
    if not directory.is_dir():
        return None
    for p in directory.iterdir():
        if p.is_file() and p.name.lower() == filename_lower:
            return p
    return None


def parse_inf_name(inf_path: Path, fallback: str) -> str:
    text = inf_path.read_text(errors="ignore")
    m = re.search(r"(?im)^\s*NAME\s+['\"]([^'\"]+)['\"]", text)
    return m.group(1).strip() if m else fallback


def parse_car_name(params_path: Path, fallback: str) -> str:
    text = params_path.read_text(errors="ignore")
    m = re.search(r'(?im)^\s*Name\s+"([^"]+)"', text)
    return m.group(1).strip() if m else fallback


def stage_track(assets_root: Path, iso_root: Path, track_id: str) -> tuple[str, str, int] | None:
    tdir = assets_root / "levels" / track_id
    if not tdir.is_dir():
        print(f"[WARN] Track folder missing: {tdir}")
        return None

    tl = track_id.lower()
    w_src   = find_ci(tdir, f"{tl}.w")
    ncp_src = find_ci(tdir, f"{tl}.ncp")
    inf_src = find_ci(tdir, f"{tl}.inf")
    if not (w_src and ncp_src and inf_src):
        print(f"[WARN] Track '{track_id}' missing .w/.ncp/.inf, skipping")
        return None

    tid_u = track_id.upper()[:8]
    dst = iso_root / "LEVELS" / tid_u
    dst.mkdir(parents=True, exist_ok=True)
    shutil.copy2(w_src, dst / "WORLD.W")
    shutil.copy2(ncp_src, dst / "WORLD.NCP")
    shutil.copy2(inf_src, dst / "WORLD.INF")

    tex_count = 0
    for ch in "abcdefghij":
        bmp = find_ci(tdir, f"{tl}{ch}.bmp")
        if bmp:
            convert_bmp_to_r2t(bmp, dst / f"TEX_{ch.upper()}.R2T", max_dim=256)
            tex_count += 1

    # Optional 6-sided Skybox (128x128 PSMT8 = only 102 KB total GS VRAM!)
    sky_count = 0
    for side in ("ft", "bk", "lt", "rt", "tp", "bt"):
        sbmp = find_ci(tdir, f"sky_{side}.bmq") or find_ci(tdir, f"sky_{side}.bmp")
        if sbmp:
            convert_bmp_to_r2t(sbmp, dst / f"SKY_{side.upper()}.R2T", max_dim=128, use_colorkey=False)
            sky_count += 1

    # Optional .fin track instances + unique .prm models + companion .ncp colliders
    inst_models = 0
    inst_ncps = 0
    fin_src = find_ci(tdir, f"{tl}.fin")
    if fin_src and fin_src.stat().st_size >= 4:
        shutil.copy2(fin_src, dst / "WORLD.FIN")
        fdata = fin_src.read_bytes()
        fcnt = struct.unpack_from("<i", fdata, 0)[0]
        if 0 < fcnt <= 4096 and 4 + fcnt * 72 <= len(fdata):
            seen = set()
            inst_dir = dst / "INST"
            for i in range(fcnt):
                nm = fdata[4 + i * 72 : 4 + i * 72 + 9].split(b"\x00")[0].decode("ascii", errors="ignore").strip()
                if not nm:
                    continue
                key = nm.lower()
                if key in seen:
                    continue
                seen.add(key)
                short_u = nm.upper()[:8]
                # .fin truncates long prop names to 8 chars (e.g. WHITEPOS -> whitepost.prm, BARRIERP -> barrierpole.prm)
                prm = find_ci(tdir, f"{key}.prm")
                if not prm:
                    for cand in sorted(tdir.iterdir()):
                        if cand.is_file() and cand.suffix.lower() == ".prm" and cand.stem.lower()[:8] == key[:8]:
                            prm = cand
                            break
                if prm and prm.stat().st_size > 4:
                    inst_dir.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(prm, inst_dir / f"{short_u}.PRM")
                    inst_models += 1
                ncp_inst = find_ci(tdir, f"{key}.ncp")
                if not ncp_inst and prm:
                    ncp_inst = find_ci(tdir, f"{prm.stem.lower()}.ncp")
                if ncp_inst and ncp_inst.stat().st_size >= 114:
                    inst_dir.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(ncp_inst, inst_dir / f"{short_u}.NCP")
                    inst_ncps += 1

    # Optional .taz track zones / checkpoints
    taz_src = find_ci(tdir, f"{tl}.taz")
    has_taz = False
    if taz_src and taz_src.stat().st_size >= 4:
        shutil.copy2(taz_src, dst / "WORLD.TAZ")
        has_taz = True

    name = parse_inf_name(inf_src, tid_u)
    print(f"[TRACK] {tid_u:8s} -> '{name}' ({tex_count} tex, sky={sky_count}, inst={inst_models}p/{inst_ncps}c, taz={'Y' if has_taz else 'N'})")
    return tid_u, name, tex_count


def parse_car_tpage(params_path: Path) -> str | None:
    text = params_path.read_text(errors="ignore")
    m = re.search(r'(?im)^\s*TPAGE\s+"([^"]+)"', text)
    if not m:
        return None
    raw = m.group(1).replace("\\", "/")
    return Path(raw).name.lower()


def stage_car(assets_root: Path, iso_root: Path, car_id: str) -> tuple[str, str] | None:
    cdir = assets_root / "cars" / car_id
    if not cdir.is_dir():
        print(f"[WARN] Car folder missing: {cdir}")
        return None

    par_src  = find_ci(cdir, "parameters.txt")
    body_src = find_ci(cdir, "body.prm")
    if not (par_src and body_src):
        print(f"[WARN] Car '{car_id}' missing parameters.txt or body.prm, skipping")
        return None

    cid_u = car_id.upper()[:8]
    dst = iso_root / "CARS" / cid_u
    dst.mkdir(parents=True, exist_ok=True)
    shutil.copy2(par_src, dst / "PARAMS.TXT")
    shutil.copy2(body_src, dst / "BODY.PRM")

    wheel_map = [
        ("wheelfl.prm", "WFL.PRM"),
        ("wheelfr.prm", "WFR.PRM"),
        ("wheelbl.prm", "WBL.PRM"),
        ("wheelbr.prm", "WBR.PRM"),
    ]
    w_ok = 0
    for src_name, dst_name in wheel_map:
        wf = find_ci(cdir, src_name)
        if wf:
            shutil.copy2(wf, dst / dst_name)
            w_ok += 1

    tpage_name = parse_car_tpage(par_src)
    car_bmp = find_ci(cdir, tpage_name) if tpage_name else None
    if not car_bmp:
        car_bmp = find_ci(cdir, "car.bmp")
    if not car_bmp:
        for p in sorted(cdir.iterdir()):
            if p.is_file() and p.suffix.lower() == ".bmp":
                car_bmp = p
                break
    if car_bmp:
        convert_bmp_to_r2t(car_bmp, dst / "CAR.R2T", max_dim=256, use_colorkey=True)

    name = parse_car_name(par_src, cid_u)
    print(f"[CAR]   {cid_u:8s} -> '{name}' ({w_ok} wheels, tex={'YES' if car_bmp else 'NO'})")
    return cid_u, name


def main() -> int:
    ap = argparse.ArgumentParser(description="Package RE-VOLT PS2 ENGINE + user Re-Volt assets into OPL .ISO")
    ap.add_argument("--assets", required=True, help="Path to user's Re-Volt directory containing levels/ and cars/")
    ap.add_argument("--elf", required=True, help="Path to compiled PS2 ELF (SLHB_000.01)")
    ap.add_argument("--elf-name", default="SLHB_000.01")
    ap.add_argument("--iso-root", required=True)
    ap.add_argument("--out-iso", required=True)
    ap.add_argument("--tracks", default="nhood1,market2,muse2,garden1,ship1", help="Comma-separated track folders")
    ap.add_argument("--cars", default="rc,adeon,toyeca,cougar,mouse,volken", help="Comma-separated car folders")
    args = ap.parse_args()

    assets_root = Path(args.assets)
    elf_path = Path(args.elf)
    iso_root = Path(args.iso_root)
    out_iso = Path(args.out_iso)

    if not elf_path.is_file():
        print(f"[ERROR] ELF not found: {elf_path}", file=sys.stderr)
        return 1
    if not (assets_root / "levels").is_dir() or not (assets_root / "cars").is_dir():
        print(f"[ERROR] Invalid Re-Volt assets directory (missing levels/ or cars/): {assets_root}", file=sys.stderr)
        return 1

    if iso_root.exists():
        shutil.rmtree(iso_root)
    iso_root.mkdir(parents=True, exist_ok=True)
    out_iso.parent.mkdir(parents=True, exist_ok=True)

    # Copy ELF and write PS2 SYSTEM.CNF
    shutil.copy2(elf_path, iso_root / args.elf_name)
    sys_cnf = f"BOOT2 = cdrom0:\\{args.elf_name};1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"
    (iso_root / "SYSTEM.CNF").write_bytes(sys_cnf.encode("ascii"))

    manifest_lines = ["# RE-VOLT PS2 ENGINE ASSET MANIFEST"]
    tracks_added = 0
    for tid in [x.strip() for x in args.tracks.split(",") if x.strip()]:
        res = stage_track(assets_root, iso_root, tid)
        if res:
            manifest_lines.append(f"TRACK|{res[0]}|{res[1]}")
            tracks_added += 1

    cars_added = 0
    for cid in [x.strip() for x in args.cars.split(",") if x.strip()]:
        res = stage_car(assets_root, iso_root, cid)
        if res:
            manifest_lines.append(f"CAR|{res[0]}|{res[1]}")
            cars_added += 1

    if tracks_added == 0 or cars_added == 0:
        print("[ERROR] Must package at least 1 valid track and 1 valid car!", file=sys.stderr)
        return 1

    (iso_root / "ASSETS.TXT").write_bytes(("\r\n".join(manifest_lines) + "\r\n").encode("ascii"))

    if out_iso.exists():
        out_iso.unlink()

    cmd = [
        "xorriso",
        "-as", "mkisofs",
        "-iso-level", "2",
        "-V", "REVOLT_PS2",
        "-o", str(out_iso),
        str(iso_root),
    ]
    print(f"[ISO] Building {out_iso} ({tracks_added} tracks, {cars_added} cars)...")
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        print(res.stdout)
        print(res.stderr, file=sys.stderr)
        return res.returncode

    size_mb = out_iso.stat().st_size / (1024.0 * 1024.0)
    print(f"[ISO] SUCCESS: {out_iso} ({size_mb:.2f} MB)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
