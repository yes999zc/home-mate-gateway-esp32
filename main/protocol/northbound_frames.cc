// SPDX-License-Identifier: Apache-2.0
// Pure C++ host-testable Home Mate Northbound v2 Wire Protocol Codec.

#include "protocol/northbound_frames.h"

#include <algorithm>
#include <cJSON.h>
#include <cctype>
#include <cmath>
#include <cstring>

#ifdef ESP_PLATFORM
#include <esp_app_desc.h>
#include <mbedtls/base64.h>
#endif

namespace hm {

const char* GatewayVersion() {
#ifdef ESP_PLATFORM
    const esp_app_desc_t* desc = esp_app_get_description();
    if (desc != nullptr && desc->version[0] != '\0') {
        return desc->version;
    }
#endif
#ifdef HM_GATEWAY_VERSION_STR
    return HM_GATEWAY_VERSION_STR;
#else
    return "0.2.0";
#endif
}

namespace {

std::string SerializeAndFree(cJSON* root) {
    if (root == nullptr) {
        return "{}";
    }
    char* raw = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (raw == nullptr) {
        return "{}";
    }
    std::string out(raw);
    cJSON_free(raw);
    return out;
}

cJSON* BuildHelloDeviceObject(const HelloDeviceDescriptor& dev) {
    cJSON* obj = cJSON_CreateObject();
    cJSON_AddStringToObject(obj, "stable_id", dev.stable_id.c_str());
    cJSON_AddStringToObject(obj, "model", dev.model.c_str());
    if (!dev.firmware.empty()) {
        cJSON_AddStringToObject(obj, "firmware", dev.firmware.c_str());
    }
    cJSON* caps = cJSON_AddArrayToObject(obj, "capabilities");
    for (const auto& c : dev.capabilities) {
        cJSON_AddItemToArray(caps, cJSON_CreateString(c.c_str()));
    }
    cJSON_AddStringToObject(obj, "audio_profile", dev.audio_profile.c_str());
    if (!dev.wifi_ssid.empty()) {
        cJSON_AddStringToObject(obj, "wifi_ssid", dev.wifi_ssid.c_str());
    }
    return obj;
}

std::string GetStringField(const cJSON* obj, const char* key) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsString(item) && item->valuestring != nullptr) {
        return std::string(item->valuestring);
    }
    return {};
}

uint64_t GetU64Field(const cJSON* obj, const char* key, uint64_t def = 0) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    // Guard against NaN / Inf / out-of-range doubles so static_cast<uint64_t> never triggers C++ UB.
    if (cJSON_IsNumber(item) && std::isfinite(item->valuedouble) &&
        item->valuedouble >= 0.0 && item->valuedouble <= 9007199254740991.0) {
        return static_cast<uint64_t>(item->valuedouble);
    }
    return def;
}

bool GetBoolField(const cJSON* obj, const char* key, bool def = false) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsBool(item)) {
        return cJSON_IsTrue(item);
    }
    return def;
}

double GetDoubleField(const cJSON* obj, const char* key, double def = 0.0) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsNumber(item) && std::isfinite(item->valuedouble)) {
        return item->valuedouble;
    }
    return def;
}

#ifndef ESP_PLATFORM
static const char kB64Table[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int B64CharVal(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}
#endif

}  // namespace

