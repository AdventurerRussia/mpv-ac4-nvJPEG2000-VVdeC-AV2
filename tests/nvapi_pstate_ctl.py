#!/usr/bin/env python3
# -*- coding: utf-8 -*-
import argparse
import ctypes
import sys
import time
from ctypes import (POINTER, Structure, Union, byref, c_float, c_int32, c_ubyte,
                    c_uint16, c_uint32, c_uint64, c_void_p, sizeof)

PSTATE_ID = 0x1057EB71
NVAPI_OK = 0
ST_INCOMPATIBLE_STRUCT = -9
ST_SETTING_NOT_FOUND = -160
ST_PROFILE_NOT_FOUND = -163
ST_EXECUTABLE_NOT_FOUND = -166

IDS = dict(
    Initialize=0x0150E828,
    CreateSession=0x0694D52E,
    DestroySession=0xDAD9CFF8,
    LoadSettings=0x375DBD6B,
    SaveSettings=0xFCBC7E14,
    CreateProfile=0xCC176068,
    GetProfileInfo=0x61CD6FD6,
    FindProfileByName=0x7E4A9A0B,
    CreateApplication=0x4347A9DE,
    FindApplicationByName=0xEEE566B2,
    SetSetting=0x577DD202,
    GetSetting=0x73BF8338,
)

NvStr = c_uint16 * 2048


class _Bin(Structure):
    _fields_ = [("valueLength", c_uint32), ("valueData", c_ubyte * 4096)]


class _ValA(Union):
    _fields_ = [("u32", c_uint32), ("bin", _Bin), ("wsz", NvStr), ("u64", c_uint64), ("f32", c_float)]


class _ValB(Union):
    _fields_ = [("u32", c_uint32), ("bin", _Bin), ("wsz", NvStr), ("f32", c_float)]


def _setting_fields(V):
    return [
        ("version", c_uint32),
        ("settingName", NvStr),
        ("settingId", c_uint32),
        ("settingType", c_uint32),
        ("settingLocation", c_uint32),
        ("isCurrentPredefined", c_uint32),
        ("isPredefinedValid", c_uint32),
        ("predefined", V),
        ("current", V),
    ]


class SETTING_A(Structure):
    _fields_ = _setting_fields(_ValA)


class SETTING_B(Structure):
    _fields_ = _setting_fields(_ValB)


class PROFILE(Structure):
    _fields_ = [
        ("version", c_uint32),
        ("profileName", NvStr),
        ("gpuSupport", c_uint32),
        ("isPredefined", c_uint32),
        ("numOfApps", c_uint32),
        ("numOfSettings", c_uint32),
    ]


class APP4(Structure):
    _fields_ = [
        ("version", c_uint32),
        ("isPredefined", c_uint32),
        ("appName", NvStr),
        ("userFriendlyName", NvStr),
        ("launcher", NvStr),
        ("fileInFolder", NvStr),
        ("flags", c_uint32),
        ("commandLine", NvStr),
    ]


class APP3(Structure):
    _fields_ = [
        ("version", c_uint32),
        ("isPredefined", c_uint32),
        ("appName", NvStr),
        ("userFriendlyName", NvStr),
        ("launcher", NvStr),
        ("fileInFolder", NvStr),
        ("flags", c_uint32),
    ]


def ver(struct_cls, v):
    return sizeof(struct_cls) | (v << 16)


def ws(text):
    buf = NvStr()
    for i, ch in enumerate(text[:2047]):
        buf[i] = ord(ch)
    return buf


