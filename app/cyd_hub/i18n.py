import locale
import os

STRINGS = {
    "en": {
        "st_unpaired": "Not connected",
        "st_searching": "Searching for display…",
        "st_connected": "Connected · {ip}",
        "st_offline": "Display offline · {ip}",
        "badge_connected": "Connected",
        "badge_searching": "Searching…",
        "badge_offline": "Offline",
        "badge_unpaired": "Not paired",
        "game_none": "VALORANT is not running",
        "game_menu": "VALORANT · In menus",
        "game_pregame": "VALORANT · Agent select",
        "game_match": "VALORANT · Match {a}:{e}",
        "live_disabled_board": "Live Match screen is off in Web Settings",
        "m_dashboard": "Open CYD Desktop Hub",
        "m_open": "Open web settings",
        "m_pair": "Connect to display…",
        "m_autostart": "Start with Windows",
        "m_live": "Live match data",
        "m_logs": "Open log folder",
        "m_quit": "Quit",
        "n_connected": "Connected to your display. The app will stay in the system tray.",
        "n_unpaired": "The display disconnected this PC. Reconnect from the app.",
        "sec_device": "DISPLAY",
        "sec_telemetry": "LIVE TELEMETRY",
        "sec_valorant": "VALORANT",
        "sec_discord": "DISCORD",
        "dc_off": "Not set up. Lets Dock buttons mute/deafen Discord and show its real state.",
        "dc_no_discord": "Discord is not running",
        "dc_need_auth": "Press Connect, then allow access in Discord",
        "dc_authorizing": "Waiting for you to allow access in Discord…",
        "dc_ok": "Connected · mic {mute} · sound {deaf}",
        "dc_error": "Error: {err}",
        "dc_on": "off",
        "dc_live": "on",
        "dc_id": "Client ID",
        "dc_secret": "Client Secret",
        "dc_connect": "Connect",
        "dc_help": "One-time setup: discord.com/developers/applications → New Application → OAuth2: copy Client ID and Client Secret, add redirect http://localhost. Paste both here and press Connect.",
        "sec_settings": "PREFERENCES",
        "btn_panel": "Open Web Settings",
        "btn_switch": "Change Display",
        "btn_logs": "Logs",
        "btn_hide": "Minimize to Tray",
        "btn_back": "Back",
        "cpu_src_lhm": "CPU temp · LibreHardwareMonitor",
        "cpu_src_hwinfo": "CPU temp · HWiNFO64",
        "cpu_src_acpi": "CPU temp · Windows ACPI (approx.)",
        "cpu_src_linux": "CPU temp · System sensors",
        "cpu_src_none": "CPU temp · Run LibreHardwareMonitor or HWiNFO64 for exact readings",
        "d_pair_title": "Connect your display",
        "d_intro": "Follow these quick steps to pair this PC with your CYD Desktop Hub display.",
        "d_step1": "1. Select your display",
        "d_step2": "2. Show & enter the 4-digit code",
        "d_search": "Scan",
        "d_searching": "Scanning local network…",
        "d_found": "Found {n} display(s) on your network.",
        "d_none": "No display found automatically. Check Wi-Fi or enter its IP below.",
        "d_manual": "Or enter IP address manually",
        "d_show": "Show code on display",
        "d_code_shown": "Enter the 4-digit code currently shown on your display.",
        "d_autostart": "Start with Windows",
        "d_connect": "Connect",
        "d_wrong": "Incorrect code. Check the display and try again.",
        "d_nocode": "Click “Show code on display” first, then enter all 4 digits.",
        "d_unreach": "Cannot reach display at {ip}.",
        "d_done": "Connected!",
        "already": "CYD Desktop Hub is already running in the system tray.",
    },
    "uk": {
        "st_unpaired": "Не підключено",
        "st_searching": "Пошук екрана…",
        "st_connected": "Підключено · {ip}",
        "st_offline": "Екран офлайн · {ip}",
        "badge_connected": "Підключено",
        "badge_searching": "Пошук…",
        "badge_offline": "Офлайн",
        "badge_unpaired": "Не прив'язано",
        "game_none": "VALORANT не запущено",
        "game_menu": "VALORANT · У меню",
        "game_pregame": "VALORANT · Вибір агентів",
        "game_match": "VALORANT · Матч {a}:{e}",
        "live_disabled_board": "Екран матчу наживо вимкнено у веб-налаштуваннях",
        "m_dashboard": "Відкрити CYD Desktop Hub",
        "m_open": "Веб-налаштування",
        "m_pair": "Підключити екран…",
        "m_autostart": "Запускати з Windows",
        "m_live": "Дані матчу наживо",
        "m_logs": "Відкрити теку логів",
        "m_quit": "Вийти",
        "n_connected": "Екран підключено. Застосунок продовжить роботу у треї.",
        "n_unpaired": "Екран відключив цей ПК. Підключіться знову у застосунку.",
        "sec_device": "ДИСПЛЕЙ",
        "sec_telemetry": "ТЕЛЕМЕТРІЯ НАЖИВО",
        "sec_valorant": "VALORANT",
        "sec_discord": "DISCORD",
        "dc_off": "Не налаштовано. Дозволяє кнопкам Dock вимикати мікрофон і звук у Discord і показувати їхній реальний стан.",
        "dc_no_discord": "Discord не запущено",
        "dc_need_auth": "Натисніть «Підключити» і дозвольте доступ у Discord",
        "dc_authorizing": "Чекаю, поки ви дозволите доступ у Discord…",
        "dc_ok": "Підключено · мікрофон {mute} · звук {deaf}",
        "dc_error": "Помилка: {err}",
        "dc_on": "вимк.",
        "dc_live": "увімк.",
        "dc_id": "Client ID",
        "dc_secret": "Client Secret",
        "dc_connect": "Підключити",
        "dc_help": "Одноразово: discord.com/developers/applications → New Application → OAuth2: скопіюйте Client ID і Client Secret, додайте redirect http://localhost. Вставте обидва сюди й натисніть «Підключити».",
        "sec_settings": "НАЛАШТУВАННЯ",
        "btn_panel": "Веб-налаштування",
        "btn_switch": "Змінити екран",
        "btn_logs": "Логи",
        "btn_hide": "Згорнути в трей",
        "btn_back": "Назад",
        "cpu_src_lhm": "Темп. CPU · LibreHardwareMonitor",
        "cpu_src_hwinfo": "Темп. CPU · HWiNFO64",
        "cpu_src_acpi": "Темп. CPU · Windows ACPI (приблизно)",
        "cpu_src_linux": "Темп. CPU · Системні датчики",
        "cpu_src_none": "Темп. CPU · Запустіть LibreHardwareMonitor або HWiNFO64 для точних даних",
        "d_pair_title": "Підключення дисплея",
        "d_intro": "Виконайте два прості кроки, щоб прив'язати цей ПК до екрана CYD Desktop Hub.",
        "d_step1": "1. Оберіть дисплей",
        "d_step2": "2. Покажіть і введіть 4-значний код",
        "d_search": "Пошук",
        "d_searching": "Шукаю дисплей у локальній мережі…",
        "d_found": "Знайдено дисплеїв у мережі: {n}.",
        "d_none": "Дисплей не знайдено. Перевірте Wi-Fi або введіть IP нижче.",
        "d_manual": "Або введіть IP-адресу вручну",
        "d_show": "Показати код на екрані",
        "d_code_shown": "Введіть 4-значний код, що з'явився на екрані дисплея.",
        "d_autostart": "Запускати разом із Windows",
        "d_connect": "Підключити",
        "d_wrong": "Неправильний код. Перевірте екран і спробуйте ще раз.",
        "d_nocode": "Спочатку натисніть «Показати код на екрані» та введіть 4 цифри.",
        "d_unreach": "Не вдалося зв'язатися з екраном ({ip}).",
        "d_done": "Підключено!",
        "already": "CYD Desktop Hub уже запущено у треї.",
    },
}

_lang = "en"


def system_lang():
    try:
        if os.name == "nt":
            import ctypes
            lang_id = ctypes.windll.kernel32.GetUserDefaultUILanguage()
            return "uk" if (lang_id & 0x3FF) == 0x22 else "en"
        code = (locale.getlocale()[0] or "").lower()
        return "uk" if code.startswith("uk") else "en"
    except Exception:
        return "en"


def current_lang():
    return _lang


def set_lang(lang):
    global _lang
    _lang = lang if lang in STRINGS else "en"


def tr(key, **kw):
    text = STRINGS[_lang].get(key) or STRINGS["en"].get(key, key)
    return text.format(**kw) if kw else text
