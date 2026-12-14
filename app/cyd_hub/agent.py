import logging
import threading
import time

from . import audio
from . import autostart
from . import board as boardmod
from . import macros as macrosmod
from .discord import DiscordLink
from .media import MediaWatcher, execute_command as exec_media_cmd
from .telemetry import Telemetry
from .valorant import GameWatcher, LiveMatch

log = logging.getLogger("agent")
_ART_UNSET = object()

SCR_WEATHER  = 1 << 0
SCR_PC       = 1 << 1
SCR_VALORANT = 1 << 2
SCR_LIVE     = 1 << 3
SCR_MEDIA    = 1 << 4
SCR_DECK     = 1 << 5
SCR_TICKER   = 1 << 6
SCR_MASCOT   = 1 << 7
SCR_MASK_DEFAULT = 0xF7  # all except LIVE


class Agent(threading.Thread):
    INTERVAL = 1.5
    CONFIG_EVERY = 120.0
    OFFLINE_THRESHOLD = 3
    RETRY_BACKOFF_SEC = 3.0
    UNPAIRED_WAIT_SEC = 1.0
    MIN_LOOP_SLEEP_SEC = 0.05
    SLOW_POLL_SEC = 2.5
    ART_STALE_GAP_SEC = 4.0

    def __init__(self, cfg, on_change=None, discover=boardmod.discover):
        super().__init__(daemon=True, name="agent")
        self.cfg = cfg
        self.on_change = on_change or (lambda: None)
        self.discover = discover
        self._lock = threading.Lock()
        self.status = "unpaired" if not cfg.paired else "searching"
        self.board = None
        if cfg.paired:
            try:
                self.board = boardmod.Board(cfg["ip"], cfg["token"])
            except ValueError:
                self.status = "unpaired"
        self.telemetry = Telemetry()
        self.game = GameWatcher()
        self.live = LiveMatch()
        self.live.set_enabled(bool(cfg.get("live", True)))
        self.media = MediaWatcher()
        self.board_lang = ""
        self.last_payload = {}
        self.stop_event = threading.Event()
        self.wake = threading.Event()  # set by the board's UDP nudge or by stop()
        self.discord = DiscordLink(cfg, on_change=self._discord_changed)
        macrosmod.set_discord(self.discord)
        self.reconfigured = threading.Event()
        self._fails = 0
        self._down_since = 0.0
        self._config_at = 0.0
        self._last_ok_at = 0.0
        self._sent_art = (None, False)
        self._old_boards = []
        self._macros = []
        self._screen_mask = SCR_MASK_DEFAULT

    def _disable_live(self):
        self.live.set_game_running(False)
        self.live.configure("", "", False, live_enabled=False)

    def _sync_media_watcher(self):
        with self._lock:
            mask = self._screen_mask
            macros = list(self._macros)
            paired = self.cfg.paired and self.board is not None
        need = paired and (bool(mask & (SCR_MEDIA | SCR_MASCOT)) or
                           (bool(mask & SCR_DECK) and "media:play_pause" in macros))
        self.media.set_enabled(need)

    def set_live_enabled(self, enabled):
        self.live.set_enabled(enabled)
        self.cfg.set_and_save(live=bool(enabled))
        self.on_change()

    def set_autostart(self, enabled):
        try:
            autostart.set_enabled(bool(enabled))
        except OSError as exc:
            log.warning("autostart: %r", exc)
        self.cfg.set_and_save(autostart=autostart.is_enabled())
        self.on_change()

    def set_board(self, ip, token, board_id):
        new_board = boardmod.Board(ip, token)
        with self._lock:
            old = self.board
            self.cfg.set_and_save(ip=new_board.ip, token=token, id=board_id)
            self.board = new_board
            if old is not None:
                self._old_boards.append(old)
            self._config_at = 0.0
            self._fails = 0
            self._last_ok_at = 0.0
            self._sent_art = _ART_UNSET
        self._disable_live()
        self._set_status("searching")
        self.reconfigured.set()

    def _set_status(self, status):
        if status != self.status:
            log.info("status %s -> %s", self.status, status)
            self.status = status
            self.on_change()

    def _discord_changed(self):
        self.wake.set()  # push the new mute/deafen state to the board right away
        self.on_change()

    def stop(self, wait=True):
        self.stop_event.set()
        self.wake.set()
        self.discord.stop()
        self.reconfigured.set()
        self.live.stop_event.set()
        self.media.stop_event.set()
        self.media.nudge()
        if wait and self.is_alive() and threading.current_thread() is not self:
            self.join(timeout=3.0)

    def _drain_old_boards(self):
        with self._lock:
            old, self._old_boards = self._old_boards, []
        for b in old:
            b.close()

    def _is_current(self, board):
        with self._lock:
            return self.board is board

    def _rediscover(self, board):
        board_id = self.cfg.get("id")
        for info in self.discover():
            if not board_id or info.get("id") == board_id:
                new_ip = boardmod.normalize_host(info.get("ip", ""))
                if new_ip and new_ip != board.ip:
                    log.info("board moved %s -> %s", board.ip, new_ip)
                    changed = False
                    with self._lock:
                        if self.board is board:
                            board.ip = new_ip
                            self.cfg.set_and_save(ip=new_ip)
                            self._config_at = 0.0
                            changed = True
                    if changed:
                        self.on_change()
                return True
        return False

    def _refresh_config(self, board):
        conf = board.agent_config()
        if not self._is_current(board):
            return
        self.live.configure(
            conf.get("henrik_key", ""),
            conf.get("region", ""),
            bool(conf.get("enemy_stats")),
            bool(conf.get("live_enabled", False)),
        )
        if isinstance(conf.get("macros"), list):
            with self._lock:
                self._macros = [str(x or "") for x in conf["macros"]]
        if isinstance(conf.get("screen_mask"), int):
            with self._lock:
                self._screen_mask = conf["screen_mask"] & 0xFF
        self._sync_media_watcher()
        updates = {}
        if conf.get("id") and not self.cfg.get("id"):
            updates["id"] = conf["id"]
        if conf.get("lang") and conf["lang"] != self.board_lang:
            self.board_lang = conf["lang"]
            updates["lang"] = conf["lang"]
        if updates:
            with self._lock:
                if self.board is board:
                    self.cfg.set_and_save(**updates)
            if "lang" in updates:
                self.on_change()
        self._config_at = time.monotonic()

    def _sync_media_art(self, board):
        art_key, art_bytes = self.media.art
        art_sig = (art_key, bool(art_bytes))
        if art_sig == self._sent_art:
            return
        if not art_bytes and art_key is None and self._sent_art is _ART_UNSET:
            self._sent_art = art_sig
            return
        try:
            board.post_media_art(art_bytes)
            self._sent_art = art_sig
        except boardmod.Unauthorized:
            raise
        except Exception as exc:
            log.debug("media art upload skipped: %r", exc)

    def _poll_once(self, board):
        if time.monotonic() - self._config_at > self.CONFIG_EVERY:
            self._refresh_config(board)
        with self._lock:
            mask = self._screen_mask
            macros = list(self._macros)

        need_telemetry = bool(mask & (SCR_PC | SCR_MASCOT))
        need_game = bool(mask & (SCR_VALORANT | SCR_LIVE))
        need_media_art = bool(mask & SCR_MEDIA)
        need_audio = bool(mask & SCR_DECK) and any(a in ("media:mute", "sys:mic_mute") for a in macros)

        t0 = time.monotonic()
        payload = self.telemetry.sample() if need_telemetry else {"cpu": 0.0, "ram": 0.0}
        t_tel = time.monotonic() - t0
        if need_game:
            running = self.game.is_running()
            self.live.set_game_running(running)
            payload["game"] = "valorant" if running else ""
        else:
            self.game.running = False
            self.live.set_game_running(False)
            payload["game"] = ""

        live_data = self.live.latest
        if live_data:
            payload["live"] = live_data
        media_data = self.media.latest
        if media_data:
            payload["media"] = media_data
        if need_audio:
            payload.update(audio.get_mute_states())
        if mask & SCR_DECK and any(a.startswith("discord:") for a in macros):
            payload.update(self.discord.state() or {})

        t1 = time.monotonic()
        resp = board.post_pc(payload)
        now = time.monotonic()
        # The board marks the PC offline after 5 s without data; a round this slow is a warning sign.
        if now - t0 > self.SLOW_POLL_SEC:
            log.info("slow poll: %.1fs (telemetry %.1fs, other %.1fs, post %.1fs)",
                     now - t0, t_tel, t1 - t0 - t_tel, now - t1)
        if self._last_ok_at and now - self._last_ok_at > self.ART_STALE_GAP_SEC:
            self._sent_art = _ART_UNSET
        self._last_ok_at = now

        ran_cmd = False
        if isinstance(resp, dict):
            cmd = resp.get("cmd")
            if cmd:
                if str(cmd).startswith("macro:"):
                    try:
                        idx = int(str(cmd).split(":", 1)[1])
                        with self._lock:
                            act = self._macros[idx] if 0 <= idx < len(self._macros) else ""
                        if act and macrosmod.execute_action(act):
                            ran_cmd = True
                            if act.startswith("media:"):
                                self.media.nudge()
                    except (ValueError, IndexError):
                        pass
                elif exec_media_cmd(cmd):
                    ran_cmd = True
                    self.media.nudge()
            if resp.get("sync"):
                self._config_at = 0.0

        if need_media_art:
            self._sync_media_art(board)
        self.last_payload = payload
        self._fails = 0
        self._set_status("connected")
        return ran_cmd

    def _board_ip(self):
        with self._lock:
            return self.board.ip if self.board is not None and self.cfg.paired else None

    def run(self):
        self.live.start()
        self.media.start()
        boardmod.WakeListener(self._board_ip, self.wake, self.stop_event).start()
        self.discord.start()
        try:
            while not self.stop_event.is_set():
                self._drain_old_boards()
                started = time.monotonic()
                with self._lock:
                    board = self.board
                    paired = self.cfg.paired
                if not paired or board is None:
                    self._disable_live()
                    self.media.set_enabled(False)
                    self._set_status("unpaired")
                    self.reconfigured.wait(self.UNPAIRED_WAIT_SEC)
                    self.reconfigured.clear()
                    continue
                fails_before, down_since = self._fails, self._down_since
                try:
                    fast_sync = bool(self._poll_once(board))
                    if fails_before:
                        log.info("board reachable again after %d failed attempts (%.0fs)",
                                 fails_before, time.monotonic() - down_since)
                except boardmod.Unauthorized:
                    log.warning("board rejected the token: unpaired")
                    was_current = False
                    with self._lock:
                        if self.board is board:
                            self.cfg.set_and_save(token="")
                            self.board = None
                            was_current = True
                    board.close()
                    if was_current:
                        self._disable_live()
                        self._set_status("unpaired")
                    continue
                except Exception as exc:
                    if not self._is_current(board):
                        continue
                    self._fails += 1
                    if self._fails == 1:
                        self._down_since = time.monotonic()
                    self._sent_art = _ART_UNSET
                    if self._fails == 1:
                        log.info("board not reachable: %r", exc)
                    if self._fails >= self.OFFLINE_THRESHOLD:
                        self._set_status("offline")
                        try:
                            if self._rediscover(board):
                                self._fails = 0
                        except OSError:
                            pass
                    self.stop_event.wait(self.RETRY_BACKOFF_SEC)
                    continue
                delay = 0.35 if fast_sync else max(self.MIN_LOOP_SLEEP_SEC, self.INTERVAL - (time.monotonic() - started))
                self.wake.wait(delay)
                self.wake.clear()
        finally:
            self.live.stop_event.set()
            self.media.stop_event.set()
            self.media.nudge()
            self._drain_old_boards()
            with self._lock:
                board, self.board = self.board, None
            if board is not None:
                board.close()
            self.telemetry.close()
            if self.live.is_alive():
                self.live.join(timeout=2.0)

    def game_state(self):
        if not self.game.running:
            return "none", None
        live = self.live.latest
        if live:
            return ("pregame", None) if live["state"] == "PREGAME" else ("match", (live["ally"], live["enemy"]))
        return "menu", None
