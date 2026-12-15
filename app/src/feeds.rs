//! Hybrid PC-side external API feeds (Weather, Crypto/FX Tickers, VALORANT stats).
//! Runs with full system TLS on the PC and pushes compact JSON payloads over WebSocket to the ESP32.

use std::time::{Duration, SystemTime, UNIX_EPOCH};

use serde_json::{json, Value};

use crate::utils::{parse_iso_ts, USER_AGENT};

const OPEN_METEO_HOST: &str = "https://api.open-meteo.com";
const GEOCODE_HOST: &str = "https://geocoding-api.open-meteo.com";
const COINGECKO_HOST: &str = "https://api.coingecko.com";
const BINANCE_HOST: &str = "https://api.binance.com";
const FX_HOST: &str = "https://open.er-api.com";
const FX_FALLBACK_HOST: &str = "https://cdn.jsdelivr.net";
const HENRIK_HOST: &str = "https://api.henrikdev.xyz";
const RR_HIST_LEN: usize = 20;
const TICKER_HIST_LEN: usize = 24;

const CRYPTO_MAP: &[(&str, &str)] = &[
    ("BTC", "bitcoin"),
    ("ETH", "ethereum"),
    ("SOL", "solana"),
    ("TON", "the-open-network"),
    ("BNB", "binancecoin"),
    ("XRP", "ripple"),
    ("DOGE", "dogecoin"),
    ("LTC", "litecoin"),
    ("ADA", "cardano"),
    ("AVAX", "avalanche-2"),
    ("DOT", "polkadot"),
    ("LINK", "chainlink"),
    ("POL", "polygon-ecosystem-token"),
    ("SUI", "sui"),
    ("ARB", "arbitrum"),
    ("OP", "optimism"),
    ("NEAR", "near"),
    ("TRX", "tron"),
];

pub struct FeedClient {
    http: ureq::Agent,
}

impl FeedClient {
    pub fn new() -> Self {
        let http = ureq::AgentBuilder::new()
            .timeout_connect(Duration::from_secs(6))
            .timeout_read(Duration::from_secs(12))
            .user_agent(USER_AGENT)
            .build();
        Self { http }
    }

    fn get_json(&self, url: &str, auth: Option<&str>) -> Result<Value, (i32, String)> {
        let mut req = self.http.get(url).set("Accept", "application/json");
        if let Some(tok) = auth {
            if !tok.is_empty() {
                req = req.set("Authorization", tok);
            }
        }
        match req.call() {
            Ok(r) => r.into_json::<Value>().map_err(|e| (200, e.to_string())),
            Err(ureq::Error::Status(code, _)) => Err((code as i32, format!("HTTP {code}"))),
            Err(e) => Err((-1, e.to_string())),
        }
    }

    /// City name (any language) -> normalized name, coordinates and a POSIX TZ for the board's NTP clock.
    pub fn geocode(&self, city: &str, lang: &str) -> Result<Option<GeoHit>, String> {
        let url = format!("{GEOCODE_HOST}/v1/search?name={}&count=1&language={lang}&format=json", url_encode(city.trim()));
        let doc = self.get_json(&url, None).map_err(|(_, e)| e)?;
        let hit = doc.get("results").and_then(|r| r.get(0));
        let Some(hit) = hit else { return Ok(None) };
        let s = |k: &str| hit.get(k).and_then(|v| v.as_str()).unwrap_or("").to_string();
        let (lat, lon) = match (hit.get("latitude").and_then(|v| v.as_f64()), hit.get("longitude").and_then(|v| v.as_f64())) {
            (Some(a), Some(b)) => (a, b),
            _ => return Ok(None),
        };
        let iana = s("timezone");
        let tz = match iana_to_posix(&iana) {
            Some(p) => p.to_string(),
            None => {
                // No DST rule known: use the zone's current UTC offset from the forecast API.
                let u = format!("{OPEN_METEO_HOST}/v1/forecast?latitude={lat:.4}&longitude={lon:.4}&timezone=auto&forecast_days=1");
                let off = self.get_json(&u, None).ok().and_then(|d| d.get("utc_offset_seconds").and_then(|v| v.as_i64())).unwrap_or(0);
                posix_fixed(off)
            }
        };
        Ok(Some(GeoHit { name: s("name"), country: s("country"), lat, lon, tz, iana }))
    }

