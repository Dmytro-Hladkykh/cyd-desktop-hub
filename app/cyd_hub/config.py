import json
import logging
import os
import sys
import threading
from logging.handlers import RotatingFileHandler

from .utils import normalize_host

APP_NAME = "CYD Desktop Hub"
try:
    from ._version import VERSION as APP_VERSION  # written by CI from the release tag
except ImportError:
    APP_VERSION = "dev"
LOG_MAX_BYTES = 512_000
LOG_BACKUP_COUNT = 2
CONFIG_FILE_MODE = 0o600


def data_dir():
    base = os.getenv("APPDATA") or os.path.join(os.path.expanduser("~"), ".config")
    path = os.path.join(base, APP_NAME)
    os.makedirs(path, exist_ok=True)
    return path


_DATA_DIR = data_dir()
CONFIG_PATH = os.path.join(_DATA_DIR, "config.json")
CACHE_PATH = os.path.join(_DATA_DIR, "valorant_cache.json")
LOG_PATH = os.path.join(_DATA_DIR, "agent.log")

DEFAULTS = {"ip": "", "id": "", "token": "", "autostart": True, "live": True, "lang": "",
            # Discord RPC (see discord.py); stays on this PC
            "discord_id": "", "discord_secret": "", "discord_token": "", "discord_refresh": "", "discord_expires": 0}


class Config(dict):
    def __init__(self):
        super().__init__(DEFAULTS)
        self._lock = threading.RLock()
        try:
            with open(CONFIG_PATH, encoding="utf-8") as f:
                raw = json.load(f)
            if isinstance(raw, dict):
                self.update({k: v for k, v in raw.items() if k in DEFAULTS})
        except Exception:
            pass
        self["ip"] = normalize_host(self.get("ip", ""))

    def __setitem__(self, key, value):
        with self._lock:
            super().__setitem__(key, value)

    def update(self, *args, **kwargs):
        with self._lock:
            super().update(*args, **kwargs)

    @property
    def paired(self):
        with self._lock:
            return bool(self.get("token")) and bool(self.get("ip"))

    def set_and_save(self, **kwargs):
        with self._lock:
            if "ip" in kwargs:
                kwargs["ip"] = normalize_host(kwargs["ip"])
            self.update(kwargs)
            self.save()

    def save(self):
        with self._lock:
            payload = json.dumps(dict(self), indent=2)
            tmp = "%s.%d.%d.tmp" % (CONFIG_PATH, os.getpid(), threading.get_ident())
            fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, CONFIG_FILE_MODE)
            try:
                with os.fdopen(fd, "w", encoding="utf-8") as f:
                    f.write(payload)
                os.replace(tmp, CONFIG_PATH)
            except Exception:
                try:
                    os.unlink(tmp)
                except OSError:
                    pass
                raise


def setup_logging(verbose=False):
    handlers = [RotatingFileHandler(LOG_PATH, maxBytes=LOG_MAX_BYTES, backupCount=LOG_BACKUP_COUNT, encoding="utf-8")]
    if verbose and sys.stdout:
        handlers.append(logging.StreamHandler(sys.stdout))
    logging.basicConfig(level=logging.DEBUG if verbose else logging.INFO, handlers=handlers,
                        format="%(asctime)s %(levelname)s %(name)s: %(message)s")
