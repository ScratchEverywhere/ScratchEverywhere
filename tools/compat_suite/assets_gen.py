"""Procedural graphic and sound asset generator for the 480x360 portable
compatibility suite."""

from __future__ import annotations

import hashlib
import io
import math
import struct
import wave
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

STAGE_W = 480
STAGE_H = 360
HALF_W = STAGE_W // 2  # 240
HALF_H = STAGE_H // 2  # 180

FONT_REG_PATH = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
FONT_BOLD_PATH = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
_FONT_CACHE: dict[
    tuple[int, bool], ImageFont.FreeTypeFont | ImageFont.ImageFont
] = {}


def _font(size: int, bold: bool = False):
    key = (size, bold)
    if key in _FONT_CACHE:
        return _FONT_CACHE[key]
    path = FONT_BOLD_PATH if bold else FONT_REG_PATH
    try:
        f = ImageFont.truetype(path, size)
    except OSError as error:
        raise RuntimeError(
            f"Cannot load font {path!r}; "
            "provide --font-regular and --font-bold"
        ) from error
    _FONT_CACHE[key] = f
    return f


def _png_bytes(img: Image.Image) -> bytes:
    buf = io.BytesIO()
    img.save(buf, format="PNG")
    return buf.getvalue()


def _md5_asset(
    data: bytes, ext: str, name: str, extra: dict | None = None
) -> tuple[dict, bytes]:
    digest = hashlib.md5(data).hexdigest()
    meta = {
        "name": name,
        "assetId": digest,
        "dataFormat": ext,
        "md5ext": f"{digest}.{ext}",
    }
    if extra:
        meta.update(extra)
    return meta, data


def _draw_header(
    draw: ImageDraw.ImageDraw, title: str, subtitle: str, accent=(62, 145, 235)
):
    draw.rectangle([0, 0, STAGE_W, 44], fill=(16, 20, 30, 255))
    draw.rectangle([0, 42, STAGE_W, 44], fill=accent + (255,))
    draw.text((12, 5), title, font=_font(15, True), fill=(242, 246, 255, 255))
    draw.text(
        (12, 24), subtitle, font=_font(10, False), fill=(180, 198, 224, 255)
    )


def _draw_footer_hint(draw: ImageDraw.ImageDraw, text_line: str):
    draw.rectangle([0, STAGE_H - 24, STAGE_W, STAGE_H], fill=(14, 18, 28, 255))
    draw.line(
        [0, STAGE_H - 24, STAGE_W, STAGE_H - 24],
        fill=(54, 70, 96, 255),
        width=1,
    )
    draw.text(
        (10, STAGE_H - 18),
        text_line,
        font=_font(9, True),
        fill=(195, 212, 238, 255),
    )


