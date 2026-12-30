// SPDX-License-Identifier: Apache-2.0
// Lock-free 32-bit hardware atomics (RV32A-safe) for hot-path metrics.
#include "ax900_metrics.h"
#include <stdatomic.h>

static _Atomic uint32_t metric_lo[AX900_METRIC_COUNT];
static _Atomic uint32_t metric_hi[AX900_METRIC_COUNT];

static uint64_t load_metric(ax900_metric_t key){
    for(;;){
        uint32_t h1=atomic_load_explicit(&metric_hi[key],memory_order_acquire);
        uint32_t lo=atomic_load_explicit(&metric_lo[key],memory_order_relaxed);
        uint32_t h2=atomic_load_explicit(&metric_hi[key],memory_order_acquire);
        if(h1==h2)return ((uint64_t)h1<<32)|lo;
    }
}
void ax900_get_metrics(ax900_metrics_t *out){
    if(!out)return;
    for(unsigned i=0;i<AX900_METRIC_COUNT;i++)out->value[i]=load_metric((ax900_metric_t)i);
}
void ax_metric_add(ax900_metric_t key,int64_t delta){
    if((unsigned)key>=AX900_METRIC_COUNT || !delta)return;
    if(delta<0){
        // Gauges (POOL_USED, USB_INFLIGHT) stay well within 32-bit range.
        atomic_fetch_add_explicit(&metric_lo[key],(uint32_t)(int32_t)delta,memory_order_relaxed);
        return;
    }
    uint32_t add=(uint32_t)delta;
    uint32_t hi_add=(uint32_t)((uint64_t)delta>>32);
    uint32_t prev=atomic_fetch_add_explicit(&metric_lo[key],add,memory_order_relaxed);
    if(prev+add<prev)hi_add++;
    if(hi_add)atomic_fetch_add_explicit(&metric_hi[key],hi_add,memory_order_release);
}
void ax_metric_peak(ax900_metric_t key,uint64_t value){
    if((unsigned)key>=AX900_METRIC_COUNT)return;
    // Fast path: peaks are 32-bit values and rarely change after warmup.
    uint32_t v=(uint32_t)value;
    uint32_t cur=atomic_load_explicit(&metric_lo[key],memory_order_relaxed);
    while(v>cur){
        if(atomic_compare_exchange_weak_explicit(&metric_lo[key],&cur,v,
                memory_order_relaxed,memory_order_relaxed))break;
    }
}
