#!/usr/bin/env python3
"""生成 Gsync 应用图标：macOS .icns、Android mipmap、预览 PNG。

风格参考千问：紫蓝渐变圆角底 + 白色极简图形；图形为游戏手柄。
运行：python3 scripts/make-icon.py
"""
import os
import shutil
import subprocess

from PIL import Image, ImageChops, ImageDraw, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "assets", "icon")
RES = os.path.join(ROOT, "android", "app", "src", "main", "res")
BASE = 1024
SS = 4  # 超采样倍数，保证小尺寸抗锯齿

TOP = (124, 94, 255)
BOTTOM = (64, 86, 250)
WHITE = (255, 255, 255, 255)


def gradient(size):
    """对角紫蓝渐变，左上叠一层柔和白光。"""
    n = 256
    g = Image.new("RGB", (n, n))
    px = g.load()
    for y in range(n):
        for x in range(n):
            t = min(1.0, (x / n) * 0.5 + (y / n) * 0.5)
            px[x, y] = tuple(round(TOP[i] + (BOTTOM[i] - TOP[i]) * t) for i in range(3))

    glow = Image.new("L", (n, n), 0)
    ImageDraw.Draw(glow).ellipse(
        [-n * 0.4, -n * 0.5, n * 0.7, n * 0.5], fill=42
    )
    glow = glow.filter(ImageFilter.GaussianBlur(n * 0.12))
    g = Image.composite(Image.new("RGB", (n, n), (255, 255, 255)), g, glow)
    return g.resize((size, size), Image.BICUBIC)


def rounded_bg(size):
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    mask = Image.new("L", (size, size), 0)
    ImageDraw.Draw(mask).rounded_rectangle(
        [0, 0, size - 1, size - 1], radius=round(size * 0.2237), fill=255
    )
    img.paste(gradient(size), (0, 0), mask)
    return img


def _controller(size):
    """白色手柄：胶囊机身 + 两个握把，按键位用镂空表现。"""
    k = size / BASE
    mask = Image.new("L", (size, size), 0)
    d = ImageDraw.Draw(mask)

    d.rounded_rectangle(
        [235 * k, 300 * k, 789 * k, 640 * k], radius=round(155 * k), fill=255
    )
    # 两个向外倾斜的握把
    for angle, cx, box in (
        (-14, 310, [155, 410, 465, 745]),
        (14, 714, [559, 410, 869, 745]),
    ):
        layer = Image.new("L", (size, size), 0)
        ImageDraw.Draw(layer).rounded_rectangle(
            [box[0] * k, box[1] * k, box[2] * k, box[3] * k],
            radius=round(160 * k), fill=255,
        )
        layer = layer.rotate(angle, resample=Image.BICUBIC, center=(cx * k, 590 * k))
        mask = ImageChops.lighter(mask, layer)

    cuts = Image.new("L", (size, size), 0)
    cd = ImageDraw.Draw(cuts)

    # 左侧十字键
    cx, cy, arm, w, r = 395, 470, 80, 58, 16
    cd.rounded_rectangle(
        [(cx - w / 2) * k, (cy - arm) * k, (cx + w / 2) * k, (cy + arm) * k],
        radius=round(r * k), fill=255,
    )
    cd.rounded_rectangle(
        [(cx - arm) * k, (cy - w / 2) * k, (cx + arm) * k, (cy + w / 2) * k],
        radius=round(r * k), fill=255,
    )

    # 右侧四颗按键
    for dx, dy in ((-60, 0), (60, 0), (0, -60), (0, 60)):
        bx, by, br = 645 + dx, 470 + dy, 27
        cd.ellipse(
            [(bx - br) * k, (by - br) * k, (bx + br) * k, (by + br) * k], fill=255
        )

    mask = ImageChops.subtract(mask, cuts)
    glyph = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    glyph.paste(Image.new("RGBA", (size, size), WHITE), (0, 0), mask)
    return glyph


def draw_glyph(size):
    """手柄（原尺寸、整体上移）+ 下方逆时针旋转 45° 的文档。"""
    k = size / BASE
    out = Image.new("RGBA", (size, size), (0, 0, 0, 0))

    ctrl = _controller(size)
    out.paste(ctrl, (0, round(-177 * k)), ctrl)

    doc = _document(size).rotate(
        45, resample=Image.BICUBIC, center=(512 * k, 745 * k)
    )
    out.alpha_composite(doc)
    return out


