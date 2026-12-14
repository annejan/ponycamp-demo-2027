# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
idf_component_register(
	SRCS
		"main.c"
		"../src/render.c"
		"../src/render_core.c"
		"../src/render_core_b.c"
		"../src/scene.c"
		"../src/bench.c"
		"../src/proc.c"
		"../src/show.c"
		"../src/text.c"
		"../src/overlay.c"
		"../src/music.c"
		"ppa_overlay.c"
	PRIV_REQUIRES
		esp_app_format
		esp_timer
		fatfs
		nvs_flash
		badge-bsp
		tpk_badge_hid
		tpk_display
		tpk_audio
		esp_driver_ppa
		tpk_sdlog
		tpk_crashlog
	INCLUDE_DIRS
		"."
		"../src"
		"../third_party/small3dlib"
)
# small3dlib leaves many locals and parameters unused
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-variable -Wno-unused-function -Wno-unused-but-set-variable)

target_compile_definitions(${COMPONENT_LIB} PRIVATE RENDER_PROBE)
