import ctypes
import logging
import time
import urllib.parse
import webbrowser
from ctypes import Structure, Union, c_int32, c_size_t, c_uint16, c_uint32

from . import audio
from . import media
from .utils import IS_WIN

log = logging.getLogger("macros")

INPUT_KEYBOARD = 1
KEYEVENTF_KEYUP = 0x0002
MAX_COMBO_KEYS = 4
HOTKEY_COOLDOWN_SEC = 0.25
_MODIFIER_VKS = frozenset({0x11, 0xA2, 0xA3, 0x12, 0xA4, 0xA5, 0x5B, 0x5C})
_STANDALONE_SAFE_VKS = frozenset({0x2C, *range(0x7C, 0x88)})  # PrintScreen, F13-F24
_last_hotkey_at = 0.0

_VK_TABLE = {
    "ctrl": 0x11, "control": 0x11, "lctrl": 0xA2, "rctrl": 0xA3,
    "shift": 0x10, "lshift": 0xA0, "rshift": 0xA1,
    "alt": 0x12, "lalt": 0xA4, "ralt": 0xA5,
    "win": 0x5B, "lwin": 0x5B, "rwin": 0x5C, "meta": 0x5B,
    "esc": 0x1B, "escape": 0x1B, "tab": 0x09, "space": 0x20, "enter": 0x0D, "return": 0x0D,
    "backspace": 0x08, "delete": 0x2E, "del": 0x2E, "insert": 0x2D, "ins": 0x2D,
    "home": 0x24, "end": 0x23, "pgup": 0x21, "pgdn": 0x22,
    "left": 0x25, "up": 0x26, "right": 0x27, "down": 0x28,
    "printscreen": 0x2C, "prtsc": 0x2C, "pause": 0x13,
}
for _i in range(1, 25):
    _VK_TABLE["f%d" % _i] = 0x6F + _i
for _c in "abcdefghijklmnopqrstuvwxyz":
    _VK_TABLE[_c] = ord(_c.upper())
for _d in "0123456789":
    _VK_TABLE[_d] = ord(_d)


class _MOUSEINPUT(Structure):
    _fields_ = [("dx", c_int32), ("dy", c_int32), ("mouseData", c_uint32),
                ("dwFlags", c_uint32), ("time", c_uint32), ("dwExtraInfo", c_size_t)]


class _KEYBDINPUT(Structure):
    _fields_ = [("wVk", c_uint16), ("wScan", c_uint16), ("dwFlags", c_uint32),
                ("time", c_uint32), ("dwExtraInfo", c_size_t)]


class _HARDWAREINPUT(Structure):
    _fields_ = [("uMsg", c_uint32), ("wParamL", c_uint16), ("wParamH", c_uint16)]


class _INPUT_UNION(Union):
    _fields_ = [("mi", _MOUSEINPUT), ("ki", _KEYBDINPUT), ("hi", _HARDWAREINPUT)]


class _INPUT(Structure):
    _fields_ = [("type", c_uint32), ("u", _INPUT_UNION)]


_user32 = None


def _get_user32():
    global _user32
    if _user32 is None:
        u32 = ctypes.WinDLL("user32")
        u32.SendInput.argtypes = [c_uint32, ctypes.POINTER(_INPUT), c_int32]
        u32.SendInput.restype = c_uint32
        u32.LockWorkStation.argtypes = []
        u32.LockWorkStation.restype = c_int32
        _user32 = u32
    return _user32


def parse_hotkey(spec):
    """Parse 'ctrl+shift+m' into a validated list of Win32 VK codes (or empty list if invalid)."""
    parts = [p.strip().lower() for p in str(spec or "").split("+") if p.strip()]
    if not parts or len(parts) > MAX_COMBO_KEYS:
        return []
    vks = []
    for p in parts:
        vk = _VK_TABLE.get(p)
        if vk is None:
            return []
        if vk not in vks:
            vks.append(vk)
    # Disallow Ctrl+Alt+Del
    if {0x11, 0x12, 0x2E}.issubset(set(vks)):
        return []
    # Anti-cheat safety: require a system modifier (Ctrl/Alt/Win) or PrintScreen/F13-F24
    # so desktop shortcuts work while single-key game inputs are never injected.
    vk_set = set(vks)
    if not (vk_set & _MODIFIER_VKS) and not (vk_set & _STANDALONE_SAFE_VKS):
        return []
    return vks


def _send_hotkey(vks):
    global _last_hotkey_at
    if not IS_WIN or not vks:
        return False
    now = time.monotonic()
    if now - _last_hotkey_at < HOTKEY_COOLDOWN_SEC:
        return False
    _last_hotkey_at = now
    u32 = _get_user32()
    # Windows ignores synthetic Win+L; invoke native LockWorkStation instead.
    if set(vks) == {0x5B, ord("L")}:
        return bool(u32.LockWorkStation())
    events = []
    for vk in vks:
        inp = _INPUT(type=INPUT_KEYBOARD)
        inp.u.ki = _KEYBDINPUT(wVk=vk, wScan=0, dwFlags=0, time=0, dwExtraInfo=0)
        events.append(inp)
    for vk in reversed(vks):
        inp = _INPUT(type=INPUT_KEYBOARD)
        inp.u.ki = _KEYBDINPUT(wVk=vk, wScan=0, dwFlags=KEYEVENTF_KEYUP, time=0, dwExtraInfo=0)
        events.append(inp)
    arr = (_INPUT * len(events))(*events)
    sent = u32.SendInput(len(events), arr, ctypes.sizeof(_INPUT))
    return sent == len(events)


def _open_safe_url(raw_url):
    url = str(raw_url or "").strip()
    parsed = urllib.parse.urlparse(url)
    if parsed.scheme not in ("http", "https") or not parsed.netloc:
        return False
    return bool(webbrowser.open(url))


_discord = None
# Without a Discord RPC link the Discord actions fall back to Discord's own keybinds
# (the hotkeys the old presets used; set them in Discord > Settings > Keybinds).
DISCORD_FALLBACK = {"discord:mute": "ctrl+shift+m", "discord:deafen": "ctrl+shift+d"}


def set_discord(link):
    global _discord
    _discord = link


def execute_action(action):
    """Execute a whitelisted macro action ('hotkey:...', 'media:...', 'sys:mic_mute',
    'discord:mute' / 'discord:deafen', or 'url:https://...')."""
    act = str(action or "").strip()
    if not act:
        return False
    try:
        if act in DISCORD_FALLBACK:
            if _discord is not None and _discord.toggle(act[8:]):
                log.info("macro toggled Discord %s via RPC", act[8:])
                return True
            act = "hotkey:" + DISCORD_FALLBACK[act]
        if act == "sys:mic_mute":
            ok = audio.toggle_mic_mute()
            if ok:
                log.info("macro toggled system microphone mute")
            return ok
        if act.startswith("media:"):
            return media.execute_command(act[6:])
        if act.startswith("url:"):
            ok = _open_safe_url(act[4:])
            if ok:
                log.info("macro opened URL: %s", act[4:])
            return ok
        if act.startswith("hotkey:"):
            vks = parse_hotkey(act[7:])
            if not vks:
                log.warning("invalid macro hotkey: %r", act)
                return False
            ok = _send_hotkey(vks)
            if ok:
                log.info("macro hotkey executed: %s", act[7:])
            return ok
    except Exception as exc:
        log.warning("macro action failed (%r): %r", act, exc)
    return False
