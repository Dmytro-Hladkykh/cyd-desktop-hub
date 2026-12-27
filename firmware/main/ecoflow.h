#pragma once
// EcoFlow developer API: request signing and reply parsing (https://developer.ecoflow.com).

#include "config.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mbedtls/md.h>

inline const char *ecoHost(uint8_t host) {
    return host == 1 ? "https://api.ecoflow.com" : "https://api-e.ecoflow.com";
}

/// hex(HMAC-SHA256("<query>&accessKey=..&nonce=..&timestamp=..", secret)); `query` may be empty.
inline bool ecoSign(const EcoKeys &k, const char *query, const char *nonce, const char *ts, char out[65]) {
    char msg[256];
    int n = snprintf(msg, sizeof(msg), "%s%saccessKey=%s&nonce=%s&timestamp=%s",
                     query, query[0] ? "&" : "", k.access, nonce, ts);
    if (n < 0 || n >= (int)sizeof(msg)) return false;
    uint8_t mac[32];
    if (mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t *)k.secret, strlen(k.secret),
                        (const uint8_t *)msg, (size_t)n, mac) != 0) {
        return false;
    }
    for (int i = 0; i < 32; ++i) snprintf(out + i * 2, 3, "%02x", mac[i]);
    return true;
}

/// Reads API replies as they arrive. A full reply holds hundreds of values, too many for a cJSON tree on this heap.
class EcoScan {
public:
    explicit EcoScan(const char *sn) : sn_(sn) {}

    char code[12]{};      // "0" = success
    bool found = false;   // the station is in the device list
    bool online = false;

    void feed(const char *p, size_t n) {
        for (size_t i = 0; i < n; ++i) feed(p[i]);
    }

    /// False when the reply has no DELTA 2 style fields.
    bool result(cyd::proto::EcoflowUpdate &out) const {
        if (!hasSoc_) return false;
        auto watts = [](float v) { return (uint16_t)std::clamp(v, 0.0f, 65535.0f); };
        out.soc = (uint8_t)std::clamp(soc_, 0.0f, 100.0f);
        out.in_w = watts(in_);
        out.out_w = watts(out_);
        out.remain = (int16_t)std::clamp(remain_, -32767.0f, 32767.0f);
        out.ac_w = watts(ac_);
        out.dc_w = watts(dc_);
        out.pv_w = watts(in_ - acIn_);  // all the input that is not from the wall
        out.temp = (int8_t)std::clamp(temp_, -99.0f, 99.0f);
        out.valid = true;
        return true;
    }

private:
    const char *sn_;
    char key_[32]{}, tok_[40]{};
    size_t len_ = 0;
    bool str_ = false, esc_ = false, wasStr_ = false;
    bool objMine_ = false, objOnline_ = false;
    bool hasSoc_ = false;
    float soc_ = 0, in_ = 0, acIn_ = 0, out_ = 0, remain_ = 0, ac_ = 0, dc_ = 0, temp_ = 0;

    void push(char c) {
        if (len_ + 1 < sizeof(tok_)) tok_[len_++] = c;
        tok_[len_] = '\0';
    }

    void feed(char c) {
        if (str_) {
            if (esc_) { esc_ = false; push(c); }
            else if (c == '\\') esc_ = true;
            else if (c == '"') str_ = false;
            else push(c);
            return;
        }
        switch (c) {
            case '"':
                len_ = 0;
                tok_[0] = '\0';
                str_ = wasStr_ = true;
                return;
            case ':':
                snprintf(key_, sizeof(key_), "%.31s", tok_);
                break;
            case '{':
                objMine_ = objOnline_ = false;
                key_[0] = '\0';
                break;
            case '[': key_[0] = '\0'; break;
            case ',': case '}': case ']':
                value();
                key_[0] = '\0';
                if (c == '}' && objMine_) {
                    found = true;
                    online = objOnline_;
                    objMine_ = false;
                }
                break;
            case ' ': case '\n': case '\r': case '\t': return;
            default: push(c); return;
        }
        len_ = 0;
        tok_[0] = '\0';
        wasStr_ = false;
    }

    void value() {
        if (!key_[0] || !tok_[0]) return;
        auto is = [&](const char *k) { return strcmp(key_, k) == 0; };
        if (is("code") && !code[0]) snprintf(code, sizeof(code), "%.11s", tok_);
        if (is("sn")) objMine_ = strcmp(tok_, sn_) == 0;
        if (wasStr_) return;

        float v = strtof(tok_, nullptr);
        if (!std::isfinite(v)) return;
        if (is("online")) objOnline_ = v != 0;
        else if (is("pd.soc")) { soc_ = v; hasSoc_ = true; }
        else if (is("pd.wattsInSum")) in_ = v;
        else if (is("pd.wattsOutSum")) out_ = v;
        else if (is("pd.remainTime")) remain_ = v;
        else if (is("inv.inputWatts")) acIn_ = v;
        else if (is("inv.outputWatts")) ac_ = v;
        else if (is("bms_bmsStatus.temp")) temp_ = v;
        else {
            for (const char *k : {"pd.carWatts", "pd.usb1Watts", "pd.usb2Watts", "pd.qcUsb1Watts", "pd.qcUsb2Watts",
                                  "pd.typec1Watts", "pd.typec2Watts"}) {
                if (is(k)) dc_ += v;
            }
        }
    }
};
