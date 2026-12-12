import argparse
import logging
import sys

from cyd_hub import single_instance
from cyd_hub.config import APP_NAME, APP_VERSION, Config, setup_logging
from cyd_hub.i18n import set_lang, system_lang, tr
from cyd_hub.utils import IS_WIN

DPI_AWARENESS_SYSTEM = 1
MB_ICONINFORMATION = 0x40


def _init_windows_dpi():
    if not IS_WIN:
        return
    try:
        import ctypes
        shcore = ctypes.WinDLL("shcore")
        shcore.SetProcessDpiAwareness.argtypes = [ctypes.c_int]
        shcore.SetProcessDpiAwareness.restype = ctypes.c_long
        shcore.SetProcessDpiAwareness(DPI_AWARENESS_SYSTEM)
    except Exception:
        pass


def _show_already_running():
    if IS_WIN:
        try:
            import ctypes
            u32 = ctypes.WinDLL("user32")
            u32.MessageBoxW.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_uint32]
            u32.MessageBoxW.restype = ctypes.c_int
            u32.MessageBoxW(None, tr("already"), APP_NAME, MB_ICONINFORMATION)
            return
        except Exception:
            pass
    print(tr("already"))


def main():
    _init_windows_dpi()
    ap = argparse.ArgumentParser(prog=APP_NAME)
    ap.add_argument("--background", action="store_true")
    ap.add_argument("--headless", action="store_true")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()

    setup_logging(args.verbose)
    log = logging.getLogger("main")
    cfg = Config()
    set_lang(cfg.get("lang") or system_lang())

    if not single_instance.acquire():
        if not args.background:
            _show_already_running()
        return 0

    log.info("%s %s starting (paired=%s)", APP_NAME, APP_VERSION, cfg.paired)
    from cyd_hub.agent import Agent
    tray = None
    agent = Agent(cfg, on_change=lambda: tray and tray.refresh())

    if args.headless:
        agent.start()
        try:
            while agent.is_alive():
                agent.join(1)
        except KeyboardInterrupt:
            agent.stop()
        return 0

    from cyd_hub.tray import Tray
    tray = Tray(agent, cfg, open_on_start=not args.background)
    tray.run()
    return 0


if __name__ == "__main__":
    sys.exit(main())
