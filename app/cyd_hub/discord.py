"""Discord mute/deafen over Discord's local RPC, the way Stream Deck does it.

Discord listens on a named pipe (\\\\.\\pipe\\discord-ipc-N). With the user's own
Discord application (Developer Portal: Client ID, Client Secret, redirect
http://localhost) we authorize once with the rpc.voice scopes, then read the real
mute/deafen state, get pushed every change, and toggle it without hotkeys.

The client secret and tokens stay in the local config; nothing here goes to the board.
"""
import json
import logging
import os
import queue
import struct
import threading
import time
import uuid

import requests

from .utils import IS_WIN, USER_AGENT

log = logging.getLogger("discord")

OP_HANDSHAKE, OP_FRAME, OP_CLOSE, OP_PING, OP_PONG = 0, 1, 2, 3, 4
SCOPES = ["rpc", "rpc.voice.read", "rpc.voice.write"]
TOKEN_URL = "https://discord.com/api/oauth2/token"
REDIRECT_URI = "http://localhost"
RECONNECT_SEC = 5.0
IDLE_POLL_SEC = 0.05
AUTHORIZE_TIMEOUT_SEC = 120.0
HTTP_TIMEOUT_SEC = 10

if IS_WIN:
    import ctypes
    import msvcrt
    from ctypes import wintypes

    _peek = ctypes.windll.kernel32.PeekNamedPipe
    _peek.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD, ctypes.c_void_p,
                      ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
    _peek.restype = wintypes.BOOL


class RpcError(Exception):
    pass


class _Pipe:
    """One Discord IPC connection. Reads only when bytes are waiting (PeekNamedPipe),
    so a single thread can both wait for events and send commands."""

    def __init__(self):
        self.f = None
        for n in range(10):
            try:
                self.f = open(r"\\.\pipe\discord-ipc-%d" % n, "r+b", buffering=0)
                break
            except OSError:
                continue
        if self.f is None:
            raise OSError("Discord is not running")
        self._handle = msvcrt.get_osfhandle(self.f.fileno())

    def close(self):
        try:
            self.f.close()
        except OSError:
            pass

    def send(self, op, payload):
        data = json.dumps(payload).encode("utf-8")
        self.f.write(struct.pack("<II", op, len(data)) + data)

    def available(self):
        avail = wintypes.DWORD(0)
        if not _peek(self._handle, None, 0, None, ctypes.byref(avail), None):
            raise OSError("Discord pipe closed")
        return avail.value

    def _read_exact(self, n):
        buf = b""
        while len(buf) < n:
            chunk = self.f.read(n - len(buf))
            if not chunk:
                raise OSError("Discord pipe closed")
            buf += chunk
        return buf

    def recv(self):
        op, length = struct.unpack("<II", self._read_exact(8))
        return op, json.loads(self._read_exact(length).decode("utf-8"))


