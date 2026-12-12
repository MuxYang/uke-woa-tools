"""Bounded 4Kn GPT parser/planner for uke. No device I/O."""
import struct
import uuid
import zlib
from dataclasses import dataclass

S = 4096
G = 1 << 30
ALIGN = (1 << 20) // S
ESP, MSR = 512 << 20, 16 << 20
TYPES = dict(esp='c12a7328-f81f-11d2-ba4b-00a0c93ec93b',
             msr='e3c9e316-0b5c-4db8-817d-f92df00215ae',
             win='ebd0a0a2-b9e5-4433-87c0-68b6b72699c7')
USER_TYPE = uuid.UUID('1b81e7e6-f50d-419b-a739-2aeef8da3335').bytes_le


def need(ok, message):
    if not ok:
        raise ValueError(message)


def header(raw, here, other):
    need(len(raw) == S and raw[:8] == b'EFI PART', 'Missing 4Kn GPT header')
    rev, size, crc, reserved = struct.unpack_from('<IIII', raw, 8)
    need((rev, size, reserved) == (65536, 92, 0), 'Unsupported GPT header')
    need(zlib.crc32(raw[:16] + bytes(4) + raw[20:size]) == crc, 'GPT header CRC mismatch')
    cur, alt, first, last, guid, pos, n, ent, tc = struct.unpack_from('<QQQQ16sQIII', raw, 24)
    total = max(here, other) + 1
    need((cur, alt) == (here, other) and 2 < first < last < total - 1 and any(guid), 'Invalid GPT geometry')
    need(first <= 4096 and total - last <= 4096 and ent == 128 and 1 <= n <= 4096, 'Unsupported GPT reserved region')
    blocks = (n * ent + S - 1) // S
    need(2 <= pos <= first - blocks if here == 1 else last < pos <= here - blocks, 'GPT array outside reserved area')
    return first, last, guid, n, pos, tc


@dataclass(frozen=True)
class Part:
    index: int
    raw: bytes
    start: int
    end: int

    @property
    def size(self):
        return (self.end + 1 - self.start) * S


class GPT:
    def __init__(self, total, primary, backup, *, boot_lun=False):
        self.total, self.primary, self.backup = total, bytes(primary), bytes(backup)
        p = header(primary[S:2*S], 1, total-1)
        b = header(backup[-S:], total-1, 1)
        need(p[:4] == b[:4], 'GPT copies disagree on geometry/disk GUID')
        self.first, self.last, self.guid, self.n = p[:4]
        need(len(primary) == self.first*S and len(backup) == (total-self.last-1)*S, 'Incomplete reserved region')
        need(primary[510:512] == b'\x55\xaa' and primary[450] == 0xee and
             int.from_bytes(primary[454:458], 'little') == 1 and
             int.from_bytes(primary[458:462], 'little') in (min(total-1, 0xffffffff), 0xffffffff) and
             not any(primary[462:510]), 'Missing/hybrid protective MBR')
        self.pp, self.bp = p[4], b[4]
        self.po, self.bo = self.pp*S, (self.bp-self.last-1)*S
        self.array = bytes(primary[self.po:self.po+self.n*128]); bt = backup[self.bo:self.bo+self.n*128]
        need(self.array == bt and zlib.crc32(bt) == p[5] == b[5], 'GPT entry arrays or CRCs differ')
        self.parts = {}; ids = set()
        for i in range(self.n):
            row = self.array[i*128:(i+1)*128]
            if not any(row[:16]):
                if any(row):
                    start,end = struct.unpack_from('<QQ',row,32)
                    need(boot_lun and row[56:].decode('utf-16le').rstrip('\0')=='last_parti' and
                         start==end+1 and self.first<=start<=self.last+1, 'Nonempty unused GPT entry')
                continue
            start, end = struct.unpack_from('<QQ', row, 32)
            name = row[56:].decode('utf-16le').rstrip('\0')
            need(name and '\0' not in name and name not in self.parts and any(row[16:32]) and row[16:32] not in ids,
                 'Ambiguous GPT partition identity')
            need(self.first <= start <= end <= self.last, 'GPT partition outside usable range')
            self.parts[name] = Part(i+1, row, start, end); ids.add(row[16:32])
        by_start = sorted(self.parts.values(), key=lambda x:x.start)
        need(all(x.end < y.start for x,y in zip(by_start, by_start[1:])), 'Overlapping GPT partitions')

    def geometry(self):
        return self.total, self.guid, self.first, self.last, self.pp, self.bp

    def layout(self):
        u = self.parts['userdata']; w = set(TYPES) & self.parts.keys()
        need(u.raw[:16] == USER_TYPE and u.start % ALIGN == 0 and
             all(x.end < u.start for k,x in self.parts.items() if k not in {*TYPES,'userdata'}), 'Unexpected userdata or trailing partition')
        if not w:
            need(u.end == self.last, 'Factory userdata does not reach last usable LBA'); return 'factory'
        need(w == set(TYPES), 'Incomplete Windows layout')
        end = u.end
        for k, typ in TYPES.items():
            x = self.parts[k]
            need(x.start == end+1 and x.start % ALIGN == 0 and (x.end+1) % ALIGN == 0 and x.raw[:16] == uuid.UUID(typ).bytes_le,
                 'Unexpected Windows partition: '+k); end = x.end
        need(self.last-end < ALIGN and self.parts['esp'].size == ESP and self.parts['msr'].size == MSR, 'Unexpected Windows tail geometry')
        return 'split'