std::string Base64Encode(const uint8_t* data, size_t len) {
    if (data == nullptr || len == 0) {
        return {};
    }
#ifdef ESP_PLATFORM
    size_t out_len = 0;
    const size_t cap = ((len + 2) / 3) * 4 + 1;
    std::string out(cap, '\0');
    if (mbedtls_base64_encode(reinterpret_cast<unsigned char*>(out.data()), cap, &out_len, data,
                              len) != 0) {
        return {};
    }
    out.resize(out_len);
    return out;
#else
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    size_t i = 0;
    while (i + 3 <= len) {
        const uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                           (static_cast<uint32_t>(data[i + 1]) << 8) |
                           static_cast<uint32_t>(data[i + 2]);
        out.push_back(kB64Table[(v >> 18) & 0x3F]);
        out.push_back(kB64Table[(v >> 12) & 0x3F]);
        out.push_back(kB64Table[(v >> 6) & 0x3F]);
        out.push_back(kB64Table[v & 0x3F]);
        i += 3;
    }
    const size_t rem = len - i;
    if (rem == 1) {
        const uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        out.push_back(kB64Table[(v >> 18) & 0x3F]);
        out.push_back(kB64Table[(v >> 12) & 0x3F]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        const uint32_t v =
            (static_cast<uint32_t>(data[i]) << 16) | (static_cast<uint32_t>(data[i + 1]) << 8);
        out.push_back(kB64Table[(v >> 18) & 0x3F]);
        out.push_back(kB64Table[(v >> 12) & 0x3F]);
        out.push_back(kB64Table[(v >> 6) & 0x3F]);
        out.push_back('=');
    }
    return out;
#endif
}

bool Base64Decode(const std::string& b64, std::vector<uint8_t>* out) {
    if (out == nullptr) {
        return false;
    }
    out->clear();
    if (b64.empty()) {
        return true;
    }
#ifdef ESP_PLATFORM
    size_t out_len = 0;
    const size_t cap = (b64.size() / 4) * 3 + 4;
    out->resize(cap);
    if (mbedtls_base64_decode(out->data(), cap, &out_len,
                              reinterpret_cast<const unsigned char*>(b64.data()),
                              b64.size()) != 0) {
        out->clear();
        return false;
    }
    out->resize(out_len);
    return true;
#else
    if (b64.size() % 4 != 0) {
        return false;
    }
    out->reserve((b64.size() / 4) * 3);
    for (size_t i = 0; i < b64.size(); i += 4) {
        const int a = B64CharVal(static_cast<unsigned char>(b64[i]));
        const int b = B64CharVal(static_cast<unsigned char>(b64[i + 1]));
        const bool pad_c = b64[i + 2] == '=';
        const bool pad_d = b64[i + 3] == '=';
        const int c = pad_c ? 0 : B64CharVal(static_cast<unsigned char>(b64[i + 2]));
        const int d = pad_d ? 0 : B64CharVal(static_cast<unsigned char>(b64[i + 3]));
        if (a < 0 || b < 0 || (!pad_c && c < 0) || (!pad_d && d < 0) || (pad_c && !pad_d)) {
            out->clear();
            return false;
        }
        const uint32_t v = (static_cast<uint32_t>(a) << 18) | (static_cast<uint32_t>(b) << 12) |
                           (static_cast<uint32_t>(c) << 6) | static_cast<uint32_t>(d);
        out->push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        if (!pad_c) out->push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        if (!pad_d) out->push_back(static_cast<uint8_t>(v & 0xFF));
    }
    return true;
#endif
}

bool ParseCoreFrame(const char* json_line, size_t len, CoreFrame* out) {
    if (json_line == nullptr || len == 0 || out == nullptr) {
        return false;
    }
    *out = CoreFrame{};
    cJSON* root = cJSON_ParseWithLength(json_line, len);
    if (root == nullptr || !cJSON_IsObject(root)) {
        if (root != nullptr) cJSON_Delete(root);
        return false;
    }

    out->raw_type = GetStringField(root, "type");
    if (out->raw_type.empty()) {
        cJSON_Delete(root);
        return false;
    }

    if (out->raw_type == "hello_ack") {
        out->type = CoreFrameType::kHelloAck;
        out->protocol = static_cast<uint32_t>(GetU64Field(root, "protocol"));
        out->min_protocol = static_cast<uint32_t>(GetU64Field(root, "min_protocol"));
        out->core_version = GetStringField(root, "core_version");
        out->generation = GetU64Field(root, "generation");
    } else if (out->raw_type == "hello_reject") {
        out->type = CoreFrameType::kHelloReject;
        out->protocol = static_cast<uint32_t>(GetU64Field(root, "protocol"));
        out->min_protocol = static_cast<uint32_t>(GetU64Field(root, "min_protocol"));
        out->core_version = GetStringField(root, "core_version");
        out->reason = GetStringField(root, "reason");
    } else if (out->raw_type == "play" || out->raw_type == "play_begin") {
        out->type =
            (out->raw_type == "play") ? CoreFrameType::kPlay : CoreFrameType::kPlayBegin;
        out->task_id = GetStringField(root, "task_id");
        out->device = GetStringField(root, "device");
        out->content_ref = GetStringField(root, "content_ref");
        out->channel = GetStringField(root, "channel");
        out->text = GetStringField(root, "text");
        out->audio_b64 = GetStringField(root, "audio_b64");
        const cJSON* audio = cJSON_GetObjectItemCaseSensitive(root, "audio");
        if (cJSON_IsObject(audio)) {
            out->audio.format = GetStringField(audio, "format");
            out->audio.sample_rate =
                static_cast<uint32_t>(GetU64Field(audio, "sample_rate", 24000));
            out->audio.channels = static_cast<uint16_t>(GetU64Field(audio, "channels", 1));
        }
    } else if (out->raw_type == "play_chunk") {
        out->type = CoreFrameType::kPlayChunk;
        out->task_id = GetStringField(root, "task_id");
        out->seq = GetU64Field(root, "seq");
        out->audio_b64 = GetStringField(root, "audio_b64");
    } else if (out->raw_type == "play_end") {
        out->type = CoreFrameType::kPlayEnd;
        out->task_id = GetStringField(root, "task_id");
    } else if (out->raw_type == "stop") {
        out->type = CoreFrameType::kStop;
        out->task_id = GetStringField(root, "task_id");
        out->flush = GetBoolField(root, "flush", true);
    } else if (out->raw_type == "volume_set") {
        out->type = CoreFrameType::kVolumeSet;
        out->task_id = GetStringField(root, "task_id");
        out->device = GetStringField(root, "device");
        out->volume_value = GetDoubleField(root, "value", 0.5);
        out->volume_unit = GetStringField(root, "unit");
    } else if (out->raw_type == "mute_set") {
        out->type = CoreFrameType::kMuteSet;
        out->task_id = GetStringField(root, "task_id");
        out->device = GetStringField(root, "device");
        out->muted = GetBoolField(root, "muted", false);
    } else if (out->raw_type == "mode_set") {
        out->type = CoreFrameType::kModeSet;
        out->device = GetStringField(root, "device");
        out->duplex_requested = GetStringField(root, "duplex_requested");
    } else if (out->raw_type == "mic_session") {
        out->type = CoreFrameType::kMicSession;
        out->device = GetStringField(root, "device");
        out->mic_action = GetStringField(root, "action");
        out->mic_mode = GetStringField(root, "mode");
    } else if (out->raw_type == "assistant_state") {
        out->type = CoreFrameType::kAssistantState;
        out->device = GetStringField(root, "device");
        out->assistant_state = GetStringField(root, "state");
    } else if (out->raw_type == "time_set") {
        out->type = CoreFrameType::kTimeSet;
        out->ts_ms = GetU64Field(root, "ts_ms");
    } else if (out->raw_type == "weather_set") {
        out->type = CoreFrameType::kWeatherSet;
        const cJSON* temp_item = cJSON_GetObjectItemCaseSensitive(root, "temp_c");
        const cJSON* code_item = cJSON_GetObjectItemCaseSensitive(root, "code");
        if (!cJSON_IsNumber(code_item)) {
            code_item = cJSON_GetObjectItemCaseSensitive(root, "weather_code");
        }
        if (cJSON_IsNumber(temp_item) && temp_item->valuedouble >= -60.0 &&
            temp_item->valuedouble <= 65.0) {
            out->weather_temp_c = static_cast<int16_t>(std::lround(temp_item->valuedouble));
            const double raw_code = cJSON_IsNumber(code_item) ? code_item->valuedouble : 0.0;
            out->weather_code = (raw_code >= 0.0 && raw_code <= 99.0)
                                    ? static_cast<uint8_t>(std::lround(raw_code))
                                    : 0U;
            out->weather_valid = true;
        }
    } else if (out->raw_type == "display_image") {
        out->type = CoreFrameType::kDisplayImage;
        out->device = GetStringField(root, "device");
        out->task_id = GetStringField(root, "task_id");
        out->image_format = GetStringField(root, "format");
        out->image_width = static_cast<uint32_t>(GetU64Field(root, "width"));
        out->image_height = static_cast<uint32_t>(GetU64Field(root, "height"));
        out->image_b64 = GetStringField(root, "image_b64");
        out->duration_ms = static_cast<uint32_t>(GetU64Field(root, "duration_ms", 8000));
    } else if (out->raw_type == "dismiss_image") {
        out->type = CoreFrameType::kDismissImage;
        out->device = GetStringField(root, "device");
        out->task_id = GetStringField(root, "task_id");
    } else if (out->raw_type == "camera_capture") {
        out->type = CoreFrameType::kCameraCapture;
        out->task_id = GetStringField(root, "task_id");
        out->device = GetStringField(root, "device");
        const uint64_t raw_w = GetU64Field(root, "max_width", 0);
        out->max_width = (raw_w == 0)
                             ? kCameraDefaultMaxWidth
                             : static_cast<uint32_t>(std::clamp<uint64_t>(
                                   raw_w, kCameraMinMaxWidth, kCameraMaxMaxWidth));
        const uint64_t raw_q = GetU64Field(root, "quality", 0);
        out->quality = (raw_q == 0)
                           ? kCameraDefaultQuality
                           : static_cast<uint8_t>(std::clamp<uint64_t>(
                                 raw_q, kCameraMinQuality, kCameraMaxQuality));
    } else {
        out->type = CoreFrameType::kUnknown;
    }

    cJSON_Delete(root);
    return true;
}

bool IsSupportedPlaybackAudioFormat(const std::string& format, bool is_stream) {
    if (format.empty()) {
        return true;
    }
    std::string lower;
    lower.reserve(format.size());
    for (unsigned char c : format) {
        lower.push_back(static_cast<char>(std::tolower(c)));
    }
    if (lower == "pcm_s16le" || lower == "s16le") {
        return true;
    }
    if (!is_stream && lower == "wav") {
        return true;
    }
    return false;
}

bool ParseWavPcm16(const uint8_t* bytes, size_t len, bool require_wav, ParsedWavPcm16* out) {
    if (out == nullptr) {
        return false;
    }
    *out = ParsedWavPcm16{};
    if (bytes == nullptr || len == 0) {
        out->error = "empty_audio_payload";
        return false;
    }

    const bool has_riff =
        (len >= 12) && (std::memcmp(bytes, "RIFF", 4) == 0) &&
        (std::memcmp(bytes + 8, "WAVE", 4) == 0);
    if (!has_riff) {
        if (require_wav) {
            out->error = "missing_wav_header";
            return false;
        }
        out->is_wav = false;
        out->data_offset = 0;
        out->data_bytes = len & ~static_cast<size_t>(1);
        return true;
    }

    bool found_fmt = false;
    bool found_data = false;
    uint16_t audio_fmt = 0;
    uint16_t channels = 0;
    uint32_t sample_rate = 0;
    uint16_t bits_per_sample = 0;
    size_t data_offset = 0;
    size_t data_bytes = 0;

    size_t pos = 12;
    while (pos + 8 <= len) {
        uint32_t chunk_sz = 0;
        std::memcpy(&chunk_sz, bytes + pos + 4, 4);
        const size_t body_off = pos + 8;
        if (std::memcmp(bytes + pos, "fmt ", 4) == 0) {
            if (chunk_sz < 16 || body_off + 16 > len) {
                out->error = "truncated_wav_fmt";
                return false;
            }
            std::memcpy(&audio_fmt, bytes + body_off + 0, 2);
            std::memcpy(&channels, bytes + body_off + 2, 2);
            std::memcpy(&sample_rate, bytes + body_off + 4, 4);
            std::memcpy(&bits_per_sample, bytes + body_off + 14, 2);
            found_fmt = true;
        } else if (std::memcmp(bytes + pos, "data", 4) == 0) {
            data_offset = body_off;
            const size_t avail = len - body_off;
            data_bytes = (chunk_sz == 0 || static_cast<size_t>(chunk_sz) > avail)
                             ? avail
                             : static_cast<size_t>(chunk_sz);
            found_data = true;
            if (found_fmt) {
                break;
            }
        }
        const size_t step = 8 + static_cast<size_t>(chunk_sz) + (chunk_sz & 1U);
        if (step < 8 || step > len - pos) {
            break;
        }
        pos += step;
    }

    if (!found_fmt) {
        out->error = "missing_wav_fmt";
        return false;
    }
    if (audio_fmt != 1 || bits_per_sample != 16) {
        out->error = "unsupported_wav_codec";
        return false;
    }
    if (channels < 1 || channels > 2 || sample_rate < 8000 || sample_rate > 48000) {
        out->error = "unsupported_wav_params";
        return false;
    }
    if (!found_data) {
        out->error = "missing_wav_data";
        return false;
    }

    const size_t frame_bytes = static_cast<size_t>(channels) * sizeof(int16_t);
    out->is_wav = true;
    out->sample_rate = sample_rate;
    out->channels = channels;
    out->data_offset = data_offset;
    out->data_bytes = data_bytes - (data_bytes % frame_bytes);
    return true;
}

std::string EncodeHelloFrame(const HelloDeviceDescriptor& dev,
                             std::optional<uint32_t> aec_tail_ms,
                             const std::string& auth_token,
                             const std::string& profile_version) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "hello");
    cJSON_AddNumberToObject(root, "protocol", kProtocolVersion);
    cJSON_AddNumberToObject(root, "min_protocol", kProtocolVersion);
    cJSON* versions = cJSON_AddArrayToObject(root, "supported_versions");
    cJSON_AddItemToArray(versions, cJSON_CreateNumber(kProtocolVersion));
    cJSON_AddStringToObject(root, "gateway", kGatewayName);
    cJSON_AddStringToObject(root, "gateway_version", GatewayVersion());
    cJSON* devices = cJSON_AddArrayToObject(root, "devices");
    cJSON_AddItemToArray(devices, BuildHelloDeviceObject(dev));
    if (aec_tail_ms.has_value()) {
        cJSON_AddNumberToObject(root, "aec_tail_ms", static_cast<double>(*aec_tail_ms));
    }
    if (!profile_version.empty()) {
        cJSON_AddStringToObject(root, "profile_version", profile_version.c_str());
    }
    if (!auth_token.empty()) {
        cJSON_AddStringToObject(root, "auth_token", auth_token.c_str());
    }
    return SerializeAndFree(root);
}

