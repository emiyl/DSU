cmake_minimum_required(VERSION 3.20)
project(dsu_switch LANGUAGES C)

add_subdirectory(dsu)

if(NOT NINTENDO_SWITCH)
    find_package(SDL2 REQUIRED CONFIG)

    add_executable(dsu-controller
        app/main.c
        app/sdl_display.c
        app/controller.c
        app/hold.c
        app/logging.c
        platform/desktop.c
    )
    target_link_libraries(dsu-controller
        PRIVATE
            dsu::server
            SDL2::SDL2
            SDL2::SDL2main
    )
    target_compile_options(dsu-controller PRIVATE -Wall -Wextra -Werror)
    target_compile_features(dsu-controller PRIVATE c_std_11)

    return()
endif()

if(NINTENDO_SWITCH2)
    set(DSU_SWITCH_TARGET "dsu-controller-switch2")
    set(DSU_SWITCH_PLATFORM_NAME "Nintendo Switch 2")
else()
    set(DSU_SWITCH_TARGET "dsu-controller-switch1")
    set(DSU_SWITCH_PLATFORM_NAME "Nintendo Switch")
endif()

add_executable(${DSU_SWITCH_TARGET}
    app/main.c
    app/sdl_display.c
    app/controller.c
    app/hold.c
    app/logging.c
    platform/switch.c
)

target_compile_definitions(${DSU_SWITCH_TARGET} PRIVATE
    DSU_SWITCH_PLATFORM_NAME="${DSU_SWITCH_PLATFORM_NAME}"
)
target_compile_options(${DSU_SWITCH_TARGET} PRIVATE -Wall -Wextra -Werror)
target_include_directories(${DSU_SWITCH_TARGET}
    PRIVATE
        "${DEVKITPRO}/portlibs/switch/include"
        "${DEVKITPRO}/portlibs/switch/include/SDL2"
)
target_link_libraries(${DSU_SWITCH_TARGET}
    PRIVATE
        dsu::server
        nx
        SDL2
        EGL
        drm_nouveau
        glapi
        pthread
        stdc++
)

nx_create_nro(${DSU_SWITCH_TARGET}
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${DSU_SWITCH_TARGET}.nro"
)