def _factory_positions(g):
    """Expand within the two existing reserved regions. Never consume a usable LBA."""
    need(g.layout() == 'factory' and len(g.parts) == 32 and g.parts['userdata'].index == 32 and
         g.n in (32, 64, 96, 128) and all(p.index <= 32 for p in g.parts.values()) and
         all(p.raw[:16] not in {uuid.UUID(t).bytes_le for t in TYPES.values()} for p in g.parts.values()),
         'Expected 32 stock partitions in slots 1..32, userdata last')
    def place(side, buf, base, here, low, high):
        # UEFI 5.3 reserves 16 KiB for each array, four logical blocks on uke.
        # The existing array need not be at the beginning of that space.
        # Never strand an old copy or overwrite opaque OEM metadata.
        end = here + len(g.array)//S
        candidates = range(min(here, high-4), max(low, end-4)-1, -1)
        occupied = set()
        for start in candidates:
            for lba in range(start, start+4):
                if here <= lba < end:
                    continue
                sector = buf[(lba-base)*S:(lba-base+1)*S]
                if sector not in (bytes(S), b'\xff'*S):
                    occupied.add(lba)
                    break
            else:
                return start
        raise ValueError(f'No empty reserved room for expanded GPT arrays ({side}). '
                         f'Reserved LBA {low}..{high-1}, array {here}..{end-1}, '
                         f'need 4 blocks, occupied LBA {sorted(occupied)}. '
                         'No write planned. Do not erase these blocks.')
    return (place('primary', g.primary, 0, g.pp, 2, g.first),
            place('backup', g.backup, g.last+1, g.bp, g.last+1, g.total-1))


def related(x, y):
    """Keep index, extents, attributes and unique GUID of every protected partition."""
    def immutable(g):
        rows = {k:(v.index, v.raw if k!='userdata' else v.raw[:40]+v.raw[48:]) for k,v in g.parts.items() if k not in TYPES}
        # Two OEM A/B type GUID pairs swap on active-slot A/B toggles (both across and within split layouts).
        # Require the same two types and leave every unique GUID and extent attached to its name.
        for pair in (('countrycode_a','countrycode_b'), ('vbmeta_system_a','vbmeta_system_b')):
            if all(k in rows for k in pair):
                types = sorted(rows[k][1][:16] for k in pair)
                for k, typ in zip(pair, types):
                    idx, raw = rows[k]; rows[k] = (idx, typ+raw[16:])
        return rows
    need(x.geometry()[:4] == y.geometry()[:4] and immutable(x) == immutable(y) and x.primary[:S] == y.primary[:S],
         'Disk GUID, geometry, PMBR or protected partitions differ')
    # Allow array movement only for the exact reversible stock -> Windows plan.
    if x.layout() != y.layout():
        stock, win = (x, y) if x.layout() == 'factory' else (y, x)
        need(win.n == 128 and (win.pp, win.bp) == _factory_positions(stock) and
             [win.parts[k].index for k in TYPES] == [33, 34, 35],
             'Unexpected GPT array relocation or Windows slots')
        for a,b,off,h in ((stock.primary,win.primary,win.po,S),
                          (stock.backup,win.backup,win.bo,len(win.backup)-S)):
            for pos in range(0,len(a),S):
                if not off <= pos < off+len(win.array):
                    skip = 92 if pos == h else 0
                    need(a[pos+skip:pos+S] == b[pos+skip:pos+S], 'Unrelated GPT reserved bytes differ')
    else:
        need((x.n,x.pp,x.bp)==(y.n,y.pp,y.bp), 'GPT array offsets or capacity differ')


def split(g, gib, android_bytes):
    layout = g.layout(); need(type(gib) is int and 20 < gib < 80, 'Windows total must be 21..79 whole GiB')
    win_blocks = gib*G//S; start = (g.last+1-win_blocks)//ALIGN*ALIGN
    user = g.parts['userdata']; userdata_bytes = (start-user.start)*S
    need(userdata_bytes >= max(16*G, android_bytes*115//100+5*G),
         f'Only {userdata_bytes/G:.2f} GiB left for Android; choose a smaller Windows region')
    if layout == 'split' and g.parts['esp'].start == start:
        return g
    n = 128 if layout == 'factory' else g.n
    pp,bp = _factory_positions(g) if layout == 'factory' else (g.pp,g.bp)
    a = bytearray(g.array.ljust(n*128,b'\0')); struct.pack_into('<Q', a,(user.index-1)*128+40,start-1)
    free = iter(i for i in range(n) if not any(a[i*128:i*128+16]))
    for k, length in zip(TYPES,(ESP, MSR, gib*G-ESP-MSR)):
        old = g.parts.get(k); i = old.index-1 if old else next(free); end = start+length//S-1
        a[i*128:(i+1)*128] = struct.pack('<16s16sQQQ72s',uuid.UUID(TYPES[k]).bytes_le,
            old.raw[16:32] if old else uuid.uuid4().bytes_le,start,end,0,k.encode('utf-16le')); start=end+1
    out=[]
    for raw, lba, base, h in ((g.primary,pp,0,S),(g.backup,bp,g.last+1,len(g.backup)-S)):
        pos=(lba-base)*S
        buf=bytearray(raw); buf[pos:pos+len(a)]=a; struct.pack_into('<QI',buf,h+72,lba,n)
        struct.pack_into('<I',buf,h+88,zlib.crc32(a)); struct.pack_into('<I',buf,h+16,0)
        struct.pack_into('<I',buf,h+16,zlib.crc32(buf[h:h+92])); out.append(buf)
    result=GPT(g.total,*out); related(g,result)
    if layout=='factory':
        need(len(g.parts)==32 and result.n==128 and len(result.parts)==35 and
             [result.parts[k].index for k in TYPES]==[33,34,35] and
             all(result.parts[k].raw==v.raw for k,v in g.parts.items() if k!='userdata'),
             'Expected stock layout to become 35/128; protected entries must remain byte-identical')
    return result