std::string EncodeDeviceStatusFrame(const std::string& device,
                                    bool online,
                                    const std::string& reason,
                                    const HelloDeviceDescriptor* descriptor) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "device_status");
    cJSON_AddStringToObject(root, "device", device.c_str());
    cJSON_AddBoolToObject(root, "online", online);
    cJSON_AddStringToObject(root, "reason", reason.c_str());
    if (descriptor != nullptr) {
        cJSON_AddItemToObject(root, "descriptor", BuildHelloDeviceObject(*descriptor));
    }
    return SerializeAndFree(root);
}

std::string EncodeModeReportFrame(const std::string& device,
                                  const DuplexState& duplex,
                                  const AecState& aec) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "mode_report");
    cJSON_AddStringToObject(root, "device", device.c_str());
    cJSON* dup = cJSON_AddObjectToObject(root, "duplex");
    cJSON_AddStringToObject(dup, "capability", duplex.capability.c_str());
    cJSON_AddStringToObject(dup, "requested", duplex.requested.c_str());
    cJSON_AddStringToObject(dup, "negotiated", duplex.negotiated.c_str());
    cJSON_AddStringToObject(dup, "effective", duplex.effective.c_str());
    cJSON* aec_obj = cJSON_AddObjectToObject(root, "aec");
    cJSON_AddStringToObject(aec_obj, "owner", aec.owner.c_str());
    cJSON_AddStringToObject(aec_obj, "reference", aec.reference.c_str());
    return SerializeAndFree(root);
}

