#!/usr/bin/env python3
"""Host C++ wire-contract test for Northbound v2 frames + DisplayImage validator.

Compiles main/protocol/northbound_frames.cc against ESP-IDF's cJSON source (or
system cJSON) and asserts every GatewayFrame / CoreFrame matches hm-core's
crates/hm-core/src/gateway/frames.rs byte-for-byte.
"""

from pathlib import Path
import os
import subprocess
import tempfile
import sys

ROOT = Path(__file__).resolve().parent.parent.parent

HARNESS_CPP = r"""
#include <cassert>
#include <cJSON.h>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "protocol/clock_sync.h"
#include "protocol/discovery.h"
#include "protocol/image_validator.h"
#include "protocol/northbound_frames.h"

static void CheckFieldEq(const cJSON* obj, const char* key, const char* expected) {
    const cJSON* it = cJSON_GetObjectItemCaseSensitive(obj, key);
    assert(cJSON_IsString(it) && std::strcmp(it->valuestring, expected) == 0);
}

static void CheckBoolEq(const cJSON* obj, const char* key, bool expected) {
    const cJSON* it = cJSON_GetObjectItemCaseSensitive(obj, key);
    assert(cJSON_IsBool(it) && (cJSON_IsTrue(it) == expected));
}

int main() {
    // 1. Hello frame (with profile_version and gateway_vad capability)
    hm::HelloDeviceDescriptor dev;
    dev.stable_id = "esp32s3-aabbcc";
    dev.model = "chd-esp32s3-box-lcd35";
    dev.firmware = "0.1.0";
    dev.capabilities = {"audio_in", "audio_out", "play_stream", "remote_mute", "display_image",
                        "gateway_vad"};
    dev.audio_profile = "esp32s3-box-24k";
    std::string hello = hm::EncodeHelloFrame(dev, 120, "tok123", "esp32s3-afe-v1");
    cJSON* root = cJSON_Parse(hello.c_str());
    assert(root != nullptr);
    CheckFieldEq(root, "type", "hello");
    assert(cJSON_GetObjectItemCaseSensitive(root, "protocol")->valueint == 2);
    assert(cJSON_GetObjectItemCaseSensitive(root, "min_protocol")->valueint == 2);
    CheckFieldEq(root, "gateway", "home-mate-gateway-esp32");
    CheckFieldEq(root, "gateway_version", HM_GATEWAY_VERSION_STR);
    assert(std::strcmp(hm::GatewayVersion(), "0.1.1") != 0);
    CheckFieldEq(root, "profile_version", "esp32s3-afe-v1");
    CheckFieldEq(root, "auth_token", "tok123");
    assert(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(root, "devices")) == 1);
    const cJSON* dev0 = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "devices"), 0);
    const cJSON* caps = cJSON_GetObjectItemCaseSensitive(dev0, "capabilities");
    bool has_gw_vad = false;
    for (int i = 0; i < cJSON_GetArraySize(caps); ++i) {
        const cJSON* c = cJSON_GetArrayItem(caps, i);
        if (cJSON_IsString(c) && std::strcmp(c->valuestring, "gateway_vad") == 0) has_gw_vad = true;
    }
    assert(has_gw_vad);
    cJSON_Delete(root);

    // 2. AudioChunk with vad_speech & echo_gated
    int16_t pcm[4] = {100, -200, 300, -400};
    std::string chunk = hm::EncodeAudioChunkFrame("esp32s3-aabbcc", 1700000001000ULL, 42,
                                                  pcm, 4, 16000, 1, "mono", true, false);
    root = cJSON_Parse(chunk.c_str());
    assert(root != nullptr);
    CheckFieldEq(root, "type", "audio_chunk");
    CheckFieldEq(root, "format", "s16le");
    CheckFieldEq(root, "layout", "mono");
    CheckBoolEq(root, "vad_speech", true);
    CheckBoolEq(root, "echo_gated", false);
    std::vector<uint8_t> dec;
    assert(hm::Base64Decode(cJSON_GetObjectItemCaseSensitive(root, "pcm_b64")->valuestring, &dec));
    assert(dec.size() == sizeof(pcm));
    assert(std::memcmp(dec.data(), pcm, sizeof(pcm)) == 0);
    cJSON_Delete(root);

    // 3. MuteState: core_set echoes task_id; touch omits task_id
    std::string m_core = hm::EncodeMuteStateFrame("esp32s3-aabbcc", 1000, 5, true, "core_set", "M-99");
    root = cJSON_Parse(m_core.c_str());
    CheckFieldEq(root, "type", "mute_state");
    CheckFieldEq(root, "source", "core_set");
    CheckFieldEq(root, "task_id", "M-99");
    CheckBoolEq(root, "muted", true);
    cJSON_Delete(root);

    std::string m_touch = hm::EncodeMuteStateFrame("esp32s3-aabbcc", 1001, 6, false, "touch", std::nullopt);
    root = cJSON_Parse(m_touch.c_str());
    assert(cJSON_GetObjectItemCaseSensitive(root, "task_id") == nullptr);
    cJSON_Delete(root);

    // 4. LocalExitFlushed & Keyword ordering frames
    std::string flushed = hm::EncodeLocalExitFlushedFrame("esp32s3-aabbcc", "退下吧", 2000, 12);
    root = cJSON_Parse(flushed.c_str());
    CheckFieldEq(root, "type", "local_exit_flushed");
    CheckFieldEq(root, "keyword", "退下吧");
    cJSON_Delete(root);

    std::string kw = hm::EncodeKeywordFrame("esp32s3-aabbcc", 2001, 7, "你好小智", false, -18.5f,
                                            64ULL, 24.5f, std::string("wake"));
    root = cJSON_Parse(kw.c_str());
    CheckFieldEq(root, "type", "keyword");
    CheckFieldEq(root, "keyword", "你好小智");
    CheckBoolEq(root, "self_heard", false);
    assert(cJSON_GetObjectItemCaseSensitive(root, "lag_ms")->valueint == 64);
    assert(cJSON_GetObjectItemCaseSensitive(root, "snr_db")->valuedouble > 24.0);
    CheckFieldEq(root, "class", "wake");
    cJSON_Delete(root);

    // 4b. WallClockSync: unsynced returns 0 (never 1970 uptime), RTT/2 compensated monotonic clock
    {
        hm::WallClockSync clk;
        assert(!clk.IsSynced());
        assert(clk.NowEpochMs(123456) == 0);
        // Invalid pre-2023 epoch must not mark clock synced.
        assert(clk.ApplyTimeSet(5000ULL, 123456, 20) == 0);
        assert(!clk.IsSynced());
        assert(clk.NowEpochMs(200000) == 0);
        // Valid time_set with 40 ms RTT adds +20 ms half-RTT compensation.
        const uint64_t adj = clk.ApplyTimeSet(1796500000000ULL, 200000, 40);
        assert(adj == 1796500000020ULL);
        assert(clk.IsSynced());
        assert(clk.NowEpochMs(200000) == 1796500000020ULL);
        assert(clk.NowEpochMs(201500) == 1796500001520ULL);
        // RTT compensation is clamped at kMaxCompensatedRttMs (2000 ms -> +1000 ms max).
        assert(clk.ApplyTimeSet(1796500010000ULL, 210000, 99999) == 1796500011000ULL);
        // Backwards mono_ms never underflows.
        assert(clk.NowEpochMs(209000) == 1796500011000ULL);
    }

    // 5. ModeReport (full + device AEC vs half + none)
    hm::DuplexState ds{"full", "full", "full", "full"};
    hm::AecState aec{"device", "available"};
    std::string mr = hm::EncodeModeReportFrame("esp32s3-aabbcc", ds, aec);
    root = cJSON_Parse(mr.c_str());
    CheckFieldEq(root, "type", "mode_report");
    CheckFieldEq(cJSON_GetObjectItemCaseSensitive(root, "duplex"), "effective", "full");
    CheckFieldEq(cJSON_GetObjectItemCaseSensitive(root, "aec"), "owner", "device");
    cJSON_Delete(root);

    // 6. CoreFrame parsing: HelloAck, PlayBegin, PlayChunk, Stop, ModeSet, MuteSet, TimeSet, DisplayImage, DismissImage, Unknown
    hm::CoreFrame f;
    const char* ack_json = R"({"type":"hello_ack","protocol":2,"min_protocol":2,"core_version":"0.4.1","generation":7})";
    assert(hm::ParseCoreFrame(ack_json, std::strlen(ack_json), &f));
    assert(f.type == hm::CoreFrameType::kHelloAck && f.protocol == 2 && f.generation == 7);

    const char* pb_json = R"({"type":"play_begin","task_id":"P-1","device":"esp32s3-aabbcc","content_ref":"tts","audio":{"format":"pcm_s16le","sample_rate":24000,"channels":1},"channel":"voice","text":"你好世界"})";
    assert(hm::ParseCoreFrame(pb_json, std::strlen(pb_json), &f));
    assert(f.type == hm::CoreFrameType::kPlayBegin && f.text == "你好世界" && f.audio.sample_rate == 24000);

    const char* di_json = R"({"type":"display_image","device":"esp32s3-aabbcc","task_id":"IMG-1","format":"png","width":480,"height":320,"image_b64":"AAAA","duration_ms":8000})";
    assert(hm::ParseCoreFrame(di_json, std::strlen(di_json), &f));
    assert(f.type == hm::CoreFrameType::kDisplayImage && f.image_width == 480 && f.image_height == 320 && f.duration_ms == 8000);

    const char* dm_json = R"({"type":"dismiss_image","device":"esp32s3-aabbcc","task_id":"IMG-2"})";
    assert(hm::ParseCoreFrame(dm_json, std::strlen(dm_json), &f));
    assert(f.type == hm::CoreFrameType::kDismissImage && f.task_id == "IMG-2");

    const char* wx_json = R"({"type":"weather_set","temp_c":21.6,"code":61})";
    assert(hm::ParseCoreFrame(wx_json, std::strlen(wx_json), &f));
    assert(f.type == hm::CoreFrameType::kWeatherSet && f.weather_valid &&
           f.weather_temp_c == 22 && f.weather_code == 61);

    const char* wx_bad = R"({"type":"weather_set","temp_c":200,"code":0})";
    assert(hm::ParseCoreFrame(wx_bad, std::strlen(wx_bad), &f));
    assert(f.type == hm::CoreFrameType::kWeatherSet && !f.weather_valid);

    const char* unk_json = R"({"type":"future_frame_v3","foo":123})";
    assert(hm::ParseCoreFrame(unk_json, std::strlen(unk_json), &f));
    assert(f.type == hm::CoreFrameType::kUnknown);

    // 6a. Numeric range / UB guard on huge or negative u64 fields
    const char* huge_u64_json = R"({"type":"display_image","device":"esp32s3-aabbcc","task_id":"IMG-UB","format":"png","width":1e30,"height":-5,"image_b64":"AAAA","duration_ms":1e40})";
    assert(hm::ParseCoreFrame(huge_u64_json, std::strlen(huge_u64_json), &f));
    assert(f.type == hm::CoreFrameType::kDisplayImage);
    assert(f.image_width == 0 && f.image_height == 0 && f.duration_ms == 8000);

    // 6b. PlayBegin / Play audio.format validation
    assert(hm::IsSupportedPlaybackAudioFormat("pcm_s16le", true));
    assert(hm::IsSupportedPlaybackAudioFormat("s16le", true));
    assert(hm::IsSupportedPlaybackAudioFormat("PCM_S16LE", true));
    assert(hm::IsSupportedPlaybackAudioFormat("", true));
    assert(!hm::IsSupportedPlaybackAudioFormat("wav", true));
    assert(!hm::IsSupportedPlaybackAudioFormat("mp3", true));
    assert(!hm::IsSupportedPlaybackAudioFormat("opus", true));
    assert(hm::IsSupportedPlaybackAudioFormat("wav", false));
    assert(hm::IsSupportedPlaybackAudioFormat("WAV", false));
    assert(hm::IsSupportedPlaybackAudioFormat("pcm_s16le", false));
    assert(hm::IsSupportedPlaybackAudioFormat("s16le", false));
    assert(hm::IsSupportedPlaybackAudioFormat("", false));
    assert(!hm::IsSupportedPlaybackAudioFormat("mp3", false));
    assert(!hm::IsSupportedPlaybackAudioFormat("opus", false));
    assert(!hm::IsSupportedPlaybackAudioFormat("aac", false));

    // Error PlayReceipt encoding for rejected audio format
    std::string err_pr = hm::EncodePlayReceiptFrame("P-bad", "failed", 1236, "unsupported_audio_format:mp3");
    root = cJSON_Parse(err_pr.c_str());
    assert(root != nullptr);
    CheckFieldEq(root, "type", "play_receipt");
    CheckFieldEq(root, "task_id", "P-bad");
    CheckFieldEq(root, "stage", "failed");
    CheckFieldEq(root, "detail", "unsupported_audio_format:mp3");
    cJSON_Delete(root);

    // 6c. Strict RIFF/WAVE PCM16 parser (ParseWavPcm16)
    auto build_wav = [](uint16_t audio_fmt, uint16_t ch, uint32_t rate, uint16_t bps,
                        bool with_junk, bool with_data, size_t pcm_len) {
        std::vector<uint8_t> w = {'R','I','F','F', 0,0,0,0, 'W','A','V','E'};
        auto push_u16 = [&](uint16_t v) {
            w.push_back(static_cast<uint8_t>(v & 0xFF));
            w.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        };
        auto push_u32 = [&](uint32_t v) {
            w.push_back(static_cast<uint8_t>(v & 0xFF));
            w.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
            w.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
            w.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
        };
        if (with_junk) {
            w.insert(w.end(), {'J','U','N','K'});
            push_u32(3);  // odd size to verify pad-byte handling
            w.insert(w.end(), {1, 2, 3, 0});
        }
        w.insert(w.end(), {'f','m','t',' '});
        push_u32(16);
        push_u16(audio_fmt);
        push_u16(ch);
        push_u32(rate);
        push_u32(rate * ch * (bps / 8));
        push_u16(static_cast<uint16_t>(ch * (bps / 8)));
        push_u16(bps);
        if (with_data) {
            w.insert(w.end(), {'d','a','t','a'});
            push_u32(static_cast<uint32_t>(pcm_len));
            for (size_t i = 0; i < pcm_len; ++i) w.push_back(static_cast<uint8_t>(i & 0xFF));
        }
        return w;
    };
    hm::ParsedWavPcm16 wav;
    // Valid 16 kHz mono PCM16 WAV with odd-length JUNK chunk before fmt/data
    auto w16 = build_wav(1, 1, 16000, 16, true, true, 160);
    assert(hm::ParseWavPcm16(w16.data(), w16.size(), true, &wav));
    assert(wav.is_wav && wav.sample_rate == 16000 && wav.channels == 1 && wav.data_bytes == 160);

    // Valid 44.1 kHz stereo PCM16 WAV
    auto w44 = build_wav(1, 2, 44100, 16, false, true, 100);
    assert(hm::ParseWavPcm16(w44.data(), w44.size(), true, &wav));
    assert(wav.is_wav && wav.sample_rate == 44100 && wav.channels == 2 && wav.data_bytes == 100);

    // IEEE float WAV (audio_fmt == 3) rejected
    auto w_float = build_wav(3, 1, 24000, 32, false, true, 64);
    assert(!hm::ParseWavPcm16(w_float.data(), w_float.size(), true, &wav));
    assert(wav.error == "unsupported_wav_codec");

    // 8-bit PCM WAV rejected
    auto w_8bit = build_wav(1, 1, 16000, 8, false, true, 64);
    assert(!hm::ParseWavPcm16(w_8bit.data(), w_8bit.size(), true, &wav));
    assert(wav.error == "unsupported_wav_codec");

    // 6-channel WAV rejected
    auto w_6ch = build_wav(1, 6, 48000, 16, false, true, 96);
    assert(!hm::ParseWavPcm16(w_6ch.data(), w_6ch.size(), true, &wav));
    assert(wav.error == "unsupported_wav_params");

    // WAV missing data chunk rejected
    auto w_nodata = build_wav(1, 1, 24000, 16, false, false, 0);
    assert(!hm::ParseWavPcm16(w_nodata.data(), w_nodata.size(), true, &wav));
    assert(wav.error == "missing_wav_data");

    // Raw non-RIFF bytes: accepted when require_wav=false, rejected when require_wav=true
    std::vector<uint8_t> raw_pcm = {0x01, 0x02, 0x03, 0x04, 0x05};
    assert(hm::ParseWavPcm16(raw_pcm.data(), raw_pcm.size(), false, &wav));
    assert(!wav.is_wav && wav.data_offset == 0 && wav.data_bytes == 4);
    assert(!hm::ParseWavPcm16(raw_pcm.data(), raw_pcm.size(), true, &wav));
    assert(wav.error == "missing_wav_header");

    // 7. ImageHeaderValidator (mirrors hm-core Phase 4 validator)
    // Valid PNG 480x320
    std::vector<uint8_t> png = {0x89,'P','N','G',0x0D,0x0A,0x1A,0x0A, 0,0,0,13, 'I','H','D','R',
                                0,0,0x01,0xE0, 0,0,0x01,0x40, 8,2,0,0,0};
    auto vr = hm::ValidateDisplayImage(png.data(), png.size());
    assert(vr.ok && vr.format == hm::ImageFormat::kPng && vr.width == 480 && vr.height == 320);

    // Oversized PNG 481x320 rejected
    png[19] = 0xE1;
    assert(!hm::ValidateDisplayImage(png.data(), png.size()).ok);

    // <24B rejected
    assert(!hm::ValidateDisplayImage(png.data(), 23).ok);

    // Baseline JPEG SOF0 320x240 accepted
    std::vector<uint8_t> jpg0 = {
        0xFF, 0xD8,
        0xFF, 0xE0, 0x00, 0x0A, 'J','F','I','F',0,1,1,0,
        0xFF, 0xC0, 0x00, 0x0B, 8, 0x00, 0xF0, 0x01, 0x40, 1, 1, 0x11, 0,
        0xFF, 0xDA, 0x00, 0x08, 1, 1, 0, 0, 63, 0,
        0xFF, 0xD9
    };
    vr = hm::ValidateDisplayImage(jpg0.data(), jpg0.size());
    assert(vr.ok && vr.format == hm::ImageFormat::kJpegBaseline && vr.width == 320 && vr.height == 240);

    // Progressive JPEG SOF2 rejected
    jpg0[15] = 0xC2;
    vr = hm::ValidateDisplayImage(jpg0.data(), jpg0.size());
    assert(!vr.ok);

    // Malformed JPEG with stuffed 0xFF 0x00 before SOS rejected
    jpg0[15] = 0xC0;
    std::vector<uint8_t> jpg_stuffed = {0xFF, 0xD8, 0xFF, 0x00, 0x00, 0x04, 0x11, 0x22};
    jpg_stuffed.insert(jpg_stuffed.end(), jpg0.begin() + 2, jpg0.end());
    assert(!hm::ValidateDisplayImage(jpg_stuffed.data(), jpg_stuffed.size()).ok);

    // >512 KiB rejected
    std::vector<uint8_t> huge(512 * 1024 + 1, 0);
    std::memcpy(huge.data(), jpg0.data(), jpg0.size());
    assert(!hm::ValidateDisplayImage(huge.data(), huge.size()).ok);

    // 8. Additional GatewayFrame builders round-trip checks
    for (const auto& line : {
             hm::EncodeDeviceStatusFrame("esp32s3-aabbcc", true, "registered", &dev),
             hm::EncodeVolumeReceiptFrame("V-1", "esp32s3-aabbcc", 0.65),
             hm::EncodeKwsReportFrame("esp32s3-aabbcc", "running", "esp_sr_wakenet9", 3, 0),
             hm::EncodeEchoHealthFrame("esp32s3-aabbcc", "healthy", 0),
             hm::EncodeMicReportFrame("esp32s3-aabbcc", true),
             hm::EncodeWakeFrame("esp32s3-aabbcc", 1234, 9),
             hm::EncodeButtonFrame("esp32s3-aabbcc", 1235, 10, "action_press"),
             hm::EncodePlayReceiptFrame("P-1", "device_confirmed", 1236),
             hm::EncodePlayFinishedFrame("esp32s3-aabbcc", "P-1", 2500, 1237),
             hm::EncodeStopReceiptFrame("P-1", "device_confirmed", 1200),
             hm::EncodeProtocolErrorFrame("version_mismatch"),
         }) {
        cJSON* obj = cJSON_Parse(line.c_str());
        assert(obj != nullptr && cJSON_IsString(cJSON_GetObjectItemCaseSensitive(obj, "type")));
        cJSON_Delete(obj);
    }

    // 9. Multi-Core LAN discovery ranking (SelectBestCoreCandidate)
    {
        hm::DiscoveredCore closed;
        closed.host_ip = "192.0.2.10";
        closed.voice_gateway_open = false;

        hm::DiscoveredCore auth_only;
        auth_only.host_ip = "192.0.2.11";
        auth_only.voice_gateway_open = true;
        auth_only.auth_required = true;
        auth_only.lan_gateway_exempt = false;

        hm::DiscoveredCore open_exempt;
        open_exempt.host_ip = "192.0.2.12";
        open_exempt.voice_gateway_open = true;
        open_exempt.auth_required = true;
        open_exempt.lan_gateway_exempt = true;

        hm::DiscoveredCore picked;
        // Without a token, prefer open + exempt over auth-only or closed even if seen later.
        assert(hm::SelectBestCoreCandidate({closed, auth_only, open_exempt}, false, &picked));
        assert(picked.host_ip == "192.0.2.12");

        // Without an exempt core, prefer open auth-required over closed.
        assert(hm::SelectBestCoreCandidate({closed, auth_only}, false, &picked));
        assert(picked.host_ip == "192.0.2.11");

        // With a token provisioned, first open core wins (tie score 3).
        assert(hm::SelectBestCoreCandidate({closed, auth_only, open_exempt}, true, &picked));
        assert(picked.host_ip == "192.0.2.11");

        // Empty list returns false.
        assert(!hm::SelectBestCoreCandidate({}, false, &picked));

        // RankCoreCandidates preserves arrival order within score tiers for failover.
        hm::DiscoveredCore open_exempt_2 = open_exempt;
        open_exempt_2.host_ip = "192.0.2.13";
        hm::DiscoveredCore auth_only_2 = auth_only;
        auth_only_2.host_ip = "192.0.2.14";

        const auto no_tok_ranked = hm::RankCoreCandidates(
            {closed, auth_only, open_exempt, auth_only_2, open_exempt_2}, false);
        assert(no_tok_ranked.size() == 5);
        assert(no_tok_ranked[0].host_ip == "192.0.2.12");  // score 3 (1st)
        assert(no_tok_ranked[1].host_ip == "192.0.2.13");  // score 3 (2nd)
        assert(no_tok_ranked[2].host_ip == "192.0.2.11");  // score 2 (1st)
        assert(no_tok_ranked[3].host_ip == "192.0.2.14");  // score 2 (2nd)
        assert(no_tok_ranked[4].host_ip == "192.0.2.10");  // score 1

        // With token provisioned, all open cores tie at score 3 and keep arrival order,
        // enabling automatic failover across open cores if the first rejects the token.
        const auto tok_ranked = hm::RankCoreCandidates(
            {closed, auth_only, open_exempt, auth_only_2}, true);
        assert(tok_ranked.size() == 4);
        assert(tok_ranked[0].host_ip == "192.0.2.11");
        assert(tok_ranked[1].host_ip == "192.0.2.12");
        assert(tok_ranked[2].host_ip == "192.0.2.14");
        assert(tok_ranked[3].host_ip == "192.0.2.10");

        // Session unauthorized-host demotion: when stale NVS token fails on 192.0.2.11,
        // subsequent reconnect immediately prefers exempt 192.0.2.12 and demotes 192.0.2.11 last.
        const auto excl_ranked = hm::RankCoreCandidatesWithExclusions(
            {closed, auth_only, open_exempt, auth_only_2}, true, {"192.0.2.11"});
        assert(excl_ranked.size() == 4);
        assert(excl_ranked[0].host_ip == "192.0.2.12");
        assert(excl_ranked[1].host_ip == "192.0.2.14");
        assert(excl_ranked[2].host_ip == "192.0.2.10");
        assert(excl_ranked[3].host_ip == "192.0.2.11");

        // Stale NVS token retry policy: retry once without token ONLY when Core is
        // lan_gateway_exempt (or !auth_required) and rejected our provisioned token.
        assert(hm::ShouldRetryWithoutAuthToken(open_exempt, true, true));
        assert(!hm::ShouldRetryWithoutAuthToken(auth_only, true, true));
        assert(!hm::ShouldRetryWithoutAuthToken(open_exempt, false, true));
        assert(!hm::ShouldRetryWithoutAuthToken(open_exempt, true, false));
    }

    // 10. CameraCapture parsing & CameraFrame encoding
    {
        assert(std::string(hm::kCameraCapability) == "camera");
        assert(hm::kCameraMaxJpegBytes == 98304U);
        assert(hm::kCameraFrameMaxB64Bytes == 131072U);

        // 10a. Explicit camera_capture
        const char* cap_json =
            R"({"type":"camera_capture","task_id":"cam-1","device":"esp32s3-aabbcc","max_width":800,"quality":16})";
        assert(hm::ParseCoreFrame(cap_json, std::strlen(cap_json), &f));
        assert(f.type == hm::CoreFrameType::kCameraCapture);
        assert(f.task_id == "cam-1");
        assert(f.device == "esp32s3-aabbcc");
        assert(f.max_width == 800U);
        assert(f.quality == 16U);

        // 10b. Omitted max_width / quality -> defaults 640 / 12
        const char* cap_def = R"({"type":"camera_capture","task_id":"cam-2","device":"esp32s3-aabbcc"})";
        assert(hm::ParseCoreFrame(cap_def, std::strlen(cap_def), &f));
        assert(f.type == hm::CoreFrameType::kCameraCapture);
        assert(f.max_width == 640U && f.quality == 12U);

        // 10c. Zero / negative / null / 1e30 -> defaults 640 / 12 without UB
        const char* cap_bad_nums =
            R"({"type":"camera_capture","task_id":"cam-3","device":"esp32s3-aabbcc","max_width":0,"quality":-10})";
        assert(hm::ParseCoreFrame(cap_bad_nums, std::strlen(cap_bad_nums), &f));
        assert(f.max_width == 640U && f.quality == 12U);

        const char* cap_huge_null =
            R"({"type":"camera_capture","task_id":"cam-4","device":"esp32s3-aabbcc","max_width":1e30,"quality":null})";
        assert(hm::ParseCoreFrame(cap_huge_null, std::strlen(cap_huge_null), &f));
        assert(f.max_width == 640U && f.quality == 12U);

        // 10d. Clamping in uint64_t BEFORE narrowing (catches quality=300 wrapping to 44)
        const char* cap_low =
            R"({"type":"camera_capture","task_id":"cam-5","device":"esp32s3-aabbcc","max_width":32,"quality":1})";
        assert(hm::ParseCoreFrame(cap_low, std::strlen(cap_low), &f));
        assert(f.max_width == 160U && f.quality == 4U);

        const char* cap_high =
            R"({"type":"camera_capture","task_id":"cam-6","device":"esp32s3-aabbcc","max_width":99999,"quality":300})";
        assert(hm::ParseCoreFrame(cap_high, std::strlen(cap_high), &f));
        assert(f.max_width == 2048U && f.quality == 63U);

        // 10e. Missing / wrong-type task_id and device -> empty strings, defaults 640 / 12
        const char* cap_wrong = R"({"type":"camera_capture","task_id":123,"device":null})";
        assert(hm::ParseCoreFrame(cap_wrong, std::strlen(cap_wrong), &f));
        assert(f.type == hm::CoreFrameType::kCameraCapture);
        assert(f.task_id.empty() && f.device.empty());
        assert(f.max_width == 640U && f.quality == 12U);

        // 10f. EncodeCameraFrame success with Baseline JPEG (jpg0)
        std::string cf_ok = hm::EncodeCameraFrame("cam-1", "esp32s3-aabbcc", 320, 240,
                                                  jpg0.data(), jpg0.size(), 1700000002000ULL);
        root = cJSON_Parse(cf_ok.c_str());
        assert(root != nullptr);
        CheckFieldEq(root, "type", "camera_frame");
        CheckFieldEq(root, "task_id", "cam-1");
        CheckFieldEq(root, "device", "esp32s3-aabbcc");
        CheckFieldEq(root, "format", "jpeg");
        assert(cJSON_GetObjectItemCaseSensitive(root, "width")->valueint == 320);
        assert(cJSON_GetObjectItemCaseSensitive(root, "height")->valueint == 240);
        assert(static_cast<uint64_t>(cJSON_GetObjectItemCaseSensitive(root, "ts_ms")->valuedouble) ==
               1700000002000ULL);
        assert(cJSON_GetObjectItemCaseSensitive(root, "error") == nullptr);
        std::vector<uint8_t> cf_dec;
        assert(hm::Base64Decode(cJSON_GetObjectItemCaseSensitive(root, "image_b64")->valuestring,
                                &cf_dec));
        assert(cf_dec == jpg0);
        cJSON_Delete(root);

        // 10g. Exact 98304 B -> 131072 B Base64 ceiling passes
        std::vector<uint8_t> max_jpg(98304, 0xAB);
        std::string cf_max = hm::EncodeCameraFrame("cam-max", "esp32s3-aabbcc", 640, 480,
                                                   max_jpg.data(), max_jpg.size(), 1700000003000ULL);
        root = cJSON_Parse(cf_max.c_str());
        assert(root != nullptr);
        assert(cJSON_GetObjectItemCaseSensitive(root, "error") == nullptr);
        const cJSON* b64_item = cJSON_GetObjectItemCaseSensitive(root, "image_b64");
        assert(cJSON_IsString(b64_item) && std::strlen(b64_item->valuestring) == 131072U);
        cJSON_Delete(root);

        // 10h. Oversized 98305 B -> error, image_b64 omitted, width=0, height=0
        std::vector<uint8_t> over_jpg(98305, 0xAB);
        std::string cf_over = hm::EncodeCameraFrame("cam-over", "esp32s3-aabbcc", 640, 480,
                                                    over_jpg.data(), over_jpg.size(), 1700000004000ULL);
        root = cJSON_Parse(cf_over.c_str());
        assert(root != nullptr);
        CheckFieldEq(root, "error", "frame_too_large");
        assert(cJSON_GetObjectItemCaseSensitive(root, "image_b64") == nullptr);
        assert(cJSON_GetObjectItemCaseSensitive(root, "width")->valueint == 0);
        assert(cJSON_GetObjectItemCaseSensitive(root, "height")->valueint == 0);
        cJSON_Delete(root);

        // 10i. Explicit error omits image_b64, width=0, height=0
        std::string cf_err = hm::EncodeCameraFrame("cam-err", "esp32s3-aabbcc", 640, 480,
                                                   jpg0.data(), jpg0.size(), 1700000005000ULL,
                                                   std::string("camera_not_ready"));
        root = cJSON_Parse(cf_err.c_str());
        assert(root != nullptr);
        CheckFieldEq(root, "error", "camera_not_ready");
        assert(cJSON_GetObjectItemCaseSensitive(root, "image_b64") == nullptr);
        assert(cJSON_GetObjectItemCaseSensitive(root, "width")->valueint == 0);
        assert(cJSON_GetObjectItemCaseSensitive(root, "height")->valueint == 0);
        cJSON_Delete(root);

        // 10j. Empty JPEG omits image_b64, emits empty_jpeg
        std::string cf_empty = hm::EncodeCameraFrame("cam-empty", "esp32s3-aabbcc", 640, 480,
                                                     nullptr, 0, 1700000006000ULL);
        root = cJSON_Parse(cf_empty.c_str());
        assert(root != nullptr);
        CheckFieldEq(root, "error", "empty_jpeg");
        assert(cJSON_GetObjectItemCaseSensitive(root, "image_b64") == nullptr);
        assert(cJSON_GetObjectItemCaseSensitive(root, "width")->valueint == 0);
        assert(cJSON_GetObjectItemCaseSensitive(root, "height")->valueint == 0);
        cJSON_Delete(root);
    }

    std::cout << "test_northbound_contract: ALL PASSED\n";
    return 0;
}
"""


