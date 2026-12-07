// SPDX-License-Identifier: Apache-2.0
// Pure C++ host-testable Home Mate Northbound v2 Wire Protocol Codec.
// Mirrors hm-core crates/hm-core/src/gateway/frames.rs byte-for-byte.

#ifndef HM_PROTOCOL_NORTHBOUND_FRAMES_H_
#define HM_PROTOCOL_NORTHBOUND_FRAMES_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hm {

static constexpr uint32_t kProtocolVersion = 2;
static constexpr const char* kGatewayName = "home-mate-gateway-esp32";
// Returns the live firmware version string from ESP-IDF app descriptor (PROJECT_VER)
// on device builds, or HM_GATEWAY_VERSION_STR on host test builds (P2-4).
const char* GatewayVersion();

static constexpr const char* kCameraCapability = "camera";
static constexpr size_t kCameraFrameMaxB64Bytes = 128 * 1024;  // 131072 bytes
static constexpr size_t kCameraMaxJpegBytes = 96 * 1024;       // 98304 bytes -> 131072 B64
static constexpr uint32_t kCameraDefaultMaxWidth = 640;
static constexpr uint32_t kCameraMinMaxWidth = 160;
static constexpr uint32_t kCameraMaxMaxWidth = 2048;
static constexpr uint8_t kCameraDefaultQuality = 12;
static constexpr uint8_t kCameraMinQuality = 4;
static constexpr uint8_t kCameraMaxQuality = 63;

// Base64 helpers (uses mbedtls on ESP-IDF, portable implementation on host)
std::string Base64Encode(const uint8_t* data, size_t len);
bool Base64Decode(const std::string& b64, std::vector<uint8_t>* out);

struct HelloDeviceDescriptor {
    std::string stable_id;
    std::string model;
    std::string firmware;
    std::vector<std::string> capabilities;
    std::string audio_profile;
    std::string wifi_ssid;
};

struct AudioMeta {
    std::string format;  // "pcm_s16le"
    uint32_t sample_rate = 24000;
    uint16_t channels = 1;
};

struct DuplexState {
    std::string capability;  // "full" | "half"
    std::string requested;   // "full" | "half"
    std::string negotiated;  // "full" | "half"
    std::string effective;   // "full" | "half"
};

struct AecState {
    std::string owner;      // "device" | "none"
    std::string reference;  // "available" | "none"
};

// --- Core -> Gateway frames (parsed from NDJSON) ----------------------------

enum class CoreFrameType : uint8_t {
    kUnknown = 0,
    kHelloAck,
    kHelloReject,
    kPlay,
    kPlayBegin,
    kPlayChunk,
    kPlayEnd,
    kStop,
    kVolumeSet,
    kMuteSet,
    kModeSet,
    kMicSession,
    kAssistantState,
    kTimeSet,
    kWeatherSet,
    kDisplayImage,
    kDismissImage,
    kCameraCapture,
};

struct CoreFrame {
    CoreFrameType type = CoreFrameType::kUnknown;
    std::string raw_type;

    // HelloAck / HelloReject
    uint32_t protocol = 0;
    uint32_t min_protocol = 0;
    std::string core_version;
    uint64_t generation = 0;
    std::string reason;

    // Common device / task fields
    std::string device;
    std::string task_id;

    // Play / PlayBegin / PlayChunk / PlayEnd
    std::string content_ref;
    AudioMeta audio;
    std::string audio_b64;
    std::string channel;  // "voice" | "media"
    std::string text;     // subtitle text from PlayBegin.text
    uint64_t seq = 0;

    // Stop
    bool flush = true;

    // VolumeSet
    double volume_value = 0.0;
    std::string volume_unit;

    // MuteSet
    bool muted = false;

    // ModeSet
    std::string duplex_requested;

    // MicSession
    std::string mic_action;  // "start" | "stop"
    std::string mic_mode;

    // AssistantState
    std::string assistant_state;  // idle|listening|wake|thinking|speaking|music|muted|error

    // TimeSet
    uint64_t ts_ms = 0;

    // WeatherSet
    bool weather_valid = false;
    int16_t weather_temp_c = 0;
    uint8_t weather_code = 0;

    // DisplayImage
    std::string image_format;  // "png" | "jpeg"
    uint32_t image_width = 0;
    uint32_t image_height = 0;
    std::string image_b64;
    uint32_t duration_ms = 8000;

    // CameraCapture
    uint32_t max_width = kCameraDefaultMaxWidth;
    uint8_t quality = kCameraDefaultQuality;
};

// Parse one NDJSON line from hm-core. Returns false only on malformed JSON.
// Unknown frame types return true with out->type == CoreFrameType::kUnknown
// so forward-compatible additive frames are safely ignored at runtime.
bool ParseCoreFrame(const char* json_line, size_t len, CoreFrame* out);

// Validate PlayBegin / Play `audio.format` before feeding the PCM resampler.
// - Streaming (`is_stream == true`, PlayBegin): accepts "", "pcm_s16le", "s16le".
// - Whole-clip (`is_stream == false`, Play): also accepts "wav" (RIFF header parsed).
bool IsSupportedPlaybackAudioFormat(const std::string& format, bool is_stream);