std::string EncodeMuteStateFrame(const std::string& device,
                                 uint64_t ts_ms,
                                 uint64_t seq,
                                 bool muted,
                                 const std::string& source,
                                 const std::optional<std::string>& task_id) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "mute_state");
    cJSON_AddStringToObject(root, "device", device.c_str());
    cJSON_AddNumberToObject(root, "ts", static_cast<double>(ts_ms));
    cJSON_AddNumberToObject(root, "seq", static_cast<double>(seq));
    cJSON_AddBoolToObject(root, "muted", muted);
    cJSON_AddStringToObject(root, "source", source.c_str());
    if (task_id.has_value() && !task_id->empty()) {
        cJSON_AddStringToObject(root, "task_id", task_id->c_str());
    }
    return SerializeAndFree(root);
}

std::string EncodeVolumeReceiptFrame(const std::string& task_id,
                                     const std::string& device,
                                     double effective_linear,
                                     const std::string& stage) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "volume_receipt");
    cJSON_AddStringToObject(root, "task_id", task_id.c_str());
    cJSON_AddNumberToObject(root, "effective", effective_linear);
    cJSON_AddStringToObject(root, "unit", "linear");
    cJSON_AddStringToObject(root, "stage", stage.c_str());
    if (!device.empty()) {
        cJSON_AddStringToObject(root, "device", device.c_str());
    }
    return SerializeAndFree(root);
}

