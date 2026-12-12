import ctypes
import re
import struct
import time
from ctypes import POINTER, Structure, byref, c_double, c_int32, c_size_t, c_uint32, c_uint64, c_ubyte, c_void_p, c_wchar_p

from .utils import IS_WIN

FILE_MAP_READ = 0x0004
HWINFO_SIG = 0x53695748  # 'HWiS'
HWINFO_NAMES = (r"Global\HWiNFO_SENS_SMF2", r"Local\HWiNFO_SENS_SMF2")
HWINFO_HDR_FMT = "<IIIqIIIIII"
HWINFO_HDR_SIZE = struct.calcsize(HWINFO_HDR_FMT)
HWINFO_SENSOR_MIN_SIZE = 264
HWINFO_READING_MIN_SIZE = 292
HWINFO_NAME_START, HWINFO_NAME_END = 8, 136
HWINFO_LABEL_START, HWINFO_LABEL_END = 12, 140
HWINFO_VALUE_OFFSET = 284
HWINFO_TYPE_TEMP = 1
HWINFO_TYPE_USAGE = 7
HWINFO_TEMP_MIN_C = 5.0
HWINFO_TEMP_MAX_C = 125.0
HWINFO_STALE_SEC = 30
HWINFO_MAX_MAP_BYTES = 4 * 1024 * 1024
HWINFO_RETRY_SEC = 15.0
HWINFO_CPU_KEYWORDS = ("cpu", "ryzen", "core i", "core ultra", "xeon", "epyc", "threadripper", "pentium", "celeron", "athlon")
HWINFO_GPU_KEYWORDS = ("gpu", "nvidia", "geforce", "radeon", "rtx", "gtx", "intel arc")
HWINFO_CPU_TEMP_NAMES = (
    "cpu (tctl/tdie)", "cpu tctl/tdie", "tctl/tdie", "cpu package",
    "core temperatures", "core average", "core max", "cpu die", "cpu",
)
HWINFO_GPU_TEMP_NAMES = ("gpu temperature", "gpu core", "gpu thermal diode", "gpu hot spot")
HWINFO_GPU_LOAD_NAMES = ("gpu core load", "gpu d3d usage", "gpu utilization")

KMTQAITYPE_ADAPTERPERFDATA = 62
D3DKMT_TEMP_MIN_DECIC = 50
D3DKMT_TEMP_MAX_DECIC = 1300
D3DKMT_REENUM_SEC = 60.0
KELVIN_OFFSET = 273.15
PDH_FMT_DOUBLE = 0x00000200
PDH_FMT_NOCAP100 = 0x00008000
PDH_MORE_DATA = 0x800007D2
GPU_ENGINE_PATH = r"\GPU Engine(*)\Utilization Percentage"
THERMAL_PATHS = (r"\Thermal Zone Information(*)\High Precision Temperature",
                 r"\Thermal Zone Information(*)\Temperature")
ENGINE_RE = re.compile(r"luid_(0x[0-9a-f]+_0x[0-9a-f]+).*engtype_(.+)$", re.I)


class LUID(Structure):
    _fields_ = [("LowPart", c_uint32), ("HighPart", c_int32)]


class ADAPTERINFO(Structure):
    _fields_ = [("hAdapter", c_uint32), ("AdapterLuid", LUID), ("NumOfSources", c_uint32),
                ("bPrecisePresentRegionsPreferred", c_int32)]


class ENUMADAPTERS2(Structure):
    _fields_ = [("NumAdapters", c_uint32), ("pAdapters", POINTER(ADAPTERINFO))]


class QUERYADAPTERINFO(Structure):
    _fields_ = [("hAdapter", c_uint32), ("Type", c_int32), ("pPrivateDriverData", c_void_p),
                ("PrivateDriverDataSize", c_uint32)]


class ADAPTER_PERFDATA(Structure):
    _fields_ = [("PhysicalAdapterIndex", c_uint32), ("MemoryFrequency", c_uint64),
                ("MaxMemoryFrequency", c_uint64), ("MaxMemoryFrequencyOC", c_uint64),
                ("MemoryBandwidth", c_uint64), ("PCIEBandwidth", c_uint64), ("FanRPM", c_uint32),
                ("Power", c_uint32), ("Temperature", c_uint32), ("PowerStateOverride", c_ubyte)]


class CLOSEADAPTER(Structure):
    _fields_ = [("hAdapter", c_uint32)]


class FMT_COUNTERVALUE(Structure):
    _fields_ = [("CStatus", c_uint32), ("doubleValue", c_double)]


class FMT_ITEM(Structure):
    _fields_ = [("szName", c_wchar_p), ("FmtValue", FMT_COUNTERVALUE)]


