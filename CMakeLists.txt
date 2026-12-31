cmake_minimum_required(VERSION 3.21)
project(omaweb VERSION 0.1.1 DESCRIPTION "Touch browser for Omarchy A" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
include(GNUInstallDirs)

# The browser needs WPE WebKit 2.54 (Linux). Without it (OMAWEB_BUILD_APP=OFF)
# only the engine-independent core and its tests build, on any system with Qt.
option(OMAWEB_BUILD_APP "Build the browser (needs wpewebkit 2.54 with WPE Platform)" ON)
option(OMAWEB_BUILD_TESTS "Build the unit tests" ON)
# Test hooks: the control socket (--enable-control, --eval), separate profiles,
# cookie seeds and the OMAWEB_* engine switches. Release builds leave them out.
# Pages on a Wayland subsurface instead of Qt textures: opt-in until it shows
# a gain on the weakest devices. It uses Qt's private Wayland client API, so
# a browser built with it must be rebuilt for every Qt release.
option(OMAWEB_WAYLAND_SUBSURFACE "Present pages on a Wayland subsurface (Qt private API)" OFF)
option(OMAWEB_DEVELOPER_BUILD "Build in the test hooks (never for release packages)" OFF)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Network)
qt_standard_project_setup(REQUIRES 6.5)
# GLib's headers use "signals" as a name; Qt's keyword macros would break them.
add_compile_definitions(QT_NO_KEYWORDS)

