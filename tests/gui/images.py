"""Screenshots as 24-bit RGB pixels: QEMU's PPM screendumps in, PNG files in and out,
masks, and the comparison with its diff image. Standard library only, so the GUI tests
need nothing beyond Python 3."""

import struct
import zlib

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
PART_GAP = 4                            # pixels between the regions of a reference
BLANK = b"\x80\x80\x80"                 # grey, where a reference shows no part of the screen
TILE = 16                               # changes in the same or the next square of so many
                                        # pixels are one place in Difference.places()


class Image:
    """width x height pixels, 3 bytes (R, G, B) each, row by row from the top."""

    def __init__(self, width, height, rgb):
        if len(rgb) != width * height * 3:
            raise ValueError(f"{width}x{height} needs {width * height * 3} bytes, got {len(rgb)}")
        self.width = width
        self.height = height
        self.rgb = bytes(rgb)


class Rect:
    """A rectangle of pixels: x, y of its top left corner, width and height."""

    def __init__(self, x, y, w, h):
        self.x, self.y, self.w, self.h = x, y, w, h

    def moved(self, dx, dy):
        return Rect(self.x + dx, self.y + dy, self.w, self.h)

    def without(self, other):
        """The parts of the rectangle that other does not cover: none to four, above, below,
        left and right of it."""
        x0, x1 = max(self.x, other.x), min(self.x + self.w, other.x + other.w)
        y0, y1 = max(self.y, other.y), min(self.y + self.h, other.y + other.h)
        if x0 >= x1 or y0 >= y1:
            return [self]
        parts = [Rect(self.x, self.y, self.w, y0 - self.y),
                 Rect(self.x, y1, self.w, self.y + self.h - y1),
                 Rect(self.x, y0, x0 - self.x, y1 - y0),
                 Rect(x1, y0, self.x + self.w - x1, y1 - y0)]
        return [r for r in parts if r.w > 0 and r.h > 0]

    def __repr__(self):
        return f"x {self.x}-{self.x + self.w - 1}, y {self.y}-{self.y + self.h - 1}"


def size(image):
    return image.width, image.height


def read_ppm(path):
    """Reads a binary PPM (P6) with 8 bits per channel, as QEMU's screendump writes it."""
    with open(path, "rb") as f:
        data = f.read()
    fields = []
    pos = 0
    while len(fields) < 4:
        while pos < len(data) and data[pos:pos + 1].isspace():
            pos += 1
        if data[pos:pos + 1] == b"#":                  # a comment runs to the end of the line
            pos = data.find(b"\n", pos) + 1 or len(data)
            continue
        start = pos
        while pos < len(data) and not data[pos:pos + 1].isspace():
            pos += 1
        if pos == len(data):                            # the header never ended
            raise ValueError(f"{path}: truncated PPM header")
        fields.append(data[start:pos])
    magic, width, height, maxval = fields[0], int(fields[1]), int(fields[2]), int(fields[3])
    if magic != b"P6" or maxval != 255:
        raise ValueError(f"{path}: not an 8-bit binary PPM")
    pos += 1                                            # one whitespace byte ends the header
    return Image(width, height, data[pos:pos + width * height * 3])


def _chunk(kind, payload):
    return (struct.pack(">I", len(payload)) + kind + payload
            + struct.pack(">I", zlib.crc32(kind + payload)))


