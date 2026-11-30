#!/usr/bin/env python3
"""Generate GD6 Flasher Windows desktop icons (icon.png & multi-size icon.ico).

Matches the visual identity of tools/flasher/index.html (.brand .mark):
dark emerald-slate rounded square with bright #00e5a0 accent bolt/glow.
"""
from __future__ import annotations

import math
from pathlib import Path
from PIL import Image, ImageDraw, ImageFilter

ASSETS_DIR = Path(__file__).resolve().parent.parent / "assets"
SIZE = 512


def render_icon(size: int = SIZE) -> Image.Image:
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    margin = int(size * 0.06)
    radius = int(size * 0.22)

    # Diagonal gradient rounded square (#10221d -> #1c2f2a)
    grad = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    gpx = grad.load()
    for y in range(size):
        for x in range(size):
            t = min(1.0, max(0.0, (x * 0.55 + y * 0.45) / size))
            r = int(16 + (30 - 16) * t)
            g = int(34 + (50 - 34) * t)
            b = int(29 + (44 - 29) * t)
            gpx[x, y] = (r, g, b, 255)

    mask = Image.new("L", (size, size), 0)
    mdraw = ImageDraw.Draw(mask)
    mdraw.rounded_rectangle(
        [margin, margin, size - margin, size - margin],
        radius=radius,
        fill=255,
    )
    img.paste(grad, (0, 0), mask)

    # Subtle outer emerald rim
    rim = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    rdraw = ImageDraw.Draw(rim)
    rdraw.rounded_rectangle(
        [margin + 3, margin + 3, size - margin - 3, size - margin - 3],
        radius=max(1, radius - 3),
        outline=(0, 229, 160, 65),
        width=max(2, size // 85),
    )
    img = Image.alpha_composite(img, rim)

    # Soft radial emerald glow in center
    glow = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    gdraw = ImageDraw.Draw(glow)
    cx, cy = size // 2, size // 2
    gr = int(size * 0.30)
    gdraw.ellipse([cx - gr, cy - gr, cx + gr, cy + gr], fill=(0, 229, 160, 95))
    glow = glow.filter(ImageFilter.GaussianBlur(radius=size * 0.085))
    img = Image.alpha_composite(img, glow)

    # Crisp flash bolt polygon (#00e5a0 with inner highlight)
    bolt_pts = [
        (0.55, 0.19),
        (0.27, 0.54),
        (0.47, 0.54),
        (0.43, 0.81),
        (0.73, 0.44),
        (0.53, 0.44),
    ]
    scaled = [(int(px * size), int(py * size)) for px, py in bolt_pts]

    bolt_glow = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    bgdraw = ImageDraw.Draw(bolt_glow)
    bgdraw.polygon(scaled, fill=(0, 229, 160, 150))
    bolt_glow = bolt_glow.filter(ImageFilter.GaussianBlur(radius=size * 0.025))
    img = Image.alpha_composite(img, bolt_glow)

    bdraw = ImageDraw.Draw(img)
    bdraw.polygon(scaled, fill=(0, 229, 160, 255))

    # Small status dot in bottom-right corner
    dr = int(size * 0.045)
    dx, dy = int(size * 0.77), int(size * 0.77)
    bdraw.ellipse([dx - dr, dy - dr, dx + dr, dy + dr], fill=(0, 229, 160, 220))

    return img


def main() -> None:
    ASSETS_DIR.mkdir(parents=True, exist_ok=True)
    master = render_icon(SIZE)

    png_path = ASSETS_DIR / "icon.png"
    master.resize((256, 256), Image.Resampling.LANCZOS).save(png_path, format="PNG")

    ico_path = ASSETS_DIR / "icon.ico"
    ico_sizes = [(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)]
    master.save(ico_path, format="ICO", sizes=ico_sizes)
    print(f"Generated {png_path} and {ico_path}")


if __name__ == "__main__":
    main()
