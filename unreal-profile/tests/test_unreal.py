#!/usr/bin/env python3
import csv, hashlib, struct, sys, tempfile, zlib
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from arabha_unreal import (Entry, Locres, build_locres, parse_locres, locres_to_csv,
                           csv_translations, parse_pak_index, pak_extract, scan_game_folder,
                           write_fstring, PAK_MAGIC)

fails = 0
def check(name, cond, detail=''):
    global fails
    print(('PASS ' if cond else 'FAIL ') + name + (f' — {detail}' if detail else ''))
    if not cond: fails += 1

def sample(version):
    return Locres(version, [
        Entry('UI', 'Play', 'Play {0}'),
        Entry('UI', 'Settings', 'Settings\nAudio'),
        Entry('', 'Hello', 'Hello, traveler!'),
        Entry('Items', 'Sword', 'Iron Sword'),
        Entry('Items', 'SwordDesc', 'Iron Sword'),  # مكرر لاختبار dedupe
    ])

for v in (0, 1, 2, 3):
    data = build_locres(sample(v))
    back = parse_locres(data)
    check(f'locres v{v} roundtrip', back.version == v and
          [(e.namespace, e.key, e.source) for e in back.entries] ==
          [(e.namespace, e.key, e.source) for e in sample(v).entries],
          f'{len(data)} bytes, {len(back.entries)} entries')
    check(f'locres v{v} rebuild identical', build_locres(back) == data)

# ترجمة عربية مع متغير وسطر جديد
with tempfile.TemporaryDirectory() as td:
    td = Path(td)
    loc = parse_locres(build_locres(sample(3)))
    locres_to_csv(loc, td / 'texts.csv')
    rows = list(csv.DictReader(open(td / 'texts.csv', encoding='utf-8-sig')))
    check('csv export', len(rows) == 5 and rows[1]['source'] == 'Settings\\nAudio')
    tr = {('UI', 'Play'): 'العب {0}', ('UI', 'Settings'): 'الإعدادات\nالصوت',
          ('', 'Hello'): 'أهلًا أيها المسافر!', ('Items', 'Sword'): 'سيف حديدي'}
    ar = parse_locres(build_locres(loc, tr))
    got = {(e.namespace, e.key): e.source for e in ar.entries}
    check('arabic encode', got[('UI', 'Play')] == 'العب {0}' and
          got[('UI', 'Settings')] == 'الإعدادات\nالصوت' and
          got[('', 'Hello')] == 'أهلًا أيها المسافر!' and
          got[('Items', 'SwordDesc')] == 'Iron Sword')  # غير المترجم يبقى
    check('hashes preserved', [(e.ns_hash, e.key_hash, e.source_hash) for e in ar.entries] ==
          [(e.ns_hash, e.key_hash, e.source_hash) for e in loc.entries])

# pak وهمي v7 غير مشفر: ملف locres + ملف آخر يجب ألا يُستخرج إلا locres
def make_pak(files):
    # files: [(path, data, method)]
    body = bytearray(); index_entries = []
    for path, data, method in files:
        offset = len(body)
        if method == 1:
            comp = zlib.compress(data)
            blocks = [(offset + 73, offset + 73 + len(comp))]
            hdr = struct.pack('<qqqi', 0, len(comp), len(data), 1) + b'\x00' * 20
            hdr += struct.pack('<i', 1) + struct.pack('<qq', *blocks[0])
            hdr += b'\x00' + struct.pack('<i', 65536)
            assert len(hdr) == 73, len(hdr)
            body += hdr + comp
            index_entries.append((path, offset, len(comp), len(data), 1, blocks))
        else:
            hdr = struct.pack('<qqqi', 0, len(data), len(data), 0) + b'\x00' * 20
            hdr += b'\x00' + struct.pack('<i', 65536)
            body += hdr + data
            index_entries.append((path, offset, len(data), len(data), 0, []))
    index_offset = len(body)
    idx = bytearray(); write_fstring(idx, '../../../')
    idx += struct.pack('<i', len(index_entries))
    for path, offset, size, unc, method, blocks in index_entries:
        write_fstring(idx, path)
        idx += struct.pack('<qqqi', offset, size, unc, method) + b'\x00' * 20
        if method:
            idx += struct.pack('<i', len(blocks))
            for b0, b1 in blocks: idx += struct.pack('<qq', b0, b1)
        idx += b'\x00' + struct.pack('<i', 65536)
    body += idx
    footer = b'\x00' * 16 + b'\x00' + struct.pack('<IIqq', PAK_MAGIC, 7, index_offset, len(idx)) + b'\x00' * 20
    return bytes(body) + footer

locres_data = build_locres(sample(2))
pak = make_pak([('Game/Content/Localization/en/Game.locres', locres_data, 1),
                ('Game/Content/Meshes/Hero.uasset', b'FAKE-MESH' * 10, 0)])
version, entries = parse_pak_index(pak)
check('pak index', version == 7 and len(entries) == 2, f'v{version}')
extracted = pak_extract(pak, entries[0])
check('pak extract locres (zlib)', extracted == locres_data)
check('extracted locres parses', len(parse_locres(extracted).entries) == 5)

# مسح مجلد وهمي
with tempfile.TemporaryDirectory() as td:
    td = Path(td)
    (td / 'Content/Localization/ar').mkdir(parents=True)
    (td / 'Content/Localization/ar/Game.locres').write_bytes(build_locres(sample(3)))
    (td / 'Content/Paks').mkdir(parents=True)
    (td / 'Content/Paks/pakchunk0.pak').write_bytes(pak)
    (td / 'Content/Paks/global.utoc').write_bytes(b'\x00' * 32)
    rep = scan_game_folder(td)
    check('scan folder', rep['locres'][0]['entries'] == 5 and len(rep['pak']) == 1 and len(rep['utoc']) == 1)

# رفض ملف خاطئ
try:
    parse_locres(b'not a locres'); check('reject bad locres', False)
except ValueError:
    check('reject bad locres', True)

print(f'\n{"ALL PASS" if fails == 0 else str(fails) + " FAILURES"}')
sys.exit(1 if fails else 0)
