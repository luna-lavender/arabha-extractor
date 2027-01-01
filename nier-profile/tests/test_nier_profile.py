#!/usr/bin/env python3
import csv, json, sys, tempfile
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent.parent / "src"))
import nier_profile as np

def main():
    checks = 0
    def check(name, cond):
        nonlocal checks; checks += 1
        print(("PASS " if cond else "FAIL ") + name)
        assert cond, name
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        # تثبيت وهمي
        (root / "data").mkdir()
        (root / "NieRAutomata.exe").write_bytes(b"MZ fake")
        (root / "data" / "data002.cpk").write_bytes(b"CPK " + b"\x00" * 100)
        (root / "data" / "data100.cpk").write_bytes(b"CPK " + b"\x00" * 50)
        det = np.detect(root)
        check("detect cpk", det["detected"] and det["cpk_count"] == 2 and all(c["magic_ok"] for c in det["cpks"]))
        # ملفات مفكوكة وهمية
        unp = root / "unpacked" / "ui"; unp.mkdir(parents=True)
        (unp / "messcore.mcd").write_bytes(b"\x00\x01" + "New Game".encode("utf-16le") + b"\x00\x00" + "Continue".encode("utf-16le"))
        (unp / "sub.smd").write_bytes(b"...." + "We must go, 2B.".encode("utf-16le"))
        (unp / "items.tmd").write_bytes(b"Small Recovery item description")
        (unp / "font_00.ftb").write_bytes(b"\x00" * 32)
        rows = np.scan_unpacked(root / "unpacked")
        texts = [r["source"] for r in rows]
        check("mcd ui strings", "New Game" in texts and "Continue" in texts)
        check("smd subtitle", any("We must go" in t for t in texts))
        check("tmd items", any("Small Recovery" in t for t in texts))
        check("categories", {r["category"] for r in rows} >= {"ui", "subtitles", "ui-items"})
        out = root / "out"
        m = np.write_package(rows, out)
        check("manifest", m["text_count"] == len(rows) and (out / "texts.csv").exists())
        # ترجمة وهمية وخطة رقعة
        rows2 = list(csv.DictReader((out / "texts.csv").open(encoding="utf-8")))
        for r in rows2:
            if r["source"] == "New Game": r["translation"] = "لعبة جديدة"
        tr = root / "translated.csv"
        with tr.open("w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, fieldnames=list(rows2[0].keys())); w.writeheader(); w.writerows(rows2)
        plan = np.patch_plan(tr, root / "patch")
        check("patch plan", plan["translated"] == 1 and plan["verified_on_real_game"] is False)
    print(f"ALL {checks} PASS")

if __name__ == "__main__":
    main()
