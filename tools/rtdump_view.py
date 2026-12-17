#!/usr/bin/env python3
"""Render-target dump viewer (machlator_rtdump, 0.1.96).

The runtime writes one frame's render targets to <log dir>/machlator_rtdump_f<frame>_<label>/ on the phone:
NNN_<what>.mrt files (a 256-byte RdFileHeader + raw texels in the image's own VkFormat, see
runtime/graphics/metal/metal_runtime_frame_probe.inl) and index.txt (queue order). Pull the folder with adb and run

    python tools\\rtdump_view.py <folder> [--exposure 1.0] [--tonemap reinhard|clip] [--white 0.95] [--open]

It writes <folder>/png/NNN_*.png (and NNN_*_white.png where near-white pixels are marked) and <folder>/index.html:
every copy in pass order with its format, size, per-channel min / max / mean, NaN / Inf counts and the share of
near-white pixels -- the first pass whose output shows the white outline / trail is where it is made.

Formats: 8-bit UNORM / SRGB / SNORM / UINT (R, RG, RGBA, BGRA), A2B10G10R10 / A2R10G10B10, B10G11R11_UFLOAT,
E5B9G9R9, 16-bit UNORM / UINT / SFLOAT, 32-bit UINT / SINT / SFLOAT, depth D16 / X8_D24 / D24S8 / D32(S8).
Others are listed without a picture. Needs numpy and Pillow.
"""
from __future__ import annotations

import argparse
import html
import os
import struct
import sys
import webbrowser
from pathlib import Path

import numpy as np

try:
    from PIL import Image
except ImportError:  # pragma: no cover
    Image = None

HEADER = struct.Struct("<4s13IQQ184s")  # RdFileHeader
assert HEADER.size == 256

# VkFormat -> (kind, channels, bytes per channel or packed)
#   kinds: unorm8 snorm8 uint8 / unorm16 uint16 f16 / uint32 sint32 f32 / packed formats by name
FORMATS = {
    9: ("unorm8", 1), 10: ("snorm8", 1), 13: ("uint8", 1), 15: ("srgb8", 1),
    16: ("unorm8", 2), 17: ("snorm8", 2), 20: ("uint8", 2), 23: ("srgb8", 2),
    37: ("unorm8", 4), 38: ("snorm8", 4), 41: ("uint8", 4), 43: ("srgb8", 4),
    44: ("bgra8", 4), 50: ("bgra8srgb", 4),
    58: ("a2r10g10b10", 4), 64: ("a2b10g10r10", 4), 68: ("a2b10g10r10u", 4),
    70: ("unorm16", 1), 74: ("uint16", 1), 76: ("f16", 1),
    77: ("unorm16", 2), 81: ("uint16", 2), 83: ("f16", 2),
    91: ("unorm16", 4), 95: ("uint16", 4), 97: ("f16", 4),
    98: ("uint32", 1), 99: ("sint32", 1), 100: ("f32", 1),
    101: ("uint32", 2), 102: ("sint32", 2), 103: ("f32", 2),
    104: ("uint32", 3), 106: ("f32", 3),
    107: ("uint32", 4), 108: ("sint32", 4), 109: ("f32", 4),
    122: ("b10g11r11", 3), 123: ("e5b9g9r9", 3),
    124: ("d16", 1), 125: ("d24", 1), 126: ("d32", 1), 128: ("d16", 1), 129: ("d24", 1), 130: ("d32", 1),
}
FORMAT_NAMES = {
    9: "R8_UNORM", 10: "R8_SNORM", 13: "R8_UINT", 16: "R8G8_UNORM", 20: "R8G8_UINT", 37: "R8G8B8A8_UNORM",
    38: "R8G8B8A8_SNORM", 41: "R8G8B8A8_UINT", 43: "R8G8B8A8_SRGB", 44: "B8G8R8A8_UNORM", 50: "B8G8R8A8_SRGB",
    58: "A2R10G10B10_UNORM", 64: "A2B10G10R10_UNORM", 68: "A2B10G10R10_UINT", 70: "R16_UNORM", 74: "R16_UINT",
    76: "R16_SFLOAT", 77: "R16G16_UNORM", 81: "R16G16_UINT", 83: "R16G16_SFLOAT", 91: "R16G16B16A16_UNORM",
    95: "R16G16B16A16_UINT", 97: "R16G16B16A16_SFLOAT", 98: "R32_UINT", 99: "R32_SINT", 100: "R32_SFLOAT",
    101: "R32G32_UINT", 103: "R32G32_SFLOAT", 107: "R32G32B32A32_UINT", 109: "R32G32B32A32_SFLOAT",
    122: "B10G11R11_UFLOAT", 123: "E5B9G9R9_UFLOAT", 124: "D16_UNORM", 125: "X8_D24_UNORM", 126: "D32_SFLOAT",
    128: "D16_UNORM_S8_UINT", 129: "D24_UNORM_S8_UINT", 130: "D32_SFLOAT_S8_UINT",
}


