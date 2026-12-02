// SPDX-License-Identifier: AGPL-3.0-only
// Direct mmap reader for the 0x800000 `assets` flash partition.
// Compatible with existing CHD / CubeBox packed assets.bin (index.json,
// srmodels.bin for WakeNet9, and font_noto_sans_common_20_4.bin for LVGL).

#ifndef HM_BOARD_ASSETS_PARTITION_H_
#define HM_BOARD_ASSETS_PARTITION_H_

#include <cstddef>
#include <cstdint>
#include <esp_partition.h>
#include <map>
#include <model_path.h>
#include <string>

namespace hm {

class AssetsPartition {
public:
    AssetsPartition() = default;
    ~AssetsPartition();

    bool Mount();
    void Unmount();

    bool IsValid() const { return valid_; }
    bool GetAsset(const std::string& name, const void** out_ptr, size_t* out_size) const;

    // Convenience accessors resolved via `index.json` inside the `assets` partition.
    srmodel_list_t* LoadSrModels();
    const void* GetTextFontBinary(size_t* out_size = nullptr) const;

private:
    struct Entry {
        size_t offset = 0;
        size_t size = 0;
    };

    const esp_partition_t* partition_ = nullptr;
    esp_partition_mmap_handle_t mmap_handle_ = 0;
    const uint8_t* mmap_root_ = nullptr;
    bool valid_ = false;
    std::map<std::string, Entry> index_;
    std::string srmodels_filename_;
    std::string text_font_filename_;
    srmodel_list_t* models_ = nullptr;
};

}  // namespace hm

#endif  // HM_BOARD_ASSETS_PARTITION_H_