    pub fn fetch_weather(&self, lat: f64, lon: f64) -> Value {
        let url = format!(
            "{OPEN_METEO_HOST}/v1/forecast?latitude={lat:.4}&longitude={lon:.4}\
             &current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m,is_day\
             &daily=weather_code,temperature_2m_max,temperature_2m_min\
             &timezone=auto&forecast_days=4&wind_speed_unit=ms"
        );
        match self.get_json(&url, None) {
            Ok(doc) => parse_weather(&doc),
            Err((code, _)) => json!({"t": "weather", "valid": false, "error": http_err_text(code, "Weather")}),
        }
    }

    pub fn fetch_tickers(&self, tickers: &[String]) -> Value {
        let mut cg_ids: Vec<&str> = Vec::new();
        let mut need_fiat = false;
        for tk in tickers.iter().take(4) {
            if let Some(cg) = crypto_gecko_id(tk) {
                if !cg_ids.contains(&cg) {
                    cg_ids.push(cg);
                }
            } else if tk.contains('/') {
                need_fiat = true;
            }
        }

        let mut items: Vec<Value> = tickers
            .iter()
            .take(4)
            .map(|id| {
                json!({
                    "id": id,
                    "valid": false,
                    "fiat": id.contains('/'),
                    "price": 0.0,
                    "chg": 0.0,
                    "has_chg": false,
                    "hist": [],
                })
            })
            .collect();

        if !cg_ids.is_empty() {
            let url = format!(
                "{COINGECKO_HOST}/api/v3/coins/markets?vs_currency=usd&ids={}&sparkline=true&price_change_percentage=24h",
                cg_ids.join(",")
            );
            let mut crypto_ok = false;
            if let Ok(Value::Array(arr)) = self.get_json(&url, None) {
                for obj in arr {
                    let cg_id = obj.get("id").and_then(|v| v.as_str()).unwrap_or("");
                    let price = obj.get("current_price").and_then(|v| v.as_f64()).unwrap_or(0.0);
                    let chg = obj.get("price_change_percentage_24h").and_then(|v| v.as_f64());
                    let sp = obj
                        .get("sparkline_in_7d")
                        .and_then(|v| v.get("price"))
                        .and_then(|v| v.as_array());
                    let hist: Vec<f64> = sp
                        .filter(|a| a.len() >= 2)
                        .map(|a| {
                            let total = a.len();
                            let n = total.min(TICKER_HIST_LEN);
                            (0..n)
                                .map(|k| {
                                    let idx = if n > 1 { k * (total - 1) / (n - 1) } else { 0 };
                                    a[idx].as_f64().filter(|v| v.is_finite()).unwrap_or(price)
                                })
                                .collect()
                        })
                        .unwrap_or_default();
                    for item in &mut items {
                        let id = item["id"].as_str().unwrap_or("");
                        if crypto_gecko_id(id) == Some(cg_id) && price.is_finite() && price > 0.0 {
                            item["valid"] = json!(true);
                            item["price"] = json!(price);
                            item["chg"] = json!(chg.filter(|v| v.is_finite()).unwrap_or(0.0));
                            item["has_chg"] = json!(chg.is_some());
                            item["hist"] = json!(hist);
                            crypto_ok = true;
                        }
                    }
                }
            }

            if !crypto_ok {
                let mut syms: Vec<String> = Vec::new();
                for tk in tickers.iter().take(4) {
                    if crypto_gecko_id(tk).is_some() {
                        let sym = format!("\"{tk}USDT\"");
                        if !syms.contains(&sym) {
                            syms.push(sym);
                        }
                    }
                }
                let q = url_encode(&format!("[{}]", syms.join(",")));
                let url = format!("{BINANCE_HOST}/api/v3/ticker/24hr?symbols={q}");
                if let Ok(Value::Array(arr)) = self.get_json(&url, None) {
                    for obj in arr {
                        let bs = obj.get("symbol").and_then(|v| v.as_str()).unwrap_or("");
                        let price: f64 = obj.get("lastPrice").and_then(|v| v.as_str()).unwrap_or("0").parse().unwrap_or(0.0);
                        let chg: f64 = obj.get("priceChangePercent").and_then(|v| v.as_str()).unwrap_or("0").parse().unwrap_or(0.0);
                        for item in &mut items {
                            let want = format!("{}USDT", item["id"].as_str().unwrap_or(""));
                            if want.eq_ignore_ascii_case(bs) && price.is_finite() && price > 0.0 {
                                item["valid"] = json!(true);
                                item["price"] = json!(price);
                                item["chg"] = json!(if chg.is_finite() { chg } else { 0.0 });
                                item["has_chg"] = json!(true);
                            }
                        }
                    }
                }
            }
        }

        if need_fiat {
            let mut fiat_ok = false;
            if let Ok(doc) = self.get_json(&format!("{FX_HOST}/v6/latest/USD"), None) {
                fiat_ok = apply_fiat_rates(&doc, "rates", false, &mut items);
            }
            if !fiat_ok {
                let url = format!("{FX_FALLBACK_HOST}/npm/@fawazahmed0/currency-api@latest/v1/currencies/usd.min.json");
                if let Ok(doc) = self.get_json(&url, None) {
                    let _ = apply_fiat_rates(&doc, "usd", true, &mut items);
                }
            }
        }

        json!({"t": "tickers", "items": items})
    }

