#!/usr/bin/env python3
"""Draws the images in textures/. Needs numpy and Pillow. All of them repeat without a seam."""
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFont

OUT = Path(__file__).resolve().parent / "textures"
N = 512
rng = np.random.default_rng(7)
y, x = np.mgrid[0:N, 0:N] / N


def save(name, *channels):
    data = np.stack(np.broadcast_arrays(*channels), -1) if len(channels) > 1 else channels[0]
    Image.fromarray((np.clip(data, 0, 1) * 255 + 0.5).astype(np.uint8)).save(OUT / name, optimize=True)


def value_noise(cells):
    """Smooth random blobs that repeat, 0 to 1."""
    grid = rng.random((cells, cells))
    u, v = x * cells, y * cells
    i, j = np.floor(u).astype(int), np.floor(v).astype(int)
    f, g = u - i, v - j
    f, g = f * f * (3 - 2 * f), g * g * (3 - 2 * g)
    at = lambda a, b: grid[b % cells, a % cells]
    return (at(i, j) * (1 - f) + at(i + 1, j) * f) * (1 - g) + (at(i, j + 1) * (1 - f) + at(i + 1, j + 1) * f) * g


def layered(cells, octaves=5):
    total = sum(value_noise(cells * 2**k) * 0.5**k for k in range(octaves))
    return total / sum(0.5**k for k in range(octaves))


def smooth(low, high, v):
    t = np.clip((v - low) / (high - low), 0, 1)
    return t * t * (3 - 2 * t)


def normals(height, strength):
    dx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) * strength
    dy = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) * strength
    n = np.stack([-dx, dy, np.ones_like(dx)], -1)  # green points up, as OpenGL and Godot have it
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    return n * 0.5 + 0.5


def mix(a, b, t):
    return np.array(a) * (1 - t[..., None]) + np.array(b) * t[..., None]


def main():
    OUT.mkdir(exist_ok=True)
    # A grid with letters, to see which way an image lies.
    image = Image.new("RGB", (N, N))
    draw = ImageDraw.Draw(image)
    font = ImageFont.load_default(52)
    for row in range(4):
        for column in range(4):
            box = (column * 128, row * 128, column * 128 + 127, row * 128 + 127)
            draw.rectangle(box, fill=(60 + column * 55, 70 + row * 45, 190 - column * 25) if (row + column) % 2 else (235, 235, 230))
            draw.text((box[0] + 64, box[1] + 64), "ABCD"[column] + str(row + 1), font=font, anchor="mm", fill=(20, 25, 40))
    image.save(OUT / "grid.png", optimize=True)

    # Bricks: 4 columns, 8 rows, every second row shifted by half a brick.
    row = np.floor(y * 8)
    u, v = x * 4 + 0.5 * (row % 2), y * 8
    brick = (np.floor(u) % 4) + row * 4
    fu, fv = u % 1, v % 1
    edge = np.minimum(np.minimum(fu, 1 - fu) * 2, np.minimum(fv, 1 - fv))
    rough = layered(8)
    fine = layered(32, 4)
    face = smooth(0.05, 0.14, edge + (fine - 0.5) * 0.05)
    tone = rng.random(32)[brick.astype(int)]
    height = face * (0.75 + 0.15 * tone + 0.12 * (rough - 0.5)) + (1 - face) * 0.3 * fine
    color = mix((0.62, 0.60, 0.56), (0.55, 0.22, 0.15), face) * (1 + 0.45 * (tone - 0.5) * face)[..., None] * (0.72 + 0.56 * fine)[..., None]
    save("bricks.png", color)
    save("bricks_normal.png", normals(height, 5.0))
    save("bricks_height.png", height)
    save("bricks_rough.png", 0.95 - 0.35 * face * (0.5 + rough * 0.6))

    # Ground covers.
    blades = layered(48, 3)
    save("grass.png", mix((0.10, 0.20, 0.05), (0.36, 0.50, 0.16), smooth(0.25, 0.75, 0.6 * blades + 0.4 * layered(6))))
    crack = np.abs(layered(5, 6) - 0.5) * 2
    save("rock.png", mix((0.20, 0.19, 0.19), (0.52, 0.50, 0.47), smooth(0.0, 0.35, crack) * (0.55 + 0.45 * layered(16))))
    ripple = 0.5 + 0.5 * np.sin((y * 14 + 0.6 * layered(4, 3)) * 2 * np.pi)
    save("sand.png", mix((0.62, 0.47, 0.28), (0.86, 0.73, 0.50), 0.6 * ripple + 0.4 * layered(64, 2)))

    # A leaf that is transparent around the edge.
    px, py = x * 2 - 1, y * 2 - 1
    half = 0.62 * np.clip(1 - ((py + 0.08) / 0.86) ** 2, 0, 1) ** 0.8 * (0.86 - 0.35 * py)
    half = half * (1 + 0.05 * np.abs(np.sin(py * 26)))
    inside = smooth(0.0, 0.02, half - np.abs(px))
    vein = smooth(0.018, 0.0, np.abs(px)) + 0.7 * smooth(0.09, 0.0, np.abs(np.sin((py + np.abs(px) * 0.75) * 13))) * (np.abs(px) > 0.01)
    stem = (np.abs(px) < 0.022) & (py > 0.6) & (py < 0.97)
    leaf = mix((0.16, 0.38, 0.08), (0.50, 0.68, 0.25), np.clip(vein * 0.8 + 0.35 * layered(8), 0, 1))
    save("leaf.png", leaf[..., 0], leaf[..., 1], leaf[..., 2], np.maximum(inside, stem))

    # Noise, different in each channel.
    save("noise.png", layered(4), layered(8), layered(16))

    # A picture of a lit ball, for matcaps.
    r2 = px**2 + py**2
    nz = np.sqrt(np.clip(1 - r2, 0, 1))
    key = np.clip(-0.45 * px - 0.6 * py + 0.66 * nz, 0, 1)
    base = mix((0.10, 0.07, 0.13), (0.85, 0.42, 0.22), key) + (np.clip(key, 0, 1) ** 24)[..., None] * 0.7
    base += (smooth(0.55, 1.0, np.sqrt(r2)) * np.clip(0.7 * px + 0.5 * py, 0, 1))[..., None] * np.array((0.25, 0.45, 0.9))
    save("matcap.png", base)

    # A puff of fire in 4 by 4 frames.
    sheet = np.zeros((N, N, 4))
    size = N // 4
    fy, fx = np.mgrid[0:size, 0:size] / size * 2 - 1
    blobs = layered(8, 4)
    for frame in range(16):
        t = frame / 15
        n = np.roll(blobs, (frame * 9, frame * 4), (0, 1))[:size, :size]
        radius = 0.25 + 0.6 * t**0.5
        body = smooth(0.0, 0.35, radius - np.hypot(fx, fy) + (n - 0.5) * 0.8) * (1 - smooth(0.55, 1.0, np.full_like(n, t)) * smooth(0.2, 0.7, n + t * 0.5))
        body = body * (1 - smooth(0.85, 0.99, np.hypot(fx, fy)))
        heat = np.clip(1.3 - 1.5 * t + (n - 0.5) * 1.2 - 0.5 * np.hypot(fx, fy), 0, 1)
        tint = np.stack([0.15 + 0.85 * smooth(0, 0.4, heat), 0.13 + 0.75 * smooth(0.25, 0.8, heat), 0.12 + 0.6 * smooth(0.65, 1.0, heat)], -1)
        r, c = divmod(frame, 4)
        sheet[r * size:(r + 1) * size, c * size:(c + 1) * size] = np.dstack([tint, body])
    save("puff.png", sheet)


main()
