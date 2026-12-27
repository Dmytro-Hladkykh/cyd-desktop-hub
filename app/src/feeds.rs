//! Hybrid PC-side external API feeds (Weather, Crypto/FX Tickers, VALORANT stats).
//! Runs with full system TLS on the PC and returns ready-to-send protocol structs for the ESP32.

use std::collections::HashMap;
use std::path::Path;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};
use serde_json::Value;

use crate::config::save_json_atomic;
use crate::protocol_gen::{EcoflowUpdate, ForecastDay, TickerItem, TickersUpdate, ValorantUpdate, WeatherUpdate};
use crate::utils::{parse_iso_ts, USER_AGENT};

const OPEN_METEO_HOST: &str = "https://api.open-meteo.com";
const GEOCODE_HOST: &str = "https://geocoding-api.open-meteo.com";
const COINGECKO_HOST: &str = "https://api.coingecko.com";
const BINANCE_HOST: &str = "https://api.binance.com";
const FX_HOST: &str = "https://open.er-api.com";
const FX_FALLBACK_HOST: &str = "https://cdn.jsdelivr.net";
const HENRIK_HOST: &str = "https://api.henrikdev.xyz";
/// Index = the `host` byte the board gets, see ecoHost() in firmware/main/ecoflow.h.
const ECOFLOW_HOSTS: [&str; 2] = ["https://api-e.ecoflow.com", "https://api.ecoflow.com"];
const RR_HIST_LEN: usize = 20;
const TICKER_HIST_LEN: usize = 24;
const MAX_CACHED_TICKERS: usize = 32;

pub const CRYPTO_MAP: &[(&str, &str)] = &[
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
    ecoflow_hosts: [String; 2],
}

impl FeedClient {
    pub fn new() -> Self {
        let http = ureq::AgentBuilder::new()
            .timeout_connect(Duration::from_secs(6))
            .timeout_read(Duration::from_secs(12))
            .user_agent(USER_AGENT)
            .build();
        Self { http, ecoflow_hosts: ECOFLOW_HOSTS.map(String::from) }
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
        let Some(hit) = doc["results"].get(0) else { return Ok(None) };
        let s = |k: &str| hit.get(k).and_then(|v| v.as_str()).unwrap_or("").to_string();
        let (lat, lon) = match (hit["latitude"].as_f64(), hit["longitude"].as_f64()) {
            (Some(a), Some(b)) => (a, b),
            _ => return Ok(None),
        };
        let iana = s("timezone");
        let tz = match iana_to_posix(&iana) {
            Some(p) => p.to_string(),
            None => {
                // No DST rule known: use the zone's current UTC offset from the forecast API.
                let u = format!("{OPEN_METEO_HOST}/v1/forecast?latitude={lat:.4}&longitude={lon:.4}&timezone=auto&forecast_days=1");
                let off = self.get_json(&u, None).ok().and_then(|d| d["utc_offset_seconds"].as_i64()).unwrap_or(0);
                posix_fixed(off)
            }
        };
        Ok(Some(GeoHit { name: s("name"), country: s("country"), lat, lon, tz, iana }))
    }

    pub fn fetch_weather(&self, lat: f32, lon: f32) -> WeatherUpdate {
        let url = format!(
            "{OPEN_METEO_HOST}/v1/forecast?latitude={lat:.4}&longitude={lon:.4}\
             &current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m,is_day\
             &daily=weather_code,temperature_2m_max,temperature_2m_min\
             &timezone=auto&forecast_days=4&wind_speed_unit=ms"
        );
        match self.get_json(&url, None) {
            Ok(doc) => parse_weather(&doc),
            Err((code, _)) => WeatherUpdate { error: http_err_text(code, "Weather"), ..Default::default() },
        }
    }

