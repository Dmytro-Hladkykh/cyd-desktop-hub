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
    STRINGS.iter().find(|s| s.0 == key).map_or("?", |&(_, en, uk)| loc((en, uk)))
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

/// (key, EN, UK)
const STRINGS: &[(&str, &str, &str)] = &[
    ("st_unpaired", "Not connected", "Не підключено"),
    ("st_searching", "Searching for display...", "Пошук дисплея..."),
    ("st_connected", "Connected · {ip}", "Підключено · {ip}"),
    ("st_offline", "Display offline · {ip}", "Дисплей офлайн · {ip}"),
    ("game_none", "VALORANT is not running", "VALORANT не запущено"),
    ("game_menu", "VALORANT · In menus", "VALORANT · У меню"),
    ("game_pregame", "VALORANT · Agent select", "VALORANT · Вибір агентів"),
    ("game_match", "VALORANT · Match {a}:{e}", "VALORANT · Матч {a}:{e}"),
    ("live_disabled_board", "Live Match screen is off: Display → Screens", "Екран Live-матчу вимкнено: Дисплей → Екрани"),
    ("m_dashboard", "Open CYD Desktop Hub", "Відкрити CYD Desktop Hub"),
    ("m_open", "Web Panel / OTA", "Веб-панель / OTA"),
    ("m_pair", "Connect to display...", "Підключити дисплей..."),
    ("m_autostart", "Start with Windows", "Запускати з Windows"),
    ("m_live", "Live match data", "Дані матчу наживо"),
    ("sec_location", "Location", "Розташування"),
    ("geo_hint", "e.g. Kyiv, London", "напр. Київ, Львів"),
    ("geo_find", "Find", "Знайти"),
    ("geo_searching", "Searching...", "Пошук..."),
    ("geo_fail", "City lookup failed, check the internet connection", "Пошук міста не вдався, перевірте інтернет"),
    ("tab_status", "Overview", "Огляд"),
    ("tab_display", "Display", "Дисплей"),
    ("st_sub_ok", "Sending data to the display", "Дані передаються на дисплей"),
    ("st_sub_wait", "Waiting for the display", "Очікування дисплея"),
    ("btn_web", "Web Panel", "Веб-панель"),
    ("btn_feeds", "Refresh", "Оновити"),
    ("feeds_ok", "Refreshing weather, tickers & Valorant...", "Оновлюю погоду, курси й Valorant..."),
    ("btn_cal", "Start", "Почати"),
    ("cal_ok", "Touch calibration started on display", "Калібрування запущено на дисплеї"),
    ("need_display", "Connect the display over Wi-Fi to edit its settings.", "Підключіть дисплей через Wi-Fi, щоб змінювати його налаштування."),
    ("br_day", "Brightness", "Яскравість"),
    ("br_night", "Brightness at night", "Яскравість уночі"),
    ("autodim", "Auto-dim", "Автояскравість"),
    ("night_clock", "Night Clock", "Нічний годинник"),
    ("pc_off_clock", "Night Clock when the PC is off", "Нічний годинник, коли ПК вимкнено"),
    ("pc_off_hint", "Tap the display to wake it for 5 minutes", "Торкніться дисплея, щоб увімкнути його на 5 хвилин"),
    ("rotation", "Rotation", "Поворот"),
    ("theme", "Theme", "Тема"),
    ("sec_screens", "Screens and order", "Екрани та порядок"),
    ("slide", "Slideshow", "Слайдшоу"),
    ("slide_hint", "Switches the screens while the PC is connected. Applies at once", "Перемикає екрани, поки ПК підключено. Діє одразу"),
    ("slide_old", "Update the display firmware to 3.1 or newer", "Оновіть прошивку дисплея до 3.1 або новішої"),
    ("slide_time", "Time per screen", "Час на екран"),
    ("slide_time_hint", "A touch pauses the slideshow for at least 15 seconds", "Дотик зупиняє слайдшоу щонайменше на 15 секунд"),
    ("secs", " s", " с"),
    ("sec_tickers", "Tickers", "Курси"),
    ("sec_macros", "Macros", "Макроси"),
    ("mac_toggle", "Toggle", "Перемикач"),
    ("mac_icon", "Icon", "Іконка"),
    ("mac_color", "Color", "Колір"),
    ("sec_val_acc", "Account", "Акаунт"),
    ("val_region", "Region", "Регіон"),
    ("val_key_kept", "Saved (leave blank to keep)", "Збережено (порожнє = без змін)"),
    ("val_key", "HenrikDev Key", "Ключ HenrikDev"),
    ("key_how", "How to get a key", "Як отримати ключ"),
    ("key_1", "1. Open the HenrikDev dashboard", "1. Відкрийте сайт HenrikDev"),
    ("key_1_hint", "Sign in with your Discord account", "Увійдіть своїм акаунтом Discord"),
    ("key_1_btn", "Open Dashboard", "Відкрити сайт"),
    ("key_2", "2. Select API Keys in the sidebar", "2. Виберіть API Keys у бічному меню"),
    ("key_2_hint", "The key list and the new key form are there", "Там список ключів і форма для нового"),
    ("key_3", "3. Fill out the Generate New Key form", "3. Заповніть форму Generate New Key"),
    ("key_3_hint", "Use case, for example: personal stats display", "Мета, наприклад: personal stats display"),
    ("key_4", "4. Copy the key and paste it into the app", "4. Скопіюйте ключ і вставте в застосунок"),
    ("key_4_hint", "It starts with HDEV-. Then press Save Account", "Починається з HDEV-. Потім натисніть «Зберегти акаунт»"),
    ("val_save", "Save Account", "Зберегти акаунт"),
    ("val_saved", "Account saved, refreshing stats...", "Акаунт збережено, оновлюю статистику..."),
    ("val_key_cleared", "HenrikDev key removed", "Ключ HenrikDev видалено"),
    ("sec_val_board", "On the display", "На дисплеї"),
    ("val_auto", "Switch screen when VALORANT starts", "Перемикати екран із запуском VALORANT"),
    ("val_enemy", "Enemy ranks and K/D", "Ранги й K/D суперників"),
    ("val_name", "Name", "Ім'я"),
    ("val_key_clear", "Remove Key", "Видалити ключ"),
    ("save_dirty", "Unsaved changes", "Є незбережені зміни"),
    ("save_quit", "Unsaved changes. Quit again to lose them.", "Є незбережені зміни. Ще раз «Вийти», щоб втратити їх."),
    ("save_close", "Unsaved changes. Close again to lose them.", "Є незбережені зміни. Закрийте ще раз, щоб втратити їх."),
    ("save_btn", "Save to Display", "Зберегти на дисплей"),
    ("save_discard", "Discard", "Скасувати зміни"),
    ("save_ok", "Saved to display", "Збережено на дисплеї"),
    ("save_offline", "Display is offline, nothing saved", "Дисплей офлайн, зміни не збережено"),
    ("save_reject", "Display rejected the settings: check tickers and macro actions", "Дисплей відхилив налаштування: перевірте курси й дії макросів"),
    ("confirm", "Sure?", "Точно?"),
    ("move_up", "Move up", "Вище"),
    ("move_down", "Move down", "Нижче"),
    ("ico_pick", "Choose...", "Обрати..."),
    ("ico_clear", "Remove", "Прибрати"),
    ("ico_big", "Image is too large (max 4 MB)", "Зображення завелике (макс. 4 МБ)"),
    ("ico_read", "Could not read the file", "Не вдалося прочитати файл"),
    ("ico_decode", "Could not open this image", "Не вдалося відкрити зображення"),
    ("ico_ok", "Image set for button #{n}", "Зображення встановлено для кнопки #{n}"),
    ("ico_cleared", "Image removed from button #{n}", "Зображення прибрано з кнопки #{n}"),
    ("geo_empty", "Enter a city", "Введіть місто"),
    ("geo_none", "City not found, check the spelling", "Місто не знайдено, перевірте назву"),
    ("fw_ver", "Display firmware v{v}", "Прошивка дисплея v{v}"),
    ("sub_status", "Connection and live data from this PC", "Підключення та дані цього ПК"),
    ("sub_display", "What the display shows and how it looks", "Що показує дисплей і який має вигляд"),
    ("sub_macros", "Select a button to set it up", "Оберіть кнопку, щоб налаштувати її"),
    ("sub_tickers", "Four rates on the Tickers screen", "Чотири курси на екрані «Курси»"),
    ("sub_val", "Stats and live match on the display", "Статистика й поточний матч на дисплеї"),
    ("sub_dc", "Mute and deafen Discord from macro buttons", "Керування мікрофоном і звуком Discord з макросів"),
    ("net", "Network", "Мережа"),
    ("sec_actions", "Maintenance", "Обслуговування"),
    ("sec_app", "App", "Застосунок"),
    ("act_feeds", "Weather, tickers and Valorant", "Погода, курси й Valorant"),
    ("act_feeds_hint", "Refresh now instead of waiting", "Оновити зараз, не чекаючи"),
    ("act_cal", "Touch calibration", "Калібрування сенсора"),
    ("act_cal_hint", "If taps land in the wrong place", "Якщо дотики влучають не туди"),
    ("act_tray", "Run in the background", "Робота у фоні"),
    ("act_tray_hint", "Closing the window also keeps the app in the tray", "Закрите вікно теж лишає застосунок у треї"),
    ("act_logs_hint", "Useful when something does not work", "Знадобляться, якщо щось не працює"),
    ("btn_open", "Open Folder", "Відкрити теку"),
    ("btn_pair", "Connect Display", "Підключити дисплей"),
    ("geo_city", "City", "Місто"),
    ("geo_about", "Sets the weather and time zone", "Визначає погоду й часовий пояс"),
    ("sec_bright", "Brightness", "Яскравість"),
    ("autodim_hint", "Follows the light in the room", "За освітленням у кімнаті"),
    ("night_hint", "A dim clock while it is dark", "Тьмяний годинник, коли темно"),
    ("mac_title", "Button {n}", "Кнопка {n}"),
    ("mac_action", "Action", "Дія"),
    ("mac_cmd", "Command", "Команда"),
    ("mac_cmd_hint", "For your own shortcut, e.g. hotkey:ctrl+m", "Для своєї комбінації, напр. hotkey:ctrl+m"),
    ("mac_toggle_hint", "The button shows on and off states", "Кнопка показує стан: увімкнено чи вимкнено"),
    ("mac_image", "Own image", "Своє зображення"),
    ("mac_image_hint", "Replaces the icon", "Замінює іконку"),
    ("mac_image_on", "Shown instead of the icon", "Показується замість іконки"),
    ("tick_slot", "Rate {n}", "Курс {n}"),
    ("val_auto_hint", "Opens Valorant or Live Match by itself", "Сам відкриє Valorant або «Матч наживо»"),
    ("val_enemy_hint", "On the Live Match screen", "На екрані «Матч наживо»"),
    ("dc_state", "Connection", "Підключення"),
    ("d_select", "Select", "Обрати"),
    ("d_selected", "Selected", "Обрано"),
    ("d_code", "Code from the display", "Код з дисплея"),
    ("mac_none", "No action", "Без дії"),
    ("mac_cmd_bad", "Unknown command. Example: hotkey:ctrl+m or url:https://...", "Невідома команда. Приклад: hotkey:ctrl+m або url:https://..."),
    ("tick_bad", "Unknown rate, see the list below", "Невідомий курс, див. список нижче"),
    ("save_fix", "Not saved: fix the field marked in red", "Не збережено: виправте поле, позначене червоним"),
    ("need_power", "Check its power and Wi-Fi. It reconnects by itself.", "Перевірте його живлення й Wi-Fi. Він підключиться сам."),
    ("act_offline", "Available when the display is connected", "Доступно, коли дисплей підключено"),
    ("val_no_id", "Enter the name and the tag", "Введіть ім'я й тег"),
    ("val_no_key", "Enter the key", "Введіть ключ"),
    ("dc_bad_id", "At least 15 digits", "Щонайменше 15 цифр"),
    ("dc_no_secret", "Enter the Client Secret", "Введіть Client Secret"),
    ("btn_close", "Close", "Закрити"),
    ("dcg_how", "How to get these", "Де їх узяти"),
    ("dcg_1", "1. Create an app in the Discord portal", "1. Створіть застосунок на порталі Discord"),
    ("dcg_1_hint", "New Application, any name", "New Application, назва будь-яка"),
    ("dcg_2", "2. Open OAuth2 and copy the Client ID and Secret", "2. Відкрийте OAuth2 і скопіюйте Client ID та Secret"),
    ("dcg_2_hint", "The secret appears after Reset Secret", "Secret з'явиться після Reset Secret"),
    ("dcg_3", "3. Add a redirect there: http://localhost", "3. Там само додайте redirect: http://localhost"),
    ("dcg_3_hint", "Then press Save Changes", "Потім натисніть Save Changes"),
    ("dcg_4", "4. Paste both here and press Connect", "4. Вставте обидва сюди й натисніть «Підключити»"),
    ("dcg_4_hint", "Discord asks for access: allow it", "Discord запитає доступ: дозвольте"),
    ("m_logs", "Open log folder", "Відкрити теку логів"),
    ("m_quit", "Quit", "Вийти"),
    ("sec_telemetry", "Live from this PC", "Показники ПК"),
    ("dc_off", "Not configured (optional)", "Не налаштовано (опціонально)"),
    ("dc_no_discord", "Discord is not running", "Discord не запущено"),
    ("dc_need_auth", "Press Connect, then allow access in Discord", "Натисніть «Підключити» і дозвольте доступ у Discord"),
    ("dc_authorizing", "Waiting for you to allow access in Discord...", "Чекаю, поки ви дозволите доступ у Discord..."),
    ("dc_ok", "Connected · mic {mute} · sound {deaf}", "Підключено · мікрофон {mute} · звук {deaf}"),
    ("dc_error", "Error: {err}", "Помилка: {err}"),
    ("dc_on", "off", "вимк."),
    ("dc_live", "on", "увімк."),
    ("sub_eco", "Power station charge and load on the display", "Заряд і навантаження станції на дисплеї"),
    ("eco_state", "Station", "Станція"),
    ("eco_off", "Not configured (optional)", "Не налаштовано (опціонально)"),
    ("eco_no_display", "Waiting for the display", "Очікую на дисплей"),
    ("eco_old_fw", "Update the display firmware: Updates page", "Оновіть прошивку дисплея на сторінці «Оновлення»"),
    ("eco_wait", "Reading the station...", "Читаю дані станції..."),
    ("eco_ok", "{soc}% · in {in} W · out {out} W", "{soc}% · вхід {in} Вт · вихід {out} Вт"),
    ("eco_offline", "Offline, last known charge {soc}%", "Не в мережі, останній відомий заряд {soc}%"),
    ("eco_err_keys", "EcoFlow rejected the keys. Copy both again", "EcoFlow відхилив ключі. Скопіюйте обидва ще раз"),
    ("eco_err_sn", "Station not found in this account. Clear the serial number and connect again", "Станції немає в цьому акаунті. Зітріть серійний номер і підключіть знову"),
    ("eco_err_model", "This station model is not supported", "Ця модель станції не підтримується"),
    ("eco_err_net", "No connection to EcoFlow, trying again soon", "Немає зв'язку з EcoFlow, скоро спробую ще раз"),
    ("eco_sn", "Serial number", "Серійний номер"),
    ("eco_sn_hint", "Only needed with several stations", "Потрібен, лише якщо станцій кілька"),
    ("eco_sn_auto", "Found automatically", "Знайдеться сам"),
    ("eco_saved", "Keys saved, looking for the station...", "Ключі збережено, шукаю станцію..."),
    ("eco_screen", "EcoFlow screen", "Екран EcoFlow"),
    ("eco_screen_hint", "The last tab. Works with the PC off too", "Остання вкладка. Працює й без ПК"),
    ("ecg_how", "How to get the keys", "Як отримати ключі"),
    ("ecg_1", "1. Open the EcoFlow developer site", "1. Відкрийте сайт EcoFlow для розробників"),
    ("ecg_1_hint", "Sign in with the account from the EcoFlow app", "Увійдіть акаунтом із застосунку EcoFlow"),
    ("ecg_2", "2. Apply for access", "2. Подайте заявку на доступ"),
    ("ecg_2_hint", "Approval can take several days, watch your email", "Схвалення може тривати кілька днів, стежте за поштою"),
    ("ecg_3", "3. Create an Access Key and a Secret Key", "3. Створіть Access Key і Secret Key"),
    ("ecg_3_hint", "The station must be added to the same account", "Станцію має бути додано до того самого акаунта"),
    ("ecg_4", "4. Paste both here and press Connect", "4. Вставте обидва сюди й натисніть «Підключити»"),
    ("ecg_4_hint", "The keys are kept on this PC and on the display", "Ключі зберігаються на цьому ПК і на дисплеї"),
    ("dc_id", "Client ID", "Client ID"),
    ("dc_secret", "Client Secret", "Client Secret"),
    ("dc_connect", "Connect", "Підключити"),
    ("dc_disconnect", "Disconnect", "Відключити"),
    ("btn_switch", "Change Display", "Змінити дисплей"),
    ("btn_logs", "Logs", "Логи"),
    ("btn_hide", "Hide to Tray", "Сховати в трей"),
    ("btn_back", "Back", "Назад"),
    ("d_pair_title", "Connect your display", "Підключення дисплея"),
    ("d_intro", "Follow these two steps to pair this PC with your CYD Desktop Hub display.", "Виконайте два прості кроки, щоб прив'язати цей ПК до дисплея CYD Desktop Hub."),
    ("d_step1", "1. Select your display", "1. Оберіть дисплей"),
    ("d_step2", "2. Show & enter the 4-digit code", "2. Покажіть і введіть 4-значний код"),
    ("d_search", "Scan", "Пошук"),
    ("d_searching", "Scanning local network...", "Шукаю дисплей у локальній мережі..."),
    ("d_found", "Found {n} display(s) on your network.", "Знайдено дисплеїв у мережі: {n}."),
    ("d_none", "No display found. Check Wi-Fi or enter its IP above.", "Дисплей не знайдено. Перевірте Wi-Fi або введіть IP вище."),
    ("d_manual", "IP address", "IP-адреса"),
    ("d_show", "Show code on display", "Показати код на дисплеї"),
    ("d_code_shown", "Enter the 4-digit code currently shown on your display.", "Введіть 4-значний код, що з'явився на дисплеї."),
    ("d_autostart", "Start with Windows", "Запускати разом із Windows"),
    ("d_connect", "Connect", "Підключити"),
    ("d_wrong", "Incorrect code. Check the display and try again.", "Неправильний код. Звірте його з дисплеєм і спробуйте ще раз."),
    ("d_nocode", "Click \"Show code on display\" first, then enter all 4 digits.", "Спочатку натисніть «Показати код на дисплеї» та введіть 4 цифри."),
    ("d_expired", "Code expired. Click \"Show code on display\" again.", "Код протерміновано. Натисніть «Показати код на дисплеї» ще раз."),
    ("d_cooldown", "Too many attempts, wait a moment and try again.", "Забагато спроб, зачекайте трохи й спробуйте ще раз."),
    ("d_unreach", "Cannot reach display at {ip}.", "Не вдалося зв'язатися з дисплеєм ({ip})."),
    ("already", "CYD Desktop Hub is already running in the system tray.", "CYD Desktop Hub уже запущено у треї."),
    ("nav_integrations", "INTEGRATIONS", "ІНТЕГРАЦІЇ"),
    ("tick_quick", "Quick pick", "Швидкий вибір"),
    ("tick_quick_hint", "Click to fill the selected slot", "Натисніть, щоб заповнити обраний слот"),
    ("tick_crypto", "Crypto", "Крипто"),
    ("tick_fx", "FX", "Валюта"),
    ("tick_invalid", "Invalid", "Помилка"),
    ("btn_show", "Show", "Показати"),
    ("btn_hide_key", "Hide", "Сховати"),
    ("go_display", "Open Display →", "Відкрити Дисплей →"),
    ("tab_updates", "Updates", "Оновлення"),
    ("sub_updates", "GitHub Releases updates for the Windows app and display firmware", "Оновлення з GitHub Releases для застосунку Windows і прошивки дисплея"),
    ("upd_sec_latest", "GitHub Releases", "GitHub Releases"),
    ("upd_checking", "Checking for updates...", "Перевіряю оновлення..."),
    ("upd_check_err", "Could not check for updates", "Не вдалося перевірити оновлення"),
    ("upd_latest_ver", "Latest release: v{v}", "Останній реліз: v{v}"),
    ("upd_not_checked", "Not checked yet", "Ще не перевірялось"),
    ("upd_check_btn", "Check Now", "Перевірити"),
    ("upd_sec_app", "Windows App", "Застосунок Windows"),
    ("upd_sec_fw", "Display Firmware", "Прошивка дисплея"),
    ("upd_cur_ver", "Installed: v{v}", "Встановлено: v{v}"),
    ("upd_fw_offline", "Display version unknown", "Версія дисплея невідома"),
    ("upd_avail", "Update available: v{v}", "Доступне оновлення: v{v}"),
    ("upd_current", "Up to date", "Встановлено останню версію"),
    ("upd_unknown", "Check for updates first", "Спочатку перевірте оновлення"),
    ("upd_op_dl", "Downloading...", "Завантаження..."),
    ("upd_op_ver", "Verifying SHA-256...", "Перевірка SHA-256..."),
    ("upd_op_flash", "Flashing over Wi-Fi...", "Прошивка через Wi-Fi..."),
    ("upd_op_reboot", "Display is rebooting...", "Дисплей перезавантажується..."),
    ("upd_op_restart", "Restarting app...", "Перезапуск застосунку..."),
    ("upd_op_done", "Updated", "Оновлено"),
    ("upd_btn_app", "Update App", "Оновити застосунок"),
    ("upd_btn_fw", "Update Firmware", "Оновити прошивку"),
    ("upd_variant", "Board revision", "Ревізія плати"),
    ("upd_variant_auto", "Detected automatically", "Визначено автоматично"),
];

#[cfg(test)]
mod tests {
    use super::*;

    /// tr() answers "?" for an unknown key, so look the keys up in the sources that use them.
    #[test]
    fn test_used_keys_exist() {
        for src in [include_str!("ui.rs"), include_str!("tray.rs"), include_str!("utils.rs"), include_str!("main.rs")] {
            for call in ["tr(\"", "tr_fmt(\""] {
                for rest in src.split(call).skip(1) {
                    let key = rest.split('"').next().unwrap();
                    assert!(STRINGS.iter().any(|s| s.0 == key), "missing key: {key}");
                }
            }
        }
    }
}
