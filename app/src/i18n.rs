use std::sync::atomic::{AtomicU8, Ordering};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Lang {
    En = 0,
    Uk = 1,
}

static LANG: AtomicU8 = AtomicU8::new(0);

impl Lang {
    pub fn from_code(code: &str) -> Self {
        if code.trim().to_ascii_lowercase().starts_with("uk") {
            Lang::Uk
        } else {
            Lang::En
        }
    }
}

pub fn current_lang() -> Lang {
    if LANG.load(Ordering::Relaxed) == 1 {
        Lang::Uk
    } else {
        Lang::En
    }
}

pub fn set_lang(code: &str) {
    let l = Lang::from_code(code);
    LANG.store(l as u8, Ordering::Relaxed);
}

pub fn system_lang() -> &'static str {
    #[cfg(windows)]
    {
        // Primary language ID 0x22 = LANG_UKRAINIAN
        let id = unsafe { windows::Win32::Globalization::GetUserDefaultUILanguage() };
        return if (id & 0x3FF) == 0x22 { "uk" } else { "en" };
    }
    #[cfg(not(windows))]
    {
        for var in ["LC_ALL", "LC_MESSAGES", "LANG"] {
            if let Ok(val) = std::env::var(var) {
                if val.to_ascii_lowercase().starts_with("uk") {
                    return "uk";
                }
            }
        }
        "en"
    }
}

pub fn tr(key: &str) -> &'static str {
    match current_lang() {
        Lang::Uk => tr_uk(key).unwrap_or_else(|| tr_en(key)),
        Lang::En => tr_en(key),
    }
}

/// Picks from an inline (EN, UK) pair, for UI tables.
pub fn loc((en, uk): (&'static str, &'static str)) -> &'static str {
    if current_lang() == Lang::Uk { uk } else { en }
}

pub fn tr_fmt(key: &str, reps: &[(&str, &str)]) -> String {
    let mut s = tr(key).to_string();
    for (k, v) in reps {
        s = s.replace(k, v);
    }
    s
}