def luid_key(luid):
    return "0x%08x_0x%08x" % (luid.HighPart & 0xFFFFFFFF, luid.LowPart)


class D3DKMTGpuTemp:
    def __init__(self):
        self.gdi = None
        if IS_WIN:
            gdi = ctypes.WinDLL("gdi32")
            gdi.D3DKMTEnumAdapters2.argtypes = [POINTER(ENUMADAPTERS2)]
            gdi.D3DKMTEnumAdapters2.restype = c_int32
            gdi.D3DKMTQueryAdapterInfo.argtypes = [POINTER(QUERYADAPTERINFO)]
            gdi.D3DKMTQueryAdapterInfo.restype = c_int32
            gdi.D3DKMTCloseAdapter.argtypes = [POINTER(CLOSEADAPTER)]
            gdi.D3DKMTCloseAdapter.restype = c_int32
            self.gdi = gdi
        self.adapters = []
        self.next_enum = 0.0

    def close(self):
        if self.gdi is None:
            return
        for a in self.adapters:
            try:
                self.gdi.D3DKMTCloseAdapter(byref(CLOSEADAPTER(a[0])))
            except Exception:
                pass
        self.adapters = []

    def __del__(self):
        self.close()

    def _enum(self):
        self.close()
        e = ENUMADAPTERS2()
        if self.gdi.D3DKMTEnumAdapters2(byref(e)) != 0 or e.NumAdapters == 0:
            return
        arr = (ADAPTERINFO * e.NumAdapters)()
        e.pAdapters = arr
        if self.gdi.D3DKMTEnumAdapters2(byref(e)) != 0:
            return
        self.adapters = [(arr[i].hAdapter, luid_key(arr[i].AdapterLuid)) for i in range(e.NumAdapters)]

    def read(self):
        if self.gdi is None:
            return {}
        now = time.monotonic()
        if not self.adapters and now >= self.next_enum:
            self.next_enum = now + D3DKMT_REENUM_SEC
            try:
                self._enum()
            except Exception:
                self.gdi = None
                return {}
        temps = {}
        ok_any = False
        for handle, luid in self.adapters:
            perf = ADAPTER_PERFDATA()
            q = QUERYADAPTERINFO(handle, KMTQAITYPE_ADAPTERPERFDATA,
                                 ctypes.cast(byref(perf), c_void_p), ctypes.sizeof(perf))
            try:
                if self.gdi.D3DKMTQueryAdapterInfo(byref(q)) == 0:
                    ok_any = True
                    if D3DKMT_TEMP_MIN_DECIC < perf.Temperature < D3DKMT_TEMP_MAX_DECIC:
                        temps[luid] = perf.Temperature / 10.0
            except Exception:
                pass
        if self.adapters and not ok_any and now >= self.next_enum:
            self.next_enum = now + D3DKMT_REENUM_SEC
            try:
                self._enum()
            except Exception:
                self.close()
        return temps


class PdhCounter:
    def __init__(self, path, flags=PDH_FMT_DOUBLE):
        self.pdh = None
        self.flags = flags
        self.query = c_void_p()
        self.counter = c_void_p()
        if not IS_WIN:
            return
        pdh = ctypes.WinDLL("pdh")
        pdh.PdhOpenQueryW.argtypes = [c_wchar_p, c_size_t, POINTER(c_void_p)]
        pdh.PdhOpenQueryW.restype = c_uint32
        pdh.PdhAddEnglishCounterW.argtypes = [c_void_p, c_wchar_p, c_size_t, POINTER(c_void_p)]
        pdh.PdhAddEnglishCounterW.restype = c_uint32
        pdh.PdhCollectQueryData.argtypes = [c_void_p]
        pdh.PdhCollectQueryData.restype = c_uint32
        pdh.PdhGetFormattedCounterArrayW.argtypes = [c_void_p, c_uint32, POINTER(c_uint32), POINTER(c_uint32), c_void_p]
        pdh.PdhGetFormattedCounterArrayW.restype = c_uint32
        pdh.PdhCloseQuery.argtypes = [c_void_p]
        pdh.PdhCloseQuery.restype = c_uint32
        if pdh.PdhOpenQueryW(None, 0, byref(self.query)) != 0:
            return
        if pdh.PdhAddEnglishCounterW(self.query, path, 0, byref(self.counter)) != 0:
            pdh.PdhCloseQuery(self.query)
            self.query = c_void_p()
            return
        pdh.PdhCollectQueryData(self.query)
        self.pdh = pdh

    def close(self):
        pdh = getattr(self, "pdh", None)
        query = getattr(self, "query", None)
        if pdh is not None and query:
            try:
                pdh.PdhCloseQuery(query)
            except Exception:
                pass
            try:
                self.query = c_void_p()
            except Exception:
                self.query = None
            self.pdh = None

    def __del__(self):
        self.close()

    @property
    def ok(self):
        return self.pdh is not None

    def read(self):
        if self.pdh is None:
            return {}
        if self.pdh.PdhCollectQueryData(self.query) != 0:
            return {}
        size, count = c_uint32(0), c_uint32(0)
        rc = self.pdh.PdhGetFormattedCounterArrayW(self.counter, self.flags, byref(size), byref(count), None)
        if rc != PDH_MORE_DATA or size.value == 0:
            return {}
        buf = ctypes.create_string_buffer(size.value)
        if self.pdh.PdhGetFormattedCounterArrayW(self.counter, self.flags, byref(size), byref(count), buf) != 0:
            return {}
        items = ctypes.cast(buf, POINTER(FMT_ITEM))
        out = {}
        for i in range(count.value):
            it = items[i]
            if it.FmtValue.CStatus in (0, 1) and it.szName:
                out[it.szName] = it.FmtValue.doubleValue
        return out


