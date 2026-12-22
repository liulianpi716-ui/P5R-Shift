"""Pack the CC0 Kenney Input Prompts 1.1 Godot ZIP for P5R. Requires Pillow."""
import io, sys, zipfile
from pathlib import Path
from PIL import Image

z = zipfile.ZipFile(sys.argv[1])
if z.comment != b'49f37cc4e74fa661382f9752567924a8109b6568':
    raise ValueError("Expected the pinned Kenney Input Prompts archive (see assets/controls/LICENSE.txt)")
files = {Path(f).stem: f for f in z.namelist() if '/Double/' in f and f.endswith('.png')}
out = Path(__file__).resolve().parents[1] / 'assets/controls'
out.mkdir(parents=True, exist_ok=True)
(out / 'LICENSE.txt').write_bytes(b'\n'.join(line.rstrip() for line in z.read('kenney-input-prompts-main/LICENSE.txt').splitlines()).strip() +
    b'\nSource: https://github.com/tanuki-billie/kenney-input-prompts/tree/49f37cc4e74fa661382f9752567924a8109b6568\n'
    b'Packed controller alpha masks for the touch overlay.\n')

# A B X Y R ZR L ZL MINUS PLUS UP DOWN LEFT RIGHT L3 R3. Same order as kP5R.
ps = ['playstation_button_' + d for d in ('cross', 'circle', 'square', 'triangle')]
ps += ['playstation_trigger_' + d for d in ('r1', 'r2', 'l1', 'l2')]
def dpad(platform):
    return [platform + '_dpad_' + d + '_outline' for d in ('up', 'down', 'left', 'right')]

ps_end = dpad('playstation') + ['playstation_button_l3', 'playstation_button_r3']
sets = {
    'switch': ['switch_button_' + k + '_outline' for k in 'a b x y r zr l zl minus plus'.split()]
              + dpad('switch') + ['switch_stick_l_press', 'switch_stick_r_press'],
    'xbox': ['xbox_' + k for k in 'button_a button_b button_x button_y rb rt lb lt button_view button_menu'.split()]
            + dpad('xbox') + ['xbox_ls','xbox_rs'],
    'ps4': [name + '_outline' for name in ps] + ['playstation4_touchpad','playstation4_button_options'] + ps_end,
    'ps5': ps + ['playstation5_touchpad','playstation5_button_options'] + ps_end,
}

def mask(name, side):
    a = Image.open(io.BytesIO(z.read(files[name]))).convert('RGBA').getchannel('A')
    return a.crop((12, 12, 116, 116)).resize((side, side), Image.Resampling.LANCZOS)

for family, names in sets.items():
    assert len(names) == 16
    pixels = b''.join(mask(k, 32).tobytes() for k in names)
    packed = bytes((a >> 4) | (b & 240) for a, b in zip(pixels[::2], pixels[1::2]))
    assert len(packed) == 8192
    (out / (family + '.bin')).write_bytes(packed)

# keyboard.bin is generated separately by keyboard_sdf.py using a local bold font.
