#!/usr/bin/env python3
"""Pack AuroraOS ELF32 binaries and partition CSVs into Espressif ESP32-S31 images.

Pure Python 3 standard-library utility (no esptool dependency required at build time):
  1. `app` subcommand: converts an ELF32 RISC-V binary into an Espressif standard
     app image (24-byte esp_image_header_t + segment headers + payloads + 16-byte
     aligned XOR checksum seeded with 0xEF + trailing 32-byte SHA-256 digest).
  2. `parttable` subcommand: compiles an ESP-IDF partition CSV into a 4096-byte
     binary partition table (0xAA50 entries + 0xEBEB MD5 checksum + 0xFF padding).
  3. `--self-test`: runs built-in verification of both packers.
"""

import argparse
import hashlib
import os
import struct
import sys
import tempfile

ESP_IMAGE_HEADER_MAGIC = 0xE9
ESP_CHECKSUM_SEED = 0xEF
ESP_SPI_MODE_QIO = 0x02
# Upper nibble 0x4 = 16 MiB flash size, lower nibble 0xF = 80 MHz flash freq.
ESP_SPI_SIZE_16MB_FREQ_80M = 0x4F
ESP_WP_PIN_DISABLED = 0xEE

PARTITION_MAGIC = 0x50AA  # Little-endian 0xAA 0x50 on disk
MD5_MAGIC = b"\xEB\xEB" + b"\xFF" * 14
PARTTABLE_SIZE = 0x1000

PT_LOAD = 1

TYPE_MAP = {
    "app": 0x00,
    "data": 0x01,
}

SUBTYPE_MAP = {
    0x00: {
        "factory": 0x00,
        **{f"ota_{i}": 0x10 + i for i in range(16)},
        "test": 0x20,
    },
    0x01: {
        "ota": 0x00,
        "phy": 0x01,
        "nvs": 0x02,
        "coredump": 0x03,
        "nvs_keys": 0x04,
        "efuse": 0x05,
        "undefined": 0x06,
        "esphttpd": 0x80,
        "fat": 0x81,
        "spiffs": 0x82,
        "littlefs": 0x83,
    },
}


def parse_elf32_load_segments(elf_bytes: bytes):
    """Return (entry_point, list[(vaddr, data)]) from an ELF32 little-endian image."""
    if len(elf_bytes) < 52 or elf_bytes[:4] != b"\x7fELF":
        raise ValueError("Not a valid ELF binary")
    ei_class = elf_bytes[4]
    ei_data = elf_bytes[5]
    if ei_class != 1 or ei_data != 1:
        raise ValueError(f"Expected ELF32 little-endian, got class={ei_class} data={ei_data}")

    e_entry, e_phoff = struct.unpack_from("<II", elf_bytes, 24)
    e_phentsize, e_phnum = struct.unpack_from("<HH", elf_bytes, 42)

    segments = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_offset, p_vaddr, _p_paddr, p_filesz, _p_memsz, _p_flags, _p_align = (
            struct.unpack_from("<IIIIIIII", elf_bytes, off)
        )
        if p_type == PT_LOAD and p_filesz > 0:
            payload = elf_bytes[p_offset : p_offset + p_filesz]
            # ESP segment payloads must be 4-byte padded.
            pad = (-len(payload)) % 4
            if pad:
                payload += b"\x00" * pad
            segments.append((p_vaddr, payload))

    if not segments:
        raise ValueError("ELF contains no non-empty PT_LOAD segments")
    return e_entry, segments


def build_esp_app_image(entry: int, segments, chip_id: int = 0x0012) -> bytes:
    """Pack (entry, [(load_addr, payload)]) into an Espressif app .bin image."""
    if len(segments) > 16:
        raise ValueError(f"Too many load segments ({len(segments)} > 16)")

    # 8-byte common header + 16-byte extended header = 24 bytes
    common_hdr = struct.pack(
        "<BBBBI",
        ESP_IMAGE_HEADER_MAGIC,
        len(segments),
        ESP_SPI_MODE_QIO,
        ESP_SPI_SIZE_16MB_FREQ_80M,
        entry,
    )
    ext_hdr = struct.pack(
        "<BBBBHB8sB",
        ESP_WP_PIN_DISABLED,  # wp_pin
        0x00,                 # clk/q drv
        0x00,                 # d/hd drv
        0x00,                 # cs/wp drv
        chip_id,              # chip_id (ESP32-S31)
        0x00,                 # min_chip_rev
        b"\x00" * 8,          # min/max_chip_rev_full + reserved
        0x01,                 # hash_appended = 1 (SHA-256 appended)
    )

    out = bytearray(common_hdr + ext_hdr)
    checksum = ESP_CHECKSUM_SEED
    for load_addr, payload in segments:
        out.extend(struct.pack("<II", load_addr, len(payload)))
        out.extend(payload)
        for b in payload:
            checksum ^= b

    # Pad to 16-byte boundary leaving 1 byte at offset 15 for XOR checksum
    pad_len = (15 - (len(out) % 16)) % 16
    out.extend(b"\x00" * pad_len)
    out.append(checksum & 0xFF)

    # Append 32-byte SHA-256 over entire image before digest
    digest = hashlib.sha256(out).digest()
    out.extend(digest)
    return bytes(out)


def _parse_int(val: str) -> int:
    s = val.strip()
    if s.lower().endswith("k"):
        return int(s[:-1], 0) * 1024
    if s.lower().endswith("m"):
        return int(s[:-1], 0) * 1024 * 1024
    return int(s, 0)