def gpu_load_by_adapter(samples):
    per = {}
    for name, value in samples.items():
        m = ENGINE_RE.search(name)
        if not m:
            continue
        luid, eng = m.group(1).lower(), m.group(2).strip().lower()
        per.setdefault(luid, {}).setdefault(eng, 0.0)
        per[luid][eng] += max(value, 0.0)
    return {luid: min(max(engs.values()), 100.0) for luid, engs in per.items()}


def kelvin_to_c(value, high_precision):
    k = value / 10.0 if high_precision else value
    return k - KELVIN_OFFSET


class ThermalZoneCpu:
    MIN_C, MAX_C = 20.0, 110.0
    PLACEHOLDERS = (27.85, 27.8, 29.85, 30.0, 0.0)

    def __init__(self):
        self.source = None
        self.high_precision = True
        for i, path in enumerate(THERMAL_PATHS):
            c = PdhCounter(path, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100)
            if c.ok:
                self.source, self.high_precision = c, i == 0
                break
        self.seen = {}

    def feed(self, raw):
        best = None
        for zone, value in raw.items():
            c = kelvin_to_c(value, self.high_precision)
            if not (self.MIN_C < c < self.MAX_C):
                continue
            hist = self.seen.setdefault(zone, set())
            if len(hist) < 8:
                hist.add(round(c, 1))
            live = len(hist) >= 3 or (len(hist) >= 2 and not any(abs(c - p) < 0.06 for p in self.PLACEHOLDERS))
            if live and (best is None or c > best):
                best = c
        return best

    def read(self):
        if self.source is None:
            return None
        return self.feed(self.source.read())


