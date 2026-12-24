#!/usr/bin/env python3
"""
Clean-room Re-Volt PS2 ISO Packager (v0.4 - Full 18-Track / 34-Car Roster + Parallel Cache):
Takes user-provided Re-Volt PC assets directory (--assets), validates selected tracks & cars
(or 'all' for the complete playable roster), converts 24-bit BMP texture pages to PS2-ready
PSMT8 .r2t (CSM1 swizzled CLUT) using a fast multi-core cache, stages clean ISO-9660 8.3 paths
+ rich ASSETS.TXT + SYSTEM.CNF + SLHB_000.01, and builds a bootable OPL/PCSX2/Play! .ISO.
"""

import argparse
import concurrent.futures
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

from rv_texconv import convert_bmp_to_r2t

# Canonical Re-Volt cup order for playable tracks (excludes non-playable 'frontend' showroom)
CANONICAL_TRACKS = [
    "nhood1", "market2", "muse2", "garden1",
    "toylite", "wild_west1", "toy2", "nhood2",
    "ship1", "muse1", "market1", "wild_west2", "ship2",
    "stunts",
    "nhood1_battle", "markar", "Muse_Bat", "bot_bat",
]

# Fan-favorite cars first; remaining selectable cars follow alphabetically
FAVORITE_CARS = [
    "rc", "adeon", "toyeca", "cougar", "mouse", "volken",
    "amw", "humma", "sugo", "r5", "fone", "flag", "candy", "gencar",
]

# Explicit collision-proof ISO-9660 8.3 directory IDs for long track folder names
ISO_TRACK_ID_MAP = {
    "wild_west1":    "WWEST1",
    "wild_west2":    "WWEST2",
    "nhood1_battle": "NHOODBAT",
}


def find_ci(directory: Path, filename_lower: str) -> Path | None:
    if not directory.is_dir():
        return None
    for p in directory.iterdir():
        if p.is_file() and p.name.lower() == filename_lower:
            return p
    return None


def find_dir_ci(parent: Path, name_lower: str) -> Path | None:
    if not parent.is_dir():
        return None
    for p in parent.iterdir():
        if p.is_dir() and p.name.lower() == name_lower:
            return p
    return None


def parse_inf_name(inf_path: Path, fallback: str) -> str:
    text = inf_path.read_text(errors="ignore")
    m = re.search(r"(?im)^\s*NAME\s+['\"]([^'\"]+)['\"]", text)
    return m.group(1).strip() if m else fallback


def track_category(track_id: str) -> str:
    tl = track_id.lower()
    if tl == "stunts":
        return "STUNT"
    if "bat" in tl or tl == "markar":
        return "BATTLE"
    return "RACE"


def parse_car_meta(params_path: Path, fallback: str) -> tuple[str, float, float, float, str, str, int]:
    text = params_path.read_text(errors="ignore")
    m_nm = re.search(r'(?im)^\s*Name\s+"([^"]+)"', text)
    m_ts = re.search(r'(?im)^\s*TopSpeed\s+([0-9.]+)', text)
    m_ac = re.search(r'(?im)^\s*Acc\s+([0-9.]+)', text)
    m_ms = re.search(r'(?is)BODY\s*\{[^}]*\bMass\s+([0-9.]+)', text)
    m_tr = re.search(r'(?im)^\s*Trans\s+([0-9]+)', text)
    m_cl = re.search(r'(?im)^\s*Class\s+([0-9]+)', text)
    m_rt = re.search(r'(?im)^\s*Rating\s+([0-9]+)', text)
    name = m_nm.group(1).strip() if m_nm else fallback
    ts   = float(m_ts.group(1)) if m_ts else 33.5
    acc  = float(m_ac.group(1)) if m_ac else 5.5
    mass = float(m_ms.group(1)) if m_ms else 1.5
    tr   = int(m_tr.group(1)) if m_tr else 0
    cl   = int(m_cl.group(1)) if m_cl else 0
    rt   = int(m_rt.group(1)) if m_rt else 1
    drive = "FWD" if tr == 1 else ("RWD" if tr == 2 else "4WD")
    ccls  = "GLOW" if cl == 1 else ("SPEC" if cl >= 2 else "ELEC")
    return name, ts, acc, mass, drive, ccls, rt


def resolve_rel_ci(root: Path, rel_str: str) -> Path | None:
    parts = [p for p in rel_str.replace("\\", "/").split("/") if p]
    cur = root
    for idx, part in enumerate(parts):
        pl = part.lower()
        if idx < len(parts) - 1:
            cur = find_dir_ci(cur, pl)
        else:
            cur = find_ci(cur, pl)
        if cur is None:
            return None
    return cur


