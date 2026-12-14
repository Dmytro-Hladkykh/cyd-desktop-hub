import logging
import os
import platform
import queue
import threading
import tkinter as tk
from tkinter import ttk

from . import autostart
from . import board as boardmod
from .config import APP_NAME, APP_VERSION, LOG_PATH
from .i18n import current_lang, tr
from .utils import IS_WIN, PIN_LENGTH, format_game, format_status, open_board_panel, open_folder

log = logging.getLogger("window")

# Palette aligned with the Web Admin
BG = "#0b0d12"
CARD = "#12151e"
ELEV = "#191d29"
ELEV_HOVER = "#23283a"
BORDER = "#23283a"
TEXT = "#eef1f8"
SUB = "#9aa3b8"
MUTED = "#677089"
ACCENT = "#7c9cff"
ACCENT_HOVER = "#95b0ff"
GREEN = "#34d399"
AMBER = "#fbbf24"
RED = "#f87171"
CPU_ACCENT = "#89dceb"
GPU_ACCENT = "#a78bfa"
RAM_ACCENT = "#fbbf24"
STATUS_COLORS = {"connected": GREEN, "searching": AMBER, "offline": RED, "unpaired": MUTED}

FONT_FAMILY = "Segoe UI" if IS_WIN else "Helvetica"
MONO_FAMILY = "Consolas" if IS_WIN else "Courier"
DWMWA_USE_IMMERSIVE_DARK_MODE = 20
DWMWA_USE_IMMERSIVE_DARK_MODE_OLD = 19
HEADER_ICON_SIZE = 32
CARD_WRAP = 400
REFRESH_MS = 1000
QUEUE_POLL_MS = 50
SEARCH_INIT_DELAY_MS = 60
PAIR_SUCCESS_DELAY_MS = 600


def _enable_win_dark_titlebar(root):
    if not IS_WIN:
        return
    try:
        import ctypes
        root.update_idletasks()
        user32 = ctypes.WinDLL("user32")
        user32.GetParent.argtypes = [ctypes.c_void_p]
        user32.GetParent.restype = ctypes.c_void_p
        dwmapi = ctypes.WinDLL("dwmapi")
        dwmapi.DwmSetWindowAttribute.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32]
        dwmapi.DwmSetWindowAttribute.restype = ctypes.c_long

        hwnd = user32.GetParent(ctypes.c_void_p(root.winfo_id()))
        if not hwnd:
            hwnd = ctypes.c_void_p(root.winfo_id())
        val = ctypes.c_int32(1)
        if dwmapi.DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, ctypes.byref(val), ctypes.sizeof(val)) != 0:
            dwmapi.DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE_OLD, ctypes.byref(val), ctypes.sizeof(val))
    except Exception:
        pass