fn tr_en(key: &str) -> &'static str {
    match key {
        "st_unpaired" => "Not connected",
        "st_searching" => "Searching for display...",
        "st_connected" => "Connected · {ip}",
        "st_offline" => "Display offline · {ip}",
        "game_none" => "VALORANT is not running",
        "game_menu" => "VALORANT · In menus",
        "game_pregame" => "VALORANT · Agent select",
        "game_match" => "VALORANT · Match {a}:{e}",
        "live_disabled_board" => "Live Match screen is off: Display → Screens",
        "m_dashboard" => "Open CYD Desktop Hub",
        "m_open" => "Web Panel / OTA",
        "m_pair" => "Connect to display...",
        "m_autostart" => "Start with Windows",
        "m_live" => "Live match data",
        "sec_location" => "Location",
        "geo_hint" => "e.g. Kyiv, London",
        "geo_find" => "Find",
        "geo_searching" => "Searching...",
        "geo_fail" => "City lookup failed, check the internet connection",
        "tab_status" => "Overview",
        "tab_display" => "Display",
        "st_sub_ok" => "Sending data to the display",
        "st_sub_wait" => "Waiting for the display",
        "btn_web" => "Web Panel",
        "btn_feeds" => "Refresh",
        "feeds_ok" => "Refreshing weather, tickers & Valorant...",
        "btn_cal" => "Start",
        "cal_ok" => "Touch calibration started on display",
        "need_display" => "Connect the display over Wi-Fi to edit its settings.",
        "br_day" => "Brightness",
        "br_night" => "Brightness at night",
        "autodim" => "Auto-dim",
        "night_clock" => "Night Clock",
        "pc_off_clock" => "Night Clock when the PC is off",
        "pc_off_hint" => "Tap the display to wake it for 5 minutes",
        "rotation" => "Rotation",
        "theme" => "Theme",
        "sec_screens" => "Screens and order",
        "sec_tickers" => "Tickers",
        "sec_macros" => "Macros",
        "mac_toggle" => "Toggle",
        "mac_icon" => "Icon",
        "mac_color" => "Color",
        "sec_val_acc" => "Account",
        "val_region" => "Region",
        "val_key_kept" => "Saved (leave blank to keep)",
        "val_key" => "HenrikDev Key",
        "key_how" => "How to get a key",
        "key_1" => "1. Open the HenrikDev dashboard",
        "key_1_hint" => "Sign in with your Discord account",
        "key_1_btn" => "Open Dashboard",
        "key_2" => "2. Select API Keys in the sidebar",
        "key_2_hint" => "The key list and the new key form are there",
        "key_3" => "3. Fill out the Generate New Key form",
        "key_3_hint" => "Use case, for example: personal stats display",
        "key_4" => "4. Copy the key and paste it into the app",
        "key_4_hint" => "It starts with HDEV-. Then press Save Account",
        "val_save" => "Save Account",
        "val_saved" => "Account saved, refreshing stats...",
        "val_key_cleared" => "HenrikDev key removed",
        "sec_val_board" => "On the display",
        "val_auto" => "Switch screen when VALORANT starts",
        "val_enemy" => "Enemy ranks and K/D",
        "val_name" => "Name",
        "val_key_clear" => "Remove Key",
        "tick_examples" => "Examples:",
        "save_dirty" => "Unsaved changes",
        "save_quit" => "Unsaved changes. Quit again to lose them.",
        "save_close" => "Unsaved changes. Close again to lose them.",
        "save_btn" => "Save to Display",
        "save_discard" => "Discard",
        "save_ok" => "Saved to display",
        "save_offline" => "Display is offline, nothing saved",
        "save_reject" => "Display rejected the settings: check tickers and macro actions",
        "confirm" => "Sure?",
        "move_up" => "Move up",
        "move_down" => "Move down",
        "ico_pick" => "Choose...",
        "ico_clear" => "Remove",
        "ico_big" => "Image is too large (max 4 MB)",
        "ico_read" => "Could not read the file",
        "ico_decode" => "Could not open this image",
        "ico_ok" => "Image set for button #{n}",
        "ico_cleared" => "Image removed from button #{n}",
        "geo_empty" => "Enter a city",
        "geo_none" => "City not found, check the spelling",
        "dc_invalid" => "Check the Discord Client ID and Secret",
        "fw_ver" => "Display firmware v{v}",
        "sub_status" => "Connection and live data from this PC",
        "sub_display" => "What the display shows and how it looks",
        "sub_macros" => "Select a button to set it up",
        "sub_tickers" => "Four rates on the Tickers screen",
        "sub_val" => "Stats and live match on the display",
        "sub_dc" => "Mute and deafen Discord from macro buttons",
        "net" => "Network",
        "sec_actions" => "Maintenance",
        "sec_app" => "App",
        "act_feeds" => "Weather, tickers and Valorant",
        "act_feeds_hint" => "Refresh now instead of waiting",
        "act_cal" => "Touch calibration",
        "act_cal_hint" => "If taps land in the wrong place",
        "act_tray" => "Run in the background",
        "act_tray_hint" => "Closing the window also keeps the app in the tray",
        "act_logs_hint" => "Useful when something does not work",
        "btn_open" => "Open Folder",
        "btn_pair" => "Connect Display",
        "geo_city" => "City",
        "geo_about" => "Sets the weather and time zone",
        "sec_bright" => "Brightness",
        "autodim_hint" => "Follows the light in the room",
        "night_hint" => "A dim clock while it is dark",
        "mac_title" => "Button {n}",
        "mac_action" => "Action",
        "mac_cmd" => "Command",
        "mac_cmd_hint" => "For your own shortcut, e.g. hotkey:ctrl+m",
        "mac_toggle_hint" => "The button shows on and off states",
        "mac_image" => "Own image",
        "mac_image_hint" => "Replaces the icon",
        "mac_image_on" => "Shown instead of the icon",
        "tick_slot" => "Rate {n}",
        "val_auto_hint" => "Opens Valorant or Live Match by itself",
        "val_enemy_hint" => "On the Live Match screen",
        "dc_state" => "Connection",
        "d_select" => "Select",
        "d_selected" => "Selected",
        "d_code" => "Code from the display",
        "m_logs" => "Open log folder",
        "m_quit" => "Quit",
        "sec_telemetry" => "Live from this PC",
        "dc_off" => "Not configured (optional)",
        "dc_no_discord" => "Discord is not running",
        "dc_need_auth" => "Press Connect, then allow access in Discord",
        "dc_authorizing" => "Waiting for you to allow access in Discord...",
        "dc_ok" => "Connected · mic {mute} · sound {deaf}",
        "dc_error" => "Error: {err}",
        "dc_on" => "off",
        "dc_live" => "on",
        "dc_id" => "Client ID",
        "dc_secret" => "Client Secret",
        "dc_connect" => "Connect",
        "dc_disconnect" => "Disconnect",
        "btn_switch" => "Change Display",
        "btn_logs" => "Logs",
        "btn_hide" => "Hide to Tray",
        "btn_back" => "Back",
        "d_pair_title" => "Connect your display",
        "d_intro" => "Follow these two steps to pair this PC with your CYD Desktop Hub display.",
        "d_step1" => "1. Select your display",
        "d_step2" => "2. Show & enter the 4-digit code",
        "d_search" => "Scan",
        "d_searching" => "Scanning local network...",
        "d_found" => "Found {n} display(s) on your network.",
        "d_none" => "No display found. Check Wi-Fi or enter its IP above.",
        "d_manual" => "IP address",
        "d_show" => "Show code on display",
        "d_code_shown" => "Enter the 4-digit code currently shown on your display.",
        "d_autostart" => "Start with Windows",
        "d_connect" => "Connect",
        "d_wrong" => "Incorrect code. Check the display and try again.",
        "d_nocode" => "Click \"Show code on display\" first, then enter all 4 digits.",
        "d_expired" => "Code expired. Click \"Show code on display\" again.",
        "d_cooldown" => "Too many attempts, wait a moment and try again.",
        "d_unreach" => "Cannot reach display at {ip}.",
        "already" => "CYD Desktop Hub is already running in the system tray.",
        _ => "?",
    }
}

