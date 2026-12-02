// SPDX-License-Identifier: AGPL-3.0-only
// Direct mmap reader for the 0x800000 `assets` partition.

#include "board/assets_partition.h"

#include <cJSON.h>
#include <cstring>
#include <esp_log.h>
#include <spi_flash_mmap.h>

namespace hm {

namespace {
constexpr const char* kTag = "HM_ASSETS";
constexpr const char* kPartitionLabel = "assets";

struct MmapAssetsTable {
    char asset_name[32];
    uint32_t asset_size;
    uint32_t asset_offset;
    uint16_t asset_width;
    uint16_t asset_height;
};

uint32_t CalcChecksum16(const uint8_t* data, uint32_t len) {
    // Matches esp_mmap_assets / Xtensa GCC (where `char` is unsigned 0..255).
    uint32_t sum = 0;
    for (uint32_t i = 0; i < len; ++i) {
        sum += data[i];
    }
    return sum & 0xFFFF;
}
}  // namespace

AssetsPartition::~AssetsPartition() {
    Unmount();
}

void AssetsPartition::Unmount() {
    if (models_ != nullptr) {
        esp_srmodel_deinit(models_);
        models_ = nullptr;
    }
    if (mmap_handle_ != 0) {
        esp_partition_munmap(mmap_handle_);
        mmap_handle_ = 0;
        mmap_root_ = nullptr;
    }
    index_.clear();
    valid_ = false;
}

bool AssetsPartition::Mount() {
    Unmount();
    partition_ = esp_partition_find_first(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY,
                                          kPartitionLabel);
    if (partition_ == nullptr) {
        ESP_LOGW(kTag, "No 'assets' partition found");
        return false;
    }

    uint8_t header[12] = {};
    if (esp_partition_read(partition_, 0, header, sizeof(header)) != ESP_OK) {
        ESP_LOGE(kTag, "Failed to read assets header");
        return false;
    }
    uint32_t stored_files = 0;
    uint32_t stored_chksum = 0;
    uint32_t stored_len = 0;
    std::memcpy(&stored_files, header + 0, 4);
    std::memcpy(&stored_chksum, header + 4, 4);
    std::memcpy(&stored_len, header + 8, 4);

    if (stored_files == 0 || stored_files > 256 || stored_len == 0 ||
        stored_len > partition_->size - 12) {
        ESP_LOGW(kTag, "Invalid or empty assets partition (files=%lu len=%lu)",
                 static_cast<unsigned long>(stored_files), static_cast<unsigned long>(stored_len));
        return false;
    }

    constexpr uint32_t kPage = 64 * 1024;
    uint32_t map_size = (12 + stored_len + kPage - 1) & ~(kPage - 1);
    if (map_size > partition_->size) {
        map_size = partition_->size;
    }

    const int free_pages = spi_flash_mmap_get_free_pages(SPI_FLASH_MMAP_DATA);
    if (static_cast<uint32_t>(free_pages) * kPage < map_size) {
        ESP_LOGE(kTag, "Not enough free MMU pages for assets (%lu KB)",
                 static_cast<unsigned long>(map_size / 1024));
        return false;
    }

    const esp_err_t err = esp_partition_mmap(partition_, 0, map_size, ESP_PARTITION_MMAP_DATA,
                                             reinterpret_cast<const void**>(&mmap_root_),
                                             &mmap_handle_);
    if (err != ESP_OK || mmap_root_ == nullptr) {
        ESP_LOGE(kTag, "esp_partition_mmap failed: %s", esp_err_to_name(err));
        return false;
    }

    const uint32_t calc = CalcChecksum16(mmap_root_ + 12, stored_len);
    if (calc != stored_chksum) {
        ESP_LOGE(kTag, "Assets checksum mismatch (calc=0x%04lx stored=0x%04lx)",
                 static_cast<unsigned long>(calc), static_cast<unsigned long>(stored_chksum));
        Unmount();
        return false;
    }

    const size_t table_bytes = sizeof(MmapAssetsTable) * stored_files;
    for (uint32_t i = 0; i < stored_files; ++i) {
        MmapAssetsTable item = {};
        std::memcpy(&item, mmap_root_ + 12 + i * sizeof(MmapAssetsTable), sizeof(item));
        char name_buf[33] = {};
        std::memcpy(name_buf, item.asset_name, 32);
        const size_t data_off = 12 + table_bytes + item.asset_offset;
        if (data_off + 2 + item.asset_size <= 12 + stored_len) {
            index_[std::string(name_buf)] = Entry{data_off, item.asset_size};
        }
    }

    valid_ = true;

    // Parse index.json for default srmodels and text_font filenames.
    const void* idx_ptr = nullptr;
    size_t idx_size = 0;
    if (GetAsset("index.json", &idx_ptr, &idx_size)) {
        cJSON* root = cJSON_ParseWithLength(static_cast<const char*>(idx_ptr), idx_size);
        if (root != nullptr) {
            const cJSON* sr = cJSON_GetObjectItemCaseSensitive(root, "srmodels");
            if (cJSON_IsString(sr) && sr->valuestring != nullptr) {
                srmodels_filename_ = sr->valuestring;
            }
            const cJSON* font = cJSON_GetObjectItemCaseSensitive(root, "text_font");
            if (cJSON_IsString(font) && font->valuestring != nullptr) {
                text_font_filename_ = font->valuestring;
            }
            cJSON_Delete(root);
        }
    }

    ESP_LOGI(kTag, "Mounted assets partition (%u files, srmodels='%s', font='%s')",
             static_cast<unsigned>(index_.size()), srmodels_filename_.c_str(),
             text_font_filename_.c_str());
    return true;
}

bool AssetsPartition::GetAsset(const std::string& name, const void** out_ptr,
                               size_t* out_size) const {
    if (!valid_ || mmap_root_ == nullptr || out_ptr == nullptr || out_size == nullptr) {
        return false;
    }
    auto it = index_.find(name);
    if (it == index_.end()) {
        return false;
    }
    const uint8_t* p = mmap_root_ + it->second.offset;
    if (p[0] != 'Z' || p[1] != 'Z') {
        ESP_LOGW(kTag, "Asset '%s' missing ZZ magic", name.c_str());
        return false;
    }
    *out_ptr = p + 2;
    *out_size = it->second.size;
    return true;
}

srmodel_list_t* AssetsPartition::LoadSrModels() {
    if (models_ != nullptr) {
        return models_;
    }
    const std::string fname = srmodels_filename_.empty() ? "srmodels.bin" : srmodels_filename_;
    const void* ptr = nullptr;
    size_t size = 0;
    if (!GetAsset(fname, &ptr, &size)) {
        ESP_LOGW(kTag, "WakeNet srmodels '%s' not found in assets partition", fname.c_str());
        return nullptr;
    }
    models_ = srmodel_load(static_cast<uint8_t*>(const_cast<void*>(ptr)));
    if (models_ == nullptr) {
        ESP_LOGE(kTag, "srmodel_load failed for '%s'", fname.c_str());
    } else {
        ESP_LOGI(kTag, "Loaded %d ESP-SR model(s) from '%s'", models_->num, fname.c_str());
    }
    return models_;
}

const void* AssetsPartition::GetTextFontBinary(size_t* out_size) const {
    const std::string fname =
        text_font_filename_.empty() ? "font_noto_sans_common_20_4.bin" : text_font_filename_;
    const void* ptr = nullptr;
    size_t sz = 0;
    if (!GetAsset(fname, &ptr, &sz)) {
        return nullptr;
    }
    if (out_size != nullptr) {
        *out_size = sz;
    }
    return ptr;
}

}  // namespace hm