def stage_misc_models(assets_root: Path, iso_root: Path, cache_dir: Path, tex_jobs: list) -> int:
    misc_map = [
        ("cars/misc/Aerial.m",  "AERIAL.PRM"),
        ("cars/misc/Aerialt.m", "AERIALT.PRM"),
        ("models/pickup.m",     "PICKUP.PRM"),
        ("models/firework.m",   "FIREWORK.PRM"),
        ("models/wbomb.m",      "WBOMB.PRM"),
        ("models/star.m",       "STAR.PRM"),
        ("models/ball.m",       "BALL.PRM"),
        ("models/fuse.m",       "FUSE.PRM"),
        ("models/rings.m",      "RINGS.PRM"),
    ]
    dst = iso_root / "MISC"
    dst.mkdir(parents=True, exist_ok=True)
    ok = 0
    for rel_src, dst_name in misc_map:
        src = resolve_rel_ci(assets_root, rel_src)
        if src and src.stat().st_size > 4:
            shutil.copy2(src, dst / dst_name)
            ok += 1
        else:
            print(f"[WARN] Shared misc model missing: {rel_src}")
    fx_ok = 0
    for rel_fx, dst_fx, use_ck in (
        ("gfx/Fxpage1.BMP", "FXPAGE1.R2T", True),
        ("gfx/Fxpage2.BMP", "FXPAGE2.R2T", True),
        ("gfx/Envroll.bmp", "ENVROLL.R2T", False),
    ):
        fsrc = resolve_rel_ci(assets_root, rel_fx)
        if fsrc and fsrc.stat().st_size > 54:
            queue_tex(tex_jobs, cache_dir, fsrc, dst / dst_fx, max_dim=256, use_colorkey=use_ck)
            fx_ok += 1
    print(f"[MISC] Staged {ok}/{len(misc_map)} shared models + {fx_ok}/3 FX/Env pages (Fxpage1/2 + Envroll)")
    return ok


def parse_car_tpage(params_path: Path) -> str | None:
    text = params_path.read_text(errors="ignore")
    m = re.search(r'(?im)^\s*TPAGE\s+"([^"]+)"', text)
    if not m:
        return None
    raw = m.group(1).replace("\\", "/")
    return Path(raw).name.lower()


def _tex_job(job: tuple[str, str, str, int, bool]) -> tuple[str, bool]:
    """Worker: convert BMP -> cached .r2t (reuses build/r2t_cache when unchanged) and copy to ISO stage."""
    src_s, dst_s, cache_s, max_dim, use_ck = job
    src = Path(src_s)
    dst = Path(dst_s)
    cache = Path(cache_s)
    dst.parent.mkdir(parents=True, exist_ok=True)
    if cache.is_file() and cache.stat().st_size > 16:
        shutil.copy2(cache, dst)
        return dst_s, True
    cache.parent.mkdir(parents=True, exist_ok=True)
    tmp = cache.with_suffix(".tmp")
    convert_bmp_to_r2t(src, tmp, max_dim=max_dim, use_colorkey=use_ck)
    tmp.replace(cache)
    shutil.copy2(cache, dst)
    return dst_s, False


def queue_tex(tex_jobs: list, cache_dir: Path, src: Path, dst: Path, max_dim: int, use_colorkey: bool = True) -> None:
    st = src.stat()
    key = f"{src.resolve()}|{st.st_size}|{st.st_mtime_ns}|{max_dim}|{int(use_colorkey)}|v2"
    digest = hashlib.sha1(key.encode("utf-8")).hexdigest()[:16]
    cache_file = cache_dir / f"{digest}.r2t"
    tex_jobs.append((str(src), str(dst), str(cache_file), max_dim, use_colorkey))


def discover_all_tracks(assets_root: Path) -> list[str]:
    levels_dir = assets_root / "levels"
    avail = {}
    for p in sorted(levels_dir.iterdir()):
        if not p.is_dir():
            continue
        dl = p.name.lower()
        if dl == "frontend":
            continue
        if find_ci(p, f"{dl}.w") and find_ci(p, f"{dl}.ncp") and find_ci(p, f"{dl}.inf"):
            avail[dl] = p.name
    ordered = []
    for want in CANONICAL_TRACKS:
        if want.lower() in avail:
            ordered.append(avail.pop(want.lower()))
    for rest in sorted(avail.values()):
        ordered.append(rest)
    return ordered


def discover_all_cars(assets_root: Path) -> list[str]:
    cars_dir = assets_root / "cars"
    avail = {}
    for p in sorted(cars_dir.iterdir()):
        if not p.is_dir():
            continue
        par = find_ci(p, "parameters.txt")
        body = find_ci(p, "body.prm")
        if not (par and body):
            continue
        txt = par.read_text(errors="ignore")
        sel = re.search(r"(?im)^\s*Selectable\s+(\S+)", txt)
        if sel and sel.group(1).upper() == "FALSE":
            continue
        avail[p.name.lower()] = p.name
    ordered = []
    for fav in FAVORITE_CARS:
        if fav.lower() in avail:
            ordered.append(avail.pop(fav.lower()))
    for rest in sorted(avail.values()):
        ordered.append(rest)
    return ordered


