# Generator for the gramvanity "address tail" logo (••▮) + vectorized Geist 700 wordmark.
# Run: python docs/assets/brand/gen.py
# Requires: Pillow, fontTools.
import io
import pathlib
import re
import sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent.parent
PYLIB = ROOT / "temp" / "logo" / ".pylib"
if PYLIB.exists():
    sys.path.insert(0, str(PYLIB))

from PIL import Image, ImageDraw, ImageFont
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont
from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.boundsPen import BoundsPen
from fontTools.pens.transformPen import TransformPen

OUT_SVG, OUT_PNG = HERE / "svg", HERE / "png"
OUT_SVG.mkdir(exist_ok=True)
OUT_PNG.mkdir(exist_ok=True)

GEIST_VAR = ROOT / "ui" / "web" / "fonts" / "Geist-Variable.ttf"

K, W, C = "#000000", "#ffffff", "#eb8e7c"
THEMES = {"dark": (K, W), "light": (W, K)}  # (background, foreground); accent is always coral

# Master 512 and pixel-fitted small sizes: every edge lands on a whole pixel, gaps >= 2 px.
GRIDS = {
    512: dict(tile_rx=112, shapes=[("dot", 118, 256, 36), ("dot", 230, 256, 36),
                                   ("bar", 302, 136, 128, 240, 32)]),
    32: dict(tile_rx=7, shapes=[("dot", 7, 16, 2), ("dot", 14, 16, 2),
                                ("bar", 19, 8, 8, 16, 2)]),
    24: dict(tile_rx=5.5, shapes=[("dot", 5, 12, 2), ("dot", 11, 12, 2),
                                  ("bar", 15, 6, 6, 12, 1.5)]),
    16: dict(tile_rx=3.5, shapes=[("dot", 3, 8, 1), ("dot", 7, 8, 1),
                                  ("bar", 10, 4, 4, 8, 1)]),
}

# Header glyph (tight 20x16 viewBox, no tile) for the UI topbar slot.
HEADER = [("dot", 2, 8, 2), ("dot", 9, 8, 2), ("bar", 14, 0, 6, 16, 1.5)]


def ensure_static_geist_700():
    tt = TTFont(str(GEIST_VAR))
    if "fvar" in tt:
        static = instantiateVariableFont(tt, {"wght": 700}, inplace=False)
        buf = io.BytesIO()
        static.save(buf)
        data = buf.getvalue()
        return TTFont(io.BytesIO(data)), data
    return tt, GEIST_VAR.read_bytes()


def shapes_svg(shapes, fg, bar_class=None):
    out = []
    for s in shapes:
        if s[0] == "dot":
            out.append(f'<circle cx="{s[1]}" cy="{s[2]}" r="{s[3]}" fill="{fg}"/>')
        else:
            cls = f' class="{bar_class}"' if bar_class else ""
            out.append(f'<rect{cls} x="{s[1]}" y="{s[2]}" width="{s[3]}" height="{s[4]}" rx="{s[5]}" fill="{C}"/>')
    return "".join(out)


def mark_svg(size, bg, fg, tile=True):
    g = GRIDS[size]
    back = f'<rect width="{size}" height="{size}" rx="{g["tile_rx"]}" fill="{bg}"/>' if tile else ""
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {size} {size}" '
            f'width="{size}" height="{size}">{back}{shapes_svg(g["shapes"], fg)}</svg>\n')


def draw_mark(img, size, ox, oy, scale, bg, fg, tile=True):
    d = ImageDraw.Draw(img)
    g = GRIDS[size]
    if tile:
        d.rounded_rectangle([ox, oy, ox + size * scale - 1, oy + size * scale - 1],
                            radius=g["tile_rx"] * scale, fill=bg)
    for s in g["shapes"]:
        if s[0] == "dot":
            _, cx, cy, r = s
            d.ellipse([ox + (cx - r) * scale, oy + (cy - r) * scale,
                       ox + (cx + r) * scale - 1, oy + (cy + r) * scale - 1], fill=fg)
        else:
            _, x, y, w, h, rx = s
            d.rounded_rectangle([ox + x * scale, oy + y * scale,
                                 ox + (x + w) * scale - 1, oy + (y + h) * scale - 1],
                                radius=rx * scale, fill=C)


