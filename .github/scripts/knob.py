# knob.py <picture> [page]: a point on a stop that is pushed in, and its number, on the console or on the page with a window of its own.
# knob.py <picture> <x> <y>: whether the stop there is drawn
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert('RGB'); px = im.load()
if len(sys.argv) > 3:
    r, g, b = px[int(sys.argv[2]), int(sys.argv[3])]; print('yes' if g > 150 and r < 80 else 'NO (%d,%d,%d)' % (r, g, b)); sys.exit()
for i in range(4, 8) if len(sys.argv) > 2 else range(4):
    want = (210, 20 + 10 * i, 30)
    for y in range(0, im.height - 24, 6):
        for x in range(0, im.width - 24, 6):
            if all(abs(a - b) < 12 for q in ((x, y), (x + 24, y), (x, y + 24), (x + 24, y + 24), (x + 12, y + 12)) for a, b in zip(px[q], want)):
                print(x + 12, y + 12, i); sys.exit()