def make_iso_track_id(track_id: str, used_ids: set[str]) -> str:
    tl = track_id.lower()
    cand = ISO_TRACK_ID_MAP.get(tl, re.sub(r"[^A-Z0-9_]", "", track_id.upper())[:8])
    if cand not in used_ids:
        used_ids.add(cand)
        return cand
    for n in range(1, 99):
        alt = f"{cand[:6]}{n:02d}"
        if alt not in used_ids:
            used_ids.add(alt)
            return alt
    raise RuntimeError(f"Could not allocate unique ISO-9660 8.3 ID for track '{track_id}'")


def stage_track(assets_root: Path, iso_root: Path, cache_dir: Path, tex_jobs: list,
                track_id: str, used_ids: set[str]) -> tuple[str, str, str] | None:
    tdir = find_dir_ci(assets_root / "levels", track_id.lower())
    if not tdir:
        print(f"[WARN] Track folder missing: {track_id}")
        return None

    tl = tdir.name.lower()
    w_src   = find_ci(tdir, f"{tl}.w")
    ncp_src = find_ci(tdir, f"{tl}.ncp")
    inf_src = find_ci(tdir, f"{tl}.inf")
    if not (w_src and ncp_src and inf_src):
        print(f"[WARN] Track '{track_id}' missing .w/.ncp/.inf, skipping")
        return None

    tid_u = make_iso_track_id(tdir.name, used_ids)
    dst = iso_root / "LEVELS" / tid_u
    dst.mkdir(parents=True, exist_ok=True)
    shutil.copy2(w_src, dst / "WORLD.W")
    shutil.copy2(ncp_src, dst / "WORLD.NCP")
    shutil.copy2(inf_src, dst / "WORLD.INF")

    tex_count = 0
    for ch in "abcdefghij":
        bmp = find_ci(tdir, f"{tl}{ch}.bmp")
        if bmp:
            queue_tex(tex_jobs, cache_dir, bmp, dst / f"TEX_{ch.upper()}.R2T", max_dim=256, use_colorkey=True)
            tex_count += 1

    # Optional 6-sided Skybox (128x128 PSMT8 = only 102 KB total GS VRAM!)
    sky_count = 0
    for side in ("ft", "bk", "lt", "rt", "tp", "bt"):
        sbmp = find_ci(tdir, f"sky_{side}.bmq") or find_ci(tdir, f"sky_{side}.bmp")
        if sbmp:
            queue_tex(tex_jobs, cache_dir, sbmp, dst / f"SKY_{side.upper()}.R2T", max_dim=128, use_colorkey=False)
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
                # .fin truncates long prop names to 8 chars (e.g. WHITEPOS -> whitepost.prm)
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

    # Optional .fan AI nodes & .fob track objects (pickups oid=30)
    fan_src = find_ci(tdir, f"{tl}.fan")
    has_fan = False
    if fan_src and fan_src.stat().st_size >= 4:
        shutil.copy2(fan_src, dst / "WORLD.FAN")
        has_fan = True

    fob_src = find_ci(tdir, f"{tl}.fob")
    has_fob = False
    if fob_src and fob_src.stat().st_size >= 4:
        shutil.copy2(fob_src, dst / "WORLD.FOB")
        has_fob = True

    name = parse_inf_name(inf_src, tid_u)
    cat  = track_category(tdir.name)
    print(f"[TRACK] {tid_u:8s} ({cat:6s}) -> '{name}' ({tex_count} tex, sky={sky_count}, inst={inst_models}p/{inst_ncps}c, taz={'Y' if has_taz else 'N'}, fan={'Y' if has_fan else 'N'}, fob={'Y' if has_fob else 'N'})")
    return tid_u, name, cat


