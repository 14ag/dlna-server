cmake_minimum_required(VERSION 3.20)

# identity values come from the identity env file only
file(STRINGS "${CMAKE_SOURCE_DIR}/identity.env" DLNA_IDENTITY_LINES REGEX "^[A-Z_]+=")
foreach(DLNA_IDENTITY_LINE IN LISTS DLNA_IDENTITY_LINES)
    string(REGEX MATCH "^([A-Z_]+)=(.*)$" DLNA_IDENTITY_UNUSED "${DLNA_IDENTITY_LINE}")
    set(${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
endforeach()
if(NOT DLNA_APP_ID OR NOT DLNA_REVERSE_DNS_PREFIX OR NOT DLNA_PRODUCT_NAME)
    message(FATAL_ERROR "identity.env is missing a required key")
endif()
string(CONCAT DLNA_GTK_APP_ID "${DLNA_REVERSE_DNS_PREFIX}" "." "${DLNA_APP_ID}")
# macos bundle ids allow hyphens but not underscores
string(REPLACE "_" "-" DLNA_BUNDLE_ID "${DLNA_GTK_APP_ID}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/identity.env")

# version comes from the build scripts through the version script
# a direct cmake run without it gets a development placeholder
if(NOT DLNA_VERSION)
    set(DLNA_VERSION "0.0.00000")
endif()

project(dlna-server VERSION ${DLNA_VERSION})

string(TIMESTAMP DLNA_RELEASE_DATE "%Y-%m-%d" UTC)

# split the version for the windows resource compiler
# each field must fit in 16 bits and must not start with a zero
set(DLNA_RC_B "${PROJECT_VERSION_MINOR}")
string(REGEX MATCH "^([0-9]*)([0-9])$" DLNA_RC_MATCHED "${PROJECT_VERSION_PATCH}")
set(DLNA_RC_C "${CMAKE_MATCH_1}")
set(DLNA_RC_D "${CMAKE_MATCH_2}")
if("${DLNA_RC_C}" STREQUAL "")
    set(DLNA_RC_C "0")
endif()
foreach(part DLNA_RC_B DLNA_RC_C)
    string(REGEX REPLACE "^0+([0-9])" "\\1" ${part} "${${part}}")
endforeach()

configure_file(${CMAKE_SOURCE_DIR}/src/version.h.in ${CMAKE_BINARY_DIR}/generated/version.h @ONLY)
configure_file(${CMAKE_SOURCE_DIR}/src/app_identity.h.in ${CMAKE_BINARY_DIR}/generated/app_identity.h @ONLY)
file(READ "${CMAKE_SOURCE_DIR}/web_content.html" WEB_CONTENT_TEMPLATE)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/web_content.html")
string(LENGTH "${WEB_CONTENT_TEMPLATE}" WEB_CONTENT_LENGTH)
set(WEB_CONTENT_OFFSET 0)
set(WEB_CONTENT_TEMPLATE_CHUNKS "")
while(WEB_CONTENT_OFFSET LESS WEB_CONTENT_LENGTH)
    math(EXPR WEB_CONTENT_REMAINING "${WEB_CONTENT_LENGTH} - ${WEB_CONTENT_OFFSET}")
    if(WEB_CONTENT_REMAINING GREATER 8000)
        set(WEB_CONTENT_CHUNK_LENGTH 8000)
    else()
        set(WEB_CONTENT_CHUNK_LENGTH ${WEB_CONTENT_REMAINING})
    endif()
    string(SUBSTRING "${WEB_CONTENT_TEMPLATE}" ${WEB_CONTENT_OFFSET} ${WEB_CONTENT_CHUNK_LENGTH} WEB_CONTENT_CHUNK)
    string(APPEND WEB_CONTENT_TEMPLATE_CHUNKS "R\"DLNAWEB(${WEB_CONTENT_CHUNK})DLNAWEB\",\n")
    math(EXPR WEB_CONTENT_OFFSET "${WEB_CONTENT_OFFSET} + ${WEB_CONTENT_CHUNK_LENGTH}")
endwhile()
configure_file(${CMAKE_SOURCE_DIR}/src/web_content_template.h.in
    ${CMAKE_BINARY_DIR}/generated/web_content_template.h @ONLY)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

function(dlna_enable_warnings target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /W4 /permissive-)
    else()
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

find_package(CURL REQUIRED)

function(dlna_link_required_curl target_name)
    target_link_libraries(${target_name} PRIVATE CURL::libcurl)
    target_compile_definitions(${target_name} PRIVATE DLNA_HAS_LIBCURL=1)
endfunction()

if(WIN32)
set(SOURCES
         src/access_keys.cpp
         src/tray_notify.cpp
         src/access_key_hook.cpp
          src/mainwindow.cpp
          src/cli_print_hooks_win.cpp
          src/settingsdlg.cpp
         src/logdlg.cpp
         src/help_dialog.cpp
         src/ui_font.cpp
         src/dark_frame.cpp
          src/server.cpp
          src/server_common.cpp
           src/netutils.cpp
         src/netutils_common.cpp
         src/httpserver.cpp
         src/http_common.cpp
         src/contentdirectory.cpp
         src/web_content.cpp
         src/upnp_eventing.cpp
         src/ssdp.cpp
         src/ssdp_common.cpp
         src/dlna_utils.cpp
         src/network_sources.cpp
         src/source_watcher.cpp
         src/media_database.cpp
         src/media_scan_common.cpp
         src/bounded_thread_pool.cpp
         src/playlist_scan_concurrency.cpp
         src/media_sources_common.cpp
         src/scan_cancellation.cpp
         src/fs_backend_win32.cpp
         src/settings_restart.cpp
         src/modal_focus.cpp
         src/config.cpp
         src/ipwhitelist.cpp
          src/firewall_access_win.cpp
          src/source_drop_target.cpp
           src/log.cpp
           src/netchange_watch_win.cpp
           src/dirwatch_win.cpp
       )

set(HEADERS
         src/access_keys.h
         src/tray_notify.h
          src/cli_flags.h
          src/cli_print_hooks_win.h
          src/settings_help.h
         src/mainwindow.h
         src/settingsdlg.h
         src/logdlg.h
         src/help_dialog.h
         src/server.h
         src/netutils.h
         src/netutils_internal.h
         src/network_interface_policy.h
         src/httpserver.h
         src/transmitfile_chunking.h
         src/http_common.h
         src/contentdirectory.h
         src/web_content.h
         src/search_cache_budget.h
         src/upnp_eventing.h
         src/ssdp.h
         src/ssdp_common.h
         src/dlna_utils.h
         src/network_sources.h
         src/source_watcher.h
         src/media_database.h
         src/media_scan_common.h
         src/task_group.h
         src/bounded_thread_pool.h
         src/playlist_scan_concurrency.h
         src/fs_backend.h
         src/settings_restart.h
         src/source_list_focus.h
         src/hover_focus_state.h
          src/scan_cancellation.h
          src/input_gate.h
          src/modal_focus.h
          src/modal_stack.h
          src/thread_guard.h
          src/health_check_policy.h
          src/geometry_dump_policy.h
         src/config.h
         src/ipwhitelist.h
          src/firewall_access.h
          src/source_drop_target.h
          src/source_drop_policy.h
          src/media_source_file_types.h
            src/startup_mode.h
             src/server_close_policy.h
             src/close_pending_state.h
             src/function_key_action.h
            src/ui_font.h
            src/dark_frame.h
             src/log.h
              src/network_change_debounce.h
              src/netchange_watch.h
              src/dirwatch.h
            src/copydata_validation.h
            src/browse_page_cap.h
            src/access_key_hook.h
            src/win_geometry_dump.h
            src/server_ui_state.h
            src/network_mode.h
           src/subtitle_match.h
           src/share_prompt_policy.h
            src/media_sources.h
           resources/resource.h
     )

    add_library(dlna_core STATIC ${SOURCES} ${HEADERS})
    set_property(TARGET dlna_core PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    dlna_enable_warnings(dlna_core)
    target_link_libraries(dlna_core PUBLIC CURL::libcurl)
    target_compile_definitions(dlna_core PRIVATE DLNA_HAS_LIBCURL=1)
target_link_libraries(dlna_core PUBLIC
         ws2_32 shell32 ole32 oleaut32 uuid comctl32 shlwapi dwmapi rpcrt4 iphlpapi)
    target_compile_definitions(dlna_core PUBLIC UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00 WIN32_LEAN_AND_MEAN)
    target_include_directories(dlna_core PUBLIC src ${CMAKE_BINARY_DIR}/generated)

    add_executable(dlna-server WIN32 src/main.cpp resources/app.rc)
    target_link_libraries(dlna-server PRIVATE dlna_core)
    set_target_properties(dlna-server PROPERTIES OUTPUT_NAME "dlna-server")
    set_property(TARGET dlna-server PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

    install(TARGETS dlna-server RUNTIME DESTINATION .)
else()
    include(GNUInstallDirs)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    option(DLNA_ENABLE_GTK4_GUI "Build the native GTK4 Linux GUI" ON)
    option(DLNA_FLATPAK_BUILD "Use the flatpak specific GApplication id" OFF)

add_library(dlna_core STATIC
         src/access_keys.cpp
         src/tray_notify.cpp
          src/posix_server.cpp
          src/server_common.cpp
          src/posix_ssdp.cpp
         src/ssdp_common.cpp
         src/posix_httpserver.cpp
         src/http_common.cpp
         src/media_sources_common.cpp
         src/scan_cancellation.cpp
         src/fs_backend_posix.cpp
          src/posix_netutils.cpp
         src/netutils_common.cpp
         src/posix_config.cpp
         src/posix_log.cpp
         src/ipwhitelist.cpp
         src/contentdirectory.cpp
         src/web_content.cpp
         src/upnp_eventing.cpp
         src/dlna_utils.cpp
         src/network_sources.cpp
         src/source_watcher.cpp
         src/media_database.cpp
         src/media_scan_common.cpp
         src/bounded_thread_pool.cpp
         src/playlist_scan_concurrency.cpp
         src/settings_restart.cpp
         src/posix_single_instance.cpp
         src/posix_daemonize.cpp
          src/netchange_watch_posix.cpp
          src/dirwatch_posix.cpp
          src/cli_print_hooks_posix.cpp
      )
    dlna_enable_warnings(dlna_core)
    dlna_link_required_curl(dlna_core)
    target_include_directories(dlna_core PUBLIC src ${CMAKE_BINARY_DIR}/generated)
    target_compile_definitions(dlna_core PUBLIC DLNA_POSIX=1 DLNA_RESOURCE_DIR="${CMAKE_SOURCE_DIR}/resources")
    if(APPLE)
        target_compile_definitions(dlna_core PUBLIC DLNA_PLATFORM_NAME=\"macOS\")
    else()
        target_compile_definitions(dlna_core PUBLIC DLNA_PLATFORM_NAME=\"Linux\")
    endif()
    find_package(Threads REQUIRED)
    target_link_libraries(dlna_core PUBLIC Threads::Threads)

    add_executable(dlna-server src/posix_main.cpp)
    target_link_libraries(dlna-server PRIVATE dlna_core)

    install(TARGETS dlna-server RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

    if(DLNA_ENABLE_GTK4_GUI)
        configure_file(packaging/linux/dlna-server-gui "${CMAKE_BINARY_DIR}/dlna-server-gui" @ONLY NEWLINE_STYLE UNIX)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4)
        pkg_check_modules(X11 REQUIRED IMPORTED_TARGET x11)

        add_custom_command(
            OUTPUT "${CMAKE_SOURCE_DIR}/resources/gtk/styles1.css"
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/tools/gen_gtk_style.py"
            DEPENDS "${CMAKE_SOURCE_DIR}/src/ui_tokens.h" "${CMAKE_SOURCE_DIR}/tools/gen_gtk_style.py"
            COMMENT "Generating GTK4 stylesheet from ui_tokens.h"
        )
        add_custom_target(dlna_gtk_style ALL DEPENDS "${CMAKE_SOURCE_DIR}/resources/gtk/styles1.css")

        add_executable(dlna-server-gui-gtk4 src/gtk4_gui_main.cpp src/posix_tray.cpp)
        add_dependencies(dlna-server-gui-gtk4 dlna_gtk_style)
        set_target_properties(dlna-server-gui-gtk4 PROPERTIES OUTPUT_NAME dlna-server-gui-bin)
        dlna_enable_warnings(dlna-server-gui-gtk4)
        target_compile_definitions(dlna-server-gui-gtk4 PRIVATE DLNA_POSIX_GUI=1)
        if(DLNA_FLATPAK_BUILD)
            target_compile_definitions(dlna-server-gui-gtk4 PRIVATE DLNA_FLATPAK_BUILD=1)
        endif()
        target_link_libraries(dlna-server-gui-gtk4 PRIVATE dlna_core PkgConfig::GTK4 PkgConfig::X11 Threads::Threads)
        install(TARGETS dlna-server-gui-gtk4 RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
        install(PROGRAMS "${CMAKE_BINARY_DIR}/dlna-server-gui" DESTINATION ${CMAKE_INSTALL_BINDIR})
        install(FILES "${CMAKE_SOURCE_DIR}/resources/gtk/styles1.css" DESTINATION ${CMAKE_INSTALL_DATADIR}/dlna-server/gtk)
        install(FILES "${CMAKE_SOURCE_DIR}/resources/gtk/styles0.css" DESTINATION ${CMAKE_INSTALL_DATADIR}/dlna-server/gtk)
        install(FILES
            "${CMAKE_SOURCE_DIR}/resources/gtk/styles2.css"
            "${CMAKE_SOURCE_DIR}/resources/gtk/styles3.css"
            "${CMAKE_SOURCE_DIR}/resources/gtk/styles4.css"
            DESTINATION ${CMAKE_INSTALL_DATADIR}/dlna-server/gtk)
        install(FILES
            "${CMAKE_SOURCE_DIR}/resources/gtk/penpot-minimize.svg"
            "${CMAKE_SOURCE_DIR}/resources/gtk/penpot-maximize.svg"
            "${CMAKE_SOURCE_DIR}/resources/gtk/penpot-close.svg"
            "${CMAKE_SOURCE_DIR}/resources/gtk/penpot-warning.svg"
            DESTINATION ${CMAKE_INSTALL_DATADIR}/dlna-server/gtk)
        # Selawik (OFL, metric-compatible with Segoe UI) backs the Linux GUI
        # font stacks. /usr/share/fonts is picked up by fontconfig with no
        # cache-refresh hook needed.
        install(FILES
            "${CMAKE_SOURCE_DIR}/resources/fonts/selawk.ttf"
            "${CMAKE_SOURCE_DIR}/resources/fonts/selawkb.ttf"
            "${CMAKE_SOURCE_DIR}/resources/fonts/selawkl.ttf"
            "${CMAKE_SOURCE_DIR}/resources/fonts/selawksb.ttf"
            "${CMAKE_SOURCE_DIR}/resources/fonts/selawksl.ttf"
            DESTINATION ${CMAKE_INSTALL_DATADIR}/fonts/truetype/dlna-server)
        install(FILES
            "${CMAKE_SOURCE_DIR}/resources/fonts/SIL Open Font License.txt"
            DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/dlna-server)
    endif()

    # man pages and completions are not used inside flatpak or the mac bundle
    if(NOT APPLE AND NOT DLNA_FLATPAK_BUILD)
        set(DLNA_ZSH_COMPLETION_DIR "${CMAKE_INSTALL_DATADIR}/zsh/vendor-completions" CACHE STRING "zsh completion install directory")
        set(DLNA_DOC_DIR "${CMAKE_BINARY_DIR}/cli-docs")
        set(DLNA_CLI_DOC_FILES)
        foreach(DLNA_DOC_PROG "${DLNA_PRODUCT_NAME}" "${DLNA_PRODUCT_NAME}-gui")
            list(APPEND DLNA_CLI_DOC_FILES
                "${DLNA_DOC_DIR}/man/${DLNA_DOC_PROG}.1.gz"
                "${DLNA_DOC_DIR}/completions/bash/${DLNA_DOC_PROG}"
                "${DLNA_DOC_DIR}/completions/zsh/_${DLNA_DOC_PROG}"
                "${DLNA_DOC_DIR}/completions/fish/${DLNA_DOC_PROG}.fish")
        endforeach()
        add_custom_command(
            OUTPUT ${DLNA_CLI_DOC_FILES}
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/tools/gen_cli_docs.py"
                    --header "${CMAKE_SOURCE_DIR}/src/cli_flags.h"
                    --product "${DLNA_PRODUCT_NAME}"
                    --version "${PROJECT_VERSION}"
                    --date "${DLNA_RELEASE_DATE}"
                    --out "${DLNA_DOC_DIR}"
            DEPENDS "${CMAKE_SOURCE_DIR}/src/cli_flags.h" "${CMAKE_SOURCE_DIR}/tools/gen_cli_docs.py"
            COMMENT "Generating man pages and shell completions from cli_flags.h")
        add_custom_target(dlna_cli_docs ALL DEPENDS ${DLNA_CLI_DOC_FILES})
        install(FILES "${DLNA_DOC_DIR}/man/${DLNA_PRODUCT_NAME}.1.gz" DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)
        install(FILES "${DLNA_DOC_DIR}/completions/bash/${DLNA_PRODUCT_NAME}" DESTINATION ${CMAKE_INSTALL_DATADIR}/bash-completion/completions)
        install(FILES "${DLNA_DOC_DIR}/completions/zsh/_${DLNA_PRODUCT_NAME}" DESTINATION ${DLNA_ZSH_COMPLETION_DIR})
        install(FILES "${DLNA_DOC_DIR}/completions/fish/${DLNA_PRODUCT_NAME}.fish" DESTINATION ${CMAKE_INSTALL_DATADIR}/fish/vendor_completions.d)
        if(DLNA_ENABLE_GTK4_GUI)
            install(FILES "${DLNA_DOC_DIR}/man/${DLNA_PRODUCT_NAME}-gui.1.gz" DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)
            install(FILES "${DLNA_DOC_DIR}/completions/bash/${DLNA_PRODUCT_NAME}-gui" DESTINATION ${CMAKE_INSTALL_DATADIR}/bash-completion/completions)
            install(FILES "${DLNA_DOC_DIR}/completions/zsh/_${DLNA_PRODUCT_NAME}-gui" DESTINATION ${DLNA_ZSH_COMPLETION_DIR})
            install(FILES "${DLNA_DOC_DIR}/completions/fish/${DLNA_PRODUCT_NAME}-gui.fish" DESTINATION ${CMAKE_INSTALL_DATADIR}/fish/vendor_completions.d)
        endif()
    endif()

    if(APPLE)
        if(DLNA_ENABLE_GTK4_GUI)
            set(DLNA_APP_BUNDLE "${CMAKE_BINARY_DIR}/DLNA Server.app")
            configure_file(packaging/macos/Info.plist.in "${CMAKE_BINARY_DIR}/Info.plist" @ONLY)
            add_custom_target(DLNAServerApp ALL
                COMMAND ${CMAKE_COMMAND} -E make_directory
                        "${DLNA_APP_BUNDLE}/Contents/MacOS"
                        "${DLNA_APP_BUNDLE}/Contents/Resources"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "$<TARGET_FILE:dlna-server>"
                        "${DLNA_APP_BUNDLE}/Contents/MacOS/dlna-server"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${CMAKE_SOURCE_DIR}/packaging/macos/dlna-server-gui"
                        "${DLNA_APP_BUNDLE}/Contents/MacOS/dlna-server-gui"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "$<TARGET_FILE:dlna-server-gui-gtk4>"
                        "${DLNA_APP_BUNDLE}/Contents/MacOS/dlna-server-gui-bin"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${CMAKE_SOURCE_DIR}/resources/app.ico"
                        "${DLNA_APP_BUNDLE}/Contents/Resources/app.ico"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${CMAKE_SOURCE_DIR}/resources/server_icon_16.png"
                        "${DLNA_APP_BUNDLE}/Contents/Resources/server_icon_16.png"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${CMAKE_SOURCE_DIR}/resources/server_icon_48.png"
                        "${DLNA_APP_BUNDLE}/Contents/Resources/server_icon_48.png"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${CMAKE_SOURCE_DIR}/resources/server_icon_120.png"
                        "${DLNA_APP_BUNDLE}/Contents/Resources/server_icon_120.png"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${CMAKE_SOURCE_DIR}/resources/server_icon_256.png"
                        "${DLNA_APP_BUNDLE}/Contents/Resources/server_icon_256.png"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${CMAKE_BINARY_DIR}/Info.plist"
                        "${DLNA_APP_BUNDLE}/Contents/Info.plist"
                COMMAND chmod +x
                        "${DLNA_APP_BUNDLE}/Contents/MacOS/dlna-server"
                        "${DLNA_APP_BUNDLE}/Contents/MacOS/dlna-server-gui"
                        "${DLNA_APP_BUNDLE}/Contents/MacOS/dlna-server-gui-bin"
                DEPENDS dlna-server dlna-server-gui-gtk4
                COMMENT "Assembling DLNA Server.app"
            )
            install(DIRECTORY "${DLNA_APP_BUNDLE}" DESTINATION . USE_SOURCE_PERMISSIONS)
        endif()
    else()
        if(DLNA_ENABLE_GTK4_GUI)
            configure_file(packaging/linux/install_desktop.cmake.in "${CMAKE_BINARY_DIR}/install_linux_desktop.cmake" @ONLY)
            configure_file(packaging/linux/metainfo.xml.in "${CMAKE_BINARY_DIR}/${DLNA_GTK_APP_ID}.metainfo.xml" @ONLY)
            # Install SVG into hicolor scalable tree for desktop-env icon lookup
            install(FILES resources/${DLNA_APP_ID}.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps RENAME ${DLNA_GTK_APP_ID}.svg)
            # Install PNG icons into hicolor fixed-size directories so DEs
            # find the icon by the internal ID requested by WSLg.
            install(FILES resources/server_icon_16.png   DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/16x16/apps   RENAME ${DLNA_GTK_APP_ID}.png)
            install(FILES resources/server_icon_48.png   DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/48x48/apps   RENAME ${DLNA_GTK_APP_ID}.png)
            install(FILES resources/server_icon_120.png  DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/128x128/apps RENAME ${DLNA_GTK_APP_ID}.png)
            install(FILES resources/server_icon_256.png  DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps RENAME ${DLNA_GTK_APP_ID}.png)
            # WSLg checks pixmaps before its fixed hicolor icon directories.
            install(FILES resources/server_icon_120.png DESTINATION ${CMAKE_INSTALL_DATADIR}/pixmaps RENAME ${DLNA_GTK_APP_ID}.png)
            # Also keep a copy in the app-specific data dir for runtime loading
            install(FILES
                resources/server_icon_16.png
                resources/server_icon_48.png
                resources/server_icon_120.png
                resources/server_icon_256.png
                DESTINATION ${CMAKE_INSTALL_DATADIR}/dlna-server/icons)
            if(NOT DLNA_FLATPAK_BUILD)
                install(FILES "${CMAKE_BINARY_DIR}/${DLNA_GTK_APP_ID}.metainfo.xml" DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
            endif()
            install(SCRIPT "${CMAKE_BINARY_DIR}/install_linux_desktop.cmake")
        endif()
    endif()
endif()

if(UNIX AND NOT APPLE)
    set(CPACK_GENERATOR "DEB")
    set(CPACK_PACKAGE_NAME "${DLNA_PRODUCT_NAME}")
    set(CPACK_PACKAGE_VENDOR "dlna-server contributors")
    set(CPACK_PACKAGE_CONTACT "https://github.com/14ag/dlna-server/issues")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "DLNA media server")
    set(CPACK_PACKAGE_DESCRIPTION "DLNA Server shares local video, audio, and image files with DLNA and UPnP clients on the local network.")
    set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
    set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
    set(CPACK_DEBIAN_PACKAGE_MAINTAINER "dlna-server contributors")
    set(CPACK_DEBIAN_PACKAGE_SECTION "net")
    set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "https://github.com/14ag/dlna-server")
    set(CPACK_DEBIAN_PACKAGE_DEPENDS "libcurl4")
    set(CPACK_DEBIAN_PACKAGE_REPLACES "${DLNA_APP_ID}")
    set(CPACK_DEBIAN_PACKAGE_CONFLICTS "${DLNA_APP_ID}")
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
    if(DLNA_ENABLE_GTK4_GUI)
        configure_file(packaging/linux/postinst.in "${CMAKE_BINARY_DIR}/postinst" @ONLY NEWLINE_STYLE UNIX)
        file(CHMOD "${CMAKE_BINARY_DIR}/postinst" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
        set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA "${CMAKE_BINARY_DIR}/postinst")
    endif()
    include(CPack)
endif()
