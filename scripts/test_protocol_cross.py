#!/usr/bin/env python3
"""Cross-language C++20 <-> Rust byte-for-byte verification for protocol_gen.h & protocol_gen.rs."""

import os
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

CPP_SRC = r"""
#include "protocol_gen.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <utility>

using namespace cyd::proto;

static void write_hex(FILE *f, const uint8_t *buf, size_t n) {
    for (size_t i = 0; i < n; ++i) std::fprintf(f, "%02x", buf[i]);
    std::fprintf(f, "\n");
}

template <typename T>
static void check_and_emit(FILE *f, const T &msg) {
    uint8_t buf[2048];
    size_t n = encode(msg, buf, sizeof(buf));
    assert(n > 0);
    T dec{};
    assert(decode(buf, n, dec));
    uint8_t buf2[2048];
    size_t n2 = encode(dec, buf2, sizeof(buf2));
    assert(n2 == n && std::memcmp(buf, buf2, n) == 0);
    for (size_t trunc = 0; trunc < n; ++trunc) {
        T bad{};
        assert(!decode(buf, trunc, bad));
    }
    write_hex(f, buf, n);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    FILE *f = std::fopen(argv[1], "w");
    assert(f != nullptr);

    BoardSettings settings{};
    std::snprintf(settings.city, sizeof(settings.city), "%s", "\xD0\x9A\xD0\xB8\xD1\x97\xD0\xB2-\xD0\xA6\xD0\xB5\xD0\xBD\xD1\x82\xD1\x80");
    settings.lat = 50.4501f;
    settings.lon = 30.5234f;
    std::snprintf(settings.tz, sizeof(settings.tz), "%s", "EET-2EEST,M3.5.0/3,M10.5.0/4");
    settings.brightness = 80;
    settings.autodim = false;
    settings.autoswitch = true;
    settings.lang = 1;
    settings.enemy_stats = false;
    settings.rotation = 2;
    settings.night_clock = false;
    settings.pc_off_clock = true;
    settings.night_brightness = 8;
    settings.theme = 4;
    const uint32_t cols[5] = {0x11111Bu, 0x1E1E2Eu, 0xCDD6F4u, 0x89B4FAu, 0xF38BA8u};
    std::memcpy(settings.custom_colors, cols, sizeof(cols));
    for (uint8_t i = 0; i < 8; ++i) {
        settings.screens[i].id = i;
        settings.screens[i].on = (i != 3);
    }
    std::swap(settings.screens[1], settings.screens[2]);
    const char *tks[4] = {"BTC", "ETH", "USD/UAH", "EUR/USD"};
    for (int i = 0; i < 4; ++i) std::snprintf(settings.tickers[i], sizeof(settings.tickers[i]), "%s", tks[i]);
    for (int i = 0; i < 6; ++i) {
        if (i == 0) std::snprintf(settings.macros[i].action, sizeof(settings.macros[i].action), "sys:mic_mute");
        else std::snprintf(settings.macros[i].action, sizeof(settings.macros[i].action), "hotkey:f%d", i + 1);
        settings.macros[i].icon = static_cast<uint8_t>(i * 3);
        settings.macros[i].color = static_cast<uint8_t>(i % 6);
        settings.macros[i].toggle = (i % 2 == 0);
        settings.macros[i].has_icon = (i == 5);
    }

    PcUpdate pc{};
    pc.cpu = 42.5f;
    pc.cpu_t = 61.0f;
    pc.cpu_t_approx = true;
    pc.gpu = 77.25f;
    pc.gpu_t = 69.5f;
    pc.ram = 58.5f;
    std::snprintf(pc.ram_gb, sizeof(pc.ram_gb), "18.7/32");
    pc.net_up = 123.4f;
    pc.net_down = 4567.8f;
    pc.flags = PC_FLAG_GAME_VAL | PC_FLAG_HAS_AUDIO | PC_FLAG_HAS_MIC | PC_FLAG_MIC_MUTED;
    pc.has_live = true;
    pc.live.pregame = false;
    std::snprintf(pc.live.map, sizeof(pc.live.map), "Ascent");
    std::snprintf(pc.live.mode, sizeof(pc.live.mode), "COMPETITIVE");
    pc.live.ally = 11;
    pc.live.enemy = 9;
    pc.live.players_count = 1;
    std::snprintf(pc.live.players[0].agent, sizeof(pc.live.players[0].agent), "Jett");
    pc.live.players[0].kd = 1.45f;
    pc.live.players[0].tier = 21;
    pc.live.players[0].peak = 24;
    pc.live.players[0].ally = true;
    pc.live.players[0].me = true;
    pc.has_media = true;
    pc.media.playing = true;
    std::snprintf(pc.media.title, sizeof(pc.media.title), "%s", "\xD0\xA2\xD1\x80\xD0\xB5\xD0\xBA \xD0\x9D\xD0\xB0\xD0\xB6\xD0\xB8\xD0\xB2\xD0\xBE");
    std::snprintf(pc.media.artist, sizeof(pc.media.artist), "Artist");
    pc.media.pos = 95;
    pc.media.dur = 210;
    check_and_emit(f, pc);

    WeatherUpdate wx{};
    wx.valid = true;
    wx.temp = -3.5f;
    wx.feels = -7.0f;
    wx.humidity = 82;
    wx.wind = 4.5f;
    wx.code = 71;
    wx.is_day = false;
    wx.days[0] = {1, 3, -5.0f, 1.5f};
    wx.days[1] = {2, 61, -1.0f, 4.0f};
    wx.days[2] = {3, 0, 0.0f, 7.5f};
    check_and_emit(f, wx);

    ValorantUpdate val{};
    val.busy = false;
    val.configured = true;
    val.valid = true;
    std::snprintf(val.rank, sizeof(val.rank), "ASCENDANT 2");
    val.tier = 22;
    val.rr = 64;
    val.last_change = -18;
    val.has_matches = true;
    val.kd = 1.32f;
    val.hs = 27.5f;
    val.winrate = 56;
    val.sess_w = 3;
    val.sess_l = 2;
    val.sess_valid = true;
    val.sess_rr = 21;
    val.sess_rr_valid = true;
    val.act_delta = 145;
    const int8_t l5[5] = {1, 0, 1, 2, 1};
    std::memcpy(val.last5, l5, sizeof(l5));
    val.rr_hist_count = 3;
    val.rr_hist[0] = 1810;
    val.rr_hist[1] = 1835;
    val.rr_hist[2] = 1817;
    check_and_emit(f, val);

    TickersUpdate tku{};
    tku.items_count = 2;
    std::snprintf(tku.items[0].id, sizeof(tku.items[0].id), "BTC");
    tku.items[0].valid = true;
    tku.items[0].is_fiat = false;
    tku.items[0].price = 98500.5f;
    tku.items[0].chg = 2.35f;
    tku.items[0].has_chg = true;
    tku.items[0].hist_count = 3;
    tku.items[0].hist[0] = 95000.0f;
    tku.items[0].hist[1] = 97200.0f;
    tku.items[0].hist[2] = 98500.5f;
    std::snprintf(tku.items[1].id, sizeof(tku.items[1].id), "USD/UAH");
    tku.items[1].valid = true;
    tku.items[1].is_fiat = true;
    tku.items[1].price = 41.65f;
    tku.items[1].chg = 0.0f;
    tku.items[1].has_chg = false;
    check_and_emit(f, tku);

    SettingsPush sp{};
    sp.preview = true;
    sp.settings = settings;
    check_and_emit(f, sp);

    check_and_emit(f, GetSettings{});
    check_and_emit(f, TriggerTouchCal{});

    BoardHello hello{};
    hello.proto = PROTO_VERSION;
    std::snprintf(hello.id, sizeof(hello.id), "aabbccddeeff");
    std::snprintf(hello.fw, sizeof(hello.fw), "3.0.0");
    hello.settings = settings;
    check_and_emit(f, hello);

    SettingsAck ack{};
    ack.ok = true;
    check_and_emit(f, ack);

    BoardCmd cmd{};
    std::snprintf(cmd.cmd, sizeof(cmd.cmd), "refresh:val");
    check_and_emit(f, cmd);

    std::fclose(f);
    return 0;
}
"""


def main():
    with tempfile.TemporaryDirectory() as td:
        td_path = Path(td)
        cpp_file = td_path / "cross.cpp"
        bin_file = td_path / "cross"
        hex_file = td_path / "vectors.hex"
        cpp_file.write_text(CPP_SRC, "utf-8")

        subprocess.run(
            ["clang++", "-std=c++20", "-Wall", "-Wextra", "-Werror",
             f"-I{ROOT / 'firmware' / 'main'}", str(cpp_file), "-o", str(bin_file)],
            check=True,
        )
        subprocess.run([str(bin_file), str(hex_file)], check=True)
        print(f"C++20 cross harness OK ({len(hex_file.read_text().splitlines())} vectors)")

        rs_bin = td_path / "proto_rs_test"
        subprocess.run(
            ["rustc", "--test", "--edition", "2021",
             str(ROOT / "app" / "src" / "protocol_gen.rs"), "-o", str(rs_bin)],
            check=True,
        )
        env = os.environ.copy()
        env["CYD_PROTO_HEX_FILE"] = str(hex_file)
        subprocess.run([str(rs_bin), "--nocapture"], env=env, check=True)
        print("Rust <-> C++20 cross-language protocol parity PASSED")


if __name__ == "__main__":
    main()