def write_png(path, image):
    """Writes an 8-bit RGB PNG. Every row uses filter 0 (none): screenshots compress
    well without one, and read_png() takes such rows without decoding them byte by
    byte."""
    stride = image.width * 3
    raw = b"".join(b"\x00" + image.rgb[y * stride:(y + 1) * stride] for y in range(image.height))
    header = struct.pack(">IIBBBBB", image.width, image.height, 8, 2, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(PNG_SIGNATURE + _chunk(b"IHDR", header)
                + _chunk(b"IDAT", zlib.compress(raw, 9)) + _chunk(b"IEND", b""))


def _paeth(a, b, c):
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def read_png(path):
    """Reads an 8-bit RGB or RGBA PNG without interlacing (alpha is dropped). Rows with
    filter 0 are fast; the other filters are decoded too, so a PNG from another tool
    still loads, only more slowly."""
    with open(path, "rb") as f:
        data = f.read()
    if not data.startswith(PNG_SIGNATURE):
        raise ValueError(f"{path}: not a PNG")
    pos = len(PNG_SIGNATURE)
    idat = []
    header = None
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        payload = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", payload)
        elif kind == b"IDAT":
            idat.append(payload)
        elif kind == b"IEND":
            break
    width, height, depth, color, _, _, interlace = header
    if depth != 8 or color not in (2, 6) or interlace:
        raise ValueError(f"{path}: only 8-bit RGB or RGBA PNGs without interlacing are read")
    bpp = 3 if color == 2 else 4
    stride = width * bpp
    raw = zlib.decompress(b"".join(idat))
    rows = []
    prev = bytes(stride)
    for y in range(height):
        start = y * (stride + 1)
        kind = raw[start]
        line = raw[start + 1:start + 1 + stride]
        if kind != 0:
            out = bytearray(line)
            for i in range(stride):
                a = out[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                if kind == 1:
                    out[i] = (out[i] + a) & 0xFF
                elif kind == 2:
                    out[i] = (out[i] + b) & 0xFF
                elif kind == 3:
                    out[i] = (out[i] + (a + b) // 2) & 0xFF
                elif kind == 4:
                    out[i] = (out[i] + _paeth(a, b, c)) & 0xFF
                else:
                    raise ValueError(f"{path}: unknown filter {kind} in row {y}")
            line = bytes(out)
        rows.append(line)
        prev = line
    rgb = b"".join(rows)
    if bpp == 4:
        rgb = b"".join(rgb[i:i + 3] for i in range(0, len(rgb), 4))
    return Image(width, height, rgb)


def masked(image, masks):
    """The pixels of image with every mask filled with black, as bytes."""
    rgb = bytearray(image.rgb)
    stride = image.width * 3
    for m in masks:
        x0, x1 = max(m.x, 0), min(m.x + m.w, image.width)
        if x0 >= x1:
            continue                                    # on a wider screen than this one
        for y in range(max(m.y, 0), min(m.y + m.h, image.height)):
            rgb[y * stride + x0 * 3:y * stride + x1 * 3] = bytes((x1 - x0) * 3)
    return bytes(rgb)


def _part_rows(regions):
    """For each region the row of its first line in a reference, which shows the regions one
    below the other; and the reference's width and height."""
    rows, y = [], 0
    for r in regions:
        rows.append(y)
        y += r.h + PART_GAP
    return rows, max(r.w for r in regions), y - PART_GAP


def parts_size(regions):
    return _part_rows(regions)[1:]


def only_parts(parts, regions):
    """Whether parts, of the size that the regions make, is grey beside and between them. It is
    not if a region was wider when cropped() made it: the rest of it is still there."""
    rows, w, h = _part_rows(regions)
    places = [Rect(0, top, r.w, r.h) for r, top in zip(regions, rows)]
    return masked(parts, places) == masked(Image(w, h, BLANK * (w * h)), places)


def cropped(image, regions):
    """Only the regions of image, one below the other, so that where they are on the screen
    does not matter."""
    rows, w, h = _part_rows(regions)
    rgb = bytearray(BLANK * (w * h))
    for r, top in zip(regions, rows):
        for y in range(r.h):
            src = ((r.y + y) * image.width + r.x) * 3
            dst = (top + y) * w * 3
            rgb[dst:dst + r.w * 3] = image.rgb[src:src + r.w * 3]
    return Image(w, h, rgb)


def pasted(image, parts, regions):
    """image with its regions replaced by those in parts, which cropped() made."""
    rgb = bytearray(image.rgb)
    for r, top in zip(regions, _part_rows(regions)[0]):
        for y in range(r.h):
            src = (top + y) * parts.width * 3
            dst = ((r.y + y) * image.width + r.x) * 3
            rgb[dst:dst + r.w * 3] = parts.rgb[src:src + r.w * 3]
    return Image(image.width, image.height, rgb)


def with_masks(image, masks):
    """image with every mask tinted red, to check that the masks cover the right text."""
    rgb = bytearray(image.rgb)
    for m in masks:
        for y in range(max(m.y, 0), min(m.y + m.h, image.height)):
            for x in range(max(m.x, 0), min(m.x + m.w, image.width)):
                i = (y * image.width + x) * 3
                rgb[i:i + 3] = bytes(((rgb[i] + 255) // 2, rgb[i + 1] // 2, rgb[i + 2] // 2))
    return Image(image.width, image.height, rgb)


def _bounds(pixels):
    xs = [x for x, _ in pixels]
    ys = [y for _, y in pixels]
    return Rect(min(xs), min(ys), max(xs) - min(xs) + 1, max(ys) - min(ys) + 1)


class Difference:
    """Where two screenshots of the same size differ outside the masks: the pixel count, the
    bounding box, and a diff image."""

    def __init__(self, expected, actual, masks):
        self.pixels = []
        exp = masked(expected, masks)
        act = masked(actual, masks)
        stride = expected.width * 3
        for y in range(expected.height):
            row_exp = exp[y * stride:(y + 1) * stride]
            row_act = act[y * stride:(y + 1) * stride]
            if row_exp == row_act:
                continue
            for x in range(expected.width):
                if row_exp[x * 3:x * 3 + 3] != row_act[x * 3:x * 3 + 3]:
                    self.pixels.append((x, y))
        self.expected, self.actual, self.masks = expected, actual, masks

    def __bool__(self):
        return bool(self.pixels)

    def bounding_box(self):
        return _bounds(self.pixels)

    def places(self):
        """The bounding boxes of the changes, those with the most changed pixels first."""
        tiles = {}
        for x, y in self.pixels:
            tiles.setdefault((x // TILE, y // TILE), []).append((x, y))
        places = []
        while tiles:
            tile, pixels = tiles.popitem()
            near = [tile]
            while near:
                tx, ty = near.pop()
                for tile in [(tx + dx, ty + dy) for dx in (-1, 0, 1) for dy in (-1, 0, 1)]:
                    if tile in tiles:
                        pixels += tiles.pop(tile)
                        near.append(tile)
            places.append((len(pixels), _bounds(pixels)))
        return [box for _, box in sorted(places, key=lambda place: place[0], reverse=True)]

    def image(self, regions=()):
        """The expected screenshot at a third of its brightness, masks hatched in blue,
        changed pixels in magenta, a green line around each region, and a yellow frame 2
        pixels outside the bounding box, so that even a single changed pixel is easy to
        find."""
        w, h = self.expected.width, self.expected.height
        rgb = bytearray(self.expected.rgb.translate(bytes(v // 3 for v in range(256))))

        def put(x, y, color):
            if 0 <= x < w and 0 <= y < h:
                rgb[(y * w + x) * 3:(y * w + x) * 3 + 3] = color

        for m in self.masks:
            for y in range(m.y, m.y + m.h):
                for x in range(m.x, m.x + m.w):
                    put(x, y, b"\x30\x60\xff" if (x + y) // 3 % 2 else b"\x10\x20\x60")

        def outline(rect, distance, color):
            x0, y0 = rect.x - distance, rect.y - distance
            x1, y1 = rect.x + rect.w + distance - 1, rect.y + rect.h + distance - 1
            for x in range(x0, x1 + 1):
                put(x, y0, color)
                put(x, y1, color)
            for y in range(y0, y1 + 1):
                put(x0, y, color)
                put(x1, y, color)

        for r in regions:
            outline(r, 1, b"\x00\xc0\x00")
        outline(self.bounding_box(), 3, b"\xff\xff\x00")
        for x, y in self.pixels:
            put(x, y, b"\xff\x00\xff")
        return Image(w, h, rgb)