std::string EncodeKwsReportFrame(const std::string& device,
                                 const std::string& state,
                                 const std::string& detail,
                                 uint64_t detections,
                                 uint32_t local_exit) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "kws_report");
    cJSON_AddStringToObject(root, "device", device.c_str());
    cJSON_AddStringToObject(root, "state", state.c_str());
    cJSON_AddStringToObject(root, "detail", detail.c_str());
    cJSON_AddNumberToObject(root, "detections", static_cast<double>(detections));
    cJSON_AddNumberToObject(root, "local_exit", static_cast<double>(local_exit));
    return SerializeAndFree(root);
}

std::string EncodeEchoHealthFrame(const std::string& device,
                                  const std::string& health,
                                  uint64_t degraded_ms,
                                  const std::optional<std::string>& reason) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "echo_health");
    cJSON_AddStringToObject(root, "device", device.c_str());
    cJSON_AddStringToObject(root, "health", health.c_str());
    cJSON_AddNumberToObject(root, "degraded_ms", static_cast<double>(degraded_ms));
    if (reason.has_value() && !reason->empty()) {
        cJSON_AddStringToObject(root, "reason", reason->c_str());
    }
    return SerializeAndFree(root);
}

std::string EncodeMicReportFrame(const std::string& device,
                                 bool active,
                                 const std::string& layout,
                                 uint32_t sample_rate,
                                 uint16_t channels,
                                 const std::optional<std::string>& detail) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "mic_report");
    cJSON_AddStringToObject(root, "device", device.c_str());
    cJSON_AddBoolToObject(root, "active", active);
    if (!layout.empty()) {
        cJSON_AddStringToObject(root, "layout", layout.c_str());
    }
    cJSON_AddNumberToObject(root, "sample_rate", static_cast<double>(sample_rate));
    cJSON_AddNumberToObject(root, "channels", static_cast<double>(channels));
    if (detail.has_value() && !detail->empty()) {
        cJSON_AddStringToObject(root, "detail", detail->c_str());
    }
    return SerializeAndFree(root);
}

