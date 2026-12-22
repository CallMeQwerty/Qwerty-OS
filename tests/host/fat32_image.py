"""An independent reader and writer of FAT32 images, for the tests of the driver in src/fs/fat32.

It shares nothing with the driver but the format, and it is strict: Volume(image) reads every
directory and every chain and collects what is wrong. Builder makes images.

    python3 tests/host/fat32_image.py IMAGE               checks the image and lists its files
    python3 tests/host/fat32_image.py IMAGE get FOLDER    copies its files into a new folder
    python3 tests/host/fat32_image.py IMAGE make FOLDER   makes an image with the folder's files

The first two exit with 1 if anything is wrong with the image.
"""
import array
import os
import struct
import sys

FREE_UNKNOWN = 0xFFFFFFFF
END = 0x0FFFFFF8
LONG_UNITS = ((1, 11), (14, 26), (28, 32))
FORBIDDEN = set('"*/:<>?\\|') | {chr(c) for c in range(32)} | {"\x7f"}
SHORT_FORBIDDEN = set(b'"*+,./:;<=>?[\\]| abcdefghijklmnopqrstuvwxyz') | set(range(32)) - {5}


class Entry:
    """A file or directory. children maps names to entries, data are the contents of a file."""

    def __init__(self, name, short, raw, sector, offset):
        self.name = name
        self.short = short
        self.attributes = raw[11]
        self.is_dir = bool(raw[11] & 0x10)
        high, low = struct.unpack_from("<HxxxxH", raw, 20)
        self.first = high << 16 | low
        self.size = struct.unpack_from("<I", raw, 28)[0]
        self.raw = raw
        self.at = (sector, offset)
        self.clusters = []
        self.parents = []                       # what ".." may lead to
        self.children = {}
        self.data = b""


class NotFat32(Exception):
    pass


