#!/usr/bin/env python3
"""Inspect and transform JPEG 2000 codestreams using only Python's stdlib."""

from __future__ import annotations

import argparse
import hashlib
import json
import random
import struct
import sys
import tempfile
from pathlib import Path
from typing import Any


class J2KError(ValueError):
    """A malformed or unsupported JPEG 2000 input was encountered."""


ENUM_CS = {16: "sRGB", 17: "grayscale", 18: "sYCC"}
PROGRESSION = {0: "LRCP", 1: "RLCP", 2: "RPCL", 3: "PCRL", 4: "CPRL"}


def be16(data: bytes, offset: int) -> int:
    if offset < 0 or offset + 2 > len(data):
        raise J2KError("truncated 16-bit field")
    return struct.unpack_from(">H", data, offset)[0]


def be32(data: bytes, offset: int) -> int:
    if offset < 0 or offset + 4 > len(data):
        raise J2KError("truncated 32-bit field")
    return struct.unpack_from(">I", data, offset)[0]


def boxes(data: bytes, start: int = 0, end: int | None = None) -> list[dict[str, Any]]:
    end = len(data) if end is None else end
    if start < 0 or end < start or end > len(data):
        raise J2KError("invalid JP2 box bounds")
    found = []
    offset = start
    while offset < end:
        if end - offset < 8:
            if any(data[offset:end]):
                raise J2KError(f"trailing bytes at JP2 offset {offset}")
            break
        lbox = be32(data, offset)
        kind = data[offset + 4:offset + 8].decode("latin1")
        header = 8
        if lbox == 1:
            if end - offset < 16:
                raise J2KError(f"truncated XLBox for {kind!r}")
            length = struct.unpack_from(">Q", data, offset + 8)[0]
            header = 16
        elif lbox == 0:
            length = end - offset
        else:
            length = lbox
        if length < header or length > end - offset:
            raise J2KError(f"invalid JP2 box length {length} for {kind!r} at {offset}")
        item = {
            "type": kind,
            "offset": offset,
            "length": length,
            "header_size": header,
            "payload_offset": offset + header,
            "payload_size": length - header,
        }
        if kind in ("jp2h", "res "):
            item["children"] = boxes(data, offset + header, offset + length)
        found.append(item)
        offset += length
        if lbox == 0:
            break
    return found


def walk_boxes(items: list[dict[str, Any]]):
    for item in items:
        yield item
        yield from walk_boxes(item.get("children", []))


def find_box(items: list[dict[str, Any]], kind: str) -> dict[str, Any] | None:
    return next((item for item in walk_boxes(items) if item["type"] == kind), None)


def codestream(data: bytes) -> tuple[bytes, list[dict[str, Any]] | None]:
    if data.startswith(b"\xff\x4f"):
        return data, None
    if len(data) < 12 or data[4:8] != b"jP  " or data[8:12] != b"\x0d\x0a\x87\x0a":
        raise J2KError("input is neither a raw J2K codestream nor a JP2 container")
    parsed_boxes = boxes(data)
    box = find_box(parsed_boxes, "jp2c")
    if box is None or box["payload_size"] < 2:
        raise J2KError("JP2 container has no non-empty jp2c codestream box")
    stream = data[box["payload_offset"]:box["payload_offset"] + box["payload_size"]]
    if not stream.startswith(b"\xff\x4f"):
        raise J2KError("jp2c payload does not start with the SOC marker")
    return stream, parsed_boxes