    pub fn fetch_valorant(&self, region: &str, name: &str, tag: &str, api_key: &str) -> Value {
        let name = name.trim();
        let tag = tag.trim().trim_start_matches('#');
        let api_key = api_key.trim();
        if name.is_empty() || tag.is_empty() || api_key.is_empty() {
            return json!({"t": "val", "cfg": false, "valid": false});
        }
        let reg = if ["eu", "na", "ap", "kr", "latam", "br"].contains(&region) { region } else { "eu" };
        let enc_name = url_encode(name);
        let enc_tag = url_encode(tag);

        let mmr_url = format!("{HENRIK_HOST}/valorant/v2/mmr/{reg}/{enc_name}/{enc_tag}");
        let mmr_doc = match self.get_json(&mmr_url, Some(api_key)) {
            Ok(d) => d,
            Err((code, _)) => {
                return json!({"t": "val", "cfg": true, "valid": false, "error": http_err_text(code, "MMR")});
            }
        };
        let Some(cur) = mmr_doc.get("data").and_then(|d| d.get("current_data")) else {
            return json!({"t": "val", "cfg": true, "valid": false, "error": "MMR parse error"});
        };
        if cur.is_null() {
            return json!({"t": "val", "cfg": true, "valid": false, "error": "MMR parse error"});
        }

        let rank = cur.get("currenttierpatched").and_then(|v| v.as_str()).unwrap_or("Unrated").to_ascii_uppercase();
        let tier = cur.get("currenttier").and_then(|v| v.as_i64()).unwrap_or(0);
        let rr = cur.get("ranking_in_tier").and_then(|v| v.as_i64()).unwrap_or(0);
        let last_change = cur.get("mmr_change_to_last_game").and_then(|v| v.as_i64()).unwrap_or(0);

        let day_start = local_day_start_unix();
        let mut has_matches = false;
        let mut kd = 0.0f64;
        let mut hs = 0.0f64;
        let mut wr = 0i64;
        let mut sw = 0i64;
        let mut sl = 0i64;
        let mut last5 = [-1i64; 5];
        let mut err_str = String::new();

        let match_url = format!("{HENRIK_HOST}/valorant/v1/stored-matches/{reg}/{enc_name}/{enc_tag}?mode=competitive&size=10");
        let match_res = self.get_json(&match_url, Some(api_key));
        let skip_hist = matches!(match_res, Err((429, _)));
        match match_res {
            Ok(doc) => {
                let mut kills = 0i64;
                let mut deaths = 0i64;
                let mut hshots = 0i64;
                let mut shots = 0i64;
                let mut wins = 0i64;
                let mut games = 0i64;
                let mut results: Vec<i64> = Vec::new();
                if let Some(arr) = doc.get("data").and_then(|d| d.as_array()) {
                    for m in arr {
                        let Some(st) = m.get("stats").and_then(|s| s.as_object()) else { continue };
                        let team = st.get("team").and_then(|v| v.as_str()).unwrap_or("");
                        let red = m.get("teams").and_then(|t| t.get("red")).and_then(|v| v.as_i64()).unwrap_or(-1);
                        let blue = m.get("teams").and_then(|t| t.get("blue")).and_then(|v| v.as_i64()).unwrap_or(-1);
                        let res = if red >= 0 && blue >= 0 {
                            if red == blue {
                                2
                            } else if team.eq_ignore_ascii_case("red") {
                                if red > blue { 1 } else { 0 }
                            } else if team.eq_ignore_ascii_case("blue") {
                                if blue > red { 1 } else { 0 }
                            } else {
                                2
                            }
                        } else {
                            2
                        };
                        kills += st.get("kills").and_then(|v| v.as_i64()).unwrap_or(0);
                        deaths += st.get("deaths").and_then(|v| v.as_i64()).unwrap_or(0);
                        let h = st.get("shots").and_then(|s| s.get("head")).and_then(|v| v.as_i64())
                            .unwrap_or_else(|| st.get("headshots").and_then(|v| v.as_i64()).unwrap_or(0));
                        let b = st.get("shots").and_then(|s| s.get("body")).and_then(|v| v.as_i64())
                            .unwrap_or_else(|| st.get("bodyshots").and_then(|v| v.as_i64()).unwrap_or(0));
                        let l = st.get("shots").and_then(|s| s.get("leg")).and_then(|v| v.as_i64())
                            .unwrap_or_else(|| st.get("legshots").and_then(|v| v.as_i64()).unwrap_or(0));
                        hshots += h;
                        shots += h + b + l;
                        games += 1;
                        if res == 1 { wins += 1; }
                        results.push(res);
                        let ts = parse_iso_ts(m.get("meta").and_then(|x| x.get("started_at")).and_then(|v| v.as_str()).unwrap_or("")) as i64;
                        if day_start > 0 && ts >= day_start {
                            if res == 1 { sw += 1; } else if res == 0 { sl += 1; }
                        }
                    }
                }
                has_matches = games > 0;
                kd = if deaths > 0 { kills as f64 / deaths as f64 } else { kills as f64 };
                hs = if shots > 0 { 100.0 * hshots as f64 / shots as f64 } else { 0.0 };
                wr = if games > 0 { (100.0 * wins as f64 / games as f64).round() as i64 } else { 0 };
                for (i, slot) in last5.iter_mut().enumerate() {
                    let src = 4 - i;
                    *slot = results.get(src).copied().unwrap_or(-1);
                }
            }
            Err((code, _)) => {
                err_str = http_err_text(code, "Matches");
            }
        }

        let mut rr_hist: Vec<i64> = Vec::new();
        let mut act_delta = 0i64;
        let mut srr = 0i64;
        let mut srr_valid = false;
        if !skip_hist {
            let hist_url = format!("{HENRIK_HOST}/valorant/v1/mmr-history/{reg}/{enc_name}/{enc_tag}");
            if let Ok(doc) = self.get_json(&hist_url, Some(api_key)) {
                let mut rev_elo: Vec<i64> = Vec::new();
                let mut act_season: Option<String> = None;
                let mut hist_w = 0i64;
                let mut hist_l = 0i64;
                if let Some(arr) = doc.get("data").and_then(|d| d.as_array()) {
                    for e in arr {
                        let chg = e.get("mmr_change_to_last_game").and_then(|v| v.as_i64()).unwrap_or(0);
                        let ts = e.get("date_raw").and_then(|v| v.as_i64()).unwrap_or(0);
                        if day_start > 0 && ts >= day_start {
                            srr += chg;
                            if chg > 0 { hist_w += 1; } else if chg < 0 { hist_l += 1; }
                        }
                        let sid = e.get("season_id").and_then(|v| v.as_str()).unwrap_or("");
                        if act_season.is_none() && !sid.is_empty() {
                            act_season = Some(sid.to_string());
                        }
                        let same_act = act_season.as_deref().map_or(true, |a| sid.is_empty() || sid == a);
                        let elo = e.get("elo").and_then(|v| v.as_i64()).unwrap_or(0);
                        if same_act && elo > 0 && rev_elo.len() < RR_HIST_LEN {
                            rev_elo.push(elo.clamp(0, 30000));
                            act_delta += chg;
                        }
                    }
                }
                rev_elo.reverse();
                rr_hist = rev_elo;
                if day_start > 0 && (hist_w + hist_l) > (sw + sl) {
                    sw = hist_w;
                    sl = hist_l;
                }
                srr_valid = day_start > 0;
            }
        }

        json!({
            "t": "val",
            "cfg": true,
            "valid": true,
            "rank": rank,
            "tier": tier,
            "rr": rr,
            "last_change": last_change,
            "has_matches": has_matches,
            "kd": (kd * 100.0).round() / 100.0,
            "hs": (hs * 10.0).round() / 10.0,
            "wr": wr,
            "sw": sw,
            "sl": sl,
            "svalid": day_start > 0,
            "srr": srr,
            "srr_valid": srr_valid,
            "act_delta": act_delta.clamp(-9999, 9999),
            "last5": last5,
            "rr_hist": rr_hist,
            "error": err_str,
        })
    }
}

