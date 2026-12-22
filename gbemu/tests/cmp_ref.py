"""Compare an emulator screenshot (PPM) to a reference PNG by brightness."""
import sys
from PIL import Image
a = Image.open(sys.argv[1]).convert('RGB')
b = Image.open(sys.argv[2]).convert('RGB')
diff = sum(1 for y in range(144) for x in range(160)
           if max(abs(p - q) for p, q in zip(a.getpixel((x, y)), b.getpixel((x, y)))) > 16
           and abs(sum(a.getpixel((x, y))) - sum(b.getpixel((x, y)))) > 120)
sys.exit(1 if diff else 0)
