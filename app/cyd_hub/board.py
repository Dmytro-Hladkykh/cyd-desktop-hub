import base64
import ipaddress
import json
import logging
import socket
import threading
import time

import psutil
import requests

from .utils import MAX_PC_NAME_LEN, USER_AGENT, is_lan_ipv4, normalize_host

DISCOVERY_PORT = 47321
DISCOVERY_PROBE = b"CYDHUB?"
DISCOVERY_TIMEOUT_SEC = 1.5
DISCOVERY_RECV_TIMEOUT_SEC = 0.2
DISCOVERY_BUF_SIZE = 1024
MDNS_NAME = "cyd-desktop-hub.local"
HTTP_TIMEOUT_STATE = 3
HTTP_TIMEOUT_PAIR = 4
HTTP_TIMEOUT_PC = 2
log = logging.getLogger("board")


class Unauthorized(Exception):
    pass


class PairError(Exception):
    def __init__(self, reason):
        super().__init__(reason)
        self.reason = reason


def _broadcast_targets():
    targets = {"255.255.255.255"}
    for addrs in psutil.net_if_addrs().values():
        for a in addrs:
            if a.family == socket.AF_INET and a.netmask and not a.address.startswith("127."):
                try:
                    net = ipaddress.IPv4Network("%s/%s" % (a.address, a.netmask), strict=False)
                    targets.add(str(net.broadcast_address))
                except ValueError:
                    pass
    return targets


def discover(timeout=DISCOVERY_TIMEOUT_SEC, port=DISCOVERY_PORT):
    found = {}
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sock.settimeout(DISCOVERY_RECV_TIMEOUT_SEC)
    try:
        for target in _broadcast_targets():
            try:
                sock.sendto(DISCOVERY_PROBE, (target, port))
            except OSError:
                pass
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            try:
                data, addr = sock.recvfrom(DISCOVERY_BUF_SIZE)
            except socket.timeout:
                continue
            except OSError:
                break
            try:
                info = json.loads(data.decode("utf-8"))
            except ValueError:
                continue
            if not isinstance(info, dict) or info.get("cydhub") != 1:
                continue
            src_ip = normalize_host(addr[0])
            if src_ip and is_lan_ipv4(src_ip):
                bid = str(info.get("id") or "")
                found[bid or src_ip] = {
                    "id": bid,
                    "name": str(info.get("name") or "cyd-desktop-hub"),
                    "ip": src_ip,
                    "fw": str(info.get("fw") or ""),
                }
    finally:
        sock.close()
    if not found:
        try:
            ip = normalize_host(socket.gethostbyname(MDNS_NAME))
            if ip and is_lan_ipv4(ip):
                resp = requests.get("http://%s/api/state" % ip, headers={"User-Agent": USER_AGENT},
                                    timeout=HTTP_TIMEOUT_PC, allow_redirects=False)
                if resp.status_code == 200:
                    st = resp.json().get("status") or {}
                    bid = str(st.get("id") or "")
                    found[bid or ip] = {"id": bid, "name": "cyd-desktop-hub", "ip": ip, "fw": str(st.get("fw") or "")}
        except Exception:
            pass
    return list(found.values())


class Board:
    def __init__(self, ip, token=""):
        host = normalize_host(ip)
        if not host:
            raise ValueError("Invalid board host: %r" % (ip,))
        self.ip = host
        self.token = token
        self.http = requests.Session()
        self.http.headers.update({"User-Agent": USER_AGENT})

    def close(self):
        try:
            self.http.close()
        except Exception:
            pass

    def _url(self, path):
        return "http://%s%s" % (self.ip, path)

    def _headers(self):
        return {"X-CYD-Token": self.token} if self.token else {}

    def _check(self, r):
        if r.status_code == 401:
            raise Unauthorized()
        r.raise_for_status()
        return r.json()

    def pair_start(self):
        return self._check(self.http.post(self._url("/api/pair/start"), timeout=HTTP_TIMEOUT_STATE,
                                          allow_redirects=False))

    def pair(self, code, name):
        r = self.http.post(self._url("/api/pair"), json={"code": code, "name": name[:MAX_PC_NAME_LEN]},
                           timeout=HTTP_TIMEOUT_PAIR, allow_redirects=False)
        if r.status_code == 403:
            try:
                reason = r.json().get("error", "wrong_code")
            except ValueError:
                reason = "wrong_code"
            raise PairError(reason)
        data = self._check(r)
        self.token = data["token"]
        return data

    def agent_config(self):
        return self._check(self.http.get(self._url("/api/agent-config"), headers=self._headers(),
                                         timeout=HTTP_TIMEOUT_STATE, allow_redirects=False))

    def post_pc(self, payload):
        body = json.dumps(payload, separators=(",", ":"))
        r = self.http.post(self._url("/api/pc"), data=body, timeout=HTTP_TIMEOUT_PC, allow_redirects=False,
                           headers=dict(self._headers(), **{"Content-Type": "application/json"}))
        return self._check(r)

    def post_media_art(self, rgb565_bytes):
        body = base64.b64encode(rgb565_bytes) if rgb565_bytes else b""
        r = self.http.post(self._url("/api/media-art"), data=body, timeout=HTTP_TIMEOUT_PAIR, allow_redirects=False,
                           headers=dict(self._headers(), **{"Content-Type": "text/plain"}))
        return self._check(r)


WAKE_SUBSCRIBE = b"CYDHUB+"
WAKE_MSG = b"CYDHUB!"
WAKE_RESUBSCRIBE_SEC = 10.0


class WakeListener(threading.Thread):
    """Lets the board nudge the agent the moment a button is pressed.

    The agent polls /api/pc every 1.5 s, so a press used to wait up to that long.
    We subscribe from our own UDP socket and the board sends a wake datagram back to
    that address, which Windows Firewall lets in just like a discovery reply. The
    datagram carries nothing: the command itself still comes in the token-checked
    /api/pc response.
    """

    def __init__(self, get_ip, wake, stop):
        super().__init__(daemon=True, name="wake")
        self._get_ip = get_ip
        self._wake = wake
        self._stop = stop

    def run(self):
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.settimeout(1.0)
        last_ip, last_sent = None, 0.0
        try:
            while not self._stop.is_set():
                ip = self._get_ip()
                now = time.monotonic()
                if ip and (ip != last_ip or now - last_sent >= WAKE_RESUBSCRIBE_SEC):
                    try:
                        sock.sendto(WAKE_SUBSCRIBE, (ip, DISCOVERY_PORT))
                    except OSError:
                        pass
                    last_ip, last_sent = ip, now
                try:
                    data, addr = sock.recvfrom(64)
                except socket.timeout:
                    continue
                except OSError:
                    self._stop.wait(1.0)
                    continue
                if data == WAKE_MSG and ip and normalize_host(addr[0]) == ip:
                    self._wake.set()
        finally:
            sock.close()
