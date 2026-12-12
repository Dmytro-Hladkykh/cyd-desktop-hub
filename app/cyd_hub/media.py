import asyncio
import datetime
import io
import logging
import threading

from . import audio
from .utils import IS_WIN, board_text

log = logging.getLogger("media")

KEYEVENTF_KEYUP = 0x0002
SMTC_STATUS_PLAYING = 4
WINRT_TICKS_PER_SEC = 10_000_000
MAX_TITLE_LEN = 46
MAX_ARTIST_LEN = 34
MAX_MEDIA_SEC = 36000
NUDGE_SETTLE_SEC = 0.25
ART_SIZE = 56
ART_MAX_RAW_BYTES = 4 * 1024 * 1024
ART_CHUNK_BYTES = 65536
ART_MAX_RETRIES = 3

_VK_MAP = {
    "play_pause": 0xB3,  # VK_MEDIA_PLAY_PAUSE
    "next":       0xB0,  # VK_MEDIA_NEXT_TRACK
    "prev":       0xB1,  # VK_MEDIA_PREV_TRACK
    "mute":       0xAD,  # VK_VOLUME_MUTE
    "vol_down":   0xAE,  # VK_VOLUME_DOWN
    "vol_up":     0xAF,  # VK_VOLUME_UP
}

_user32 = None
_streams_warned = False


def _get_user32():
    global _user32
    if _user32 is None:
        import ctypes
        u32 = ctypes.WinDLL("user32")
        u32.keybd_event.argtypes = [ctypes.c_ubyte, ctypes.c_ubyte, ctypes.c_uint32, ctypes.c_size_t]
        u32.keybd_event.restype = None
        _user32 = u32
    return _user32


def execute_command(cmd):
    """Execute a whitelisted media/volume command on Windows."""
    name = str(cmd or "")
    if not IS_WIN:
        return False
    # Prefer native CoreAudio COM for audio mute (avoids synthetic keyboard injection).
    if name == "mute" and audio.toggle_audio_mute():
        log.info("media command executed via CoreAudio: mute")
        return True
    vk = _VK_MAP.get(name)
    if not vk:
        return False
    try:
        user32 = _get_user32()
        user32.keybd_event(vk, 0, 0, 0)
        user32.keybd_event(vk, 0, KEYEVENTF_KEYUP, 0)
        log.info("media command executed: %s", name)
        return True
    except Exception as exc:
        log.warning("media command failed (%s): %r", name, exc)
        return False


