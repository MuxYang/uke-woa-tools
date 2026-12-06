#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Append an AOSP AVB 1.0 SHA256_RSA2048 hash footer to a Mu-Silicium UEFI boot.img.

Xiaomi Pad 7 (uke, SM7675) stock vbmeta chains `boot` (rollback_loc 3), so ABL
requires a valid AVB hash footer (`AVBf` + `AVB0` VBMeta) at the end of the 96 MiB
`boot_b` partition even with an unlocked bootloader.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import struct
from pathlib import Path

from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import padding, rsa

BOOT_PARTITION_SIZE = 100_663_296  # 96 MiB (24576 * 4096)


def pad_to(data: bytes, align: int) -> bytes:
    rem = len(data) % align
    return data if rem == 0 else data + b"\x00" * (align - rem)


def encode_avb_rsa2048_pubkey(pub: rsa.RSAPublicKey) -> bytes:
    nums = pub.public_numbers()
    n = nums.n
    num_bits = 2048
    b = 1 << 32
    n0inv = (b - pow(n % b, -1, b)) % b
    r = 1 << num_bits
    rr = pow(r, 2, n)
    return (
        struct.pack(">II", num_bits, n0inv)
        + n.to_bytes(256, "big")
        + rr.to_bytes(256, "big")
    )


def make_hash_descriptor(part_name: str, image_data: bytes, salt: bytes) -> bytes:
    digest = hashlib.sha256(salt + image_data).digest()
    pn_bytes = part_name.encode("ascii")
    alg_bytes = b"sha256".ljust(32, b"\x00")
    body = (
        struct.pack(
            ">Q32sIIII60s",
            len(image_data),
            alg_bytes,
            len(pn_bytes),
            len(salt),
            len(digest),
            0,
            b"\x00" * 60,
        )
        + pn_bytes
        + salt
        + digest
    )
    body = pad_to(body, 8)
    return struct.pack(">QQ", 2, len(body)) + body


def make_prop_descriptor(key: str, value: str) -> bytes:
    kb = key.encode("utf-8")
    vb = value.encode("utf-8")
    body = struct.pack(">QQ", len(kb), len(vb)) + kb + b"\x00" + vb + b"\x00"
    body = pad_to(body, 8)
    return struct.pack(">QQ", 0, len(body)) + body


def build_avb_image(
    src_path: Path,
    dst_path: Path,
    part_name: str = "boot",
    part_size: int = BOOT_PARTITION_SIZE,
    os_version: str = "14",
    security_patch: str = "2026-10-01",
) -> None:
    raw = src_path.read_bytes()
    if raw[:8] != b"ANDROID!":
        raise SystemExit(f"{src_path} does not start with ANDROID! magic")
    orig_data = pad_to(raw, 4096)

    # Generate ephemeral RSA-2048 key (accepted by unlocked bootloader)
    priv = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    pub_blob = encode_avb_rsa2048_pubkey(priv.public_key())

    salt = hashlib.sha256(b"uke-woa-boot-b-avb-salt").digest()
    descriptors = (
        make_hash_descriptor(part_name, orig_data, salt)
        + make_prop_descriptor("com.android.build.boot.os_version", os_version)
        + make_prop_descriptor("com.android.build.boot.security_patch", security_patch)
    )

    desc_off = 0
    desc_sz = len(descriptors)
    pk_off = desc_sz
    pk_sz = len(pub_blob)
    aux_block = pad_to(descriptors + pub_blob, 64)
    aux_sz = len(aux_block)

    hash_off = 0
    hash_sz = 32
    sig_off = 32
    sig_sz = 256
    auth_sz = 320  # pad_to(32 + 256, 64)

    rel_bytes = b"avbtool 1.4.0".ljust(48, b"\x00")
    header = struct.pack(
        ">4sIIQQIQQQQQQQQQQQII48s80s",
        b"AVB0",
        1,              # required_libavb_version_major
        0,              # required_libavb_version_minor
        auth_sz,        # authentication_data_block_size
        aux_sz,         # auxiliary_data_block_size
        1,              # AVB_ALGORITHM_TYPE_SHA256_RSA2048
        hash_off,
        hash_sz,
        sig_off,
        sig_sz,
        pk_off,
        pk_sz,
        0,              # public_key_metadata_offset
        0,              # public_key_metadata_size
        desc_off,
        desc_sz,
        0,              # rollback_index
        0,              # flags
        0,              # rollback_index_location
        rel_bytes,
        b"\x00" * 80,
    )
    assert len(header) == 256

    signed_payload = header + aux_block
    vbmeta_hash = hashlib.sha256(signed_payload).digest()
    vbmeta_sig = priv.sign(signed_payload, padding.PKCS1v15(), hashes.SHA256())
    assert len(vbmeta_sig) == 256

    # Self-verify signature before writing
    priv.public_key().verify(vbmeta_sig, signed_payload, padding.PKCS1v15(), hashes.SHA256())

    auth_block = pad_to(vbmeta_hash + vbmeta_sig, 64)
    assert len(auth_block) == auth_sz

    vbmeta_blob = header + auth_block + aux_block
    vbmeta_off = len(orig_data)
    vbmeta_sz = len(vbmeta_blob)
    if vbmeta_off + vbmeta_sz + 64 > part_size:
        raise SystemExit("Image + VBMeta exceeds partition size")

    footer = struct.pack(
        ">4sIIQQQ28s",
        b"AVBf",
        1,
        0,
        len(orig_data),
        vbmeta_off,
        vbmeta_sz,
        b"\x00" * 28,
    )
    assert len(footer) == 64

    # Write full sparse-friendly / partition-sized image with AVBf at exact last 64 bytes
    with dst_path.open("wb") as f:
        f.write(orig_data)
        f.write(vbmeta_blob)
        pad_len = part_size - (vbmeta_off + vbmeta_sz) - 64
        chunk = b"\x00" * (1024 * 1024)
        while pad_len >= len(chunk):
            f.write(chunk)
            pad_len -= len(chunk)
        if pad_len > 0:
            f.write(b"\x00" * pad_len)
        f.write(footer)

    assert dst_path.stat().st_size == part_size
    print(
        f"AVB_SIGNED_OK: {dst_path} ({part_size} B, orig={len(orig_data)} B, "
        f"vbmeta_off={vbmeta_off}, vbmeta_sz={vbmeta_sz}, sha256={hashlib.sha256(orig_data).hexdigest()[:16]})"
    )


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("input", type=Path)
    ap.add_argument("output", type=Path)
    ap.add_argument("--partition-size", type=int, default=BOOT_PARTITION_SIZE)
    args = ap.parse_args()
    build_avb_image(args.input, args.output, part_size=args.partition_size)


if __name__ == "__main__":
    main()