std::string EncodeWakeFrame(const std::string& device, uint64_t ts_ms, uint64_t seq) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "wake");
    cJSON_AddStringToObject(root, "device", device.c_str());
    cJSON_AddNumberToObject(root, "ts", static_cast<double>(ts_ms));
    cJSON_AddNumberToObject(root, "seq", static_cast<double>(seq));
    return SerializeAndFree(root);
}

std::string EncodeKeywordFrame(const std::string& device,
                               uint64_t ts_ms,
                               uint64_t seq,
                               const std::string& keyword,
                               bool self_heard,
                               std::optional<float> rms_dbfs,
                               std::optional<uint64_t> lag_ms,
                               std::optional<float> snr_db,
                               const std::optional<std::string>& word_class) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "keyword");
    cJSON_AddStringToObject(root, "device", device.c_str());
    cJSON_AddNumberToObject(root, "ts", static_cast<double>(ts_ms));
    cJSON_AddNumberToObject(root, "seq", static_cast<double>(seq));
    cJSON_AddStringToObject(root, "keyword", keyword.c_str());
    cJSON_AddBoolToObject(root, "self_heard", self_heard);
    if (rms_dbfs.has_value() && std::isfinite(*rms_dbfs) && *rms_dbfs >= -200.0f) {
        cJSON_AddNumberToObject(root, "rms_dbfs", static_cast<double>(*rms_dbfs));
    }
    if (lag_ms.has_value()) {
        cJSON_AddNumberToObject(root, "lag_ms", static_cast<double>(*lag_ms));
    }
    if (snr_db.has_value() && std::isfinite(*snr_db)) {
        cJSON_AddNumberToObject(root, "snr_db", static_cast<double>(*snr_db));
    }
    if (word_class.has_value() && !word_class->empty()) {
        cJSON_AddStringToObject(root, "class", word_class->c_str());
    }
    return SerializeAndFree(root);
}

