// SPDX-License-Identifier: Apache-2.0
// Tiered PSRAM + internal SRAM hot RX packet pool with O(1) bitmap allocation.
#include "ax900_pool.h"
#include "ax900_metrics.h"
#include "freertos/FreeRTOS.h"
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_log.h"
#endif
// Keep steady-state RX packets in internal SRAM to reduce PSRAM bus contention
// with LCD scanout, while guaranteeing >=196 KiB internal headroom so Zlib and
// 32 KiB Turbo in-place GCM always stay in internal DMA SRAM.
#define AX_RX_HOT_MAX 8u
#define AX_RX_HOT_RESERVE (196u * 1024u)
static ax_packet_t *packets;
static ax_packet_t *hot_rx;
static unsigned hot_rx_count;
static uint32_t occupied[(AX_PACKET_COUNT+31)/32];
static unsigned in_use;
static portMUX_TYPE pool_lock=portMUX_INITIALIZER_UNLOCKED;
esp_err_t ax_pool_init(void){
    if(packets)return ESP_OK;
#ifdef ESP_PLATFORM
    packets=heap_caps_calloc(AX_PACKET_COUNT,sizeof(*packets),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!packets)packets=heap_caps_calloc(AX_PACKET_COUNT,sizeof(*packets),MALLOC_CAP_8BIT);
    if(packets){
        const unsigned icaps=MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT;
        size_t avail=heap_caps_get_free_size(icaps);
        for(unsigned n=AX_RX_HOT_MAX;n>=8u;n-=4u){
            size_t need=n*sizeof(*hot_rx);
            if(avail<need+AX_RX_HOT_RESERVE)continue;
            hot_rx=heap_caps_calloc(n,sizeof(*hot_rx),icaps);
            if(hot_rx){hot_rx_count=n;break;}
        }
        ESP_LOGI("AXPHY","RX pool: hot SRAM=%u slots (%u B), total=%u, free internal=%u",
                 hot_rx_count,(unsigned)(hot_rx_count*sizeof(*hot_rx)),(unsigned)AX_PACKET_COUNT,
                 (unsigned)heap_caps_get_free_size(icaps));
    }
#else
    packets=calloc(AX_PACKET_COUNT,sizeof(*packets));
#ifdef TAB5_TEST_HOT_POOL
    if(packets){hot_rx=calloc(AX_RX_HOT_MAX,sizeof(*hot_rx));if(hot_rx)hot_rx_count=AX_RX_HOT_MAX;}
#endif
#endif
    return packets?ESP_OK:ESP_ERR_NO_MEM;
}
ax_packet_t *ax_pool_acquire(ax_packet_kind_t kind){
    // Independent reservations prevent application traffic starving authentication.
    // Lower RX indices map to internal SRAM hot_rx when available.
    unsigned begin=kind==AX_PACKET_TX?0:kind==AX_PACKET_RX?AX_TX_COUNT:AX_AUTH_FIRST;
    unsigned end=kind==AX_PACKET_TX?AX_TX_COUNT:kind==AX_PACKET_RX?AX_AUTH_FIRST:AX_PACKET_COUNT;
    ax_packet_t *p=NULL;unsigned used=0;
    taskENTER_CRITICAL(&pool_lock);
    if(packets)for(unsigned word=begin/32;word<=(end-1)/32;word++){
        uint32_t available=~occupied[word];
        if(word==begin/32)available&=UINT32_MAX<<(begin%32);
        if(word==(end-1)/32 && end%32)available&=(UINT32_C(1)<<(end%32))-1;
        if(!available)continue;
        unsigned bit=__builtin_ctz(available);
        unsigned idx=word*32+bit;
        occupied[word]|=UINT32_C(1)<<bit;
        p=(hot_rx && idx>=AX_TX_COUNT && idx<AX_TX_COUNT+hot_rx_count)
            ?&hot_rx[idx-AX_TX_COUNT]:&packets[idx];
        used=++in_use;break;
    }
    taskEXIT_CRITICAL(&pool_lock);
    if(p){ax_metric_add(AX900_POOL_USED,1);ax_metric_peak(AX900_POOL_PEAK,used);}
    return p;
}
void ax_pool_release(ax_packet_t *p){
    if(!p)return;
    taskENTER_CRITICAL(&pool_lock);
    unsigned i;
    if(hot_rx && p>=hot_rx && p<hot_rx+hot_rx_count)i=AX_TX_COUNT+(unsigned)(p-hot_rx);
    else{assert(packets && p>=packets && p<packets+AX_PACKET_COUNT);i=(unsigned)(p-packets);}
    uint32_t mask=UINT32_C(1)<<(i%32);
    assert(occupied[i/32]&mask);
    if(i>=AX_AUTH_FIRST)memset(p->bytes,0,sizeof(p->bytes));
    occupied[i/32]&=~mask;in_use--;
    taskEXIT_CRITICAL(&pool_lock);
    ax_metric_add(AX900_POOL_USED,-1);
}
unsigned ax_pool_used(void){taskENTER_CRITICAL(&pool_lock);unsigned n=in_use;taskEXIT_CRITICAL(&pool_lock);return n;}
esp_err_t ax_pool_destroy(void){
    taskENTER_CRITICAL(&pool_lock);
    if(in_use){taskEXIT_CRITICAL(&pool_lock);return ESP_ERR_INVALID_STATE;}
    ax_packet_t *old=packets,*old_hot=hot_rx;packets=NULL;hot_rx=NULL;hot_rx_count=0;taskEXIT_CRITICAL(&pool_lock);
    free(old_hot);free(old);return ESP_OK;
}