class ControlCenter:
    """Persistent main-thread Control Center window (Dashboard + Step-by-step Pairing)."""

    def __init__(self, agent, cfg, on_paired, icon_image=None, start_visible=True, start_mode="auto",
                 discover=boardmod.discover):
        self.agent = agent
        self.cfg = cfg
        self.on_paired = on_paired
        self.discover = discover
        self.boards = []
        self._pair_ip = ""
        self._alive = True
        self._visible = False
        self._searching = False
        self._ui_lang = current_lang()
        self._tr_widgets = []
        self._queue = queue.Queue()

        self.root = tk.Tk()
        self.root.withdraw()
        self.root.title(APP_NAME)
        self.root.configure(bg=BG)
        self.root.resizable(False, False)
        self.root.protocol("WM_DELETE_WINDOW", self._hide)

        if icon_image is not None:
            from PIL import ImageTk
            self._icon = ImageTk.PhotoImage(icon_image)
            self.root.iconphoto(True, self._icon)

        self._style()
        self._build_shell(icon_image)
        self._build_dashboard()
        self._build_pairing()

        _enable_win_dark_titlebar(self.root)

        if start_visible:
            self._present(start_mode)

        self._drain_queue()
        self._tick()

    def _tr(self, widget, key):
        self._tr_widgets.append((widget, key))
        return widget

    def _retranslate(self):
        self._ui_lang = current_lang()
        for widget, key in self._tr_widgets:
            widget.configure(text=tr(key))

    def _center(self):
        self.root.update_idletasks()
        w = self.root.winfo_reqwidth()
        h = self.root.winfo_reqheight()
        sw = self.root.winfo_screenwidth()
        sh = self.root.winfo_screenheight()
        self.root.geometry("%dx%d+%d+%d" % (w, h, max(0, (sw - w) // 2), max(0, (sh - h) // 2)))

    def _style(self):
        st = ttk.Style(self.root)
        st.theme_use("clam")
        st.configure(".", background=BG, foreground=TEXT, fieldbackground=ELEV, font=(FONT_FAMILY, 10))
        st.configure("TFrame", background=BG)
        st.configure("Card.TFrame", background=CARD)

        st.configure("TLabel", background=BG, foreground=TEXT)
        st.configure("Card.TLabel", background=CARD, foreground=TEXT)
        st.configure("CardSub.TLabel", background=CARD, foreground=SUB, font=(FONT_FAMILY, 9))
        st.configure("Title.TLabel", background=BG, foreground=TEXT, font=(FONT_FAMILY, 13, "bold"))
        st.configure("Sub.TLabel", background=BG, foreground=SUB, font=(FONT_FAMILY, 9))
        st.configure("Section.TLabel", background=CARD, foreground=MUTED, font=(FONT_FAMILY, 8, "bold"))

        st.configure("TButton", background=ELEV, foreground=TEXT, borderwidth=0, padding=(12, 8),
                     font=(FONT_FAMILY, 9, "bold"))
        st.map("TButton", background=[("active", ELEV_HOVER), ("disabled", CARD)],
               foreground=[("disabled", MUTED)])

        st.configure("Accent.TButton", background=ACCENT, foreground=BG, borderwidth=0, padding=(14, 9),
                     font=(FONT_FAMILY, 10, "bold"))
        st.map("Accent.TButton", background=[("active", ACCENT_HOVER), ("disabled", ELEV)],
               foreground=[("disabled", MUTED)])

        st.configure("Ghost.TButton", background=CARD, foreground=SUB, borderwidth=0, padding=(10, 6),
                     font=(FONT_FAMILY, 9))
        st.map("Ghost.TButton", background=[("active", ELEV)], foreground=[("active", TEXT)])

        st.configure("TEntry", fieldbackground=BG, foreground=TEXT, insertcolor=TEXT,
                     bordercolor=BORDER, lightcolor=BORDER, darkcolor=BORDER, padding=8)
        st.configure("TCombobox", fieldbackground=BG, background=ELEV, foreground=TEXT,
                     arrowcolor=SUB, bordercolor=BORDER, lightcolor=BORDER, darkcolor=BORDER, padding=7)
        st.map("TCombobox", fieldbackground=[("readonly", BG)], foreground=[("readonly", TEXT)])

        st.configure("Card.TCheckbutton", background=CARD, foreground=TEXT, font=(FONT_FAMILY, 10))
        st.map("Card.TCheckbutton", background=[("active", CARD)], foreground=[("active", TEXT)])

        self.root.option_add("*TCombobox*Listbox.background", ELEV)
        self.root.option_add("*TCombobox*Listbox.foreground", TEXT)
        self.root.option_add("*TCombobox*Listbox.selectBackground", ACCENT)
        self.root.option_add("*TCombobox*Listbox.selectForeground", BG)

    def _card(self, parent, pad=(16, 14)):
        outer = tk.Frame(parent, bg=BORDER, padx=1, pady=1)
        inner = ttk.Frame(outer, style="Card.TFrame", padding=pad)
        inner.pack(fill="both", expand=True)
        return outer, inner

    def _build_shell(self, icon_image):
        self.container = ttk.Frame(self.root, padding=(20, 18, 20, 18))
        self.container.pack(fill="both", expand=True)

        hdr = ttk.Frame(self.container)
        hdr.pack(fill="x", pady=(0, 14))

        left = ttk.Frame(hdr)
        left.pack(side="left")
        if icon_image is not None:
            from PIL import Image, ImageTk
            self._hdr_icon = ImageTk.PhotoImage(
                icon_image.resize((HEADER_ICON_SIZE, HEADER_ICON_SIZE), Image.LANCZOS)
            )
            tk.Label(left, image=self._hdr_icon, bg=BG, bd=0).pack(side="left", padx=(0, 10))

        title_col = ttk.Frame(left)
        title_col.pack(side="left")
        ttk.Label(title_col, text=APP_NAME, style="Title.TLabel").pack(anchor="w")
        ttk.Label(title_col, text="v%s" % APP_VERSION, style="Sub.TLabel").pack(anchor="w")

        self.pill = tk.Frame(hdr, bg=CARD, highlightbackground=BORDER, highlightthickness=1, padx=10, pady=5)
        self.pill.pack(side="right", anchor="center")
        self.pill_dot = tk.Canvas(self.pill, width=8, height=8, bg=CARD, highlightthickness=0)
        self.pill_dot.pack(side="left", padx=(0, 6))
        self.pill_oval = self.pill_dot.create_oval(1, 1, 7, 7, fill=MUTED, outline="")
        self.pill_lbl = tk.Label(self.pill, text=tr("badge_unpaired"), bg=CARD, fg=SUB, font=(FONT_FAMILY, 9, "bold"))
        self.pill_lbl.pack(side="left")

        self.body = ttk.Frame(self.container)
        self.body.pack(fill="both", expand=True)

    def _build_dashboard(self):
        self.dash_frame = ttk.Frame(self.body)

        c1_out, c1 = self._card(self.dash_frame)
        c1_out.pack(fill="x", pady=(0, 10))
        self._tr(ttk.Label(c1, text=tr("sec_device"), style="Section.TLabel"), "sec_device").pack(anchor="w")
        self.lbl_conn = ttk.Label(c1, text=tr("st_unpaired"), style="Card.TLabel", font=(FONT_FAMILY, 11, "bold"))
        self.lbl_conn.pack(anchor="w", pady=(4, 10))

        btn_row = ttk.Frame(c1, style="Card.TFrame")
        btn_row.pack(fill="x")
        self.btn_panel = self._tr(
            ttk.Button(btn_row, text=tr("btn_panel"), style="Accent.TButton", command=self._open_panel), "btn_panel"
        )
        self.btn_panel.pack(side="left", fill="x", expand=True, padx=(0, 8))
        self._tr(
            ttk.Button(btn_row, text=tr("btn_switch"), command=lambda: self.show_mode("pair")), "btn_switch"
        ).pack(side="left")

        c2_out, c2 = self._card(self.dash_frame)
        c2_out.pack(fill="x", pady=(0, 10))
        self._tr(ttk.Label(c2, text=tr("sec_telemetry"), style="Section.TLabel"), "sec_telemetry").pack(anchor="w", pady=(0, 8))

        grid = ttk.Frame(c2, style="Card.TFrame")
        grid.pack(fill="x")
        for col in range(3):
            grid.columnconfigure(col, weight=1, uniform="m")

        self.m_cpu_val, self.m_cpu_sub = self._metric_tile(grid, 0, "CPU", CPU_ACCENT)
        self.m_gpu_val, self.m_gpu_sub = self._metric_tile(grid, 1, "GPU", GPU_ACCENT)
        self.m_ram_val, self.m_ram_sub = self._metric_tile(grid, 2, "RAM", RAM_ACCENT)

        self.lbl_cpu_src = ttk.Label(c2, text="", style="CardSub.TLabel", wraplength=CARD_WRAP)
        self.lbl_cpu_src.pack(anchor="w", pady=(8, 0))

        c3_out, c3 = self._card(self.dash_frame)
        c3_out.pack(fill="x", pady=(0, 10))
        self._tr(ttk.Label(c3, text=tr("sec_valorant"), style="Section.TLabel"), "sec_valorant").pack(anchor="w")
        self.lbl_game = ttk.Label(c3, text=tr("game_none"), style="Card.TLabel", font=(FONT_FAMILY, 10))
        self.lbl_game.pack(anchor="w", pady=(4, 0))
        self.lbl_live_hint = ttk.Label(c3, text="", style="CardSub.TLabel", wraplength=CARD_WRAP)

        c5_out, c5 = self._card(self.dash_frame)
        c5_out.pack(fill="x", pady=(0, 10))
        self._tr(ttk.Label(c5, text=tr("sec_discord"), style="Section.TLabel"), "sec_discord").pack(anchor="w")
        self.lbl_discord = ttk.Label(c5, text="", style="Card.TLabel", wraplength=CARD_WRAP)
        self.lbl_discord.pack(anchor="w", pady=(4, 6))
        dc_row = ttk.Frame(c5, style="Card.TFrame")
        dc_row.pack(fill="x")
        self._tr(ttk.Label(dc_row, text=tr("dc_id"), style="CardSub.TLabel"), "dc_id").grid(row=0, column=0, sticky="w")
        self._tr(ttk.Label(dc_row, text=tr("dc_secret"), style="CardSub.TLabel"), "dc_secret").grid(row=0, column=1, sticky="w", padx=(8, 0))
        self.dc_id = ttk.Entry(dc_row, width=22)
        self.dc_id.grid(row=1, column=0, sticky="ew")
        self.dc_secret = ttk.Entry(dc_row, width=22, show="\u2022")
        self.dc_secret.grid(row=1, column=1, sticky="ew", padx=(8, 0))
        self.btn_dc = self._tr(ttk.Button(dc_row, text=tr("dc_connect"), command=self._discord_connect), "dc_connect")
        self.btn_dc.grid(row=1, column=2, padx=(8, 0))
        dc_row.columnconfigure(0, weight=1)
        dc_row.columnconfigure(1, weight=1)
        self.dc_id.insert(0, self.cfg.get("discord_id", ""))
        if self.cfg.get("discord_secret"):
            self.dc_secret.insert(0, self.cfg.get("discord_secret", ""))
        self._tr(ttk.Label(c5, text=tr("dc_help"), style="CardSub.TLabel", wraplength=CARD_WRAP), "dc_help").pack(anchor="w", pady=(6, 0))

        c4_out, c4 = self._card(self.dash_frame)
        c4_out.pack(fill="x", pady=(0, 12))
        self._tr(ttk.Label(c4, text=tr("sec_settings"), style="Section.TLabel"), "sec_settings").pack(anchor="w", pady=(0, 6))

        self.var_live = tk.BooleanVar(value=bool(self.agent.live.enabled))
        self._tr(
            ttk.Checkbutton(c4, text=tr("m_live"), style="Card.TCheckbutton",
                            variable=self.var_live, command=self._toggle_live),
            "m_live",
        ).pack(anchor="w", pady=2)

        if IS_WIN:
            self.var_auto = tk.BooleanVar(value=autostart.is_enabled())
            self._tr(
                ttk.Checkbutton(c4, text=tr("m_autostart"), style="Card.TCheckbutton",
                                variable=self.var_auto, command=self._toggle_autostart),
                "m_autostart",
            ).pack(anchor="w", pady=2)
        else:
            self.var_auto = None

        foot = ttk.Frame(self.dash_frame)
        foot.pack(fill="x")
        self._tr(ttk.Button(foot, text=tr("btn_logs"), style="Ghost.TButton", command=self._open_logs), "btn_logs").pack(side="left")
        self._tr(ttk.Button(foot, text=tr("btn_hide"), command=self._hide), "btn_hide").pack(side="right")

    def _discord_connect(self):
        cid = self.dc_id.get().strip()
        secret = self.dc_secret.get().strip()
        if not cid.isdigit() or not secret:
            self.lbl_discord.configure(text=tr("dc_need_auth"))
            return
        self.cfg.set_and_save(discord_id=cid, discord_secret=secret)
        self.agent.discord.request_auth()

    def _discord_text(self):
        d = self.agent.discord
        st = d.status
        if st == "ok":
            s = d.state() or {}
            word = lambda v: tr("dc_on") if v else tr("dc_live")
            return tr("dc_ok").format(mute=word(s.get("discord_mute")), deaf=word(s.get("discord_deaf")))
        if st == "error":
            return tr("dc_error").format(err=d.error[:120])
        return tr("dc_" + st)

    def _metric_tile(self, parent, col, title, accent):
        box = tk.Frame(parent, bg=ELEV, highlightbackground=BORDER, highlightthickness=1, padx=10, pady=8)
        box.grid(row=0, column=col, sticky="nsew", padx=(0 if col == 0 else 4, 0 if col == 2 else 4))
        tk.Label(box, text=title, bg=ELEV, fg=accent, font=(FONT_FAMILY, 8, "bold")).pack(anchor="w")
        val = tk.Label(box, text="--", bg=ELEV, fg=TEXT, font=(FONT_FAMILY, 13, "bold"))
        val.pack(anchor="w", pady=(2, 0))
        sub = tk.Label(box, text="--", bg=ELEV, fg=SUB, font=(FONT_FAMILY, 8))
        sub.pack(anchor="w")
        return val, sub

    def _build_pairing(self):
        self.pair_frame = ttk.Frame(self.body)

        c_out, c = self._card(self.pair_frame, pad=(18, 16))
        c_out.pack(fill="x")

        self._tr(ttk.Label(c, text=tr("d_pair_title"), style="Card.TLabel", font=(FONT_FAMILY, 13, "bold")), "d_pair_title").pack(anchor="w")
        self._tr(ttk.Label(c, text=tr("d_intro"), style="CardSub.TLabel", wraplength=CARD_WRAP), "d_intro").pack(anchor="w", pady=(3, 14))

        self._tr(ttk.Label(c, text=tr("d_step1"), style="Card.TLabel", font=(FONT_FAMILY, 10, "bold")), "d_step1").pack(anchor="w")
        row1 = ttk.Frame(c, style="Card.TFrame")
        row1.pack(fill="x", pady=(6, 0))
        self.combo = ttk.Combobox(row1, state="readonly", width=32)
        self.combo.pack(side="left", fill="x", expand=True)
        self.btn_search = self._tr(ttk.Button(row1, text=tr("d_search"), command=self.search), "d_search")
        self.btn_search.pack(side="left", padx=(8, 0))

        self._tr(ttk.Label(c, text=tr("d_manual"), style="CardSub.TLabel"), "d_manual").pack(anchor="w", pady=(10, 4))
        self.manual = ttk.Entry(c, width=22)
        self.manual.pack(anchor="w")
        self.manual.bind("<Return>", lambda _e: self.show_code())

        tk.Frame(c, bg=BORDER, height=1).pack(fill="x", pady=14)

        self._tr(ttk.Label(c, text=tr("d_step2"), style="Card.TLabel", font=(FONT_FAMILY, 10, "bold")), "d_step2").pack(anchor="w")
        self.btn_show = self._tr(ttk.Button(c, text=tr("d_show"), command=self.show_code), "d_show")
        self.btn_show.pack(fill="x", pady=(8, 10))

        code_row = ttk.Frame(c, style="Card.TFrame")
        code_row.pack(fill="x")
        vcmd = (self.root.register(lambda s: (s.isdigit() and len(s) <= PIN_LENGTH) or s == ""), "%P")
        self.code = ttk.Entry(code_row, width=7, font=(MONO_FAMILY, 20, "bold"), justify="center",
                              validate="key", validatecommand=vcmd)
        self.code.pack(side="left")
        self.code.bind("<Return>", lambda _e: self.connect())

        self.btn_connect = self._tr(
            ttk.Button(code_row, text=tr("d_connect"), style="Accent.TButton", command=self.connect), "d_connect"
        )
        self.btn_connect.pack(side="left", fill="x", expand=True, padx=(10, 0))

        self.pair_autostart = tk.BooleanVar(value=self.cfg.get("autostart", True))
        if IS_WIN:
            self._tr(
                ttk.Checkbutton(c, text=tr("d_autostart"), style="Card.TCheckbutton", variable=self.pair_autostart),
                "d_autostart",
            ).pack(anchor="w", pady=(12, 0))

        self.pair_status = tk.Label(c, text="", bg=CARD, fg=SUB, font=(FONT_FAMILY, 9),
                                    wraplength=CARD_WRAP, justify="left", anchor="w")
        self.pair_status.pack(fill="x", pady=(10, 0))

        self.pair_foot = ttk.Frame(self.pair_frame)
        self.pair_foot.pack(fill="x", pady=(10, 0))
        self.btn_back = self._tr(
            ttk.Button(self.pair_foot, text=tr("btn_back"), style="Ghost.TButton",
                       command=lambda: self.show_mode("dashboard")),
            "btn_back",
        )
        self.btn_back.pack(side="left")

    def show_mode(self, mode):
        if mode == "auto":
            mode = "dashboard" if self.cfg.paired else "pair"
        self.dash_frame.pack_forget()
        self.pair_frame.pack_forget()
        if mode == "pair":
            self.pair_frame.pack(fill="both", expand=True)
            if self.cfg.paired:
                self.pair_foot.pack(fill="x", pady=(10, 0))
            else:
                self.pair_foot.pack_forget()
            self.root.after(SEARCH_INIT_DELAY_MS, self.search)
        else:
            self._pair_ip = ""
            self.dash_frame.pack(fill="both", expand=True)
            self._update_dashboard()
        self.root.update_idletasks()
        self.root.geometry("")

    def _present(self, mode=None):
        if current_lang() != self._ui_lang:
            self._retranslate()
        was_hidden = not self._visible
        self._visible = True
        if was_hidden:
            self.show_mode(mode or "auto")
        elif mode and mode != "auto":
            self.show_mode(mode)
        self.root.deiconify()
        if was_hidden:
            self._center()
        try:
            self.root.lift()
            self.root.focus_force()
        except Exception:
            pass

    def _hide(self):
        self._visible = False
        self._pair_ip = ""
        self.root.withdraw()

    def _quit_now(self):
        if not self._alive:
            return
        self._alive = False
        self._pair_ip = ""
        try:
            self.root.quit()
            self.root.destroy()
        except Exception:
            pass

    def post_show(self, mode="auto"):
        """Thread-safe request to show/focus the window."""
        self._queue.put(("show", mode))

    def post_quit(self):
        """Thread-safe request to shut down the Tk mainloop."""
        self._queue.put(("quit", None))

    def _drain_queue(self):
        if not self._alive:
            return
        try:
            while True:
                kind, payload = self._queue.get_nowait()
                if kind == "quit":
                    self._quit_now()
                    return
                if kind == "show":
                    self._present(payload)
                elif kind == "call" and callable(payload):
                    payload()
        except queue.Empty:
            pass
        if self._alive:
            self.root.after(QUEUE_POLL_MS, self._drain_queue)

    def _say(self, text, color=SUB):
        self.pair_status.configure(text=text, fg=color)

    def _bg(self, work, done):
        def runner():
            try:
                res, err = work(), None
            except Exception as exc:
                res, err = None, exc
            if self._alive:
                self._queue.put(("call", lambda: done(res, err)))
        threading.Thread(target=runner, daemon=True).start()

    def _selected_ip(self):
        manual = self.manual.get().strip()
        if manual:
            return boardmod.normalize_host(manual)
        i = self.combo.current()
        return self.boards[i]["ip"] if 0 <= i < len(self.boards) else ""

    def search(self):
        if self._searching:
            return
        self._searching = True
        self.btn_search.state(["disabled"])
        self._say(tr("d_searching"), SUB)

        def done(res, _err):
            self._searching = False
            self.btn_search.state(["!disabled"])
            self.boards = res or []
            self.combo["values"] = ["%s — %s" % (b.get("name", "CYD"), b["ip"]) for b in self.boards]
            if self.boards:
                self.combo.current(0)
                self._say(tr("d_found", n=len(self.boards)), GREEN)
            else:
                self._say(tr("d_none"), AMBER)
        self._bg(self.discover, done)

    def show_code(self):
        ip = self._selected_ip()
        if not ip:
            self._say(tr("d_none"), RED)
            return
        self._pair_ip = ip
        self.btn_show.state(["disabled"])

        def work():
            b = boardmod.Board(ip)
            try:
                return b.pair_start()
            finally:
                b.close()

        def done(_res, err):
            self.btn_show.state(["!disabled"])
            if self._pair_ip != ip:
                return
            if err:
                self._say(tr("d_unreach", ip=ip), RED)
            else:
                self._say(tr("d_code_shown"), GREEN)
                self.code.focus_set()
        self._bg(work, done)

    def connect(self):
        code = self.code.get().strip()
        ip = self._pair_ip
        if not ip or len(code) != PIN_LENGTH or self._selected_ip() != ip:
            self._say(tr("d_nocode"), AMBER)
            return
        self.btn_connect.state(["disabled"])
        self.btn_show.state(["disabled"])

        def work():
            b = boardmod.Board(ip)
            try:
                return b.pair(code, platform.node() or "PC")
            finally:
                b.close()

        def done(res, err):
            self.btn_connect.state(["!disabled"])
            self.btn_show.state(["!disabled"])
            if isinstance(err, boardmod.PairError):
                self._say(tr("d_wrong") if err.reason == "wrong_code" else tr("d_nocode"), RED)
                return
            if err:
                self._say(tr("d_unreach", ip=ip), RED)
                return
            self._say(tr("d_done"), GREEN)
            self._pair_ip = ""
            self.on_paired(ip, res["token"], res.get("id", ""), self.pair_autostart.get())
            self.code.delete(0, tk.END)
            self.root.after(PAIR_SUCCESS_DELAY_MS, lambda: self.show_mode("dashboard") if (self._alive and self._visible) else None)
        self._bg(work, done)

    def _open_panel(self):
        open_board_panel(self.cfg.get("ip", ""))

    def _open_logs(self):
        open_folder(os.path.dirname(LOG_PATH))

    def _toggle_live(self):
        self.agent.set_live_enabled(bool(self.var_live.get()))

    def _toggle_autostart(self):
        if self.var_auto is not None:
            self.agent.set_autostart(bool(self.var_auto.get()))

    def _update_dashboard(self):
        if current_lang() != self._ui_lang:
            self._retranslate()

        st = self.agent.status
        col = STATUS_COLORS.get(st, MUTED)
        self.pill_dot.itemconfig(self.pill_oval, fill=col)
        self.pill_lbl.configure(text=tr("badge_" + st), fg=col)
        self.lbl_conn.configure(text=format_status(st, self.cfg.get("ip", "")))

        if self.cfg.get("ip"):
            self.btn_panel.state(["!disabled"])
        else:
            self.btn_panel.state(["disabled"])

        p = self.agent.last_payload or {}
        if p:
            cpu_t = p.get("cpu_t") or 0
            approx = "~" if p.get("cpu_t_approx") else ""
            self.m_cpu_val.configure(text="%d%%" % round(p.get("cpu", 0)))
            self.m_cpu_sub.configure(text="%s%d°C" % (approx, round(cpu_t)) if cpu_t > 0 else "--°C")

            gpu = p.get("gpu", -1)
            gpu_t = p.get("gpu_t") or 0
            self.m_gpu_val.configure(text="%d%%" % round(gpu) if gpu >= 0 else "N/A")
            self.m_gpu_sub.configure(text="%d°C" % round(gpu_t) if gpu_t > 0 else "--°C")

            self.m_ram_val.configure(text="%d%%" % round(p.get("ram", 0)))
            ram_gb = p.get("ram_gb", "")
            self.m_ram_sub.configure(text=(ram_gb + " GB") if ram_gb else "--")

        src = getattr(self.agent.telemetry, "cpu_temp_source", "none")
        self.lbl_cpu_src.configure(text=tr("cpu_src_" + src))

        kind, score = self.agent.game_state()
        self.lbl_game.configure(text=format_game(kind, score))
        if st == "connected" and self.agent.live.enabled and not self.agent.live.board_enabled:
            self.lbl_live_hint.configure(text=tr("live_disabled_board"))
            if not self.lbl_live_hint.winfo_ismapped():
                self.lbl_live_hint.pack(anchor="w", pady=(3, 0))
        elif self.lbl_live_hint.winfo_ismapped():
            self.lbl_live_hint.pack_forget()

        self.lbl_discord.configure(text=self._discord_text())

        if self.var_live.get() != bool(self.agent.live.enabled):
            self.var_live.set(bool(self.agent.live.enabled))
        if self.var_auto is not None:
            cur_auto = autostart.is_enabled()
            if self.var_auto.get() != cur_auto:
                self.var_auto.set(cur_auto)

    def _tick(self):
        if not self._alive:
            return
        if self._visible:
            self._update_dashboard()
        self.root.after(REFRESH_MS, self._tick)

    def run(self):
        self.root.mainloop()
