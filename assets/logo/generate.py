#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = ["fonttools==4.66.1", "skia-pathops==0.9.2"]
# ///
"""Builds assets/fonts/PlayerHub.ttf from logo.svg, discord.svg, kofi.svg, the icons, and the cursor.

The overlay draws the logos and icons as glyphs of this font, so Dear ImGui
rasterizes them at any size: U+E000 is the white letters and U+E001 the orange
bar with the black scratches cut out of it, U+E002 the Discord symbol scaled to
the same height, U+E00E the Ko-fi cup and U+E00F its heart, also at that height,
the ICONS at U+E003, U+E004, U+E008 to U+E00D, and U+E021 to U+E032, each scaled so
its SVG height is the em, and the CURSORS from ../cursor/, one glyph per fill:
U+E005 to U+E007 the normal cursor's dark outline, light band, and its ring's
opaque centre, then the move, resize, and text cursors from U+E010. Run it with
`uv run --script`.

An icon SVG holds paths filled or stroked (round caps and joins) in black or
white, painted in order: black adds to the glyph and white cuts it away, so the
SVG looks like the glyph in a browser.
"""

import math
import pathlib
import xml.etree.ElementTree as ElementTree

import pathops
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.misc.transform import Transform
from fontTools.svgLib.path import parse_path

HERE = pathlib.Path(__file__).resolve().parent
SOURCE = HERE / "logo.svg"
DISCORD_SOURCE = HERE / "discord.svg"
KOFI_SOURCE = HERE / "kofi.svg"
ICONS_DIRECTORY = HERE.parent / "icons"
ICONS = {
    0xE003: "muted.svg",
    0xE004: "vanished.svg",
    0xE008: "microphone.svg",
    0xE009: "close.svg",
    0xE00A: "reset.svg",
    0xE00B: "person.svg",
    0xE00C: "speaker.svg",
    0xE00D: "location.svg",
    0xE021: "leader.svg",
    0xE022: "offline.svg",
    0xE023: "down.svg",
    0xE024: "race-altmer.svg",
    0xE025: "race-argonian.svg",
    0xE026: "race-bosmer.svg",
    0xE027: "race-breton.svg",
    0xE028: "race-dunmer.svg",
    0xE029: "race-imperial.svg",
    0xE02A: "race-khajiit.svg",
    0xE02B: "race-nord.svg",
    0xE02C: "race-orc.svg",
    0xE02D: "race-redguard.svg",
    0xE02E: "race-unknown.svg",
    0xE02F: "level.svg",
    0xE030: "submenu.svg",
    0xE031: "enter.svg",
    0xE032: "distance.svg",
}
CURSOR_DIRECTORY = HERE.parent / "cursor"
# The normal cursor's SVG height is the em; the others share its scale. Each SVG's
# origin is the hot spot, and the glyphs put it at their top left. The resize glyphs
# are resize.svg turned clockwise on screen by the given degrees.
CURSOR_HEIGHT_SOURCE = "cursor.svg"
CURSORS = (
    ("cursor.svg", 0, "", {0xE005: "outline", 0xE006: "band", 0xE007: "centre"}),
    ("move.svg", 0, "move", {0xE010: "outline", 0xE011: "band", 0xE012: "centre"}),
    ("resize.svg", 0, "resize_ew", {0xE013: "outline", 0xE014: "band", 0xE015: "centre"}),
    ("resize.svg", 90, "resize_ns", {0xE016: "outline", 0xE017: "band", 0xE018: "centre"}),
    ("resize.svg", -45, "resize_nesw", {0xE019: "outline", 0xE01A: "band", 0xE01B: "centre"}),
    ("resize.svg", 45, "resize_nwse", {0xE01C: "outline", 0xE01D: "band", 0xE01E: "centre"}),
    ("text.svg", 0, "text", {0xE01F: "outline", 0xE020: "band"}),
)
OUTPUT = HERE.parent / "fonts" / "PlayerHub.ttf"

LETTERS = "white"
BAR = "#ff9000"
SCRATCHES = "black"
DISCORD = "#5865f2"
KOFI_CUP = "#ffffff"
KOFI_HEART = "#ff6433"

