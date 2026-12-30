import ctypes
import pathlib
import re
import shutil
import struct
import sys
import tempfile
import time
import uuid


def parse_def_exports(def_path: pathlib.Path) -> list[tuple[str, int]]:
    out = []
    for line in def_path.read_text(encoding="utf-8").splitlines():
        m = re.match(r"^\s*([A-Za-z0-9_]+)\s*=\s*proxy_\1\s*@(\d+)\s*$", line)
        if m:
            out.append((m.group(1), int(m.group(2))))
    return out


def inspect_pe(path: pathlib.Path) -> tuple[list[tuple[str, int]], list[str]]:
    data = path.read_bytes()
    assert data[:2] == b"MZ", "Not a PE image"
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    assert data[pe_off : pe_off + 4] == b"PE\x00\x00", "Missing PE signature"
    machine, nsec = struct.unpack_from("<HH", data, pe_off + 4)
    assert machine == 0x8664, f"Expected x64 PE, got {hex(machine)}"
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    magic = struct.unpack_from("<H", data, pe_off + 24)[0]
    assert magic == 0x20B, f"Expected PE32+, got {hex(magic)}"

    secs = []
    sec_off = pe_off + 24 + opt_size
    for i in range(nsec):
        s = data[sec_off + i * 40 : sec_off + (i + 1) * 40]
        vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", s, 8)
        secs.append((vaddr, vsize, rptr, rsize))

    def rva2off(rva: int) -> int:
        for va, vs, rp, rs in secs:
            if va <= rva < va + max(vs, rs):
                return rp + (rva - va)
        raise ValueError(f"Unmapped RVA {hex(rva)}")

    dd_off = pe_off + 24 + 112
    exp_rva, _ = struct.unpack_from("<II", data, dd_off)
    imp_rva, _ = struct.unpack_from("<II", data, dd_off + 8)

    eo = rva2off(exp_rva)
    ordinal_base = struct.unpack_from("<I", data, eo + 16)[0]
    num_names = struct.unpack_from("<I", data, eo + 24)[0]
    names_rva = struct.unpack_from("<I", data, eo + 32)[0]
    ordinals_rva = struct.unpack_from("<I", data, eo + 36)[0]

    no = rva2off(names_rva)
    oo = rva2off(ordinals_rva)
    exports = []
    for i in range(num_names):
        nrva = struct.unpack_from("<I", data, no + i * 4)[0]
        ord_idx = struct.unpack_from("<H", data, oo + i * 2)[0]
        nfo = rva2off(nrva)
        end = data.find(b"\x00", nfo)
        exports.append((data[nfo:end].decode("latin1"), ordinal_base + ord_idx))

    imports = []
    io = rva2off(imp_rva)
    while True:
        orig_first, ts, fwd, name_rva, first = struct.unpack_from("<IIIII", data, io)
        if not name_rva and not first:
            break
        nfo = rva2off(name_rva)
        end = data.find(b"\x00", nfo)
        imports.append(data[nfo:end].decode("latin1"))
        io += 20

    return exports, imports


def main() -> int:
    root = pathlib.Path(__file__).resolve().parent.parent
    dll_path = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else (root / "dist" / "dxgi.dll")
    def_path = root / "src" / "dxgi.def"

    assert dll_path.is_file(), f"Missing built DLL: {dll_path}"
    expected = parse_def_exports(def_path)
    assert len(expected) == 20, f"Unexpected export count in dxgi.def: {len(expected)}"

    actual_exports, actual_imports = inspect_pe(dll_path)
    assert sorted(actual_exports) == sorted(expected), (
        f"Export mismatch:\n  expected={sorted(expected)}\n  actual={sorted(actual_exports)}"
    )

    allowed_imports = {"KERNEL32.dll", "USER32.dll"}
    import_set = {i.upper() for i in actual_imports}
    assert import_set <= {x.upper() for x in allowed_imports}, f"Unexpected DLL imports (check /MT): {actual_imports}"

    # Non-target process isolation + live DXGI proxy forwarding + prompt FreeLibrary
    with tempfile.TemporaryDirectory(prefix="priconne_dxgi_smoke_") as tmp:
        isolated_dll = pathlib.Path(tmp) / "dxgi.dll"
        shutil.copy2(dll_path, isolated_dll)

        dll = ctypes.WinDLL(str(isolated_dll))
        iid_factory1 = uuid.UUID("770aae78-f26f-4dba-a829-253c83d1b387").bytes_le
        factory = ctypes.c_void_p()
        dll.CreateDXGIFactory1.argtypes = [ctypes.c_char_p, ctypes.POINTER(ctypes.c_void_p)]
        dll.CreateDXGIFactory1.restype = ctypes.c_long
        hr = dll.CreateDXGIFactory1(iid_factory1, ctypes.byref(factory))
        assert hr == 0 and factory.value, f"CreateDXGIFactory1 failed: hr={hex(hr & 0xFFFFFFFF)}"

        vtbl = ctypes.cast(factory.value, ctypes.POINTER(ctypes.c_void_p))[0]
        release_addr = ctypes.cast(vtbl, ctypes.POINTER(ctypes.c_void_p))[2]
        release_fn = ctypes.WINFUNCTYPE(ctypes.c_ulong, ctypes.c_void_p)(release_addr)
        refcnt = release_fn(factory.value)
        assert refcnt == 0, f"Unexpected IDXGIFactory1 refcnt after Release: {refcnt}"

        kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel32.FreeLibrary.argtypes = [ctypes.c_void_p]
        kernel32.FreeLibrary.restype = ctypes.c_int
        t0 = time.perf_counter()
        freed = kernel32.FreeLibrary(dll._handle)
        elapsed_ms = (time.perf_counter() - t0) * 1000.0
        assert freed == 1, "FreeLibrary failed"
        assert elapsed_ms < 500.0, f"FreeLibrary stalled: {elapsed_ms:.1f} ms"

        assert not (pathlib.Path(tmp) / "pcr_fps.log").exists(), "Non-target process created pcr_fps.log"
        assert not (pathlib.Path(tmp) / "pcr_fps.ini").exists(), "Non-target process created pcr_fps.ini"

    print(f"verify_dll: 20/20 exports, static imports {actual_imports}, CreateDXGIFactory1 S_OK, FreeLibrary {elapsed_ms:.1f} ms.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
