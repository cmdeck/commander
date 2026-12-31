cmake_minimum_required(VERSION 3.21)
project(cmdeck_commander VERSION 1.0.0 LANGUAGES CXX C)

if (PROJECT_IS_TOP_LEVEL)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    if (NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    endif()
    if (MSVC)
        add_compile_options(/utf-8 /Zc:__cplusplus /MP)
    endif()
endif()

set(_CMDECK_COMMANDER_FREESTANDING OFF)
if (KEEL_FREESTANDING OR CMAKE_SYSTEM_NAME STREQUAL "Generic")
    set(_CMDECK_COMMANDER_FREESTANDING ON)
endif()

if (_CMDECK_COMMANDER_FREESTANDING)
    option(CMDECK_COMMANDER_BUILD_APP "Build standalone desktop cmdeck_commander executable" OFF)
    option(CMDECK_COMMANDER_BUILD_TESTS "Build cmdeck_commander unit tests" OFF)
else()
    option(CMDECK_COMMANDER_BUILD_APP "Build standalone desktop cmdeck_commander executable" ${PROJECT_IS_TOP_LEVEL})
    option(CMDECK_COMMANDER_BUILD_TESTS "Build cmdeck_commander unit tests" ${PROJECT_IS_TOP_LEVEL})
endif()

if (CMDECK_COMMANDER_BUILD_TESTS)
    enable_testing()
endif()

if (NOT TARGET guikit::inspector)
    foreach(_CAND_BUNDLE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../guikit/bundle"
        "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/guikit"
    )
        if (EXISTS "${_CAND_BUNDLE}/CMakeLists.txt")
            set(GUIKIT_BUNDLE_BUILD_SHOWROOM OFF)
            set(GUIKIT_BUNDLE_BUILD_TESTS OFF)
            set(GUIKIT_BUNDLE_BUILD_SDL OFF)
            set(GUIKIT_BUNDLE_BUILD_WEBVIEW OFF)
            add_subdirectory("${_CAND_BUNDLE}" "${CMAKE_CURRENT_BINARY_DIR}/guikit_bundle" EXCLUDE_FROM_ALL)
            break()
        endif()
    endforeach()
endif()

if (NOT TARGET guikit::inspector)
    find_package(guikit_inspector REQUIRED)
endif()

add_library(cmdeck_commander_core STATIC
    src/commander_vfs.cpp
    src/commander_job_runner.cpp
    src/file_editor_modal.cpp
    src/commander_ops_modals.cpp
    src/commander_workbench.cpp
)
add_library(cmdeck::commander_core ALIAS cmdeck_commander_core)

target_compile_features(cmdeck_commander_core PUBLIC cxx_std_20)
target_include_directories(cmdeck_commander_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(cmdeck_commander_core PUBLIC
    guikit::core
    guikit::inspector
)

set(_CMDECK_CMD_ALLOWED_ROOTS "")
foreach(_DEP_TGT guikit::signal guikit::inspector guikit::sw)
    if (TARGET ${_DEP_TGT})
        get_target_property(_DEP_INCS ${_DEP_TGT} INTERFACE_INCLUDE_DIRECTORIES)
        foreach(_INC IN LISTS _DEP_INCS)
            string(REGEX REPLACE "^\\$<BUILD_INTERFACE:([^>]+)>$" "\\1" _CLEAN "${_INC}")
            if (NOT _CLEAN MATCHES "^\\$<" AND EXISTS "${_CLEAN}")
                list(APPEND _CMDECK_CMD_ALLOWED_ROOTS "${_CLEAN}")
            endif()
        endforeach()
    endif()
endforeach()

if (COMMAND guikit_enforce_guidelines AND COMMAND keel_enforce_guidelines)
    guikit_enforce_guidelines(cmdeck_commander_core
        HEADERS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/include"
        ALLOWED_INCLUDE_ROOTS ${_CMDECK_CMD_ALLOWED_ROOTS}
        STANDALONE_HEADERS ${CMDECK_COMMANDER_BUILD_TESTS}
        TEST_NAME test_cmdeck_commander_headers
    )
endif()

if (CMDECK_COMMANDER_BUILD_APP AND NOT _CMDECK_COMMANDER_FREESTANDING AND TARGET guikit::native)
    guikit_add_app(cmdeck_commander
        src/main_desktop.cpp
    )
    target_link_libraries(cmdeck_commander PRIVATE
        cmdeck::commander_core
        guikit::native
    )
    if (TARGET guikit::text)
        target_link_libraries(cmdeck_commander PRIVATE guikit::text)
    endif()
    if (COMMAND guikit_enforce_guidelines AND COMMAND keel_enforce_guidelines)
        guikit_enforce_guidelines(cmdeck_commander
            ALLOWED_INCLUDE_ROOTS ${_CMDECK_CMD_ALLOWED_ROOTS}
        )
    endif()
endif()

if (CMDECK_COMMANDER_BUILD_TESTS AND NOT _CMDECK_COMMANDER_FREESTANDING)
    add_executable(test_cmdeck_commander
        tests/test_cmdeck_commander.cpp
    )
    target_link_libraries(test_cmdeck_commander PRIVATE cmdeck::commander_core)
    if (TARGET guikit::sw)
        target_link_libraries(test_cmdeck_commander PRIVATE guikit::sw)
        target_compile_definitions(test_cmdeck_commander PRIVATE TEST_CMDECK_COMMANDER_HAS_SW=1)
    endif()
    if (COMMAND guikit_enforce_guidelines AND COMMAND keel_enforce_guidelines)
        guikit_enforce_guidelines(test_cmdeck_commander
            ALLOWED_INCLUDE_ROOTS ${_CMDECK_CMD_ALLOWED_ROOTS}
        )
    endif()
    add_test(NAME cmdeck_commander COMMAND test_cmdeck_commander)
endif()
