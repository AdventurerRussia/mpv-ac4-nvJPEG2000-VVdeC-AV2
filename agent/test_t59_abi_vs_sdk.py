#!/usr/bin/env python3
"""Compare the hand-written nvJPEG2000 loader declarations with SDK 0.12."""

from __future__ import annotations

import argparse
import ctypes
import re
import sys
from pathlib import Path

DEFAULT_SDK = Path(r"C:\Program Files\NVIDIA nvJPEG2K\v0.12\include\nvjpeg2k.h")
DEFAULT_LOADER = Path(r"R:\src\ffmpeg-upstream\libavcodec\nvjpeg2k_loader.h")

ENUMS = {
    "nvjpeg2kStatus_t": "nvjpeg2kStatus_t",
    "nvjpeg2kImageType_t": "nvjpeg2kImageType_t",
    "nvjpeg2kColorSpace_t": "nvjpeg2kColorSpace_t",
    "nvjpeg2kNLTType_t": "nvjpeg2kNLTType_t",
    "nvjpeg2kLibraryPropertyType": "libraryPropertyType",
}
PROPERTY_NAMES = {
    "MAJOR_VERSION": "NVJPEG2K_LIBRARY_MAJOR_VERSION",
    "MINOR_VERSION": "NVJPEG2K_LIBRARY_MINOR_VERSION",
    "PATCH_LEVEL": "NVJPEG2K_LIBRARY_PATCH_LEVEL",
}
STRUCTS = (
    "nvjpeg2kImageComponentInfo_t",
    "nvjpeg2kImageInfo_t",
    "nvjpeg2kImage_t",
    "nvjpeg2kNLTInfo_t",
    "nvjpeg2kDeviceAllocatorV2_t",
    "nvjpeg2kPinnedAllocatorV2_t",
)
FUNCTIONS = (
    "nvjpeg2kCreateSimple",
    "nvjpeg2kCreateV2",
    "nvjpeg2kDestroy",
    "nvjpeg2kDecodeStateCreate",
    "nvjpeg2kDecodeStateDestroy",
    "nvjpeg2kStreamCreate",
    "nvjpeg2kStreamDestroy",
    "nvjpeg2kStreamParse",
    "nvjpeg2kStreamGetImageInfo",
    "nvjpeg2kStreamGetImageComponentInfo",
    "nvjpeg2kDecode",
    "nvjpeg2kGetProperty",
    "nvjpeg2kStreamGetColorSpace",
    "nvjpeg2kStreamGetComponentNLTInfo",
)
CALLBACK_TYPES = {
    "nvjpeg2kDeviceMallocV2",
    "nvjpeg2kDeviceFreeV2",
    "nvjpeg2kPinnedMallocV2",
    "nvjpeg2kPinnedFreeV2",
}


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def enum_definitions(text: str) -> dict[str, dict[str, int]]:
    result: dict[str, dict[str, int]] = {}
    for match in re.finditer(
        r"typedef\s+enum(?:\s+[A-Za-z_]\w*)?\s*\{(.*?)\}\s*([A-Za-z_]\w*)\s*;",
        strip_comments(text),
        flags=re.S,
    ):
        values: dict[str, int] = {}
        current = -1
        for item in match.group(1).split(","):
            item = item.strip()
            if not item:
                continue
            entry = re.match(r"([A-Za-z_]\w*)\s*(?:=\s*(-?\d+))?\s*$", item)
            if not entry:
                continue
            name, number = entry.groups()
            current = int(number) if number is not None else current + 1
            values[name] = current
        result[match.group(2)] = values
    return result


