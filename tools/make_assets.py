"""Makes the download assets of ONE scale from a package folder made by build_package.py:

  python -I make_assets.py --scale 18 [--volume-gib 1.9] [--preset 5] [--workers 2] [--chunk-mib 64] [--out DIR] [--pkg DIR]

Every file of the package (manifest.json order; the cmd scripts, README and preview are not part of it) is written as a record
  u16 name length, name (UTF-8, backslashes), u64 size, data
into one byte stream. The stream is cut into chunks of --chunk-mib MiB; every chunk is compressed on its own as an LZMA ("LZMA alone", .lzma) stream
(so --workers processes can work at the same time: 2 workers use about 70 % of a 3-core PC) and the streams are written one after the other and cut into volumes of at most
--volume-gib GiB: F4U_HD_x<scale>_<ver>.lzma.001, .002 ... (a single volume keeps the name .lzma.001). The unpacker (gui\\lzmadec.h, lzma_decode_all) decodes the streams in turn.
It also writes F4U_HD_assets_x<scale>.json (volumes with sizes and SHA-256, raw and compressed totals) and F4U_HD_manifest_x<scale>.json (the package's file list with hashes).
GitHub Releases accept files below 2 GiB each; the volume size is the knob. Nothing is uploaded by this script."""
import argparse
import concurrent.futures as cf
import hashlib
import json
import lzma
import os
import shutil
import struct
import time

HERE = os.path.dirname(os.path.abspath(__file__))


def compress_chunk(data, preset):
    return lzma.compress(data, format=lzma.FORMAT_ALONE, filters=[{"id": lzma.FILTER_LZMA1, "preset": preset, "dict_size": 32 << 20}])


class Volumes:
    def __init__(self, prefix, limit):
        self.prefix, self.limit, self.n, self.f, self.used, self.h, self.vols = prefix, limit, 0, None, 0, None, []

    def _open(self):
        self.n += 1
        name = "%s.%03d" % (self.prefix, self.n)
        self.f = open(name, "wb")
        self.h = hashlib.sha256()
        self.used = 0
        self.vols.append({"file": os.path.basename(name), "size": 0, "sha256": ""})

    def _close(self):
        if self.f:
            self.f.close()
            self.vols[-1]["size"] = self.used
            self.vols[-1]["sha256"] = self.h.hexdigest()
            self.f = None

    def write(self, b):
        while b:
            if not self.f:
                self._open()
            room = self.limit - self.used
            part = b[:room]
            self.f.write(part)
            self.h.update(part)
            self.used += len(part)
            b = b[len(part):]
            if self.used >= self.limit:
                self._close()

    def finish(self):
        self._close()


def stream_chunks(pkg, man, size):
    """The records of all files as chunks of `size` bytes (the last one shorter); also counts the raw bytes in the generator's attribute."""
    buf = bytearray()
    for e in man["files"]:
        rel = e["file"]
        path = os.path.join(pkg, rel)
        name = rel.encode("utf-8")
        buf += struct.pack("<H", len(name)) + name + struct.pack("<Q", os.path.getsize(path))
        with open(path, "rb") as f:
            while True:
                b = f.read(8 << 20)
                if not b:
                    break
                buf += b
                while len(buf) >= size:
                    yield rel, bytes(buf[:size])
                    del buf[:size]
    if buf:
        yield "", bytes(buf)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--scale", type=int, required=True)
    ap.add_argument("--volume-gib", type=float, default=1.9)
    ap.add_argument("--preset", type=int, default=5)
    ap.add_argument("--workers", type=int, default=2)
    ap.add_argument("--chunk-mib", type=int, default=64)
    ap.add_argument("--out", default=os.path.join(HERE, "out", "assets"))
    ap.add_argument("--pkg", default="", help="a package folder (default: the one of the scale under out)")
    ap.add_argument("--base", default="", help="address of the folder the volumes are downloaded from (the data release); written as \"base\" into the assets json")
    a = ap.parse_args()
    if a.pkg:
        pkg = os.path.abspath(a.pkg)
    else:
        pkgdir = [d for d in os.listdir(os.path.join(HERE, "out")) if d.startswith("F4U_HD_x%d_" % a.scale)]
        if not pkgdir:
            raise SystemExit("build the package first (build_package.py)")
        pkg = os.path.join(HERE, "out", pkgdir[0])
    ver = os.path.basename(pkg).split("_")[-1]
    man = json.load(open(os.path.join(pkg, "manifest.json")))
    os.makedirs(a.out, exist_ok=True)
    shutil.copyfile(os.path.join(pkg, "manifest.json"), os.path.join(a.out, "F4U_HD_manifest_x%d.json" % a.scale))
    prefix = os.path.join(a.out, "F4U_HD_x%d_%s.lzma" % (a.scale, ver))
    for old in os.listdir(a.out):
        if old.startswith(os.path.basename(prefix)):
            os.remove(os.path.join(a.out, old))
    vols = Volumes(prefix, int(a.volume_gib * (1 << 30)))
    raw = 0
    t0 = time.time()
    pending = []
    with cf.ProcessPoolExecutor(max_workers=a.workers) as pool:
        def drain(limit):
            while len(pending) > limit:
                rel, n, fut = pending.pop(0)
                vols.write(fut.result())
                print("%6.0fs  %s  %.2f GB raw done, %.2f GB compressed" % (time.time() - t0, rel, n / 1e9, sum(v["size"] for v in vols.vols) / 1e9 + vols.used * (vols.f is not None) / 1e9), flush=True)
        for rel, chunk in stream_chunks(pkg, man, a.chunk_mib << 20):
            raw += len(chunk)
            pending.append((rel, raw, pool.submit(compress_chunk, chunk, a.preset)))
            drain(a.workers + 1)
        drain(0)
    vols.finish()
    total = sum(v["size"] for v in vols.vols)
    json.dump({"version": ver, "scale": a.scale, "raw_bytes": raw, "compressed_bytes": total, "preset": a.preset, "streams_of_mib": a.chunk_mib, "volumes": vols.vols, **({"base": a.base} if a.base else {})}, open(os.path.join(a.out, "F4U_HD_assets_x%d.json" % a.scale), "w"), indent=1)
    print("done: %d volume(s), %.3f GB (%.3f GiB) compressed from %.3f GB, %.0f s" % (len(vols.vols), total / 1e9, total / 2 ** 30, raw / 1e9, time.time() - t0))


if __name__ == "__main__":
    main()
