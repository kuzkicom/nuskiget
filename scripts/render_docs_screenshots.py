#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Render framed desktop documentation screenshots for NuskiGet.

Captures raw offscreen UI frames from `nuskiget --capture-screenshots` (or reads
existing raw PNGs via `--raw-dir`), adds theme-matched 38px native desktop
title bars with supersampled vector window controls, 10px rounded corners, crisp
outer border rims, and soft multi-layer drop shadows on transparent RGBA
canvases, and writes the full 13-image README gallery to `docs/screenshots/`.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from functools import lru_cache
import math
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
from typing import Sequence

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_ICON_PATH = REPO_ROOT / "assets" / "icons" / "nuskiget_icon.png"
DEFAULT_OUT_DIR = REPO_ROOT / "docs" / "screenshots"

TITLEBAR_HEIGHT = 38
CORNER_RADIUS = 10
DROP_ZONE_CORNER_RADIUS = 12
SUPERSAMPLE = 4

FRAME_PAD_X = 24
FRAME_PAD_TOP = 18
FRAME_PAD_BOTTOM = 32

MOSAIC_TARGET_WIDTH = 1600
MOSAIC_GAP_X = 8
MOSAIC_GAP_Y = 4

HOST_ENV_STRIP = (
    "DISPLAY",
    "WAYLAND_DISPLAY",
    "WAYLAND_SOCKET",
    "XAUTHORITY",
    "DBUS_SESSION_BUS_ADDRESS",
    "DBUS_SESSION_BUS_PID",
    "DBUS_SESSION_BUS_WINDOWID",
    "SESSION_MANAGER",
    "KDE_FULL_SESSION",
    "KDE_SESSION_UID",
    "KDE_SESSION_VERSION",
    "XDG_SESSION_ID",
    "XDG_SEAT",
    "XDG_VTNR",
)


@dataclass(frozen=True)
class WindowChromePalette:
    """Theme-matched window chrome colors for native title bars and framing."""

    name: str
    is_dark: bool
    titlebar_top: tuple[int, int, int]
    titlebar_bottom: tuple[int, int, int]
    title_text: tuple[int, int, int]
    hairline: tuple[int, int, int]
    outer_border: tuple[int, int, int, int]
    top_sheen: tuple[int, int, int, int]
    ctrl_bg: tuple[int, int, int, int]
    ctrl_border: tuple[int, int, int, int]
    ctrl_fg: tuple[int, int, int, int]
    close_bg: tuple[int, int, int, int]
    close_border: tuple[int, int, int, int]
    close_fg: tuple[int, int, int, int]
    badge_bg: tuple[int, int, int, int]
    badge_border: tuple[int, int, int, int]
    badge_dot: tuple[int, int, int, int]
    badge_text: tuple[int, int, int, int]
    menubar_ref: tuple[int, int, int]
    window_ref: tuple[int, int, int]


THEMES: dict[str, WindowChromePalette] = {
    "midnight": WindowChromePalette(
        name="Midnight",
        is_dark=True,
        titlebar_top=(18, 26, 43),          # subtle top sheen above #0D1320
        titlebar_bottom=(13, 19, 32),       # #0D1320
        title_text=(235, 241, 252),         # crisp #EBF1FC
        hairline=(39, 53, 79),              # harmonizes with #202C43 menu bar
        outer_border=(56, 74, 108, 235),    # crisp slate-blue rim on dark & light pages
        top_sheen=(255, 255, 255, 26),
        ctrl_bg=(255, 255, 255, 16),
        ctrl_border=(255, 255, 255, 22),
        ctrl_fg=(204, 217, 236, 255),
        close_bg=(224, 78, 90, 44),
        close_border=(244, 114, 124, 62),
        close_fg=(249, 218, 222, 255),
        badge_bg=(20, 28, 46, 242),
        badge_border=(56, 74, 108, 235),
        badge_dot=(140, 184, 255, 255),
        badge_text=(235, 241, 252, 255),
        menubar_ref=(32, 44, 67),           # #202C43
        window_ref=(17, 24, 39),            # #111827
    ),
    "nord": WindowChromePalette(
        name="Nord",
        is_dark=True,
        titlebar_top=(41, 47, 59),          # subtle lift above #242933
        titlebar_bottom=(36, 41, 51),       # #242933
        title_text=(236, 239, 244),         # Nord Snow Storm #ECEFF4
        hairline=(62, 71, 89),              # harmonizes with #3B4252 menu bar
        outer_border=(76, 86, 106, 238),    # Nord Polar Night #4C566A
        top_sheen=(236, 239, 244, 24),
        ctrl_bg=(236, 239, 244, 16),
        ctrl_border=(236, 239, 244, 22),
        ctrl_fg=(220, 226, 237, 255),
        close_bg=(191, 97, 106, 52),        # Nord Aurora Red #BF616A
        close_border=(214, 122, 131, 68),
        close_fg=(246, 224, 228, 255),
        badge_bg=(41, 47, 59, 242),
        badge_border=(76, 86, 106, 238),
        badge_dot=(136, 192, 208, 255),
        badge_text=(236, 239, 244, 255),
        menubar_ref=(59, 66, 82),           # #3B4252
        window_ref=(46, 52, 64),            # #2E3440
    ),
    "solarized_dark": WindowChromePalette(
        name="Solarized Dark",
        is_dark=True,
        titlebar_top=(4, 39, 49),           # subtle lift above #00212A
        titlebar_bottom=(0, 33, 42),        # #00212A
        title_text=(238, 232, 213),         # Solarized Base2 #EEE8D5
        hairline=(23, 75, 88),              # harmonizes with #124551 menu bar
        outer_border=(32, 92, 107, 235),    # crisp teal-slate rim
        top_sheen=(238, 232, 213, 22),
        ctrl_bg=(238, 232, 213, 15),
        ctrl_border=(238, 232, 213, 22),
        ctrl_fg=(210, 207, 192, 255),
        close_bg=(220, 50, 47, 50),         # Solarized Red #DC322F
        close_border=(236, 92, 88, 66),
        close_fg=(250, 222, 218, 255),
        badge_bg=(4, 39, 49, 242),
        badge_border=(32, 92, 107, 235),
        badge_dot=(42, 161, 152, 255),
        badge_text=(238, 232, 213, 255),
        menubar_ref=(18, 69, 81),           # #124551
        window_ref=(0, 43, 54),             # #002B36
    ),
    "daylight": WindowChromePalette(
        name="Daylight",
        is_dark=False,
        titlebar_top=(236, 241, 248),       # subtle sheen above #E5EBF4
        titlebar_bottom=(229, 235, 244),    # #E5EBF4
        title_text=(26, 36, 56),            # crisp navy-slate #1A2438
        hairline=(202, 213, 228),           # subtle divider above #FFFFFF menu bar
        outer_border=(180, 194, 214, 242),  # cool slate rim
        top_sheen=(255, 255, 255, 175),
        ctrl_bg=(22, 29, 47, 13),
        ctrl_border=(22, 29, 47, 20),
        ctrl_fg=(54, 68, 94, 255),
        close_bg=(220, 56, 68, 24),
        close_border=(220, 56, 68, 46),
        close_fg=(159, 43, 54, 255),
        badge_bg=(238, 243, 250, 246),
        badge_border=(180, 194, 214, 242),
        badge_dot=(36, 87, 181, 255),
        badge_text=(26, 36, 56, 255),
        menubar_ref=(255, 255, 255),        # #FFFFFF
        window_ref=(241, 244, 249),         # #F1F4F9
    ),
    "paper": WindowChromePalette(
        name="Paper",
        is_dark=False,
        titlebar_top=(240, 233, 220),       # subtle lift above #EAE2D2
        titlebar_bottom=(234, 226, 210),    # #EAE2D2
        title_text=(48, 43, 35),            # warm ink #302B23
        hairline=(212, 201, 180),           # warm hairline above #FFFCF5 menu bar
        outer_border=(194, 181, 159, 242),  # warm parchment rim
        top_sheen=(255, 253, 248, 180),
        ctrl_bg=(48, 43, 35, 14),
        ctrl_border=(48, 43, 35, 22),
        ctrl_fg=(74, 66, 54, 255),
        close_bg=(196, 64, 56, 24),
        close_border=(196, 64, 56, 46),
        close_fg=(143, 50, 43, 255),
        badge_bg=(245, 241, 231, 246),
        badge_border=(194, 181, 159, 242),
        badge_dot=(119, 81, 50, 255),
        badge_text=(48, 43, 35, 255),
        menubar_ref=(255, 255, 255),        # #FFFFFF
        window_ref=(245, 241, 231),         # #F5F1E7
    ),
}


