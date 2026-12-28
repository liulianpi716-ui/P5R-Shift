"""Round-trip the launcher index through the C++ reader and an independent CPK parser.
Arguments: compiled PatchModsTest class directory, native test executable, scratch directory.
"""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"games/p5r/tools"))
from cpk import Cpk

def chunk(tag, fields, entries):
    pool = bytearray(b"<NULL>\0Test\0")
    def string(s):
        at = len(pool)
        pool.extend(s.encode() + b"\0")
        return at
    columns = b"".join(struct.pack(">BI", 0x50+t, string(name)) for name,t in fields)
    fmt = ">" + "".join("Q" if t==6 else "I" for name,t in fields)
    rows = b"".join(struct.pack(fmt, *(string(x) if isinstance(x,str) else x for x in row)) for row in entries)
    start = 24+len(columns)
    length = start+len(rows)+len(pool)
    table = b"@UTF"+struct.pack(">IIIIIHHI",length,start,start+len(rows),length,7,len(fields),
                              struct.calcsize(fmt),len(entries))+columns+rows+pool
    return tag+struct.pack("<IQ",255,len(table))+table

def write_fixture(path, entries):
    data = bytearray()
    rows = []
    for name,payload in entries.items():
        folder,leaf = name.rsplit("/",1)
        rows.append((folder,leaf,len(payload),len(payload),len(data)))
        data.extend(payload)
        data.extend(bytes(-len(data)%512))
    toc = chunk(b"TOC ",[("DirName",10),("FileName",10),("FileSize",4),("ExtractSize",4),("FileOffset",6)],rows)
    head = chunk(b"CPK ",[("TocOffset",6),("ContentOffset",6)],[(2048+len(data),2048)])
    path.write_bytes(head.ljust(2048,b"\0")+data+toc)

classes,exe,scratch = sys.argv[1:]
with tempfile.TemporaryDirectory(dir=scratch) as tmp:
    p=Path(tmp)
    for count in (1,127):
        a,b=[{"PATCH1/TEST/%s%03d.BIN"%(letter,i): bytes([i])*(i*19+1) for i in range(count)} for letter in "AB"]
        a["PATCH1/TEST/SAME.BIN"]=b"A"*2111
        b["PATCH1/TEST/SAME.BIN"]=b"B"*788
        write_fixture(p/"a.cpk",a)
        write_fixture(p/"b.cpk",b)
        root=Path(subprocess.check_output(["java","-Djava.io.tmpdir="+tmp,"-cp",classes,
                  "io.github.p5rrecomp.PatchModsTest",p/"a.cpk",p/"b.cpk",p], text=True).strip())
        for case,expected in [("two",a|b),("swap",b|a),("one",b)]:
            (root/"mods/_P5RP/active.idx").write_bytes((p/(case+".idx")).read_bytes())
            out=p/"out.cpk"
            subprocess.run([exe,root,out],check=True)
            c=Cpk(out)
            assert {e["path"]:c.read(e) for e in c.files}==expected
            c.f.close()
            if case=="one": assert out.read_bytes()==(p/"b.cpk").read_bytes()
            print("PASS",case,len(expected))
