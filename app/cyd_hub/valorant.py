import base64
import json
import logging
import os
import re
import threading
import time
import warnings
from datetime import datetime

import psutil
import requests

from .config import CACHE_PATH
from .utils import IS_WIN, USER_AGENT, board_text

log = logging.getLogger("valorant")
GAME_PROCESSES = {"valorant-win64-shipping.exe", "valorant-win64-shipping"}
CLIENT_PLATFORM = base64.b64encode(json.dumps({
    "platformType": "PC", "platformOS": "Windows",
    "platformOSVersion": "10.0.19042.1.256.64bit", "platformChipset": "Unknown"}).encode()).decode()
QUEUE_NAMES = {"competitive": "COMPETITIVE", "unrated": "UNRATED", "swiftplay": "SWIFTPLAY",
               "spikerush": "SPIKE RUSH", "deathmatch": "DEATHMATCH", "ggteam": "ESCALATION",
               "onefa": "REPLICATION", "hurm": "TEAM DEATHMATCH", "premier": "PREMIER",
               "snowball": "SNOWBALL FIGHT", "newmap": "NEW MAP", "": "CUSTOM"}
MAP_CODENAMES = {"ascent": "ASCENT", "bonsai": "SPLIT", "triad": "HAVEN", "duality": "BIND", "port": "ICEBOX",
                 "foxtrot": "BREEZE", "canyon": "FRACTURE", "pitt": "PEARL", "jam": "LOTUS", "juliett": "SUNSET",
                 "infinity": "ABYSS", "rook": "CORRODE", "range": "RANGE"}

TOKEN_TTL_SEC = 300.0
ACTS_TTL_SEC = 6 * 3600.0
LOG_CHUNK_BYTES = 65536
LOG_OVERLAP_BYTES = 128
MAX_PLAYERS = 10
MAX_TIER = 27
AGENT_MAX_LEN = 11
MAP_MAX_LEN = 15
MODE_MAX_LEN = 15
KD_LOADING = -1
KD_NONE = -2
KD_HIDDEN = -3
_GLZ_RE = re.compile(r"https://glz-([a-z0-9-]+)-1\.([a-z0-9-]+)\.a\.pvp\.net")
_VER_RE = re.compile(r"CI server version: (\S+)")
_BUDGET_EXCEEDED = object()
CACHE_MISS_COOLDOWN_SEC = 3600.0


def iso_ts(s):
    try:
        return datetime.fromisoformat(str(s).replace("Z", "+00:00")).timestamp()
    except Exception:
        return 0.0


def find_key(obj, key):
    if isinstance(obj, dict):
        if key in obj:
            return obj[key]
        obj = list(obj.values())
    if isinstance(obj, list):
        for v in obj:
            r = find_key(v, key)
            if r is not None:
                return r
    return None


class GameWatcher:
    def __init__(self, every=4.0):
        self.every = every
        self.next_check = 0.0
        self.running = False

    def is_running(self):
        now = time.monotonic()
        if now >= self.next_check:
            self.next_check = now + self.every
            try:
                found = any((p.info.get("name") or "").lower() in GAME_PROCESSES
                            for p in psutil.process_iter(["name"]))
            except Exception:
                found = self.running
            if found != self.running:
                log.info("VALORANT %s", "started" if found else "closed")
            self.running = found
        return self.running