@dataclass(frozen=True)
class SceneSpec:
    """Mapping from raw capture PNG to framed documentation screenshot."""

    raw_name: str
    out_name: str
    title: str
    theme: str  # Theme key in THEMES or "auto"


SINGLE_WINDOW_SCENES: tuple[SceneSpec, ...] = (
    SceneSpec(
        raw_name="workbench_dark.png",
        out_name="hero-workbench-dark.png",
        title="NuskiGet — Active Multi-Jet Transfers",
        theme="midnight",
    ),
    SceneSpec(
        raw_name="workbench_light.png",
        out_name="workbench-light.png",
        title="NuskiGet — Daylight Theme",
        theme="daylight",
    ),
    SceneSpec(
        raw_name="workbench_compact_dark.png",
        out_name="workbench-compact-log.png",
        title="NuskiGet — Compact Chrome & Live Protocol Log",
        theme="auto",
    ),
    SceneSpec(
        raw_name="site_explorer_dark.png",
        out_name="site-explorer.png",
        title="NuskiGet — Site Explorer",
        theme="midnight",
    ),
    SceneSpec(
        raw_name="options_appearance_dark.png",
        out_name="options-appearance.png",
        title="NuskiGet — Options · Appearance",
        theme="midnight",
    ),
    SceneSpec(
        raw_name="options_general_dark.png",
        out_name="options-general.png",
        title="NuskiGet — Options · General",
        theme="midnight",
    ),
    SceneSpec(
        raw_name="link_grabber_dark.png",
        out_name="link-grabber.png",
        title="NuskiGet — HTML Link Grabber",
        theme="midnight",
    ),
    SceneSpec(
        raw_name="batch_wildcard_dark.png",
        out_name="batch-wildcard.png",
        title="NuskiGet — Batch Wildcard Download",
        theme="midnight",
    ),
    SceneSpec(
        raw_name="theme_nord_dark.png",
        out_name="theme-nord.png",
        title="NuskiGet — Nord · Detailed Info & SHA-256",
        theme="nord",
    ),
    SceneSpec(
        raw_name="theme_paper_light.png",
        out_name="theme-paper.png",
        title="NuskiGet — Paper · Mirror Failover",
        theme="paper",
    ),
    SceneSpec(
        raw_name="theme_solarized_dark.png",
        out_name="theme-solarized.png",
        title="NuskiGet — Solarized Dark",
        theme="solarized_dark",
    ),
)

MOSAIC_SCENES: tuple[tuple[str, str, str], ...] = (
    ("workbench_dark.png", "NuskiGet — Midnight Theme", "midnight"),
    ("theme_nord_dark.png", "NuskiGet — Nord Theme", "nord"),
    ("workbench_light.png", "NuskiGet — Daylight Theme", "daylight"),
    ("theme_paper_light.png", "NuskiGet — Paper Theme", "paper"),
)


_FONT_PATH_CACHE: dict[str, Path | None] = {}