std::string EncodeButtonFrame(const std::string& device,
                              uint64_t ts_ms,
                              uint64_t seq,
                              const std::string& action) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "button");
    cJSON_AddStringToObject(root, "device", device.c_str());
    cJSON_AddNumberToObject(root, "ts", static_cast<double>(ts_ms));
    cJSON_AddNumberToObject(root, "seq", static_cast<double>(seq));
    cJSON_AddStringToObject(root, "action", action.c_str());
    return SerializeAndFree(root);
}

std::string EncodeAudioChunkFrame(const std::string& device,
                                  uint64_t ts_ms,
                                  uint64_t seq,
                                  const int16_t* pcm,
                                  size_t sample_count,
                                  uint32_t sample_rate,
                                  uint16_t channels,
                                  const std::string& layout,
                                  std::optional<bool> vad_speech,
                                  std::optional<bool> echo_gated) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "audio_chunk");
    cJSON_AddStringToObject(root, "device", device.c_str());
    cJSON_AddNumberToObject(root, "ts", static_cast<double>(ts_ms));
    cJSON_AddNumberToObject(root, "seq", static_cast<double>(seq));
    const std::string b64 = Base64Encode(reinterpret_cast<const uint8_t*>(pcm),
                                         sample_count * sizeof(int16_t));
    cJSON_AddStringToObject(root, "pcm_b64", b64.c_str());
    cJSON_AddStringToObject(root, "format", "s16le");
    cJSON_AddNumberToObject(root, "sample_rate", static_cast<double>(sample_rate));
    cJSON_AddNumberToObject(root, "channels", static_cast<double>(channels));
    cJSON_AddStringToObject(root, "layout", layout.c_str());
    if (vad_speech.has_value()) {
        cJSON_AddBoolToObject(root, "vad_speech", *vad_speech);
    }
    if (echo_gated.has_value()) {
        cJSON_AddBoolToObject(root, "echo_gated", *echo_gated);
    }
    return SerializeAndFree(root);
}

std::string EncodePlayReceiptFrame(const std::string& task_id,
                                   const std::string& stage,
                                   uint64_t ts_ms,
                                   const std::optional<std::string>& detail) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "play_receipt");
    cJSON_AddStringToObject(root, "task_id", task_id.c_str());
    cJSON_AddStringToObject(root, "stage", stage.c_str());
    cJSON_AddNumberToObject(root, "ts", static_cast<double>(ts_ms));
    if (detail.has_value() && !detail->empty()) {
        cJSON_AddStringToObject(root, "detail", detail->c_str());
    }
    return SerializeAndFree(root);
}

std::string EncodePlayFinishedFrame(const std::string& device,
                                    const std::string& task_id,
                                    uint64_t played_ms,
                                    uint64_t ts_ms,
                                    std::optional<uint64_t> consumed_ms,
                                    const std::string& progress_basis) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "play_finished");
    cJSON_AddStringToObject(root, "device", device.c_str());
    cJSON_AddStringToObject(root, "task_id", task_id.c_str());
    cJSON_AddNumberToObject(root, "played_ms", static_cast<double>(played_ms));
    if (consumed_ms.has_value()) {
        cJSON_AddNumberToObject(root, "consumed_ms", static_cast<double>(*consumed_ms));
    }
    if (!progress_basis.empty()) {
        cJSON_AddStringToObject(root, "progress_basis", progress_basis.c_str());
    }
    cJSON_AddNumberToObject(root, "ts", static_cast<double>(ts_ms));
    return SerializeAndFree(root);
}