class RiotClient:
    def __init__(self):
        self.http = requests.Session()
        self.http.headers.update({"User-Agent": USER_AGENT})
        self.port = self.password = None
        self.puuid = self.access = self.entitlement = None
        self.tokens_at = 0.0
        self.region = self.shard = None
        self.act_id, self.act_start, self.season_start, self.acts_at = None, 0.0, {}, 0.0
        self.version = None
        self.cache = {"agents": {}, "maps": {}}
        self._cache_refresh_at = 0.0
        try:
            with open(CACHE_PATH, encoding="utf-8") as f:
                self.cache.update(json.load(f))
        except Exception:
            pass

    def _lockfile(self):
        path = os.path.join(os.getenv("LOCALAPPDATA", ""), "Riot Games", "Riot Client", "Config", "lockfile")
        with open(path, encoding="utf-8") as f:
            _name, _pid, port, password, _proto = f.read().strip().split(":")
        self.port, self.password = port, password

    def local(self, path):
        if self.port is None:
            self._lockfile()
        try:
            with warnings.catch_warnings():
                try:
                    import urllib3
                    warnings.simplefilter("ignore", urllib3.exceptions.InsecureRequestWarning)
                except Exception:
                    pass
                r = self.http.get("https://127.0.0.1:%s%s" % (self.port, path), auth=("riot", self.password),
                                  verify=False, timeout=2, allow_redirects=False)
            r.raise_for_status()
            return r.json()
        except Exception:
            self.port = None
            raise

    def ensure_tokens(self):
        if self.access and time.monotonic() - self.tokens_at < TOKEN_TTL_SEC:
            return
        tok = self.local("/entitlements/v1/token")
        self.access, self.entitlement, self.puuid = tok["accessToken"], tok["token"], tok["subject"]
        self.tokens_at = time.monotonic()

    def close(self):
        try:
            self.http.close()
        except Exception:
            pass

    def ensure_region(self):
        if self.region and self.version:
            return
        path = os.path.join(os.getenv("LOCALAPPDATA", ""), "VALORANT", "Saved", "Logs", "ShooterGame.log")
        ci_ver = None
        with open(path, encoding="utf-8", errors="ignore") as f:
            tail = ""
            while True:
                chunk = f.read(LOG_CHUNK_BYTES)
                if not chunk:
                    break
                buf = tail + chunk
                if not self.region:
                    m = _GLZ_RE.search(buf)
                    if m:
                        self.region, self.shard = m.group(1), m.group(2)
                if not ci_ver:
                    m = _VER_RE.search(buf)
                    if m:
                        ci_ver = m.group(1)
                if self.region and ci_ver:
                    break
                tail = buf[-LOG_OVERLAP_BYTES:]
        try:
            self.version = self.http.get("https://valorant-api.com/v1/version", timeout=4).json()["data"]["riotClientVersion"]
        except Exception:
            self.version = ci_ver or "release-00.00-shipping-0-0"

    def _remote_headers(self):
        return {"Authorization": "Bearer " + self.access, "X-Riot-Entitlements-JWT": self.entitlement,
                "X-Riot-ClientPlatform": CLIENT_PLATFORM, "X-Riot-ClientVersion": self.version}

    def _remote(self, host, path, method="GET", body=None, timeout=5):
        r = self.http.request(method, "https://%s%s" % (host, path), headers=self._remote_headers(),
                              json=body, timeout=timeout, allow_redirects=False)
        if r.status_code == 401:
            self.tokens_at = 0.0
        r.raise_for_status()
        return r.json()

    def glz(self, path):
        return self._remote("glz-%s-1.%s.a.pvp.net" % (self.region, self.shard), path, timeout=4)

    def pd(self, path, timeout=5):
        return self._remote("pd.%s.a.pvp.net" % self.shard, path, timeout=timeout)

    def ensure_acts(self):
        if self.acts_at and time.monotonic() - self.acts_at < ACTS_TTL_SEC:
            return
        seasons = self._remote("shared.%s.a.pvp.net" % self.shard, "/content-service/v3/content").get("Seasons", [])
        self.season_start = {s["ID"]: iso_ts(s.get("StartTime")) for s in seasons}
        act = next((s for s in seasons if s.get("IsActive") and str(s.get("Type", "")).lower() == "act"), None)
        self.act_id = act["ID"] if act else None
        self.act_start = iso_ts(act.get("StartTime")) if act else 0.0
        self.acts_at = time.monotonic()

    def my_presence(self):
        for p in self.local("/chat/v4/presences").get("presences", []):
            if p.get("puuid") == self.puuid and p.get("product") == "valorant" and p.get("private"):
                try:
                    return json.loads(base64.b64decode(p["private"]).decode("utf-8", "replace"))
                except Exception:
                    return None
        return None

    def _load_names(self, force=False):
        if not force and self.cache["agents"] and self.cache["maps"]:
            return
        now = time.monotonic()
        if force and now - self._cache_refresh_at < CACHE_MISS_COOLDOWN_SEC:
            return
        self._cache_refresh_at = now
        try:
            ag = self.http.get("https://valorant-api.com/v1/agents?isPlayableCharacter=true", timeout=5).json()["data"]
            mp = self.http.get("https://valorant-api.com/v1/maps", timeout=5).json()["data"]
            self.cache["agents"] = {a["uuid"].lower(): a["displayName"] for a in ag}
            self.cache["maps"] = {m["mapUrl"]: m["displayName"] for m in mp if m.get("mapUrl")}
            tmp = CACHE_PATH + ".tmp"
            with open(tmp, "w", encoding="utf-8") as f:
                json.dump(self.cache, f)
            os.replace(tmp, CACHE_PATH)
        except Exception:
            pass

    def agent_name(self, uuid):
        if not uuid:
            return ""
        self._load_names()
        low = uuid.lower()
        if low not in self.cache["agents"]:
            self._load_names(force=True)
        return self.cache["agents"].get(low, "?")

    def map_name(self, map_id):
        if not map_id:
            return ""
        self._load_names()
        if map_id not in self.cache["maps"]:
            self._load_names(force=True)
        if map_id in self.cache["maps"]:
            return self.cache["maps"][map_id].upper()
        code = map_id.rstrip("/").split("/")[-1].lower()
        return MAP_CODENAMES.get(code, code.upper())