def _document(size):
    """白色文档：三条镂空文字线（未旋转，居中于 512,745）。"""
    k = size / BASE
    mask = Image.new("L", (size, size), 0)
    d = ImageDraw.Draw(mask)
    d.rounded_rectangle(
        [352 * k, 655 * k, 672 * k, 835 * k], radius=round(24 * k), fill=255
    )

    cuts = Image.new("L", (size, size), 0)
    cd = ImageDraw.Draw(cuts)
    for y, x1 in ((696, 642), (732, 592), (768, 542)):
        cd.rounded_rectangle(
            [382 * k, y * k, x1 * k, (y + 22) * k], radius=round(11 * k), fill=255
        )

    mask = ImageChops.subtract(mask, cuts)
    glyph = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    glyph.paste(Image.new("RGBA", (size, size), WHITE), (0, 0), mask)
    return glyph


def icon_master():
    size = BASE * SS
    img = rounded_bg(size)
    img.alpha_composite(draw_glyph(size))
    return img.resize((BASE, BASE), Image.LANCZOS)


def write_icns(master):
    iconset = os.path.join(OUT, "AppIcon.iconset")
    shutil.rmtree(iconset, ignore_errors=True)
    os.makedirs(iconset, exist_ok=True)
    plan = [
        ("icon_16x16.png", 16), ("icon_16x16@2x.png", 32),
        ("icon_32x32.png", 32), ("icon_32x32@2x.png", 64),
        ("icon_128x128.png", 128), ("icon_128x128@2x.png", 256),
        ("icon_256x256.png", 256), ("icon_256x256@2x.png", 512),
        ("icon_512x512.png", 512), ("icon_512x512@2x.png", 1024),
    ]
    for name, px in plan:
        master.resize((px, px), Image.LANCZOS).save(os.path.join(iconset, name))
    subprocess.run(
        ["iconutil", "-c", "icns", iconset, "-o", os.path.join(OUT, "Gsync.icns")],
        check=True,
    )
    shutil.rmtree(iconset)


def write_android(master):
    legacy = [(48, "mipmap-mdpi"), (72, "mipmap-hdpi"), (96, "mipmap-xhdpi"),
              (144, "mipmap-xxhdpi"), (192, "mipmap-xxxhdpi")]
    for px, d in legacy:
        p = os.path.join(RES, d)
        os.makedirs(p, exist_ok=True)
        master.resize((px, px), Image.LANCZOS).save(os.path.join(p, "ic_launcher.png"))

    # 自适应图标前景：手柄缩到安全区内
    big = draw_glyph(BASE * SS)
    for px, d in [(108, "mipmap-mdpi"), (162, "mipmap-hdpi"), (216, "mipmap-xhdpi"),
                  (324, "mipmap-xxhdpi"), (432, "mipmap-xxxhdpi")]:
        fg = Image.new("RGBA", (px, px), (0, 0, 0, 0))
        inner = round(px * 0.62)
        g = big.resize((inner, inner), Image.LANCZOS)
        off = (px - inner) // 2
        fg.alpha_composite(g, (off, off))
        fg.save(os.path.join(RES, d, "ic_launcher_fg.png"))

    anydpi = os.path.join(RES, "mipmap-anydpi-v26")
    os.makedirs(anydpi, exist_ok=True)
    xml = """<?xml version="1.0" encoding="utf-8"?>
<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">
    <background android:drawable="@color/ic_launcher_bg" />
    <foreground android:drawable="@mipmap/ic_launcher_fg" />
</adaptive-icon>
"""
    for name in ("ic_launcher.xml", "ic_launcher_round.xml"):
        with open(os.path.join(anydpi, name), "w") as f:
            f.write(xml)

    colors = os.path.join(RES, "values", "colors.xml")
    if os.path.exists(colors):
        text = open(colors).read()
        if "ic_launcher_bg" in text:
            import re
            text = re.sub(
                r'<color name="ic_launcher_bg">[^<]+</color>',
                '<color name="ic_launcher_bg">#5C6CFF</color>',
                text,
            )
            open(colors, "w").write(text)
        else:
            text = text.replace("</resources>", '    <color name="ic_launcher_bg">#5C6CFF</color>\n</resources>')
            open(colors, "w").write(text)
    else:
        with open(colors, "w") as f:
            f.write('<?xml version="1.0" encoding="utf-8"?>\n<resources>\n'
                    '    <color name="ic_launcher_bg">#5C6CFF</color>\n</resources>\n')


def main():
    os.makedirs(OUT, exist_ok=True)
    master = icon_master()
    master.save(os.path.join(OUT, "Gsync-1024.png"))
    master.save(
        os.path.join(OUT, "Gsync.ico"),
        sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)],
    )
    write_icns(master)
    write_android(master)
    print("已生成：assets/icon/Gsync-1024.png, Gsync.icns, Gsync.ico")
    print("已生成：android mipmap（legacy + adaptive）")


if __name__ == "__main__":
    main()
