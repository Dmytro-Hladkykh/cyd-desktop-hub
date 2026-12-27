//! Protocol checks. Alone they cover the Rust side; scripts/test_protocol_cross.py also runs them
//! against the C++ codec: frames for the board go out through CYD_PROTO_TO_BOARD, frames from it come in
//! through CYD_PROTO_TO_PC (one hex line per frame).

use crate::protocol_gen::*;

fn sample_settings() -> BoardSettings {
    let mut settings = BoardSettings {
        city: "Київ-Центр".into(),
        lat: 50.4501,
        lon: 30.5234,
        tz: "EET-2EEST,M3.5.0/3,M10.5.0/4".into(),
        brightness: 80,
        autodim: false,
        autoswitch: true,
        lang: 1,
        enemy_stats: false,
        rotation: 2,
        night_clock: false,
        pc_off_clock: true,
        night_brightness: 8,
        theme: 4,
        custom_colors: [0x11111B, 0x1E1E2E, 0xCDD6F4, 0x89B4FA, 0xF38BA8],
        screens: std::array::from_fn(|i| ScreenEntry { id: i as u8, on: i != 3 }),
        tickers: ["BTC".into(), "ETH".into(), "USD/UAH".into(), "EUR/USD".into()],
        macros: std::array::from_fn(|i| MacroSlot {
            action: if i == 0 { "sys:mic_mute".into() } else { format!("hotkey:f{}", i + 1) },
            icon: (i * 3) as u8,
            color: (i % 6) as u8,
            toggle: i % 2 == 0,
            has_icon: i == 5,
        }),
    };
    settings.screens.swap(1, 2);
    settings
}

fn to_board() -> Vec<ToBoard> {
    let settings = sample_settings();
    vec![
        ToBoard::PcUpdate(PcUpdate {
            cpu: 42.5, cpu_t: 61.0, cpu_t_approx: true, gpu: 77.25, gpu_t: 69.5, ram: 58.5,
            ram_gb: "18.7/32".into(), net_up: 123.4, net_down: 4567.8,
            flags: PC_FLAG_GAME_VAL | PC_FLAG_HAS_AUDIO | PC_FLAG_HAS_MIC | PC_FLAG_MIC_MUTED,
            live: Some(LiveData {
                pregame: false, map: "Ascent".into(), mode: "COMPETITIVE".into(), ally: 11, enemy: 9,
                players: vec![LivePlayer { agent: "Jett".into(), kd: 1.45, tier: 21, peak: 24, ally: true, me: true }],
            }),
            media: Some(MediaData { playing: true, title: "Трек Наживо".into(), artist: "Artist".into(), pos: 95, dur: 210 }),
        }),
        ToBoard::WeatherUpdate(WeatherUpdate {
            valid: true, temp: -3.5, feels: -7.0, humidity: 82, wind: 4.5, code: 71, is_day: false,
            days: [
                ForecastDay { wday: 1, code: 3, tmin: -5.0, tmax: 1.5 },
                ForecastDay { wday: 2, code: 61, tmin: -1.0, tmax: 4.0 },
                ForecastDay { wday: 3, code: 0, tmin: 0.0, tmax: 7.5 },
            ],
            error: String::new(),
        }),
        ToBoard::ValorantUpdate(ValorantUpdate {
            busy: false, configured: true, valid: true, rank: "ASCENDANT 2".into(), tier: 22, rr: 64,
            last_change: -18, has_matches: true, kd: 1.32, hs: 27.5, winrate: 56, sess_w: 3, sess_l: 2,
            sess_valid: true, sess_rr: 21, sess_rr_valid: true, act_delta: 145,
            last5: [1, 0, 1, 2, 1], rr_hist: vec![1810, 1835, 1817], error: String::new(),
        }),
        ToBoard::TickersUpdate(TickersUpdate {
            items: vec![
                TickerItem { id: "BTC".into(), valid: true, is_fiat: false, price: 98500.5, chg: 2.35, has_chg: true, hist: vec![95000.0, 97200.0, 98500.5] },
                TickerItem { id: "USD/UAH".into(), valid: true, is_fiat: true, price: 41.65, chg: 0.0, has_chg: false, hist: vec![] },
            ],
        }),
        ToBoard::SettingsPush(SettingsPush { preview: true, settings }),
        ToBoard::GetSettings,
        ToBoard::TriggerTouchCal,
        ToBoard::Slideshow(Slideshow { on: true, secs: 300 }),
        ToBoard::EcoflowSettings(EcoflowSettings {
            on: true, set_keys: true, host: 1, access: "test-access".into(), secret: "test-secret".into(), sn: "R331TEST0000001".into(),
        }),
        ToBoard::EcoflowUpdate(EcoflowUpdate {
            valid: true, online: true, soc: 87, in_w: 1200, out_w: 340, remain: -245, ac_w: 300, dc_w: 40, pv_w: 210, temp: -4,
            error: String::new(),
        }),
    ]
}

fn to_pc() -> Vec<ToPc> {
    let settings = sample_settings();
    vec![
        ToPc::BoardHello(BoardHello { proto: PROTO_VERSION, id: "aabbccddeeff".into(), fw: "3.0.0".into(), settings }),
        ToPc::SettingsAck(SettingsAck { ok: true }),
        ToPc::BoardCmd(BoardCmd { cmd: "refresh:val".into() }),
        ToPc::EcoflowInfo(EcoflowInfo { on: true, configured: false }),
    ]
}

#[test]
fn test_settings_layout_is_symmetric() {
    // SettingsPush = op, preview, settings; BoardHello ends with the same settings bytes.
    let settings = sample_settings();
    let push = encode_frame(&ToBoard::SettingsPush(SettingsPush { preview: false, settings: settings.clone() }));
    let mut hello = vec![OP_BOARD_HELLO, PROTO_VERSION, 0, 0];
    hello.extend_from_slice(&push[2..]);
    let want = ToPc::BoardHello(BoardHello { proto: PROTO_VERSION, settings, ..Default::default() });
    assert_eq!(decode_frame(&hello), Some(want));
    for n in 0..hello.len() {
        assert!(decode_frame(&hello[..n]).is_none(), "truncated to {n} bytes must fail");
    }
}

#[test]
fn test_cross_language_vectors() {
    let (Ok(out), Ok(inp)) = (std::env::var("CYD_PROTO_TO_BOARD"), std::env::var("CYD_PROTO_TO_PC")) else { return };
    let hex = |f: &ToBoard| encode_frame(f).iter().map(|b| format!("{b:02x}")).collect::<String>();
    std::fs::write(out, to_board().iter().map(hex).collect::<Vec<_>>().join("\n") + "\n").unwrap();

    let raw = std::fs::read_to_string(inp).expect("read C++ frames");
    let got: Vec<_> = raw
        .lines()
        .map(|l| (0..l.len()).step_by(2).map(|i| u8::from_str_radix(&l[i..i + 2], 16).unwrap()).collect::<Vec<u8>>())
        .map(|b| decode_frame(&b).expect("C++ frame must decode"))
        .collect();
    assert_eq!(got, to_pc());
}