def _td_sec(val):
    if val is None:
        return 0
    if isinstance(val, datetime.timedelta):
        return max(0, int(val.total_seconds()))
    dur = getattr(val, "duration", None)
    if dur is not None:
        return max(0, int(dur // WINRT_TICKS_PER_SEC))
    return 0


def encode_album_art(raw_bytes, size=ART_SIZE):
    """Center-crop and convert image bytes into LVGL RGB565 (LV_COLOR_16_SWAP=1, big-endian)."""
    if not raw_bytes:
        return b""
    try:
        from PIL import Image, ImageOps
        with Image.open(io.BytesIO(raw_bytes)) as im:
            rgb = ImageOps.fit(im.convert("RGB"), (size, size), method=Image.LANCZOS)
            out = bytearray(size * size * 2)
            idx = 0
            for r, g, b in rgb.getdata():
                v = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
                out[idx] = v >> 8
                out[idx + 1] = v & 0xFF
                idx += 2
            return bytes(out)
    except Exception as exc:
        log.debug("album art encode error: %r", exc)
        return b""


async def _read_thumbnail(props):
    global _streams_warned
    thumb = getattr(props, "thumbnail", None)
    if thumb is None:
        return b""
    stream = None
    reader = None
    try:
        from winrt.windows.storage.streams import DataReader
    except ImportError as exc:
        if not _streams_warned:
            log.warning("album art disabled (missing winrt.windows.storage.streams): %r", exc)
            _streams_warned = True
        return b""
    try:
        stream = await thumb.open_read_async()
        size = int(getattr(stream, "size", 0) or 0)
        if size <= 0 or size > ART_MAX_RAW_BYTES:
            return b""
        reader = DataReader(stream)
        raw = bytearray()
        while len(raw) < size:
            want = min(size - len(raw), ART_CHUNK_BYTES)
            loaded = await reader.load_async(want)
            if not loaded:
                break
            chunk = bytearray(loaded)
            reader.read_bytes(chunk)
            raw.extend(chunk)
        return encode_album_art(bytes(raw)) if raw else b""
    except Exception as exc:
        log.debug("SMTC thumbnail read error: %r", exc)
        return b""
    finally:
        for obj in (reader, stream):
            if obj is not None:
                try:
                    obj.close()
                except Exception:
                    pass


class MediaWatcher(threading.Thread):
    """Lightweight Windows SMTC watcher for Spotify, YouTube Music, browsers, VLC, etc."""

    POLL_ACTIVE = 1.5
    POLL_IDLE = 3.0

    def __init__(self):
        super().__init__(daemon=True, name="media")
        self._lock = threading.Lock()
        self._enabled = False
        self.latest = None
        self.art = (None, b"")
        self._art_tries = 0
        self.stop_event = threading.Event()
        self.wake_event = threading.Event()

    def set_enabled(self, enabled):
        with self._lock:
            changed = self._enabled != bool(enabled)
            self._enabled = bool(enabled)
            if not self._enabled:
                self.latest = None
                self.art = (None, b"")
                self._art_tries = 0
        if changed:
            self.nudge()

    def nudge(self):
        self.wake_event.set()

    async def _query(self, mgr):
        session = mgr.get_current_session()
        if session is None:
            self.art = (None, b"")
            self._art_tries = 0
            return None
        props = await session.try_get_media_properties_async()
        if props is None:
            self.art = (None, b"")
            self._art_tries = 0
            return None
        title = board_text(getattr(props, "title", "") or "", MAX_TITLE_LEN)
        if not title:
            self.art = (None, b"")
            self._art_tries = 0
            return None
        artist = board_text(getattr(props, "artist", "") or "", MAX_ARTIST_LEN)
        key = (title, artist)
        cur_key, cur_bytes = self.art
        if key != cur_key:
            self._art_tries = 0
            art_bytes = await _read_thumbnail(props)
            self._art_tries = 1
            self.art = (key, art_bytes)
        elif not cur_bytes and self._art_tries < ART_MAX_RETRIES:
            art_bytes = await _read_thumbnail(props)
            self._art_tries += 1
            if art_bytes:
                self.art = (key, art_bytes)
        pb = session.get_playback_info()
        playing = bool(pb and int(pb.playback_status) == SMTC_STATUS_PLAYING)
        tl = session.get_timeline_properties()
        pos = _td_sec(getattr(tl, "position", None)) if tl else 0
        dur = _td_sec(getattr(tl, "end_time", None)) if tl else 0
        if dur > 0 and pos > dur:
            pos = dur
        return {
            "title": title,
            "artist": artist,
            "playing": playing,
            "pos": min(pos, MAX_MEDIA_SEC),
            "dur": min(dur, MAX_MEDIA_SEC),
        }

    def run(self):
        if not IS_WIN:
            return
        try:
            from winrt.windows.media.control import GlobalSystemMediaTransportControlsSessionManager as SMTC
        except Exception as exc:
            log.info("Windows SMTC unavailable (media metadata disabled): %r", exc)
            return

        loop = asyncio.new_event_loop()
        asyncio.set_event_loop(loop)
        mgr = None
        try:
            while not self.stop_event.is_set():
                with self._lock:
                    active = self._enabled
                if not active:
                    mgr = None
                    if self.wake_event.wait(self.POLL_IDLE):
                        self.wake_event.clear()
                    continue
                try:
                    if mgr is None:
                        mgr = loop.run_until_complete(SMTC.request_async())
                    res = loop.run_until_complete(self._query(mgr))
                    with self._lock:
                        self.latest = res if self._enabled else None
                except Exception as exc:
                    log.debug("SMTC poll error: %r", exc)
                    mgr = None
                    self.latest = None
                    self.art = (None, b"")
                    self._art_tries = 0
                delay = self.POLL_ACTIVE if (self.latest and self.latest.get("playing")) else self.POLL_IDLE
                if self.wake_event.wait(delay):
                    self.wake_event.clear()
                    self.stop_event.wait(NUDGE_SETTLE_SEC)
        finally:
            try:
                loop.close()
            except Exception:
                pass