def find_cjson() -> tuple[Path | None, Path | None, list[str]]:
    env_dir = os.environ.get("CJSON_DIR", "")
    idf_path = os.environ.get("IDF_PATH", "")
    candidates = []
    if env_dir:
        candidates.append(Path(env_dir))
    candidates.append(ROOT / "managed_components/espressif__cjson/cJSON")
    if idf_path:
        candidates.append(Path(idf_path) / "components/json/cJSON")
    candidates.append(Path("/opt/esp/idf/components/json/cJSON"))
    for c in candidates:
        if (c / "cJSON.h").exists() and (c / "cJSON.c").exists():
            return c, c / "cJSON.c", []

    # Fallback: system libcjson (e.g. Debian/Ubuntu libcjson-dev or Homebrew cjson)
    for inc, lib in [
        (Path("/usr/include/cjson"), []),
        (Path("/opt/homebrew/include/cjson"), ["-L/opt/homebrew/lib"]),
        (Path("/usr/local/include/cjson"), ["-L/usr/local/lib"]),
    ]:
        if (inc / "cJSON.h").exists():
            return inc, None, lib + ["-lcjson"]
    raise RuntimeError(
        "cJSON not found; set CJSON_DIR, run an IDF build to populate managed_components/espressif__cjson, "
        "or install libcjson-dev / brew install cjson"
    )


