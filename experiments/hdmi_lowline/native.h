/* SPDX-License-Identifier: MIT. Native SD HDMI controls; no saved-setting writes. */
#ifndef HDMI_LOWLINE_NATIVE_H
#define HDMI_LOWLINE_NATIVE_H
#include "service.h"
void ll_native_log(void (*)(const char *,uint32_t));
const ll_ops *ll_native_ops(void);
#endif
