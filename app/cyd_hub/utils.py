import ipaddress
import logging
import os
import re
import subprocess
import sys
import webbrowser

from .i18n import tr

log = logging.getLogger("utils")

IS_WIN = os.name == "nt"
CREATE_NO_WINDOW = 0x08000000 if IS_WIN else 0
USER_AGENT = "CYD-Desktop-Hub"
PIN_LENGTH = 4
MAX_PC_NAME_LEN = 23

_OK_BOARD_CHAR = re.compile("[ -~Ѐ-џҐґ]")
_LOCAL_HOST_RE = re.compile(r"^[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?(?:\.local)?$", re.I)


def normalize_host(raw):
    """Strip optional http(s):// and path, returning a validated IPv4 or local hostname (.local / single-label)."""
    s = str(raw or "").strip()
    if s.lower().startswith("http://"):
        s = s[7:]
    elif s.lower().startswith("https://"):
        s = s[8:]
    s = s.split("/", 1)[0].strip()
    if not s or "@" in s or ":" in s or ".." in s:
        return ""
    try:
        ipaddress.IPv4Address(s)
        return s
    except ValueError:
        pass
    return s if _LOCAL_HOST_RE.match(s) else ""


def is_lan_ipv4(ip):
    """Return True if ip is an RFC1918 private LAN IPv4 address (not link-local/loopback)."""
    try:
        addr = ipaddress.IPv4Address(ip)
        return bool(addr.is_private and not addr.is_link_local and not addr.is_loopback and not addr.is_multicast)
    except ValueError:
        return False


def board_text(s, limit):
    """Filter text to display-safe ASCII/Cyrillic glyphs within a UTF-8 byte limit."""
    out = ""
    for ch in "".join(ch for ch in str(s or "") if _OK_BOARD_CHAR.match(ch)).strip():
        if len((out + ch).encode("utf-8")) > limit:
            break
        out += ch
    return out


def open_folder(path):
    """Open a local directory in the OS file manager."""
    try:
        if IS_WIN:
            os.startfile(path)
        elif sys.platform == "darwin":
            subprocess.Popen(["open", path])
        else:
            subprocess.Popen(["xdg-open", path])
    except OSError as exc:
        log.warning("open_folder failed (%s): %r", path, exc)


def open_board_panel(ip):
    """Open the validated board web panel URL in the default browser."""
    host = normalize_host(ip)
    if not host:
        return False
    try:
        return bool(webbrowser.open("http://%s/" % host))
    except Exception as exc:
        log.warning("open_board_panel failed (%s): %r", host, exc)
        return False


def format_status(status, ip=""):
    if status == "connected":
        return tr("st_connected", ip=ip)
    if status == "offline":
        return tr("st_offline", ip=ip)
    if status == "searching":
        return tr("st_searching")
    return tr("st_unpaired")


def format_game(kind, score):
    if kind == "match" and score is not None:
        return tr("game_match", a=score[0], e=score[1])
    key = {"none": "game_none", "menu": "game_menu", "pregame": "game_pregame"}.get(kind, "game_none")
    return tr(key)
