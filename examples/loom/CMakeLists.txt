# Loom: the plugin-assembled assistant, one file per module.
#
# The include path is the project root, so a file says what it depends on
# ("core/kernel.h", "infra/session.h") instead of guessing at a relative path.
#
# This file works in two places: as part of CUI's examples, where the parent
# directory has already found the library, and on its own — the published copy —
# where CUI is located here and built as a subproject.

cmake_minimum_required(VERSION 3.14)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(loom C)

    set(CMAKE_C_STANDARD 99)
    set(CMAKE_C_STANDARD_REQUIRED ON)

    # The examples are not wanted inside a project of their own.
    set(CUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(CUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)

    set(CUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../CUI" CACHE PATH "A CUI checkout to build against")
    add_subdirectory(${CUI_DIR} ${CMAKE_BINARY_DIR}/cui)
endif()

# An executable built on CUI: no console on Windows (cui_app_target), and the
# library as the one dependency. The same shape CUI's own examples use.
function(loom_app name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE cui::cui)
    cui_app_target(${name})
endfunction()

set(LOOM_SOURCES
    main.c
    app.c

    core/kernel.c
    core/content.c

    infra/json.c
    infra/config.c
    infra/session.c
    infra/tools.c
    infra/stream.c
    infra/worker.c
    infra/fonts.c

    plugins/topbar.c
    plugins/sidebar.c
    plugins/rightbar.c
    plugins/models.c
    plugins/conversation.c
    plugins/composer.c
    plugins/sources.c
    plugins/plan.c
    plugins/files.c
    plugins/suggestions.c
    plugins/mock_llm.c
    plugins/llm.c
    plugins/llm_config.c
    plugins/devtools.c
    plugins/shell.c
)

loom_app(loom ${LOOM_SOURCES})
target_include_directories(loom PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# the llm plugin talks to an OpenAI compatible endpoint over WinHTTP
if(WIN32)
    target_link_libraries(loom PRIVATE winhttp)
endif()
