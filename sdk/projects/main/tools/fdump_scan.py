"""Reads C:\\FENYKL.Snn / .Lnn dumps of main_fdump.c: lists each file's regions, finds candidate
tone-curve tables (runs of at least 64 non-decreasing u16 or u8 values that rise by a fair part of
their range) and, given two or more files, the bytes that differ between them per region.

    uv run python -I sdk/projects/main/tools/fdump_scan.py FENYKL.S00 FENYKL.S01 [...]
"""
import struct
import sys

MIN_RUN = 64


def read(path):
    data = open(path, "rb").read()
    title, pos, regions = data[:64].decode("latin-1").strip(), 64, []
    while pos + 16 <= len(data):
        tag, addr, length, _ = struct.unpack_from("<4sIII", data, pos)
        if tag != b"RGN:":
            break
        regions.append((addr, length, data[pos + 16 : pos + 16 + length]))
        pos += 16 + length
    return title, regions


def runs(words, step):
    """(start index, length, first, last) of non-decreasing runs with a real rise."""
    out, start = [], 0
    for i in range(1, len(words) + 1):
        if i == len(words) or words[i] < words[i - 1]:
            n = i - start
            if n >= MIN_RUN and words[i - 1] - words[start] >= n // 2:
                out.append((start * step, n, words[start], words[i - 1]))
            start = i
    return out


def scan(path):
    title, regions = read(path)
    print(f"== {path}: {title}")
    for addr, length, b in regions:
        print(f"  region {addr:08x} +{length:#x}")
        for width, fmt in ((2, "<H"), (1, "<B")):
            for align in range(width):
                n = (len(b) - align) // width
                words = list(struct.unpack_from(f"<{n}{fmt[1]}", b, align))
                for off, cnt, lo, hi in runs(words, width):
                    print(f"    u{8 * width} run at {addr + align + off:08x}: {cnt} entries "
                          f"{lo:#x} -> {hi:#x}")
    return regions


def diff(files):
    base = read(files[0])[1]
    for other in files[1:]:
        regions = read(other)[1]
        print(f"== differences {files[0]} -> {other}")
        for (addr, length, a), (_, _, b) in zip(base, regions):
            changed = [i for i in range(min(len(a), len(b))) if a[i] != b[i]]
            if not changed:
                continue
            spans, s = [], changed[0]
            for p, q in zip(changed, changed[1:] + [None]):
                if q is None or q > p + 8:
                    spans.append((s, p))
                    s = q
            print(f"  region {addr:08x}: {len(changed)} bytes in {len(spans)} spans")
            for s, e in spans[:24]:
                print(f"    {addr + s:08x}..{addr + e:08x}: {a[s:e + 1][:16].hex()} -> "
                      f"{b[s:e + 1][:16].hex()}")


def main():
    files = sys.argv[1:]
    for f in files:
        scan(f)
    if len(files) > 1:
        diff(files)


main()