// Strict host-testable RIFF/WAVE PCM s16le container parser.
// - If `bytes` does not begin with "RIFF"..."WAVE":
//     * when `require_wav == false`: returns true with `is_wav = false`, full slice as PCM.
//     * when `require_wav == true`: returns false with error "missing_wav_header".
// - If `bytes` begins with "RIFF"..."WAVE": requires valid PCM (format==1), 16-bit,
//   1..2 channels, 8000..48000 Hz in the "fmt " subchunk plus a "data" subchunk.
struct ParsedWavPcm16 {
    bool is_wav = false;
    uint32_t sample_rate = 0;
    uint16_t channels = 0;
    size_t data_offset = 0;
    size_t data_bytes = 0;
    std::string error;
};

bool ParseWavPcm16(const uint8_t* bytes, size_t len, bool require_wav, ParsedWavPcm16* out);

// --- Gateway -> Core frame builders (returns compact JSON, no trailing \n) --

std::string EncodeHelloFrame(const HelloDeviceDescriptor& dev,
                             std::optional<uint32_t> aec_tail_ms = std::nullopt,
                             const std::string& auth_token = "",
                             const std::string& profile_version = "");

std::string EncodeDeviceStatusFrame(const std::string& device,
                                    bool online,
                                    const std::string& reason,
                                    const HelloDeviceDescriptor* descriptor = nullptr);

std::string EncodeModeReportFrame(const std::string& device,
                                  const DuplexState& duplex,
                                  const AecState& aec);

std::string EncodeMuteStateFrame(const std::string& device,
                                 uint64_t ts_ms,
                                 uint64_t seq,
                                 bool muted,
                                 const std::string& source,
                                 const std::optional<std::string>& task_id = std::nullopt);

std::string EncodeVolumeReceiptFrame(const std::string& task_id,
                                     const std::string& device,
                                     double effective_linear,
                                     const std::string& stage = "device_confirmed");

std::string EncodeKwsReportFrame(const std::string& device,
                                 const std::string& state,
                                 const std::string& detail,
                                 uint64_t detections = 0,
                                 uint32_t local_exit = 0);

std::string EncodeEchoHealthFrame(const std::string& device,
                                  const std::string& health,
                                  uint64_t degraded_ms = 0,
                                  const std::optional<std::string>& reason = std::nullopt);

std::string EncodeMicReportFrame(const std::string& device,
                                 bool active,
                                 const std::string& layout = "mono",
                                 uint32_t sample_rate = 16000,
                                 uint16_t channels = 1,
                                 const std::optional<std::string>& detail = std::nullopt);

std::string EncodeWakeFrame(const std::string& device,
                            uint64_t ts_ms,
                            uint64_t seq);

std::string EncodeKeywordFrame(const std::string& device,
                               uint64_t ts_ms,
                               uint64_t seq,
                               const std::string& keyword,
                               bool self_heard = false,
                               std::optional<float> rms_dbfs = std::nullopt,
                               std::optional<uint64_t> lag_ms = std::nullopt,
                               std::optional<float> snr_db = std::nullopt,
                               const std::optional<std::string>& word_class = std::nullopt);

std::string EncodeButtonFrame(const std::string& device,
                              uint64_t ts_ms,
                              uint64_t seq,
                              const std::string& action);

std::string EncodeAudioChunkFrame(const std::string& device,
                                  uint64_t ts_ms,
                                  uint64_t seq,
                                  const int16_t* pcm,
                                  size_t sample_count,
                                  uint32_t sample_rate = 16000,
                                  uint16_t channels = 1,
                                  const std::string& layout = "mono",
                                  std::optional<bool> vad_speech = std::nullopt,
                                  std::optional<bool> echo_gated = std::nullopt);

std::string EncodePlayReceiptFrame(const std::string& task_id,
                                   const std::string& stage,
                                   uint64_t ts_ms,
                                   const std::optional<std::string>& detail = std::nullopt);

std::string EncodePlayFinishedFrame(const std::string& device,
                                    const std::string& task_id,
                                    uint64_t played_ms,
                                    uint64_t ts_ms,
                                    std::optional<uint64_t> consumed_ms = std::nullopt,
                                    const std::string& progress_basis = "written");

std::string EncodeStopReceiptFrame(const std::string& task_id,
                                   const std::string& stage,
                                   std::optional<uint64_t> played_ms = std::nullopt,
                                   std::optional<uint64_t> consumed_ms = std::nullopt,
                                   const std::string& progress_basis = "written",
                                   const std::optional<std::string>& detail = std::nullopt);

std::string EncodeLocalExitFlushedFrame(const std::string& device,
                                        const std::string& keyword,
                                        uint64_t ts_ms,
                                        uint64_t latency_ms,
                                        const std::vector<std::string>& channels = {"voice", "music"},
                                        const std::optional<std::string>& detail = std::nullopt);

std::string EncodeProtocolErrorFrame(const std::string& reason);

std::string EncodeCameraFrame(const std::string& task_id,
                              const std::string& device,
                              uint32_t width,
                              uint32_t height,
                              const uint8_t* jpeg_data,
                              size_t jpeg_len,
                              uint64_t ts_ms,
                              const std::optional<std::string>& error = std::nullopt);

}  // namespace hm

#endif  // HM_PROTOCOL_NORTHBOUND_FRAMES_H_
