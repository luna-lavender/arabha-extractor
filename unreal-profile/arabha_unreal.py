#!/usr/bin/env python3
"""ملف تعريف Unreal لعرّبها — كود أصلي مكتوب من مواصفة صيغة .locres/.pak العامة.

لا ينسخ كود أي أداة خارجية. الأدوات المرجعية وتراخيصها في LICENSES.md.
الهدف: على جهاز اللاعب فقط — استخراج .locres وجداول النصوص إلى CSV،
وترجمة CSV إلى .locres عربي لرقعة صغيرة. لا رفع ولا نشر من هنا.
"""
import csv, hashlib, io, json, struct, sys, zlib
from dataclasses import dataclass, field
from pathlib import Path

LOCRES_MAGIC = bytes([0x0E,0x14,0x74,0x75,0x67,0x4A,0x03,0xFC,0x4A,0x15,0x90,0x9D,0xC3,0x37,0x7F,0x1B])
PAK_MAGIC = 0x5A6F12E1

# ---------- CityHash64 (خوارزمية عامة منشورة، تنفيذ أصلي) ----------
_M = (1 << 64) - 1
def _u64(b, o=0): return struct.unpack_from('<Q', b, o)[0]
def _u32(b, o=0): return struct.unpack_from('<I', b, o)[0]
def _rot(v, s): return ((v >> s) | (v << (64 - s))) & _M if s else v
def _shiftmix(v): return v ^ (v >> 47)
def _hash_len16(u, v, mul):
    a = ((u ^ v) * mul) & _M; a ^= a >> 47
    b = ((v ^ a) * mul) & _M; b ^= b >> 47; b = (b * mul) & _M
    return b
def _hash_len0_16(s):
    n = len(s)
    if n >= 8:
        mul = (0x9ddfea08eb382d69 + n * 2) & _M
        a = (_u64(s) + 0x9ae16a3b2f90404f) & _M
        b = _u64(s, n - 8)
        c = (_rot(b, 37) * mul + a) & _M
        d = ((_rot(a, 25) + b) * mul) & _M
        return _hash_len16(_shiftmix(c) * mul & _M, _shiftmix(d) * mul & _M, mul)
    if n >= 4:
        mul = (0x9ddfea08eb382d69 + n * 2) & _M
        a = _u32(s)
        return _hash_len16((n + (a << 3)) & _M, _u32(s, n - 4), mul)
    if n:
        a = s[0]; b = s[n >> 1]; c = s[-1]
        y = a + (b << 8); z = n + (c << 2)
        return (_shiftmix((y * 0x9ddfea08eb382d69) & _M) ^ _shiftmix((z * 0x9ddfea08eb382d69) & _M)) & _M
    return 0x9ae16a3b2f90404f
def _hash_len17_32(s):
    n = len(s); mul = (0x9ddfea08eb382d69 + n * 2) & _M
    a = (_u64(s) * mul) & _M; b = _u64(s, 8); c = _u64(s, n - 8); d = (_u64(s, n - 16) * mul) & _M
    return _hash_len16((_rot(a + b, 43) + _rot(c, 30) + d) & _M,
                       (a + _rot(b + 0x9ae16a3b2f90404f, 18) + c) & _M, mul)
def _hash_len33_64(s):
    n = len(s); mul = (0x9ddfea08eb382d69 + n * 2) & _M
    a = (_u64(s) * mul) & _M; b = _u64(s, 8); c = _u64(s, n - 8); d = (_u64(s, n - 16) * mul) & _M
    y = (_rot(a + b, 43) + _rot(c, 30) + d) & _M
    z = _hash_len16(y, (a + _rot(b + 0x9ae16a3b2f90404f, 18) + c) & _M, mul)
    e = (_u64(s, 16) * mul) & _M; f = _u64(s, 24)
    g = ((y + _u64(s, n - 32)) * mul) & _M
    h = ((z + _u64(s, n - 24)) * mul) & _M
    return _hash_len16((_rot(e + f, 43) + _rot(g, 30) + h) & _M,
                       (e + _rot(f + a, 18) + g) & _M, mul)
