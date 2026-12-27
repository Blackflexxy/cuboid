#!/usr/bin/env python3
"""Black-box gain measurement, for comparing our panner with an installed renderer.

  oracle.py gen  DIR points.txt      write DIR/t.atmos (points: one "x y z size snap" per line)
  oracle.py gen  DIR beds            one bed channel at a time instead, in BedChannel order
  oracle.py gains DIR out.wav        print one line of signed gains per slot
                                     (least-squares against the source; last column: total rms gain)
Results are only ever printed; keep them out of the repository.
"""
import array, random, struct, sys, wave
SR, SLOT = 48000, 9600
BEDS = ["L", "R", "C", "LFE", "Lss", "Rss", "Lrs", "Rrs", "Lts", "Rts"]

def noise():
    r = random.Random(7)
    return [r.randint(-900000, 900000) for _ in range(SLOT)]

def gen(d, what):
    beds = what == "beds"
    pts = [(0, 1, 0, 0, 0)] * 10 if beds else [tuple(map(float, l.split())) for l in open(what) if l.strip()]
    with open(d + "/t.atmos", "w") as f:
        f.write("version: 0.5.1\npresentations:\n  - type: home\n    simplified: false\n    metadata: t.atmos.metadata\n"
                "    audio: t.atmos.audio\n    offset: 0.0\n    fps: 24\n    scBedConfiguration: [3]\n"
                "    creationTool: atmosphere\n    creationToolVersion: 0.1.0\n    bedInstances:\n      - channels:\n")
        for i, b in enumerate(BEDS): f.write(f"          - channel: {b}\n            ID: {i}\n")
        f.write("    objects:\n      - ID: 10\n")
    common = "    importance: 1.0\n    gain: 0\n    rampLength: 0\n    trimBypass: false\n"
    tail = "    headTrackMode: undefined\n    binauralRenderMode: undefined\n"
    with open(d + "/t.atmos.metadata", "w") as f:
        f.write("sampleRate: 48000\nevents:\n")
        for i in range(10): f.write(f"  - ID: {i}\n    samplePos: 0\n    active: true\n" + common + tail)
        for k, (x, y, z, size, snap) in enumerate(pts):
            f.write(f"  - ID: 10\n    samplePos: {k*SLOT}\n    active: true\n    pos: [{x}, {y}, {z}]\n"
                    f"    snap: {'true' if snap else 'false'}\n    elevation: true\n    zones: all\n    size: {size}\n" + common +
                    "    dialog: -1\n    music: -1\n    screenFactor: 0.0\n    depthFactor: 0.25\n" + tail)
    src = [v.to_bytes(3, "little", signed=True) for v in noise()]
    zero = b"\0\0\0"
    with open(d + "/t.atmos.audio", "wb") as f:
        f.write(b"caff" + struct.pack(">HH", 1, 0) + b"desc" + struct.pack(">q", 32)
                + struct.pack(">d4sIIIII", SR, b"lpcm", 2, 33, 1, 11, 24)
                + b"data" + struct.pack(">q", 4 + len(pts)*SLOT*33) + b"\0\0\0\0")
        for k in range(len(pts)):
            c = k if beds else 10
            f.write(b"".join(zero*c + s + zero*(10-c) for s in src))

def read(path):
    b = open(path, "rb").read(); p = 12; fmt = None
    while p + 8 <= len(b):
        cid, n = b[p:p+4], struct.unpack("<I", b[p+4:p+8])[0]
        if cid == b"fmt ": fmt = struct.unpack("<HHIIHH", b[p+8:p+24])
        if cid == b"data": data = b[p+8:p+8+n]; break
        p += 8 + n + (n & 1)
    ch, w = fmt[1], fmt[5]//8
    if w == 4: return ch, array.array("f", data[:len(data)//4*4]), 1.0
    return ch, [int.from_bytes(data[i:i+w], "little", signed=True) for i in range(0, len(data) - w + 1, w)], float(1 << (8*w-1))

def gains(path):
    ch, a, scale = read(path)
    src = noise(); lo, hi = 5000, 9000
    frames = len(a)//ch
    lag = best = 0
    ref = [v / float(1 << 23) for v in src]
    # latency: maximise the summed |correlation| over the first slot
    for L in range(-64, 2049):
        s = 0.0
        for c in range(ch): s += abs(sum(ref[i]*a[(i+L)*ch+c] for i in range(lo, lo+200)))
        if s > best: best, lag = s, L
    print(f"# channels {ch} lag {lag}", file=sys.stderr)
    e = sum(ref[i]**2 for i in range(lo, hi))
    for k in range(frames//SLOT):
        g, tot = [], 0.0
        for c in range(ch):
            seg = a[(k*SLOT+lo+lag)*ch+c:(k*SLOT+hi+lag)*ch+c:ch]
            g.append(sum(x*y for x, y in zip(ref[lo:hi], seg))/e/scale); tot += sum(y*y for y in seg)
        print(" ".join(f"{x:.5f}" for x in g), f"{(tot/e)**.5/scale:.5f}")

if __name__ == "__main__":
    if sys.argv[1] == "gen": gen(sys.argv[2], sys.argv[3])
    else: gains(sys.argv[3])