fn crypto_gecko_id(sym: &str) -> Option<&'static str> {
    CRYPTO_MAP.iter().find(|(k, _)| *k == sym).map(|(_, v)| *v)
}

#[derive(Debug, Clone)]
pub struct GeoHit {
    pub name: String,
    pub country: String,
    pub lat: f64,
    pub lon: f64,
    pub tz: String,
    pub iana: String,
}

// ponytail: hand-kept DST table for common zones; anything else gets a fixed offset (no DST switch).
// Upgrade path: embed a full IANA->POSIX table if users outside these zones report clock drift by 1h.
fn iana_to_posix(iana: &str) -> Option<&'static str> {
    const EET: &[&str] = &["Kyiv", "Kiev", "Uzhgorod", "Zaporozhye", "Riga", "Tallinn", "Vilnius", "Helsinki", "Sofia", "Bucharest", "Athens", "Mariehamn"];
    const CET: &[&str] = &[
        "Warsaw", "Berlin", "Paris", "Rome", "Madrid", "Vienna", "Prague", "Budapest", "Amsterdam", "Brussels", "Stockholm", "Oslo",
        "Copenhagen", "Zurich", "Bratislava", "Ljubljana", "Zagreb", "Belgrade", "Luxembourg", "Monaco", "Malta", "Andorra",
        "Sarajevo", "Skopje", "Podgorica", "Tirane", "Vaduz", "Gibraltar", "San_Marino", "Vatican", "Busingen",
    ];
    const UK: &[&str] = &["London", "Dublin", "Guernsey", "Jersey", "Isle_of_Man"];
    let (region, city) = iana.split_once('/').unwrap_or(("", iana));
    Some(match (region, city) {
        ("Europe", c) if EET.contains(&c) => "EET-2EEST,M3.5.0/3,M10.5.0/4",
        ("Asia", "Nicosia") | ("Asia", "Famagusta") => "EET-2EEST,M3.5.0/3,M10.5.0/4",
        ("Europe", c) if CET.contains(&c) => "CET-1CEST,M3.5.0,M10.5.0/3",
        ("Europe", c) if UK.contains(&c) => "GMT0BST,M3.5.0/1,M10.5.0",
        ("Europe", "Lisbon") | ("Atlantic", "Canary") | ("Atlantic", "Madeira") | ("Atlantic", "Faroe") => "WET0WEST,M3.5.0/1,M10.5.0",
        ("America", "New_York" | "Detroit" | "Toronto" | "Montreal") => "EST5EDT,M3.2.0,M11.1.0",
        ("America", "Chicago" | "Winnipeg") => "CST6CDT,M3.2.0,M11.1.0",
        ("America", "Denver" | "Edmonton" | "Boise") => "MST7MDT,M3.2.0,M11.1.0",
        ("America", "Los_Angeles" | "Vancouver") => "PST8PDT,M3.2.0,M11.1.0",
        ("Australia", "Sydney" | "Melbourne" | "Canberra" | "Hobart") => "AEST-10AEDT,M10.1.0,M4.1.0/3",
        _ => return None,
    })
}

