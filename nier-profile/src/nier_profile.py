#!/usr/bin/env python3
"""ملف تعريف NieR: Automata لعرّبها — clean-room، بلا نسخ كود خارجي.
يفحص تثبيت اللعبة، يجرد حزم CPK، ويستخرج النصوص من ملفات مفكوكة
(MCD/SMD/TMD/BIN/FTB) إلى CSV/JSON قابلة للترجمة مع بصمات ومواضع.
لا يعدّل ملفات اللعبة، ولا يدّعي فك CPK/DAT بنفسه بعد: الفك يتم بأداة
خارجية مرخصة يوفّرها المستخدم (انظر docs/LICENSES.md) أو بملفات مفكوكة.
"""
import argparse, csv, hashlib, json, re, struct, sys
from pathlib import Path

TEXT_EXTS = {".mcd": "ui", ".tmd": "ui-items", ".smd": "subtitles",
             ".bin": "script", ".ftb": "font", ".bxm": "config", ".xml": "script"}
CPK_MAGIC = b"CPK "

def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()

def detect(game_dir: Path) -> dict:
    exe = list(game_dir.glob("NieRAutomata*.exe")) + list(game_dir.glob("*.exe"))
    data = game_dir / "data"
    cpks = sorted(data.glob("*.cpk")) if data.is_dir() else sorted(game_dir.rglob("*.cpk"))
    return {
        "game": "NieR: Automata",
        "engine_profile": "nier-automata",
        "detected": bool(cpks),
        "exe_found": bool(exe),
        "cpk_count": len(cpks),
        "cpk_total_bytes": sum(p.stat().st_size for p in cpks),
        "cpks": [{"path": str(p.relative_to(game_dir)), "size": p.stat().st_size,
                  "magic_ok": p.open("rb").read(4) == CPK_MAGIC} for p in cpks],
    }

def extract_strings(data: bytes, min_len=3):
    """مسح سلاسل UTF-16LE وUTF-8 قابلة للطباعة مع مواضعها. clean-room."""
    out = []
    # UTF-16LE
    i = 0
    while i + 1 < len(data):
        if 0x20 <= data[i] < 0x7F and data[i+1] == 0:
            start = i; chars = []
            while i + 1 < len(data) and data[i+1] == 0 and 0x20 <= data[i] < 0x7F:
                chars.append(chr(data[i])); i += 2
            if len(chars) >= min_len:
                out.append({"offset": start, "encoding": "utf16le", "text": "".join(chars)})
        else:
            i += 1
    # UTF-8 runs (ASCII + Arabic range bytes kept simple: printable ASCII words with spaces)
    for m in re.finditer(rb"[\x20-\x7E]{4,}", data):
        txt = m.group().decode("ascii")
        if any(c.isalpha() for c in txt) and not any(o["offset"] == m.start() for o in out):
            # تجنب تكرار ما التقطه UTF-16
            if not any(abs(o["offset"] - m.start()) < 2 for o in out):
                out.append({"offset": m.start(), "encoding": "utf8", "text": txt})
    return sorted(out, key=lambda o: o["offset"])

def scan_unpacked(root: Path):
    rows = []
    for p in sorted(root.rglob("*")):
        if not p.is_file() or p.suffix.lower() not in TEXT_EXTS:
            continue
        data = p.read_bytes()
        rel = str(p.relative_to(root))
        for s in extract_strings(data):
            rows.append({
                "key": f"{rel}@{s['offset']}",
                "file": rel, "category": TEXT_EXTS[p.suffix.lower()],
                "offset": s["offset"], "encoding": s["encoding"],
                "source": s["text"], "translation": "",
                "file_sha256": sha256(data),
            })
    return rows

def write_package(rows, out_dir: Path, game="NieR: Automata"):
    out_dir.mkdir(parents=True, exist_ok=True)
    csv_path = out_dir / "texts.csv"
    with csv_path.open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=["key","file","category","offset","encoding","source","translation","file_sha256"])
        w.writeheader(); w.writerows(rows)
    files = []
    for name in ["texts.csv"]:
        data = (out_dir / name).read_bytes()
        files.append({"path": name, "size": len(data), "sha256": sha256(data)})
    manifest = {"game": game, "engine": "NieR: Automata (PlatinumGames)",
                "extractor": "arabha-nier-profile-0.1", "mode": "nier-profile",
                "source_language": "en", "text_count": len(rows),
                "consent_required": True, "files": files}
    (out_dir / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2), encoding="utf-8")
    return manifest

def patch_plan(translated_csv: Path, out_dir: Path):
    """خطة رقعة: ملفات معدلة تركب فوق نسخة اللاعب مع نسخ احتياطي وإزالة.
    إعادة حزم DAT/MCD فعليًا تتم بأداة خارجية مرخصة أو بملف التعريف بعد اختبار حقيقي."""
    rows = list(csv.DictReader(translated_csv.open(encoding="utf-8")))
    done = [r for r in rows if r.get("translation", "").strip()]
    by_file = {}
    for r in done:
        by_file.setdefault(r["file"], []).append(r["key"])
    plan = {"game": "NieR: Automata", "translated": len(done), "total": len(rows),
            "target_files": [{"file": f, "strings": len(k)} for f, k in sorted(by_file.items())],
            "install": "نسخ احتياطي للأصل ثم تركيب الملفات المعدلة فوق data/، والإزالة باستعادة النسخ",
            "repack_required": ["DAT/DTT repack", "MCD/SMD/TMD rebuild", "font glyphs FTB/WTP"],
            "verified_on_real_game": False}
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "patch-plan.json").write_text(json.dumps(plan, ensure_ascii=False, indent=2), encoding="utf-8")
    return plan

def main():
    ap = argparse.ArgumentParser(description="Arabha NieR profile")
    sub = ap.add_subparsers(dest="cmd", required=True)
    d = sub.add_parser("detect"); d.add_argument("game_dir")
    s = sub.add_parser("scan"); s.add_argument("unpacked_dir"); s.add_argument("-o", "--out", default="out")
    p = sub.add_parser("patch-plan"); p.add_argument("translated_csv"); p.add_argument("-o", "--out", default="out")
    a = ap.parse_args()
    if a.cmd == "detect":
        print(json.dumps(detect(Path(a.game_dir)), ensure_ascii=False, indent=2))
    elif a.cmd == "scan":
        rows = scan_unpacked(Path(a.unpacked_dir))
        m = write_package(rows, Path(a.out))
        print(json.dumps({"texts": len(rows), "manifest": m}, ensure_ascii=False))
    elif a.cmd == "patch-plan":
        print(json.dumps(patch_plan(Path(a.translated_csv), Path(a.out)), ensure_ascii=False))

if __name__ == "__main__":
    main()
