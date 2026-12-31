#pragma once

#include <common/bk_include.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Start the SoftAP and HTTP control panel server. */
bk_err_t control_panel_start(void);

/* SoftAP SSID / IP once started; otherwise NULL. */
const char *control_panel_get_ssid(void);
const char *control_panel_get_ip(void);
bool control_panel_is_started(void);

/* Software grey-world AWB using GC2145 manual R/G/B ratio registers. */
void control_panel_awb_tick(void);

#ifdef __cplusplus
}
#endif