def mark_png(size, px, bg, fg, tile=True, ss=8):
    big = px * ss
    img = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    draw_mark(img, size, 0, 0, big / size, bg, fg, tile)
    return img.resize((px, px), Image.LANCZOS)


def best_grid(px):
    return 16 if px <= 16 else 24 if px <= 24 else 32 if px <= 40 else 512


def geist_pil(font_bytes, px, wght=None):
    f = ImageFont.truetype(io.BytesIO(font_bytes), px)
    if wght is not None:
        try:
            f.set_variation_by_axes([wght])
        except Exception:
            pass
    return f


def build_gpos_kern_map(tt):
    """Extract PairPos kerning adjustments (format 1 & 2) from GPOS."""
    kern = {}
    if "GPOS" not in tt:
        return kern
    gpos = tt["GPOS"].table
    if not gpos.FeatureList or not gpos.LookupList:
        return kern
    lookup_idxs = set()
    for fr in gpos.FeatureList.FeatureRecord:
        if fr.FeatureTag == "kern":
            lookup_idxs.update(fr.Feature.LookupListIndex)
    for li in sorted(lookup_idxs):
        lookup = gpos.LookupList.Lookup[li]
        for st in lookup.SubTable:
            if st.LookupType == 9:
                st = st.ExtSubTable
            if st.LookupType != 2:
                continue
            if st.Format == 1:
                cov = st.Coverage.glyphs
                for i, ps in enumerate(st.PairSet):
                    g1 = cov[i]
                    for pvr in ps.PairValueRecord:
                        val = pvr.Value1.XAdvance if pvr.Value1 and pvr.Value1.XAdvance else 0
                        if val:
                            kern[(g1, pvr.SecondGlyph)] = kern.get((g1, pvr.SecondGlyph), 0) + val
            elif st.Format == 2:
                cov = set(st.Coverage.glyphs)
                c1_map = {g: c for g, c in st.ClassDef1.classDefs.items() if g in cov}
                c2_map = st.ClassDef2.classDefs
                g_by_c1 = {}
                for g in cov:
                    g_by_c1.setdefault(c1_map.get(g, 0), []).append(g)
                g_by_c2 = {}
                for g in tt.getGlyphOrder():
                    g_by_c2.setdefault(c2_map.get(g, 0), []).append(g)
                for c1, rec1 in enumerate(st.Class1Record):
                    gs1 = g_by_c1.get(c1, [])
                    if not gs1:
                        continue
                    for c2, rec2 in enumerate(rec1.Class2Record):
                        val = rec2.Value1.XAdvance if rec2.Value1 and rec2.Value1.XAdvance else 0
                        if not val:
                            continue
                        for g1 in gs1:
                            for g2 in g_by_c2.get(c2, []):
                                kern[(g1, g2)] = kern.get((g1, g2), 0) + val
    return kern