def _discover_font_path(weight: str = "medium") -> Path | None:
    """Discover a clean Latin sans-serif TTF/OTF font dynamically."""
    if weight in _FONT_PATH_CACHE:
        return _FONT_PATH_CACHE[weight]

    fc_match = shutil.which("fc-match")
    if fc_match:
        queries = (
            [f"sans-serif:weight={weight}", "sans-serif:weight=medium", "sans-serif:weight=semibold", "sans-serif:weight=bold", "sans-serif"]
            if weight != "medium"
            else ["sans-serif:weight=medium", "sans-serif:weight=semibold", "sans-serif:weight=bold", "sans-serif"]
        )
        for query in queries:
            try:
                proc = subprocess.run(
                    [fc_match, query, "-f", "%{file}"],
                    capture_output=True,
                    text=True,
                    timeout=5,
                    check=False,
                )
            except (OSError, subprocess.SubprocessError):
                break
            candidate = Path(proc.stdout.strip())
            if proc.returncode == 0 and candidate.is_file() and candidate.suffix.lower() in {".ttf", ".otf", ".ttc"}:
                _FONT_PATH_CACHE[weight] = candidate
                return candidate

    common_paths: list[Path] = [
        # Linux (Arch / Debian / Ubuntu / Fedora / Nix)
        Path("/usr/share/fonts/noto/NotoSans-SemiBold.ttf"),
        Path("/usr/share/fonts/noto/NotoSans-Medium.ttf"),
        Path("/usr/share/fonts/truetype/noto/NotoSans-SemiBold.ttf"),
        Path("/usr/share/fonts/truetype/noto/NotoSans-Medium.ttf"),
        Path("/usr/share/fonts/inter/Inter-SemiBold.ttf"),
        Path("/usr/share/fonts/truetype/inter/Inter-SemiBold.ttf"),
        Path("/usr/share/fonts/TTF/DejaVuSans-Bold.ttf"),
        Path("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"),
        Path("/usr/share/fonts/liberation/LiberationSans-Bold.ttf"),
        Path("/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"),
        Path("/usr/share/fonts/truetype/ubuntu/Ubuntu-Medium.ttf"),
        # macOS
        Path("/System/Library/Fonts/SFNS.ttf"),
        Path("/System/Library/Fonts/Supplemental/Arial Bold.ttf"),
        Path("/System/Library/Fonts/HelveticaNeue.ttc"),
        # Windows
        Path("C:/Windows/Fonts/seguisb.ttf"),
        Path("C:/Windows/Fonts/segoeui.ttf"),
        Path("C:/Windows/Fonts/arialbd.ttf"),
    ]
    if weight == "medium":
        common_paths.insert(0, Path("/usr/share/fonts/noto/NotoSans-Medium.ttf"))
        common_paths.insert(1, Path("/usr/share/fonts/truetype/noto/NotoSans-Medium.ttf"))

    for path in common_paths:
        if path.is_file():
            _FONT_PATH_CACHE[weight] = path
            return path

    _FONT_PATH_CACHE[weight] = None
    return None


def load_ui_font(size: int, weight: str = "semibold") -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    """Load a crisp sans-serif font at `size` px, falling back cleanly to Pillow's built-in font."""
    font_path = _discover_font_path(weight)
    if font_path is not None:
        try:
            return ImageFont.truetype(str(font_path), size=size)
        except OSError:
            pass
    try:
        return ImageFont.load_default(size=size)
    except TypeError:
        return ImageFont.load_default()


