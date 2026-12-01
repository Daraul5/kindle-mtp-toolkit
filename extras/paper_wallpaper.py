#!/usr/bin/env python3
"""Genera un fondo de "papel sutil" para lectores de tinta electrónica.

Textura muy suave, en escala de grises y con el tamaño exacto de la pantalla,
pensada para no distraer ni ensuciar el texto.

    python3 extras/paper_wallpaper.py -o paper-sutil.png
    python3 extras/paper_wallpaper.py -W 1072 -H 1448 --seed 7 -o fondo.png

Requiere Pillow:  pip install pillow
"""
from __future__ import annotations

import argparse
import random

from PIL import Image, ImageFilter


def make_paper(width: int, height: int, seed: int, base: int = 248,
               amplitude: float = 3.0) -> Image.Image:
    """Devuelve una imagen L (8 bits) con ruido de baja y alta frecuencia."""
    rng = random.Random(seed)

    # 1) Manchas de baja frecuencia: ruido pequeño ampliado con bicúbica.
    small_w, small_h = max(2, width // 8), max(2, height // 8)
    low = Image.new("L", (small_w, small_h))
    low.putdata([rng.randint(0, 255) for _ in range(small_w * small_h)])
    low = low.resize((width, height), Image.BICUBIC)
    low = low.filter(ImageFilter.GaussianBlur(radius=max(1.0, width / 300)))

    # 2) Grano fino.
    fine = Image.new("L", (width, height))
    fine.putdata([rng.randint(0, 255) for _ in range(width * height)])
    fine = fine.filter(ImageFilter.GaussianBlur(radius=0.6))

    low_px, fine_px = low.load(), fine.load()
    out = Image.new("L", (width, height))
    out_px = out.load()

    for y in range(height):
        for x in range(width):
            v = (base
                 + (low_px[x, y] - 128) / 128.0 * amplitude
                 + (fine_px[x, y] - 128) / 128.0 * (amplitude / 2.0))
            out_px[x, y] = max(0, min(255, int(round(v))))
    return out


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("-W", "--width", type=int, default=1072)
    ap.add_argument("-H", "--height", type=int, default=1448)
    ap.add_argument("-s", "--seed", type=int, default=1)
    ap.add_argument("-b", "--base", type=int, default=248,
                    help="nivel medio de gris (0-255); 248 es papel claro")
    ap.add_argument("-a", "--amplitude", type=float, default=3.0,
                    help="intensidad de la textura; súbelo para más grano")
    ap.add_argument("-o", "--output", default="paper-sutil.png")
    a = ap.parse_args()

    img = make_paper(a.width, a.height, a.seed, a.base, a.amplitude)
    img.save(a.output, optimize=True)
    print(f"{a.output}: {a.width}x{a.height}, {img.getextrema()}")


if __name__ == "__main__":
    main()
