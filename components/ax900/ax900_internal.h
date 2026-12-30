#pragma once
#include <stdbool.h>
void ax_wake_tx(void);
bool ax_rx_backlog(void);
bool ax_tx_backlog(void);
#include "ax900.h"
#include "ax900_radio.h"
#include "ax900_phy.h"
#include "usb/usb_host.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#define AX_DATA_SLOTS 4
#if !defined(AX_RX_DEPTH_USB)
#ifdef CONFIG_AX900_USB_RX_DEPTH
#define AX_RX_DEPTH_USB CONFIG_AX900_USB_RX_DEPTH
#else
#define AX_RX_DEPTH_USB 2
#endif
#endif
#if AX_RX_DEPTH_USB < 2 || AX_RX_DEPTH_USB > 4
#error Unsupported USB RX depth
#endif
#if defined(CONFIG_AX900_USB_RX_PIPELINE) && !defined(TAB5_RX_PIPE)
#define TAB5_RX_PIPE 1
#endif
#ifdef TAB5_RX_PIPE
#define AX_RX_SPARE 1
#else
#define AX_RX_SPARE 0
#endif
#define AX_RX_SLOTS (AX_RX_DEPTH_USB + AX_RX_SPARE)
struct ax_usb_data {
    usb_transfer_t *transfer;
    struct ax900_device *owner;
    bool pending;
    size_t bytes;
    int64_t submitted;
};
typedef struct ax900_device {
    usb_device_handle_t usb;
    ax_phy_state_t phy;
    bool probing_target;
    usb_transfer_t *rx[AX_RX_SLOTS];
    unsigned rx_pending; // bit set only while the host owns the slot
    bool rx_flushed;
#ifdef TAB5_RX_PIPE
    unsigned rx_held,rx_done_count;
    uint8_t rx_done[AX_RX_SLOTS];
#endif
#ifdef TAB5_UDP_PROBE
    int64_t rx_empty_at;
#endif
    uint8_t in_ep, out_ep, data_ep, interface, vif;
    bool gone, stopping, reply_done, scan_done;
    bool fault, supports_5ghz, drain_reported, interface_released, radio_started, radio_configured, endpoint_stalled;
    uint8_t address;
    int64_t drain_started;
    int64_t usb_recovery_start;
    unsigned usb_recoveries;
    bool tx_flushed;
    struct ax_usb_wait *tx;
    struct ax_usb_data data[AX_DATA_SLOTS];
    uint8_t scan_result;
    esp_err_t reply_error;
    uint16_t waiting_id;
    uint8_t reply[2048];
    size_t reply_len;
    uint8_t mac[6];
    bool runtime;
    uint8_t station, bssid[6];
    bool associated, qos, link_event, disconnected;
    uint16_t link_status, disconnect_reason;
} ax900_device_t;
static inline uint16_t get16(const void *p) {const uint8_t *b=p; return b[0]|(uint16_t)b[1]<<8;}
static inline uint32_t get32(const void *p) {const uint8_t *b=p; return get16(b)|(uint32_t)get16(b+2)<<16;}
static inline void put16(void *p,uint16_t v) {uint8_t *b=p;b[0]=v;b[1]=v>>8;}
static inline void put32(void *p,uint32_t v) {uint8_t *b=p;put16(b,v);put16(b+2,v>>16);}
#define TRY(expr) do {esp_err_t _e=(expr); if(_e!=ESP_OK) {ESP_LOGE("AX900", "%s: %s (line %d)",#expr,esp_err_to_name(_e),__LINE__);return _e;}} while(0)
esp_err_t ax_command(ax900_device_t *d,uint16_t req,uint16_t cfm,const void *p,size_t n,void *r,size_t cap,size_t *got);
esp_err_t ax_command_optional(ax900_device_t *d,uint16_t req,uint16_t cfm,const void *p,size_t n,void *r,size_t cap,size_t *got,unsigned timeout_ms);
esp_err_t ax_mem_read(ax900_device_t *d,uint32_t address,uint32_t *value);
esp_err_t ax_mem_write(ax900_device_t *d,uint32_t address,uint32_t value);
esp_err_t ax_load_firmware(ax900_device_t *d);
esp_err_t ax_configure_target(ax900_device_t *d);
esp_err_t ax_runtime_init(ax900_device_t *d);
esp_err_t ax_scan(ax900_device_t *d);
void ax_message(ax900_device_t *d,uint16_t id,const uint8_t *p,size_t n);
void ax_status(const char *text);
void ax_set_ready(bool supports_5ghz);
void ax_radio_report(uint32_t version,uint32_t features);
void ax_pump(unsigned ms);
esp_err_t ax_data_tx(ax900_device_t *d, const uint8_t *frame, size_t length);
esp_err_t ax_data_quiesce(ax900_device_t *d);
bool ax_data_tx_available(ax900_device_t *d);
esp_err_t ax_data_tx_async(ax900_device_t *d,const uint8_t *frame,size_t length);
esp_err_t ax_net_init(ax900_device_t *d);
void ax_net_stop(ax900_device_t *d);
esp_err_t ax_net_deinit(void);
void ax_net_poll(ax900_device_t *d);
void ax_net_receive(void *arg, const uint8_t *record, size_t length);
#include "ax900_credentials.h"
void ax_free_connect_request(ax_connect_request_t *request);
// Takes ownership, including on error.
esp_err_t ax_net_connect(ax900_device_t *d, ax_connect_request_t *request);
void ax_net_disconnect(ax900_device_t *d, uint16_t reason);
void ax_link_state(bool connecting, bool associated, bool authenticated, const char *ssid, uint16_t reason);
void ax_ip_state(const char *ip);
void ax_packet_count(bool tx, bool dropped);
void ax_profile_status(bool saved, esp_err_t error);
void ax_net_disable_save(void);
void ax_net_debug_dhcp_timeout(void);
// Called only by the USB/network worker, never from a supplicant callback.
void ax_reconnect_lost(bool authentication_failure);
void ax_supplicant_poll(void);
void ax_supplicant_reset(void);
