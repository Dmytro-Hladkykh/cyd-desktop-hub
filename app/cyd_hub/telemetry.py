import os
import re
import shutil
import subprocess
import time

import psutil
import requests

from .utils import CREATE_NO_WINDOW, IS_WIN
from .winsensors import HWiNFOSharedMem, WindowsSensors

LHM_URL = "http://127.0.0.1:8085/data.json"
LHM_TIMEOUT_SEC = 0.6
LHM_RETRY_SEC = 30.0
NVML_MAX_FAILURES = 5
NVML_TEMP_GPU = 0
SMI_TIMEOUT_SEC = 3.0
BYTES_PER_KB = 1024.0
BYTES_PER_GB = 1024 ** 3
LINUX_CPU_DRIVERS = ("coretemp", "k10temp", "zenpower", "cpu_thermal", "acpitz")
LINUX_GPU_DRIVERS = ("amdgpu", "nouveau", "radeon")
_NUM_RE = re.compile(r"-?\d+(?:[.,]\d+)?")


class NvidiaSource:
    def __init__(self):
        self.nvml = None
        self.handle = None
        self.smi = None
        self.failures = 0
        inited = False
        try:
            import pynvml
            pynvml.nvmlInit()
            inited = True
            self.handle = pynvml.nvmlDeviceGetHandleByIndex(0)
            self.nvml = pynvml
        except Exception:
            if inited:
                try:
                    pynvml.nvmlShutdown()
                except Exception:
                    pass
            self.nvml = None
        if self.nvml is None:
            candidates = [shutil.which("nvidia-smi")]
            if IS_WIN:
                candidates += [r"C:\Windows\System32\nvidia-smi.exe",
                               r"C:\Program Files\NVIDIA Corporation\NVSMI\nvidia-smi.exe"]
            self.smi = next((c for c in candidates if c and os.path.isfile(c)), None)

    def close(self):
        if self.nvml is not None:
            try:
                self.nvml.nvmlShutdown()
            except Exception:
                pass
            self.nvml = None
            self.handle = None

    def read(self):
        if (self.nvml is None and self.smi is None) or self.failures >= NVML_MAX_FAILURES:
            return None
        try:
            if self.nvml is not None:
                util = self.nvml.nvmlDeviceGetUtilizationRates(self.handle).gpu
                temp = self.nvml.nvmlDeviceGetTemperature(self.handle, NVML_TEMP_GPU)
                self.failures = 0
                return float(util), float(temp)
            out = subprocess.run([self.smi, "--query-gpu=utilization.gpu,temperature.gpu",
                                  "--format=csv,noheader,nounits"],
                                 capture_output=True, text=True, timeout=SMI_TIMEOUT_SEC,
                                 creationflags=CREATE_NO_WINDOW).stdout.strip().splitlines()
            load, temp = [float(x.strip()) for x in out[0].split(",")[:2]]
            self.failures = 0
            return load, temp
        except Exception:
            self.failures += 1
            return None


class LibreHardwareMonitorSource:
    CPU_TEMP_NAMES = ("cpu package", "core (tctl/tdie)", "tctl/tdie", "package", "core average", "cpu (tctl/tdie)")
    GPU_TEMP_NAMES = ("gpu core", "gpu hot spot", "gpu temperature")
    GPU_LOAD_NAMES = ("gpu core", "d3d 3d")

    def __init__(self):
        self.next_try = 0.0
        self.http = requests.Session()

    def close(self):
        try:
            self.http.close()
        except Exception:
            pass

    @staticmethod
    def _num(text):
        m = _NUM_RE.search(str(text or ""))
        return float(m.group(0).replace(",", ".")) if m else None

    def _walk(self, node, kind, res, prios):
        img = str(node.get("ImageURL", "")).lower()
        if "cpu" in img:
            kind = "cpu"
        elif any(k in img for k in ("nvidia", "ati", "amd", "gpu", "intel")):
            kind = "gpu"
        children = node.get("Children") or []
        if not children and kind:
            name = str(node.get("Text", "")).lower()
            value = str(node.get("Value", ""))
            num = self._num(value)
            if num is not None:
                if ("\u00b0c" in value.lower() or value.strip().endswith("C")) and 5.0 < num < 125.0:
                    names = self.CPU_TEMP_NAMES if kind == "cpu" else self.GPU_TEMP_NAMES
                    for prio, n in enumerate(names):
                        if name.startswith(n):
                            if prio < prios.get(kind, 99):
                                res[kind + "_t"] = num
                                prios[kind] = prio
                            break
                elif value.strip().endswith("%") and kind == "gpu":
                    if any(name.startswith(n) for n in self.GPU_LOAD_NAMES) and "gpu" not in res:
                        res["gpu"] = num
        for ch in children:
            self._walk(ch, kind, res, prios)

    def read(self):
        now = time.monotonic()
        if now < self.next_try:
            return {}
        try:
            res, prios = {}, {}
            self._walk(self.http.get(LHM_URL, timeout=LHM_TIMEOUT_SEC).json(), None, res, prios)
            return res
        except Exception:
            self.next_try = now + LHM_RETRY_SEC
            return {}


