set(incs .)
set(srcs ap_main.c oled_ssd1306.c camera_test.c sdcard_test.c control_panel.c yuv_layout.c mic_test.c speaker_test.c)

set(priv_req audio_play media_service multimedia bk_dvp bk_peripheral fatfs bk_wifi bk_netif lwip_intf_v2_1)

armino_component_register(SRCS "${srcs}" INCLUDE_DIRS "${incs}" PRIV_REQUIRES "${priv_req}")
