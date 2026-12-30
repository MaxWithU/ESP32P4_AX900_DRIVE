/* Copyright (c) 2026, Canaan Bright Sight Co., Ltd
 * SPDX-License-Identifier: Apache-2.0
 * D80 radio/scan port from RT-Smart aic8800_radio.c and aic8800_wifi.c.
 */
#include "ax900_internal.h"
#include "aic8800_protocol.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include <stdlib.h>
#include "ax900_channels.h"

// CN (SRRC) channels from the matching vendor powerlimit file. Passive scans.
static const uint8_t channels5[]={36,40,44,48,52,56,60,64,149,153,157,161,165};
static void channel(uint8_t *out,unsigned number,bool band5,bool passive) {
    put16(out,band5?5000+5*number:2407+5*number);
    out[2]=band5;out[3]=passive?1:0; // Passive applies to scans, not the operating channel table.
    out[4]=band5?(number<149?15:20):(number==13?13:number==12?15:16);
}
static esp_err_t command(ax900_device_t *d,uint16_t req,uint16_t cfm,const void *p,size_t n) {
    return ax_command(d,req,cfm,p,n,NULL,0,NULL);
}
static esp_err_t apply_mode(ax900_device_t *d,ax_phy_mode_t mode){
    struct aic_wire_me_config_req me;
    ax_phy_config(&me,mode);
    TRY(command(d,AIC_ME_CONFIG_REQ,AIC_ME_CONFIG_CFM,&me,sizeof me));
    d->phy.mode=mode;
    return ESP_OK;
}
// Only run on the driver worker, never issue a command from an RX callback.
esp_err_t ax_configure_target(ax900_device_t *d){
    ax900_radio_config_t policy;ax900_get_radio_config(&policy);
    ax_phy_state_t *s=&d->phy;
    ax_phy_mode_t mode=ax_phy_choose(s,TAB5_PHY_LIMIT,s->target,d->supports_5ghz,policy.allow_dfs);
    ESP_LOGI("AXPHY","target=%u vht=%u he=%u center_channel=%u blocked=%u selected=%s",
             (unsigned)s->target,(unsigned)s->ap.vht,(unsigned)s->ap.he,(unsigned)s->ap.center,
             (unsigned)s->blocked,ax_phy_name(mode));
    if(mode==s->mode)return ESP_OK;
    esp_err_t e=apply_mode(d,mode);
    if(e==ESP_OK || mode==AX_PHY_HT40)return e;
    s->blocked=true;
    if(d->gone || d->fault || d->stopping)return e;
    return apply_mode(d,AX_PHY_HT40);
}
esp_err_t ax_runtime_init(ax900_device_t *d) {
    struct aic_wire_mm_set_stack_start_req stack={.start=1,.vendor_info=0x20};
    struct aic_wire_mm_set_stack_start_cfm stack_reply={.supports_5ghz=d->supports_5ghz};size_t got=0;
    if(!d->radio_started) {
    TRY(ax_command(d,AIC_MM_SET_STACK_START_REQ,AIC_MM_SET_STACK_START_CFM,&stack,sizeof(stack),&stack_reply,sizeof(stack_reply),&got));
    if(got!=sizeof(stack_reply))return ESP_ERR_INVALID_RESPONSE;
    ESP_LOGI("AX900","STACK_STARTED supports_5ghz=%u vendor=%02x",stack_reply.supports_5ghz,stack_reply.vendor_info);
    d->radio_started=true;d->supports_5ghz=stack_reply.supports_5ghz!=0;
    }
    if(!d->radio_configured) {
    // Exact values from usb/aic8800D80/aic_userconfig_8800d80.txt.
    struct aic_wire_mm_set_tx_power_req power={.configuration.v3={
        .enable=1,
        .legacy_2ghz={18,18,18,18,18,18,18,18,16,16,15,15},
        .ht_vht_2ghz={18,18,18,18,16,16,15,15,14,14},
        .he_2ghz={18,18,18,18,16,16,15,15,14,14,13,13},
        .legacy_5ghz={-128,-128,-128,-128,18,18,18,18,16,16,15,15},
        .ht_vht_5ghz={18,18,18,18,16,16,15,15,14,14},
        .he_5ghz={18,18,18,18,16,16,14,14,13,13,12,12}}};
    TRY(command(d,AIC_MM_SET_TXPWR_REQ,AIC_MM_SET_TXPWR_CFM,&power,sizeof(power)));
    struct aic_wire_mm_set_rf_calibration_req rf={.calibration_2ghz=0x0f8f,.calibration_5ghz=0x0f0f,.alpha=0x0c34c008,.bluetooth_parameter=0x00264203};
    TRY(command(d,AIC_MM_SET_RF_CALIB_REQ,AIC_MM_SET_RF_CALIB_CFM,&rf,sizeof(rf)));
    uint32_t getmac=1;
    TRY(ax_command(d,AIC_MM_GET_MAC_REQ,AIC_MM_GET_MAC_CFM,&getmac,4,d->mac,6,&got));
    if(got!=6)return ESP_ERR_INVALID_RESPONSE;
    if((d->mac[0]&1) || !memcmp(d->mac,"\0\0\0\0\0\0",6)) {
        // Some adapters have no MAC in efuse. Vendor Linux also falls back.
        // Derive a stable unicast address for this board without programming efuses.
        uint8_t base[6];TRY(esp_read_mac(base,ESP_MAC_EFUSE_FACTORY));
        TRY(esp_derive_local_mac(d->mac,base));d->mac[5]^=0xa9;
        ESP_LOGW("AX900","Adapter returned an invalid MAC; using stable board-derived local address");
    }
    ESP_LOGI("AX900","Station MAC %02x:%02x:%02x:%02x:%02x:%02x",d->mac[0],d->mac[1],d->mac[2],d->mac[3],d->mac[4],d->mac[5]);
    d->radio_configured=true;
    }
    TRY(command(d,AIC_MM_RESET_REQ,AIC_MM_RESET_CFM,NULL,0));
    struct aic_wire_mm_version_cfm version;
    TRY(ax_command(d,AIC_MM_VERSION_REQ,AIC_MM_VERSION_CFM,NULL,0,&version,sizeof(version),&got));
    if(got!=sizeof(version))return ESP_ERR_INVALID_RESPONSE;
    ESP_LOGI("AX900","RUNTIME_VERSION=%08lx features=%08lx PHY=%08lx",(unsigned long)version.lmac_version,(unsigned long)version.features,(unsigned long)version.phy_version1);
    ax_radio_report(version.lmac_version,version.features);
    d->phy.features=version.features;d->phy.phy=version.phy_version1;
    ESP_LOGI("AXPHY","pid=%04x firmware=%08lx features=%08lx phy=%08lx map=%d limit=%s",
             (unsigned)d->phy.pid,(unsigned long)version.lmac_version,(unsigned long)d->phy.features,
             (unsigned long)d->phy.phy,ax_phy_map(d->phy.features),ax_phy_name(TAB5_PHY_LIMIT));
    TRY(apply_mode(d,AX_PHY_HT40));
    ax900_radio_config_t policy;ax900_get_radio_config(&policy);
    uint8_t channels[254]={0};
    for(unsigned i=1;i<=13;i++)if(ax_channel_allowed(&policy,i,false))channel(channels+6*channels[252]++,i,false,false);
    if(stack_reply.supports_5ghz) {
        for(unsigned i=0;i<sizeof(channels5);i++)if(ax_channel_allowed(&policy,channels5[i],true))channel(channels+84+6*channels[253]++,channels5[i],true,false);
    }
    TRY(command(d,AIC_ME_CHAN_CONFIG_REQ,AIC_ME_CHAN_CONFIG_CFM,channels,sizeof(channels)));
    struct aic_wire_mm_start_req start={.uapsd_timeout=300,.lp_clock_accuracy=20};
    TRY(command(d,AIC_MM_START_REQ,AIC_MM_START_CFM,&start,sizeof(start)));
#if defined(TAB5_AX_DISABLE_BT_COEX) || defined(CONFIG_AX900_DISABLE_BT_COEX)
    struct aic_wire_mm_set_coex_req coex={.bt_on=0,.disable_coexnull=1,.enable_nullcts=0};
#else
    struct aic_wire_mm_set_coex_req coex={.bt_on=1,.enable_nullcts=1};
#endif
    TRY(command(d,AIC_MM_SET_COEX_REQ,AIC_MM_SET_COEX_CFM,&coex,sizeof(coex)));
    ESP_LOGI("AXPHY","bt_coex=%u nullcts=%u",(unsigned)coex.bt_on,(unsigned)coex.enable_nullcts);
    uint8_t add[10]={0},reply[2];memcpy(add+2,d->mac,6);
    TRY(ax_command(d,AIC_MM_ADD_IF_REQ,AIC_MM_ADD_IF_CFM,add,sizeof(add),reply,2,&got));
    if(got!=2 || reply[0])return ESP_ERR_INVALID_RESPONSE;
    d->vif=reply[1];d->supports_5ghz=stack_reply.supports_5ghz!=0;
    return ESP_OK;
}
esp_err_t ax_scan(ax900_device_t *d) {
    bool band5=d->supports_5ghz;ax900_radio_config_t policy;ax900_get_radio_config(&policy);
    // Scan 5 GHz first so 5 GHz targets appear sooner while still covering both bands.
    for(unsigned pass=0;pass<(band5?2u:1u);pass++) {
        unsigned band=band5?(1u-pass):0u;
        struct aic_wire_scanu_start_req scan={0};
        memset(&scan.bssid,0xff,sizeof(scan.bssid));scan.vif_index=d->vif;
        for(unsigned i=0;i<(band?sizeof(channels5):13);i++){
            unsigned number=band?channels5[i]:i+1;
            if(ax_channel_allowed(&policy,number,band))channel((uint8_t *)&scan.channels[scan.channel_count++],number,band,true);
        }
        d->scan_done=false;d->scan_result=0xff;
        // Acceptance is only an acknowledgement; status arrives in SCANU_START_CFM.
        TRY(ax_command(d,AIC_SCANU_START_REQ,AIC_SCANU_START_ACCEPTED,&scan,sizeof(scan),NULL,0,NULL));
        int64_t until=esp_timer_get_time()+20000000;
        while(!d->scan_done && !d->gone && !d->fault && esp_timer_get_time()<until)ax_pump(20);
        if(!d->scan_done) {
            command(d,AIC_SCANU_CANCEL_REQ,AIC_SCANU_CANCEL_CFM,NULL,0);
            return ESP_ERR_TIMEOUT;
        }
        if(d->scan_result)return ESP_FAIL;
        // Allow trailing result records to drain before switching bands.
        for(int i=0;i<5;i++)ax_pump(20);
    }
    return ESP_OK;
}
