/* SPDX-License-Identifier: MIT. Bounded HDMI SD controls, independent of PC. */
#ifndef HDMI_LOWLINE_SERVICE_H
#define HDMI_LOWLINE_SERVICE_H
#include <stdint.h>
#define LL_MAGIC UINT32_C(0x4c4c4e31)
#define LL_BASE "/dev_hdd0/tmp/crt_lowline"
#define LL_READY LL_BASE ".v1.ready"
#define LL_REQUEST LL_BASE ".request"
#define LL_REPLY LL_BASE ".reply"
#define LL_LOG LL_BASE ".log"
enum { LL_INSPECT=1, LL_STOCK_NTSC, LL_STOCK_PAL, LL_CANCEL, LL_CAND_NTSC, LL_CAND_PAL };
enum { LL_IDLE, LL_ENTERING, LL_ACTIVE, LL_RESTORING, LL_DONE, LL_REFUSED, LL_RECOVERY_FAILED };
enum { LL_OK, LL_BAD_REQUEST, LL_PREPARE_ERROR, LL_ENTER_ERROR, LL_TIMEOUT, LL_CANCELLED, LL_RESTORE_ERROR };
typedef struct { uint32_t magic,sequence,action,value; } ll_request;
typedef struct { uint32_t magic,sequence,state,detail; } ll_reply;
typedef struct {
 int (*prepare)(unsigned),(*enter)(unsigned),(*at_target)(unsigned);
 int (*restore)(void),(*at_original)(void);
 uint64_t (*clock)(void);
} ll_ops;
typedef struct {
 uint32_t seen,sequence,action,state,detail;
 unsigned owned,retries,halted;
 uint64_t deadline,retry;
} ll_service;
extern int32_t ll_candidate_value; /* request value of the current candidate */
int ll_busy(const ll_service *);
int ll_tick(ll_service *,const ll_ops *,uint64_t,const ll_request *,ll_reply *);
#endif
