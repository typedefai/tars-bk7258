set(incs .)
set(srcs ap_main.c oled_ssd1306.c camera_test.c mic_test.c speaker_test.c)

set(priv_req audio_play media_service multimedia bk_dvp bk_peripheral)

armino_component_register(SRCS "${srcs}" INCLUDE_DIRS "${incs}" PRIV_REQUIRES "${priv_req}")
