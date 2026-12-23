"""Generate desktop fonts with fonttools==4.69.1. See README.md."""
from hashlib import sha256
from pathlib import Path
import sys

from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

src = Path(sys.argv[1])
out = Path(sys.argv[2])
out.mkdir(parents=True, exist_ok=True)
if sha256(src.read_bytes()).hexdigest() != "a3041811a78c361b1de50f953c805e0244951c21c5bd412f7232ef0d899af0da":
    raise ValueError("unexpected Noto Sans SC variable font")

font = TTFont(src, recalcTimestamp=False)
instantiateVariableFont(font, {"wght": 400}, inplace=True, updateFontNames=True)
assert font["OS/2"].usWeightClass == 400 and "fvar" not in font
font.save(out / "cn.ttf")
if sha256((out / "cn.ttf").read_bytes()).hexdigest() != "26305be85f5378dc7d53f3dfa6c852a7e46621b226423400c1821aca9fc01c41":
    raise ValueError("unexpected output, check fonttools version")