def text_to_svg_path(tt, text, font_size, tracking_em=-0.025, kern_map=None):
    """Return (path_d, bounds(x0, y0, x1, y1), x_height_px) in SVG coords (y down, baseline=0)."""
    upem = tt["head"].unitsPerEm
    scale = font_size / upem
    cmap = tt.getBestCmap()
    gs = tt.getGlyphSet()
    hmtx = tt["hmtx"].metrics
    kern_map = kern_map or {}

    xbp = BoundsPen(gs)
    gs[cmap[ord("x")]].draw(xbp)
    x_h = xbp.bounds[3] * scale

    min_x, min_y, max_x, max_y = 1e9, 1e9, -1e9, -1e9
    cursor_u = 0.0
    prev_gn = None
    track_u = tracking_em * upem

    for ch in text:
        gn = cmap[ord(ch)]
        if prev_gn is not None:
            cursor_u += kern_map.get((prev_gn, gn), 0) + track_u
        adv_u, _ = hmtx[gn]
        bp = BoundsPen(gs)
        tbp = TransformPen(bp, (scale, 0, 0, -scale, cursor_u * scale, 0))
        gs[gn].draw(tbp)
        if bp.bounds:
            min_x = min(min_x, bp.bounds[0])
            min_y = min(min_y, bp.bounds[1])
            max_x = max(max_x, bp.bounds[2])
            max_y = max(max_y, bp.bounds[3])
        cursor_u += adv_u
        prev_gn = gn

    parts = []
    cursor_u = 0.0
    prev_gn = None
    for ch in text:
        gn = cmap[ord(ch)]
        if prev_gn is not None:
            cursor_u += kern_map.get((prev_gn, gn), 0) + track_u
        adv_u, _ = hmtx[gn]
        pen = SVGPathPen(gs)
        tpen = TransformPen(pen, (scale, 0, 0, -scale, cursor_u * scale - min_x, 0))
        gs[gn].draw(tpen)
        d_str = pen.getCommands()
        if d_str:
            parts.append(d_str)
        cursor_u += adv_u
        prev_gn = gn

    def fmt_num(m):
        v = float(m.group(0))
        s = f"{v:.1f}"
        return s[:-2] if s.endswith(".0") else s

    clean_d = re.sub(r"-?\d+\.\d+", fmt_num, "".join(parts))
    return clean_d, (0.0, min_y, max_x - min_x, max_y), x_h


def draw_text_pil_kerned(draw, x, baseline_y, text, font, tt, kern_map, fill, tracking_em=-0.025):
    upem = tt["head"].unitsPerEm
    scale = font.size / upem
    cmap = tt.getBestCmap()
    hmtx = tt["hmtx"].metrics
    track_u = tracking_em * upem
    cur_u = 0.0
    prev_gn = None
    for ch in text:
        gn = cmap[ord(ch)]
        if prev_gn is not None:
            cur_u += kern_map.get((prev_gn, gn), 0) + track_u
        adv_u, _ = hmtx[gn]
        draw.text((x + cur_u * scale, baseline_y), ch, font=font, fill=fill, anchor="ls")
        cur_u += adv_u
        prev_gn = gn