class LiveMatch(threading.Thread):
    POLL = 3.0
    KD_MATCHES = 5
    KD_REQUESTS_PER_POLL = 8
    RANK_LOOKUPS_PER_POLL = 4
    STORED_MIN_GAMES = 3
    STORED_PER_POLL = 4
    HENRIK_PAGE_SIZE = 100
    HENRIK_MAX_PAGES = 3
    HENRIK_RATE_PAUSE_SEC = 60.0
    HENRIK_AUTH_PAUSE_SEC = 600.0
    RATE_LIMIT_WAIT_SEC = 10.0
    EP5_START = 1655856000

    def __init__(self):
        super().__init__(daemon=True, name="live")
        self._lock = threading.Lock()
        self.henrik_key = ""
        self.henrik_region = ""
        self.enemy_stats = False
        self.enabled = True
        self.board_enabled = False
        self.game_running = False
        self._cfg_dirty = False
        self._cfg_reset_stats = False
        self._cfg_reset_stored = False
        self.henrik_pause_until = 0.0
        self.riot = RiotClient()
        self.latest = None
        self._reset()
        self.warned = False
        self.stop_event = threading.Event()

    def _reset(self):
        self.match_id = None
        self.map_id = ""
        self.match_players = []
        self.ranks = {}
        self.kd = {}
        self.stored_tried = set()
        self.match_kd = {}

    def set_enabled(self, enabled):
        with self._lock:
            self.enabled = bool(enabled)
            if not self.enabled:
                self.latest = None

    def set_game_running(self, running):
        with self._lock:
            self.game_running = bool(running)
            if not self.game_running:
                self.latest = None

    def configure(self, henrik_key, region, enemy_stats, live_enabled=False):
        with self._lock:
            if enemy_stats != self.enemy_stats:
                self._cfg_reset_stats = True
            if henrik_key != self.henrik_key:
                self._cfg_reset_stored = True
            self.henrik_key = henrik_key
            self.henrik_region = region
            self.enemy_stats = bool(enemy_stats)
            self.board_enabled = bool(live_enabled)
            self._cfg_dirty = True
            if not self.board_enabled:
                self.latest = None

    def _apply_pending_config(self):
        with self._lock:
            if not self._cfg_dirty:
                return
            if self._cfg_reset_stats:
                self.ranks.clear()
                self.kd.clear()
                self.stored_tried.clear()
                self._cfg_reset_stats = False
            if self._cfg_reset_stored:
                self.stored_tried.clear()
                self.henrik_pause_until = 0.0
                self._cfg_reset_stored = False
            self._cfg_dirty = False

    def run(self):
        try:
            while not self.stop_event.is_set():
                with self._lock:
                    active = IS_WIN and self.enabled and self.board_enabled and self.game_running
                if not active:
                    with self._lock:
                        self.latest = None
                    self._reset()
                    self.stop_event.wait(1)
                    continue
                self._apply_pending_config()
                try:
                    res = self._poll()
                    with self._lock:
                        still_active = IS_WIN and self.enabled and self.board_enabled and self.game_running
                        self.latest = res if still_active else None
                    self.warned = False
                except Exception as exc:
                    if not self.warned:
                        log.warning("live match data unavailable: %r", exc)
                        self.warned = True
                    with self._lock:
                        self.latest = None
                    if getattr(getattr(exc, "response", None), "status_code", 0) == 429:
                        self.stop_event.wait(self.RATE_LIMIT_WAIT_SEC)
                self.stop_event.wait(self.POLL)
        finally:
            self.riot.close()

    def _match_stats(self, mid):
        if mid not in self.match_kd:
            det = self.riot.pd("/match-details/v1/matches/%s" % mid, timeout=12)
            self.match_kd[mid] = {p["subject"]: (p.get("stats", {}).get("kills", 0), p.get("stats", {}).get("deaths", 0))
                                  for p in det.get("players", [])}
        return self.match_kd[mid]

    def _kd_stored(self, subject, henrik_key, henrik_region):
        if not henrik_key or time.monotonic() < self.henrik_pause_until:
            return None
        r = self.riot
        url = "https://api.henrikdev.xyz/valorant/v1/by-puuid/stored-matches/%s/%s" % (
            r.region or henrik_region or "eu", subject)
        kills = deaths = games = 0
        for page in range(1, self.HENRIK_MAX_PAGES + 1):
            resp = r.http.get(url, params={"mode": "competitive", "size": self.HENRIK_PAGE_SIZE, "page": page},
                              headers={"Authorization": henrik_key}, timeout=10)
            if resp.status_code == 429:
                self.henrik_pause_until = time.monotonic() + self.HENRIK_RATE_PAUSE_SEC
                return None
            if resp.status_code in (401, 403):
                log.warning("HenrikDev rejected the API key")
                self.henrik_pause_until = time.monotonic() + self.HENRIK_AUTH_PAUSE_SEC
                return None
            resp.raise_for_status()
            data = resp.json().get("data") or []
            reached_older = False
            for m in data:
                meta, st = m.get("meta") or {}, m.get("stats") or {}
                started = iso_ts(meta.get("started_at"))
                if r.act_id:
                    in_act = (meta.get("season") or {}).get("id") == r.act_id
                else:
                    in_act = started >= r.act_start if r.act_start else True
                if not in_act:
                    if r.act_start and 0 < started < r.act_start:
                        reached_older = True
                    continue
                if meta.get("id") == self.match_id:
                    continue
                kills += int(st.get("kills") or 0)
                deaths += int(st.get("deaths") or 0)
                games += 1
            if reached_older or len(data) < self.HENRIK_PAGE_SIZE:
                break
        return kills, deaths, games

    def _kd_riot(self, s, budget):
        hist = self.riot.pd("/match-history/v1/history/%s?startIndex=0&endIndex=10&queue=competitive" % s)
        used = 1
        act_ms = self.riot.act_start * 1000
        ids = [h["MatchID"] for h in hist.get("History", [])
               if h.get("MatchID") != self.match_id and h.get("GameStartTime", 0) >= act_ms][:self.KD_MATCHES]
        missing = [m for m in ids if m not in self.match_kd]
        if len(missing) > budget - used:
            return _BUDGET_EXCEEDED, used
        kills = deaths = 0
        for m in ids:
            if m in missing:
                used += 1
            k, d = self._match_stats(m).get(s, (0, 0))
            kills, deaths = kills + k, deaths + d
        return (round(kills / max(deaths, 1), 2) if ids else None), used

    def _fill_kd(self, subjects, henrik_key, henrik_region):
        riot_budget = self.KD_REQUESTS_PER_POLL
        stored_budget = self.STORED_PER_POLL
        can_stored = bool(henrik_key) and time.monotonic() >= self.henrik_pause_until
        for s in subjects:
            if s in self.kd:
                continue
            if can_stored and s not in self.stored_tried:
                if stored_budget <= 0:
                    continue
                stored_budget -= 1
                try:
                    res = self._kd_stored(s, henrik_key, henrik_region)
                except Exception:
                    res = None
                if time.monotonic() < self.henrik_pause_until:
                    can_stored = False
                elif res is not None:
                    self.stored_tried.add(s)
                    if res[2] >= self.STORED_MIN_GAMES:
                        self.kd[s] = round(res[0] / max(res[1], 1), 2)
                        continue
            if riot_budget <= 1:
                continue
            kd, used = self._kd_riot(s, riot_budget)
            riot_budget -= used
            if kd is not _BUDGET_EXCEEDED:
                self.kd[s] = kd

    def _ranks(self, mmr):
        r = self.riot
        seasons = ((mmr.get("QueueSkills") or {}).get("competitive") or {}).get("SeasonalInfoBySeasonID") or {}
        if r.act_id:
            cur = int((seasons.get(r.act_id) or {}).get("CompetitiveTier") or 0)
        else:
            cur = int((mmr.get("LatestCompetitiveUpdate") or {}).get("TierAfterUpdate") or 0)
        peak = cur
        for sid, info in seasons.items():
            old = 0 < r.season_start.get(sid, 0) < self.EP5_START
            for tier_s, wins in ((info or {}).get("WinsByTier") or {}).items():
                tier = int(tier_s) + (3 if old and int(tier_s) > 20 else 0)
                if wins:
                    peak = max(peak, tier)
        return min(cur, MAX_TIER), min(peak, MAX_TIER)

    def _poll(self):
        with self._lock:
            henrik_key = self.henrik_key
            henrik_region = self.henrik_region
            enemy_stats = self.enemy_stats

        r = self.riot
        r.ensure_tokens()
        pres = r.my_presence()
        state = (find_key(pres, "sessionLoopState") or "") if pres else ""
        if state not in ("PREGAME", "INGAME"):
            self._reset()
            return None
        r.ensure_region()
        if not r.region:
            return None
        if state == "PREGAME":
            mid = r.glz("/pregame/v1/players/%s" % r.puuid)["MatchID"]
            m = r.glz("/pregame/v1/matches/%s" % mid)
            self.match_players = [(p["Subject"], "ally", p.get("CharacterID", ""))
                                  for p in (m.get("AllyTeam") or {}).get("Players", [])]
            map_id = m.get("MapID", "")
            self.match_id = None
        else:
            if self.match_id is None:
                mid = r.glz("/core-game/v1/players/%s" % r.puuid)["MatchID"]
                m = r.glz("/core-game/v1/matches/%s" % mid)
                me = next((p for p in m["Players"] if p["Subject"] == r.puuid), {})
                self.match_players = [(p["Subject"], "ally" if p.get("TeamID") == me.get("TeamID") else "enemy",
                                       p.get("CharacterID", "")) for p in m["Players"]]
                self.map_id = m.get("MapID", "")
                self.match_id = mid
            map_id = self.map_id

        stat_subjects = [s for s, team, _a in self.match_players if team == "ally" or enemy_stats]
        try:
            r.ensure_acts()
        except Exception:
            pass
        for s in [s for s in stat_subjects if s not in self.ranks][:self.RANK_LOOKUPS_PER_POLL]:
            try:
                self.ranks[s] = self._ranks(r.pd("/mmr/v1/players/%s" % s))
            except Exception:
                self.ranks[s] = (0, 0)
        try:
            self._fill_kd(stat_subjects, henrik_key, henrik_region)
        except Exception:
            pass

        players = []
        for s, team, agent in self.match_players:
            p = {"t": 0 if team == "ally" else 1, "a": board_text(r.agent_name(agent), AGENT_MAX_LEN),
                 "me": 1 if s == r.puuid else 0}
            if team == "ally" or enemy_stats:
                kd = self.kd.get(s, KD_LOADING)
                cur, peak = self.ranks.get(s, (0, 0))
                p.update({"r": cur, "p": peak, "k": KD_NONE if kd is None else kd})
            else:
                p.update({"r": 0, "p": 0, "k": KD_HIDDEN})
            players.append(p)
        players.sort(key=lambda p: (p["t"], -p["me"], -p["r"], -p["p"]))

        queue = find_key(pres, "queueId") or ""
        return {
            "state": state,
            "map": board_text(r.map_name(map_id), MAP_MAX_LEN),
            "mode": board_text(QUEUE_NAMES.get(queue, queue.upper()), MODE_MAX_LEN),
            "ally": int(find_key(pres, "partyOwnerMatchScoreAllyTeam") or 0),
            "enemy": int(find_key(pres, "partyOwnerMatchScoreEnemyTeam") or 0),
            "players": players[:MAX_PLAYERS],
        }

    def close(self):
        self.riot.close()
