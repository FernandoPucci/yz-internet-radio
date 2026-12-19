#!/usr/bin/env python3
"""Generate the RGB565 assets used by the isolated TFT validation firmware."""

from __future__ import annotations

import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont


WIDTH = 320
HEIGHT = 240
BACKGROUND = (4, 16, 29)
FOREGROUND = (244, 248, 252)
ACCENT = (0, 217, 255)
MUTED = (156, 187, 208)


def font_path(pattern: str, style: str | None = None) -> Path:
    query = pattern if style is None else f"{pattern}:style={style}"
    result = subprocess.run(
        ["fc-match", query, "-f", "%{file}"],
        check=True,
        capture_output=True,
        text=True,
    )
    path = Path(result.stdout.strip())
    if not path.exists():
        raise RuntimeError(f"font not found for {query!r}: {path}")
    return path


def load_font(path: Path, size: int) -> ImageFont.FreeTypeFont:
    return ImageFont.truetype(str(path), size=size)


def rgb565_bytes(image: Image.Image) -> bytes:
    rgb = image.convert("RGB")
    output = bytearray(WIDTH * HEIGHT * 2)
    index = 0
    for red, green, blue in rgb.getdata():
        value = ((red >> 3) << 11) | ((green >> 2) << 5) | (blue >> 3)
        output[index] = value & 0xFF
        output[index + 1] = value >> 8
        index += 2
    return bytes(output)


def write_rgb565(image: Image.Image, output: Path) -> None:
    if image.size != (WIDTH, HEIGHT):
        raise ValueError(f"expected {(WIDTH, HEIGHT)}, got {image.size}")
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(rgb565_bytes(image))


def render_splash(svg: Path, output: Path) -> None:
    rsvg = shutil.which("rsvg-convert")
    if rsvg is None:
        raise RuntimeError("rsvg-convert is required to rasterize the splash SVG")

    with tempfile.TemporaryDirectory() as temporary:
        rendered = Path(temporary) / "splash.png"
        subprocess.run(
            [rsvg, "-w", "320", "-h", "180", "-o", str(rendered), str(svg)],
            check=True,
        )
        artwork = Image.open(rendered).convert("RGBA")
        canvas = Image.new("RGB", (WIDTH, HEIGHT), BACKGROUND)
        canvas.paste(artwork, (0, 30), artwork)
        write_rgb565(canvas, output)


def font_gallery(output_dir: Path) -> None:
    dejavu_sans = font_path("DejaVu Sans", "Book")
    dejavu_sans_bold = font_path("DejaVu Sans", "Bold")
    liberation_sans = font_path("Liberation Sans", "Regular")
    liberation_sans_bold = font_path("Liberation Sans", "Bold")
    liberation_sans_bold_italic = font_path("Liberation Sans", "Bold Italic")

    examples = [
        ("01 NORMAL — Liberation Sans 16", liberation_sans, 16),
        ("02 BOLD — Liberation Sans 20", liberation_sans_bold, 20),
        ("03 BOLD ITALIC — Liberation Sans 18", liberation_sans_bold_italic, 18),
        ("04 HEADER — DejaVu Sans Bold 14", dejavu_sans_bold, 14),
    ]

    sample = "Aa Áã Çç 0123"
    image = Image.new("RGB", (WIDTH, HEIGHT), BACKGROUND)
    draw = ImageDraw.Draw(image)
    title_font = load_font(dejavu_sans_bold, 14)
    label_font = load_font(liberation_sans, 8)
    draw.text((8, 4), "FONT GALLERY", font=title_font, fill=ACCENT)
    draw.line((8, 23, WIDTH - 8, 23), fill=(39, 114, 154), width=1)

    for row, (label, path, size) in enumerate(examples):
        top = 28 + row * 52
        draw.text((8, top), label, font=label_font, fill=MUTED)
        draw.text((8, top + 14), sample, font=load_font(path, size), fill=FOREGROUND)

    write_rgb565(image, output_dir / "font_gallery.bin")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--svg", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()

    render_splash(args.svg, args.output_dir / "boot_splash_rgb565.bin")
    font_gallery(args.output_dir)


if __name__ == "__main__":
    main()