def linux_temps():
    res = {}
    try:
        temps = psutil.sensors_temperatures()
    except Exception:
        return res
    for key in LINUX_CPU_DRIVERS:
        for t in temps.get(key, []):
            if t.current and (not t.label or t.label.lower().startswith(("package", "tctl", "tdie", "cpu"))
                              or key in ("cpu_thermal", "acpitz")):
                res["cpu_t"] = float(t.current)
                break
        if "cpu_t" in res:
            break
    for key in LINUX_GPU_DRIVERS:
        for t in temps.get(key, []):
            if t.current:
                res["gpu_t"] = float(t.current)
                break
        if "gpu_t" in res:
            break
    return res


class Telemetry:
    def __init__(self):
        self.nvidia = NvidiaSource()
        self.lhm = LibreHardwareMonitorSource()
        self.hwinfo = HWiNFOSharedMem() if IS_WIN else None
        self.win = WindowsSensors() if IS_WIN else None
        self.cpu_temp_source = "none"
        psutil.cpu_percent(interval=None)
        self.net_prev = psutil.net_io_counters()
        self.t_prev = time.monotonic()

    def close(self):
        self.lhm.close()
        if self.win is not None:
            self.win.close()
        self.nvidia.close()

    def sample(self):
        vm = psutil.virtual_memory()
        now = time.monotonic()
        net = psutil.net_io_counters()
        dt = max(now - self.t_prev, 0.001)
        if net is not None and self.net_prev is not None:
            down = (net.bytes_recv - self.net_prev.bytes_recv) / BYTES_PER_KB / dt
            up = (net.bytes_sent - self.net_prev.bytes_sent) / BYTES_PER_KB / dt
        else:
            down = up = 0.0
        self.net_prev, self.t_prev = net, now
        data = {
            "cpu": round(psutil.cpu_percent(interval=None), 1),
            "cpu_t": 0,
            "gpu": -1,
            "gpu_t": 0,
            "ram": round(vm.percent, 1),
            "ram_gb": "%.1f/%d" % ((vm.total - vm.available) / BYTES_PER_GB, round(vm.total / BYTES_PER_GB)),
            "net_down": round(max(down, 0), 1),
            "net_up": round(max(up, 0), 1),
        }
        nv = self.nvidia.read()
        if IS_WIN:
            lhm_data = self.lhm.read()
            hw_data = self.hwinfo.read() if (self.hwinfo and lhm_data.get("cpu_t") is None) else {}
            extra = dict(hw_data)
            extra.update({k: v for k, v in lhm_data.items() if v is not None})
            need_gpu = nv is None and (extra.get("gpu") is None or extra.get("gpu_t") is None)
            need_cpu = extra.get("cpu_t") is None
            native = self.win.read(read_gpu=need_gpu, read_cpu=need_cpu) if (self.win and (need_gpu or need_cpu)) else {}
            if lhm_data.get("cpu_t") is not None:
                self.cpu_temp_source = "lhm"
            elif hw_data.get("cpu_t") is not None:
                self.cpu_temp_source = "hwinfo"
            elif native.get("cpu_t") is not None:
                self.cpu_temp_source = "acpi"
            else:
                self.cpu_temp_source = "none"
        else:
            native = {}
            extra = linux_temps()
            self.cpu_temp_source = "linux" if extra.get("cpu_t") is not None else "none"
        for key in ("cpu_t", "gpu_t", "gpu"):
            if extra.get(key) is None and native.get(key) is not None:
                extra[key] = native[key]
                if key == "cpu_t":
                    data["cpu_t_approx"] = True
        if extra.get("cpu_t"):
            data["cpu_t"] = round(extra["cpu_t"], 1)
        if extra.get("gpu_t"):
            data["gpu_t"] = round(extra["gpu_t"], 1)
        if "gpu" in extra:
            data["gpu"] = round(extra["gpu"], 1)
        if nv:
            data["gpu"], data["gpu_t"] = nv
        if not data["cpu_t"]:
            data.pop("cpu_t_approx", None)
        return data
