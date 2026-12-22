"""Build the verified casino scene-test CPK from original local game assets."""
import hashlib
from pathlib import Path
import struct
import sys

TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parents[2]
sys.path.insert(0, str(TOOLS))
from cpk import Cpk, _block, read_utf


def script(archive, name, digest):
    data = archive.read(next(f for f in archive.files if f["path"] == name))
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f"Unexpected script version: {name}")
    return bytearray(data), struct.unpack_from(">I", data, 76)[0]


def scheduler(archive):
    data, code = script(archive, "BASE/SCHEDULER/SCHEDULER_04.BF",
                        "b3cc59c5a00522ba515ebc2599d62db58f3fa2d070737fef7fe56064b2f114f1")
    at = code + 295 * 4
    # Skip only the prelude; retain the original casino field startup at 314..327.
    replacement = struct.pack(">HHHHHHHHHH", 8, 0x1f, 29, 1, 29, 0, 8, 8, 8, 10)
    replacement += data[code + 314 * 4:code + 328 * 4]
    replacement += struct.pack(">HH", 9, 0)
    data[at:at + len(replacement)] = replacement
    return bytes(data)


def wrap(tag, data):
    return tag + b"\xff\0\0\0" + struct.pack("<Q", len(data)) + data


def extend(table, rows, names):
    row, strings, blob = struct.unpack_from(">HII", table, 10)
    assert blob + 8 == len(table)
    result = table[:8 + row] + rows + table[8 + strings:] + names
    result += bytes(-len(result) % 8)
    struct.pack_into(">I", result, 4, len(result) - 8)
    struct.pack_into(">II", result, 12, row + len(rows), len(result) - 8)
    struct.pack_into(">I", result, 28, len(rows) // struct.unpack_from(">H", table, 26)[0])
    return result


def pack(patch, files):
    toc = bytearray(_block(patch.f, 2048, b"TOC "))
    etoc = bytearray(_block(patch.f, patch.header["EtocOffset"], b"ETOC"))
    ts = struct.unpack_from(">I", toc, 12)[0] + 8
    es = struct.unpack_from(">I", etoc, 12)[0] + 8
    toc_rows = etoc_rows = toc_names = etoc_names = b""
    body = bytearray()
    for index, (folder, name, payload) in enumerate(files):
        toc_rows += struct.pack(">IIIIQI", len(toc) - ts + len(toc_names),
                                len(toc) - ts + len(toc_names) + len(folder) + 1,
                                len(payload), len(payload), 512 + len(body), index)
        toc_names += folder + b"\0" + name + b"\0"
        etoc_rows += etoc[es - 24:es - 16] + struct.pack(">I", len(etoc) - es + len(etoc_names))
        etoc_names += folder + b"\0"
        body += payload
        body += bytes(-len(body) % 512)

    toc = wrap(b"TOC ", extend(toc, toc_rows, toc_names))
    etoc = wrap(b"ETOC", extend(etoc, etoc_rows + etoc[es - 12:es], etoc_names))
    header = bytearray(_block(patch.f, 0, b"CPK "))
    assert struct.unpack_from(">H", header, 10)[0] == 244
    total = sum(len(file[2]) for file in files)
    struct.pack_into(">QQQQQQQI", header, 252 + 16, len(body), 2048, len(toc),
                     2560 + len(body), len(etoc), total, total, len(files))
    patch.f.seek(0)
    first = bytearray(patch.f.read(2048))
    first[16:16 + len(header)] = header
    assert len(toc) <= 512
    return first + toc + bytes(512 - len(toc)) + body + etoc


def main():
    base = ROOT / "private/p5r/data/extract/romfs/CPK"
    patch_path = base / "PATCH1.CPK"
    if hashlib.sha256(patch_path.read_bytes()).hexdigest() != "5d3843981068ef7063edb17ef766521ae833af78f0ecc4f4d790b56b0b096322":
        raise ValueError("Expected the original Asian 1.0.0 PATCH1.CPK")
    patch = Cpk(patch_path)
    archive = Cpk(base / "ALL_ASIA.CPK")

    sched = scheduler(archive)
    fini, fcode = script(archive, "SC/FIELD/INIT/FINI_150_002.BF",
                         "fce4ec70469b7468717498a727bde5fd9659a5f50ad7a661ea53c75ad478109a")
    hit, hcode = script(archive, "SC/FIELD/HIT/FHIT_150_002_00.BF",
                        "95ecdec8453995900de25e2ebda2f47c3ba06d3894e3dcf6cfec6cf63249d29c")
    proc = fini[112 + 6 * 48:112 + 7 * 48]
    assert proc[:40].startswith(b"D00_e100_101_START\0")
    assert struct.unpack_from(">I", proc, 40)[0] == 528
    assert struct.unpack_from(">HH", fini, fcode + 529 * 4) == (8, 0x10bc)
    assert struct.unpack_from(">HH", hit, hcode + 253 * 4) == (29, 0)
    assert struct.unpack_from(">HH", hit, hcode + 254 * 4) == (8, 0x10d0)
    # FINI proc6: keep 8:10bc, run the original FHIT proc2 parameter-0 call, return.
    at = fcode + 529 * 4
    replacement = (
        fini[fcode + 529 * 4:fcode + 530 * 4]
        + hit[hcode + 253 * 4:hcode + 255 * 4]
        + struct.pack(">HH", 9, 0)
    )
    fini[at:at + len(replacement)] = replacement
    fini = bytes(fini)
    movie = patch.read(patch.files[0])
    files = [
        (b"PATCH1/FIELD/INIT", b"FINI_150_002.BF", fini),
        (b"PATCH1/MOVIE", b"MOV000.USM", movie),
        (b"PATCH1/SCHEDULER", b"SCHEDULER_04.BF", sched),
    ]
    result = pack(patch, files)
    expected = "863787536899dabc6dc8ca0b40614ba022285916519167a9c957d3631c6e42e3"
    if hashlib.sha256(result).hexdigest() != expected:
        raise ValueError("Generated CPK does not match the verified casino-battle package")

    out = ROOT / "private/p5r/scene_test/150.CPK"
    out.write_bytes(result)
    check = Cpk(out)
    assert check.header["Files"] == 3
    assert check.files[0]["path"] == "PATCH1/FIELD/INIT/FINI_150_002.BF"
    assert check.files[1]["path"] == "PATCH1/MOVIE/MOV000.USM"
    assert check.files[2]["path"] == "PATCH1/SCHEDULER/SCHEDULER_04.BF"
    assert [check.read(f) for f in check.files] == [x[2] for x in files]
    assert len(read_utf(_block(check.f, check.header["EtocOffset"], b"ETOC"))) == 4
    assert len(result) == 33187032
    print(out)
    print(len(result))
    print(hashlib.sha256(result).hexdigest())


if __name__ == "__main__":
    main()