/// POSIX TZ with a fixed offset; POSIX inverts the sign (UTC+5:30 -> "<+0530>-5:30").
fn posix_fixed(off_sec: i64) -> String {
    let a = off_sec.abs();
    let (h, m) = (a / 3600, (a % 3600) / 60);
    let name = format!("<{}{h:02}{m:02}>", if off_sec < 0 { '-' } else { '+' });
    let sign = if off_sec > 0 { "-" } else { "" };
    if m == 0 { format!("{name}{sign}{h}") } else { format!("{name}{sign}{h}:{m:02}") }
}

fn url_encode(s: &str) -> String {
    const HEX: &[u8; 16] = b"0123456789ABCDEF";
    let mut out = String::with_capacity(s.len() * 3);
    for &b in s.as_bytes() {
        if b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_' | b'.' | b'~') {
            out.push(b as char);
        } else {
            out.push('%');
            out.push(HEX[(b >> 4) as usize] as char);
            out.push(HEX[(b & 15) as usize] as char);
        }
    }
    out
}

fn http_err_text(code: i32, kind: &str) -> String {
    match code {
        401 | 403 => "API key rejected".into(),
        404 => "Player not found".into(),
        408 => "API timeout".into(),
        429 => "Rate limited".into(),
        200 => format!("{kind} parse error"),
        _ => format!("{kind} error {code}"),
    }
}

