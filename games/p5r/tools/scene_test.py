"""Build diagnostic scene packs from the player's Asian 1.0.0 dump.

Run from the repository root: python games/p5r/tools/scene_test.py
Copy the generated 101.CPK and 104.CPK into the game's mods/_P5RSceneBench/.
Long-press Play, or start GameActivity with --ei p5r_scene_test 101 or 104.
These launches skip story initialization. Don't save progress during scene tests.
"""
import hashlib
from pathlib import Path
import struct

from cpk import Cpk, _block, read_utf


def script(archive, name, digest):
    data = archive.read(next(x for x in archive.files if x["path"] == name))
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f"Unexpected script version: {name}")
    # FLW0 section 2 holds four-byte, big-endian instructions.
    return data, struct.unpack_from(">I", data, 76)[0]


def scheduler(archive, scene):
    data, code = script(archive, "BASE/SCHEDULER/SCHEDULER_04.BF",
                        "b3cc59c5a00522ba515ebc2599d62db58f3fa2d070737fef7fe56064b2f114f1")
    hit, start = script(archive, "SC/FIELD/HIT/FHIT_150_003_00.BF",
                        "2f82c725e5c6eafb10d0e1fc5b81792bda9ddb051c1192d668859c84058be446")
    # D00_01_e100_304_START queues these CALL_EVENTs. Keep the original chain
    # for the opening, or start at the final event for the table shot.
    calls = hit[start + 1531 * 4:start + 1540 * 4]
    assert calls == b"".join(struct.pack(">6H", 29, 1, 29, n, 8, 0x3000) for n in (101, 102, 104))
    assert data[112 + 33 * 48:].startswith(b"sdl04_05_PM_D\0")
    at = code + 295 * 4
    replacement = (calls if scene == 101 else calls[-12:]) + struct.pack(">HH", 9, 0)
    return data[:at] + replacement + data[at + len(replacement):]


def table(tag, original, rows, strings):
    # Preserve the column definitions and existing string offsets in CRI @UTF.
    row_at, names_at, end = struct.unpack_from(">HII", original, 10)
    assert end + 8 == len(original)
    data = bytearray(original[:8 + row_at] + rows + original[8 + names_at:] + strings)
    data += bytes(-len(data) % 8)
    struct.pack_into(">I", data, 4, len(data) - 8)
    struct.pack_into(">II", data, 12, row_at + len(rows), len(data) - 8)
    struct.pack_into(">I", data, 28, len(rows) // struct.unpack_from(">H", data, 26)[0])
    return tag + b"\xff\0\0\0" + struct.pack("<Q", len(data)) + data


def pack(patch, flow, movie):
    # This specific PATCH1 has one movie. Insert the scheduler ahead of it in
    # sorted order and keep the original movie byte-for-byte.
    folder = b"PATCH1/SCHEDULER\0"
    name = b"SCHEDULER_04.BF\0"
    toc = _block(patch.f, 2048, b"TOC ")
    etoc = _block(patch.f, patch.header["EtocOffset"], b"ETOC")
    ts = struct.unpack_from(">I", toc, 12)[0] + 8
    es = struct.unpack_from(">I", etoc, 12)[0] + 8
    padded = flow + bytes(-len(flow) % 512)
    offset = len(toc) - ts
    row = struct.pack(">IIIIQI", offset, offset + len(folder), len(flow), len(flow), 512, 0)
    old = toc[ts - 28:ts - 12] + struct.pack(">QI", 512 + len(padded), 1)
    toc = table(b"TOC ", toc, row + old, folder + name)
    extra = etoc[es - 24:es - 16] + struct.pack(">I", len(etoc) - es)
    etoc = table(b"ETOC", etoc, extra + etoc[es - 24:es], folder)
    body = padded + movie + bytes(-len(movie) % 512)
    patch.f.seek(0)
    header = bytearray(patch.f.read(2048))
    total = len(movie) + len(flow)
    struct.pack_into(">QQQQQQQI", header, 16 + 252 + 16, len(body), 2048, len(toc),
                     2560 + len(body), len(etoc), total, total, 2)
    return header + toc + bytes(512 - len(toc)) + body + etoc


def main():
    root = Path("private/p5r")
    base = root / "data/extract/romfs/CPK"
    original = base / "PATCH1.CPK"
    if hashlib.sha256(original.read_bytes()).hexdigest() != "5d3843981068ef7063edb17ef766521ae833af78f0ecc4f4d790b56b0b096322":
        raise ValueError("Expected the original Asian 1.0.0 PATCH1.CPK")
    patch = Cpk(original)
    archive = Cpk(base / "ALL_ASIA.CPK")
    movie = patch.read(patch.files[0])
    out = root / "scene_test"
    out.mkdir(exist_ok=True)
    for scene in (101, 104):
        flow = scheduler(archive, scene)
        result = pack(patch, flow, movie)
        path = out / f"{scene}.CPK"
        path.write_bytes(result)
        check = Cpk(path)
        assert len(result) == 33178288 and check.header["Files"] == 2
        assert check.files[0]["path"] == "PATCH1/SCHEDULER/SCHEDULER_04.BF"
        assert check.read(check.files[0]) == flow and check.read(check.files[1]) == movie
        assert len(read_utf(_block(check.f, check.header["EtocOffset"], b"ETOC"))) == 3
        print(path, hashlib.sha256(result).hexdigest())


if __name__ == "__main__":
    main()