def struct_definitions(text: str) -> dict[str, list[tuple[str, str]]]:
    result: dict[str, list[tuple[str, str]]] = {}
    for match in re.finditer(
        r"typedef\s+struct(?:\s+[A-Za-z_]\w*)?\s*\{(.*?)\}\s*([A-Za-z_]\w*)\s*;",
        strip_comments(text),
        flags=re.S,
    ):
        fields: list[tuple[str, str]] = []
        for declaration in match.group(1).split(";"):
            declaration = " ".join(declaration.split())
            if not declaration:
                continue
            field = re.fullmatch(r"(.+?\*+\s*|.+?\s+)([A-Za-z_]\w*)", declaration)
            if not field:
                field = re.fullmatch(r"(.+?)\s+([A-Za-z_]\w*)", declaration)
            if field:
                ctype = field.group(1).strip()
                name = field.group(2)
                fields.append((name, re.sub(r"\s*\*\s*", "*", ctype)))
        result[match.group(2)] = fields
    return result


def ctype_for(type_name: str):
    normalized = type_name.replace("const ", "").strip()
    if "*" in normalized or normalized in CALLBACK_TYPES:
        return ctypes.c_void_p
    builtins = {
        "uint8_t": ctypes.c_uint8,
        "uint32_t": ctypes.c_uint32,
        "size_t": ctypes.c_size_t,
        "nvjpeg2kImageType_t": ctypes.c_int,
        "nvjpeg2kNLTType_t": ctypes.c_int,
    }
    if normalized not in builtins:
        raise ValueError(f"unsupported structure field type: {type_name}")
    return builtins[normalized]


def struct_layouts(text: str) -> dict[str, tuple[int, dict[str, int], list[str]]]:
    definitions = struct_definitions(text)
    layouts = {}
    for name in STRUCTS:
        fields = definitions.get(name)
        if fields is None:
            raise ValueError(f"struct {name} is missing")
        cls = type(name, (ctypes.Structure,), {
            "_fields_": [(field, ctype_for(ctype)) for field, ctype in fields]
        })
        offsets = {field: getattr(cls, field).offset for field, _ in fields}
        layouts[name] = (ctypes.sizeof(cls), offsets, [field for field, _ in fields])
    return layouts


def parameter_type(parameter: str) -> str:
    parameter = " ".join(parameter.strip().split())
    if parameter == "void":
        return "void"
    parameter = re.sub(r"\s*\[[^]]*\]\s*$", "*", parameter)
    # SDK and loader declarations may put a pointer declarator's name directly
    # after '*', so remove an identifier only when a type/pointer precedes it.
    parameter = re.sub(r"(?<=[\s*])[A-Za-z_]\w*$", "", parameter)
    parameter = parameter.strip()
    parameter = re.sub(r"\s*\*\s*", "*", parameter)
    parameter = parameter.replace("nvjpeg2kLibraryPropertyType", "libraryPropertyType")
    parameter = parameter.replace("cudaStream_t", "void*")
    return parameter


def function_signatures(text: str, loader: bool) -> dict[str, tuple[str, ...]]:
    clean = strip_comments(text)
    if loader:
        pattern = re.compile(
            r"typedef\s+nvjpeg2kStatus_t\s*\(\*\s*PFN_(nvjpeg2k\w+)\s*\)\s*\((.*?)\)\s*;",
            re.S,
        )
    else:
        pattern = re.compile(
            r"nvjpeg2kStatus_t\s+NVJPEG2KAPI\s+(nvjpeg2k\w+)\s*\((.*?)\)\s*;",
            re.S,
        )
    result = {}
    for match in pattern.finditer(clean):
        if match.group(1) in FUNCTIONS:
            result[match.group(1)] = tuple(parameter_type(p) for p in match.group(2).split(","))
    return result


