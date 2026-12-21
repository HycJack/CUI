"""Turn the geometry board's JSON export into a slide of native PowerPoint shapes.

    geo.exe --json board.json
    python geo_to_pptx.py board.json board.pptx

Every line, circle and point becomes a shape you can select, restyle and animate
in PowerPoint, so nothing is a picture. A prototype helper for examples/geo.c.
"""

import json
import sys

from pptx import Presentation
from pptx.dml.color import RGBColor
from pptx.enum.shapes import MSO_CONNECTOR, MSO_SHAPE
from pptx.util import Emu, Inches, Pt

BLUE = RGBColor(0x25, 0x63, 0xEB)
SKY = RGBColor(0x0E, 0xA5, 0xE9)
INK = RGBColor(0x11, 0x18, 0x27)
GRAY = RGBColor(0x4B, 0x55, 0x63)


def build(scene, path):
    x0, y0, x1, y1 = scene["bounds"]
    prs = Presentation()
    prs.slide_width = Inches(13.333)
    prs.slide_height = Inches(7.5)
    slide = prs.slides.add_slide(prs.slide_layouts[6])
    slide_width, slide_height = prs.slide_width, prs.slide_height

    # the construction in the middle, the title above it
    left, top = Inches(0.9), Inches(1.4)
    right, bottom = slide_width - Inches(0.9), slide_height - Inches(0.7)
    scale = min((right - left) / (x1 - x0), (bottom - top) / (y1 - y0))
    ox = left + ((right - left) - (x1 - x0) * scale) / 2
    oy = top + ((bottom - top) - (y1 - y0) * scale) / 2

    def px(x):
        return Emu(int(ox + (x - x0) * scale))

    def py(y):
        return Emu(int(oy + (y1 - y) * scale))

    title = slide.shapes.add_textbox(Inches(0.9), Inches(0.5), Inches(8), Inches(0.7))
    run = title.text_frame.paragraphs[0].add_run()
    run.text = "Geometry board"
    run.font.size = Pt(30)
    run.font.bold = True
    run.font.color.rgb = INK

    note = slide.shapes.add_textbox(Inches(0.9), slide_height - Inches(0.55), Inches(11.5), Inches(0.4))
    nrun = note.text_frame.paragraphs[0].add_run()
    nrun.text = "E is the intersection of line b and circle c1; every shape here is a native PowerPoint shape."
    nrun.font.size = Pt(12)
    nrun.font.color.rgb = GRAY

    curves = [o for o in scene["objects"] if o["type"] in ("segment", "line", "circle")]
    points = [o for o in scene["objects"] if o["type"] == "point"]

    for o in curves:
        if o["type"] == "circle":
            radius = o["r"] * scale
            shape = slide.shapes.add_shape(
                MSO_SHAPE.OVAL,
                Emu(int(px(o["cx"]) - radius)),
                Emu(int(py(o["cy"]) - radius)),
                Emu(int(radius * 2)),
                Emu(int(radius * 2)),
            )
            shape.fill.background()
        else:
            shape = slide.shapes.add_connector(
                MSO_CONNECTOR.STRAIGHT, px(o["x1"]), py(o["y1"]), px(o["x2"]), py(o["y2"])
            )
        shape.shadow.inherit = False
        shape.line.color.rgb = BLUE
        shape.line.width = Pt(2.25)
        shape.name = f'{o["type"]} {o["name"]}'

    for o in points:
        size = Inches(0.15)
        dot = slide.shapes.add_shape(
            MSO_SHAPE.OVAL,
            Emu(int(px(o["x"]) - size / 2)),
            Emu(int(py(o["y"]) - size / 2)),
            size,
            size,
        )
        dot.fill.solid()
        dot.fill.fore_color.rgb = BLUE if o.get("free") else SKY
        dot.line.fill.background()
        dot.name = f'point {o["name"]}'

        label = slide.shapes.add_textbox(
            Emu(int(px(o["x"]))), Emu(int(py(o["y"]) - Inches(0.42))), Inches(0.8), Inches(0.3)
        )
        lrun = label.text_frame.paragraphs[0].add_run()
        lrun.text = o["name"]
        lrun.font.size = Pt(15)
        lrun.font.bold = True
        lrun.font.color.rgb = INK
        label.name = f'label {o["name"]}'

    prs.save(path)
    return len(slide.shapes)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        print("usage: geo_to_pptx.py board.json board.pptx")
        raise SystemExit(2)
    with open(sys.argv[1], encoding="utf-8") as f:
        scene = json.load(f)
    count = build(scene, sys.argv[2])
    print(f"wrote {sys.argv[2]} with {count} shapes")