def ufloat(bits: np.ndarray, mbits: int) -> np.ndarray:
    """Unsigned small float (5-bit exponent, bias 15) of the 11/10-bit formats."""
    m = (bits & ((1 << mbits) - 1)).astype(np.float32)
    e = (bits >> mbits) & 0x1F
    out = np.where(e == 0, m / (1 << mbits) * 2.0 ** -14,
                   np.ldexp(1.0 + m / (1 << mbits), (e.astype(np.int32) - 15)))
    out = np.where((e == 31) & (m == 0), np.inf, out)
    out = np.where((e == 31) & (m != 0), np.nan, out)
    return out.astype(np.float32)


def srgb_to_linear(x: np.ndarray) -> np.ndarray:
    return np.where(x <= 0.04045, x / 12.92, ((x + 0.055) / 1.055) ** 2.4)


def decode(fmt: int, w: int, h: int, raw: bytes) -> tuple[np.ndarray, str] | None:
    """Texels as float32 [h, w, c] (c = channel count of the format) and a display class:
    'unorm' (0..1 values), 'hdr' (float), 'int' (integers), 'depth'."""
    info = FORMATS.get(fmt)
    if not info:
        return None
    kind, ch = info
    n = w * h
    if kind in ("unorm8", "snorm8", "uint8", "srgb8", "bgra8", "bgra8srgb"):
        a = np.frombuffer(raw, np.int8 if kind == "snorm8" else np.uint8, n * ch).reshape(h, w, ch).astype(np.float32)
        if kind == "snorm8":
            return np.maximum(a / 127.0, -1.0), "unorm"
        if kind == "uint8":
            return a, "int"
        a /= 255.0
        if kind.startswith("bgra8"):
            a = a[..., [2, 1, 0, 3]]
        return a, "unorm"  # SRGB formats are shown as stored (already display encoded)
    if kind in ("a2r10g10b10", "a2b10g10r10", "a2b10g10r10u"):
        v = np.frombuffer(raw, np.uint32, n).reshape(h, w)
        c0, c1, c2, a = v & 0x3FF, (v >> 10) & 0x3FF, (v >> 20) & 0x3FF, v >> 30
        rgb = [c0, c1, c2] if kind != "a2r10g10b10" else [c2, c1, c0]
        out = np.stack(rgb + [a], -1).astype(np.float32)
        if kind == "a2b10g10r10u":
            return out, "int"
        out[..., :3] /= 1023.0
        out[..., 3] /= 3.0
        return out, "unorm"
    if kind in ("unorm16", "uint16"):
        a = np.frombuffer(raw, np.uint16, n * ch).reshape(h, w, ch).astype(np.float32)
        return (a / 65535.0, "unorm") if kind == "unorm16" else (a, "int")
    if kind == "f16":
        return np.frombuffer(raw, np.float16, n * ch).reshape(h, w, ch).astype(np.float32), "hdr"
    if kind in ("uint32", "sint32"):
        a = np.frombuffer(raw, np.uint32 if kind == "uint32" else np.int32, n * ch).reshape(h, w, ch)
        return a.astype(np.float64).astype(np.float32), "int"
    if kind == "f32":
        return np.frombuffer(raw, np.float32, n * ch).reshape(h, w, ch).copy(), "hdr"
    if kind == "b10g11r11":
        v = np.frombuffer(raw, np.uint32, n).reshape(h, w)
        return np.stack([ufloat(v & 0x7FF, 6), ufloat((v >> 11) & 0x7FF, 6), ufloat((v >> 22) & 0x3FF, 5)], -1), "hdr"
    if kind == "e5b9g9r9":
        v = np.frombuffer(raw, np.uint32, n).reshape(h, w)
        e = (v >> 27).astype(np.int32) - 15 - 9
        rgb = [(v >> s) & 0x1FF for s in (0, 9, 18)]
        return np.stack([np.ldexp(c.astype(np.float32), e) for c in rgb], -1).astype(np.float32), "hdr"
    if kind == "d16":
        return (np.frombuffer(raw, np.uint16, n).reshape(h, w, 1) / 65535.0).astype(np.float32), "depth"
    if kind == "d24":
        v = np.frombuffer(raw, np.uint32, n).reshape(h, w, 1)
        return ((v & 0xFFFFFF) / float(0xFFFFFF)).astype(np.float32), "depth"
    if kind == "d32":
        return np.frombuffer(raw, np.float32, n).reshape(h, w, 1).copy(), "depth"
    return None


