// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "ax900.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {char country[3];bool allow_dfs;} ax900_radio_config_t;
typedef struct {
    uint32_t firmware_version,firmware_features;
    bool compact_feature_map,firmware_pmf;
    bool open,wpa2_personal,peap_mschapv2,wpa3_sae,pmf,seamless_roaming;
    uint8_t channel_mhz; // Last association, 0 when unknown or disconnected.
} ax900_capabilities_t;
typedef struct {
    bool valid;
    int8_t rssi;
    uint32_t rate_info;
    uint32_t tx_failed,ack_failed,ack_succeeded;
    uint32_t channel_time,channel_busy_time,channel_tx_busy_time;
} ax900_sta_info_t;
// Configure before start, or after a completed stop. Uses only channels included
// in the bundled D80 radio/power table; it never unlocks arbitrary frequencies.
esp_err_t ax900_configure_radio(const ax900_radio_config_t *config);
void ax900_get_radio_config(ax900_radio_config_t *config);
void ax900_get_capabilities(ax900_capabilities_t *capabilities);
bool ax900_get_sta_info(ax900_sta_info_t *out);
#ifdef __cplusplus
}
#endif
