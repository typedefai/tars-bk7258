set(incs .)
set(srcs ap_main.c oled_ssd1306.c speaker_test.c tars_voice_pcm.c)

set(priv_req audio_play)

armino_component_register(SRCS "${srcs}" INCLUDE_DIRS "${incs}" PRIV_REQUIRES "${priv_req}")
