/*
 * Copyright (c) 2026, Canaan Bright Sight Co., Ltd
 * SPDX-License-Identifier: Apache-2.0
 * Adapted from RT-Smart aic8800_radio.c and aic8800_wifi.c (SOURCE.json).
 * Tab5: gate wide profiles on both a live AP probe and the device report.
 */
#pragma once
#include <stdbool.h>
#include <string.h>
#include "aic8800_protocol.h"

typedef enum { AX_PHY_HT40, AX_PHY_VHT80, AX_PHY_HE80 } ax_phy_mode_t;
#ifndef TAB5_PHY_LIMIT
#if defined(CONFIG_AX900_PHY_MODE_HE80)
#define TAB5_PHY_LIMIT AX_PHY_HE80
#elif defined(CONFIG_AX900_PHY_MODE_VHT80)
#define TAB5_PHY_LIMIT AX_PHY_VHT80
#else
#define TAB5_PHY_LIMIT AX_PHY_HT40
#endif
#endif
typedef struct {
    bool vht,he;
    uint8_t center;
} ax_ap_phy_t;
typedef struct {
    uint16_t pid,target;
    uint32_t features,phy;
    ax_ap_phy_t ap;
    ax_phy_mode_t mode;
    unsigned narrow;
    bool blocked;
} ax_phy_state_t;

static inline const char *ax_phy_name(ax_phy_mode_t m){
    return m==AX_PHY_HE80?"HE80":m==AX_PHY_VHT80?"VHT80":"HT40";
}
static inline uint16_t ax_phy_le16(const uint8_t *p){
    return p[0]|(uint16_t)p[1]<<8;
}
// MM_VERSION has two incompatible feature layouts. Ambiguity disables the
// experiment, even when the original PMF heuristic would guess the full map.
static inline int ax_phy_map(uint32_t f){
    bool cu=(f>>AIC_MM_COMPACT_FEATURE_UMAC_BIT)&1,fu=(f>>AIC_MM_FULL_FEATURE_UMAC_BIT)&1;
    if(cu!=fu)return cu;
    if(!cu)return -1;
    bool ch=(f>>AIC_MM_COMPACT_FEATURE_HE_BIT)&1,fh=(f>>AIC_MM_FULL_FEATURE_HE_BIT)&1;
    return ch!=fh?(int)ch:-1;
}
// Scan reports include the 24-byte header and 12 fixed beacon bytes.
// A truncated or contradictory capability is not permission to widen.
static inline ax_ap_phy_t ax_phy_scan(const uint8_t *p,size_t n,uint16_t freq,const uint8_t bssid[6]){
    ax_ap_phy_t a={0};
    if(n<48 || ax_phy_le16(p+4)!=freq || memcmp(p+28,bssid,6))return a;
    size_t len=ax_phy_le16(p);
    if(len<36 || len>n-12)return a;
    const uint8_t *f=p+12;
    for(size_t i=36;i<len;){
        if(len-i<2 || f[i+1]>len-i-2)return (ax_ap_phy_t){0};
        unsigned id=f[i],size=f[i+1];
        const uint8_t *v=f+i+2;
        if(id==191 && size==12)a.vht=true;
        if(id==192 && size==5 && v[0]==1 && !v[2]){
            if(a.center && a.center!=v[1])return (ax_ap_phy_t){0};
            a.center=v[1];
        }
        // Extension 35: HE MAC (6), PHY (11), MCS maps for <=80 MHz (4).
        if(id==255 && size>=22 && v[0]==35 && (v[7]&4))a.he=true;
        i+=2+size;
    }
    return a;
}
static inline ax_phy_mode_t ax_phy_choose(const ax_phy_state_t *s,ax_phy_mode_t limit,
                                         unsigned freq,bool band5,bool dfs){
    int map=ax_phy_map(s->features);
    if(limit==AX_PHY_HT40 || s->blocked || s->pid!=0x8d81 || !band5 ||
       map<0 || ((s->phy>>24)&3)!=2 || !s->ap.vht)return AX_PHY_HT40;
    // Only the 80 MHz blocks fully covered by the existing channel table.
    unsigned c=s->ap.center;
    if(c!=42 && !(dfs && c==58) && c!=155)return AX_PHY_HT40;
    unsigned center=5000+c*5;
    unsigned delta=freq>center?freq-center:center-freq;
    if(delta!=10 && delta!=30)return AX_PHY_HT40;
    unsigned v=map?AIC_MM_COMPACT_FEATURE_VHT_BIT:AIC_MM_FULL_FEATURE_VHT_BIT;
    unsigned h=map?AIC_MM_COMPACT_FEATURE_HE_BIT:AIC_MM_FULL_FEATURE_HE_BIT;
    if(!(s->features&(1u<<v)))return AX_PHY_HT40;
    if(limit==AX_PHY_HE80 && s->ap.he && (s->features&(1u<<h)))return AX_PHY_HE80;
    return AX_PHY_VHT80;
}
static inline void ax_phy_config(struct aic_wire_me_config_req *me,ax_phy_mode_t mode){
    memset(me,0,sizeof *me);
    me->ht.capability=0x0963;me->ht.ampdu_parameters=31;
    me->ht.mcs_rate[0]=0xff;me->ht.mcs_rate[4]=1;
    me->ht.mcs_rate[10]=150;me->ht.mcs_rate[12]=1;
    me->tx_lifetime=1000;me->ht_supported=1;me->max_bandwidth=1;
    if(mode==AX_PHY_HT40)return;
    me->max_bandwidth=2;me->vht_supported=1;
    // 7991 MPDU, LDPC, short GI at 80 MHz, RX STBC 1, AMPDU exponent 7.
    me->vht.capability=1u|(1u<<4)|(1u<<5)|(1u<<8)|(7u<<23);
    me->vht.rx_mcs_map=me->vht.tx_mcs_map=0xfffe;
    me->vht.rx_highest=me->vht.tx_highest=390; // long GI, one stream
    if(mode!=AX_PHY_HE80)return;
    me->he_supported=1;
    const uint8_t phy[]={0x06,0xe0,0x2b,0x58,0x0d,0xc0,0xcf,0x00,0x02,0x30,0x00};
    const uint8_t ppe[]={0x38,0x1c,0xc7,0x01};
    me->he.mac_capability[2]=2;
    memcpy(me->he.phy_capability,phy,sizeof phy);
    memcpy(me->he.ppe_thresholds,ppe,sizeof ppe);
    me->he.mcs.rx_mcs_80=me->he.mcs.tx_mcs_80=0xfffe;
    me->he.mcs.rx_mcs_160=me->he.mcs.tx_mcs_160=0xffff;
    me->he.mcs.rx_mcs_80p80=me->he.mcs.tx_mcs_80p80=0xffff;
}
// Supported SM_CONNECT_IND ABI. Zero means unknown, never infer from a request.
static inline unsigned ax_phy_width(const uint8_t *p,size_t n,unsigned freq){
    if(n<836 || ax_phy_le16(p) || p[822]!=1 || ax_phy_le16(p+824)!=freq ||
       freq<=5000 || p[826]>2)return 0;
    return 20u<<p[826];
}
static inline void ax_phy_result(ax_phy_state_t *s,unsigned width,bool rejected){
    if(s->mode==AX_PHY_HT40)return;
    if(rejected){s->blocked=true;return;}
    if(width==80)s->narrow=0;
    else if((width==20 || width==40) && ++s->narrow>=2)s->blocked=true;
}