def compare_enums(sdk_text: str, loader_text: str) -> list[str]:
    sdk_enums = enum_definitions(sdk_text)
    loader_enums = enum_definitions(loader_text)
    errors = []
    for loader_name, sdk_name in ENUMS.items():
        sdk_values = sdk_enums.get(sdk_name)
        loader_values = loader_enums.get(loader_name)
        if sdk_values is None:
            errors.append(f"SDK enum {sdk_name} was not parsed")
            continue
        if loader_values is None:
            errors.append(f"loader enum {loader_name} was not parsed")
            continue
        if loader_name == "nvjpeg2kLibraryPropertyType":
            sdk_values = {PROPERTY_NAMES.get(k, k): v for k, v in sdk_values.items()}
        for name in sorted(sdk_values.keys() - loader_values.keys()):
            errors.append(f"{loader_name}: missing {name}={sdk_values[name]}")
        for name in sorted(loader_values.keys() - sdk_values.keys()):
            errors.append(f"{loader_name}: unexpected {name}={loader_values[name]}")
        for name in sorted(sdk_values.keys() & loader_values.keys()):
            if sdk_values[name] != loader_values[name]:
                errors.append(f"{loader_name}: {name} SDK={sdk_values[name]} loader={loader_values[name]}")
    return errors


def compare_layouts(sdk_text: str, loader_text: str) -> list[str]:
    sdk_layout = struct_layouts(sdk_text)
    loader_layout = struct_layouts(loader_text)
    errors = []
    for name in STRUCTS:
        sdk_size, sdk_offsets, sdk_fields = sdk_layout[name]
        loader_size, loader_offsets, loader_fields = loader_layout[name]
        if sdk_fields != loader_fields:
            errors.append(f"{name}: fields SDK={sdk_fields} loader={loader_fields}")
        if sdk_size != loader_size:
            errors.append(f"{name}: sizeof SDK={sdk_size} loader={loader_size}")
        for field in sorted(sdk_offsets.keys() | loader_offsets.keys()):
            sdk_offset = sdk_offsets.get(field, "missing")
            loader_offset = loader_offsets.get(field, "missing")
            if sdk_offset != loader_offset:
                errors.append(f"{name}.{field}: offsetof SDK={sdk_offset} loader={loader_offset}")
    return errors


def compare_signatures(sdk_text: str, loader_text: str) -> list[str]:
    sdk = function_signatures(sdk_text, loader=False)
    loader = function_signatures(loader_text, loader=True)
    errors = []
    for name in FUNCTIONS:
        if name not in sdk:
            errors.append(f"SDK prototype {name} was not parsed")
        if name not in loader:
            errors.append(f"loader prototype {name} was not parsed")
        if name in sdk and name in loader and sdk[name] != loader[name]:
            errors.append(f"{name} parameters SDK={sdk[name]} loader={loader[name]}")
    return errors


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdk", type=Path, default=DEFAULT_SDK)
    parser.add_argument("--loader", type=Path, default=DEFAULT_LOADER)
    args = parser.parse_args()
    if not args.sdk.is_file():
        print(f"T59 SKIP: nvJPEG2000 SDK header not found: {args.sdk}")
        return 2
    if not args.loader.is_file():
        print(f"T59 FAIL: loader header not found: {args.loader}")
        return 1
    if ctypes.sizeof(ctypes.c_void_p) != 8:
        print(f"T59 FAIL: expected x64 Python ABI, got {ctypes.sizeof(ctypes.c_void_p) * 8}-bit")
        return 1
    sdk_text = args.sdk.read_text(encoding="utf-8", errors="replace")
    loader_text = args.loader.read_text(encoding="utf-8", errors="replace")
    try:
        errors = compare_enums(sdk_text, loader_text)
        errors += compare_layouts(sdk_text, loader_text)
        errors += compare_signatures(sdk_text, loader_text)
    except ValueError as exc:
        print(f"T59 FAIL: {exc}")
        return 1
    if errors:
        print("T59 FAIL: loader differs from SDK 0.12:")
        for error in errors:
            print(f"  - {error}")
        return 1
    print(
        "T59 PASS: 5 enum groups, 6 x64 struct layouts, and "
        f"{len(FUNCTIONS)} function signatures match SDK 0.12."
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