std::string EncodeStopReceiptFrame(const std::string& task_id,
                                   const std::string& stage,
                                   std::optional<uint64_t> played_ms,
                                   std::optional<uint64_t> consumed_ms,
                                   const std::string& progress_basis,
                                   const std::optional<std::string>& detail) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "stop_receipt");
    cJSON_AddStringToObject(root, "task_id", task_id.c_str());
    cJSON_AddStringToObject(root, "stage", stage.c_str());
    if (played_ms.has_value()) {
        cJSON_AddNumberToObject(root, "played_ms", static_cast<double>(*played_ms));
    }
    if (consumed_ms.has_value()) {
        cJSON_AddNumberToObject(root, "consumed_ms", static_cast<double>(*consumed_ms));
    }
    if (!progress_basis.empty()) {
        cJSON_AddStringToObject(root, "progress_basis", progress_basis.c_str());
    }
    if (detail.has_value() && !detail->empty()) {
        cJSON_AddStringToObject(root, "detail", detail->c_str());
    }
    return SerializeAndFree(root);
}

std::string EncodeLocalExitFlushedFrame(const std::string& device,
                                        const std::string& keyword,
                                        uint64_t ts_ms,
                                        uint64_t latency_ms,
                                        const std::vector<std::string>& channels,
                                        const std::optional<std::string>& detail) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "local_exit_flushed");
    cJSON_AddStringToObject(root, "device", device.c_str());
    cJSON_AddStringToObject(root, "keyword", keyword.c_str());
    cJSON_AddNumberToObject(root, "ts", static_cast<double>(ts_ms));
    cJSON_AddNumberToObject(root, "latency_ms", static_cast<double>(latency_ms));
    cJSON* arr = cJSON_AddArrayToObject(root, "channels");
    for (const auto& ch : channels) {
        cJSON_AddItemToArray(arr, cJSON_CreateString(ch.c_str()));
    }
    if (detail.has_value() && !detail->empty()) {
        cJSON_AddStringToObject(root, "detail", detail->c_str());
    }
    return SerializeAndFree(root);
}

std::string EncodeProtocolErrorFrame(const std::string& reason) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "protocol_error");
    cJSON_AddNumberToObject(root, "protocol", kProtocolVersion);
    cJSON_AddNumberToObject(root, "min_protocol", kProtocolVersion);
    cJSON_AddStringToObject(root, "gateway_version", GatewayVersion());
    cJSON_AddStringToObject(root, "reason", reason.c_str());
    return SerializeAndFree(root);
}

std::string EncodeCameraFrame(const std::string& task_id,
                              const std::string& device,
                              uint32_t width,
                              uint32_t height,
                              const uint8_t* jpeg_data,
                              size_t jpeg_len,
                              uint64_t ts_ms,
                              const std::optional<std::string>& error) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "camera_frame");
    cJSON_AddStringToObject(root, "task_id", task_id.c_str());
    cJSON_AddStringToObject(root, "device", device.c_str());
    cJSON_AddStringToObject(root, "format", "jpeg");

    std::string err_msg;
    std::string b64;
    if (error.has_value() && !error->empty()) {
        err_msg = *error;
    } else if (jpeg_data == nullptr || jpeg_len == 0) {
        err_msg = "empty_jpeg";
    } else if (jpeg_len > kCameraMaxJpegBytes) {
        err_msg = "frame_too_large";
    } else {
        b64 = Base64Encode(jpeg_data, jpeg_len);
        if (b64.empty()) {
            err_msg = "base64_encode_failed";
        } else if (b64.size() > kCameraFrameMaxB64Bytes) {
            err_msg = "frame_too_large";
            b64.clear();
        }
    }

    if (!err_msg.empty()) {
        cJSON_AddNumberToObject(root, "width", 0);
        cJSON_AddNumberToObject(root, "height", 0);
        cJSON_AddStringToObject(root, "error", err_msg.c_str());
    } else {
        cJSON_AddNumberToObject(root, "width", static_cast<double>(width));
        cJSON_AddNumberToObject(root, "height", static_cast<double>(height));
        cJSON_AddStringToObject(root, "image_b64", b64.c_str());
    }
    cJSON_AddNumberToObject(root, "ts_ms", static_cast<double>(ts_ms));
    return SerializeAndFree(root);
}

}  // namespace hm