def stats(a: np.ndarray) -> str:
    parts = []
    names = "RGBA"
    for c in range(a.shape[2]):
        x = a[..., c]
        fin = np.isfinite(x)
        nan = int(np.isnan(x).sum())
        inf = int(np.isinf(x).sum())
        if fin.any():
            xf = x[fin]
            s = f"{names[c]} {xf.min():.4g}..{xf.max():.4g} mean {xf.mean():.4g}"
        else:
            s = f"{names[c]} no finite values"
        if nan or inf:
            s += f" <b>NaN {nan} Inf {inf}</b>"
        parts.append(s)
    return "<br>".join(parts)


def to_display(a: np.ndarray, cls: str, exposure: float, tonemap: str) -> np.ndarray:
    """uint8 [h, w, 3] picture; alpha is ignored (shown in the stats)."""
    h, w, ch = a.shape
    x = a.astype(np.float32)
    bad = ~np.isfinite(x).all(axis=2)
    x = np.nan_to_num(x, nan=0.0, posinf=0.0, neginf=0.0)
    if cls == "depth":
        d = x[..., 0]
        valid = (d > 0.0) & (d < 1.0)
        lo, hi = (float(d[valid].min()), float(d[valid].max())) if valid.any() else (0.0, 1.0)
        y = (d - lo) / max(hi - lo, 1e-9)
        rgb = np.repeat(np.clip(y, 0, 1)[..., None], 3, axis=2)
    else:
        if cls == "int":
            mx = np.maximum(x.reshape(-1, ch).max(axis=0), 1.0)
            x = x / mx
        elif cls == "hdr":
            x = x * exposure
            if tonemap == "reinhard":
                x = np.where(x > 0, x / (1.0 + x), x)
        if ch == 1:
            rgb = np.repeat(x, 3, axis=2)
        elif ch == 2:
            rgb = np.concatenate([x, np.zeros((h, w, 1), np.float32)], axis=2)
        else:
            rgb = x[..., :3]
        rgb = np.abs(rgb) if cls != "unorm" else rgb
    img = (np.clip(rgb, 0, 1) * 255.0 + 0.5).astype(np.uint8)
    img[bad] = (255, 0, 255)  # NaN / Inf: magenta
    return img


def white_share(a: np.ndarray, cls: str, thr: float) -> tuple[float, np.ndarray | None]:
    """Share of pixels whose RGB are all >= thr (for HDR: in linear units, before tone mapping)."""
    if cls not in ("unorm", "hdr") or a.shape[2] < 3:
        return 0.0, None
    rgb = np.nan_to_num(a[..., :3], nan=0.0, posinf=1e9)
    m = (rgb >= thr).all(axis=2)
    return float(m.mean()), m


