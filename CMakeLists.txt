cmake_minimum_required(VERSION 3.16)

project(WindAegis
    VERSION 1.0.0
    DESCRIPTION "Terminal application built on the open-source WindTerm components"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Qt5 5.15 REQUIRED COMPONENTS Core Gui Widgets Network)

# ---------------------------------------------------------------------------
# External dependencies.
#
# The WindTerm repository only publishes the component sources; the third
# party libraries they depend on (mbedTLS, zlib, libssh, Onigmo) have to be
# built separately.  See BUILD.md for the commands used to create these
# directories.
# ---------------------------------------------------------------------------
# By default the dependency trees are expected next to the repository
# (<repo>/../WindTerm-build/...).  They can be relocated with the environment
# variables WT_DEPS_ROOT, WT_LIBSSH_BUILD_DIR and WT_ONIGMO_BUILD_DIR, or with
# the matching -D cache entries passed to cmake.
get_filename_component(_wt_default_root "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(_wt_default_deps_root "${_wt_default_root}/WindTerm-build/install")
set(_wt_default_libssh_dir "${_wt_default_root}/WindTerm-build/build-libssh-0.11.5")
set(_wt_default_onigmo_dir "${_wt_default_root}/WindTerm-build/build-onigmo")
foreach(_wt_var WT_DEPS_ROOT WT_LIBSSH_BUILD_DIR WT_ONIGMO_BUILD_DIR)
    if(DEFINED ENV{${_wt_var}} AND NOT "$ENV{${_wt_var}}" STREQUAL "")
        get_filename_component(_wt_env_path "$ENV{${_wt_var}}" ABSOLUTE)
        if(_wt_var STREQUAL "WT_DEPS_ROOT")
            set(_wt_default_deps_root "${_wt_env_path}")
        elseif(_wt_var STREQUAL "WT_LIBSSH_BUILD_DIR")
            set(_wt_default_libssh_dir "${_wt_env_path}")
        else()
            set(_wt_default_onigmo_dir "${_wt_env_path}")
        endif()
    endif()
endforeach()

set(WT_DEPS_ROOT "${_wt_default_deps_root}"
    CACHE PATH "Install prefix containing mbedTLS and zlib headers/libraries")
set(WT_LIBSSH_BUILD_DIR "${_wt_default_libssh_dir}"
    CACHE PATH "Build directory of libssh 0.11.5")
set(WT_ONIGMO_BUILD_DIR "${_wt_default_onigmo_dir}"
    CACHE PATH "Build directory of the WindTerm modified Onigmo")

set(WT_LIBSSH_LIBRARY "${WT_LIBSSH_BUILD_DIR}/src/libssh.a")
set(WT_ONIGMO_LIBRARY "${WT_ONIGMO_BUILD_DIR}/libonig.a")
set(WT_MBEDCRYPTO_LIBRARY "${WT_DEPS_ROOT}/lib/libmbedcrypto.a")
set(WT_ZLIB_LIBRARY "${WT_DEPS_ROOT}/lib/libzlibstatic.a")

if(NOT EXISTS "${WT_LIBSSH_LIBRARY}")
    message(FATAL_ERROR "libssh static library not found: ${WT_LIBSSH_LIBRARY}\n"
                        "Set -DWT_LIBSSH_BUILD_DIR=<dir>.")
endif()
if(NOT EXISTS "${WT_LIBSSH_BUILD_DIR}/include/libssh/libssh_version.h")
    message(FATAL_ERROR "Generated libssh headers not found under "
                        "${WT_LIBSSH_BUILD_DIR}/include. Build libssh first.")
endif()
if(NOT EXISTS "${WT_ONIGMO_LIBRARY}")
    message(FATAL_ERROR "Onigmo static library not found: ${WT_ONIGMO_LIBRARY}\n"
                        "Set -DWT_ONIGMO_BUILD_DIR=<dir>.")
endif()
if(NOT EXISTS "${WT_MBEDCRYPTO_LIBRARY}" OR NOT EXISTS "${WT_ZLIB_LIBRARY}")
    message(FATAL_ERROR "mbedTLS/zlib libraries not found under ${WT_DEPS_ROOT}.\n"
                        "Set -DWT_DEPS_ROOT=<prefix>.")
endif()

set(WT_COMMON_DEFINITIONS
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE)

# ---------------------------------------------------------------------------
# windaegis_utility: Cryptography, thread local storage and small containers.
# ---------------------------------------------------------------------------
add_library(windaegis_utility STATIC
    src/Utility/CircularBuffer.h
    src/Utility/Cryptographic.cpp
    src/Utility/Cryptographic.h
    src/Utility/MemoryPointer.h
    src/Utility/ScopeGuard.h
    src/Utility/Spin.h
    src/Utility/ThreadLocal.cpp
    src/Utility/ThreadLocal.h
)
target_include_directories(windaegis_utility
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/Utility"
    PRIVATE "${WT_DEPS_ROOT}/include")
target_link_libraries(windaegis_utility PUBLIC Qt5::Core)
target_compile_definitions(windaegis_utility PUBLIC ${WT_COMMON_DEFINITIONS})

# ---------------------------------------------------------------------------
# windaegis_protocols: Telnet protocol helpers.
# ---------------------------------------------------------------------------
add_library(windaegis_protocols STATIC
    src/Protocols/Protocol.h
    src/Protocols/TelnetProtocol.cpp
    src/Protocols/TelnetProtocol.h
)
target_include_directories(windaegis_protocols
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/Protocols")
target_link_libraries(windaegis_protocols PUBLIC Qt5::Core)
target_compile_definitions(windaegis_protocols PUBLIC ${WT_COMMON_DEFINITIONS})

# ---------------------------------------------------------------------------
# windaegis_pty: ConPTY based pseudo terminal (Windows only).
# ---------------------------------------------------------------------------
set(WT_PTY_SOURCES
    src/Pty/Pty.cpp
    src/Pty/Pty.h
)
if(WIN32)
    list(APPEND WT_PTY_SOURCES
        src/Pty/ConPty.cpp
        src/Pty/ConPty.h
        src/Pty/ConPtyApi.cpp
        src/Pty/ConPtyApi.h)
endif()

add_library(windaegis_pty STATIC ${WT_PTY_SOURCES})
target_include_directories(windaegis_pty
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/Pty"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/Utility")
target_link_libraries(windaegis_pty PUBLIC Qt5::Core)
target_compile_definitions(windaegis_pty PUBLIC ${WT_COMMON_DEFINITIONS})
if(WIN32)
    target_compile_definitions(windaegis_pty PUBLIC
        _WIN32_WINNT=0x0A00
        COMPILE_CONPTY_ENABLED=1)
endif()

# ---------------------------------------------------------------------------
# windaegis_widgets: ScrollBar, Splitter and PopupWidget.
# ---------------------------------------------------------------------------
add_library(windaegis_widgets STATIC
    src/Widgets/PopupWidget.cpp
    src/Widgets/PopupWidget.h
    src/Widgets/ScrollBar.cpp
    src/Widgets/ScrollBar.h
    src/Widgets/Splitter.cpp
    src/Widgets/Splitter.h
)
target_include_directories(windaegis_widgets
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/Widgets")
target_link_libraries(windaegis_widgets PUBLIC Qt5::Widgets)
target_compile_definitions(windaegis_widgets PUBLIC ${WT_COMMON_DEFINITIONS})

# ---------------------------------------------------------------------------
# WindAegis application.
# ---------------------------------------------------------------------------
add_executable(WindAegis
    demo/ConnectionDialog.cpp
    demo/ConnectionDialog.h
    demo/ConnectionProfile.cpp
    demo/ConnectionProfile.h
    demo/ConnectionStore.cpp
    demo/ConnectionStore.h
    demo/CrashHandler.cpp
    demo/CrashHandler.h
    demo/Logging.cpp
    demo/Logging.h
    demo/Localization.cpp
    demo/Localization.h
    demo/MainWindow.cpp
    demo/MainWindow.h
    demo/PerformanceMonitor.cpp
    demo/PerformanceMonitor.h
    demo/SelfTest.cpp
    demo/SelfTest.h
    demo/TerminalTab.cpp
    demo/TerminalTab.h
    demo/Theme.cpp
    demo/Theme.h
    demo/main.cpp
    demo/session/LocalSession.cpp
    demo/session/LocalSession.h
    demo/session/SshSession.cpp
    demo/session/SshSession.h
    demo/session/SftpTransfer.cpp
    demo/session/SftpTransfer.h
    demo/session/TelnetSession.cpp
    demo/session/TelnetSession.h
    demo/session/TerminalSession.cpp
    demo/session/TerminalSession.h
    demo/terminal/TerminalEmulator.cpp
    demo/terminal/TerminalEmulator.h
    demo/terminal/TerminalView.cpp
    demo/terminal/TerminalView.h
)

target_include_directories(WindAegis PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/demo"
    "${CMAKE_CURRENT_SOURCE_DIR}/demo/session"
    "${CMAKE_CURRENT_SOURCE_DIR}/demo/terminal"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Onigmo"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/libssh/include"
    "${WT_LIBSSH_BUILD_DIR}/include"
    "${WT_DEPS_ROOT}/include")

target_compile_definitions(WindAegis PRIVATE
    ${WT_COMMON_DEFINITIONS}
    LIBSSH_STATIC
    _WIN32_WINNT=0x0A00
    COMPILE_CONPTY_ENABLED=1)

target_link_libraries(WindAegis PRIVATE
    windaegis_widgets
    windaegis_pty
    windaegis_protocols
    windaegis_utility
    "${WT_LIBSSH_LIBRARY}"
    "${WT_ONIGMO_LIBRARY}"
    "${WT_MBEDCRYPTO_LIBRARY}"
    "${WT_ZLIB_LIBRARY}"
    Qt5::Widgets
    Qt5::Gui
    Qt5::Network
    Qt5::Core
    ws2_32
    iphlpapi
    advapi32
    bcrypt
    userenv
    psapi)

# Copy the Qt runtime next to the executable so it can be started directly
# from Explorer as well.
if(WIN32)
    get_target_property(_wt_qmake Qt5::qmake IMPORTED_LOCATION)
    if(_wt_qmake)
        get_filename_component(_wt_qt_bin_dir "${_wt_qmake}" DIRECTORY)
        find_program(WT_WINDEPLOYQT windeployqt HINTS "${_wt_qt_bin_dir}")
        if(WT_WINDEPLOYQT)
            add_custom_command(TARGET WindAegis POST_BUILD
                COMMAND "${WT_WINDEPLOYQT}"
                        --no-translations
                        --no-system-d3d-compiler
                        --no-opengl-sw
                        "$<TARGET_FILE:WindAegis>"
                # Qt's built-in font database looks for lib/fonts next to the
                # executable and warns on every font query when it is missing.
                # Fonts are resolved from the OS on Windows, so an empty
                # directory is enough to keep the logs quiet.
                COMMAND "${CMAKE_COMMAND}" -E make_directory
                        "$<TARGET_FILE_DIR:WindAegis>/lib/fonts"
                COMMENT "Deploying Qt runtime for WindAegis")
        else()
            # windeployqt is not part of every Qt installation (it is a
            # separate component in the Qt online installer).  Copy the
            # minimal runtime manually: Qt DLLs, the MinGW runtime and the
            # platform/style plugins needed by the application.
            get_filename_component(_wt_qt_prefix "${_wt_qt_bin_dir}/.." ABSOLUTE)
            get_filename_component(_wt_mingw_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
            set(_wt_runtime_dlls
                "${_wt_qt_bin_dir}/Qt5Core.dll"
                "${_wt_qt_bin_dir}/Qt5Gui.dll"
                "${_wt_qt_bin_dir}/Qt5Widgets.dll"
                "${_wt_qt_bin_dir}/Qt5Network.dll"
                "${_wt_mingw_bin}/libgcc_s_seh-1.dll"
                "${_wt_mingw_bin}/libstdc++-6.dll"
                "${_wt_mingw_bin}/libwinpthread-1.dll")
            add_custom_command(TARGET WindAegis POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E make_directory
                        "$<TARGET_FILE_DIR:WindAegis>/platforms"
                        "$<TARGET_FILE_DIR:WindAegis>/styles"
                        "$<TARGET_FILE_DIR:WindAegis>/lib/fonts"
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                        ${_wt_runtime_dlls}
                        "$<TARGET_FILE_DIR:WindAegis>"
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                        "${_wt_qt_prefix}/plugins/platforms/qwindows.dll"
                        "${_wt_qt_prefix}/plugins/platforms/qoffscreen.dll"
                        "${_wt_qt_prefix}/plugins/platforms/qminimal.dll"
                        "$<TARGET_FILE_DIR:WindAegis>/platforms"
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                        "${_wt_qt_prefix}/plugins/styles/qwindowsvistastyle.dll"
                        "$<TARGET_FILE_DIR:WindAegis>/styles"
                COMMENT "Copying Qt runtime for WindAegis")
        endif()
    endif()
endif()
