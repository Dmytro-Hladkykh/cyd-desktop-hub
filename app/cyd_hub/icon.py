import sys

from PIL import Image, ImageDraw

STATUS_COLORS = {
    "connected": (166, 227, 161),
    "searching": (249, 226, 175),
    "offline": (243, 139, 168),
    "unpaired": (108, 112, 134),
}


def make_icon(size=64, status=None):
    s = size * 4
    img = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    grad = Image.new("RGBA", (s, s))
    top, bottom = (203, 166, 247), (137, 180, 250)
    for y in range(s):
        k = y / (s - 1)
        grad.paste(tuple(int(top[i] + (bottom[i] - top[i]) * k) for i in range(3)) + (255,), (0, y, s, y + 1))
    mask = Image.new("L", (s, s), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, s - 1, s - 1), radius=s // 4, fill=255)
    img.paste(grad, (0, 0), mask)
    d = ImageDraw.Draw(img)
    m = s // 5
    d.rounded_rectangle((m, m + s // 20, s - m, s - m - s // 10), radius=s // 14, fill=(17, 17, 27, 255))
    d.rounded_rectangle((m + s // 14, m + s // 8, s // 2, m + s // 8 + s // 14), radius=s // 40, fill=(249, 226, 175, 255))
    d.rounded_rectangle((m + s // 14, s // 2 - s // 40, s - m - s // 14, s // 2 + s // 40), radius=s // 60, fill=(166, 227, 161, 255))
    d.rectangle((s // 2 - s // 16, s - m - s // 10, s // 2 + s // 16, s - m + s // 20), fill=(17, 17, 27, 255))
    if status in STATUS_COLORS:
        r = s // 5
        d.ellipse((s - r * 2 - 2, s - r * 2 - 2, s - 2, s - 2), fill=STATUS_COLORS[status] + (255,),
                  outline=(17, 17, 27, 255), width=s // 32)
    return img.resize((size, size), Image.LANCZOS)


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "icon.ico"
    make_icon(256).save(out, sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
