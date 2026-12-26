"""Compile the supplied Steam v30 data records only. Do not evaluate Lua or assembler."""
import hashlib
import json
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET

source = Path(sys.argv[1]).read_bytes()
if hashlib.sha256(source).hexdigest() != '8517236cca19424b95d0ac9f71c46f8d6f1c5797ce3e4fc77a4b3d7ad00b0810':
    raise ValueError('Only the reviewed v30 table is supported')
roots = ET.fromstring(source).findall('./CheatEntries/CheatEntry')
out = Path(__file__).resolve().parents[1] / 'assets' / 'ct45'
out.mkdir(parents=True, exist_ok=True)
groups, fields, lists = [], [], []
def label(x):
    return x.findtext('Description').strip('"').strip()

links = {label(x): x.findtext('DropDownList') for x in roots[-1].findall('./CheatEntries/CheatEntry')}
def save(name, data):
    (out / (str(name) + '.json')).write_text(json.dumps(data, ensure_ascii=False, separators=(',', ':')), encoding='utf8')

def walk(x, base, path):
    addr = x.findtext('Address', '').replace('+-', '-')
    assert re.fullmatch('([+-][a-fA-F0-9]+)*', addr)
    base += sum(int(n, 16) for n in re.findall('[+-][a-fA-F0-9]+', addr))
    path = path + [label(x)]
    typ = x.findtext('VariableType')
    if typ:
        bit = int(x.findtext('BitStart', '0'))
        bits = int(x.findtext('BitLength', '0'))
        size = {'Byte': 1, '2 Bytes': 2, '4 Bytes': 4, 'Binary': (bit + bits + 7)//8,
                'Array of byte': int(x.findtext('ByteLength', '0'))}[typ]
        if base == 0x22a2dc4:  # Switch getter and setter use a full word for P medals.
            size = 4
        assert size and (0x226f10c <= base < base+size <= 0x2286f72 or 0x22a030c <= base < base+size <= 0x22a2dc8)
        choices = x.findtext('DropDownList') or links.get(x.findtext('DropDownListLink'))
        if choices and choices not in lists:
            lists.append(choices)
            save('list'+str(len(lists)-1), choices.splitlines())
        style = 'bytes' if typ == 'Array of byte' else 'hex' if x.findtext('ShowAsHex') == '1' else 'signed' if x.findtext('ShowAsSigned') == '1' else ''
        fields.append([base, size])
        yield [' › '.join(path), len(fields)-1, size, bit, bits, style, lists.index(choices) if choices else -1]
    for child in x.findall('./CheatEntries/CheatEntry'):
        yield from walk(child, base, path)

for root, pc, switch in [(roots[1], '28551FC', 0x22725cc), (roots[2], '28DF238', 0x22a2dc4)]:
    assert root.findtext('Address') == 'P5R.exe+' + pc
    for item in root.findall('./CheatEntries/CheatEntry'):
        rows = list(walk(item, switch, []))
        if rows:
            save(len(groups), rows)
            groups.append([label(item), len(rows)])
save('groups', groups)
with (out.parents[1] / 'ct_fields.inc').open('w', encoding='ascii') as table:
    for addr, size in fields:
        table.write('{0x%x,%d},\n' % (addr, size))
print(len(fields), len(groups), len(lists))
