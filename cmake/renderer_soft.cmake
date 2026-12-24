if(NOT BUILD_CLIENT OR NOT BUILD_RENDERER_SOFT)
    return()
endif()

include(utils/set_output_dirs)
include(renderer_common)

# renderer_soft: renderer_opengl1's front and back end over a software GL 1.x
# subset (code/renderersoft), in a window with no GL context (sdl_swimp.c).
# No OpenGL library is linked or loaded.

set(RENDERER_SOFT_SOURCES
    ${SOURCE_DIR}/renderergl1/tr_altivec.c
    ${SOURCE_DIR}/renderergl1/tr_animation.c
    ${SOURCE_DIR}/renderergl1/tr_backend.c
    ${SOURCE_DIR}/renderergl1/tr_bsp.c
    ${SOURCE_DIR}/renderergl1/tr_cmds.c
    ${SOURCE_DIR}/renderergl1/tr_curve.c
    ${SOURCE_DIR}/renderergl1/tr_flares.c
    ${SOURCE_DIR}/renderergl1/tr_image.c
    ${SOURCE_DIR}/renderergl1/tr_init.c
    ${SOURCE_DIR}/renderergl1/tr_light.c
    ${SOURCE_DIR}/renderergl1/tr_main.c
    ${SOURCE_DIR}/renderergl1/tr_marks.c
    ${SOURCE_DIR}/renderergl1/tr_mesh.c
    ${SOURCE_DIR}/renderergl1/tr_model.c
    ${SOURCE_DIR}/renderergl1/tr_model_iqm.c
    ${SOURCE_DIR}/renderergl1/tr_scene.c
    ${SOURCE_DIR}/renderergl1/tr_shade.c
    ${SOURCE_DIR}/renderergl1/tr_shade_calc.c
    ${SOURCE_DIR}/renderergl1/tr_shader.c
    ${SOURCE_DIR}/renderergl1/tr_shadows.c
    ${SOURCE_DIR}/renderergl1/tr_sky.c
    ${SOURCE_DIR}/renderergl1/tr_surface.c
    ${SOURCE_DIR}/renderergl1/tr_world.c
    ${SOURCE_DIR}/renderersoft/sw_gl.c
)

set(RENDERER_SOFT_BASENAME renderer_soft)
set(RENDERER_SOFT_BINARY ${RENDERER_SOFT_BASENAME})

list(APPEND RENDERER_SOFT_BINARY_SOURCES
    ${RENDERER_COMMON_SOURCES}
    ${RENDERER_SOFT_SOURCES}
    ${SOURCE_DIR}/sdl/sdl_swimp.c
    ${RENDERER_LIBRARY_SOURCES})

# everything the GL renderers link except OpenGL itself
set(RENDERER_SOFT_LIBRARIES ${RENDERER_LIBRARIES})
list(REMOVE_ITEM RENDERER_SOFT_LIBRARIES "-framework OpenGL")

if(USE_RENDERER_DLOPEN)
    list(APPEND RENDERER_SOFT_BINARY_SOURCES ${DYNAMIC_RENDERER_SOURCES})

    add_library(${RENDERER_SOFT_BINARY} SHARED ${RENDERER_SOFT_BINARY_SOURCES})

    target_link_libraries(      ${RENDERER_SOFT_BINARY} PRIVATE ${RENDERER_SOFT_LIBRARIES})
    target_include_directories( ${RENDERER_SOFT_BINARY} PRIVATE ${RENDERER_INCLUDE_DIRS})
    target_compile_definitions( ${RENDERER_SOFT_BINARY} PRIVATE ${RENDERER_DEFINITIONS})
    target_compile_options(     ${RENDERER_SOFT_BINARY} PRIVATE ${RENDERER_COMPILE_OPTIONS})
    target_link_options(        ${RENDERER_SOFT_BINARY} PRIVATE ${RENDERER_LINK_OPTIONS})

    set_output_dirs(${RENDERER_SOFT_BINARY})
endif()


# swgl_test: the software GL subset against a real OpenGL, call for call,
# on generated textures and geometry (no game data). CI runs it on Mesa
# llvmpipe and compares with tools/scenes/compare.py.
option(BUILD_SWGL_TEST "Build swgl_test, renderer_soft's GL conformance test" OFF)
if(BUILD_SWGL_TEST)
    add_executable(swgl_test
        ${SOURCE_DIR}/renderersoft/tests/swgl_test.c
        ${SOURCE_DIR}/renderersoft/sw_gl.c
        ${SOURCE_DIR}/qcommon/q_shared.c
        ${SOURCE_DIR}/qcommon/q_math.c)
    target_include_directories(swgl_test PRIVATE ${RENDERER_INCLUDE_DIRS})
    target_compile_definitions(swgl_test PRIVATE ${RENDERER_DEFINITIONS})
    target_link_libraries(swgl_test PRIVATE ${RENDERER_SOFT_LIBRARIES} m)
    set_output_dirs(swgl_test)
endif()