fn tr_uk(key: &str) -> Option<&'static str> {
    Some(match key {
        "st_unpaired" => "Не підключено",
        "st_searching" => "Пошук дисплея...",
        "st_connected" => "Підключено · {ip}",
        "st_offline" => "Дисплей офлайн · {ip}",
        "game_none" => "VALORANT не запущено",
        "game_menu" => "VALORANT · У меню",
        "game_pregame" => "VALORANT · Вибір агентів",
        "game_match" => "VALORANT · Матч {a}:{e}",
        "live_disabled_board" => "Екран Live-матчу вимкнено: Дисплей → Екрани",
        "m_dashboard" => "Відкрити CYD Desktop Hub",
        "m_open" => "Веб-панель / OTA",
        "m_pair" => "Підключити дисплей...",
        "m_autostart" => "Запускати з Windows",
        "m_live" => "Дані матчу наживо",
        "sec_location" => "Розташування",
        "geo_hint" => "напр. Київ, Львів",
        "geo_find" => "Знайти",
        "geo_searching" => "Пошук...",
        "geo_fail" => "Пошук міста не вдався, перевірте інтернет",
        "tab_status" => "Огляд",
        "tab_display" => "Дисплей",
        "st_sub_ok" => "Дані передаються на дисплей",
        "st_sub_wait" => "Очікування дисплея",
        "btn_web" => "Веб-панель",
        "btn_feeds" => "Оновити",
        "feeds_ok" => "Оновлюю погоду, курси й Valorant...",
        "btn_cal" => "Почати",
        "cal_ok" => "Калібрування запущено на дисплеї",
        "need_display" => "Підключіть дисплей через Wi-Fi, щоб змінювати його налаштування.",
        "br_day" => "Яскравість",
        "br_night" => "Яскравість уночі",
        "autodim" => "Автояскравість",
        "night_clock" => "Нічний годинник",
        "pc_off_clock" => "Нічний годинник, коли ПК вимкнено",
        "pc_off_hint" => "Торкніться екрана, щоб увімкнути його на 5 хвилин",
        "rotation" => "Поворот",
        "theme" => "Тема",
        "sec_screens" => "Екрани та порядок",
        "sec_tickers" => "Курси",
        "sec_macros" => "Макроси",
        "mac_toggle" => "Перемикач",
        "mac_icon" => "Іконка",
        "mac_color" => "Колір",
        "sec_val_acc" => "Акаунт",
        "val_region" => "Регіон",
        "val_key_kept" => "Збережено (порожнє = без змін)",
        "val_key" => "Ключ HenrikDev",
        "key_how" => "Як отримати ключ",
        "key_1" => "1. Відкрийте сайт HenrikDev",
        "key_1_hint" => "Увійдіть своїм акаунтом Discord",
        "key_1_btn" => "Відкрити сайт",
        "key_2" => "2. Виберіть API Keys у бічному меню",
        "key_2_hint" => "Там список ключів і форма для нового",
        "key_3" => "3. Заповніть форму Generate New Key",
        "key_3_hint" => "Мета, наприклад: personal stats display",
        "key_4" => "4. Скопіюйте ключ і вставте в застосунок",
        "key_4_hint" => "Починається з HDEV-. Потім натисніть «Зберегти акаунт»",
        "val_save" => "Зберегти акаунт",
        "val_saved" => "Акаунт збережено, оновлюю статистику...",
        "val_key_cleared" => "Ключ HenrikDev видалено",
        "sec_val_board" => "На дисплеї",
        "val_auto" => "Перемикати екран із запуском VALORANT",
        "val_enemy" => "Ранги й K/D суперників",
        "val_name" => "Ім'я",
        "val_key_clear" => "Видалити ключ",
        "tick_examples" => "Приклади:",
        "save_dirty" => "Є незбережені зміни",
        "save_quit" => "Є незбережені зміни. Ще раз «Вийти», щоб втратити їх.",
        "save_close" => "Є незбережені зміни. Закрийте ще раз, щоб втратити їх.",
        "save_btn" => "Зберегти на дисплей",
        "save_discard" => "Скасувати зміни",
        "save_ok" => "Збережено на дисплеї",
        "save_offline" => "Дисплей офлайн, зміни не збережено",
        "save_reject" => "Дисплей відхилив налаштування: перевірте курси й дії макросів",
        "confirm" => "Точно?",
        "move_up" => "Вище",
        "move_down" => "Нижче",
        "ico_pick" => "Обрати...",
        "ico_clear" => "Прибрати",
        "ico_big" => "Зображення завелике (макс. 4 МБ)",
        "ico_read" => "Не вдалося прочитати файл",
        "ico_decode" => "Не вдалося відкрити зображення",
        "ico_ok" => "Зображення встановлено для кнопки #{n}",
        "ico_cleared" => "Зображення прибрано з кнопки #{n}",
        "geo_empty" => "Введіть місто",
        "geo_none" => "Місто не знайдено, перевірте назву",
        "dc_invalid" => "Перевірте Client ID і Client Secret Discord",
        "fw_ver" => "Прошивка дисплея v{v}",
        "sub_status" => "Підключення та дані цього ПК",
        "sub_display" => "Що показує дисплей і який має вигляд",
        "sub_macros" => "Оберіть кнопку, щоб налаштувати її",
        "sub_tickers" => "Чотири курси на екрані «Курси»",
        "sub_val" => "Статистика й поточний матч на дисплеї",
        "sub_dc" => "Керування мікрофоном і звуком Discord з макросів",
        "net" => "Мережа",
        "sec_actions" => "Обслуговування",
        "sec_app" => "Застосунок",
        "act_feeds" => "Погода, курси й Valorant",
        "act_feeds_hint" => "Оновити зараз, не чекаючи",
        "act_cal" => "Калібрування сенсора",
        "act_cal_hint" => "Якщо дотики влучають не туди",
        "act_tray" => "Робота у фоні",
        "act_tray_hint" => "Закрите вікно теж лишає застосунок у треї",
        "act_logs_hint" => "Знадобляться, якщо щось не працює",
        "btn_open" => "Відкрити теку",
        "btn_pair" => "Підключити дисплей",
        "geo_city" => "Місто",
        "geo_about" => "Визначає погоду й часовий пояс",
        "sec_bright" => "Яскравість",
        "autodim_hint" => "За освітленням у кімнаті",
        "night_hint" => "Тьмяний годинник, коли темно",
        "mac_title" => "Кнопка {n}",
        "mac_action" => "Дія",
        "mac_cmd" => "Команда",
        "mac_cmd_hint" => "Для своєї комбінації, напр. hotkey:ctrl+m",
        "mac_toggle_hint" => "Кнопка показує стан: увімкнено чи вимкнено",
        "mac_image" => "Своє зображення",
        "mac_image_hint" => "Замінює іконку",
        "mac_image_on" => "Показується замість іконки",
        "tick_slot" => "Курс {n}",
        "val_auto_hint" => "Сам відкриє Valorant або «Матч наживо»",
        "val_enemy_hint" => "На екрані «Матч наживо»",
        "dc_state" => "Підключення",
        "d_select" => "Обрати",
        "d_selected" => "Обрано",
        "d_code" => "Код з дисплея",
        "m_logs" => "Відкрити теку логів",
        "m_quit" => "Вийти",
        "sec_telemetry" => "Показники ПК",
        "dc_off" => "Не налаштовано (опціонально)",
        "dc_no_discord" => "Discord не запущено",
        "dc_need_auth" => "Натисніть «Підключити» і дозвольте доступ у Discord",
        "dc_authorizing" => "Чекаю, поки ви дозволите доступ у Discord...",
        "dc_ok" => "Підключено · мікрофон {mute} · звук {deaf}",
        "dc_error" => "Помилка: {err}",
        "dc_on" => "вимк.",
        "dc_live" => "увімк.",
        "dc_id" => "Client ID",
        "dc_secret" => "Client Secret",
        "dc_connect" => "Підключити",
        "dc_disconnect" => "Відключити",
        "btn_switch" => "Змінити дисплей",
        "btn_logs" => "Логи",
        "btn_hide" => "Сховати в трей",
        "btn_back" => "Назад",
        "d_pair_title" => "Підключення дисплея",
        "d_intro" => "Виконайте два прості кроки, щоб прив'язати цей ПК до екрана CYD Desktop Hub.",
        "d_step1" => "1. Оберіть дисплей",
        "d_step2" => "2. Покажіть і введіть 4-значний код",
        "d_search" => "Пошук",
        "d_searching" => "Шукаю дисплей у локальній мережі...",
        "d_found" => "Знайдено дисплеїв у мережі: {n}.",
        "d_none" => "Дисплей не знайдено. Перевірте Wi-Fi або введіть IP вище.",
        "d_manual" => "IP-адреса",
        "d_show" => "Показати код на екрані",
        "d_code_shown" => "Введіть 4-значний код, що з'явився на екрані дисплея.",
        "d_autostart" => "Запускати разом із Windows",
        "d_connect" => "Підключити",
        "d_wrong" => "Неправильний код. Перевірте екран і спробуйте ще раз.",
        "d_nocode" => "Спочатку натисніть «Показати код на екрані» та введіть 4 цифри.",
        "d_expired" => "Код протерміновано. Натисніть «Показати код на екрані» ще раз.",
        "d_cooldown" => "Забагато спроб, зачекайте трохи й спробуйте ще раз.",
        "d_unreach" => "Не вдалося зв'язатися з екраном ({ip}).",
        "already" => "CYD Desktop Hub уже запущено у треї.",
        _ => return None,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_all_ui_keys_present_in_both_langs() {
        let keys = [
            "st_unpaired", "st_searching", "st_connected", "st_offline",
            "game_none", "game_menu", "game_pregame", "game_match",
            "live_disabled_board", "m_dashboard", "m_open", "m_pair",
            "m_autostart", "m_live", "m_logs", "m_quit", "sec_telemetry",
            "dc_off",
            "dc_no_discord", "dc_need_auth", "dc_authorizing", "dc_ok",
            "dc_error", "dc_on", "dc_live", "dc_id", "dc_secret",
            "dc_connect", "dc_disconnect", "btn_switch", "btn_logs",
            "btn_hide", "btn_back", "d_pair_title", "d_intro", "d_step1",
            "d_step2", "d_search", "d_searching", "d_found", "d_none",
            "d_manual", "d_show", "d_code_shown", "d_autostart", "d_connect",
            "d_wrong", "d_nocode", "d_expired", "d_cooldown", "d_unreach", "already",
            "sec_location", "geo_hint", "geo_find", "geo_searching", "geo_fail",
            "fw_ver", "sub_status", "sub_display", "sub_macros", "sub_tickers", "sub_val",
            "sub_dc", "net", "sec_actions", "sec_app", "act_feeds", "act_feeds_hint",
            "act_cal", "act_cal_hint", "act_tray", "act_tray_hint", "act_logs_hint", "btn_open",
            "btn_pair", "geo_city", "geo_about", "sec_bright", "autodim_hint", "night_hint",
            "mac_title", "mac_action", "mac_cmd", "mac_cmd_hint", "mac_toggle_hint", "mac_image",
            "mac_image_hint", "mac_image_on", "tick_slot", "val_auto_hint", "val_enemy_hint", "dc_state",
            "d_select", "d_selected", "d_code",
            "tab_status", "tab_display", "st_sub_ok", "st_sub_wait", "btn_web",
            "btn_feeds", "feeds_ok", "btn_cal", "cal_ok", "need_display", 
            "br_day", "br_night", "autodim", "night_clock", "pc_off_clock", "pc_off_hint", "rotation", "theme",
            "sec_screens", "sec_tickers", "sec_macros", "mac_toggle", "mac_icon",
            "mac_color", "sec_val_acc", "val_region", "val_key_kept", "val_key", "val_save",
            "val_saved", "val_key_cleared", "sec_val_board", "val_auto", "val_enemy", "val_name",
            "val_key_clear", "key_how", "key_1", "key_1_hint", "key_1_btn", "key_2", "key_2_hint",
            "key_3", "key_3_hint", "key_4", "key_4_hint", "tick_examples", "save_dirty", "save_quit", "save_close", "save_btn", "save_discard",
            "save_ok", "save_offline", "save_reject", "confirm", "move_up", "move_down",
            "ico_pick", "ico_clear", "ico_big", "ico_read", "ico_decode", "ico_ok",
            "ico_cleared", "geo_empty", "geo_none", "dc_invalid",
        ];
        for k in keys {
            assert_ne!(tr_en(k), "?", "missing EN key: {k}");
            assert!(tr_uk(k).is_some(), "missing UK key: {k}");
        }
    }
}
