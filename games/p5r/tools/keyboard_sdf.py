"""Generate the 8192-byte keyboard overlay atlas. Requires Pillow and numpy.

The font is supplied locally. Each nibble stores signed distance, low nibble first.
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

font = sys.argv[1]
output = Path(sys.argv[2])
single = 'Z X V G M B H F T Q W E A S D R I N J K L C'.split()
multi = ['ALT', 'CTRL', 'SHIFT', 'TAB']


def tile(label, w, h):
    scale = 8
    canvas = Image.new('L', (w * scale, h * scale))
    size = h * scale
    while True:
        face = ImageFont.truetype(font, size)
        box = face.getbbox(label)
        if box[2] - box[0] <= w * scale * .84 and box[3] - box[1] <= h * scale * .76:
            break
        size -= 1
    ImageDraw.Draw(canvas).text(((w * scale - box[2] - box[0]) / 2,
                                 (h * scale - box[3] - box[1]) / 2), label, font=face, fill=255)
    inside = np.asarray(canvas) >= 128
    y, x = np.nonzero(inside[:, 1:] != inside[:, :-1])
    y2, x2 = np.nonzero(inside[1:, :] != inside[:-1, :])
    edge = np.concatenate((np.column_stack((x+1., y+.5)), np.column_stack((x2+.5, y2+1.))))
    yy, xx = np.indices((h, w))
    centers = np.column_stack(((xx.ravel()+.5)*scale, (yy.ravel()+.5)*scale))
    distances = []
    for chunk in np.array_split(centers, max(1, len(centers)//64)):
        distances.extend(np.sqrt(((chunk[:, None, :] - edge[None, :, :])**2).sum(axis=2).min(axis=1)) / scale)
    sign = np.where(inside[yy*scale+scale//2, xx*scale+scale//2], 1., -1.).ravel()
    return np.clip(np.rint(7.5 + np.asarray(distances) * sign * 3.75), 0, 15).astype('uint8')


if len(sys.argv)>3 and sys.argv[3]=="extra":
    # TouchDeck.KEYS minus the built-in SCREEN_KEYS, in physical key order.
    labels = ["1","2","3","4","Enter","Left","Up","Down","Right","0","5","6","7","8","9","O","P","U","Y","F1","F2","F3","F4","F5","F6","F7","F8","F9","F10","F11","F12","PrtSc","Scroll","Pause","Ins","Home","PgUp","Del","End","PgDn","Back","Caps","Num","N/","N*","N-","N+","NEnter","N.","N0","N1","N2","N3","N4","N5","N6","N7","N8","N9","Win","Menu","RCtrl","RShift","RAlt","RWin","-","=","[","]","\\",";","'","Grave",",",".","/"]
    pages = []
    for first in range(0,len(labels),21):
        data = np.concatenate([tile(label.upper(),24,24) for label in labels[first:first+21]])
        pages.append((data[::2] | (data[1::2]<<4)).tobytes().ljust(8192,bytes(1)))
    output.write_bytes(b"".join(pages))
    sys.exit(0)

values = np.concatenate([*(tile(k, 24, 24) for k in single),
                         *(tile(k, 36, 16) for k in multi), tile('SPACE', 64, 20)])
packed = (values[::2] | (values[1::2] << 4)).tobytes()
assert len(packed) == 8128
output.write_bytes(packed.ljust(8192, b'\0'))
