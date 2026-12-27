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
#include <fstream>
#include <string>
#include <utility>
#include <vector>

using namespace cyd::proto;

template <typename T>
static void emit(FILE *f, const T &msg) {
    uint8_t buf[2048];
    size_t n = encode(msg, buf, sizeof(buf));
    assert(n > 0);
    for (size_t i = 0; i < n; ++i) std::fprintf(f, "%02x", buf[i]);
    std::fprintf(f, "\n");
}

// Next frame written by Rust must decode to exactly `want`, and no truncation of it may decode.
template <typename T>
static void expect(std::istream &in, const T &want) {
    std::string line;
    assert(std::getline(in, line));
    std::vector<uint8_t> buf;
    for (size_t i = 0; i + 1 < line.size(); i += 2) buf.push_back((uint8_t)std::stoi(line.substr(i, 2), nullptr, 16));
    T got{};
    assert(decode(buf.data(), buf.size(), got));
    assert(got == want);
    for (size_t n = 0; n < buf.size(); ++n) assert(!decode(buf.data(), n, got));
}

static void expectOp(std::istream &in, uint8_t op) {
    std::string line;
    assert(std::getline(in, line));
    assert(line.size() == 2 && std::stoi(line, nullptr, 16) == op);
}

// cross emit <file>: write board frames; cross check <file>: verify PC frames.
int main(int argc, char **argv) {
    assert(argc == 3);
    const bool emitting = std::strcmp(argv[1], "emit") == 0;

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

    if (emitting) {
        FILE *f = std::fopen(argv[2], "w");
        assert(f != nullptr);
        BoardHello hello{};
        hello.proto = PROTO_VERSION;
        std::snprintf(hello.id, sizeof(hello.id), "aabbccddeeff");
        std::snprintf(hello.fw, sizeof(hello.fw), "3.0.0");
        hello.settings = settings;
        emit(f, hello);

        SettingsAck ack{};
        ack.ok = true;
        emit(f, ack);

        BoardCmd cmd{};
        std::snprintf(cmd.cmd, sizeof(cmd.cmd), "refresh:val");
        emit(f, cmd);

        EcoflowInfo eco{};
        eco.on = true;
        eco.configured = false;
        emit(f, eco);
        std::fclose(f);
        return 0;
    }

    std::ifstream in(argv[2]);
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
    expect(in, pc);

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
    expect(in, wx);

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
    expect(in, val);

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
    expect(in, tku);

    SettingsPush sp{};
    sp.preview = true;
    sp.settings = settings;
    expect(in, sp);

    expectOp(in, OP_GET_SETTINGS);
    expectOp(in, OP_TRIGGER_TOUCH_CAL);

    Slideshow slide{};
    slide.on = true;
    slide.secs = 300;
    expect(in, slide);

    EcoflowSettings es{};
    es.on = true;
    es.set_keys = true;
    es.host = 1;
    std::snprintf(es.access, sizeof(es.access), "test-access");
    std::snprintf(es.secret, sizeof(es.secret), "test-secret");
    std::snprintf(es.sn, sizeof(es.sn), "R331TEST0000001");
    expect(in, es);

    EcoflowUpdate eu{};
    eu.valid = true;
    eu.online = true;
    eu.soc = 87;
    eu.in_w = 1200;
    eu.out_w = 340;
    eu.remain = -245;
    eu.ac_w = 300;
    eu.dc_w = 40;
    eu.pv_w = 210;
    eu.temp = -4;
    expect(in, eu);
    return 0;
}
"""


def main():
    # Standalone rustc build avoids network fetches and Linux GTK dependencies from the app crate.
    src = ROOT / "app" / "src"
    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        lib_rs = tmp / "lib.rs"
        rs_bin = tmp / "proto_rs_test"
        lib_rs.write_text(
            f'#[path = "{(src / "protocol_gen.rs").as_posix()}"]\npub mod protocol_gen;\n'
            f'#[cfg(test)]\n#[path = "{(src / "protocol_tests.rs").as_posix()}"]\nmod protocol_tests;\n',
            "utf-8",
        )
        (tmp / "cross.cpp").write_text(CPP_SRC, "utf-8")
        cross, to_pc, to_board = tmp / "cross", tmp / "to_pc.hex", tmp / "to_board.hex"
        subprocess.run(
            ["clang++", "-std=c++20", "-Wall", "-Wextra", "-Werror",
             f"-I{ROOT / 'firmware' / 'main'}", str(tmp / "cross.cpp"), "-o", str(cross)],
            check=True,
        )
        subprocess.run(
            ["rustc", "--test", "--edition", "2021", "--cfg", "proto_standalone",
             "--check-cfg", "cfg(proto_standalone)", "--check-cfg", "cfg(test)", str(lib_rs), "-o", str(rs_bin)],
            check=True,
        )
        subprocess.run([str(cross), "emit", str(to_pc)], check=True)
        env = {**os.environ, "CYD_PROTO_TO_PC": str(to_pc), "CYD_PROTO_TO_BOARD": str(to_board)}
        subprocess.run([str(rs_bin), "--quiet"], env=env, check=True)
        subprocess.run([str(cross), "check", str(to_board)], check=True)
        print("Rust <-> C++20 cross-language protocol parity PASSED")


if __name__ == "__main__":
    main()
