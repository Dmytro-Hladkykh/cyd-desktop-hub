"""Zero-dependency Windows CoreAudio helper for reading & toggling system speaker/microphone mute."""
import ctypes
import logging
import uuid
from ctypes import POINTER, Structure, byref, c_int32, c_ubyte, c_uint16, c_uint32, c_void_p

from .utils import IS_WIN

log = logging.getLogger("audio")

CLSCTX_ALL = 0x17
COINIT_MULTITHREADED = 0x0
E_RENDER = 0
E_CAPTURE = 1
E_CONSOLE = 0
E_COMMUNICATIONS = 2


class _GUID(Structure):
    _fields_ = [("Data1", c_uint32), ("Data2", c_uint16), ("Data3", c_uint16), ("Data4", c_ubyte * 8)]

    @classmethod
    def from_str(cls, s):
        u = uuid.UUID(s)
        d4 = (c_ubyte * 8)(*u.bytes[8:])
        return cls(u.time_low, u.time_mid, u.time_hi_version, d4)


_CLSID_ENUM = _GUID.from_str("{BCDE0395-E52F-467C-8E3D-C4579291692E}")
_IID_ENUM = _GUID.from_str("{A95664D2-9614-4F35-A746-DE8DB63617E6}")
_IID_EPV = _GUID.from_str("{5CDF2C82-841E-4546-9722-0CF74078229A}")

_ole32 = None


def _get_ole32():
    global _ole32
    if _ole32 is None:
        ole = ctypes.WinDLL("ole32")
        ole.CoInitializeEx.argtypes = [c_void_p, c_uint32]
        ole.CoInitializeEx.restype = c_int32
        ole.CoUninitialize.argtypes = []
        ole.CoUninitialize.restype = None
        ole.CoCreateInstance.argtypes = [POINTER(_GUID), c_void_p, c_uint32, POINTER(_GUID), POINTER(c_void_p)]
        ole.CoCreateInstance.restype = c_int32
        _ole32 = ole
    return _ole32


def _vcall(obj_ptr, slot, restype, *argtypes):
    vtable = ctypes.cast(obj_ptr, POINTER(POINTER(c_void_p))).contents
    fn_type = ctypes.WINFUNCTYPE(restype, c_void_p, *argtypes)
    return fn_type(vtable[slot])


def _release(ptr):
    if ptr and ptr.value:
        try:
            _vcall(ptr, 2, c_uint32)(ptr)
        except Exception:
            pass


def _with_endpoint(flow, role, fn):
    if not IS_WIN:
        return None
    ole = _get_ole32()
    hr_init = ole.CoInitializeEx(None, COINIT_MULTITHREADED)
    should_uninit = hr_init in (0, 1)
    enum_ptr = c_void_p()
    dev_ptr = c_void_p()
    epv_ptr = c_void_p()
    try:
        if ole.CoCreateInstance(byref(_CLSID_ENUM), None, CLSCTX_ALL, byref(_IID_ENUM), byref(enum_ptr)) != 0:
            return None
        get_def = _vcall(enum_ptr, 4, c_int32, c_uint32, c_uint32, POINTER(c_void_p))
        if get_def(enum_ptr, flow, role, byref(dev_ptr)) != 0:
            if role != E_CONSOLE:
                if get_def(enum_ptr, flow, E_CONSOLE, byref(dev_ptr)) != 0:
                    return None
            else:
                return None
        activate = _vcall(dev_ptr, 3, c_int32, POINTER(_GUID), c_uint32, c_void_p, POINTER(c_void_p))
        if activate(dev_ptr, byref(_IID_EPV), CLSCTX_ALL, None, byref(epv_ptr)) != 0:
            return None
        return fn(epv_ptr)
    except Exception as exc:
        log.debug("CoreAudio error (flow=%d): %r", flow, exc)
        return None
    finally:
        _release(epv_ptr)
        _release(dev_ptr)
        _release(enum_ptr)
        if should_uninit:
            ole.CoUninitialize()


def get_mute_states():
    """Return dict with optional 'audio_muted' and 'mic_muted' booleans on Windows."""
    if not IS_WIN:
        return {}
    out = {}

    def _read(epv):
        val = c_int32(0)
        if _vcall(epv, 15, c_int32, POINTER(c_int32))(epv, byref(val)) == 0:
            return bool(val.value)
        return None

    spk = _with_endpoint(E_RENDER, E_CONSOLE, _read)
    if spk is not None:
        out["audio_muted"] = spk
    mic = _with_endpoint(E_CAPTURE, E_COMMUNICATIONS, _read)
    if mic is not None:
        out["mic_muted"] = mic
    return out


def _toggle_endpoint_mute(flow, role):
    if not IS_WIN:
        return False

    def _toggle(epv):
        val = c_int32(0)
        if _vcall(epv, 15, c_int32, POINTER(c_int32))(epv, byref(val)) != 0:
            return False
        new_mute = 0 if val.value else 1
        return _vcall(epv, 14, c_int32, c_int32, c_void_p)(epv, new_mute, None) == 0

    return bool(_with_endpoint(flow, role, _toggle))


def toggle_mic_mute():
    """Toggle Windows default capture (microphone) endpoint mute state via CoreAudio COM."""
    return _toggle_endpoint_mute(E_CAPTURE, E_COMMUNICATIONS)


def toggle_audio_mute():
    """Toggle Windows default render (speaker) endpoint mute state via CoreAudio COM (no synthetic keys)."""
    return _toggle_endpoint_mute(E_RENDER, E_CONSOLE)