def stage_car(assets_root: Path, iso_root: Path, cache_dir: Path, tex_jobs: list,
              car_id: str) -> tuple[str, str, float, float, float, str, str, int] | None:
    cdir = find_dir_ci(assets_root / "cars", car_id.lower())
    if not cdir:
        print(f"[WARN] Car folder missing: {car_id}")
        return None

    par_src  = find_ci(cdir, "parameters.txt")
    body_src = find_ci(cdir, "body.prm")
    if not (par_src and body_src):
        print(f"[WARN] Car '{car_id}' missing parameters.txt or body.prm, skipping")
        return None

    cid_u = cdir.name.upper()[:8]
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

    # Pack per-car sub-models (MODEL 5..16: spring, axle, pin, spinner/head/radar/key)
    par_text = par_src.read_text(errors="ignore")
    sub_ok = 0
    for m in re.finditer(r'(?im)^\s*MODEL\s+(\d+)\s+"([^"]+)"', par_text):
        midx = int(m.group(1))
        mrel = m.group(2).strip()
        if 5 <= midx <= 16 and mrel.upper() != "NONE":
            msrc = resolve_rel_ci(assets_root, mrel)
            if not msrc:
                msrc = find_ci(cdir, Path(mrel.replace("\\", "/")).name.lower())
            if msrc and msrc.stat().st_size > 4:
                shutil.copy2(msrc, dst / f"M{midx}.PRM")
                sub_ok += 1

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
        queue_tex(tex_jobs, cache_dir, car_bmp, dst / "CAR.R2T", max_dim=256, use_colorkey=True)

    name, ts, acc, mass, drive, ccls, rt = parse_car_meta(par_src, cid_u)
    print(f"[CAR]   {cid_u:8s} ({drive}/{ccls}) -> '{name}' (top={ts:.1f}, acc={acc:.1f}, m={mass:.1f}, w={w_ok}, sub={sub_ok})")
    return cid_u, name, ts, acc, mass, drive, ccls, rt


def main() -> int:
    ap = argparse.ArgumentParser(description="Package RE-VOLT PS2 ENGINE + user Re-Volt assets into OPL .ISO")
    ap.add_argument("--assets", required=True, help="Path to user's Re-Volt directory containing levels/ and cars/")
    ap.add_argument("--elf", required=True, help="Path to compiled PS2 ELF (SLHB_000.01)")
    ap.add_argument("--elf-name", default="SLHB_000.01")
    ap.add_argument("--iso-root", required=True)
    ap.add_argument("--out-iso", required=True)
    ap.add_argument("--tracks", default="all", help="Comma-separated track folders or 'all' for all playable tracks")
    ap.add_argument("--cars", default="all", help="Comma-separated car folders or 'all' for all selectable cars")
    ap.add_argument("--cache-dir", default="build/r2t_cache", help="Persistent .r2t texture cache directory")
    args = ap.parse_args()

    assets_root = Path(args.assets)
    elf_path = Path(args.elf)
    iso_root = Path(args.iso_root)
    out_iso = Path(args.out_iso)
    cache_dir = Path(args.cache_dir)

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
    cache_dir.mkdir(parents=True, exist_ok=True)

    # Copy ELF and write PS2 SYSTEM.CNF
    shutil.copy2(elf_path, iso_root / args.elf_name)
    sys_cnf = f"BOOT2 = cdrom0:\\{args.elf_name};1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"
    (iso_root / "SYSTEM.CNF").write_bytes(sys_cnf.encode("ascii"))

    tex_jobs: list = []

    # Stage shared models (aerial whip/tip, pickups, all weapons) + Fxpage1/2 HUD/FX atlases
    stage_misc_models(assets_root, iso_root, cache_dir, tex_jobs)

    track_list = discover_all_tracks(assets_root) if args.tracks.strip().lower() == "all" \
        else [x.strip() for x in args.tracks.split(",") if x.strip()]
    car_list = discover_all_cars(assets_root) if args.cars.strip().lower() == "all" \
        else [x.strip() for x in args.cars.split(",") if x.strip()]

    used_track_ids: set[str] = set()
    manifest_lines = ["# RE-VOLT PS2 ENGINE ASSET MANIFEST v3"]

    tracks_added = 0
    for tid in track_list:
        res = stage_track(assets_root, iso_root, cache_dir, tex_jobs, tid, used_track_ids)
        if res:
            manifest_lines.append(f"TRACK|{res[0]}|{res[1]}|{res[2]}")
            tracks_added += 1

    cars_added = 0
    for cid in car_list:
        res = stage_car(assets_root, iso_root, cache_dir, tex_jobs, cid)
        if res:
            manifest_lines.append(f"CAR|{res[0]}|{res[1]}|{res[2]:.1f}|{res[3]:.1f}|{res[4]:.1f}|{res[5]}|{res[6]}|{res[7]}")
            cars_added += 1

    if tracks_added == 0 or cars_added == 0:
        print("[ERROR] Must package at least 1 valid track and 1 valid car!", file=sys.stderr)
        return 1

    # Convert all queued textures in parallel across CPU cores with persistent cache!
    workers = max(1, min(os.cpu_count() or 4, 8))
    hits = 0
    misses = 0
    print(f"[TEX] Processing {len(tex_jobs)} PSMT8 textures ({workers} workers, cache={cache_dir})...")
    with concurrent.futures.ProcessPoolExecutor(max_workers=workers) as ex:
        for _, was_cached in ex.map(_tex_job, tex_jobs):
            if was_cached:
                hits += 1
            else:
                misses += 1
    print(f"[TEX] Done: {hits} cached, {misses} newly quantized.")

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
