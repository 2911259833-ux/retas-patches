"""Bundle a pinned Cheetah data-only skin. Render selected SVG at 80px to RGBA PNG first."""
import argparse
import zipfile
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("upstream", type=Path)
parser.add_argument("rendered", type=Path)
parser.add_argument("output", type=Path)
args = parser.parse_args()
traffic = [stem + state for stem in ("close", "minimize", "maximize")
           for state in ("", "-hover", "-active")] + ["unfocused"]
gtk = [f"Buttons/button-{state}.png" for state in ("default", "normal", "prelight", "pressed", "insensitive")]
gtk += [f"Toolbar/toolbutton-{state}.png" for state in ("normal", "prelight", "pressed", "toggled")]
gtk += [f"Check-Radio/check{i}.png" for i in range(1, 6)]
gtk += [f"Combo/combo-{state}.png" for state in ("normal", "prelight", "arrow", "arrow-prelight", "arrow-insens")]
gtk += ["Shadows/text-entry.png", "Shadows/entry-shadow-in.png", "Menu-Menubar/menubar-item.png"]
gtk += [f"Scrollbars/{part}-{axis}.png" for axis in ("horiz", "vert") for part in ("trough-scrollbar", "slider")]
gtk += [f"Scrollbars/slider-{axis}-prelight.png" for axis in ("horiz", "vert")]
with zipfile.ZipFile(args.output, "w", zipfile.ZIP_DEFLATED) as skin:
    for doc in ("LICENSE.md", "CREDITS", "README.md"):
        skin.write(args.upstream / doc, "source/" + doc)
    for config in ("gtk-2.0/gtkrc", "gtk-3.0/gtk-widgets.css", "metacity-1/metacity-theme-2.xml", "metacity-1/metacity-theme-3.xml"):
        skin.write(args.upstream / config, "source/" + config)
    for name in traffic:
        original = f"metacity-1/{name}.svg"
        skin.write(args.upstream / original, "source/" + original)
        skin.write(args.rendered / f"{name}.png", f"{name}.png")
    for filename in gtk:
        skin.write(args.upstream / "gtk-2.0" / filename, Path(filename).name)
    skin.write(__file__, "source/pack.py")
    skin.write(Path(__file__).with_name("NOTICE.md"), "NOTICE.md")