def load_titlebar_icon(icon_path: Path, size: int = 20) -> Image.Image:
    """Load and optically center the NuskiGet icon at `size x size` with LANCZOS."""
    if not icon_path.is_file():
        raise FileNotFoundError(f"Titlebar icon not found: {icon_path}")

    with Image.open(icon_path) as src:
        rgba = src.convert("RGBA")

    # Trim faint border halos so the squircle emblem is optically centered.
    alpha = rgba.getchannel("A")
    bbox = alpha.point(lambda a: 255 if a > 8 else 0).getbbox()
    if bbox is not None:
        pad = 2
        left = max(0, bbox[0] - pad)
        top = max(0, bbox[1] - pad)
        right = min(rgba.width, bbox[2] + pad)
        bottom = min(rgba.height, bbox[3] + pad)
        cropped = rgba.crop((left, top, right, bottom))
        side = max(cropped.width, cropped.height)
        square = Image.new("RGBA", (side, side), (0, 0, 0, 0))
        square.paste(cropped, ((side - cropped.width) // 2, (side - cropped.height) // 2))
    else:
        square = rgba

    return square.resize((size, size), Image.Resampling.LANCZOS)


def _rgb_distance(a: tuple[int, int, int], b: tuple[int, int, int]) -> float:
    return math.sqrt((a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2 + (a[2] - b[2]) ** 2)


def _median_rgb(image: Image.Image, coords: Sequence[tuple[int, int]]) -> tuple[int, int, int]:
    rgb_img = image.convert("RGB")
    rs: list[int] = []
    gs: list[int] = []
    bs: list[int] = []
    for x, y in coords:
        cx = max(0, min(rgb_img.width - 1, x))
        cy = max(0, min(rgb_img.height - 1, y))
        r, g, b = rgb_img.getpixel((cx, cy))
        rs.append(r)
        gs.append(g)
        bs.append(b)
    rs.sort()
    gs.sort()
    bs.sort()
    mid = len(rs) // 2
    return (rs[mid], gs[mid], bs[mid])


def detect_theme(raw_image: Image.Image, fallback: str = "midnight") -> str:
    """Match a non-modal screenshot's menubar/chrome tone to the closest theme palette."""
    w, h = raw_image.size
    top_samples = [(int(w * (0.55 + 0.04 * i)), 2) for i in range(10)]
    bottom_samples = [(4, max(0, h - 4)), (w - 5, max(0, h - 4)), (w // 2, max(0, h - 3))]
    top_rgb = _median_rgb(raw_image, top_samples)
    bottom_rgb = _median_rgb(raw_image, bottom_samples)

    best_key = fallback
    best_score = float("inf")
    for key, palette in THEMES.items():
        # Combine menubar match (primary) and window/status-bar edge match (disambiguates Daylight vs Paper).
        score = _rgb_distance(top_rgb, palette.menubar_ref) * 1.4 + _rgb_distance(bottom_rgb, palette.window_ref) * 0.6
        if score < best_score:
            best_score = score
            best_key = key
    return best_key


def _make_vertical_gradient(
    width: int,
    height: int,
    top_rgb: tuple[int, int, int],
    bottom_rgb: tuple[int, int, int],
) -> Image.Image:
    """Create a smooth 1px-wide vertical RGB gradient stretched to (width, height)."""
    strip = Image.new("RGBA", (1, height))
    denom = max(1, height - 1)
    pixels = []
    for y in range(height):
        t = y / denom
        r = round(top_rgb[0] + (bottom_rgb[0] - top_rgb[0]) * t)
        g = round(top_rgb[1] + (bottom_rgb[1] - top_rgb[1]) * t)
        b = round(top_rgb[2] + (bottom_rgb[2] - top_rgb[2]) * t)
        pixels.append((r, g, b, 255))
    strip.putdata(pixels)
    return strip.resize((width, height), Image.Resampling.NEAREST)


@lru_cache(maxsize=16)
def _make_rounded_mask(width: int, height: int, radius: int, scale: int = SUPERSAMPLE) -> Image.Image:
    """Render and cache an ultra-crisp supersampled rounded-rectangle alpha mask."""
    hi_w = width * scale
    hi_h = height * scale
    mask_hi = Image.new("L", (hi_w, hi_h), 0)
    draw = ImageDraw.Draw(mask_hi)
    draw.rounded_rectangle(
        (0, 0, hi_w - 1, hi_h - 1),
        radius=radius * scale,
        fill=255,
    )
    return mask_hi.resize((width, height), Image.Resampling.LANCZOS)


@lru_cache(maxsize=16)
def _make_rim_and_sheen_masks(
    width: int,
    height: int,
    radius: int,
    scale: int = SUPERSAMPLE,
) -> tuple[Image.Image, Image.Image]:
    """Render and cache 4x-supersampled L-mode masks for the 1px outer border and top sheen."""
    rounded_mask = _make_rounded_mask(width, height, radius, scale)
    hi_w, hi_h = width * scale, height * scale

    # 1px outer perimeter border mask
    rim_hi = Image.new("L", (hi_w, hi_h), 0)
    ImageDraw.Draw(rim_hi).rounded_rectangle(
        (0, 0, hi_w - 1, hi_h - 1),
        radius=radius * scale,
        outline=255,
        width=scale,
    )
    rim_1x = rim_hi.resize((width, height), Image.Resampling.LANCZOS)
    rim_mask = ImageChops.multiply(rim_1x, rounded_mask)

    # Subtle 1px inner top highlight sheen mask fading smoothly past the top curve
    sheen_h = min(radius + 8, height)
    sheen_hi = Image.new("L", (hi_w, sheen_h * scale), 0)
    inset = scale
    ImageDraw.Draw(sheen_hi).rounded_rectangle(
        (inset, inset, hi_w - 1 - inset, hi_h - 1 - inset),
        radius=max(1, (radius - 1) * scale),
        outline=255,
        width=scale,
    )
    sheen_1x = sheen_hi.resize((width, sheen_h), Image.Resampling.LANCZOS)
    fade_strip = Image.new("L", (1, sheen_h))
    fade_pixels = []
    for y in range(sheen_h):
        if y <= 2:
            fade_pixels.append(255)
        elif y < radius + 2:
            t = 1.0 - (y - 2) / max(1, radius)
            fade_pixels.append(round(255 * (t * t)))
        else:
            fade_pixels.append(0)
    fade_strip.putdata(fade_pixels)
    fade_mask = fade_strip.resize((width, sheen_h), Image.Resampling.NEAREST)
    sheen_top = ImageChops.multiply(sheen_1x, fade_mask)
    sheen_full = Image.new("L", (width, height), 0)
    sheen_full.paste(sheen_top, (0, 0))
    sheen_mask = ImageChops.multiply(sheen_full, rounded_mask)

    return rim_mask, sheen_mask


def _tint_mask(mask: Image.Image, rgba: tuple[int, int, int, int]) -> Image.Image:
    """Create an RGBA layer from a grayscale coverage mask and RGBA color."""
    r, g, b, a = rgba
    layer = Image.new("RGBA", mask.size, (r, g, b, 0))
    if a == 255:
        layer.putalpha(mask)
    else:
        scaled = mask.point(lambda v: (v * a + 127) // 255)
        layer.putalpha(scaled)
    return layer


def _draw_capped_line(
    draw: ImageDraw.ImageDraw,
    x0: float,
    y0: float,
    x1: float,
    y1: float,
    width: float,
    fill: tuple[int, int, int, int],
) -> None:
    """Draw a vector line with smooth circular endcaps (for supersampled canvases)."""
    w_int = max(1, round(width))
    draw.line((round(x0), round(y0), round(x1), round(y1)), fill=fill, width=w_int)
    r = width / 2.0
    for cx, cy in ((x0, y0), (x1, y1)):
        draw.ellipse((cx - r, cy - r, cx + r, cy + r), fill=fill)


def _render_window_controls(
    titlebar_height: int,
    palette: WindowChromePalette,
    scale: int = SUPERSAMPLE,
) -> tuple[Image.Image, int]:
    """Render 4x-supersampled Minimize, Maximize, and Close controls.

    Returns `(overlay_image, right_margin_px)` where `overlay_image` is sized to
    just the control cluster and downsampled cleanly with LANCZOS.
    """
    btn_w = 28
    btn_h = 22
    btn_radius = 6
    gap = 6
    right_margin = 10
    pad_l = 4

    cluster_w = pad_l + btn_w * 3 + gap * 2 + right_margin
    cluster_h = titlebar_height

    pills_hi = Image.new("RGBA", (cluster_w * scale, cluster_h * scale), (0, 0, 0, 0))
    pills_draw = ImageDraw.Draw(pills_hi)
    glyphs_hi = Image.new("RGBA", (cluster_w * scale, cluster_h * scale), (0, 0, 0, 0))
    glyphs_draw = ImageDraw.Draw(glyphs_hi)

    # Visually center controls above the 1px bottom hairline.
    visual_h = titlebar_height - 1
    top_y = (visual_h - btn_h) / 2.0
    cy = (visual_h / 2.0) * scale

    controls = (
        ("minimize", palette.ctrl_bg, palette.ctrl_border, palette.ctrl_fg),
        ("maximize", palette.ctrl_bg, palette.ctrl_border, palette.ctrl_fg),
        ("close", palette.close_bg, palette.close_border, palette.close_fg),
    )

    for idx, (kind, bg, border, fg) in enumerate(controls):
        x0 = pad_l + idx * (btn_w + gap)
        y0 = top_y
        x1 = x0 + btn_w
        y1 = y0 + btn_h

        # Subtle pill chrome on its own layer so glyphs composite cleanly above it.
        pills_draw.rounded_rectangle(
            (round(x0 * scale), round(y0 * scale), round(x1 * scale) - 1, round(y1 * scale) - 1),
            radius=btn_radius * scale,
            fill=bg,
            outline=border,
            width=max(1, scale),
        )

        cx = ((x0 + x1) / 2.0) * scale

        if kind == "minimize":
            half = 4.5 * scale
            stroke = 1.5 * scale
            bar_y = cy + 0.6 * scale
            _draw_capped_line(glyphs_draw, cx - half, bar_y, cx + half, bar_y, stroke, fg)
        elif kind == "maximize":
            half = 4.25 * scale
            stroke = max(1, round(1.45 * scale))
            glyphs_draw.rounded_rectangle(
                (round(cx - half), round(cy - half), round(cx + half), round(cy + half)),
                radius=round(1.5 * scale),
                outline=fg,
                width=stroke,
            )
        elif kind == "close":
            half = 3.9 * scale
            stroke = 1.38 * scale
            _draw_capped_line(glyphs_draw, cx - half, cy - half, cx + half, cy + half, stroke, fg)
            _draw_capped_line(glyphs_draw, cx - half, cy + half, cx + half, cy - half, stroke, fg)

    pills_1x = pills_hi.resize((cluster_w, cluster_h), Image.Resampling.LANCZOS)
    glyphs_1x = glyphs_hi.resize((cluster_w, cluster_h), Image.Resampling.LANCZOS)
    downsampled = Image.alpha_composite(pills_1x, glyphs_1x)
    return downsampled, cluster_w


def _truncate_title(
    title: str,
    font: ImageFont.FreeTypeFont | ImageFont.ImageFont,
    max_width: int,
) -> str:
    """Truncate a title string with an ellipsis only if it exceeds `max_width`."""
    if max_width <= 16:
        return ""
    bbox = font.getbbox(title)
    if (bbox[2] - bbox[0]) <= max_width:
        return title
    ellipsis = "…"
    lo, hi = 0, len(title)
    while lo < hi:
        mid = (lo + hi + 1) // 2
        candidate = title[:mid].rstrip() + ellipsis
        cb = font.getbbox(candidate)
        if (cb[2] - cb[0]) <= max_width:
            lo = mid
        else:
            hi = mid - 1
    return title[:lo].rstrip() + ellipsis


def _cap_centered_y(
    font: ImageFont.FreeTypeFont | ImageFont.ImageFont,
    container_height: float,
) -> int:
    """Compute top-left y coordinate so uppercase cap height sits dead-center."""
    cap_box = font.getbbox("NM")
    cap_mid = (cap_box[1] + cap_box[3]) / 2.0
    return round(container_height / 2.0 - cap_mid)


def _apply_window_rim_and_sheen(
    window_img: Image.Image,
    rounded_mask: Image.Image,
    corner_radius: int,
    palette: WindowChromePalette,
    scale: int = SUPERSAMPLE,
) -> Image.Image:
    """Clip `window_img` to rounded corners and composite a 4x-supersampled border & top sheen."""
    win_w, win_h = window_img.size

    # Clip base window image cleanly using the supersampled rounded alpha mask.
    clipped = window_img.copy()
    existing_alpha = clipped.getchannel("A")
    combined_alpha = ImageChops.multiply(existing_alpha, rounded_mask)
    clipped.putalpha(combined_alpha)

    rim_mask, sheen_mask = _make_rim_and_sheen_masks(win_w, win_h, corner_radius, scale)
    sheen_layer = _tint_mask(sheen_mask, palette.top_sheen)
    rim_layer = _tint_mask(rim_mask, palette.outer_border)

    out = Image.alpha_composite(clipped, sheen_layer)
    out = Image.alpha_composite(out, rim_layer)
    return out


@lru_cache(maxsize=16)
def _render_shadow_canvas(
    win_w: int,
    win_h: int,
    corner_radius: int,
    is_dark: bool,
    pad_x: int,
    pad_top: int,
    pad_bottom: int,
) -> Image.Image:
    """Render and cache the 3-layer soft ambient drop shadow on a transparent RGBA canvas."""
    canvas_w = win_w + pad_x * 2
    canvas_h = win_h + pad_top + pad_bottom
    canvas = Image.new("RGBA", (canvas_w, canvas_h), (0, 0, 0, 0))

    shadow_rgb = (5, 9, 18) if is_dark else (12, 20, 36)

    # (offset_y, blur_radius, alpha, inset_x, inset_top, inset_bottom)
    # Radii and insets are calibrated so blur stays >= 3 sigma inside canvas padding.
    layers = (
        (8, 8.0, 68 if is_dark else 46, 4, 4, 0),
        (4, 4.2, 52 if is_dark else 34, 2, 2, 0),
        (1, 1.6, 48 if is_dark else 32, 0, 0, 0),
    )

    for offset_y, blur_radius, alpha_val, inset_x, inset_top, inset_bottom in layers:
        mask = Image.new("L", (canvas_w, canvas_h), 0)
        mdraw = ImageDraw.Draw(mask)
        left = pad_x + inset_x
        top = pad_top + offset_y + inset_top
        right = pad_x + win_w - 1 - inset_x
        bottom = pad_top + offset_y + win_h - 1 - inset_bottom
        if right <= left or bottom <= top:
            continue
        r = max(2, corner_radius - inset_x // 2)
        mdraw.rounded_rectangle((left, top, right, bottom), radius=r, fill=alpha_val)
        blurred = mask.filter(ImageFilter.GaussianBlur(radius=blur_radius))
        layer = Image.new("RGBA", (canvas_w, canvas_h), (*shadow_rgb, 0))
        layer.putalpha(blurred)
        canvas = Image.alpha_composite(canvas, layer)

    return canvas


def _composite_with_drop_shadow(
    rounded_window: Image.Image,
    corner_radius: int,
    is_dark: bool,
    pad_x: int,
    pad_top: int,
    pad_bottom: int,
) -> Image.Image:
    """Place a rounded RGBA window onto a transparent canvas with 3-layer ambient shadow."""
    win_w, win_h = rounded_window.size
    shadow_bg = _render_shadow_canvas(
        win_w, win_h, corner_radius, is_dark, pad_x, pad_top, pad_bottom
    )
    window_layer = Image.new("RGBA", shadow_bg.size, (0, 0, 0, 0))
    window_layer.paste(rounded_window, (pad_x, pad_top))
    return Image.alpha_composite(shadow_bg, window_layer)


def frame_window(
    raw_image: Image.Image,
    title: str,
    theme_name: str,
    icon: Image.Image,
    title_font: ImageFont.FreeTypeFont | ImageFont.ImageFont,
    *,
    titlebar_height: int = TITLEBAR_HEIGHT,
    corner_radius: int = CORNER_RADIUS,
    pad_x: int = FRAME_PAD_X,
    pad_top: int = FRAME_PAD_TOP,
    pad_bottom: int = FRAME_PAD_BOTTOM,
) -> Image.Image:
    """Wrap a raw NuskiGet screenshot in a native desktop window frame with drop shadow."""
    resolved_theme = detect_theme(raw_image) if theme_name == "auto" else theme_name
    palette = THEMES[resolved_theme]

    raw_rgba = raw_image.convert("RGBA")
    win_w = raw_rgba.width
    win_h = raw_rgba.height + titlebar_height

    # Compose opaque window surface: gradient titlebar + 1px hairline + raw client area.
    window_img = Image.new("RGBA", (win_w, win_h), (*palette.titlebar_bottom, 255))
    bar_grad = _make_vertical_gradient(
        win_w,
        titlebar_height - 1,
        palette.titlebar_top,
        palette.titlebar_bottom,
    )
    window_img.paste(bar_grad, (0, 0))

    draw = ImageDraw.Draw(window_img)
    draw.line(
        (0, titlebar_height - 1, win_w - 1, titlebar_height - 1),
        fill=(*palette.hairline, 255),
        width=1,
    )
    window_img.paste(raw_rgba, (0, titlebar_height))

    # Left: 20x20 anti-aliased app icon + crisp window title.
    visual_bar_h = titlebar_height - 1
    icon_x = 13
    icon_y = (visual_bar_h - icon.height) // 2
    window_img.alpha_composite(icon, (icon_x, icon_y))

    # Right: 4x-supersampled desktop window controls.
    controls_img, controls_w = _render_window_controls(titlebar_height, palette)
    controls_x = win_w - controls_w
    window_img.alpha_composite(controls_img, (controls_x, 0))

    title_x = icon_x + icon.width + 9
    max_title_w = max(0, controls_x - title_x - 14)
    display_title = _truncate_title(title, title_font, max_title_w)
    if display_title:
        title_y = _cap_centered_y(title_font, visual_bar_h)
        draw = ImageDraw.Draw(window_img)
        draw.text((title_x, title_y), display_title, font=title_font, fill=(*palette.title_text, 255))

    # Rounded outer corners + subtle inner sheen + crisp 1px outer border rim.
    rounded_mask = _make_rounded_mask(win_w, win_h, corner_radius)
    framed_core = _apply_window_rim_and_sheen(window_img, rounded_mask, corner_radius, palette)

    # Multi-layer soft ambient drop shadow on a transparent RGBA canvas.
    return _composite_with_drop_shadow(
        framed_core,
        corner_radius=corner_radius,
        is_dark=palette.is_dark,
        pad_x=pad_x,
        pad_top=pad_top,
        pad_bottom=pad_bottom,
    )


def _render_caption_pill(
    label: str,
    palette: WindowChromePalette,
    font: ImageFont.FreeTypeFont | ImageFont.ImageFont,
    scale: int = SUPERSAMPLE,
) -> Image.Image:
    """Render a theme-matched pill caption badge readable on both dark & light pages."""
    bbox = font.getbbox(label)
    text_w = bbox[2] - bbox[0]
    dot_d = 7
    dot_gap = 7
    pad_x = 12
    pill_h = 26
    pill_w = pad_x + dot_d + dot_gap + text_w + pad_x

    hi = Image.new("RGBA", (pill_w * scale, pill_h * scale), (0, 0, 0, 0))
    draw = ImageDraw.Draw(hi)
    draw.rounded_rectangle(
        (0, 0, pill_w * scale - 1, pill_h * scale - 1),
        radius=(pill_h // 2) * scale,
        fill=palette.badge_bg,
        outline=palette.badge_border,
        width=scale,
    )
    dot_x0 = pad_x * scale
    dot_y0 = ((pill_h - dot_d) / 2.0) * scale
    draw.ellipse(
        (dot_x0, dot_y0, dot_x0 + dot_d * scale, dot_y0 + dot_d * scale),
        fill=palette.badge_dot,
    )
    pill = hi.resize((pill_w, pill_h), Image.Resampling.LANCZOS)

    tdraw = ImageDraw.Draw(pill)
    text_x = pad_x + dot_d + dot_gap - bbox[0]
    text_y = _cap_centered_y(font, pill_h)
    tdraw.text((text_x, text_y), label, font=font, fill=palette.badge_text)
    return pill


def render_drop_zone_composite(
    dark_img: Image.Image,
    light_img: Image.Image,
    caption_font: ImageFont.FreeTypeFont | ImageFont.ImageFont,
) -> Image.Image:
    """Render Midnight and Daylight floating Drop Zones side-by-side on a transparent canvas."""
    card_pad_x = 22
    card_pad_top = 18
    card_pad_bottom = 26
    badge_gap = 12
    between_gap = 12
    outer_margin_x = 14
    outer_margin_top = 8
    outer_margin_bottom = 16

    cards: list[tuple[Image.Image, Image.Image]] = []
    for raw, theme_key, label in (
        (dark_img, "midnight", "Midnight"),
        (light_img, "daylight", "Daylight"),
    ):
        palette = THEMES[theme_key]
        rgba = raw.convert("RGBA")
        mask = _make_rounded_mask(rgba.width, rgba.height, DROP_ZONE_CORNER_RADIUS)
        framed = _apply_window_rim_and_sheen(rgba, mask, DROP_ZONE_CORNER_RADIUS, palette)
        shadowed = _composite_with_drop_shadow(
            framed,
            corner_radius=DROP_ZONE_CORNER_RADIUS,
            is_dark=palette.is_dark,
            pad_x=card_pad_x,
            pad_top=card_pad_top,
            pad_bottom=card_pad_bottom,
        )
        pill = _render_caption_pill(label, palette, caption_font)
        cards.append((shadowed, pill))

    max_card_h = max(card.height for card, _ in cards)
    max_pill_h = max(pill.height for _, pill in cards)
    total_w = outer_margin_x * 2 + sum(card.width for card, _ in cards) + between_gap * (len(cards) - 1)
    total_h = outer_margin_top + max_card_h + badge_gap + max_pill_h + outer_margin_bottom

    canvas = Image.new("RGBA", (total_w, total_h), (0, 0, 0, 0))
    cur_x = outer_margin_x
    for card, pill in cards:
        card_y = outer_margin_top + (max_card_h - card.height) // 2
        canvas.alpha_composite(card, (cur_x, card_y))
        pill_x = cur_x + (card.width - pill.width) // 2
        pill_y = outer_margin_top + max_card_h - (card_pad_bottom - 12) + badge_gap
        canvas.alpha_composite(pill, (pill_x, pill_y))
        cur_x += card.width + between_gap

    return canvas


def render_themes_showcase(
    raw_dir: Path,
    icon: Image.Image,
    title_font: ImageFont.FreeTypeFont | ImageFont.ImageFont,
    *,
    target_width: int = MOSAIC_TARGET_WIDTH,
) -> Image.Image:
    """Render a crisp 2x2 titled multi-theme showcase mosaic on a transparent RGBA canvas."""
    tile_w = (target_width - MOSAIC_GAP_X) // 2
    tiles: list[Image.Image] = []

    for raw_name, title, theme_key in MOSAIC_SCENES:
        raw_path = raw_dir / raw_name
        with Image.open(raw_path) as src:
            framed = frame_window(
                src,
                title=title,
                theme_name=theme_key,
                icon=icon,
                title_font=title_font,
            )
        tile_h = round(framed.height * tile_w / framed.width)
        resized = framed.resize((tile_w, tile_h), Image.Resampling.LANCZOS)
        tiles.append(resized)

    row0_h = max(tiles[0].height, tiles[1].height)
    row1_h = max(tiles[2].height, tiles[3].height)
    canvas_w = tile_w * 2 + MOSAIC_GAP_X
    canvas_h = row0_h + MOSAIC_GAP_Y + row1_h
    canvas = Image.new("RGBA", (canvas_w, canvas_h), (0, 0, 0, 0))

    positions = (
        (0, 0),
        (tile_w + MOSAIC_GAP_X, 0),
        (0, row0_h + MOSAIC_GAP_Y),
        (tile_w + MOSAIC_GAP_X, row0_h + MOSAIC_GAP_Y),
    )
    for tile, pos in zip(tiles, positions):
        canvas.alpha_composite(tile, pos)

    return canvas


def capture_raw_screenshots(binary: Path, raw_dir: Path, timeout_sec: int = 120) -> None:
    """Invoke `nuskiget --capture-screenshots` in strict offscreen isolation."""
    resolved_bin = binary.resolve()
    if not resolved_bin.is_file():
        raise FileNotFoundError(f"NuskiGet binary not found: {resolved_bin}")

    raw_dir.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="nuskiget-offscreen-") as tmp_root:
        tmp_path = Path(tmp_root)
        env = os.environ.copy()
        for var in HOST_ENV_STRIP:
            env.pop(var, None)

        xdg_dirs = {
            "XDG_RUNTIME_DIR": tmp_path / "runtime",
            "XDG_CONFIG_HOME": tmp_path / "config",
            "XDG_DATA_HOME": tmp_path / "data",
            "XDG_STATE_HOME": tmp_path / "state",
            "XDG_CACHE_HOME": tmp_path / "cache",
        }
        for key, directory in xdg_dirs.items():
            directory.mkdir(mode=0o700, parents=True, exist_ok=True)
            try:
                os.chmod(directory, 0o700)
            except OSError:
                pass
            env[key] = str(directory)

        env["SDL_AUDIO_DRIVER"] = "dummy"
        env["SDL_VIDEO_DRIVER"] = "offscreen"
        env["SDL_VIDEODRIVER"] = "offscreen"
        env.setdefault("QT_QPA_PLATFORM", "offscreen")

        work_dir = tmp_path / "work"
        work_dir.mkdir(mode=0o700, parents=True, exist_ok=True)

        cmd = [str(resolved_bin), "--capture-screenshots", str(raw_dir.resolve())]
        popen_kwargs: dict[str, object] = {
            "cwd": str(work_dir),
            "env": env,
            "stdout": subprocess.PIPE,
            "stderr": subprocess.PIPE,
            "text": True,
        }
        if os.name == "posix":
            popen_kwargs["start_new_session"] = True

        proc = subprocess.Popen(cmd, **popen_kwargs)  # type: ignore[arg-type]
        try:
            stdout, stderr = proc.communicate(timeout=timeout_sec)
        except subprocess.TimeoutExpired as exc:
            if os.name == "posix":
                try:
                    os.killpg(proc.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
            else:
                proc.kill()
            proc.communicate()
            raise RuntimeError(
                f"Timed out after {timeout_sec}s running {' '.join(cmd)}"
            ) from exc

        if proc.returncode != 0:
            details = "\n".join(part for part in (stdout.strip(), stderr.strip()) if part)
            raise RuntimeError(
                f"Screenshot capture failed (exit {proc.returncode}): {' '.join(cmd)}"
                + (f"\n{details}" if details else "")
            )


def _verify_raw_inputs(raw_dir: Path) -> None:
    required = {scene.raw_name for scene in SINGLE_WINDOW_SCENES}
    required.update({"drop_zone_dark.png", "drop_zone_light.png"})
    required.update(raw_name for raw_name, _, _ in MOSAIC_SCENES)
    missing = sorted(name for name in required if not (raw_dir / name).is_file())
    if missing:
        joined = ", ".join(missing)
        raise FileNotFoundError(
            f"Missing {len(missing)} required raw screenshot(s) in {raw_dir}: {joined}"
        )


def _save_png(image: Image.Image, dest: Path) -> None:
    dest.parent.mkdir(parents=True, exist_ok=True)
    image.save(dest, format="PNG", optimize=True, compress_level=6)


def render_all(raw_dir: Path, out_dir: Path, icon_path: Path) -> list[Path]:
    """Render all 13 framed documentation screenshots from `raw_dir` into `out_dir`."""
    _verify_raw_inputs(raw_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    icon = load_titlebar_icon(icon_path, size=20)
    title_font = load_ui_font(13, weight="semibold")
    caption_font = load_ui_font(12, weight="semibold")

    written: list[Path] = []

    # 1..11: Framed single-window screenshots.
    for scene in SINGLE_WINDOW_SCENES:
        raw_path = raw_dir / scene.raw_name
        out_path = out_dir / scene.out_name
        with Image.open(raw_path) as src:
            framed = frame_window(
                src,
                title=scene.title,
                theme_name=scene.theme,
                icon=icon,
                title_font=title_font,
            )
        _save_png(framed, out_path)
        written.append(out_path)

    # 12: Side-by-side Midnight & Daylight floating Drop Zones.
    with (
        Image.open(raw_dir / "drop_zone_dark.png") as dz_dark,
        Image.open(raw_dir / "drop_zone_light.png") as dz_light,
    ):
        dz_composite = render_drop_zone_composite(dz_dark, dz_light, caption_font)
    dz_out = out_dir / "drop-zone.png"
    _save_png(dz_composite, dz_out)
    written.append(dz_out)

    # 13: 2x2 multi-theme showcase mosaic.
    mosaic = render_themes_showcase(raw_dir, icon=icon, title_font=title_font)
    mosaic_out = out_dir / "themes-showcase.png"
    _save_png(mosaic, mosaic_out)
    written.append(mosaic_out)

    return written


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description=(
            "Render studio-framed desktop screenshots with theme-matched native title bars "
            "from raw `nuskiget --capture-screenshots` captures."
        )
    )
    parser.add_argument(
        "--binary",
        type=Path,
        default=None,
        help="Path to the nuskiget executable (runs --capture-screenshots offscreen).",
    )
    parser.add_argument(
        "--raw-dir",
        type=Path,
        default=None,
        help=(
            "Directory containing raw PNGs (skips running --binary when --binary is omitted; "
            "stores captured raw PNGs here if both --binary and --raw-dir are supplied)."
        ),
    )
    parser.add_argument(
        "--out",
        type=Path,
        default=DEFAULT_OUT_DIR,
        help=f"Output directory for framed README PNGs (default: {DEFAULT_OUT_DIR}).",
    )
    parser.add_argument(
        "--icon",
        type=Path,
        default=DEFAULT_ICON_PATH,
        help=f"Path to application icon PNG (default: {DEFAULT_ICON_PATH}).",
    )
    parser.add_argument(
        "--timeout",
        type=int,
        default=120,
        help="Timeout in seconds when invoking --binary (default: 120).",
    )
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    if args.binary is None and args.raw_dir is None:
        parser.error("Provide either --binary <path-to-nuskiget> or --raw-dir <dir>.")

    if args.binary is not None:
        if args.raw_dir is not None:
            capture_raw_screenshots(args.binary, args.raw_dir, timeout_sec=args.timeout)
            written = render_all(args.raw_dir, args.out, args.icon)
        else:
            with tempfile.TemporaryDirectory(prefix="nuskiget-raw-shots-") as raw_tmp:
                raw_path = Path(raw_tmp)
                capture_raw_screenshots(args.binary, raw_path, timeout_sec=args.timeout)
                written = render_all(raw_path, args.out, args.icon)
    else:
        written = render_all(args.raw_dir, args.out, args.icon)

    for path in written:
        with Image.open(path) as im:
            w, h = im.size
        kb = path.stat().st_size / 1024.0
        print(f"wrote {path} ({w}x{h}, {kb:.1f} KiB)")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
