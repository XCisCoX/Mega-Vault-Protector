"""Bake the Arke artwork for Qt without a runtime SVG dependency.

Run with Python and resvg-py 0.6.0. Original artwork Copyright (C) 2026
Koimsurai, AGPL-3.0-only with the additional terms in assets/icons/arke/NOTICE.
Mega Vault adaptation 2026-12-28: filled place templates, composited the
folder pieces and rendered PNGs for the Qt palette and icon controls.
"""
from pathlib import Path
import re
from resvg_py import svg_to_bytes

root = Path(__file__).resolve().parents[2]
src = root / "assets/icons/arke"
out = root / "qt-app/resources/arke"
out.mkdir(exist_ok=True)
outputs = []


def emit(name, svg, size=64):
    filename = name + ".png"
    (out / filename).write_bytes(svg_to_bytes(svg_string=svg, width=size, height=size))
    outputs.append(filename)


for file in sorted((src / "icons").glob("*.svg")):
    if not file.name.startswith("folder-lg-"):
        emit(file.stem, file.read_text(encoding="utf-8"))

for name, light, deep in [
    ("documents", "#a4caff", "#4876c1"),
    ("download", "#86d9a8", "#369c63"),
    ("music", "#68ded2", "#2aaba8"),
    ("cloud", "#91d4fc", "#409cde"),
    ("phone", "#ecdbff", "#ad76d7"),
    ("user", "#ffcb91", "#d58035"),
]:
    svg = (src / "places" / (name + ".svg")).read_text(encoding="utf-8")
    emit("place-" + name, svg.replace("{light}", light).replace("{deep}", deep))

layers = []
for name, tone in [("back", "#e7a334"), ("paper", "#fff3c9"),
                   ("front", "#f7c552"), ("lip", "#ffda77")]:
    layer = (src / "icons" / ("folder-lg-" + name + ".svg")).read_text(encoding="utf-8")
    layers.append(re.search(r"<path[^>]*/>", layer).group().replace("<path ", f'<path fill="{tone}" '))
emit("folder-color", '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">'
     + "".join(layers) + "</svg>", 256)

qrc = out.parent / "resources.qrc"
data = qrc.read_text(encoding="utf-8")
data = re.sub(r'    <qresource prefix="/arke">.*?</qresource>\n', "", data, flags=re.S)
block = '    <qresource prefix="/arke">\n' + "".join(
    f'        <file alias="{item}">arke/{item}</file>\n' for item in sorted(outputs)
) + "    </qresource>\n"
qrc.write_text(data.replace("</RCC>", block + "</RCC>"), encoding="utf-8")