fn weekday_from_iso(iso: &str) -> i32 {
    let mut parts = iso.split('-');
    let (Some(ys), Some(ms), Some(ds)) = (parts.next(), parts.next(), parts.next()) else { return -1 };
    let (Ok(mut y), Ok(m), Ok(d)) = (ys.parse::<i32>(), ms.parse::<i32>(), ds.parse::<i32>()) else { return -1 };
    if y < 1 || !(1..=12).contains(&m) || !(1..=31).contains(&d) {
        return -1;
    }
    const T: [i32; 12] = [0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4];
    if m < 3 {
        y -= 1;
    }
    (y + y / 4 - y / 100 + y / 400 + T[(m - 1) as usize] + d).rem_euclid(7)
}

pub fn parse_weather(doc: &Value) -> Value {
    let Some(cur) = doc.get("current").and_then(|v| v.as_object()) else {
        return json!({"t": "weather", "valid": false, "error": "Weather parse error"});
    };
    let daily = doc.get("daily");
    let mut days = Vec::with_capacity(3);
    for i in 1..=3 {
        let iso = daily.and_then(|d| d.get("time")).and_then(|a| a.get(i)).and_then(|v| v.as_str()).unwrap_or("");
        days.push(json!({
            "wday": weekday_from_iso(iso),
            "code": daily.and_then(|d| d.get("weather_code")).and_then(|a| a.get(i)).and_then(|v| v.as_i64()).unwrap_or(0),
            "tmax": daily.and_then(|d| d.get("temperature_2m_max")).and_then(|a| a.get(i)).and_then(|v| v.as_f64()).unwrap_or(0.0),
            "tmin": daily.and_then(|d| d.get("temperature_2m_min")).and_then(|a| a.get(i)).and_then(|v| v.as_f64()).unwrap_or(0.0),
        }));
    }
    json!({
        "t": "weather",
        "valid": true,
        "temp": cur.get("temperature_2m").and_then(|v| v.as_f64()).unwrap_or(0.0),
        "feels": cur.get("apparent_temperature").and_then(|v| v.as_f64()).unwrap_or(0.0),
        "humidity": cur.get("relative_humidity_2m").and_then(|v| v.as_i64()).unwrap_or(0),
        "wind": cur.get("wind_speed_10m").and_then(|v| v.as_f64()).unwrap_or(0.0),
        "code": cur.get("weather_code").and_then(|v| v.as_i64()).unwrap_or(0),
        "is_day": cur.get("is_day").and_then(|v| v.as_i64()).unwrap_or(1) == 1,
        "days": days,
        "error": "",
    })
}