# TrueType coordinates are integers; four units per SVG unit keep rounding
# under a tenth of a pixel at any size the window draws.
SCALE = 4
# Stroke conics become quadratics within this many SVG units.
ICON_CONIC_TOLERANCE = 0.01
# Curves become quadratic within this many font units.
MAXIMUM_ERROR = 1.0
# The scale `Interface/cursormenu.swf` places the game's cursor at (mc_Cursor's
# matrix, 16.16 fixed point), so the glyphs have its proportions on screen.
CURSOR_PLACEMENT = (0.619049072265625, 0.6341552734375)


def read_paths(source, fills):
    root = ElementTree.parse(source).getroot()
    width, height = (float(root.get(name)) for name in ("width", "height"))
    paths = {}
    for element in root.iter("{http://www.w3.org/2000/svg}path"):
        fill = element.get("fill", "").lower()
        if element.get("transform") or element.get("fill-rule") not in (None, "nonzero"):
            raise SystemExit(f"{source.name}: only untransformed nonzero paths are supported")
        path = pathops.Path()
        parse_path(element.get("d"), path.getPen())
        paths.setdefault(fill, []).append(path)
    unknown = set(paths) - fills
    if unknown:
        raise SystemExit(f"{source.name}: unexpected fills {sorted(unknown)}")
    return width, height, paths


def read_icon(source):
    root = ElementTree.parse(source).getroot()
    width, height = (float(root.get(name)) for name in ("width", "height"))
    glyph = pathops.Path()
    for element in root.iter("{http://www.w3.org/2000/svg}path"):
        if element.get("transform") or element.get("fill-rule") not in (None, "nonzero"):
            raise SystemExit(f"{source.name}: only untransformed nonzero paths are supported")
        fill = element.get("fill", root.get("fill", "black")).lower()
        stroke = element.get("stroke", root.get("stroke", "none")).lower()
        if (fill == "none") == (stroke == "none") or {fill, stroke} - {"black", "white", "none"}:
            raise SystemExit(f"{source.name}: a path is either filled or stroked, in black or white")
        for name in ("stroke-linecap", "stroke-linejoin"):
            if stroke != "none" and element.get(name, root.get(name)) != "round":
                raise SystemExit(f"{source.name}: strokes need {name}=\"round\"")
        path = pathops.Path()
        parse_path(element.get("d"), path.getPen())
        if stroke != "none":
            path.stroke(float(element.get("stroke-width", root.get("stroke-width", "1"))),
                pathops.LineCap.ROUND_CAP, pathops.LineJoin.ROUND_JOIN, 4)
            # Round caps and joins come out as conics, which the path operations reject.
            path.convertConicsToQuads(ICON_CONIC_TOLERANCE)
        color = stroke if stroke != "none" else fill
        operation = pathops.PathOp.UNION if color == "black" else pathops.PathOp.DIFFERENCE
        glyph = pathops.op(glyph, path, operation)
    return width, height, glyph


def read_cursor(source, layers):
    root = ElementTree.parse(source).getroot()
    left, top, width, height = (float(value) for value in root.get("viewBox").split())
    paths = {}
    for element in root.iter("{http://www.w3.org/2000/svg}path"):
        if element.get("transform") or element.get("fill-rule") != "evenodd":
            raise SystemExit(f"{source.name}: only untransformed evenodd paths are supported")
        path = pathops.Path(fillType=pathops.FillType.EVEN_ODD)
        parse_path(element.get("d"), path.getPen())
        # Even-odd regions become contours that TrueType's nonzero rule fills the same.
        path.simplify(fix_winding=True)
        paths[element.get("id")] = path
    if set(paths) != set(layers):
        raise SystemExit(f"{source.name}: expected paths {sorted(layers)}, found {sorted(paths)}")
    return left + width, height, paths


def flip(path, height, scale=SCALE, scale_x=None):
    flipped = pathops.Path()
    scale_x = scale if scale_x is None else scale_x
    path.draw(TransformPen(flipped.getPen(), (scale_x, 0, 0, -scale, 0, height * scale)))
    # TrueType fills nonzero; outer contours run clockwise by convention.
    flipped.simplify(clockwise=True)
    return flipped


def to_glyph(path):
    pen = TTGlyphPen(None)
    path.draw(Cu2QuPen(pen, MAXIMUM_ERROR, reverse_direction=False))
    return pen.glyph()