def build_partition_table(csv_text: str) -> bytes:
    """Compile an ESP-IDF partition CSV into a 4096-byte binary partition table."""
    entries = bytearray()
    for raw_line in csv_text.splitlines():
        line = raw_line.split("#", 1)[0].strip()
        if not line:
            continue
        cols = [c.strip() for c in line.split(",")]
        if len(cols) < 5:
            raise ValueError(f"Malformed partition row: {raw_line!r}")

        name = cols[0].encode("utf-8")[:15]
        p_type = TYPE_MAP[cols[1].lower()] if cols[1].lower() in TYPE_MAP else _parse_int(cols[1])
        st_key = cols[2].lower()
        if p_type in SUBTYPE_MAP and st_key in SUBTYPE_MAP[p_type]:
            p_subtype = SUBTYPE_MAP[p_type][st_key]
        else:
            p_subtype = _parse_int(cols[2])
        offset = _parse_int(cols[3])
        size = _parse_int(cols[4])
        flags = 0
        if len(cols) >= 6 and cols[5]:
            if "encrypted" in cols[5].lower():
                flags |= 0x01
            if "readonly" in cols[5].lower():
                flags |= 0x02

        entries.extend(
            struct.pack("<HBBII16sI", PARTITION_MAGIC, p_type, p_subtype, offset, size, name.ljust(16, b"\x00"), flags)
        )

    if not entries:
        raise ValueError("Partition table CSV produced zero entries")

    md5_digest = hashlib.md5(entries).digest()
    out = bytearray(entries)
    out.extend(MD5_MAGIC)
    out.extend(md5_digest)
    if len(out) > PARTTABLE_SIZE:
        raise ValueError(f"Partition table exceeds {PARTTABLE_SIZE} bytes")
    out.extend(b"\xFF" * (PARTTABLE_SIZE - len(out)))
    return bytes(out)


def run_self_test() -> int:
    # 1. Verify ESP app image framing, XOR checksum, and SHA-256 tail
    img = build_esp_app_image(0x42000000, [(0x42000000, b"\x13\x00\x00\x00"), (0x40800000, b"\xAA\x55\x00\xFF")])
    assert img[0] == ESP_IMAGE_HEADER_MAGIC, "bad magic"
    assert img[1] == 2, "bad segment count"
    assert img[2] == ESP_SPI_MODE_QIO and img[3] == ESP_SPI_SIZE_16MB_FREQ_80M
    assert img[23] == 0x01, "hash_appended flag missing"
    body, digest = img[:-32], img[-32:]
    assert len(body) % 16 == 0, "body not 16-byte aligned"
    assert hashlib.sha256(body).digest() == digest, "sha256 mismatch"
    expected_xor = ESP_CHECKSUM_SEED ^ 0x13 ^ 0xAA ^ 0x55 ^ 0xFF
    assert body[-1] == expected_xor, f"xor mismatch: {body[-1]:#x} != {expected_xor:#x}"

    # 2. Verify partition table binary output
    sample_csv = "nvs, data, nvs, 0x9000, 0x4000,\nota_0, app, ota_0, 0x10000, 0x380000,\nstorage, data, spiffs, 0x710000, 0x4E0000,\n"
    pt = build_partition_table(sample_csv)
    assert len(pt) == PARTTABLE_SIZE
    assert pt[0:2] == b"\xAA\x50"
    assert pt[32:34] == b"\xAA\x50"
    assert pt[96:98] == b"\xEB\xEB"
    assert pt[112:128] == hashlib.md5(pt[:96]).digest()

    # 3. Round-trip CLI check via temporary file
    with tempfile.TemporaryDirectory() as td:
        csv_path = os.path.join(td, "p.csv")
        out_path = os.path.join(td, "p.bin")
        with open(csv_path, "w", encoding="utf-8") as f:
            f.write(sample_csv)
        with open(out_path, "wb") as f:
            f.write(build_partition_table(open(csv_path, encoding="utf-8").read()))
        assert os.path.getsize(out_path) == PARTTABLE_SIZE

    print("[pack_esp32s31_image] self-test PASS")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Pack Espressif ESP32-S31 app images and partition tables.")
    parser.add_argument("--self-test", action="store_true", help="Run built-in packer self-tests")
    sub = parser.add_subparsers(dest="cmd")

    p_app = sub.add_parser("app", help="Convert ELF32 binary to ESP32-S31 .esp.bin image")
    p_app.add_argument("--elf", required=True, help="Input ELF32 executable")
    p_app.add_argument("--out", required=True, help="Output .esp.bin path")
    p_app.add_argument("--chip-id", default="0x0012", help="Espressif chip ID (default: 0x0012)")

    p_pt = sub.add_parser("parttable", help="Compile partition CSV into 4 KiB binary table")
    p_pt.add_argument("--csv", required=True, help="Input partition table CSV")
    p_pt.add_argument("--out", required=True, help="Output binary partition table path")

    args = parser.parse_args()
    if args.self_test:
        return run_self_test()

    if args.cmd == "app":
        with open(args.elf, "rb") as f:
            entry, segs = parse_elf32_load_segments(f.read())
        img = build_esp_app_image(entry, segs, chip_id=int(args.chip_id, 0))
        with open(args.out, "wb") as f:
            f.write(img)
        print(f"[pack_esp32s31_image] Packed {len(segs)} segment(s), entry={entry:#010x} -> {args.out} ({len(img)} bytes)")
        return 0

    if args.cmd == "parttable":
        with open(args.csv, "r", encoding="utf-8") as f:
            pt = build_partition_table(f.read())
        with open(args.out, "wb") as f:
            f.write(pt)
        print(f"[pack_esp32s31_image] Generated partition table -> {args.out} ({len(pt)} bytes)")
        return 0

    parser.print_help()
    return 1


if __name__ == "__main__":
    sys.exit(main())