class HWiNFOSharedMem:
    """Read-only HWiNFO64 Shared Memory v2 reader (no driver, Vanguard-safe)."""

    def __init__(self):
        self.k32 = None
        self.next_try = 0.0
        if IS_WIN:
            k32 = ctypes.WinDLL("kernel32", use_last_error=True)
            k32.OpenFileMappingW.argtypes = [c_uint32, c_int32, c_wchar_p]
            k32.OpenFileMappingW.restype = c_void_p
            k32.MapViewOfFile.argtypes = [c_void_p, c_uint32, c_uint32, c_uint32, c_size_t]
            k32.MapViewOfFile.restype = c_void_p
            k32.UnmapViewOfFile.argtypes = [c_void_p]
            k32.UnmapViewOfFile.restype = c_int32
            k32.CloseHandle.argtypes = [c_void_p]
            k32.CloseHandle.restype = c_int32
            self.k32 = k32

    @staticmethod
    def _cstr(raw):
        return raw.split(b"\x00", 1)[0].decode("latin-1", "ignore").strip().lower()

    @classmethod
    def parse(cls, blob, now=None):
        if len(blob) < HWINFO_HDR_SIZE:
            return {}
        sig, _ver, _rev, poll_time, s_off, s_sz, s_num, r_off, r_sz, r_num = struct.unpack_from(HWINFO_HDR_FMT, blob, 0)
        if sig != HWINFO_SIG or s_sz < HWINFO_SENSOR_MIN_SIZE or r_sz < HWINFO_READING_MIN_SIZE:
            return {}
        now = time.time() if now is None else now
        if poll_time and abs(now - poll_time) > HWINFO_STALE_SEC:
            return {}

        sensors = {}
        for i in range(s_num):
            off = s_off + i * s_sz
            if off + HWINFO_SENSOR_MIN_SIZE > len(blob):
                break
            name = cls._cstr(blob[off + HWINFO_NAME_START:off + HWINFO_NAME_END])
            has_cpu = any(k in name for k in HWINFO_CPU_KEYWORDS)
            has_gpu = any(k in name for k in HWINFO_GPU_KEYWORDS)
            if "gpu" in name:
                sensors[i] = "gpu"
            elif has_cpu:
                sensors[i] = "cpu"
            elif has_gpu:
                sensors[i] = "gpu"

        res = {}
        prios = {}
        for i in range(r_num):
            off = r_off + i * r_sz
            if off + HWINFO_READING_MIN_SIZE > len(blob):
                break
            rtype, sidx, _rid = struct.unpack_from("<III", blob, off)
            kind = sensors.get(sidx)
            if not kind:
                continue
            label = cls._cstr(blob[off + HWINFO_LABEL_START:off + HWINFO_LABEL_END])
            val = struct.unpack_from("<d", blob, off + HWINFO_VALUE_OFFSET)[0]
            if rtype == HWINFO_TYPE_TEMP and HWINFO_TEMP_MIN_C < val < HWINFO_TEMP_MAX_C:
                names = HWINFO_CPU_TEMP_NAMES if kind == "cpu" else HWINFO_GPU_TEMP_NAMES
                for prio, pat in enumerate(names):
                    if label.startswith(pat) and prio < prios.get(kind, 99):
                        res[kind + "_t"] = float(val)
                        prios[kind] = prio
                        break
            elif rtype == HWINFO_TYPE_USAGE and kind == "gpu" and 0.0 <= val <= 100.0:
                if any(label.startswith(pat) for pat in HWINFO_GPU_LOAD_NAMES) and "gpu" not in res:
                    res["gpu"] = float(val)
        return res

    def _read_mapping(self, name):
        h = self.k32.OpenFileMappingW(FILE_MAP_READ, 0, name)
        if not h:
            return None
        try:
            view = self.k32.MapViewOfFile(h, FILE_MAP_READ, 0, 0, HWINFO_HDR_SIZE)
            if not view:
                return None
            try:
                hdr = ctypes.string_at(view, HWINFO_HDR_SIZE)
            finally:
                self.k32.UnmapViewOfFile(view)
            sig, _v, _r, _pt, s_off, s_sz, s_num, r_off, r_sz, r_num = struct.unpack(HWINFO_HDR_FMT, hdr)
            if sig != HWINFO_SIG:
                return None
            total = max(HWINFO_HDR_SIZE, s_off + s_sz * s_num, r_off + r_sz * r_num)
            if total > HWINFO_MAX_MAP_BYTES:
                return None
            view = self.k32.MapViewOfFile(h, FILE_MAP_READ, 0, 0, total)
            if not view:
                return None
            try:
                return ctypes.string_at(view, total)
            finally:
                self.k32.UnmapViewOfFile(view)
        finally:
            self.k32.CloseHandle(h)

    def read(self):
        if self.k32 is None:
            return {}
        mono = time.monotonic()
        if mono < self.next_try:
            return {}
        wall = time.time()
        for name in HWINFO_NAMES:
            try:
                blob = self._read_mapping(name)
                if blob:
                    parsed = self.parse(blob, now=wall)
                    if parsed:
                        return parsed
            except Exception:
                pass
        self.next_try = mono + HWINFO_RETRY_SEC
        return {}


class WindowsSensors:
    def __init__(self):
        self.gpu_temp = D3DKMTGpuTemp()
        self.gpu_load = PdhCounter(GPU_ENGINE_PATH)
        self.cpu_zone = ThermalZoneCpu()

    def read(self, read_gpu=True, read_cpu=True):
        res = {}
        if read_gpu:
            try:
                temps = self.gpu_temp.read()
            except Exception:
                temps = {}
            try:
                loads = gpu_load_by_adapter(self.gpu_load.read())
            except Exception:
                loads = {}
            if temps:
                luid = max(temps, key=lambda k: (k in loads, temps[k]))
                res["gpu_t"] = temps[luid]
                if luid in loads:
                    res["gpu"] = loads[luid]
            if "gpu" not in res and loads:
                res["gpu"] = max(loads.values())
        if read_cpu:
            try:
                cpu = self.cpu_zone.read()
            except Exception:
                cpu = None
            if cpu is not None:
                res["cpu_t"] = cpu
        return res

    def close(self):
        self.gpu_temp.close()
        self.gpu_load.close()
        if self.cpu_zone.source is not None:
            self.cpu_zone.source.close()

    def __del__(self):
        self.close()

    def describe(self):
        return {
            "gpu_temp_adapters": len(self.gpu_temp.adapters),
            "gpu_engine_counter": self.gpu_load.ok,
            "thermal_zone_counter": self.cpu_zone.source is not None,
        }