def main():
    width, height, paths = read_paths(SOURCE, {LETTERS, BAR, SCRATCHES})
    letters = pathops.Path()
    pathops.union(paths[LETTERS], letters.getPen())
    bar = pathops.Path()
    pathops.difference(paths[BAR], paths.get(SCRATCHES, []), bar.getPen())

    advance = round(width * SCALE)
    em = round(height * SCALE)

    discord_width, discord_height, discord_paths = read_paths(DISCORD_SOURCE, {DISCORD})
    discord = pathops.Path()
    pathops.union(discord_paths[DISCORD], discord.getPen())
    discord_scale = em / discord_height
    kofi_width, kofi_height, kofi_paths = read_paths(KOFI_SOURCE, {KOFI_CUP, KOFI_HEART})
    kofi_layers = {}
    for name, fill in (("kofi", KOFI_CUP), ("kofiheart", KOFI_HEART)):
        kofi_layers[name] = pathops.Path()
        pathops.union(kofi_paths[fill], kofi_layers[name].getPen())
    kofi_scale = em / kofi_height
    glyphs = {
        ".notdef": TTGlyphPen(None).glyph(),
        "space": TTGlyphPen(None).glyph(),
        "letters": to_glyph(flip(letters, height)),
        "bar": to_glyph(flip(bar, height)),
        "discord": to_glyph(flip(discord, discord_height, discord_scale)),
    }
    for name, layer in kofi_layers.items():
        glyphs[name] = to_glyph(flip(layer, kofi_height, kofi_scale))
    advances = {name: advance for name in glyphs}
    advances["discord"] = round(discord_width * discord_scale)
    # The cup and its heart share an origin and an advance, so drawing both at one position stacks them.
    advances["kofi"] = advances["kofiheart"] = round(kofi_width * kofi_scale)
    characters = {
        0x20: "space", 0xE000: "letters", 0xE001: "bar", 0xE002: "discord", 0xE00E: "kofi", 0xE00F: "kofiheart"
    }
    for character, file in ICONS.items():
        icon_width, icon_height, icon = read_icon(ICONS_DIRECTORY / file)
        name = pathlib.Path(file).stem
        icon_scale = em / icon_height
        glyphs[name] = to_glyph(flip(icon, icon_height, icon_scale))
        advances[name] = round(icon_width * icon_scale)
        characters[character] = name

    # A font size in pixels is the normal cursor's height and the text position a
    # cursor's hot spot.
    cursor_height = read_cursor(CURSOR_DIRECTORY / CURSOR_HEIGHT_SOURCE, CURSORS[0][3].values())[1]
    cursor_scale = em / cursor_height
    cursor_scale_x = cursor_scale * CURSOR_PLACEMENT[0] / CURSOR_PLACEMENT[1]
    for file, degrees, prefix, layers in CURSORS:
        cursor_right, _, cursor = read_cursor(CURSOR_DIRECTORY / file, layers.values())
        turn = Transform().rotate(math.radians(degrees))
        for character, layer in layers.items():
            name = f"{prefix}_{layer}" if prefix else layer
            turned = pathops.Path()
            cursor[layer].draw(TransformPen(turned.getPen(), turn))
            glyphs[name] = to_glyph(flip(turned, em / cursor_scale, cursor_scale, cursor_scale_x))
            advances[name] = max(0, round(cursor_right * cursor_scale_x))
            characters[character] = name

    # The em is the logo's height, so a font size in pixels is its height.
    builder = FontBuilder(em, isTTF=True)
    builder.setupGlyphOrder(list(glyphs))
    builder.setupCharacterMap(characters)
    builder.setupGlyf(glyphs)
    glyf = builder.font["glyf"]
    builder.setupHorizontalMetrics({name: (advances[name], getattr(glyf[name], "xMin", 0)) for name in glyphs})
    builder.setupHorizontalHeader(ascent=em, descent=0)
    builder.setupNameTable({"familyName": "PlayerHub", "styleName": "Regular"})
    builder.setupOS2(
        sTypoAscender=em, sTypoDescender=0, sTypoLineGap=0, usWinAscent=em, usWinDescent=0
    )
    builder.setupPost()
    # A fixed timestamp makes the file the same on every run.
    builder.updateHead(created=0, modified=0)
    builder.font.recalcTimestamp = False
    builder.save(OUTPUT)
    print(f"{OUTPUT.relative_to(HERE.parent.parent)}: {advance}x{em} units")


if __name__ == "__main__":
    main()
