# Seamless wood tiles for console pages whose own backgrounds are missing.
#
#   python tools/gen-wood.py <folder of colour maps>  -> resources/wood/wood-h-{01..08}.jpg
#
# Some sets paint their control pages with textures from "Hauptwerk Standard
# Components", a package installed with Hauptwerk and not shipped with the
# set, and GrandOrgue's default console paints its own wood. Masterpiece draws
# these tiles in their place, embedded in the build.
#
# The tiles are photographs of wood from ambientCG (https://ambientcg.com),
# published under CC0 1.0: public domain, no attribution required. Their
# colour maps are seamless; here each is turned so its grain runs across,
# scaled to 512 px and saved as a JPEG. The program turns a tile 90 degrees
# where a page asks for vertical grain. Eight tones, from pale oak to dark
# walnut, in the order the program numbers them; 1 is the default wood.
import os
import sys

import numpy as np
from PIL import Image

SIZE = 512
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'resources', 'wood')

# Tile number -> ambientCG asset: teak (the default, number 1), elm, cherry,
# mahogany, pale, red-brown, dark walnut, oak.
SOURCES = ['Wood026', 'Wood066', 'Wood093', 'Wood030', 'Wood094', 'Wood081', 'Wood027', 'Wood092']


def grain_across(img):
    # Grain running across makes the rows differ more from one another than
    # the columns do.
    a = np.asarray(img.convert('L'), dtype=np.float32)
    return a.mean(axis=1).std() >= a.mean(axis=0).std()


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__ if __doc__ else 'usage: gen-wood.py <folder>')
    src = sys.argv[1]
    os.makedirs(OUT, exist_ok=True)
    for old in os.listdir(OUT):
        if old.startswith('wood-') and old.endswith(('.png', '.jpg')):
            os.remove(os.path.join(OUT, old))
    for n, asset in enumerate(SOURCES, start=1):
        img = Image.open(os.path.join(src, f'{asset}_1K-JPG_Color.jpg')).convert('RGB')
        if not grain_across(img):
            img = img.transpose(Image.Transpose.ROTATE_90)
        img = img.resize((SIZE, SIZE), Image.Resampling.LANCZOS)
        out = os.path.join(OUT, f'wood-h-{n:02d}.jpg')
        img.save(out, quality=88, optimize=True, progressive=False)
        print(out, os.path.getsize(out) // 1024, 'KB')


if __name__ == '__main__':
    main()