# 4-row x 2-col or 2-col x 5-row grid slots inside 480x360!
def make_backdrops() -> list[tuple[dict, bytes]]:
    specs = [
        (
            "BG_Title",
            "ScratchEverywhere Compatibility Suite",
            "Cross-Platform Capability-Aware Suite (480x360 Base Stage)",
            (45, 180, 110),
        ),
        (
            "BG_Menu",
            "Category Selection",
            "Choose a Test Category (Click / Keys / Controller)",
            (65, 145, 245),
        ),
        (
            "BG_Auto",
            "Automated Runner",
            "Running Automated Tests & Querying SE Capabilities...",
            (55, 190, 220),
        ),
        (
            "BG_CatA",
            "Cat A: Motion & Coordinates",
            "Relative Stage Fencing, Pivots, Mirror & Layer Order",
            (60, 175, 100),
        ),
        (
            "BG_CatB",
            "Cat B: Looks, Costumes & Shaders",
            "PNG/SVG, Say/Think & Capability-Gated Effects",
            (165, 95, 225),
        ),
        (
            "BG_CatC",
            "Cat C: Pen & Pixel Color Sensing",
            "Capability-Gated Pen Lines, Stamp & Readback",
            (45, 175, 170),
        ),
        (
            "BG_CatD",
            "Cat D: Audio, Music & Speech",
            "PCM Playback, SoundFont2 MIDI, DECtalk & TTS",
            (235, 130, 50),
        ),
        (
            "BG_CatE",
            "Cat E: Events, Control & Clones",
            "Broadcasts, Loops, Counters, Clones & Recursion",
            (220, 170, 45),
        ),
        (
            "BG_CatF",
            "Cat F: Variables, Lists & Operators",
            "Strings, Lists, UTF-8 & 14 MathOps (Zero Monitors)",
            (205, 85, 85),
        ),
        (
            "BG_CatG",
            "Cat G: Sensing, Timers & Input",
            "Timer, Collision, Live Inputs & Ask Keyboard",
            (60, 145, 235),
        ),
        (
            "BG_CatH",
            "Cat H: Online, Translate & Cloud",
            "Compile-Time & Online-Aware Network Tests",
            (50, 175, 145),
        ),
        (
            "BG_CatI",
            "Cat I: VM Core, JIT & Stress",
            "Ungated VM Parity + Gated JIT Check + Stress",
            (195, 65, 135),
        ),
        (
            "BG_CatJ",
            "Cat J: Platform, Capabilities & Config",
            "Registry Contract, Unknown Keys, Menus & Storage",
            (145, 90, 215),
        ),
        (
            "BG_Summary",
            "Compatibility & Regression Summary",
            "All 41 Tests — PASS / FAIL / SKIP / N/A / NOT RUN",
            (50, 185, 120),
        ),
        ("BG_BlankWhite", "", "", (255, 255, 255)),
        (
            "BG_CatB_Fx",
            "B-MAN-2: Shader & Graphical Effects Lab",
            "Whirl +/- | Fisheye +/- | Color | Mosaic | Pixelate | Combined",
            (190, 90, 235),
        ),
    ]

    out = []
    for name, title, sub, accent in specs:
        if name == "BG_BlankWhite":
            img = Image.new("RGBA", (STAGE_W, STAGE_H), (255, 255, 255, 255))
            out.append(
                _md5_asset(
                    _png_bytes(img),
                    "png",
                    name,
                    {
                        "bitmapResolution": 1,
                        "rotationCenterX": HALF_W,
                        "rotationCenterY": HALF_H,
                    },
                )
            )
            continue
        img = Image.new("RGBA", (STAGE_W, STAGE_H), (24, 28, 38, 255))
        draw = ImageDraw.Draw(img)
        if name == "BG_Title":
            for py in range(44, STAGE_H - 24, 24):
                draw.line(
                    [0, py, STAGE_W, py], fill=(32, 42, 58, 255), width=1
                )
            for px in range(0, STAGE_W, 24):
                draw.line(
                    [px, 44, px, STAGE_H - 24], fill=(32, 42, 58, 255), width=1
                )
            draw.rounded_rectangle(
                [24, 54, STAGE_W - 24, 188],
                radius=10,
                fill=(30, 38, 54, 255),
                outline=accent + (255,),
                width=2,
            )
            draw.text(
                (40, 66),
                "Portable SE! Compatibility Suite",
                font=_font(20, True),
                fill=(245, 250, 255, 255),
            )
            draw.text(
                (40, 96),
                "29 Automated + 12 Manual Tests across Capabilities &"
                " Backends",
                font=_font(12, False),
                fill=(195, 215, 238, 255),
            )
            draw.text(
                (40, 118),
                "Adapts automatically via SE_hasCapability /"
                " SE_capabilityState.",
                font=_font(11, False),
                fill=(155, 225, 185, 255),
            )
            draw.text(
                (40, 140),
                "4-state outcomes: PASS | FAIL | SKIP (offline/unplugged)"
                " | N/A",
                font=_font(11, False),
                fill=(155, 225, 185, 255),
            )
            draw.text(
                (40, 162),
                "Navigation: Mouse/Touch Clicks, Keyboard, or Gamepad.",
                font=_font(11, False),
                fill=(255, 218, 120, 255),
            )

        elif name == "BG_CatA":
            for gx in range(-200, 201, 40):
                px = HALF_W + gx
                draw.line(
                    [px, 48, px, STAGE_H - 64], fill=(42, 48, 62, 255), width=1
                )
            for gy in range(-120, 121, 40):
                py = HALF_H - gy
                draw.line(
                    [16, py, STAGE_W - 16, py], fill=(42, 48, 62, 255), width=1
                )
            draw.line(
                [16, HALF_H, STAGE_W - 16, HALF_H],
                fill=(90, 125, 180, 255),
                width=2,
            )
            draw.line(
                [HALF_W, 48, HALF_W, STAGE_H - 64],
                fill=(90, 125, 180, 255),
                width=2,
            )
            draw.text(
                (HALF_W - 90, 56),
                "Centered",
                font=_font(11, True),
                fill=(210, 225, 245, 255),
            )
            draw.text(
                (HALF_W - 15, 56),
                "OffCenter",
                font=_font(11, True),
                fill=(210, 225, 245, 255),
            )
            draw.text(
                (HALF_W + 85, 56),
                "L-R Bounce",
                font=_font(11, True),
                fill=(210, 225, 245, 255),
            )

        elif name == "BG_CatB":
            sq = 16
            for ry in range(72, 240, sq):
                for rx in range(28, STAGE_W - 28, sq):
                    c = (
                        (42, 48, 64, 255)
                        if ((rx // sq + ry // sq) % 2 == 0)
                        else (62, 70, 92, 255)
                    )
                    draw.rectangle([rx, ry, rx + sq - 1, ry + sq - 1], fill=c)

        elif name == "BG_CatB_Fx":
            sq = 16
            for ry in range(72, 244, sq):
                for rx in range(28, STAGE_W - 28, sq):
                    c = (
                        (38, 44, 58, 255)
                        if ((rx // sq + ry // sq) % 2 == 0)
                        else (56, 64, 84, 255)
                    )
                    draw.rectangle([rx, ry, rx + sq - 1, ry + sq - 1], fill=c)
            draw.rounded_rectangle(
                [18, 72, 224, 244],
                radius=6,
                fill=(18, 24, 34, 225),
                outline=(120, 160, 220, 255),
                width=1,
            )
            draw.text(
                (26, 78),
                "Expected Effects Checklist:",
                font=_font(10, True),
                fill=(245, 225, 130, 255),
            )
            draw.text(
                (26, 98),
                "0: Crisp unwarped grid & rings",
                font=_font(9, False),
                fill=(215, 230, 248, 255),
            )
            draw.text(
                (26, 114),
                "1: Whirl +150 (CW spiral, fixed rim)",
                font=_font(9, False),
                fill=(215, 230, 248, 255),
            )
            draw.text(
                (26, 130),
                "2: Whirl -150 (opposite CCW spiral)",
                font=_font(9, False),
                fill=(215, 230, 248, 255),
            )
            draw.text(
                (26, 146),
                "3: Fisheye +150 (bulge center out)",
                font=_font(9, False),
                fill=(215, 230, 248, 255),
            )
            draw.text(
                (26, 162),
                "4: Fisheye -60 (pinch center in)",
                font=_font(9, False),
                fill=(215, 230, 248, 255),
            )
            draw.text(
                (26, 178),
                "5: Color+Bright (hue & alpha clean)",
                font=_font(9, False),
                fill=(215, 230, 248, 255),
            )
            draw.text(
                (26, 194),
                "6: Mosaic+Pixelate+Ghost blend",
                font=_font(9, False),
                fill=(215, 230, 248, 255),
            )
            draw.text(
                (26, 210),
                "7: Combined Rot 35 + Scale 125%",
                font=_font(9, False),
                fill=(135, 250, 180, 255),
            )
            draw.text(
                (26, 226),
                "[RT/Space] Next Mode  |  [A/X/Y]",
                font=_font(9, True),
                fill=(255, 200, 110, 255),
            )

        elif name == "BG_CatC":
            draw.rectangle([28, 66, 452, 114], fill=(225, 232, 242, 255))
            draw.rectangle([28, 122, 452, 176], fill=(32, 36, 48, 255))
            draw.rectangle([28, 184, 452, 244], fill=(28, 52, 82, 255))
            draw.text(
                (34, 70),
                "Light Strip",
                font=_font(10, True),
                fill=(20, 24, 34, 255),
            )
            draw.text(
                (34, 126),
                "Dark Alpha Strip",
                font=_font(10, True),
                fill=(210, 225, 245, 255),
            )
            draw.text(
                (34, 188),
                "Spiral & 1:1 Stamp vs Live Sprite",
                font=_font(10, True),
                fill=(195, 230, 255, 255),
            )

        elif name == "BG_CatG":
            draw.text(
                (22, 54),
                "Live Input Activity (Controller / Keyboard / Mouse / Touch):",
                font=_font(11, True),
                fill=(215, 230, 250, 255),
            )
            draw.rounded_rectangle(
                [24, 176, STAGE_W - 24, 256],
                radius=8,
                fill=(28, 36, 52, 255),
                outline=(85, 165, 255, 255),
                width=2,
            )
            draw.text(
                (34, 182),
                "Pointer Click / Drag Zone ->",
                font=_font(10, True),
                fill=(175, 210, 245, 255),
            )

        elif name == "BG_Summary":
            draw.text(
                (20, 48),
                "AUTO:",
                font=_font(10, True),
                fill=(175, 200, 230, 255),
            )
            draw.text(
                (255, 48),
                "MANUAL:",
                font=_font(10, True),
                fill=(175, 200, 230, 255),
            )
            for idx, (lbl, col, lx) in enumerate(
                [
                    ("P", (75, 225, 120), 62),
                    ("F", (245, 90, 90), 108),
                    ("S", (245, 195, 70), 154),
                    ("N/A", (150, 170, 195), 200),
                    ("P", (75, 225, 120), 312),
                    ("F", (245, 90, 90), 356),
                    ("S", (245, 195, 70), 400),
                    ("N/A", (150, 170, 195), 444),
                ]
            ):
                draw.text(
                    (lx, 48), lbl, font=_font(10, True), fill=col + (255,)
                )
            draw.rounded_rectangle(
                [14, 68, STAGE_W - 14, 294],
                radius=6,
                fill=(18, 22, 32, 230),
                outline=(54, 70, 95, 255),
                width=1,
            )
            draw.text(
                (22, 298),
                "Row:",
                font=_font(10, True),
                fill=(200, 218, 242, 255),
            )
            draw.text(
                (240, 298),
                "Page:",
                font=_font(10, True),
                fill=(200, 218, 242, 255),
            )

        _draw_header(draw, title, sub, accent)
        if name not in ("BG_Title", "BG_Menu", "BG_Summary", "BG_Auto"):
            _draw_footer_hint(
                draw,
                "Click/[A/1] PASS  [X/2] FAIL  [Y/3] SKIP  [RT/Space] Action "
                " [Back/B] Menu",
            )
        elif name == "BG_Summary":
            _draw_footer_hint(
                draw,
                "U/D Row  L/R/RT Page  [A/Enter] Open  [X/2] Run Auto  [Y/3]"
                " Log Dump  [Back/B] Menu",
            )
        else:
            _draw_footer_hint(
                draw,
                "Click/Tap Buttons  or  D-Pad/Arrows + [A/Enter] Select  [X/2]"
                " Run Auto  [Y/3] Summary",
            )

        out.append(
            _md5_asset(
                _png_bytes(img),
                "png",
                name,
                {
                    "bitmapResolution": 1,
                    "rotationCenterX": HALF_W,
                    "rotationCenterY": HALF_H,
                },
            )
        )
    return out


def make_button_png(
    name: str,
    label: str,
    w: int,
    h: int,
    bg=(38, 52, 74),
    border=(110, 175, 255),
    fg=(245, 250, 255),
    font_size=12,
) -> tuple[dict, bytes]:
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)
    draw.rounded_rectangle(
        [1, 1, w - 2, h - 2],
        radius=6,
        fill=bg + (242,),
        outline=border + (255,),
        width=2,
    )
    f = _font(font_size, True)
    bbox = draw.textbbox((0, 0), label, font=f)
    tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
    draw.text(
        ((w - tw) / 2 - bbox[0], (h - th) / 2 - bbox[1]),
        label,
        font=f,
        fill=fg + (255,),
    )
    return _md5_asset(
        _png_bytes(img),
        "png",
        name,
        {
            "bitmapResolution": 1,
            "rotationCenterX": w // 2,
            "rotationCenterY": h // 2,
        },
    )


def make_cursor_png(name: str, w: int, h: int) -> tuple[dict, bytes]:
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)
    draw.rounded_rectangle(
        [1, 1, w - 2, h - 2], radius=6, outline=(255, 220, 60, 255), width=2
    )
    return _md5_asset(
        _png_bytes(img),
        "png",
        name,
        {
            "bitmapResolution": 1,
            "rotationCenterX": w // 2,
            "rotationCenterY": h // 2,
        },
    )


def make_banner_png(
    name: str,
    msg: str,
    bg=(22, 34, 52),
    border=(85, 165, 255),
    text_color=(245, 250, 255),
) -> tuple[dict, bytes]:
    w, h = 456, 26
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle(
        [1, 1, w - 2, h - 2],
        radius=5,
        fill=bg + (245,),
        outline=border + (255,),
        width=1,
    )
    f = _font(10, True)
    d.text((8, 6), msg, font=f, fill=text_color + (255,))
    return _md5_asset(
        _png_bytes(img),
        "png",
        name,
        {
            "bitmapResolution": 1,
            "rotationCenterX": w // 2,
            "rotationCenterY": h // 2,
        },
    )


def make_led_costumes() -> list[tuple[dict, bytes]]:
    out = []
    for name, fill, border in [
        ("LED_Off", (48, 56, 72), (105, 120, 145)),
        ("LED_On", (46, 214, 96), (225, 255, 232)),
    ]:
        img = Image.new("RGBA", (14, 14), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        d.ellipse(
            [1, 1, 12, 12],
            fill=fill + (255,),
            outline=border + (255,),
            width=1,
        )
        out.append(
            _md5_asset(
                _png_bytes(img),
                "png",
                name,
                {
                    "bitmapResolution": 1,
                    "rotationCenterX": 7,
                    "rotationCenterY": 7,
                },
            )
        )
    return out


def make_top_state_badges() -> list[tuple[dict, bytes]]:
    specs = [
        ("TS_READY", "READY", (44, 56, 78), (125, 165, 220), (235, 244, 255)),
        (
            "TS_RUNNING",
            "RUNNING...",
            (12, 92, 168),
            (80, 210, 255),
            (255, 255, 255),
        ),
        ("TS_DONE", "DONE", (16, 124, 108), (75, 235, 195), (255, 255, 255)),
        ("TS_PASS", "PASS", (26, 148, 62), (110, 248, 150), (255, 255, 255)),
        ("TS_FAIL", "FAIL", (190, 38, 44), (255, 120, 120), (255, 255, 255)),
        ("TS_SKIP", "SKIP", (176, 118, 20), (255, 212, 95), (255, 255, 255)),
        ("TS_NA", "N/A", (72, 82, 102), (165, 180, 205), (235, 240, 250)),
        (
            "TS_ALL_PASS",
            "ALL PASS",
            (22, 162, 68),
            (135, 255, 165),
            (255, 255, 255),
        ),
        (
            "TS_ALL_FAIL",
            "ALL FAIL",
            (198, 32, 42),
            (255, 125, 130),
            (255, 255, 255),
        ),
        (
            "TS_PARTIAL",
            "PARTIAL",
            (178, 108, 22),
            (255, 200, 88),
            (255, 255, 255),
        ),
    ]
    w, h = 94, 26
    out = []
    for name, label, bg, border, fg in specs:
        img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        d.rounded_rectangle(
            [1, 1, w - 2, h - 2],
            radius=5,
            fill=bg + (255,),
            outline=border + (255,),
            width=2,
        )
        f = _font(12, True)
        bbox = d.textbbox((0, 0), label, font=f)
        tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
        d.text(
            ((w - tw) / 2 - bbox[0], (h - th) / 2 - bbox[1]),
            label,
            font=f,
            fill=fg + (255,),
        )
        out.append(
            _md5_asset(
                _png_bytes(img),
                "png",
                name,
                {
                    "bitmapResolution": 1,
                    "rotationCenterX": w // 2,
                    "rotationCenterY": h // 2,
                },
            )
        )
    return out


def make_manual_overlays() -> list[tuple[dict, bytes]]:
    w, h = 420, 176
    out = []

    done_specs = [
        (
            "OV_DONE_AUDIO",
            "D-MAN-1 COMPLETE",
            "AUDIO SEQUENCE FINISHED",
            "Verify WAV, MP3, OGG, mix, pitch & cutoff",
        ),
        (
            "OV_DONE_SPEECH",
            "D-MAN-2 COMPLETE",
            "SPEECH SEQUENCE FINISHED",
            "Verify local SharpVox/DECtalk, online TTS & chime",
        ),
        (
            "OV_DONE_ASK",
            "G-MAN-2 COMPLETE",
            "KEYBOARD PROMPTS FINISHED",
            "Verify ASCII, nums, punct, UTF-8 & cancel",
        ),
        (
            "OV_DONE_CLOUD",
            "H-MAN-1 COMPLETE",
            "CLOUD & TRANSLATE DONE",
            "Verify online translate & cloud variable write",
        ),
        (
            "OV_DONE_STRESS",
            "I-MAN-1 COMPLETE",
            "STRESS WORKLOAD FINISHED",
            "Verify smooth runtime & clean abort/reset",
        ),
    ]
    for name, tag, big_title, sub in done_specs:
        img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        d.rounded_rectangle(
            [2, 2, w - 3, h - 3],
            radius=12,
            fill=(14, 24, 38, 244),
            outline=(72, 232, 185, 255),
            width=3,
        )
        d.rounded_rectangle(
            [90, 12, w - 90, 36],
            radius=6,
            fill=(18, 128, 108, 255),
            outline=(120, 250, 215, 255),
            width=1,
        )
        f_tag = _font(13, True)
        tb = d.textbbox((0, 0), tag, font=f_tag)
        d.text(
            (
                (w - (tb[2] - tb[0])) / 2 - tb[0],
                24 - (tb[3] - tb[1]) / 2 - tb[1],
            ),
            tag,
            font=f_tag,
            fill=(255, 255, 255, 255),
        )

        f_big = _font(25, True)
        bb = d.textbbox((0, 0), big_title, font=f_big)
        d.text(
            (
                (w - (bb[2] - bb[0])) / 2 - bb[0],
                72 - (bb[3] - bb[1]) / 2 - bb[1],
            ),
            big_title,
            font=f_big,
            fill=(125, 255, 210, 255),
        )

        f_sub = _font(13, False)
        sb = d.textbbox((0, 0), sub, font=f_sub)
        d.text(
            (
                (w - (sb[2] - sb[0])) / 2 - sb[0],
                108 - (sb[3] - sb[1]) / 2 - sb[1],
            ),
            sub,
            font=f_sub,
            fill=(225, 235, 248, 255),
        )

        prompt = (
            "JUDGE:  [Click / A / 1] PASS  |  [X / 2] FAIL  |  [Y / 3] SKIP"
        )
        d.rounded_rectangle(
            [20, 132, w - 20, 164],
            radius=6,
            fill=(24, 42, 64, 255),
            outline=(120, 180, 255, 255),
            width=1,
        )
        f_p = _font(12, True)
        pb = d.textbbox((0, 0), prompt, font=f_p)
        d.text(
            (
                (w - (pb[2] - pb[0])) / 2 - pb[0],
                148 - (pb[3] - pb[1]) / 2 - pb[1],
            ),
            prompt,
            font=f_p,
            fill=(255, 235, 130, 255),
        )
        out.append(
            _md5_asset(
                _png_bytes(img),
                "png",
                name,
                {
                    "bitmapResolution": 1,
                    "rotationCenterX": w // 2,
                    "rotationCenterY": h // 2,
                },
            )
        )

    res_specs = [
        ("OV_RES_PASS", "PASS", (14, 78, 32), (95, 255, 145), (215, 255, 225)),
        (
            "OV_RES_FAIL",
            "FAIL",
            (98, 18, 24),
            (255, 105, 110),
            (255, 220, 220),
        ),
        ("OV_RES_SKIP", "SKIP", (92, 62, 14), (255, 208, 85), (255, 242, 205)),
        ("OV_RES_NA", "N/A", (42, 50, 64), (165, 182, 208), (225, 232, 245)),
    ]
    for name, big_word, bg, border, fg in res_specs:
        img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        d.rounded_rectangle(
            [2, 2, w - 3, h - 3],
            radius=12,
            fill=bg + (246,),
            outline=border + (255,),
            width=3,
        )
        f_top = _font(13, True)
        top_txt = "MANUAL TEST STATUS"
        tb = d.textbbox((0, 0), top_txt, font=f_top)
        d.text(
            (
                (w - (tb[2] - tb[0])) / 2 - tb[0],
                22 - (tb[3] - tb[1]) / 2 - tb[1],
            ),
            top_txt,
            font=f_top,
            fill=fg + (255,),
        )

        f_huge = _font(86, True)
        hb = d.textbbox((0, 0), big_word, font=f_huge)
        d.text(
            (
                (w - (hb[2] - hb[0])) / 2 - hb[0],
                88 - (hb[3] - hb[1]) / 2 - hb[1],
            ),
            big_word,
            font=f_huge,
            fill=(255, 255, 255, 255),
        )

        f_bot = _font(12, True)
        bot_txt = "[RT / Space] Next / Action   |   [Back / B] Category Menu"
        bb = d.textbbox((0, 0), bot_txt, font=f_bot)
        d.text(
            (
                (w - (bb[2] - bb[0])) / 2 - bb[0],
                152 - (bb[3] - bb[1]) / 2 - bb[1],
            ),
            bot_txt,
            font=f_bot,
            fill=fg + (255,),
        )
        out.append(
            _md5_asset(
                _png_bytes(img),
                "png",
                name,
                {
                    "bitmapResolution": 1,
                    "rotationCenterX": w // 2,
                    "rotationCenterY": h // 2,
                },
            )
        )

    return out


def make_summary_assets(
    roster: list[tuple[int, str, str, str, str]],
) -> dict[str, list[tuple[dict, bytes]]]:
    rows = []
    for slot, tid, kind, cat, desc in roster:
        w, h = 368, 22
        img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        d.rounded_rectangle(
            [1, 1, w - 2, h - 2],
            radius=4,
            fill=(28, 34, 48, 235),
            outline=(58, 74, 100, 255),
            width=1,
        )
        tag_bg = (30, 110, 175) if kind == "AUTO" else (140, 82, 32)
        d.rounded_rectangle([4, 3, 44, 19], radius=3, fill=tag_bg + (255,))
        d.text(
            (7, 5),
            "AUTO" if kind == "AUTO" else "MAN",
            font=_font(8, True),
            fill=(245, 250, 255, 255),
        )
        d.text(
            (48, 5),
            f"{tid}: {desc}",
            font=_font(9, True),
            fill=(235, 242, 252, 255),
        )
        rows.append(
            _md5_asset(
                _png_bytes(img),
                "png",
                f"Row_{slot}",
                {
                    "bitmapResolution": 1,
                    "rotationCenterX": w // 2,
                    "rotationCenterY": h // 2,
                },
            )
        )

    badges = []
    for code, label, bg, fg in [
        ("Badge_NONE", "NOT RUN", (68, 76, 94), (210, 220, 235)),
        ("Badge_PASS", "PASS", (32, 148, 66), (245, 255, 248)),
        ("Badge_FAIL", "FAIL", (195, 48, 48), (255, 245, 245)),
        ("Badge_SKIP", "SKIP", (180, 126, 26), (255, 250, 235)),
        ("Badge_NA", "N/A", (72, 82, 102), (220, 228, 240)),
    ]:
        w, h = 68, 20
        img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        d.rounded_rectangle(
            [1, 1, w - 2, h - 2],
            radius=4,
            fill=bg + (255,),
            outline=(230, 238, 248, 180),
            width=1,
        )
        f = _font(9, True)
        bbox = d.textbbox((0, 0), label, font=f)
        tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
        d.text(
            ((w - tw) / 2 - bbox[0], (h - th) / 2 - bbox[1]),
            label,
            font=f,
            fill=fg + (255,),
        )
        badges.append(
            _md5_asset(
                _png_bytes(img),
                "png",
                code,
                {
                    "bitmapResolution": 1,
                    "rotationCenterX": w // 2,
                    "rotationCenterY": h // 2,
                },
            )
        )

    digits = []
    for digit in range(10):
        w, h = 14, 16
        img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        d.rounded_rectangle(
            [1, 1, w - 2, h - 2],
            radius=3,
            fill=(22, 28, 40, 240),
            outline=(85, 115, 155, 255),
            width=1,
        )
        f = _font(10, True)
        s = str(digit)
        bbox = d.textbbox((0, 0), s, font=f)
        d.text(
            (
                (w - (bbox[2] - bbox[0])) / 2 - bbox[0],
                (h - (bbox[3] - bbox[1])) / 2 - bbox[1],
            ),
            s,
            font=f,
            fill=(242, 248, 255, 255),
        )
        digits.append(
            _md5_asset(
                _png_bytes(img),
                "png",
                f"D_{digit}",
                {
                    "bitmapResolution": 1,
                    "rotationCenterX": w // 2,
                    "rotationCenterY": h // 2,
                },
            )
        )

    n_pages = max(1, (len(roster) + 7) // 8)
    pages = []
    for p in range(1, n_pages + 1):
        w, h = 58, 16
        img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        d.rounded_rectangle(
            [1, 1, w - 2, h - 2],
            radius=4,
            fill=(32, 46, 70, 245),
            outline=(105, 165, 245, 255),
            width=1,
        )
        lbl = f"{p}/{n_pages}"
        f = _font(10, True)
        bbox = d.textbbox((0, 0), lbl, font=f)
        d.text(
            (
                (w - (bbox[2] - bbox[0])) / 2 - bbox[0],
                (h - (bbox[3] - bbox[1])) / 2 - bbox[1],
            ),
            lbl,
            font=f,
            fill=(245, 250, 255, 255),
        )
        pages.append(
            _md5_asset(
                _png_bytes(img),
                "png",
                f"Page_{p}",
                {
                    "bitmapResolution": 1,
                    "rotationCenterX": w // 2,
                    "rotationCenterY": h // 2,
                },
            )
        )

    return {"rows": rows, "badges": badges, "digits": digits, "pages": pages}


def make_svg_target(
    name: str, svg_text: str, cx: int, cy: int
) -> tuple[dict, bytes]:
    return _md5_asset(
        svg_text.encode("utf-8"),
        "svg",
        name,
        {"bitmapResolution": 1, "rotationCenterX": cx, "rotationCenterY": cy},
    )


def make_test_png_sprites() -> list[tuple[dict, bytes]]:
    assets = []

    img = Image.new("RGBA", (64, 64), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.rectangle([2, 2, 31, 31], fill=(235, 50, 50, 255))
    d.rectangle([32, 2, 61, 31], fill=(50, 210, 75, 255))
    d.rectangle([2, 32, 31, 61], fill=(50, 125, 245, 255))
    d.rectangle([32, 32, 61, 61], fill=(245, 210, 40, 180))
    d.ellipse(
        [16, 16, 48, 48],
        fill=(255, 255, 255, 130),
        outline=(255, 255, 255, 255),
        width=2,
    )
    d.text((19, 25), "PNG", font=_font(12, True), fill=(15, 20, 30, 255))
    assets.append(
        _md5_asset(
            _png_bytes(img),
            "png",
            "PNG_AlphaCal",
            {
                "bitmapResolution": 1,
                "rotationCenterX": 32,
                "rotationCenterY": 32,
            },
        )
    )

    img2 = Image.new("RGBA", (32, 32), (255, 0, 0, 255))
    d2 = ImageDraw.Draw(img2)
    d2.rectangle([0, 0, 31, 31], outline=(255, 255, 255, 255), width=1)
    assets.append(
        _md5_asset(
            _png_bytes(img2),
            "png",
            "PNG_SolidRed",
            {
                "bitmapResolution": 1,
                "rotationCenterX": 16,
                "rotationCenterY": 16,
            },
        )
    )

    img3 = Image.new("RGBA", (18, 18), (0, 0, 0, 0))
    d3 = ImageDraw.Draw(img3)
    d3.rectangle(
        [1, 1, 16, 16],
        fill=(0, 255, 0, 255),
        outline=(255, 255, 255, 255),
        width=1,
    )
    assets.append(
        _md5_asset(
            _png_bytes(img3),
            "png",
            "PNG_GreenPatch",
            {
                "bitmapResolution": 1,
                "rotationCenterX": 9,
                "rotationCenterY": 9,
            },
        )
    )

    svg_arrow = (
        '<svg xmlns="http://www.w3.org/2000/svg" width="52" height="52" '
        'viewBox="0 0 52 52">\n  <circle cx="26" cy="26" r="23" '
        'fill="#1e88e5" stroke="#ffffff" stroke-width="2"/>\n  <polygon '
        'points="42,26 18,13 24,26 18,39" fill="#ffeb3b" '
        'stroke="#0d1b2a" stroke-width="1.5"/>\n  <circle cx="26" cy="26" '
        'r="3" fill="#ff3d00"/>\n</svg>'
    )
    assets.append(make_svg_target("SVG_ArrowCentered", svg_arrow, 26, 26))

    svg_pivot = (
        '<svg xmlns="http://www.w3.org/2000/svg" width="68" height="34" '
        'viewBox="0 0 68 34">\n  <rect x="4" y="12" width="60" '
        'height="10" rx="3" fill="#ab47bc" stroke="#ffffff" '
        'stroke-width="1.5"/>\n  <circle cx="10" cy="17" r="7" '
        'fill="#ffca28" stroke="#000000" stroke-width="1.5"/>\n  <circle '
        'cx="10" cy="17" r="2" fill="#d50000"/>\n  <polygon points="64,17 '
        '52,8 52,26" fill="#69f0ae"/>\n</svg>'
    )
    assets.append(make_svg_target("SVG_PivotOffcenter", svg_pivot, 10, 17))

    svg_wheel = (
        '<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64" '
        'viewBox="0 0 64 64">\n  <rect x="2" y="2" width="60" height="60" '
        'rx="8" fill="#212121" stroke="#ffffff" stroke-width="2"/>\n  '
        '<path d="M32,32 L32,6 A26,26 0 0,1 58,32 Z" fill="#ef5350"/>\n  '
        '<path d="M32,32 L58,32 A26,26 0 0,1 32,58 Z" fill="#66bb6a"/>\n  '
        '<path d="M32,32 L32,58 A26,26 0 0,1 6,32 Z" fill="#42a5f5"/>\n  '
        '<path d="M32,32 L6,32 A26,26 0 0,1 32,6 Z" fill="#ffee58"/>\n  '
        '<circle cx="32" cy="32" r="7" fill="#ffffff"/>\n</svg>'
    )
    assets.append(make_svg_target("SVG_EffectWheel", svg_wheel, 32, 32))

    svg_box = (
        '<svg xmlns="http://www.w3.org/2000/svg" width="96" height="36" '
        'viewBox="0 0 96 36">\n  <rect x="2" y="2" width="92" height="32" '
        'rx="7" fill="#1e88e5" stroke="#ffffff" stroke-width="2"/>\n  '
        '<text x="48" y="22" font-family="sans-serif" font-size="11" '
        'font-weight="bold" fill="#ffffff" text-anchor="middle">Click / '
        "Drag</text>\n</svg>"
    )
    assets.append(make_svg_target("SVG_DragClickBox", svg_box, 48, 18))

    # --- Deterministic Graphical Effect Calibration Assets ---
    img_gray = Image.new("RGBA", (32, 32), (128, 128, 128, 255))
    assets.append(
        _md5_asset(
            _png_bytes(img_gray),
            "png",
            "PNG_SolidGray",
            {
                "bitmapResolution": 1,
                "rotationCenterX": 16,
                "rotationCenterY": 16,
            },
        )
    )

    img_blue = Image.new("RGBA", (32, 32), (0, 0, 255, 255))
    assets.append(
        _md5_asset(
            _png_bytes(img_blue),
            "png",
            "PNG_SolidBlue",
            {
                "bitmapResolution": 1,
                "rotationCenterX": 16,
                "rotationCenterY": 16,
            },
        )
    )

    img_probe = Image.new("RGBA", (2, 2), (16, 16, 16, 255))
    assets.append(
        _md5_asset(
            _png_bytes(img_probe),
            "png",
            "PNG_FxProbe",
            {
                "bitmapResolution": 1,
                "rotationCenterX": 1,
                "rotationCenterY": 1,
            },
        )
    )

    # 64x64 4-quadrant calibration card with 4px transparent outer border
    # (center 32,32)
    img_quad = Image.new("RGBA", (64, 64), (0, 0, 0, 0))
    dq = ImageDraw.Draw(img_quad)
    dq.rectangle([4, 4, 31, 31], fill=(255, 0, 0, 255))
    dq.rectangle([32, 4, 59, 31], fill=(0, 255, 0, 255))
    dq.rectangle([4, 32, 31, 59], fill=(0, 0, 255, 255))
    dq.rectangle([32, 32, 59, 59], fill=(255, 255, 0, 255))
    assets.append(
        _md5_asset(
            _png_bytes(img_quad),
            "png",
            "PNG_FxQuad",
            {
                "bitmapResolution": 1,
                "rotationCenterX": 32,
                "rotationCenterY": 32,
            },
        )
    )

    # 64x64 split band for Pixelate quantization checks (red [0,32), green
    # [32,36), blue [36,64))
    img_split = Image.new("RGBA", (64, 64), (0, 0, 255, 255))
    ds = ImageDraw.Draw(img_split)
    ds.rectangle([0, 0, 31, 63], fill=(255, 0, 0, 255))
    ds.rectangle([32, 0, 35, 63], fill=(0, 255, 0, 255))
    assets.append(
        _md5_asset(
            _png_bytes(img_split),
            "png",
            "PNG_FxSplitBand",
            {
                "bitmapResolution": 1,
                "rotationCenterX": 32,
                "rotationCenterY": 32,
            },
        )
    )

    # 64x64 radial rings for Fisheye distortion checks: inner blue (len<0.35),
    # outer red (0.35..0.90), transparent rim
    img_rad = Image.new("RGBA", (64, 64), (0, 0, 0, 0))
    px_rad = img_rad.load()
    for py in range(64):
        for px in range(64):
            nx = (px + 0.5 - 32.0) / 32.0
            ny = (py + 0.5 - 32.0) / 32.0
            rad_len = math.hypot(nx, ny)
            if rad_len < 0.35:
                px_rad[px, py] = (0, 0, 255, 255)
            elif rad_len <= 0.90:
                px_rad[px, py] = (255, 0, 0, 255)
    assets.append(
        _md5_asset(
            _png_bytes(img_rad),
            "png",
            "PNG_FxRadial",
            {
                "bitmapResolution": 1,
                "rotationCenterX": 32,
                "rotationCenterY": 32,
            },
        )
    )

    # 96x96 High-contrast manual visual validation target: grid, concentric
    # rings, radial spokes, transparent cutouts
    svg_grid = (
        '<svg xmlns="http://www.w3.org/2000/svg" width="96" height="96" '
        'viewBox="0 0 96 96">\n  <rect x="8" y="8" width="80" height="80" '
        'rx="18" fill="#182030" stroke="#ffffff" stroke-width="2"/>\n  '
        '<rect x="14" y="14" width="34" height="34" rx="6" '
        'fill="#ff3b30"/>\n  <rect x="48" y="14" width="34" height="34" '
        'rx="6" fill="#34c759"/>\n  <rect x="14" y="48" width="34" '
        'height="34" rx="6" fill="#0a84ff"/>\n  <rect x="48" y="48" '
        'width="34" height="34" rx="6" fill="#ffd60a"/>\n  <line x1="48" '
        'y1="8" x2="48" y2="88" stroke="#ffffff" stroke-width="2"/>\n  '
        '<line x1="8" y1="48" x2="88" y2="48" stroke="#ffffff" '
        'stroke-width="2"/>\n  <line x1="16" y1="16" x2="80" y2="80" '
        'stroke="#000000" stroke-width="2"/>\n  <line x1="80" y1="16" '
        'x2="16" y2="80" stroke="#000000" stroke-width="2"/>\n  <circle '
        'cx="48" cy="48" r="36" fill="none" stroke="#ffffff" '
        'stroke-width="2.5"/>\n  <circle cx="48" cy="48" r="22" '
        'fill="none" stroke="#000000" stroke-width="2.5"/>\n  <circle '
        'cx="48" cy="48" r="10" fill="#ffffff" stroke="#111111" '
        'stroke-width="2"/>\n</svg>'
    )
    assets.append(make_svg_target("SVG_FxRefGrid", svg_grid, 48, 48))
    return assets


def _wav_pcm16(
    stereo: bool,
    duration_s: float,
    left_hz: float,
    right_hz: float = 0.0,
    rate: int = 22050,
) -> bytes:
    buf = io.BytesIO()
    nframes = int(rate * duration_s)
    channels = 2 if stereo else 1
    with wave.open(buf, "wb") as wf:
        wf.setnchannels(channels)
        wf.setsampwidth(2)
        wf.setframerate(rate)
        frames = bytearray()
        for i in range(nframes):
            env = min(1.0, i / 180.0, (nframes - 1 - i) / 280.0)
            s_l = int(
                14000 * env * math.sin(2.0 * math.pi * left_hz * i / rate)
            )
            if stereo:
                s_r = int(
                    14000 * env * math.sin(2.0 * math.pi * right_hz * i / rate)
                )
                frames += struct.pack("<hh", s_l, s_r)
            else:
                frames += struct.pack("<h", s_l)
        wf.writeframes(bytes(frames))
    return buf.getvalue()


def make_audio_assets() -> list[tuple[dict, bytes]]:
    repo_assets = (
        Path(__file__).resolve().parents[2]
        / "build/xbox360-hardware-test-suite"
    )
    # Reuse synthesized MP3/OGG from repo asset gen if available, else
    # synthesize cleanly via sound assets
    mp3_bytes = b""
    ogg_bytes = b""
    unpacked_ref = repo_assets / "Xbox360HardwareTestSuite"
    if unpacked_ref.exists():
        # Locate reference mp3/ogg cleanly without modifying ref
        import json

        pjson = json.loads((unpacked_ref / "project.json").read_text())
        for t in pjson["targets"]:
            for s in t.get("sounds", []):
                if s["name"] == "snd_mp3":
                    mp3_bytes = (unpacked_ref / s["md5ext"]).read_bytes()
                elif s["name"] == "snd_ogg":
                    ogg_bytes = (unpacked_ref / s["md5ext"]).read_bytes()

    wav_mono = _wav_pcm16(False, 0.35, 523.25)
    wav_stereo = _wav_pcm16(True, 0.50, 440.0, 659.25)
    out = [
        _md5_asset(
            wav_mono,
            "wav",
            "snd_wav_mono",
            {"rate": 22050, "sampleCount": 7717},
        ),
        _md5_asset(
            wav_stereo,
            "wav",
            "snd_wav_stereo",
            {"rate": 22050, "sampleCount": 11025},
        ),
    ]
    if mp3_bytes:
        out.append(
            _md5_asset(
                mp3_bytes,
                "mp3",
                "snd_mp3",
                {"rate": 22050, "sampleCount": 9922},
            )
        )
    else:
        out.append(
            _md5_asset(
                wav_mono,
                "wav",
                "snd_mp3",
                {"rate": 22050, "sampleCount": 7717},
            )
        )
    if ogg_bytes:
        out.append(
            _md5_asset(
                ogg_bytes,
                "ogg",
                "snd_ogg",
                {"rate": 22050, "sampleCount": 11025},
            )
        )
    else:
        out.append(
            _md5_asset(
                wav_stereo,
                "wav",
                "snd_ogg",
                {"rate": 22050, "sampleCount": 11025},
            )
        )
    return out


CAT_G_LEDS = [
    (-204, 108, "A"),
    (-154, 108, "B"),
    (-104, 108, "X"),
    (-54, 108, "Y"),
    (-4, 108, "LB"),
    (46, 108, "RB"),
    (102, 108, "ANY"),
    (-204, 62, "UP"),
    (-154, 62, "DN"),
    (-104, 62, "LT"),
    (-54, 62, "RT"),
    (-4, 62, "SPC"),
    (46, 62, "ENT"),
    (102, 62, "PTR"),
]