def main():
    tt, geist_700_bytes = ensure_static_geist_700()
    kern_map = build_gpos_kern_map(tt)
    print(f"Static Geist 700 ready ({len(geist_700_bytes)} bytes), kern pairs: {len(kern_map)}")

    for name, (bg, fg) in THEMES.items():
        for size in GRIDS:
            (OUT_SVG / f"mark-{size}-{name}.svg").write_text(mark_svg(size, bg, fg), "utf-8")
        (OUT_SVG / f"mark-glyph-on-{name}.svg").write_text(mark_svg(512, bg, fg, tile=False), "utf-8")
        for px in (16, 24, 32, 48, 64, 128, 180, 192, 256, 512, 1024):
            mark_png(best_grid(px), px, bg, fg).save(OUT_PNG / f"icon-{px}-{name}.png")

    (OUT_SVG / "favicon.svg").write_text(mark_svg(32, K, W), "utf-8")
    (OUT_SVG / "favicon-transparent-on-dark.svg").write_text(
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32">'
        + shapes_svg(GRIDS[32]["shapes"], "#f4f4f6") + "</svg>\n", "utf-8")

    frames = [mark_png(best_grid(p), p, K, W) for p in (16, 24, 32, 48, 64, 256)]
    frames[-1].save(HERE / "gramvanity.ico", sizes=[f.size for f in frames], append_images=frames[:-1])

    (OUT_SVG / "header-mark.svg").write_text(
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 20 16" width="20" height="16">'
        + shapes_svg(HEADER, "currentColor") + "</svg>\n", "utf-8")

    TEXT = "gramvanity"
    H = 512
    FONT_SIZE = 248
    TRACK = -0.025
    path_d, (tx0, ty0, tx1, ty1), x_h = text_to_svg_path(tt, TEXT, FONT_SIZE, TRACK, kern_map)
    text_w = tx1 - tx0

    GX0, GY0, GW, GH = 82, 136, 348, 240
    PAD, GAP = 92, 82
    W_TOTAL = int(round(PAD + GW + GAP + text_w + PAD))
    baseline = round(256 + x_h / 2, 1)

    for name, (bg, fg) in THEMES.items():
        shapes = shapes_svg(GRIDS[512]["shapes"], fg)
        svg = (
            f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W_TOTAL} {H}" '
            f'width="{W_TOTAL // 2}" height="{H // 2}">'
            f'<rect width="{W_TOTAL}" height="{H}" fill="{bg}"/>'
            f'<g transform="translate({PAD - GX0},{256 - GY0 - GH // 2})">{shapes}</g>'
            f'<g transform="translate({PAD + GW + GAP},{baseline})">'
            f'<path d="{path_d}" fill="{fg}"/>'
            f'</g></svg>\n'
        )
        (OUT_SVG / f"lockup-{name}.svg").write_text(svg, "utf-8")

        svg_trans = (
            f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W_TOTAL} {H}" '
            f'width="{W_TOTAL // 2}" height="{H // 2}">'
            f'<g transform="translate({PAD - GX0},{256 - GY0 - GH // 2})">{shapes}</g>'
            f'<g transform="translate({PAD + GW + GAP},{baseline})">'
            f'<path d="{path_d}" fill="{fg}"/>'
            f'</g></svg>\n'
        )
        (OUT_SVG / f"lockup-transparent-on-{name}.svg").write_text(svg_trans, "utf-8")

        ss = 2
        img = Image.new("RGBA", (W_TOTAL * ss, H * ss), bg)
        d = ImageDraw.Draw(img)
        ox, oy = (PAD - GX0) * ss, (256 - GY0 - GH // 2) * ss
        for sh in GRIDS[512]["shapes"]:
            if sh[0] == "dot":
                _, cx, cy, rr = sh
                d.ellipse([ox + (cx - rr) * ss, oy + (cy - rr) * ss,
                           ox + (cx + rr) * ss, oy + (cy + rr) * ss], fill=fg)
            else:
                _, x, y, w, h, rx = sh
                d.rounded_rectangle([ox + x * ss, oy + y * ss,
                                     ox + (x + w) * ss, oy + (y + h) * ss],
                                    radius=rx * ss, fill=C)
        f_pil = geist_pil(geist_700_bytes, FONT_SIZE * ss)
        cmap = tt.getBestCmap()
        gs = tt.getGlyphSet()
        bp = BoundsPen(gs)
        gs[cmap[ord(TEXT[0])]].draw(bp)
        lsb_px = bp.bounds[0] * (FONT_SIZE * ss / tt["head"].unitsPerEm)
        draw_text_pil_kerned(d, (PAD + GW + GAP) * ss - lsb_px, baseline * ss,
                             TEXT, f_pil, tt, kern_map, fg, TRACK)
        img.resize((W_TOTAL, H), Image.LANCZOS).save(OUT_PNG / f"lockup-{name}.png")

    BW, BH = 1280, 640
    banner = Image.new("RGBA", (BW * 2, BH * 2), K)
    bd = ImageDraw.Draw(banner)
    bd.rounded_rectangle([32, 32, BW * 2 - 33, BH * 2 - 33], radius=56,
                         fill=K, outline=(255, 255, 255, 24), width=2)

    lock = Image.open(OUT_PNG / "lockup-dark.png")
    target_w = int(BW * 2 * 0.72)
    target_h = int(round(lock.height * target_w / lock.width))
    lock_resized = lock.resize((target_w, target_h), Image.LANCZOS)
    banner.alpha_composite(lock_resized, ((BW * 2 - target_w) // 2, int(BH * 2 * 0.27)))

    geist_reg = ImageFont.truetype(str(GEIST_VAR), 52)
    try:
        geist_reg.set_variation_by_axes([400])
    except Exception:
        pass
    tagline = "Custom TON wallet addresses. Local GPU search."
    tw = bd.textlength(tagline, font=geist_reg)
    bd.text(((BW * 2 - tw) / 2, int(BH * 2 * 0.69)), tagline, font=geist_reg, fill="#8a8a96", anchor="ls")
    banner.resize((BW, BH), Image.LANCZOS).save(OUT_PNG / "banner-1280x640.png")

    BG = (20, 20, 22, 255)
    sheet = Image.new("RGBA", (1620, 1180), BG)
    sd = ImageDraw.Draw(sheet)
    lbl = ImageFont.truetype(io.BytesIO(geist_700_bytes), 20)
    sub = ImageFont.truetype(str(GEIST_VAR), 15)
    try:
        sub.set_variation_by_axes([400])
    except Exception:
        pass

    y = 32
    for theme in ("dark", "light"):
        sd.text((34, y), f"{theme}: 256 / 192 / 64 / 48 / 32 / 24 / 16 (1:1)", font=lbl, fill="#e5e5e8")
        x = 34
        for px in (256, 192, 64, 48, 32, 24, 16):
            im = Image.open(OUT_PNG / f"icon-{px}-{theme}.png")
            sheet.alpha_composite(im, (x, y + 38 + (256 - px)))
            x += px + 24
        x += 28
        for px in (32, 24, 16):
            im = Image.open(OUT_PNG / f"icon-{px}-{theme}.png").resize((px * 6, px * 6), Image.NEAREST)
            sheet.alpha_composite(im, (x, y + 38 + 256 - px * 6))
            sd.text((x, y + 38 + 256 + 8), f"{px}px x6", font=sub, fill="#8a8a96")
            x += px * 6 + 22
        y += 336

    for theme in ("dark", "light"):
        im = Image.open(OUT_PNG / f"lockup-{theme}.png")
        im_r = im.resize((im.width * 170 // im.height, 170), Image.LANCZOS)
        sheet.alpha_composite(im_r, (34 if theme == "dark" else 34 + im_r.width + 34, y))
    y += 208

    sd.text((34, y), "UI topbar mock — Geist 700 + 20x16 address-tail mark (coral bar pulses when running)", font=lbl, fill="#e5e5e8")
    bar = Image.new("RGBA", (260, 48), (0, 0, 0, 255))
    bdr = ImageDraw.Draw(bar)
    ss = 8
    gl = Image.new("RGBA", (20 * ss, 16 * ss), (0, 0, 0, 0))
    gld = ImageDraw.Draw(gl)
    for s in HEADER:
        if s[0] == "dot":
            _, cx, cy, r = s
            gld.ellipse([(cx - r) * ss, (cy - r) * ss, (cx + r) * ss - 1, (cy + r) * ss - 1], fill="#f5f5f7")
        else:
            _, gx, gy, w, h, rx = s
            gld.rounded_rectangle([gx * ss, gy * ss, (gx + w) * ss - 1, (gy + h) * ss - 1],
                                  radius=rx * ss, fill=C)
    gl = gl.resize((20, 16), Image.LANCZOS)
    bar.alpha_composite(gl, (18, 16))
    draw_text_pil_kerned(bdr, 48, 31, TEXT, geist_pil(geist_700_bytes, 17), tt, kern_map, "#f5f5f7", -0.025)
    sheet.alpha_composite(bar, (34, y + 40))
    sheet.alpha_composite(bar.resize((780, 144), Image.NEAREST), (330, y + 40))

    sheet.save(HERE / "preview.png")
    print(f"Done! lockup size: {W_TOTAL}x{H}")


if __name__ == "__main__":
    main()