def cityhash64(s: bytes) -> int:
    n = len(s)
    if n <= 32:
        return _hash_len0_16(s) if n <= 16 else _hash_len17_32(s)
    if n <= 64:
        return _hash_len33_64(s)
    # >64: WeakHashLen32WithSeeds loop
    def weak(w, x, y, z, a, b):
        a = (a + w) & _M; b = _rot(b + a + z, 21); c = a
        a = (a + x + y) & _M; b = (b + _rot(a, 44)) & _M
        return a + z, b + c
    x = _u64(s, n - 40); y = (_u64(s, n - 16) + _u64(s, n - 56)) & _M
    z = _hash_len16(_u64(s, n - 48) + n, _u64(s, n - 24), 0x9ddfea08eb382d69)
    v = weak(_u64(s, n - 64), _u64(s, n - 56), _u64(s, n - 48), _u64(s, n - 40), n, z)
    w = weak(_u64(s, n - 32), _u64(s, n - 24), _u64(s, n - 16), _u64(s, n - 8), (y + 0x9ae16a3b2f90404f) & _M, x)
    x = (x * 0x9ddfea08eb382d69) & _M
    pos, remaining = 0, n - 64
    while remaining > 0:
        x = (_rot(x + y + v[0] + _u64(s, pos + 8), 37) * 0x9ddfea08eb382d69) & _M
        y = (_rot(y + v[1] + _u64(s, pos + 48), 42) * 0x9ddfea08eb382d69) & _M
        x ^= w[1]; y = (y + v[0] + _u64(s, pos + 40)) & _M
        z = (_rot(z + w[0], 33) * 0x9ddfea08eb382d69) & _M
        v = weak(_u64(s, pos), _u64(s, pos + 8), _u64(s, pos + 16), _u64(s, pos + 24),
                 (v[1] * 0x9ddfea08eb382d69) & _M, (x + w[0]) & _M)
        w = weak(_u64(s, pos + 32), _u64(s, pos + 40), _u64(s, pos + 48), _u64(s, pos + 56),
                 (z + w[1]) & _M, (y + _u64(s, pos + 16)) & _M)
        z, x = x, z; pos += 64; remaining -= 64
    return _hash_len16((_hash_len16(v[0], w[0], 0x9ddfea08eb382d69) + _shiftmix(y) * 0x9ddfea08eb382d69) & _M,
                       (_hash_len16(v[1], w[1], 0x9ddfea08eb382d69) + z) & _M, 0x9ddfea08eb382d69)

def ue_hash(text: str, version: int) -> int:
    """بصمة namespace/key كما في locres المحسّن: v2 CRC32، وv3 CityHash64 على UTF-16 مقصوصة 32بت."""
    if version >= 3:
        return cityhash64(text.encode('utf-16-le')) & 0xFFFFFFFF
    return zlib.crc32(text.encode('utf-8')) & 0xFFFFFFFF

# ---------- FString ----------
class Reader:
    def __init__(self, data: bytes): self.d = data; self.o = 0
    def read(self, n):
        if self.o + n > len(self.d): raise ValueError('نهاية ملف غير متوقعة')
        b = self.d[self.o:self.o+n]; self.o += n; return b
    def u8(self): return self.read(1)[0]
    def i32(self): return struct.unpack('<i', self.read(4))[0]
    def u32(self): return struct.unpack('<I', self.read(4))[0]
    def i64(self): return struct.unpack('<q', self.read(8))[0]
    def fstring(self):
        n = self.i32()
        if n == 0: return ''
        if n < 0:
            raw = self.read(-n * 2)
            return raw.decode('utf-16-le').rstrip('\x00')
        raw = self.read(n)
        return raw.rstrip(b'\x00').decode('utf-8', 'replace')