    pub fn fetch_tickers(&self, tickers: &[String]) -> TickersUpdate {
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

        let mut items: Vec<TickerItem> = tickers
            .iter()
            .take(4)
            .map(|id| TickerItem { id: id.clone(), is_fiat: id.contains('/'), ..Default::default() })
            .collect();

        if !cg_ids.is_empty() {
            let url = format!(
                "{COINGECKO_HOST}/api/v3/coins/markets?vs_currency=usd&ids={}&sparkline=true&price_change_percentage=24h",
                cg_ids.join(",")
            );
            let mut crypto_ok = false;
            if let Ok(Value::Array(arr)) = self.get_json(&url, None) {
                for obj in arr {
                    let cg_id = obj["id"].as_str().unwrap_or("");
                    let price = obj["current_price"].as_f64().unwrap_or(0.0);
                    let chg = obj["price_change_percentage_24h"].as_f64();
                    let sp = obj["sparkline_in_7d"]["price"].as_array();
                    let hist: Vec<f32> = sp
                        .filter(|a| a.len() >= 2)
                        .map(|a| {
                            let total = a.len();
                            let n = total.min(TICKER_HIST_LEN);
                            (0..n)
                                .map(|k| {
                                    let idx = if n > 1 { k * (total - 1) / (n - 1) } else { 0 };
                                    a[idx].as_f64().filter(|v| v.is_finite()).unwrap_or(price) as f32
                                })
                                .collect()
                        })
                        .unwrap_or_default();
                    for item in &mut items {
                        if crypto_gecko_id(&item.id) == Some(cg_id) && price.is_finite() && price > 0.0 {
                            item.valid = true;
                            item.price = price as f32;
                            item.chg = chg.filter(|v| v.is_finite()).unwrap_or(0.0) as f32;
                            item.has_chg = chg.is_some();
                            item.hist = hist.clone();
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
                        let bs = obj["symbol"].as_str().unwrap_or("");
                        let price: f64 = obj["lastPrice"].as_str().unwrap_or("0").parse().unwrap_or(0.0);
                        let chg: f64 = obj["priceChangePercent"].as_str().unwrap_or("0").parse().unwrap_or(0.0);
                        for item in &mut items {
                            let want = format!("{}USDT", item.id);
                            if want.eq_ignore_ascii_case(bs) && price.is_finite() && price > 0.0 {
                                item.valid = true;
                                item.price = price as f32;
                                item.chg = if chg.is_finite() { chg as f32 } else { 0.0 };
                                item.has_chg = true;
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

        TickersUpdate { items }
    }

    /// One signed EcoFlow call -> its "data". Failures come back with HTTP 200 and a non-zero "code".
    fn ecoflow_get(&self, host: i64, access: &str, secret: &str, path: &str, query: &str) -> Result<Value, String> {
        let base = &self.ecoflow_hosts[usize::from(host == 1)];
        let now = SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default();
        let nonce = (100_000 + now.subsec_nanos() % 900_000).to_string();
        let ts = now.as_millis().to_string();
        let sep = if query.is_empty() { "" } else { "?" };
        let req = self
            .http
            .get(&format!("{base}/iot-open/sign/device/{path}{sep}{query}"))
            .set("accessKey", access)
            .set("nonce", &nonce)
            .set("timestamp", &ts)
            .set("sign", &ecoflow_sign(secret, query, access, &nonce, &ts));
        let doc = match req.call() {
            Ok(r) => r.into_json::<Value>().map_err(|_| "EcoFlow error: bad reply".to_string())?,
            Err(ureq::Error::Status(code, _)) => return Err(format!("EcoFlow error {code}")),
            Err(_) => return Err("EcoFlow error: no connection".into()),
        };
        let code = doc["code"].as_str().map(str::to_string).unwrap_or_else(|| doc["code"].to_string());
        if code == "8521" {
            return Err("EcoFlow keys rejected".into());
        }
        if code != "0" {
            return Err(format!("EcoFlow error {code}: {}", doc["message"].as_str().unwrap_or("")));
        }
        Ok(doc["data"].clone())
    }

    /// Finds the station (any of them when `sn` is empty) in both API regions -> (host, serial number).
    pub fn find_ecoflow(&self, access: &str, secret: &str, sn: &str) -> Result<(i64, String), String> {
        let mut err = String::new();
        for host in 0..self.ecoflow_hosts.len() as i64 {
            match self.ecoflow_get(host, access, secret, "list", "") {
                Ok(list) => match pick_station(&list, sn) {
                    Some(found) => return Ok((host, found)),
                    None => err = "Station not found".into(),
                },
                // The other region rejects foreign keys: keep the more useful answer.
                Err(e) if err.is_empty() => err = e,
                Err(_) => {}
            }
        }
        Err(err)
    }

    pub fn fetch_ecoflow(&self, host: i64, access: &str, secret: &str, sn: &str) -> EcoflowUpdate {
        let read = || -> Result<EcoflowUpdate, String> {
            // Quotas of a switched off station are its last ones, only the list tells that it is offline.
            let list = self.ecoflow_get(host, access, secret, "list", "")?;
            let online = list.as_array().into_iter().flatten().find(|d| d["sn"] == sn).ok_or("Station not found")?["online"].as_i64() == Some(1);
            let data = self.ecoflow_get(host, access, secret, "quota/all", &format!("sn={sn}"))?;
            let up = parse_ecoflow(&data).ok_or("Station not supported")?;
            Ok(EcoflowUpdate { online, ..up })
        };
        read().unwrap_or_else(|error| EcoflowUpdate { error, ..Default::default() })
    }

    pub fn fetch_valorant(&self, region: &str, name: &str, tag: &str, api_key: &str) -> ValorantUpdate {
        let failed = |error: String| ValorantUpdate { configured: true, rank: "UNRATED".into(), last5: [-1; 5], error, ..Default::default() };
        let name = name.trim();
        let tag = tag.trim().trim_start_matches('#');
        let api_key = api_key.trim();
        if name.is_empty() || tag.is_empty() || api_key.is_empty() {
            return ValorantUpdate { configured: false, ..failed(String::new()) };
        }
        let reg = if ["eu", "na", "ap", "kr", "latam", "br"].contains(&region) { region } else { "eu" };
        let enc_name = url_encode(name);
        let enc_tag = url_encode(tag);

        let mmr_url = format!("{HENRIK_HOST}/valorant/v2/mmr/{reg}/{enc_name}/{enc_tag}");
        let mmr_doc = match self.get_json(&mmr_url, Some(api_key)) {
            Ok(d) => d,
            Err((code, _)) => {
                return failed(http_err_text(code, "MMR"));
            }
        };
        let cur = &mmr_doc["data"]["current_data"];
        if cur.is_null() {
            return failed("MMR parse error".into());
        }

        let rank = cur["currenttierpatched"].as_str().unwrap_or("Unrated").to_ascii_uppercase();
        let tier = cur["currenttier"].as_i64().unwrap_or(0);
        let rr = cur["ranking_in_tier"].as_i64().unwrap_or(0);
        let last_change = cur["mmr_change_to_last_game"].as_i64().unwrap_or(0);

        let day_start = local_day_start_unix();
        let mut has_matches = false;
        let mut kd = 0.0f64;
        let mut hs = 0.0f64;
        let mut wr = 0i64;
        let mut sw = 0i64;
        let mut sl = 0i64;
        let mut last5 = [-1i8; 5];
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
                let mut results: Vec<i8> = Vec::new();
                if let Some(arr) = doc["data"].as_array() {
                    for m in arr {
                        let st = &m["stats"];
                        if !st.is_object() {
                            continue;
                        }
                        let team = st["team"].as_str().unwrap_or("");
                        let red = m["teams"]["red"].as_i64().unwrap_or(-1);
                        let blue = m["teams"]["blue"].as_i64().unwrap_or(-1);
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
                        kills += st["kills"].as_i64().unwrap_or(0);
                        deaths += st["deaths"].as_i64().unwrap_or(0);
                        let h = st["shots"]["head"].as_i64()
                            .unwrap_or_else(|| st["headshots"].as_i64().unwrap_or(0));
                        let b = st["shots"]["body"].as_i64()
                            .unwrap_or_else(|| st["bodyshots"].as_i64().unwrap_or(0));
                        let l = st["shots"]["leg"].as_i64()
                            .unwrap_or_else(|| st["legshots"].as_i64().unwrap_or(0));
                        hshots += h;
                        shots += h + b + l;
                        games += 1;
                        if res == 1 { wins += 1; }
                        results.push(res);
                        let ts = parse_iso_ts(m["meta"]["started_at"].as_str().unwrap_or("")) as i64;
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

        let mut rr_hist: Vec<i16> = Vec::new();
        let mut act_delta = 0i64;
        let mut srr = 0i64;
        let mut srr_valid = false;
        if !skip_hist {
            let hist_url = format!("{HENRIK_HOST}/valorant/v1/mmr-history/{reg}/{enc_name}/{enc_tag}");
            if let Ok(doc) = self.get_json(&hist_url, Some(api_key)) {
                let mut rev_elo: Vec<i16> = Vec::new();
                let mut act_season: Option<String> = None;
                let mut hist_w = 0i64;
                let mut hist_l = 0i64;
                if let Some(arr) = doc["data"].as_array() {
                    for e in arr {
                        let chg = e["mmr_change_to_last_game"].as_i64().unwrap_or(0);
                        let ts = e["date_raw"].as_i64().unwrap_or(0);
                        if day_start > 0 && ts >= day_start {
                            srr += chg;
                            if chg > 0 { hist_w += 1; } else if chg < 0 { hist_l += 1; }
                        }
                        let sid = e["season_id"].as_str().unwrap_or("");
                        if act_season.is_none() && !sid.is_empty() {
                            act_season = Some(sid.to_string());
                        }
                        let same_act = act_season.as_deref().is_none_or(|a| sid.is_empty() || sid == a);
                        let elo = e["elo"].as_i64().unwrap_or(0);
                        if same_act && elo > 0 && rev_elo.len() < RR_HIST_LEN {
                            rev_elo.push(elo.clamp(0, 30000) as i16);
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

        ValorantUpdate {
            busy: false,
            configured: true,
            valid: true,
            rank,
            tier: tier.clamp(0, 27) as u8,
            rr: rr.clamp(0, 2000) as u16,
            last_change: last_change.clamp(-200, 200) as i16,
            has_matches,
            kd: ((kd * 100.0).round() / 100.0) as f32,
            hs: ((hs * 10.0).round() / 10.0) as f32,
            winrate: wr.clamp(0, 100) as u8,
            sess_w: sw.clamp(0, 99) as u8,
            sess_l: sl.clamp(0, 99) as u8,
            sess_valid: day_start > 0,
            sess_rr: srr.clamp(-9999, 9999) as i16,
            sess_rr_valid: srr_valid,
            act_delta: act_delta.clamp(-9999, 9999) as i16,
            last5,
            rr_hist,
            error: err_str,
        }
    }
}

fn pick_station(list: &Value, sn: &str) -> Option<String> {
    let all: Vec<&Value> = list.as_array()?.iter().filter(|d| d["sn"].as_str().is_some_and(|s| !s.is_empty())).collect();
    let hit = if sn.is_empty() {
        let delta2 = |d: &&&Value| ["productName", "deviceName"].iter().any(|k| d[*k].as_str().unwrap_or("").to_uppercase().contains("DELTA 2"));
        all.iter().find(delta2).or(all.first())
    } else {
        all.iter().find(|d| d["sn"].as_str().is_some_and(|s| s.eq_ignore_ascii_case(sn)))
    };
    hit.and_then(|d| d["sn"].as_str()).map(str::to_string)
}

/// Lowercase hex HMAC-SHA256 of "<query>&accessKey=..&nonce=..&timestamp=..", the way EcoFlow signs GET requests.
fn ecoflow_sign(secret: &str, query: &str, access: &str, nonce: &str, ts: &str) -> String {
    let sep = if query.is_empty() { "" } else { "&" };
    let msg = format!("{query}{sep}accessKey={access}&nonce={nonce}&timestamp={ts}");
    let key = ring::hmac::Key::new(ring::hmac::HMAC_SHA256, secret.as_bytes());
    ring::hmac::sign(&key, msg.as_bytes()).as_ref().iter().map(|b| format!("{b:02x}")).collect()
}

/// `data` of /quota/all of a DELTA 2 style station. Keep in step with EcoScan in firmware/main/ecoflow.h.
fn parse_ecoflow(data: &Value) -> Option<EcoflowUpdate> {
    let num = |k: &str| data[k].as_f64().unwrap_or(0.0);
    let soc = data["pd.soc"].as_f64()?;
    let dc = ["pd.carWatts", "pd.usb1Watts", "pd.usb2Watts", "pd.qcUsb1Watts", "pd.qcUsb2Watts", "pd.typec1Watts", "pd.typec2Watts"];
    // Float to int casts saturate.
    Some(EcoflowUpdate {
        valid: true,
        online: true,
        soc: soc.clamp(0.0, 100.0) as u8,
        in_w: num("pd.wattsInSum") as u16,
        out_w: num("pd.wattsOutSum") as u16,
        remain: num("pd.remainTime") as i16,
        ac_w: num("inv.outputWatts") as u16,
        dc_w: dc.iter().map(|k| num(k)).sum::<f64>() as u16,
        pv_w: (num("pd.wattsInSum") - num("inv.inputWatts")) as u16, // all the input that is not from the wall
        temp: num("bms_bmsStatus.temp") as i8,
        error: String::new(),
    })
}

fn crypto_gecko_id(sym: &str) -> Option<&'static str> {
    CRYPTO_MAP.iter().find(|(k, _)| *k == sym).map(|(_, v)| *v)
}

/// Same rule as validTickerId() in firmware/main/config.h: a known coin or a pair of different currencies.
pub fn valid_ticker(id: &str) -> bool {
    let fiat = |c: &str| c.len() == 3 && c.bytes().all(|b| b.is_ascii_uppercase());
    crypto_gecko_id(id).is_some() || id.split_once('/').is_some_and(|(a, b)| fiat(a) && fiat(b) && a != b)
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

/// 0 = Sunday, -1 = not a date.
fn weekday_from_iso(iso: &str) -> i8 {
    let ts = parse_iso_ts(&format!("{iso}T00:00:00Z"));
    if ts > 0.0 { ((ts as i64 / 86_400 + 4) % 7) as i8 } else { -1 } // 1970-01-01 was a Thursday
}

fn parse_weather(doc: &Value) -> WeatherUpdate {
    let cur = &doc["current"];
    if !cur.is_object() {
        return WeatherUpdate { error: "Weather parse error".into(), ..Default::default() };
    }
    let num = |v: &Value| v.as_f64().unwrap_or(0.0) as f32;
    let daily = |key: &str, i: usize| &doc["daily"][key][i];
    // `as` saturates, so out-of-range API values cannot wrap.
    WeatherUpdate {
        valid: true,
        temp: num(&cur["temperature_2m"]),
        feels: num(&cur["apparent_temperature"]),
        humidity: num(&cur["relative_humidity_2m"]).clamp(0.0, 100.0) as u8,
        wind: num(&cur["wind_speed_10m"]).max(0.0),
        code: num(&cur["weather_code"]) as i16,
        is_day: cur["is_day"].as_i64().unwrap_or(1) == 1,
        // Index 0 is today; the board shows the next three days.
        days: std::array::from_fn(|i| ForecastDay {
            wday: weekday_from_iso(daily("time", i + 1).as_str().unwrap_or("")),
            code: num(daily("weather_code", i + 1)) as i16,
            tmin: num(daily("temperature_2m_min", i + 1)),
            tmax: num(daily("temperature_2m_max", i + 1)),
        }),
        error: String::new(),
    }
}

fn apply_fiat_rates(doc: &Value, root_key: &str, lower: bool, items: &mut [TickerItem]) -> bool {
    let Some(rates) = doc.get(root_key).and_then(|v| v.as_object()) else { return false };
    let mut ok = false;
    for item in items.iter_mut().filter(|it| it.is_fiat) {
        let id = if lower { item.id.to_ascii_lowercase() } else { item.id.clone() };
        let Some((base, quote)) = id.split_once('/') else { continue };
        let rate = |cur: &str| if cur.eq_ignore_ascii_case("usd") { 1.0 } else { rates.get(cur).and_then(|v| v.as_f64()).unwrap_or(0.0) };
        let (rb, rq) = (rate(base), rate(quote));
        if rb > 0.0 && rq > 0.0 {
            item.valid = true;
            item.price = (rq / rb) as f32;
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

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(default)]
pub struct FeedCache {
    weather_key: (i32, i32),
    weather: Option<WeatherUpdate>,
    tickers: HashMap<String, TickerItem>,
    val_key: String,
    val: Option<ValorantUpdate>,
}

fn wx_key(lat: f32, lon: f32) -> (i32, i32) {
    ((lat * 1000.0).round() as i32, (lon * 1000.0).round() as i32)
}

fn val_account_key(reg: &str, name: &str, tag: &str) -> String {
    format!("{}:{}#{}", reg.trim(), name.trim(), tag.trim()).to_ascii_lowercase()
}

fn ticker_usable(t: &TickerItem) -> bool {
    t.valid && t.price.is_finite() && t.price > 0.0
}

impl FeedCache {
    pub fn load(path: &Path) -> Self {
        std::fs::read_to_string(path)
            .ok()
            .and_then(|s| serde_json::from_str(&s).ok())
            .unwrap_or_default()
    }

    pub fn save(&self, path: &Path) {
        if let Err(e) = save_json_atomic(path, self) {
            log::warn!("feed cache save failed: {e}");
        }
    }

    pub fn weather_for(&self, lat: f32, lon: f32) -> Option<WeatherUpdate> {
        if self.weather_key != wx_key(lat, lon) {
            return None;
        }
        let mut w = self.weather.as_ref().filter(|w| w.valid)?.clone();
        w.error.clear();
        Some(w)
    }

    pub fn put_weather(&mut self, lat: f32, lon: f32, w: &WeatherUpdate) -> bool {
        if !w.valid {
            return false;
        }
        let mut clean = w.clone();
        clean.error.clear();
        self.weather_key = wx_key(lat, lon);
        self.weather = Some(clean);
        true
    }

    pub fn tickers_for(&self, ids: &[String]) -> Option<TickersUpdate> {
        let mut items = Vec::with_capacity(ids.len().min(4));
        let mut any = false;
        for id in ids.iter().take(4) {
            if let Some(cached) = self.tickers.get(id).filter(|t| ticker_usable(t)) {
                items.push(cached.clone());
                any = true;
            } else {
                items.push(TickerItem { id: id.clone(), ..Default::default() });
            }
        }
        any.then_some(TickersUpdate { items })
    }

    /// Merges live tickers with cached entries (preserving sparklines when missing).
    /// Returns true if at least one item came live from the network.
    pub fn merge_tickers(&mut self, live: &mut TickersUpdate) -> bool {
        let mut any_live = false;
        for it in &mut live.items {
            if ticker_usable(it) {
                any_live = true;
                if it.hist.is_empty() {
                    if let Some(prev) = self.tickers.get(&it.id).filter(|t| !t.hist.is_empty()) {
                        it.hist = prev.hist.clone();
                    }
                }
                if self.tickers.len() >= MAX_CACHED_TICKERS && !self.tickers.contains_key(&it.id) {
                    if let Some(drop_key) = self.tickers.keys().next().cloned() {
                        self.tickers.remove(&drop_key);
                    }
                }
                self.tickers.insert(it.id.clone(), it.clone());
            } else if let Some(cached) = self.tickers.get(&it.id).filter(|t| ticker_usable(t)) {
                *it = cached.clone();
            }
        }
        any_live
    }

    pub fn val_for(&self, reg: &str, name: &str, tag: &str) -> Option<ValorantUpdate> {
        if self.val_key != val_account_key(reg, name, tag) {
            return None;
        }
        let mut v = self.val.as_ref().filter(|v| v.valid)?.clone();
        v.busy = false;
        v.error.clear();
        Some(v)
    }

    pub fn put_val(&mut self, reg: &str, name: &str, tag: &str, v: &ValorantUpdate) -> bool {
        if !v.valid {
            return false;
        }
        let mut clean = v.clone();
        clean.busy = false;
        clean.error.clear();
        self.val_key = val_account_key(reg, name, tag);
        self.val = Some(clean);
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn test_valid_ticker() {
        for ok in ["BTC", "TRX", "USD/UAH"] {
            assert!(valid_ticker(ok), "{ok}");
        }
        for bad in ["", "btc", "FOO", "USD/USD", "USD/", "USDT/UAH", "USD/UAH/EUR"] {
            assert!(!valid_ticker(bad), "{bad}");
        }
    }

    #[test]
    fn test_ecoflow() {
        // Computed with Python hmac/hashlib.
        assert_eq!(ecoflow_sign("SECRET", "sn=R331TEST", "ACCESS", "123456", "1700000000000"), "a114740bb63bfb7023cca4e3ddeae434231aebb8f3fce6b804db442efe871177");
        assert_eq!(ecoflow_sign("SECRET", "", "ACCESS", "123456", "1700000000000"), "adfe1dc1b47e5dbe9c2cf9fb859d7725f7f083fbaf7b3b61969c1aa19983a07e");

        let data = serde_json::json!({
            "pd.soc": 76, "pd.wattsInSum": 500, "pd.wattsOutSum": 145, "pd.remainTime": -372, "inv.inputWatts": 300,
            "inv.outputWatts": 100, "pd.carWatts": 20, "pd.usb1Watts": 5, "pd.typec1Watts": 20, "bms_bmsStatus.temp": 27, "pd.model": 81,
        });
        let u = parse_ecoflow(&data).unwrap();
        assert_eq!((u.soc, u.in_w, u.out_w, u.remain), (76, 500, 145, -372));
        assert_eq!((u.ac_w, u.dc_w, u.pv_w, u.temp), (100, 45, 200, 27));
        assert!(parse_ecoflow(&serde_json::json!({"20_1.batSoc": 5})).is_none());

        let list = serde_json::json!([{"sn": "GL1", "productName": "GLACIER"}, {"sn": "R331A", "productName": "DELTA 2", "online": 1}]);
        assert_eq!(pick_station(&list, "").as_deref(), Some("R331A"));
        assert_eq!(pick_station(&list, "gl1").as_deref(), Some("GL1"));
        assert_eq!(pick_station(&list, "nope"), None);
    }

    /// Fake EcoFlow server that checks the signature like the real one and knows one switched off station.
    fn fake_ecoflow() -> String {
        use std::io::{BufRead, BufReader, Write};
        let srv = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        let addr = srv.local_addr().unwrap();
        std::thread::spawn(move || {
            for mut s in srv.incoming().flatten() {
                let lines: Vec<String> = BufReader::new(s.try_clone().unwrap()).lines().map_while(Result::ok).take_while(|l| !l.is_empty()).collect();
                let head = |k: &str| lines.iter().find_map(|l| l.split_once(": ").filter(|h| h.0.eq_ignore_ascii_case(k))).map_or("", |h| h.1).to_string();
                let path = lines[0].split(' ').nth(1).unwrap();
                let query = path.split_once('?').map_or("", |p| p.1);
                let signed = head("sign") == ecoflow_sign("SECRET", query, &head("accessKey"), &head("nonce"), &head("timestamp"));
                let body = if !signed {
                    r#"{"code":"8521","message":"signature is wrong"}"#
                } else if path.ends_with("/device/list") {
                    r#"{"code":"0","message":"Success","data":[{"sn":"R331A","deviceName":"DELTA 2-1","online":0}]}"#
                } else {
                    r#"{"code":"0","message":"Success","data":{"pd.soc":64,"pd.wattsInSum":0,"pd.wattsOutSum":120}}"#
                };
                let _ = write!(s, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}", body.len());
            }
        });
        format!("http://{addr}")
    }

    #[test]
    fn test_ecoflow_requests() {
        let mut fc = FeedClient::new();
        // The first region does not answer, the second one has the station.
        fc.ecoflow_hosts = ["http://127.0.0.1:1".into(), fake_ecoflow()];
        assert_eq!(fc.find_ecoflow("ACCESS", "SECRET", ""), Ok((1, "R331A".to_string())));
        let u = fc.fetch_ecoflow(1, "ACCESS", "SECRET", "R331A");
        assert_eq!((u.valid, u.online, u.soc, u.out_w, u.error.as_str()), (true, false, 64, 120, ""));

        fc.ecoflow_hosts.swap(0, 1);
        assert_eq!(fc.find_ecoflow("ACCESS", "WRONG", ""), Err("EcoFlow keys rejected".into()));
        assert!(!fc.fetch_ecoflow(0, "ACCESS", "WRONG", "R331A").valid);
    }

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
        assert_eq!((weekday_from_iso("2024-02-29"), weekday_from_iso("2026-12-20"), weekday_from_iso("")), (4, 0, -1));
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
        assert!(w.valid && w.is_day);
        assert_eq!((w.temp, w.humidity, w.code), (12.5, 60, 2));
        assert_eq!(w.days[0], ForecastDay { wday: 3, code: 3, tmin: 6.0, tmax: 14.0 }); // 2026-12-16 is Wednesday

        let mut items = vec![TickerItem { id: "EUR/UAH".into(), is_fiat: true, ..Default::default() }];
        let fx = json!({"rates": {"USD": 1.0, "EUR": 0.9, "UAH": 41.4}});
        assert!(apply_fiat_rates(&fx, "rates", false, &mut items));
        assert!((items[0].price - 46.0).abs() < 0.01);
    }

    #[test]
    fn test_feed_cache_roundtrip_and_fallback() {
        let p = std::env::temp_dir().join(format!("cyd_feeds_cache_{}.json", uuid::Uuid::new_v4().as_simple()));
        let mut c = FeedCache::default();

        let w = WeatherUpdate { valid: true, temp: 5.5, error: "old".into(), ..Default::default() };
        assert!(c.put_weather(50.45, 30.52, &w));
        assert!(!c.put_weather(50.45, 30.52, &WeatherUpdate { valid: false, ..Default::default() }));

        let mut live1 = TickersUpdate {
            items: vec![
                TickerItem { id: "BTC".into(), valid: true, price: 90000.0, hist: vec![89000.0, 90000.0], ..Default::default() },
                TickerItem { id: "USD/UAH".into(), valid: false, is_fiat: true, ..Default::default() },
            ],
        };
        assert!(c.merge_tickers(&mut live1));

        let v = ValorantUpdate { configured: true, valid: true, rank: "Ascendant 1".into(), rr: 55, busy: true, error: "x".into(), ..Default::default() };
        assert!(c.put_val("eu", "Player", "1234", &v));
        c.save(&p);

        let loaded = FeedCache::load(&p);
        let _ = std::fs::remove_file(&p);

        let cw = loaded.weather_for(50.45, 30.52).expect("weather hit");
        assert_eq!((cw.temp, cw.error.as_str()), (5.5, ""));
        assert!(loaded.weather_for(49.84, 24.03).is_none(), "different city must miss");

        let mut c2 = loaded.clone();
        let mut live2 = TickersUpdate {
            items: vec![
                TickerItem { id: "BTC".into(), valid: true, price: 91000.0, ..Default::default() },
                TickerItem { id: "ETH".into(), valid: false, ..Default::default() },
            ],
        };
        assert!(c2.merge_tickers(&mut live2));
        assert_eq!(live2.items[0].hist, vec![89000.0, 90000.0], "sparkline preserved");
        let off = c2.tickers_for(&["BTC".into(), "ETH".into()]).expect("cached tickers");
        assert!(off.items[0].valid && !off.items[1].valid);

        let mut all_fail = TickersUpdate {
            items: vec![TickerItem { id: "BTC".into(), valid: false, ..Default::default() }],
        };
        assert!(!c2.merge_tickers(&mut all_fail));
        assert!(all_fail.items[0].valid && (all_fail.items[0].price - 91000.0).abs() < 0.1);

        let cv = loaded.val_for("EU", "player", "1234").expect("val hit");
        assert_eq!((cv.rank.as_str(), cv.busy, cv.error.as_str()), ("Ascendant 1", false, ""));
        assert!(loaded.val_for("na", "player", "1234").is_none());
    }
}
