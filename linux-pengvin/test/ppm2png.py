import sys
from PIL import Image
# usage: ppm2png.py out.png in1.ppm [in2.ppm ...]  (several inputs are stacked vertically, scaled to 960 wide)
ims = [Image.open(p).convert("RGB") for p in sys.argv[2:]]
ims = [i.resize((960, int(i.height * 960 / i.width))) for i in ims]
out = Image.new("RGB", (960, sum(i.height for i in ims)))
y = 0
for i in ims: out.paste(i, (0, y)); y += i.height
out.save(sys.argv[1])
