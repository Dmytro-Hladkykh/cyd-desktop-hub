import logging
import os
import threading

import pystray

from . import autostart
from .config import APP_NAME, LOG_PATH
from .i18n import set_lang, tr
from .icon import make_icon
from .utils import IS_WIN, format_game, format_status, open_board_panel, open_folder

log = logging.getLogger("tray")
TRAY_ICON_SIZE = 64


class Tray:
    def __init__(self, agent, cfg, open_on_start=False):
        self.agent = agent
        self.cfg = cfg
        self.open_on_start = open_on_start
        self._win = None
        self._ready = False
        self._refresh_lock = threading.Lock()
        self._icon_cache = {}
        self.icon = pystray.Icon("cyd-desktop-hub", self._icon_for(agent.status), APP_NAME, menu=self._menu())
        self._last_status = agent.status

    def _icon_for(self, status):
        img = self._icon_cache.get(status)
        if img is None:
            img = make_icon(TRAY_ICON_SIZE, status)
            self._icon_cache[status] = img
        return img

    def _status_text(self, _item=None):
        return format_status(self.agent.status, self.cfg.get("ip", ""))

    def _game_text(self, _item=None):
        return format_game(*self.agent.game_state())

    def _menu(self):
        return pystray.Menu(
            pystray.MenuItem(self._status_text, None, enabled=False),
            pystray.MenuItem(self._game_text, None, enabled=False),
            pystray.Menu.SEPARATOR,
            pystray.MenuItem(lambda _i: tr("m_dashboard"), self.open_window, default=True),
            pystray.MenuItem(lambda _i: tr("m_open"), self.open_panel,
                             enabled=lambda _i: bool(self.cfg.get("ip"))),
            pystray.MenuItem(lambda _i: tr("m_pair"), self.pair),
            pystray.MenuItem(lambda _i: tr("m_autostart"), self.toggle_autostart,
                             checked=lambda _i: autostart.is_enabled(), visible=IS_WIN),
            pystray.MenuItem(lambda _i: tr("m_live"), self.toggle_live, checked=lambda _i: self.agent.live.enabled),
            pystray.MenuItem(lambda _i: tr("m_logs"), self.open_logs),
            pystray.Menu.SEPARATOR,
            pystray.MenuItem(lambda _i: tr("m_quit"), self.quit),
        )

    def refresh(self):
        with self._refresh_lock:
            if self.agent.board_lang:
                set_lang(self.agent.board_lang)
            if not self._ready:
                return
            st = self.agent.status
            try:
                self.icon.icon = self._icon_for(st)
                self.icon.title = "%s — %s" % (APP_NAME, self._status_text())
                self.icon.update_menu()
            except Exception:
                return
            if st != self._last_status:
                if st == "connected" and self._last_status in ("unpaired", "searching"):
                    self.notify(tr("n_connected"))
                elif st == "unpaired" and self._last_status != "unpaired":
                    self.notify(tr("n_unpaired"))
                self._last_status = st

    def notify(self, text):
        try:
            self.icon.notify(text, APP_NAME)
        except Exception:
            pass

    def open_panel(self, *_):
        open_board_panel(self.cfg.get("ip", ""))

    def open_logs(self, *_):
        open_folder(os.path.dirname(LOG_PATH))

    def toggle_autostart(self, *_):
        self.agent.set_autostart(not autostart.is_enabled())

    def toggle_live(self, *_):
        self.agent.set_live_enabled(not self.agent.live.enabled)

    def open_window(self, *_):
        if self._win is not None:
            self._win.post_show("auto")

    def pair(self, *_):
        if self._win is not None:
            self._win.post_show("pair")

    def _paired(self, ip, token, board_id, autostart_on):
        self.agent.set_autostart(autostart_on)
        self.agent.set_board(ip, token, board_id)

    def quit(self, *_):
        with self._refresh_lock:
            self._ready = False
        if self._win is not None:
            self._win.post_quit()
        self.agent.stop(wait=False)
        try:
            self.icon.stop()
        except Exception:
            pass

    def run(self):
        from .window import ControlCenter
        start_visible = (not self.cfg.paired) or self.open_on_start
        start_mode = "pair" if not self.cfg.paired else "auto"
        self._win = ControlCenter(
            self.agent, self.cfg, self._paired, make_icon(TRAY_ICON_SIZE),
            start_visible=start_visible, start_mode=start_mode,
        )

        def setup(icon):
            icon.visible = True
            with self._refresh_lock:
                self._ready = True
            self.agent.start()
            self.refresh()

        self.icon.run_detached(setup=setup)
        try:
            self._win.run()
        except KeyboardInterrupt:
            pass
        finally:
            with self._refresh_lock:
                self._ready = False
            self.agent.stop(wait=True)
            try:
                self.icon.stop()
            except Exception:
                pass