def main() -> int:
    import re
    cmake_txt = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    ver_m = re.search(r'set\s*\(\s*PROJECT_VER\s+"([^"]+)"\s*\)', cmake_txt)
    assert ver_m is not None, "CMakeLists.txt must define PROJECT_VER"
    project_ver = ver_m.group(1)
    assert project_ver != "0.1.1", f"PROJECT_VER unexpectedly stale: {project_ver}"
    frames_h = (ROOT / "main/protocol/northbound_frames.h").read_text(encoding="utf-8")
    assert '"0.1.1"' not in frames_h, "northbound_frames.h must not hardcode stale 0.1.1"
    frames_cc = (ROOT / "main/protocol/northbound_frames.cc").read_text(encoding="utf-8")
    assert "esp_app_get_description()" in frames_cc, "GatewayVersion() must read esp_app_get_description()->version on ESP_PLATFORM"

    cjson_inc, cjson_src, extra_link = find_cjson()
    with tempfile.TemporaryDirectory() as tmp:
        tmp_p = Path(tmp)
        harness = tmp_p / "harness.cc"
        harness.write_text(HARNESS_CPP, encoding="utf-8")
        binary = tmp_p / "test_northbound"
        objs = []
        if cjson_src is not None:
            cjson_obj = tmp_p / "cJSON.o"
            subprocess.run(["cc", "-O2", "-c", str(cjson_src), "-I", str(cjson_inc), "-o", str(cjson_obj)], check=True)
            objs.append(str(cjson_obj))
        subprocess.run([
            "c++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
            f'-DHM_GATEWAY_VERSION_STR="{project_ver}"',
            "-I", str(ROOT / "main"),
            "-I", str(cjson_inc),
            str(harness),
            str(ROOT / "main/protocol/northbound_frames.cc"),
            *objs,
            *extra_link,
            "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], check=True)

        # Verify assets/build_assets.py packs unsigned 16-bit checksum matching
        # Xtensa esp_mmap_assets / AssetsPartition::CalcChecksum16 (bytes >= 0x80).
        import struct
        sample_font = tmp_p / "font_test.bin"
        sample_font.write_bytes(bytes([0x80, 0xFF, 0xFE, 0x01, 0x7F, 0xAA, 0x55]))
        out_assets = tmp_p / "assets.bin"
        subprocess.run(
            [sys.executable, str(ROOT / "assets/build_assets.py"), "-o", str(out_assets), "--font", str(sample_font)],
            check=True,
        )
        raw_assets = out_assets.read_bytes()
        nfiles, stored_sum, body_len = struct.unpack("<III", raw_assets[:12])
        assert nfiles == 2, f"unexpected nfiles {nfiles}"
        assert body_len == len(raw_assets) - 12
        assert stored_sum == (sum(raw_assets[12:]) & 0xFFFF), "assets checksum must be unsigned 16-bit sum"
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
