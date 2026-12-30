cmake_minimum_required(VERSION 3.22.1)
project(questdoomvr LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

# Export ANativeActivity_onCreate for NativeActivity
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -u ANativeActivity_onCreate")

# Prefab OpenXR loader from org.khronos.openxr:openxr_loader_for_android
find_package(OpenXR REQUIRED CONFIG)

# Android native_app_glue from NDK
set(GLUE_DIR "${ANDROID_NDK}/sources/android/native_app_glue")
add_library(native_app_glue STATIC "${GLUE_DIR}/android_native_app_glue.c")
target_include_directories(native_app_glue PUBLIC "${GLUE_DIR}")

# DoomGeneric core C engine sources
set(DOOM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/doomgeneric-master/doomgeneric")
set(DOOM_SOURCES
    "${DOOM_DIR}/am_map.c"
    "${DOOM_DIR}/d_event.c"
    "${DOOM_DIR}/d_items.c"
    "${DOOM_DIR}/d_iwad.c"
    "${DOOM_DIR}/d_loop.c"
    "${DOOM_DIR}/d_main.c"
    "${DOOM_DIR}/d_mode.c"
    "${DOOM_DIR}/d_net.c"
    "${DOOM_DIR}/doomdef.c"
    "${DOOM_DIR}/doomgeneric.c"
    "${DOOM_DIR}/doomstat.c"
    "${DOOM_DIR}/dstrings.c"
    "${DOOM_DIR}/dummy.c"
    "${DOOM_DIR}/f_finale.c"
    "${DOOM_DIR}/f_wipe.c"
    "${DOOM_DIR}/g_game.c"
    "${DOOM_DIR}/gusconf.c"
    "${DOOM_DIR}/hu_lib.c"
    "${DOOM_DIR}/hu_stuff.c"
    "${DOOM_DIR}/i_cdmus.c"
    "${DOOM_DIR}/i_endoom.c"
    "${DOOM_DIR}/i_input.c"
    "${DOOM_DIR}/i_joystick.c"
    "${DOOM_DIR}/i_scale.c"
    "${DOOM_DIR}/i_sound.c"
    "${DOOM_DIR}/i_system.c"
    "${DOOM_DIR}/i_timer.c"
    "${DOOM_DIR}/i_video.c"
    "${DOOM_DIR}/info.c"
    "${DOOM_DIR}/m_argv.c"
    "${DOOM_DIR}/m_bbox.c"
    "${DOOM_DIR}/m_cheat.c"
    "${DOOM_DIR}/m_config.c"
    "${DOOM_DIR}/m_controls.c"
    "${DOOM_DIR}/m_fixed.c"
    "${DOOM_DIR}/m_menu.c"
    "${DOOM_DIR}/m_misc.c"
    "${DOOM_DIR}/m_random.c"
    "${DOOM_DIR}/memio.c"
    "${DOOM_DIR}/mus2mid.c"
    "${DOOM_DIR}/p_ceilng.c"
    "${DOOM_DIR}/p_doors.c"
    "${DOOM_DIR}/p_enemy.c"
    "${DOOM_DIR}/p_floor.c"
    "${DOOM_DIR}/p_inter.c"
    "${DOOM_DIR}/p_lights.c"
    "${DOOM_DIR}/p_map.c"
    "${DOOM_DIR}/p_maputl.c"
    "${DOOM_DIR}/p_mobj.c"
    "${DOOM_DIR}/p_plats.c"
    "${DOOM_DIR}/p_pspr.c"
    "${DOOM_DIR}/p_saveg.c"
    "${DOOM_DIR}/p_setup.c"
    "${DOOM_DIR}/p_sight.c"
    "${DOOM_DIR}/p_spec.c"
    "${DOOM_DIR}/p_switch.c"
    "${DOOM_DIR}/p_telept.c"
    "${DOOM_DIR}/p_tick.c"
    "${DOOM_DIR}/p_user.c"
    "${DOOM_DIR}/r_bsp.c"
    "${DOOM_DIR}/r_data.c"
    "${DOOM_DIR}/r_draw.c"
    "${DOOM_DIR}/r_main.c"
    "${DOOM_DIR}/r_plane.c"
    "${DOOM_DIR}/r_segs.c"
    "${DOOM_DIR}/r_sky.c"
    "${DOOM_DIR}/r_things.c"
    "${DOOM_DIR}/s_sound.c"
    "${DOOM_DIR}/sha1.c"
    "${DOOM_DIR}/sounds.c"
    "${DOOM_DIR}/st_lib.c"
    "${DOOM_DIR}/st_stuff.c"
    "${DOOM_DIR}/statdump.c"
    "${DOOM_DIR}/tables.c"
    "${DOOM_DIR}/v_video.c"
    "${DOOM_DIR}/w_checksum.c"
    "${DOOM_DIR}/w_file.c"
    "${DOOM_DIR}/w_file_stdc.c"
    "${DOOM_DIR}/w_main.c"
    "${DOOM_DIR}/w_wad.c"
    "${DOOM_DIR}/wi_stuff.c"
    "${DOOM_DIR}/z_zone.c"
)

add_library(doomcore STATIC ${DOOM_SOURCES})
target_include_directories(doomcore PUBLIC "${DOOM_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(doomcore PUBLIC NORMALUNIX LINUX FEATURE_SOUND=1)
target_compile_options(doomcore PRIVATE -O2 -Wno-pointer-sign -Wno-format-security -Wno-deprecated-declarations)

add_library(questdoomvr SHARED
    vr_main.cpp
    vr_openxr.cpp
    vr_renderer.cpp
    vr_textures.cpp
    vr_weapons.cpp
    vr_audio.cpp
)

target_include_directories(questdoomvr PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${DOOM_DIR}"
)

target_compile_options(questdoomvr PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)

target_link_libraries(questdoomvr
    doomcore
    native_app_glue
    OpenXR::openxr_loader
    EGL
    GLESv3
    OpenSLES
    android
    log
    m
)