def write_fstring(out: bytearray, text: str):
    if text == '':
        out += struct.pack('<i', 0); return
    try:
        raw = text.encode('ascii')
        out += struct.pack('<i', len(raw) + 1) + raw + b'\x00'
    except UnicodeEncodeError:
        raw = text.encode('utf-16-le')
        out += struct.pack('<i', -(len(text) + 1)) + raw + b'\x00\x00'

# ---------- Locres ----------
@dataclass
class Entry:
    namespace: str; key: str; source: str
    ns_hash: int = 0; key_hash: int = 0; source_hash: int = 0
@dataclass
class Locres:
    version: int = 3
    entries: list = field(default_factory=list)

def parse_locres(data: bytes) -> Locres:
    if data[:16] != LOCRES_MAGIC:
        raise ValueError('ليس ملف .locres (توقيع خاطئ)')
    r = Reader(data); r.o = 16
    version = r.u8()
    if version > 3:
        raise ValueError(f'إصدار locres غير معروف: {version}')
    strings, strings_offset = [], None
    if version >= 1:
        strings_offset = r.i64()
    raw_entries = []
    for _ in range(r.i32()):
        ns_hash = r.u32() if version >= 2 else 0
        ns = r.fstring()
        for _ in range(r.i32()):
            key_hash = r.u32() if version >= 2 else 0
            key = r.fstring()
            src_hash = r.u32() if version >= 2 else 0
            if version >= 1:
                idx = r.i32(); raw_entries.append((ns, ns_hash, key, key_hash, src_hash, idx))
            else:
                raw_entries.append((ns, ns_hash, key, key_hash, src_hash, r.fstring()))
    if version >= 1 and strings_offset is not None and 0 <= strings_offset < len(data):
        r.o = strings_offset
        for _ in range(r.i32()):
            strings.append(r.fstring()); r.i32()  # refcount
    entries = []
    for ns, nh, key, kh, sh, val in raw_entries:
        source = strings[val] if isinstance(val, int) and 0 <= val < len(strings) else ('' if isinstance(val, int) else val)
        entries.append(Entry(ns, key, source, nh, kh, sh))
    return Locres(version, entries)

def build_locres(loc: Locres, translations: dict | None = None) -> bytes:
    """يبني locres بنفس الإصدار والترتيب والبصمات الأصلية؛ translations بمفتاح (namespace,key)."""
    translations = translations or {}
    version = loc.version
    # تجميع بالـnamespace مع حفظ الترتيب
    groups, order = {}, []
    for e in loc.entries:
        if e.namespace not in groups:
            groups[e.namespace] = (e.ns_hash, []); order.append(e.namespace)
        groups[e.namespace][1].append(e)
    def text_of(e):
        t = translations.get((e.namespace, e.key))
        return t if t else e.source
    strings, string_index = [], {}
    if version >= 1:
        for e in loc.entries:
            t = text_of(e)
            if t not in string_index:
                string_index[t] = len(strings); strings.append(t)
    out = bytearray(LOCRES_MAGIC)
    out.append(version)
    offset_pos = None
    if version >= 1:
        offset_pos = len(out); out += struct.pack('<q', 0)
    out += struct.pack('<i', len(order))
    for ns in order:
        ns_hash, ents = groups[ns]
        if version >= 2:
            out += struct.pack('<I', ns_hash or ue_hash(ns, version))
        write_fstring(out, ns)
        out += struct.pack('<i', len(ents))
        for e in ents:
            if version >= 2:
                out += struct.pack('<I', e.key_hash or ue_hash(e.key, version))
            write_fstring(out, e.key)
            if version >= 2:
                # بصمة النص المصدر الأصلية تبقى كما هي (مفتاح بحث اللعبة)
                out += struct.pack('<I', e.source_hash or ue_hash(e.source, version))
            if version >= 1:
                out += struct.pack('<i', string_index[text_of(e)])
            else:
                write_fstring(out, text_of(e))
    if version >= 1:
        struct.pack_into('<q', out, offset_pos, len(out))
        refcounts = {}
        for e in loc.entries:
            refcounts[text_of(e)] = refcounts.get(text_of(e), 0) + 1
        out += struct.pack('<i', len(strings))
        for s in strings:
            write_fstring(out, s)
            out += struct.pack('<i', refcounts[s])
    return bytes(out)