# What the browser decides without WebKit: addresses, site preferences, the
# content filter's cache plan, command line, resident policy, single instance.
add_library(omaweb_core STATIC
    src/core/address.cpp src/core/address.h
    src/core/browsersettings.cpp src/core/browsersettings.h
    src/core/devbuild.h
    src/core/filtercache.cpp src/core/filtercache.h
    src/core/options.cpp src/core/options.h
    src/core/pagehelpers.cpp src/core/pagehelpers.h
    src/core/runtime.cpp src/core/runtime.h
    src/core/residentpolicy.cpp src/core/residentpolicy.h
    src/core/singleinstance.cpp src/core/singleinstance.h
    src/core/siteprefs.cpp src/core/siteprefs.h
    src/core/storagequota.cpp src/core/storagequota.h
)
set_target_properties(omaweb_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(omaweb_core PUBLIC src)
target_link_libraries(omaweb_core PUBLIC Qt6::Core Qt6::Network)
# 64-bit file offsets, sizes and inode numbers on 32-bit ARM too: the storage
# measurement reads directories and file sizes beyond 32 bits.
target_compile_definitions(omaweb_core PRIVATE _FILE_OFFSET_BITS=64)
if(OMAWEB_DEVELOPER_BUILD)
    target_compile_definitions(omaweb_core PUBLIC OMAWEB_DEVELOPER_BUILD)
endif()

if(OMAWEB_BUILD_APP)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Gui Quick DBus Svg)
    find_package(PkgConfig REQUIRED)
    # wpe-platform-2.0 is part of the wpewebkit package; egl, gio and libpsl
    # (the public-suffix list) come with mesa/libglvnd, glib2 and libsoup3,
    # which wpewebkit depends on anyway.
    pkg_check_modules(WPE REQUIRED IMPORTED_TARGET
        wpe-webkit-2.0>=2.54 wpe-platform-2.0 egl gio-2.0 libpsl)
    # Developer builds seed cookies through libsoup (wpewebkit's own).
    if(OMAWEB_DEVELOPER_BUILD)
        pkg_check_modules(SOUP REQUIRED IMPORTED_TARGET libsoup-3.0)
    endif()

    # Keep WebKit and Qt Quick out of the listener's DT_NEEDED list.
    qt_add_executable(omaweb src/main.cpp src/browser.h)
    target_link_libraries(omaweb PRIVATE omaweb_core Qt6::Gui)
    file(RELATIVE_PATH ui_dir "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_LIBDIR}/omaweb")
    target_compile_definitions(omaweb PRIVATE OMAWEB_VERSION="${PROJECT_VERSION}" OMAWEB_UI_DIR="${ui_dir}")

    qt_add_library(omaweb_ui SHARED
        src/engine/waylandsubsurface.h
        src/browser.h
        src/app.cpp src/app.h
        src/engine/browserengine.cpp src/engine/browserengine.h
        src/engine/webkitfilterstore.cpp src/engine/webkitfilterstore.h
        src/engine/webview.cpp src/engine/webview.h
        src/engine/wpeclipboard.cpp src/engine/wpeclipboard.h
        src/engine/wpeplatform.cpp src/engine/wpeplatform.h
        src/fileicons.cpp src/fileicons.h
        src/theme.cpp src/theme.h
    )
    if(OMAWEB_WAYLAND_SUBSURFACE)
        enable_language(C)
        find_package(Qt6 6.5 REQUIRED COMPONENTS WaylandClientPrivate)
        pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client libdrm)
        pkg_check_modules(WAYLAND_PROTOCOLS REQUIRED wayland-protocols>=1.34)
        pkg_get_variable(protocols_dir wayland-protocols pkgdatadir)
        find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
        target_sources(omaweb_ui PRIVATE src/engine/waylandsubsurface.cpp)
        target_link_libraries(omaweb_ui PRIVATE Qt6::WaylandClientPrivate PkgConfig::WAYLAND)
        function(wayland_protocol name xml)
            set(header "${CMAKE_CURRENT_BINARY_DIR}/${name}-client-protocol.h")
            set(code "${CMAKE_CURRENT_BINARY_DIR}/${name}-protocol.c")
            add_custom_command(OUTPUT "${header}" "${code}"
                COMMAND "${WAYLAND_SCANNER}" client-header "${xml}" "${header}"
                COMMAND "${WAYLAND_SCANNER}" private-code "${xml}" "${code}"
                DEPENDS "${xml}" VERBATIM)
            target_sources(omaweb_ui PRIVATE "${header}" "${code}")
        endfunction()
        wayland_protocol(linux-dmabuf "${protocols_dir}/unstable/linux-dmabuf/linux-dmabuf-unstable-v1.xml")
        wayland_protocol(linux-drm-syncobj "${protocols_dir}/staging/linux-drm-syncobj/linux-drm-syncobj-v1.xml")
        wayland_protocol(viewporter "${protocols_dir}/stable/viewporter/viewporter.xml")
    else()
        # Qt textures only; the probe finds no subsurface support.
        target_sources(omaweb_ui PRIVATE src/engine/waylandsubsurface_off.cpp)
    endif()
    if(Qt6_VERSION VERSION_GREATER_EQUAL 6.8)
        qt_policy(SET QTP0004 NEW)
    endif()
    qt_add_qml_module(omaweb_ui
        NO_PLUGIN
        OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Omaweb"
        URI Omaweb
        VERSION 1.0
        QML_FILES
            qml/BarCell.qml
            qml/BrowserBar.qml
            qml/BrowserWindow.qml
            qml/ButtonPair.qml
            qml/CodecStrip.qml
            qml/DialogButton.qml
            qml/DialogField.qml
            qml/DownloadRow.qml
            qml/EditField.qml
            qml/ErrorPage.qml
            qml/FileIcon.qml
            qml/FileRow.qml
            qml/GlyphButton.qml
            qml/Icon.qml
            qml/MenuRow.qml
            qml/Popups.qml
            qml/T.qml
    )
    qt_add_resources(omaweb_ui "icons" PREFIX "/" FILES data/lucide.svg)
    target_include_directories(omaweb_ui PRIVATE src src/engine "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_definitions(omaweb_ui PRIVATE
        OMAWEB_DATADIR="${CMAKE_INSTALL_FULL_DATADIR}/omaweb"
        OMAWEB_GST_PLUGIN_DIR="${CMAKE_INSTALL_FULL_LIBDIR}/gstreamer-1.0"
        OMAWEB_LIBDIR="${CMAKE_INSTALL_FULL_LIBDIR}")
    target_link_libraries(omaweb_ui PRIVATE omaweb_core Qt6::Gui Qt6::Quick Qt6::DBus Qt6::Svg PkgConfig::WPE)
    if(OMAWEB_DEVELOPER_BUILD)
        target_link_libraries(omaweb_ui PRIVATE PkgConfig::SOUP)
    endif()

    add_dependencies(omaweb omaweb_ui)
    install(TARGETS omaweb_ui LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/omaweb)
    install(TARGETS omaweb RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES data/rules.json data/rules.version data/README.md
        DESTINATION ${CMAKE_INSTALL_DATADIR}/omaweb)
    install(FILES data/org.orchardlinux.omaweb.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    # Omarchy's browser icon (Icon=omarchy-browser): every Omarchy icon set
    # draws its own over this one by name; this, upstream's Papercraft
    # drawing in the default theme's colours (Tokyo Night), shows where none has.
    install(FILES data/omarchy-browser.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
    install(FILES data/OMARCHY-LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omaweb)
endif()

if(OMAWEB_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
    foreach(name address pagehelpers siteprefs filtercache options residentpolicy runtime singleinstance rules storagequota)
        qt_add_executable(tst_${name} tests/tst_${name}.cpp)
        target_link_libraries(tst_${name} PRIVATE omaweb_core Qt6::Test)
        target_compile_definitions(tst_${name} PRIVATE OMAWEB_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME ${name} COMMAND tst_${name})
        set_tests_properties(${name} PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endforeach()
    if(OMAWEB_BUILD_APP)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            qt_add_executable(tst_display tests/tst_display.cpp)
            target_link_libraries(tst_display PRIVATE omaweb_ui omaweb_core Qt6::Test Qt6::Gui PkgConfig::WPE)
            add_test(NAME display COMMAND tst_display)
            set_tests_properties(display PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

            add_test(NAME daemon COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/tst_daemon.sh"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:omaweb>)
            set_tests_properties(daemon PROPERTIES TIMEOUT 30 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        endif()
        # The QML text field, driven with keys and taps (Qt Quick Test).
        find_package(Qt6 6.5 REQUIRED COMPONENTS QuickTest)
        qt_add_executable(tst_editfield tests/tst_editfield.cpp)
        target_link_libraries(tst_editfield PRIVATE Qt6::QuickTest Qt6::Quick)
        target_compile_definitions(tst_editfield PRIVATE QUICK_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/qml")
        add_test(NAME editfield COMMAND tst_editfield)
        set_tests_properties(editfield PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
endif()