class Volume:
    """Reads the volume in image, which is anything that can be sliced to bytes.

    errors: what must never be there. leftovers: what a session that was cut off may leave, and
    nothing else: lost clusters, clusters behind the end of a file, parts of names without a
    file, a second FAT that is one step behind, an unfinished rename.

    While a rename is going on, a file or directory can have two names. That is only right if the
    sector for renames says so. two_names are then the paths, the old one first.
    """

    def __init__(self, image, contents=True):
        self.image = image
        self.errors = []
        self.leftovers = []
        self.contents = contents
        self.start = self.find_start()
        self.read_boot_sector()
        self.read_fats()
        self.owner = {}
        self.read_record()
        raw = bytearray(32)
        raw[11] = 0x10
        struct.pack_into("<HxxxxH", raw, 20, self.root_cluster >> 16, self.root_cluster & 0xFFFF)
        self.root = Entry("", b"", bytes(raw), 0, 0)
        self.label = None
        self.two_names = None
        self.dot_dots = []
        self.walk()
        for path, directory, first in self.dot_dots:
            if first not in directory.parents:
                self.errors.append(f"{path}/..: points to {first}, not {directory.parents}")
        self.check_clusters()

    def sectors_at(self, first, count=1):
        at = (self.start + first) * 512
        return bytes(self.image[at:at + count * 512])

    def find_start(self):
        sector = bytes(self.image[0:512])
        if sector[510:512] != b"\x55\xaa":
            raise NotFat32("no signature in the first sector")
        if sector[0] in (0xEB, 0xE9) and sector[82:87] == b"FAT32":
            return 0
        for i in range(4):
            kind, first = struct.unpack_from("<B3xI", sector, 446 + 16 * i + 4)
            if kind in (0x0B, 0x0C):
                return first
        raise NotFat32("no FAT32 volume")

    def read_boot_sector(self):
        b = self.sectors_at(0) if self.start else bytes(self.image[0:512])
        (size, self.cluster_sectors, self.reserved, self.fats, roots, small, _, small_fat) = \
            struct.unpack_from("<HBHBHHBH", b, 11)
        self.total, self.fat_sectors, flags, version, self.root_cluster, info, backup = \
            struct.unpack_from("<IIHHIHH", b, 32)
        if size != 512 or roots or small or small_fat or version:
            raise NotFat32("not a FAT32 boot sector with 512 byte sectors")
        self.data = self.reserved + self.fats * self.fat_sectors
        self.clusters = (self.total - self.data) // self.cluster_sectors
        self.cluster_size = self.cluster_sectors * 512
        self.active = flags & 15 if flags & 0x80 else None
        if self.start + self.total > len(self.image) // 512:
            self.errors.append("the volume is larger than the image")
        if self.fat_sectors * 128 < self.clusters + 2:
            self.errors.append("the FAT is too short")
        info = self.sectors_at(info)
        if info[:4] != b"RRaA" or info[484:488] != b"rrAa" or info[508:] != b"\0\0\x55\xaa":
            self.errors.append("the FSInfo sector is damaged")
        self.free_count, self.next_free = struct.unpack_from("<II", info, 488)
        if backup and self.sectors_at(backup) != b:
            self.errors.append("the backup of the boot sector differs")
        self.record = self.sectors_at(self.reserved - 1)
        if any(self.record):
            self.leftovers.append("an unfinished rename")

    def read_record(self):
        """The places that a rename moves an entry between: (sector, offset) of both slots."""
        self.places = []
        self.named = {}                         # the entries there: place to path and entry
        total = 0
        for byte in self.record[:508]:
            total = ((total >> 1 | total << 31) + byte) & 0xFFFFFFFF
        if self.record[:16] == b"QWERTY RENAME\n\0\0" and \
                struct.unpack_from("<I", self.record, 508)[0] == total:
            old, old_slot, new, new_slot = struct.unpack_from("<4I", self.record, 16)
            self.places = [(self.start + old, old_slot * 32), (self.start + new, new_slot * 32)]

    def other_name(self, path, entry):
        """The entry with the other name of a file that is being renamed, if it was read before
        this one."""
        if entry.at not in self.places or not entry.first:
            return None
        self.named[entry.at] = path, entry
        if len(self.named) < 2 or len({e.first for _, e in self.named.values()}) > 1:
            return None
        self.two_names = [self.named[at][0] for at in self.places]
        return next(e for at, (_, e) in self.named.items() if at != entry.at)

    def read_fats(self):
        def read(i):
            fat = array.array("I", self.sectors_at(self.reserved + i * self.fat_sectors,
                                                   self.fat_sectors))
            if sys.byteorder == "big":
                fat.byteswap()
            return fat
        first = self.active or 0
        self.fat = read(first)
        self.fat_differences = []
        if self.fats == 2 and self.active is None:
            other = read(1)
            if other != self.fat:
                self.fat_differences = sorted({i // 128 for i, (a, b) in
                                               enumerate(zip(self.fat, other)) if a != b})
                self.leftovers.append(f"the FATs differ in sectors {self.fat_differences}")
        if self.fat[0] & 0x0FFFFFFF != 0x0FFFFFF8 or self.fat[1] & 0x03FFFFFF != 0x03FFFFFF:
            self.errors.append("the first two entries of the FAT are wrong")

    def chain(self, first, owner):
        """The clusters from first on, each of which gets an owner."""
        clusters = []
        c = first
        while True:
            if not 2 <= c < self.clusters + 2:
                self.errors.append(f"{owner}: cluster {c:#x} is not one")
                return clusters
            if c in self.owner:
                self.errors.append(f"{owner}: cluster {c} belongs to {self.owner[c]} too")
                return clusters
            self.owner[c] = owner
            clusters.append(c)
            c = self.fat[c] & 0x0FFFFFFF
            if c >= END:
                return clusters

    def read_clusters(self, clusters):
        n = self.cluster_sectors
        return b"".join(self.sectors_at(self.data + (c - 2) * n, n) for c in clusters)

    def walk(self):
        todo = [("", self.root)]
        while todo:
            path, directory = todo.pop()
            clusters = self.chain(directory.first, path or "/")
            slots = self.read_clusters(clusters)
            for entry in self.read_directory(path, directory, clusters, slots):
                child = f"{path}/{entry.name}"
                other = self.other_name(child, entry)
                if entry.is_dir:
                    if entry.size:
                        self.errors.append(f"{child}: a directory with a size")
                    if other:
                        entry.children, entry.parents = other.children, other.parents
                    else:
                        todo.append((child, entry))
                    entry.parents.append(0 if directory is self.root else directory.first)
                else:
                    self.read_file(child, entry, other)

    def read_file(self, path, entry, other=None):
        if not entry.first:
            if entry.size:
                self.errors.append(f"{path}: {entry.size} bytes but no cluster")
            return
        clusters = entry.clusters = other.clusters if other else self.chain(entry.first, path)
        need = -(-entry.size // self.cluster_size)
        if len(clusters) < need:
            self.errors.append(f"{path}: {entry.size} bytes in {len(clusters)} clusters")
        if len(clusters) > need:
            self.leftovers.append(f"{path}: {len(clusters)} clusters for {entry.size} bytes")
        if self.contents:
            entry.data = self.read_clusters(clusters[:need])[:entry.size]

    def read_directory(self, path, directory, clusters, slots):
        """Returns the entries: two can have the same name while one becomes the other."""
        names, entries = {}, []
        parts = []                              # of a long name: number, checksum, units
        ended = False
        for i in range(0, len(slots), 32):
            raw = slots[i:i + 32]
            if raw[0] == 0:
                ended = True
            if ended:
                break
            if raw[0] == 0xE5:
                self.orphans(path, parts)
                parts = []
                continue
            if raw[11] & 0x3F == 0x0F:
                if raw[0] & 0x40:
                    self.orphans(path, parts)
                    parts = []
                units = b"".join(raw[a:b] for a, b in LONG_UNITS)
                parts.append((raw[0], raw[13], units))
                if raw[12] or raw[26] or raw[27]:
                    self.errors.append(f"{path}: a part of a long name with other data")
                continue
            sector = self.data + (clusters[i // self.cluster_size] - 2) * self.cluster_sectors \
                + i % self.cluster_size // 512
            entry = self.read_entry(path, directory, i // 32, raw, parts, names,
                                    (self.start + sector, i % 512))
            if entry:
                directory.children[entry.name] = entry
                entries.append(entry)
            parts = []
        self.orphans(path, parts)
        if directory is not self.root and slots and (slots[:11] != b".          " or
                                                     slots[32:43] != b"..         "):
            self.errors.append(f"{path}: no . and ..")
        return entries

    def orphans(self, path, parts):
        if parts:
            self.leftovers.append(f"{path}/: {len(parts)} parts of a name without a file")

    def read_entry(self, path, directory, slot, raw, parts, names, at):
        short = raw[:11]
        if raw[11] & 0x08:
            if directory is not self.root or self.label is not None:
                self.errors.append(f"{path}: a volume label in a wrong place")
            self.label = short
            return None
        if directory is not self.root and slot < 2:
            first = Entry("", short, raw, 0, 0).first
            if short == b".          " and first != directory.first:
                self.errors.append(f"{path}/.: points to {first}, not {directory.first}")
            if short == b"..         ":
                self.dot_dots.append((path, directory, first))
            return None
        if short[0] == 0x20 or any(c in SHORT_FORBIDDEN for c in short.rstrip(b" ")
                                   if c != 0x20):
            self.errors.append(f"{path}: the short name {short!r}")
        name = self.long_name(path, short, parts)
        if name is None:
            base = short[:8].rstrip(b" ").replace(b"\x05", b"\xe5").decode("cp437")
            extension = short[8:].rstrip(b" ").decode("cp437")
            base = base.lower() if raw[12] & 0x08 else base
            extension = extension.lower() if raw[12] & 0x10 else extension
            name = base + ("." + extension if extension else "")
        entry = Entry(name, short, raw, *at)
        for other in {names.get(name.upper()), names.get(short)} - {None}:
            if {entry.at, other.at} != set(self.places) or entry.first != other.first:
                self.errors.append(f"{path}/{name}: the name is there twice")
        names[name.upper()] = names[short] = entry
        return entry

    def long_name(self, path, short, parts):
        if not parts:
            return None
        total = 0
        for c in short:
            total = ((total & 1) << 7) + (total >> 1) + c & 0xFF
        numbers = [n & 0x3F for n, _, _ in parts]
        if parts[0][0] & 0x40 == 0 or numbers != list(range(len(parts), 0, -1)) or \
                any(sum_ != total for _, sum_, _ in parts):
            self.orphans(path, parts)
            return None
        text = b"".join(units for _, _, units in reversed(parts)).decode("utf-16-le")
        name, end, rest = text.partition("\0")
        if (end and rest.strip("\uffff")) or not name or len(text) - len(name) > 13:
            self.errors.append(f"{path}: a long name with a wrong end: {text!r}")
        if name[-1:] in (".", " ") or FORBIDDEN & set(name):
            self.errors.append(f"{path}: the long name {name!r}")
        return name

    def check_clusters(self):
        used = {c for c in range(2, self.clusters + 2) if self.fat[c] & 0x0FFFFFFF}
        self.free = self.clusters - len(used)
        lost = used - self.owner.keys()
        if lost:
            self.leftovers.append(f"{len(lost)} lost clusters: {sorted(lost)[:8]}")
        if self.free_count not in (FREE_UNKNOWN, self.free):
            self.errors.append(f"FSInfo says {self.free_count} free clusters, not {self.free}")

    def files(self):
        """Every path with its entry."""
        todo = [("", self.root)]
        while todo:
            path, directory = todo.pop()
            for entry in directory.children.values():
                yield f"{path}/{entry.name}", entry
                if entry.is_dir:
                    todo.append((f"{path}/{entry.name}", entry))

    def tree(self):
        """Every path with the contents of the file, or None for a directory."""
        return {path: None if e.is_dir else e.data for path, e in self.files()}


# ---------- the writer ----------

def short_checksum(short):
    total = 0
    for c in short:
        total = ((total & 1) << 7) + (total >> 1) + c & 0xFF
    return total


def long_slots(name, short):
    units = name.encode("utf-16-le")
    count = -(-len(units) // 26)
    if len(units) % 26:
        units += b"\0\0"
    units = units.ljust(count * 26, b"\xff")
    slots = []
    for i in range(count, 0, -1):
        part = units[(i - 1) * 26:i * 26]
        slots.append(bytes([i | (0x40 if i == count else 0)]) + part[:10] +
                     bytes([0x0F, 0, short_checksum(short)]) + part[10:22] + b"\0\0" + part[22:])
    return b"".join(slots)


def short_slot(short, first=0, size=0, attributes=0x20, case=0):
    raw = bytearray(32)
    raw[:11] = short
    raw[11] = attributes
    raw[12] = case
    struct.pack_into("<HHHHI", raw, 20, first >> 16, 0x6000, 0x5A21, first & 0xFFFF, size)
    return bytes(raw)


class Builder:
    """Makes an image. Clusters are taken in the order of next, so files can be in pieces. With
    junk every cluster is full of entries of removed directories where nothing else is. With
    head only so many clusters are kept at the start of the data, for a volume that is large."""

    def __init__(self, clusters=300, cluster_sectors=1, fats=2, reserved=32, start=0,
                 active=None, label=b"BUILT      ", extra=0, head=None, junk=False):
        self.cluster_sectors, self.reserved, self.start = cluster_sectors, reserved, start
        self.fats, self.active, self.clusters = fats, active, clusters
        self.fat_sectors = -(-(clusters + 2) // 128)
        self.data = reserved + fats * self.fat_sectors
        self.total = self.data + clusters * cluster_sectors
        kept = self.total + extra if head is None else self.data + head * cluster_sectors
        self.image = bytearray((start + kept) * 512)
        if junk:
            at, sectors = (start + self.data) * 512, clusters * cluster_sectors
            self.image[at:at + sectors * 512] = short_slot(b"JUNK    TXT", 3, 99) * 16 * sectors
        self.fat = [0] * (self.fat_sectors * 128)
        self.fat[0:3] = 0x0FFFFFF8, 0x0FFFFFFF, 0
        self.order = iter(range(2, clusters + 2))
        self.root = [next(self.order)]
        self.fat[2] = 0x0FFFFFFF
        self.slots = {None: short_slot(label, attributes=8) if label else b""}

    def chain(self, data):
        size = self.cluster_sectors * 512
        clusters = [next(self.order) for _ in range(-(-len(data) // size))]
        for i, c in enumerate(clusters):
            self.fat[c] = clusters[i + 1] if i + 1 < len(clusters) else 0x0FFFFFFF
            at = (self.start + self.data + (c - 2) * self.cluster_sectors) * 512
            part = data[i * size:(i + 1) * size]
            self.image[at:at + len(part)] = part
        return clusters[0] if clusters else 0

    def add(self, short, data=b"", name=None, **options):
        """Adds a file to the root directory."""
        self.slots[None] += (long_slots(name, short) if name else b"") + \
            short_slot(short, self.chain(data), len(data), **options)

    def add_directory(self, short, slots=b"", name=None):
        size = self.cluster_sectors * 512
        first = self.chain(b"\0" * max(size, -(-(len(slots) + 64) // size) * size))
        c, data = first, short_slot(b".          ", first, 0, 0x10) + \
            short_slot(b"..         ", 0, 0, 0x10) + slots
        while data:
            at = (self.start + self.data + (c - 2) * self.cluster_sectors) * 512
            self.image[at:at + len(data[:size])] = data[:size]
            data, c = data[size:], self.fat[c]
        self.slots[None] += (long_slots(name, short) if name else b"") + \
            short_slot(short, first, 0, 0x10)

    def finish(self):
        size = self.cluster_sectors * 512
        slots, c = self.slots[None], 2
        slots += b"\0" * (-len(slots) % size)
        while slots:
            at = (self.start + self.data + (c - 2) * self.cluster_sectors) * 512
            self.image[at:at + size] = slots[:size]
            slots = slots[size:]
            if slots:
                self.fat[c] = next(self.order)
                c = self.fat[c]
                self.fat[c] = 0x0FFFFFFF
        fat = struct.pack(f"<{len(self.fat)}I", *self.fat)
        for i in range(self.fats):
            at = (self.start + self.reserved + i * self.fat_sectors) * 512
            if self.active in (None, i):
                self.image[at:at + len(fat)] = fat
        boot = bytearray(512)
        boot[:11] = b"\xeb\x58\x90BUILDER "
        struct.pack_into("<HBHBHHBHHHIIIHHIHH", boot, 11, 512, self.cluster_sectors, self.reserved,
                         self.fats, 0, 0, 0xF8, 0, 63, 255, self.start, self.total,
                         self.fat_sectors, 0 if self.active is None else 0x80 | self.active, 0, 2,
                         1, 6)
        boot[66] = 0x29
        boot[71:90] = b"BUILT      FAT32   "
        boot[510:] = b"\x55\xaa"
        info = bytearray(512)
        info[:4], info[484:488], info[508:] = b"RRaA", b"rrAa", b"\0\0\x55\xaa"
        free = self.fat[2:self.clusters + 2].count(0)
        struct.pack_into("<II", info, 488, free, 2)
        for at, data in ((0, boot), (1, info), (6, boot), (7, info)):
            if at < self.reserved - 1:
                self.image[(self.start + at) * 512:(self.start + at + 1) * 512] = data
        if self.start:
            struct.pack_into("<B3xB3xII", self.image, 446, 0, 0x0C, self.start, self.total)
            self.image[510:512] = b"\x55\xaa"
        return self.image


def make(path, folder):
    """An image with a partition and the files in folder, in pieces. Directories only in the
    folder itself. A file that its owner may not write is read-only. The number of free clusters is
    unknown, as after a session that was cut off."""
    b = Builder(1000, start=63, junk=True)
    b.order = iter([*range(4, 1002, 3), *range(5, 1002, 3), *range(3, 1002, 3)])
    number = 0

    def add_files(folder):
        nonlocal number
        slots = b""
        for entry in sorted(os.scandir(folder), key=lambda e: e.name):
            number += 1
            short = b"MADE%04d   " % number
            if entry.is_dir():
                b.add_directory(short, add_files(entry.path), entry.name)
                continue
            with open(entry.path, "rb") as f:
                data = f.read()
            attributes = 0x20 if entry.stat().st_mode & 0o200 else 0x21
            slots += long_slots(entry.name, short)
            slots += short_slot(short, b.chain(data), len(data), attributes)
        return slots

    files = add_files(folder)                   # adds the directories to b.slots
    b.slots[None] += files
    image = b.finish()
    struct.pack_into("<I", image, (b.start + 1) * 512 + 488, FREE_UNKNOWN)
    with open(path, "wb") as f:
        f.write(image)


def get(volume, folder):
    os.mkdir(folder)
    for path, entry in sorted(volume.files()):
        if entry.is_dir:
            os.mkdir(folder + path)
        else:
            with open(folder + path, "wb") as f:
                f.write(entry.data)


def main():
    import mmap
    if sys.argv[2:3] == ["make"]:
        return make(sys.argv[1], sys.argv[3])
    with open(sys.argv[1], "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as image:
        try:
            volume = Volume(image)
        except NotFat32 as e:
            sys.exit(f"{sys.argv[1]}: {e}")
        if sys.argv[2:3] == ["get"]:
            get(volume, sys.argv[3])
        else:
            for path, entry in sorted(volume.files()):
                print(f"{path}/" if entry.is_dir else f"{path} {entry.size}")
        for line in volume.leftovers:
            print(f"left over: {line}", file=sys.stderr)
        for line in volume.errors:
            print(f"ERROR: {line}", file=sys.stderr)
        sys.exit(1 if volume.errors else 0)


if __name__ == "__main__":
    main()
