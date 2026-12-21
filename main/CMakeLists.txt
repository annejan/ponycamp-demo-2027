# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
idf_component_register(
	SRCS
		"main.c"
		"../src/r3d.c"
		"../src/stage.c"
		"../src/meter.c"
		"../src/song.c"
		"../src/scene.c"
		"../src/bench.c"
		"../src/proc.c"
		"../src/show.c"
		"../src/text.c"
		"../src/overlay.c"
		"../src/music.c"
		"../src/camp.c"
		"../src/sfx.c"
		"../src/crew.c"
		"../src/moves.c"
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

# The renderer: float math without errno or strict IEEE order, so floorf,
# ceilf, sqrtf and fminf are instructions, not library calls
set_source_files_properties("../src/r3d.c" "../src/stage.c" "../src/camp.c" "../src/crew.c" "../src/moves.c" PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math;-fno-finite-math-only")

# The 3D picture's size: PONYCAMP_W and PONYCAMP_H in the environment at
# build time (default 400x240, which the PPA scales 2x to the panel)
if(DEFINED ENV{PONYCAMP_W} AND DEFINED ENV{PONYCAMP_H})
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DEMO_W=$ENV{PONYCAMP_W} DEMO_H=$ENV{PONYCAMP_H})
endif()

# Pictures of the story's own size: main/ppa_overlay.c
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=ppa_do_scale_rotate_mirror")