def locres_to_csv(loc: Locres, path):
    with open(path, 'w', newline='', encoding='utf-8-sig') as f:
        w = csv.writer(f)
        w.writerow(['namespace', 'key', 'source', 'translation'])
        for e in loc.entries:
            w.writerow([e.namespace, e.key, e.source.replace('\n', '\\n'), ''])

def csv_translations(path) -> dict:
    out = {}
    with open(path, newline='', encoding='utf-8-sig') as f:
        for row in csv.DictReader(f):
            t = (row.get('translation') or '').replace('\\n', '\n')
            if t:
                out[(row.get('namespace', ''), row.get('key', ''))] = t
    return out

# ---------- Pak (قراءة فقط، غير مشفر؛ zlib أو بلا ضغط) ----------
@dataclass
class PakEntry:
    path: str; offset: int; size: int; uncompressed: int; method: int; encrypted: bool

def parse_pak_index(data: bytes):
    """يدعم فهارس pak القديمة (v3-v9) غير المشفرة. الأحدث/المشفر/IoStore يحتاج CUE4Parse."""
    # التذييل: ... magic u32, version u32, index_offset i64, index_size i64, sha1 20
    found = None
    for tail in (44, 45, 53, 61, 81, 204):  # أحجام تذييل معروفة تقريبيًا
        if len(data) < tail: continue
        chunk = data[-tail:]
        for i in range(len(chunk) - 4):
            if struct.unpack_from('<I', chunk, i)[0] == PAK_MAGIC:
                found = (len(data) - tail + i, chunk, i); break
        if found: break
    if not found:
        raise ValueError('ليس ملف .pak (لا توقيع) أو تذييل غير معروف')
    magic_pos, chunk, i = found
    version = struct.unpack_from('<I', chunk, i + 4)[0]
    index_offset, index_size = struct.unpack_from('<qq', chunk, i + 8)
    if version >= 10:
        raise ValueError(f'pak إصدار {version}: فهرس PathHash حديث — يحتاج CUE4Parse/UEExtractor على جهاز اللاعب')
    r = Reader(data); r.o = index_offset
    mount = r.fstring()
    count = r.i32()
    entries = []
    for _ in range(count):
        path = r.fstring()
        offset, size, uncompressed = r.i64(), r.i64(), r.i64()
        method = r.i32() if version >= 8 else (1 if r.i32() else 0)
        r.read(20)  # sha1
        if method != 0:
            blocks = r.i32()
            for _ in range(blocks):
                r.i64(); r.i64()
        encrypted = bool(r.u8()) if version >= 4 else False
        if version >= 5:
            r.i32()  # compression block size
        entries.append(PakEntry(mount + path, offset, size, uncompressed, method, encrypted))
    return version, entries