def inspect_codestream(stream: bytes) -> dict[str, Any]:
    if len(stream) < 2 or stream[:2] != b"\xff\x4f":
        raise J2KError("missing JPEG 2000 SOC marker")
    result: dict[str, Any] = {"size": len(stream), "markers": [], "siz": None,
                              "cod": None, "qcd": None, "nlt": []}
    offset = 2
    while offset + 1 < len(stream):
        if stream[offset] != 0xFF:
            raise J2KError(f"expected marker prefix at codestream offset {offset}")
        while offset < len(stream) and stream[offset] == 0xFF:
            offset += 1
        if offset >= len(stream):
            raise J2KError("truncated marker code")
        marker = stream[offset]
        offset += 1
        if marker in (0x90, 0x93, 0xD9):
            result["markers"].append({"code": f"FF{marker:02X}", "name": {0x90: "SOT", 0x93: "SOD", 0xD9: "EOC"}[marker]})
            break
        if offset + 2 > len(stream):
            raise J2KError("truncated marker segment length")
        length = be16(stream, offset)
        if length < 2 or length > len(stream) - offset:
            raise J2KError(f"invalid marker segment length {length} for FF{marker:02X}")
        payload_start = offset + 2
        payload_end = offset + length
        payload = stream[payload_start:payload_end]
        name = {0x51: "SIZ", 0x52: "COD", 0x5C: "QCD", 0x76: "NLT"}.get(marker, f"FF{marker:02X}")
        result["markers"].append({"code": f"FF{marker:02X}", "name": name, "length": length})
        if marker == 0x51:
            if len(payload) < 36:
                raise J2KError("SIZ marker is shorter than its fixed fields")
            xsiz, ysiz, xosiz, yosiz, xtsiz, ytsiz, xtosiz, ytosiz, components = struct.unpack_from(
                ">IIIIIIIIH", payload, 2)
            expected = 36 + components * 3
            if (components == 0 or len(payload) < expected or not xtsiz or not ytsiz
                    or xsiz < xosiz or ysiz < yosiz or xsiz < xtosiz or ysiz < ytosiz):
                raise J2KError("SIZ marker has an invalid component table")
            component_info = []
            for index in range(components):
                ssiz, xrsiz, yrsiz = payload[36 + index * 3:39 + index * 3]
                if not xrsiz or not yrsiz:
                    raise J2KError(f"SIZ component {index} has zero subsampling")
                component_info.append({"index": index, "precision": (ssiz & 0x7F) + 1,
                                       "signed": bool(ssiz & 0x80), "subsampling": [xrsiz, yrsiz]})
            result["siz"] = {
                "rsiz": be16(payload, 0), "width": xsiz - xosiz, "height": ysiz - yosiz,
                "image_origin": [xosiz, yosiz], "tile_size": [xtsiz, ytsiz],
                "tile_origin": [xtosiz, ytosiz], "tile_count": [
                    (xsiz - xtosiz + xtsiz - 1) // xtsiz,
                    (ysiz - ytosiz + ytsiz - 1) // ytsiz,
                ], "components": component_info,
            }
        elif marker == 0x52:
            if len(payload) < 10:
                raise J2KError("COD marker is shorter than its fixed fields")
            result["cod"] = {
                "scod": payload[0], "progression_order": PROGRESSION.get(payload[1], f"unknown({payload[1]})"),
                "layers": be16(payload, 2), "mct": payload[4], "decomposition_levels": payload[5],
                "codeblock_size": [1 << (payload[6] + 2), 1 << (payload[7] + 2)],
                "codeblock_style": payload[8], "wavelet_transform": payload[9],
            }
        elif marker == 0x5C:
            if not payload:
                raise J2KError("QCD marker has no Sqcd field")
            result["qcd"] = {"sqcd": payload[0], "quantization_style": payload[0] & 0x1F,
                             "guard_bits": payload[0] >> 5, "step_bytes": max(0, len(payload) - 1)}
        elif marker == 0x76:
            if len(payload) < 4:
                raise J2KError("NLT marker is shorter than its fixed fields")
            result["nlt"].append({"component": be16(payload, 0), "bit_depth": payload[2],
                                  "type": payload[3], "marker_length": length})
        offset = payload_end
    if result["siz"] is None:
        raise J2KError("main header contains no SIZ marker")
    return result