class DiscordLink(threading.Thread):
    """Keeps a Discord RPC session alive and exposes mute/deaf."""

    def __init__(self, cfg, on_change=None):
        super().__init__(daemon=True, name="discord")
        self.cfg = cfg
        self.on_change = on_change or (lambda: None)
        self.stop_event = threading.Event()
        self._cmds = queue.Queue()
        self._auth_requested = threading.Event()
        self._reset = threading.Event()
        self._lock = threading.Lock()
        self.status = "off"   # off | no_discord | need_auth | authorizing | ok | error
        self.error = ""
        self.mute = None
        self.deaf = None

    # ---- called from other threads ----
    def request_auth(self):
        """User pressed Connect: forget old tokens and authorize again."""
        self.cfg.set_and_save(discord_token="", discord_refresh="", discord_expires=0)
        self._auth_requested.set()
        self._reset.set()

    def toggle(self, what):
        """what = 'mute' or 'deafen'. Returns False when not connected."""
        with self._lock:
            if self.status != "ok":
                return False
            if what == "deafen":
                args = {"deaf": not bool(self.deaf)}
            else:
                args = {"mute": not bool(self.mute)}
        self._cmds.put(args)
        return True

    def state(self):
        with self._lock:
            if self.status != "ok" or self.mute is None:
                return None
            return {"discord_mute": bool(self.mute), "discord_deaf": bool(self.deaf)}

    def stop(self):
        self.stop_event.set()
        self._reset.set()

    # ---- internals ----
    def _set(self, status, error=""):
        changed = False
        with self._lock:
            if status != self.status or error != self.error:
                self.status, self.error, changed = status, error, True
            if status != "ok":
                self.mute = self.deaf = None
        if changed:
            if error:
                log.info("discord: %s (%s)", status, error)
            else:
                log.info("discord: %s", status)
            self.on_change()

    def _voice(self, data):
        if not isinstance(data, dict):
            return
        with self._lock:
            old = (self.mute, self.deaf)
            if "mute" in data:
                self.mute = bool(data["mute"])
            if "deaf" in data:
                self.deaf = bool(data["deaf"])
            new = (self.mute, self.deaf)
        if new != old:
            self.on_change()

    def _call(self, pipe, cmd, args=None, evt=None, timeout=10.0):
        nonce = str(uuid.uuid4())
        msg = {"cmd": cmd, "args": args or {}, "nonce": nonce}
        if evt:
            msg["evt"] = evt
        pipe.send(OP_FRAME, msg)
        end = time.monotonic() + timeout
        while time.monotonic() < end and not self._reset.is_set():
            if not pipe.available():
                time.sleep(IDLE_POLL_SEC)
                continue
            op, data = pipe.recv()
            if op == OP_CLOSE:
                raise OSError("Discord closed the connection: %s" % data.get("message", ""))
            if op == OP_PING:
                pipe.send(OP_PONG, data)
                continue
            if data.get("nonce") == nonce:
                if data.get("evt") == "ERROR":
                    raise RpcError("%s: %s" % (cmd, (data.get("data") or {}).get("message", "error")))
                return data.get("data") or {}
            self._dispatch(data)
        raise OSError("%s timed out" % cmd)

    def _dispatch(self, data):
        if data.get("cmd") == "DISPATCH" and data.get("evt") == "VOICE_SETTINGS_UPDATE":
            self._voice(data.get("data"))

    def _token_request(self, form):
        cid, secret = self.cfg.get("discord_id", ""), self.cfg.get("discord_secret", "")
        form.update({"client_id": cid, "client_secret": secret})
        r = requests.post(TOKEN_URL, data=form, timeout=HTTP_TIMEOUT_SEC,
                          headers={"User-Agent": USER_AGENT})
        if r.status_code != 200:
            try:
                why = r.json().get("error_description") or r.json().get("error") or r.status_code
            except ValueError:
                why = r.status_code
            raise RpcError("token exchange failed: %s" % why)
        tok = r.json()
        self.cfg.set_and_save(discord_token=tok["access_token"],
                              discord_refresh=tok.get("refresh_token", ""),
                              discord_expires=int(time.time()) + int(tok.get("expires_in", 0)))
        return tok["access_token"]

    def _access_token(self, pipe):
        token = self.cfg.get("discord_token", "")
        refresh = self.cfg.get("discord_refresh", "")
        if token and time.time() < float(self.cfg.get("discord_expires", 0)) - 3600:
            return token
        if refresh:
            try:
                return self._token_request({"grant_type": "refresh_token", "refresh_token": refresh})
            except (RpcError, requests.RequestException, KeyError) as exc:
                log.info("discord token refresh failed: %r", exc)
        if not self._auth_requested.is_set():
            self._set("need_auth")
            return ""
        self._auth_requested.clear()
        self._set("authorizing")
        data = self._call(pipe, "AUTHORIZE", {"client_id": self.cfg.get("discord_id", ""), "scopes": SCOPES},
                          timeout=AUTHORIZE_TIMEOUT_SEC)
        return self._token_request({"grant_type": "authorization_code", "code": data["code"],
                                    "redirect_uri": REDIRECT_URI})

    def _session(self):
        pipe = _Pipe()
        try:
            pipe.send(OP_HANDSHAKE, {"v": 1, "client_id": self.cfg.get("discord_id", "")})
            op, data = pipe.recv()
            if op == OP_CLOSE:
                raise RpcError(data.get("message", "handshake refused"))
            token = self._access_token(pipe)
            if not token:
                self._auth_requested.wait(RECONNECT_SEC)
                return
            try:
                self._call(pipe, "AUTHENTICATE", {"access_token": token})
            except RpcError:
                # Revoked or expired token: drop it and ask again.
                self.cfg.set_and_save(discord_token="", discord_expires=0)
                raise
            self._voice(self._call(pipe, "GET_VOICE_SETTINGS"))
            self._call(pipe, "SUBSCRIBE", evt="VOICE_SETTINGS_UPDATE")
            self._set("ok")
            while not self._reset.is_set():
                try:
                    args = self._cmds.get_nowait()
                except queue.Empty:
                    args = None
                if args is not None:
                    self._voice(self._call(pipe, "SET_VOICE_SETTINGS", args))
                    continue
                if pipe.available():
                    op, data = pipe.recv()
                    if op == OP_CLOSE:
                        raise OSError("Discord closed the connection")
                    if op == OP_PING:
                        pipe.send(OP_PONG, data)
                    else:
                        self._dispatch(data)
                else:
                    time.sleep(IDLE_POLL_SEC)
        finally:
            pipe.close()

    def run(self):
        if not IS_WIN:
            return
        while not self.stop_event.is_set():
            self._reset.clear()
            if not (self.cfg.get("discord_id") and self.cfg.get("discord_secret")):
                self._set("off")
                self._reset.wait(RECONNECT_SEC)
                continue
            try:
                self._session()
            except OSError as exc:
                self._set("no_discord" if "not running" in str(exc) else "error", str(exc))
            except (RpcError, requests.RequestException, KeyError, ValueError) as exc:
                self._set("error", str(exc))
            if not self.stop_event.is_set():
                self._reset.wait(RECONNECT_SEC)