def pak_extract(data: bytes, entry: PakEntry) -> bytes:
    if entry.encrypted:
        raise ValueError(f'{entry.path}: مشفر — يحتاج مفتاح AES من نسخة اللاعب، لا يُستخرج هنا')
    r = Reader(data); r.o = entry.offset
    # رأس الإدخال داخل البيانات يكرر حقول الفهرس (بدون المسار)
    r.i64(); size, uncompressed = r.i64(), r.i64()
    # الإصدار غير معروف هنا؛ نحاول قراءة method كـi32 ثم sha1
    header_guess = r.o
    payload = None
    for method_bytes in (4,):
        r.o = header_guess
        method = r.i32(); r.read(20)
        blocks = []
        if method != 0:
            for _ in range(r.i32()):
                blocks.append((r.i64(), r.i64()))
        if r.o < len(data):
            r.u8()
            try: r.i32()
            except Exception: pass
        payload = data[r.o:r.o + size] if method == 0 else b''.join(
            zlib.decompress(data[b0:b1]) if method == 1 else (_ for _ in ()).throw(
                ValueError(f'ضغط {method} غير مدعوم هنا (Oodle/LZ4 يحتاج أداة مرخصة على الجهاز)'))
            for b0, b1 in blocks)
        break
    if payload is None or len(payload) != uncompressed:
        raise ValueError(f'{entry.path}: حجم الناتج لا يطابق الفهرس')
    return payload

def scan_game_folder(root):
    """يمسح مجلد لعبة: locres مكشوفة + pak/utoc، ويعيد تقريرًا بلا لمس أي ملف."""
    root = Path(root); report = {'locres': [], 'pak': [], 'utoc': [], 'notes': []}
    for p in sorted(root.rglob('*')):
        if not p.is_file(): continue
        ext = p.suffix.lower()
        if ext == '.locres':
            try:
                loc = parse_locres(p.read_bytes())
                report['locres'].append({'path': str(p.relative_to(root)), 'version': loc.version,
                                          'entries': len(loc.entries)})
            except Exception as e:
                report['locres'].append({'path': str(p.relative_to(root)), 'error': str(e)})
        elif ext == '.pak':
            report['pak'].append(str(p.relative_to(root)))
        elif ext in ('.utoc', '.ucas'):
            report['utoc'].append(str(p.relative_to(root)))
    if report['utoc']:
        report['notes'].append('IoStore (.utoc/.ucas): يحتاج CUE4Parse/retoc على جهاز اللاعب، وربما .usmap ومفتاح AES.')
    if report['pak'] and not report['locres']:
        report['notes'].append('النصوص غالبًا داخل .pak: استخرج .locres فقط بأداة مرخصة، لا كل الأصول.')
    return report

def main(argv):
    if len(argv) < 2:
        print(__doc__); return 2
    cmd = argv[1]
    if cmd == 'scan':
        print(json.dumps(scan_game_folder(argv[2]), ensure_ascii=False, indent=2))
    elif cmd == 'decode':
        loc = parse_locres(Path(argv[2]).read_bytes())
        locres_to_csv(loc, argv[3])
        print(f'{len(loc.entries)} نصًا، إصدار locres {loc.version} -> {argv[3]}')
    elif cmd == 'encode':
        loc = parse_locres(Path(argv[2]).read_bytes())
        out = build_locres(loc, csv_translations(argv[3]))
        Path(argv[4]).write_bytes(out)
        print(f'كُتب {argv[4]} ({len(out)} بايت) بنفس بنية الأصل')
    elif cmd == 'pak-list':
        version, entries = parse_pak_index(Path(argv[2]).read_bytes())
        print(f'pak v{version}: {len(entries)} ملفًا')
        for e in entries:
            if e.path.lower().endswith(('.locres', '.locmeta')):
                print(' ', e.path, e.size, 'مشفر' if e.encrypted else '')
    elif cmd == 'pak-extract-locres':
        data = Path(argv[2]).read_bytes()
        _, entries = parse_pak_index(data)
        outdir = Path(argv[3]); outdir.mkdir(parents=True, exist_ok=True)
        n = 0
        for e in entries:
            if e.path.lower().endswith('.locres'):
                name = e.path.replace('\\', '/').split('/')[-1]
                (outdir / name).write_bytes(pak_extract(data, e)); n += 1
        print(f'استُخرج {n} ملف locres فقط إلى {outdir}')
    else:
        print('الأوامر: scan | decode | encode | pak-list | pak-extract-locres'); return 2
    return 0

if __name__ == '__main__':
    sys.exit(main(sys.argv))
