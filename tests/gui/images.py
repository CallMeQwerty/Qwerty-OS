"""Screenshots as 24-bit RGB pixels: QEMU's PPM screendumps in, PNG files in and out,
masks, and the comparison with its diff image. Standard library only, so the GUI tests
need nothing beyond Python 3."""

import struct
import zlib

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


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

    def __repr__(self):
        return f"x {self.x}-{self.x + self.w - 1}, y {self.y}-{self.y + self.h - 1}"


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
        for y in range(max(m.y, 0), min(m.y + m.h, image.height)):
            rgb[y * stride + x0 * 3:y * stride + x1 * 3] = bytes((x1 - x0) * 3)
    return bytes(rgb)


def with_masks(image, masks):
    """image with every mask tinted red, to check that the masks cover the right text."""
    rgb = bytearray(image.rgb)
    for m in masks:
        for y in range(max(m.y, 0), min(m.y + m.h, image.height)):
            for x in range(max(m.x, 0), min(m.x + m.w, image.width)):
                i = (y * image.width + x) * 3
                rgb[i:i + 3] = bytes(((rgb[i] + 255) // 2, rgb[i + 1] // 2, rgb[i + 2] // 2))
    return Image(image.width, image.height, rgb)


class Difference:
    """Where two screenshots differ outside the masks: the pixel count, the bounding
    box, and a diff image."""

    def __init__(self, expected, actual, masks):
        self.size_differs = (expected.width, expected.height) != (actual.width, actual.height)
        self.pixels = []
        if self.size_differs:
            return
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
        return self.size_differs or bool(self.pixels)

    def bounding_box(self):
        xs = [x for x, _ in self.pixels]
        ys = [y for _, y in self.pixels]
        return Rect(min(xs), min(ys), max(xs) - min(xs) + 1, max(ys) - min(ys) + 1)

    def image(self):
        """The expected screenshot at a third of its brightness, masks hatched in blue,
        changed pixels in magenta, and a yellow frame 2 pixels outside the bounding box, so
        that even a single changed pixel is easy to find."""
        w, h = self.expected.width, self.expected.height
        rgb = bytearray(self.expected.rgb.translate(bytes(v // 3 for v in range(256))))

        def put(x, y, color):
            if 0 <= x < w and 0 <= y < h:
                rgb[(y * w + x) * 3:(y * w + x) * 3 + 3] = color

        for m in self.masks:
            for y in range(m.y, m.y + m.h):
                for x in range(m.x, m.x + m.w):
                    put(x, y, b"\x30\x60\xff" if (x + y) // 3 % 2 else b"\x10\x20\x60")
        box = self.bounding_box()
        x0, y0, x1, y1 = box.x - 3, box.y - 3, box.x + box.w + 2, box.y + box.h + 2
        for x in range(x0, x1 + 1):
            put(x, y0, b"\xff\xff\x00")
            put(x, y1, b"\xff\xff\x00")
        for y in range(y0, y1 + 1):
            put(x0, y, b"\xff\xff\x00")
            put(x1, y, b"\xff\xff\x00")
        for x, y in self.pixels:
            put(x, y, b"\xff\x00\xff")
        return Image(w, h, rgb)
