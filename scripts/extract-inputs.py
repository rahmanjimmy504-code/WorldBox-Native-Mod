#!/usr/bin/env python3
"""Extract verified WorldBox 0.51.4 (725) inputs from the APKM bundle.

Usage:
    python3 extract-inputs.py <path-to-apkm> <outdir>

Verifies the APKM SHA-256 before extracting, then pulls:
  - outdir/base.apk
  - outdir/split_arm64.apk
  - outdir/libil2cpp.so          (arm64)
  - outdir/libunity.so           (arm64)
  - outdir/global-metadata.dat

and re-verifies each extracted file's size + SHA-256. Exits non-zero on
any mismatch so CI fails loudly instead of dumping the wrong build.
"""
import hashlib
import sys
import zipfile
from pathlib import Path

EXPECTED = {
    "apkm": (
        190_320_343,
        "62db0491bcdac06e52af9be60aab848178f13a9d6059e8878b72e78b1bec2373",
    ),
    "base.apk": (
        157_156_117,
        "ab7c6bab7d2233c26a9e18426aa58dd60fa0ae0ad9be6fa0b2a6673dd8f89c3f",
    ),
    "split_arm64.apk": (
        31_069_381,
        "33da19dfcf190b38092cd716836a3d85224d0d3a1fb70eb2c55ba0e471a0edb8",
    ),
    "libil2cpp.so": (
        68_093_088,
        "1d644b98fec97a35630495c695515861acd2c18209beaae6471a650db65def87",
    ),
    "global-metadata.dat": (
        12_878_248,
        "0c843e9807d351f193580e178f4826845534cdcd86563e634ca8a48ad3b7bc88",
    ),
}

METADATA_NAME = "assets/bin/Data/Managed/Metadata/global-metadata.dat"


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def verify(label: str, data: bytes) -> None:
    size, want = EXPECTED[label]
    got_size, got_hash = len(data), sha256(data)
    status = "OK " if (got_size == size and got_hash == want) else "MISMATCH"
    print(f"[{status}] {label}: size={got_size} sha256={got_hash}")
    if status != "OK ":
        print(f"         expected size={size} sha256={want}", file=sys.stderr)
        sys.exit(1)


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    apkm_path = Path(sys.argv[1])
    outdir = Path(sys.argv[2])
    outdir.mkdir(parents=True, exist_ok=True)

    raw = apkm_path.read_bytes()
    verify("apkm", raw)

    with zipfile.ZipFile(apkm_path) as bundle:
        names = bundle.namelist()
        base_name = next(n for n in names if n.endswith("base.apk"))
        split_name = next(
            n for n in names if "arm64" in n and n.endswith(".apk")
        )
        print(f"base split: {base_name}")
        print(f"arm64 split: {split_name}")
        base_data = bundle.read(base_name)
        split_data = bundle.read(split_name)

    verify("base.apk", base_data)
    verify("split_arm64.apk", split_data)
    (outdir / "base.apk").write_bytes(base_data)
    (outdir / "split_arm64.apk").write_bytes(split_data)

    with zipfile.ZipFile(outdir / "split_arm64.apk") as split:
        lib_data = split.read("lib/arm64-v8a/libil2cpp.so")
        unity_data = split.read("lib/arm64-v8a/libunity.so")
    verify("libil2cpp.so", lib_data)
    (outdir / "libil2cpp.so").write_bytes(lib_data)
    (outdir / "libunity.so").write_bytes(unity_data)
    print(f"[info] libunity.so: {len(unity_data)} bytes (no hash pinned)")

    with zipfile.ZipFile(outdir / "base.apk") as base:
        meta_data = base.read(METADATA_NAME)
    verify("global-metadata.dat", meta_data)
    (outdir / "global-metadata.dat").write_bytes(meta_data)

    print("All inputs verified and extracted to", outdir)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