def read_index(folder: Path) -> list[dict]:
    rows = []
    idx = folder / "index.txt"
    if not idx.exists():
        for p in sorted(folder.glob("*.mrt")):
            rows.append({"index": int(p.name[:3]) if p.name[:3].isdigit() else len(rows), "file": p.name,
                         "pass": "?", "kind": "?", "fmt": "?", "what": p.stem})
        return rows
    for line in idx.read_text(encoding="utf-8", errors="replace").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        p = line.split(" ", 9)
        if len(p) < 9:
            continue
        rows.append({"index": int(p[0]), "file": p[1], "pass": p[2], "kind": p[3], "fmt": p[4],
                     "w": p[5], "h": p[6], "what": p[9] if len(p) > 9 else ""})
    return rows


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folder", type=Path, help="machlator_rtdump_f<frame>_<label> folder pulled from the phone")
    ap.add_argument("--exposure", type=float, default=1.0, help="HDR multiplier before tone mapping (default 1)")
    ap.add_argument("--tonemap", choices=("reinhard", "clip"), default="reinhard")
    ap.add_argument("--white", type=float, default=0.95,
                    help="near-white threshold for every RGB channel (default 0.95; HDR: linear value)")
    ap.add_argument("--open", action="store_true", help="open index.html in the browser")
    args = ap.parse_args()
    if Image is None:
        print("Pillow is needed: pip install pillow", file=sys.stderr)
        return 2
    folder: Path = args.folder
    if not folder.is_dir():
        print(f"no such folder: {folder}", file=sys.stderr)
        return 2
    png = folder / "png"
    png.mkdir(exist_ok=True)
    head = ""
    idx = folder / "index.txt"
    if idx.exists():
        head = idx.read_text(encoding="utf-8", errors="replace").splitlines()[0].lstrip("# ")
    rows_html = []
    last_png: dict[str, str] = {}
    for row in read_index(folder):
        name = row["file"]
        what = html.escape(row.get("what", ""))
        if name == "=":
            rows_html.append(f"<tr class=same><td>{row['index']}</td><td>{row['pass']}</td><td>{row['kind']}</td>"
                             f"<td colspan=3>unchanged since its previous copy (not written)</td><td>{what}</td></tr>")
            continue
        path = folder / name
        if not path.exists():
            rows_html.append(f"<tr><td>{row['index']}</td><td colspan=6>missing file {html.escape(name)}</td></tr>")
            continue
        data = path.read_bytes()
        hd = HEADER.unpack_from(data)
        magic, ver, hbytes, fmt, w, h, texel, flags, sw, sh, mip, layer, pss, index, seq, tex_id, wh = hd
        if magic != b"MLRT":
            rows_html.append(f"<tr><td>{row['index']}</td><td colspan=6>{html.escape(name)}: not an .mrt file</td></tr>")
            continue
        raw = data[hbytes:hbytes + w * h * texel]
        fname = FORMAT_NAMES.get(fmt, f"VkFormat {fmt}")
        dec = decode(fmt, w, h, raw) if len(raw) == w * h * texel else None
        size = f"{w}x{h}" + (f" (of {sw}x{sh}, halved)" if flags & 2 else "")
        kind = "cs" if flags & 4 else ("depth" if flags & 1 else "rp")
        if dec is None:
            rows_html.append(f"<tr><td>{index}</td><td>{pss}</td><td>{kind}</td><td>{fname}<br>{size}</td>"
                             f"<td>no decoder</td><td></td><td>{what}</td></tr>")
            continue
        a, cls = dec
        img = to_display(a, cls, args.exposure, args.tonemap)
        stem = Path(name).stem
        Image.fromarray(img).save(png / f"{stem}.png")
        share, mask = white_share(a, cls, args.white)
        white_cell = ""
        if mask is not None:
            white_cell = f"{share * 100:.2f}%"
            if mask.any():
                marked = (img // 3).copy()
                marked[mask] = (255, 0, 255)
                Image.fromarray(marked).save(png / f"{stem}_white.png")
                white_cell += f"<br><a href='png/{stem}_white.png'>marked</a>"
        prev = last_png.get(str(tex_id))
        prev_link = f"<br><a href='{prev}'>previous copy</a>" if prev else ""
        last_png[str(tex_id)] = f"png/{stem}.png"
        rows_html.append(
            f"<tr><td>{index}</td><td>{pss}</td><td>{kind}</td><td>{fname}<br>{size}<br>tex 0x{tex_id:x}</td>"
            f"<td class=st>{stats(a)}</td><td>{white_cell}</td>"
            f"<td><a href='png/{stem}.png'><img src='png/{stem}.png' loading=lazy></a><br>{what}{prev_link}</td></tr>")
    page = f"""<!doctype html><html><head><meta charset=utf-8><title>rtdump {html.escape(folder.name)}</title>
<style>body{{font:13px sans-serif;background:#1b1b1b;color:#ddd}} table{{border-collapse:collapse}}
td{{border:1px solid #444;padding:4px;vertical-align:top}} img{{max-width:640px;image-rendering:pixelated}}
.st{{font:11px monospace;white-space:nowrap}} .same td{{color:#777}} a{{color:#8cf}}</style></head><body>
<h3>{html.escape(folder.name)}</h3><p>{html.escape(head)}</p>
<p>Exposure {args.exposure}, tone map {args.tonemap}; near-white: all RGB &ge; {args.white}; magenta in a picture =
NaN / Inf. The first copy where the white outline / trail appears is the pass that makes it.</p>
<table><tr><th>#</th><th>pass</th><th>kind</th><th>format</th><th>stats</th><th>near-white</th><th>picture</th></tr>
{''.join(rows_html)}</table></body></html>"""
    out = folder / "index.html"
    out.write_text(page, encoding="utf-8")
    print(f"{len(rows_html)} rows -> {out}")
    if args.open:
        webbrowser.open(out.resolve().as_uri())
    return 0


if __name__ == "__main__":
    sys.exit(main())