def inspect_bytes(data: bytes, source: str = "<memory>") -> dict[str, Any]:
    stream, parsed_boxes = codestream(data)
    codestream_info = inspect_codestream(stream)
    box_info = []
    if parsed_boxes is not None:
        for item in walk_boxes(parsed_boxes):
            summary: dict[str, Any] = {k: item[k] for k in ("type", "offset", "length", "payload_size")}
            start = item["payload_offset"]
            end = start + item["payload_size"]
            payload = data[start:end]
            if item["type"] == "ihdr":
                if len(payload) < 14:
                    raise J2KError("ihdr box is too short")
                height, width, count = struct.unpack_from(">IIH", payload, 0)
                summary["image"] = {"width": width, "height": height, "components": count,
                                    "bits_per_component": payload[10], "compression": payload[11],
                                    "unknown_colorspace": payload[12], "intellectual_property": payload[13]}
            elif item["type"] == "colr":
                if len(payload) < 3:
                    raise J2KError("colr box is too short")
                summary["method"] = payload[0]
                summary["precedence"] = payload[1]
                summary["approximation"] = payload[2]
                if payload[0] == 1:
                    if len(payload) < 7:
                        raise J2KError("enumerated colr box has no EnumCS")
                    enumcs = be32(payload, 3)
                    summary["enumcs"] = enumcs
                    summary["colorspace"] = ENUM_CS.get(enumcs, "unknown")
                elif payload[0] in (2, 3):
                    summary["icc_profile_size"] = len(payload) - 3
            elif item["type"] == "cdef":
                if len(payload) >= 2:
                    count = be16(payload, 0)
                    summary["channel_count"] = count
                    summary["channels"] = [list(struct.unpack_from(">HHH", payload, 2 + i * 6))
                                           for i in range(min(count, max(0, (len(payload) - 2) // 6)))]
                    summary["valid_entries"] = 2 + count * 6 <= len(payload)
            elif item["type"] in ("pclr", "cmap", "res "):
                summary["data_bytes"] = len(payload)
            box_info.append(summary)
    return {"source": source, "size": len(data), "sha256": hashlib.sha256(data).hexdigest(),
            "container": "JP2" if parsed_boxes is not None else "J2K",
            "jp2_boxes": box_info, "codestream": codestream_info}


def box(kind: bytes, payload: bytes) -> bytes:
    length = len(payload) + 8
    if length <= 0xFFFFFFFF:
        return struct.pack(">I4s", length, kind) + payload
    return struct.pack(">I4sQ", 1, kind, length + 8) + payload


def wrap_jp2(raw: bytes, enumcs: int, icc: bytes | None = None) -> bytes:
    if enumcs not in (16, 17, 18):
        raise J2KError("--enumcs must be one of 16, 17, or 18")
    stream, _ = codestream(raw)
    meta = inspect_codestream(stream)
    siz = meta["siz"]
    components = siz["components"]
    precisions = {c["precision"] for c in components}
    signed = {c["signed"] for c in components}
    bpc = ((next(iter(precisions)) - 1) | (0x80 if next(iter(signed)) else 0)) if len(precisions) == len(signed) == 1 else 255
    ihdr = struct.pack(">IIHBBBB", siz["height"], siz["width"], len(components), bpc, 7, 0, 0)
    colr = box(b"colr", bytes([1, 0, 0]) + struct.pack(">I", enumcs))
    if icc is not None:
        colr += box(b"colr", bytes([2, 0, 0]) + icc)
    signature = box(b"jP  ", b"\x0d\x0a\x87\x0a")
    ftyp = box(b"ftyp", b"jp2 \x00\x00\x00\x00jp2 ")
    jp2h = box(b"jp2h", box(b"ihdr", ihdr) + colr)
    return signature + ftyp + jp2h + box(b"jp2c", stream)


def corrupt_bytes(data: bytes, mode: str, seed: int, at_byte: int | None) -> bytes:
    stream, _ = codestream(data)
    inspect_codestream(stream)
    rng = random.Random(seed)
    output = bytearray(data)
    if mode == "flip":
        position = at_byte if at_byte is not None else rng.randrange(len(output))
        if position < 0 or position >= len(output):
            raise J2KError("--at-byte is outside the input")
        output[position] ^= 1 << rng.randrange(8)
    elif mode == "truncate":
        cut = at_byte if at_byte is not None else rng.randrange(1, len(output))
        if cut <= 0 or cut >= len(output):
            raise J2KError("truncate position must be between byte 1 and input length - 1")
        del output[cut:]
    elif mode == "zero-header":
        start = at_byte if at_byte is not None else 0
        if start < 0 or start >= len(output):
            raise J2KError("--at-byte is outside the input")
        count = min(len(output) - start, 16 + rng.randrange(49))
        output[start:start + count] = b"\0" * count
    else:
        raise J2KError(f"unknown corruption mode: {mode}")
    return bytes(output)


def command_info(args: argparse.Namespace) -> int:
    data = args.file.read_bytes()
    result = inspect_bytes(data, str(args.file))
    if args.json:
        print(json.dumps(result, indent=2, ensure_ascii=False))
    else:
        print(f"{result['container']} {result['source']} ({result['size']} bytes, SHA-256 {result['sha256']})")
        for item in result["jp2_boxes"]:
            extra = []
            for key in ("image", "method", "enumcs", "colorspace", "icc_profile_size", "channel_count", "data_bytes"):
                if key in item:
                    extra.append(f"{key}={item[key]}")
            print(f"  box {item['type']!r}: offset={item['offset']} length={item['length']} " + " ".join(extra))
        cs = result["codestream"]
        print(f"  SIZ: {json.dumps(cs['siz'], ensure_ascii=False)}")
        print(f"  COD: {json.dumps(cs['cod'], ensure_ascii=False)}")
        print(f"  QCD: {json.dumps(cs['qcd'], ensure_ascii=False)}")
        print(f"  NLT: {json.dumps(cs['nlt'], ensure_ascii=False)}")
    return 0


def synthetic_stream() -> bytes:
    comps = bytes([7, 1, 1]) * 3
    siz_payload = (struct.pack(">HIIIIIIIIH", 0, 16, 16, 0, 0, 16, 16, 0, 0, 3) + comps)
    cod_payload = bytes([0, 0]) + struct.pack(">H", 1) + bytes([1, 5, 3, 3, 0, 0])
    qcd_payload = bytes([0x40, 0])
    return b"\xff\x4f" + b"\xff\x51" + struct.pack(">H", len(siz_payload) + 2) + siz_payload + \
        b"\xff\x52" + struct.pack(">H", len(cod_payload) + 2) + cod_payload + \
        b"\xff\x5c" + struct.pack(">H", len(qcd_payload) + 2) + qcd_payload + b"\xff\x90"


def command_self_test(_: argparse.Namespace) -> int:
    raw = synthetic_stream()
    info = inspect_bytes(raw)
    assert info["container"] == "J2K" and info["codestream"]["siz"]["width"] == 16
    wrapped = wrap_jp2(raw, 18)
    jp2_info = inspect_bytes(wrapped)
    assert jp2_info["container"] == "JP2" and any(box.get("enumcs") == 18 for box in jp2_info["jp2_boxes"])
    with tempfile.TemporaryDirectory(prefix="j2k-tools-") as temp_name:
        temp = Path(temp_name)
        raw_path, jp2_path = temp / "a.j2k", temp / "b.jp2"
        raw_path.write_bytes(raw)
        jp2_path.write_bytes(wrapped)
        first = corrupt_bytes(raw, "flip", 21, None)
        second = corrupt_bytes(raw, "flip", 21, None)
        assert first == second
        splice_dir = temp / "splice"
        splice_dir.mkdir()
        streams = [codestream(raw)[0], codestream(wrapped)[0]]
        (splice_dir / "sequence.j2k").write_bytes(b"".join(streams))
        assert (splice_dir / "sequence.j2k").read_bytes() == raw + raw
    rng = random.Random(8017)
    parse_errors = 0
    for _ in range(1000):
        mutated = bytearray(raw)
        for __ in range(1 + rng.randrange(4)):
            if rng.randrange(2) or len(mutated) <= 1:
                position = rng.randrange(len(mutated))
                mutated[position] ^= 1 << rng.randrange(8)
            else:
                del mutated[rng.randrange(1, len(mutated)):]
        try:
            inspect_bytes(bytes(mutated))
        except J2KError:
            parse_errors += 1
    print(f"j2k_tools self-test: wrap, info, deterministic corruption, splice, and 1000 mutations PASS ({parse_errors} rejected safely)")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    info = sub.add_parser("info", help="inspect a JP2 or J2K file")
    info.add_argument("file", type=Path)
    info.add_argument("--json", action="store_true")
    info.set_defaults(func=command_info)
    wrap = sub.add_parser("wrap-jp2", help="wrap a raw J2K codestream in a JP2 container")
    wrap.add_argument("input", type=Path)
    wrap.add_argument("output", type=Path)
    wrap.add_argument("--enumcs", type=int, required=True, choices=(16, 17, 18))
    wrap.add_argument("--icc", type=Path)
    wrap.set_defaults(func=lambda a: (a.output.parent.mkdir(parents=True, exist_ok=True),
                                      a.output.write_bytes(wrap_jp2(a.input.read_bytes(), a.enumcs,
                                                                    a.icc.read_bytes() if a.icc else None)), 0)[-1])
    corrupt = sub.add_parser("corrupt", help="write deterministic input corruption")
    corrupt.add_argument("input", type=Path)
    corrupt.add_argument("output", type=Path)
    corrupt.add_argument("--mode", choices=("flip", "truncate", "zero-header"), required=True)
    corrupt.add_argument("--seed", type=int, required=True)
    corrupt.add_argument("--at-byte", type=int)
    corrupt.set_defaults(func=lambda a: (a.output.parent.mkdir(parents=True, exist_ok=True),
                                         a.output.write_bytes(corrupt_bytes(a.input.read_bytes(), a.mode,
                                                                            a.seed, a.at_byte)), 0)[-1])
    splice = sub.add_parser("splice", help="concatenate codestream frames and emit a frame manifest")
    splice.add_argument("frames", nargs="+", type=Path)
    splice.add_argument("--out", type=Path, required=True)
    def command_splice(a: argparse.Namespace) -> int:
        a.out.mkdir(parents=True, exist_ok=True)
        entries = []
        streams = []
        for index, path in enumerate(a.frames):
            source = path.read_bytes()
            stream, _ = codestream(source)
            details = inspect_codestream(stream)
            frame_name = f"frame_{index:06d}.j2k"
            (a.out / frame_name).write_bytes(stream)
            streams.append(stream)
            entries.append({"index": index, "source": str(path), "file": frame_name,
                            "size": len(stream), "sha256": hashlib.sha256(stream).hexdigest(),
                            "width": details["siz"]["width"], "height": details["siz"]["height"],
                            "coding": details["cod"],
                            "components": details["siz"]["components"]})
        sequence = b"".join(streams)
        sequence_path = a.out / "sequence.j2k"
        sequence_path.write_bytes(sequence)
        manifest = {"frames": entries, "sequence": "sequence.j2k",
                    "sequence_size": len(sequence), "sequence_sha256": hashlib.sha256(sequence).hexdigest()}
        (a.out / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        print(f"spliced {len(entries)} frames into {sequence_path}")
        return 0
    splice.set_defaults(func=command_splice)
    selftest = sub.add_parser("self-test", help="run GPU-free parser and mutation checks")
    selftest.set_defaults(func=command_self_test)
    args = parser.parse_args(argv)
    try:
        return args.func(args)
    except (OSError, J2KError, AssertionError, struct.error) as exc:
        print(f"j2k_tools: ERROR: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