class DrsController:
    def __init__(self):
        dll = ctypes.CDLL("nvapi64.dll")
        qi = dll.nvapi_QueryInterface
        qi.restype = c_void_p
        qi.argtypes = [c_uint32]
        H = c_void_p
        sig = {
            "Initialize": [],
            "CreateSession": [POINTER(H)],
            "DestroySession": [H],
            "LoadSettings": [H],
            "SaveSettings": [H],
            "CreateProfile": [H, c_void_p, POINTER(H)],
            "GetProfileInfo": [H, H, c_void_p],
            "FindProfileByName": [H, POINTER(c_uint16), POINTER(H)],
            "CreateApplication": [H, H, c_void_p],
            "FindApplicationByName": [H, POINTER(c_uint16), POINTER(H), c_void_p],
            "SetSetting": [H, H, c_void_p],
            "GetSetting": [H, H, c_uint32, c_void_p],
        }
        self.f = {}
        for name, args in sig.items():
            ptr = qi(IDS[name])
            if not ptr:
                raise RuntimeError(f"Missing NVAPI symbol: {name}")
            self.f[name] = ctypes.CFUNCTYPE(c_int32, *args)(ptr)
        self.session = None
        self.setting_cls = None

    def __enter__(self):
        st = self.f["Initialize"]()
        if st != NVAPI_OK:
            raise RuntimeError(f"NvAPI_Initialize failed: {st}")
        s = c_void_p()
        st = self.f["CreateSession"](byref(s))
        if st != NVAPI_OK:
            raise RuntimeError(f"CreateSession failed: {st}")
        self.session = s
        st = self.f["LoadSettings"](s)
        if st != NVAPI_OK:
            self.__exit__(None, None, None)
            raise RuntimeError(f"LoadSettings failed: {st}")
        self._detect_setting_cls()
        return self

    def __exit__(self, exc_type, exc_val, exc_tb):
        if self.session is not None:
            self.f["DestroySession"](self.session)
            self.session = None

    def _detect_setting_cls(self):
        for cls in (SETTING_B, SETTING_A):
            x = cls()
            x.version = ver(cls, 1)
            h = c_void_p()
            st = self.f["FindProfileByName"](self.session, ws("Base Profile"), byref(h))
            if st != NVAPI_OK:
                st = self.f["CreateProfile"](
                    self.session,
                    byref(PROFILE(version=ver(PROFILE, 1), profileName=ws("_probe_tmp"), gpuSupport=0b111)),
                    byref(h),
                )
                if st != NVAPI_OK:
                    continue
            res = self.f["GetSetting"](self.session, h, PSTATE_ID, ctypes.addressof(x))
            if res != ST_INCOMPATIBLE_STRUCT:
                self.setting_cls = cls
                return
        self.setting_cls = SETTING_B

    def get_or_create_app_profile(self, exe_path):
        norm_path = exe_path.replace("\\", "/").lower()
        for cls, v in ((APP4, 4), (APP3, 3)):
            a = cls()
            a.version = ver(cls, v)
            h = c_void_p()
            st = self.f["FindApplicationByName"](self.session, ws(norm_path), byref(h), ctypes.addressof(a))
            if st == NVAPI_OK:
                return h
            if st not in (ST_EXECUTABLE_NOT_FOUND, ST_PROFILE_NOT_FOUND, ST_INCOMPATIBLE_STRUCT):
                raise RuntimeError(f"FindApplicationByName failed: {st}")

        h = c_void_p()
        st = self.f["FindProfileByName"](self.session, ws(norm_path), byref(h))
        if st != NVAPI_OK:
            p = PROFILE()
            p.version = ver(PROFILE, 1)
            p.profileName = ws(norm_path)
            p.gpuSupport = 0b111
            st = self.f["CreateProfile"](self.session, ctypes.addressof(p), byref(h))
            if st != NVAPI_OK:
                raise RuntimeError(f"CreateProfile failed: {st}")

        added = False
        for cls, v in ((APP4, 4), (APP3, 3)):
            a = cls()
            a.version = ver(cls, v)
            a.appName = ws(norm_path)
            a.userFriendlyName = ws(norm_path)
            st = self.f["CreateApplication"](self.session, h, ctypes.addressof(a))
            if st == NVAPI_OK:
                added = True
                break
            if st != ST_INCOMPATIBLE_STRUCT:
                raise RuntimeError(f"CreateApplication failed: {st}")
        if not added:
            raise RuntimeError("CreateApplication incompatible struct")
        return h

    def find_existing_app_profile(self, exe_path):
        norm_path = exe_path.replace("\\", "/").lower()
        for cls, v in ((APP4, 4), (APP3, 3)):
            a = cls()
            a.version = ver(cls, v)
            h = c_void_p()
            st = self.f["FindApplicationByName"](self.session, ws(norm_path), byref(h), ctypes.addressof(a))
            if st == NVAPI_OK:
                return h
        h = c_void_p()
        st = self.f["FindProfileByName"](self.session, ws(norm_path), byref(h))
        if st == NVAPI_OK:
            return h
        return None

    def get_pstate(self, h):
        if h is None:
            return None
        cls = self.setting_cls or SETTING_B
        x = cls()
        x.version = ver(cls, 1)
        st = self.f["GetSetting"](self.session, h, PSTATE_ID, ctypes.addressof(x))
        if st == NVAPI_OK:
            return int(x.current.u32)
        return None

    def set_pstate(self, exe_path, mode_value):
        h = self.get_or_create_app_profile(exe_path)
        current = self.get_pstate(h)
        if current == mode_value:
            return False, current
        cls = self.setting_cls or SETTING_B
        x = cls()
        x.version = ver(cls, 1)
        x.settingId = PSTATE_ID
        x.settingType = 0
        x.settingLocation = 0
        x.current.u32 = int(mode_value)
        st = self.f["SetSetting"](self.session, h, ctypes.addressof(x))
        if st != NVAPI_OK:
            raise RuntimeError(f"SetSetting failed: {st}")
        st = self.f["SaveSettings"](self.session)
        if st != NVAPI_OK:
            raise RuntimeError(f"SaveSettings failed: {st}")
        return True, current

    def verify_pstate(self, exe_path, expected_mode):
        h = self.find_existing_app_profile(exe_path)
        actual = self.get_pstate(h)
        if actual != int(expected_mode):
            raise RuntimeError(f"Verify mismatch: expected={expected_mode}, actual={actual}")
        return actual


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True)
    parser.add_argument("--mode", type=int)
    parser.add_argument("--query", action="store_true",
                        help="Read the resolved profile setting without writing it")
    parser.add_argument("--verify-delay", type=float, default=2.0)
    args = parser.parse_args()

    try:
        if args.query:
            with DrsController() as drs:
                h = drs.find_existing_app_profile(args.exe)
                mode = drs.get_pstate(h)
            print(f"QUERY mode={mode}", flush=True)
            return 0
        if args.mode is None:
            parser.error("--mode is required unless --query is used")
        with DrsController() as drs:
            changed, prev = drs.set_pstate(args.exe, args.mode)

        if args.verify_delay > 0:
            time.sleep(args.verify_delay)

        with DrsController() as drs:
            verified = drs.verify_pstate(args.exe, args.mode)

        print(f"OK prev={prev} changed={changed} mode={args.mode} verified={verified}", flush=True)
        return 0
    except Exception as e:
        print(f"ERR {e}", file=sys.stderr, flush=True)
        return 1


if __name__ == "__main__":
    sys.exit(main())
