"Check P5R Android memory logs from cold start through casino return."
import argparse
from pathlib import Path
import re


def verify(path, height, field, trace, fallback):
    log = path.read_text(encoding="utf-8", errors="replace")
    def require(ok, reason):
        if not ok:
            raise ValueError(f"{path.name}: {reason}")

    require(not re.search(r"gfx allocation assertion|p5r assertion:|heap: mapping failed|CRASH: signal|Fatal signal", log), "allocation or fatal error")
    require("keyboard resources: built=24/24" in log, "incomplete startup")
    extra = {1080: 64, 1440: 192, 2160: 512}[height]
    if fallback:
        require(f"budget moved {extra} MiB" in log, "missing fallback")
    else:
        require(f"expanded total={3285+extra} CPU=1732 shared=672 GPU={650+extra} MiB" in log, "unexpected budget")
    heaps = re.findall(r"SetHeapSize bytes=([0-9]+)", log)
    require(heaps and int(heaps[-1]) >= (3220 + (0 if fallback else extra)) * 1048576, "undersized heap")
    pools = [(int(a, 16), int(b)) for a, b in re.findall(r"NVN pool base=([0-9a-f]+) bytes=([0-9]+)", log)]
    shared = [a for a,b in pools if b == 672 * 1048576]
    gpu = [a for a,b in pools if b == (650 + extra) * 1048576]
    require(shared and gpu and shared[-1] + 672 * 1048576 <= gpu[-1], "missing or overlapping pools")
    if field:
        require("GAME_SEQUENCE 7 -> 14" in log and "field=1" in log and "General_0150_002_120" in log, "casino field not reached")
    if trace:
        rows = re.findall(rf"capacity_KiB={(650 + extra)*1024} covered_KiB=([0-9]+) peak_KiB=([0-9]+) largest_uncovered_KiB=([0-9]+)", log)
        require(rows, "no GPU samples")
        peak = 0
        for used, high, gap in rows:
            require(0 <= int(used) <= int(high) <= (650+extra)*1024 and int(high) >= peak and int(used)+int(gap) <= (650+extra)*1024, "bad sample")
            peak = int(high)
        print(path.name, "GPU sampled peak MiB", round(peak/1024, 1), "samples", len(rows))
    print(path.name, "PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path", type=Path)
    parser.add_argument("height", type=int, choices=[1080, 1440, 2160])
    for option in ("field", "trace", "fallback"):
        parser.add_argument("--"+option, action="store_true")
    verify(**vars(parser.parse_args()))