fn apply_fiat_rates(doc: &Value, root_key: &str, lower: bool, items: &mut [Value]) -> bool {
    let Some(rates) = doc.get(root_key).and_then(|v| v.as_object()) else { return false };
    let usd_key = if lower { "usd" } else { "USD" };
    let mut ok = false;
    for item in items.iter_mut() {
        if item["fiat"].as_bool() != Some(true) {
            continue;
        }
        let id = item["id"].as_str().unwrap_or("");
        let Some((b, q)) = id.split_once('/') else { continue };
        let bk = if lower { b.to_ascii_lowercase() } else { b.to_string() };
        let qk = if lower { q.to_ascii_lowercase() } else { q.to_string() };
        let rb = if bk == usd_key { 1.0 } else { rates.get(&bk).and_then(|v| v.as_f64()).unwrap_or(0.0) };
        let rq = if qk == usd_key { 1.0 } else { rates.get(&qk).and_then(|v| v.as_f64()).unwrap_or(0.0) };
        if rb > 0.0 && rq > 0.0 {
            item["valid"] = json!(true);
            item["price"] = json!(rq / rb);
            item["has_chg"] = json!(false);
            ok = true;
        }
    }
    ok
}

fn local_day_start_unix() -> i64 {
    let now = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs() as i64)
        .unwrap_or(0);
    if now <= 0 {
        return 0;
    }
    #[cfg(windows)]
    {
        use windows::Win32::System::Time::{GetTimeZoneInformation, TIME_ZONE_INFORMATION};
        let mut tzi = TIME_ZONE_INFORMATION::default();
        let mode = unsafe { GetTimeZoneInformation(&mut tzi) };
        let bias_min = tzi.Bias as i64 + if mode == 2 { tzi.DaylightBias as i64 } else { tzi.StandardBias as i64 };
        let local = now - bias_min * 60;
        let local_day = local.div_euclid(86400) * 86400;
        local_day + bias_min * 60
    }
    #[cfg(not(windows))]
    {
        now.div_euclid(86400) * 86400
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_tz_mapping() {
        assert_eq!(iana_to_posix("Europe/Kyiv"), Some("EET-2EEST,M3.5.0/3,M10.5.0/4"));
        assert_eq!(iana_to_posix("Europe/Warsaw"), Some("CET-1CEST,M3.5.0,M10.5.0/3"));
        assert_eq!(iana_to_posix("Asia/Tokyo"), None);
        assert_eq!(posix_fixed(9 * 3600), "<+0900>-9");
        assert_eq!(posix_fixed(19800), "<+0530>-5:30");
        assert_eq!(posix_fixed(-3 * 3600), "<-0300>3");
        assert_eq!(posix_fixed(0), "<+0000>0");
    }

    #[test]
    fn test_parse_weather_and_fiat() {
        let doc = json!({
            "current": {"temperature_2m": 12.5, "apparent_temperature": 11.0, "relative_humidity_2m": 60, "weather_code": 2, "wind_speed_10m": 3.4, "is_day": 1},
            "daily": {
                "time": ["2026-12-15", "2026-12-16", "2026-12-17", "2026-12-18"],
                "weather_code": [2, 3, 61, 0],
                "temperature_2m_max": [13.0, 14.0, 10.0, 11.0],
                "temperature_2m_min": [5.0, 6.0, 4.0, 3.0]
            }
        });
        let w = parse_weather(&doc);
        assert_eq!(w["valid"], json!(true));
        assert_eq!(w["temp"], json!(12.5));
        assert_eq!(w["days"].as_array().unwrap().len(), 3);
        assert_eq!(w["days"][0]["wday"], json!(3)); // 2026-12-16 is Wednesday

        let mut items = vec![json!({"id": "EUR/UAH", "fiat": true, "valid": false, "price": 0.0, "has_chg": false})];
        let fx = json!({"rates": {"USD": 1.0, "EUR": 0.9, "UAH": 41.4}});
        assert!(apply_fiat_rates(&fx, "rates", false, &mut items));
        assert!((items[0]["price"].as_f64().unwrap() - 46.0).abs() < 0.01);
    }
}
