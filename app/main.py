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


PROCESS_POWER_THROTTLING = 4
POWER_THROTTLING_EXECUTION_SPEED = 0x1
POWER_THROTTLING_IGNORE_TIMER_RESOLUTION = 0x4


def _disable_power_throttling(log):
    # Windows 11 moves a process with no visible window into EcoQoS (efficiency
    # mode): slow cores, coalesced timers. Hidden in the tray, a sampling round
    # could then take longer than the board's 5 s PC timeout and it showed the PC
    # as offline until the window was opened again. Opt out for the whole process.
    if not IS_WIN:
        return
    try:
        import ctypes
        from ctypes import wintypes

        class State(ctypes.Structure):
            _fields_ = [("Version", wintypes.ULONG), ("ControlMask", wintypes.ULONG), ("StateMask", wintypes.ULONG)]

        k32 = ctypes.WinDLL("kernel32", use_last_error=True)
        k32.GetCurrentProcess.restype = wintypes.HANDLE
        k32.SetProcessInformation.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
        k32.SetProcessInformation.restype = wintypes.BOOL
        st = State(1, POWER_THROTTLING_EXECUTION_SPEED | POWER_THROTTLING_IGNORE_TIMER_RESOLUTION, 0)
        if not k32.SetProcessInformation(k32.GetCurrentProcess(), PROCESS_POWER_THROTTLING,
                                         ctypes.byref(st), ctypes.sizeof(st)):
            log.info("power throttling opt-out failed: %d", ctypes.get_last_error())
    except Exception as exc:
        log.info("power throttling opt-out unavailable: %r", exc)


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
    _disable_power_throttling(log)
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
