cmake_minimum_required(VERSION 3.25)
project(LazyPlayer VERSION 0.9.0 LANGUAGES C CXX)
if(APPLE)
  enable_language(OBJC)
  enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)
find_package(httplib CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(doctest CONFIG REQUIRED)
find_package(taglib CONFIG REQUIRED)
find_package(SQLiteCpp CONFIG REQUIRED)
find_package(unofficial-nayuki-qr-code-generator CONFIG REQUIRED)
find_package(efsw CONFIG REQUIRED)
find_package(FFMPEG REQUIRED)
find_path(EBUR128_INCLUDE_DIR ebur128.h REQUIRED)
find_library(EBUR128_LIBRARY ebur128 REQUIRED)
find_path(MDNS_INCLUDE_DIR mdns.h REQUIRED)
find_path(MINIAUDIO_INCLUDE_DIR miniaudio.h REQUIRED)
find_path(STB_INCLUDE_DIR stb_image.h REQUIRED)

# webview is not in vcpkg, so it is pinned to an exact commit (version 0.12.0).
include(FetchContent)
set(FETCHCONTENT_UPDATES_DISCONNECTED ON)  # pinned, so there is nothing to look for
set(WEBVIEW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_STATIC_LIBRARY OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_ENABLE_CHECKS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_ENABLE_PACKAGING OFF CACHE BOOL "" FORCE)
set(WEBVIEW_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_INSTALL_TARGETS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(webview
  GIT_REPOSITORY https://github.com/webview/webview
  GIT_TAG 3ab4b5d722438fc8a13e6ca830c5e2372d19a01d)
FetchContent_MakeAvailable(webview)

if(MSVC)
  add_compile_options(/W4 /utf-8 /permissive-)
  add_compile_definitions(NOMINMAX)
else()
  add_compile_options(-Wall -Wextra)
endif()

# --- Web interface: built with npm, then embedded in the executable ----------
find_program(NPM_EXECUTABLE NAMES npm.cmd npm REQUIRED)
set(WEB_DIR "${CMAKE_SOURCE_DIR}/web")
set(WEB_OUT "${CMAKE_BINARY_DIR}/web-dist")
set(WEB_CPP "${CMAKE_BINARY_DIR}/web_assets.cpp")
file(GLOB_RECURSE WEB_SOURCES CONFIGURE_DEPENDS "${WEB_DIR}/src/*" "${WEB_DIR}/public/*" "${CMAKE_SOURCE_DIR}/third_party/licenses/*"
     "${CMAKE_SOURCE_DIR}/docs/GUIDE*.md")

add_custom_command(
  OUTPUT "${CMAKE_BINARY_DIR}/npm.stamp"
  COMMAND "${NPM_EXECUTABLE}" ci --no-audit --no-fund
  COMMAND "${CMAKE_COMMAND}" -E touch "${CMAKE_BINARY_DIR}/npm.stamp"
  DEPENDS "${WEB_DIR}/package.json" "${WEB_DIR}/package-lock.json"
  WORKING_DIRECTORY "${WEB_DIR}" COMMENT "Installing web build tools" VERBATIM)
add_custom_command(
  OUTPUT "${WEB_CPP}"
  COMMAND "${NPM_EXECUTABLE}" run build -- --outDir "${WEB_OUT}" --emptyOutDir
  COMMAND "${CMAKE_COMMAND}" -DIN_DIR=${WEB_OUT} -DOUT_FILE=${WEB_CPP}
          -P "${CMAKE_SOURCE_DIR}/cmake/EmbedAssets.cmake"
  DEPENDS "${CMAKE_BINARY_DIR}/npm.stamp" ${WEB_SOURCES}
          "${WEB_DIR}/index.html" "${WEB_DIR}/vite.config.ts" "${WEB_DIR}/tsconfig.json"
          "${CMAKE_SOURCE_DIR}/third_party/dependencies.json"
          "${CMAKE_SOURCE_DIR}/LICENSE"
          "${CMAKE_SOURCE_DIR}/cmake/EmbedAssets.cmake"
  WORKING_DIRECTORY "${WEB_DIR}" COMMENT "Building web interface" VERBATIM)

# --- Libraries ----------------------------------------------------------------
# miniaudio must be compiled as Objective-C on Apple platforms.
add_library(miniaudio_impl STATIC src/audio/miniaudio_impl.c)
if(APPLE)
  set_source_files_properties(src/audio/miniaudio_impl.c PROPERTIES LANGUAGE OBJC)
  target_link_libraries(miniaudio_impl PUBLIC
    "-framework CoreFoundation" "-framework CoreAudio" "-framework AudioToolbox")
endif()
target_include_directories(miniaudio_impl SYSTEM PUBLIC "${MINIAUDIO_INCLUDE_DIR}")
target_link_libraries(miniaudio_impl PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
if(UNIX AND NOT APPLE)
  target_link_libraries(miniaudio_impl PUBLIC m)
endif()

add_library(lazy_audio STATIC src/audio/decoder.cpp src/audio/loudness.cpp src/audio/media.cpp src/audio/player.cpp src/audio/queue.cpp)
target_include_directories(lazy_audio PUBLIC src)
target_include_directories(lazy_audio SYSTEM PRIVATE ${FFMPEG_INCLUDE_DIRS} "${EBUR128_INCLUDE_DIR}")
target_link_libraries(lazy_audio PRIVATE miniaudio_impl ${FFMPEG_LIBRARIES} "${EBUR128_LIBRARY}")

add_library(lazy_core STATIC src/core/artwork.cpp src/core/files.cpp src/core/grouping.cpp src/core/guess.cpp
  src/core/health_apply.cpp src/core/health_plan.cpp src/core/library.cpp src/core/library_browse.cpp
  src/core/library_files.cpp src/core/library_lists.cpp src/core/library_loudness.cpp src/core/library_scan.cpp src/core/lyrics.cpp
  src/core/playlist_file.cpp src/core/tags.cpp src/core/text.cpp)
target_include_directories(lazy_core PUBLIC src)
target_include_directories(lazy_core SYSTEM PRIVATE "${STB_INCLUDE_DIR}")
target_link_libraries(lazy_core PUBLIC Threads::Threads PRIVATE TagLib::tag SQLiteCpp)

add_library(lazy_server STATIC src/server/access.cpp src/server/catalog.cpp src/server/converted.cpp
  src/server/discovery.cpp src/server/health_api.cpp src/server/http.cpp src/server/levelling.cpp src/server/library_api.cpp
  src/server/list_api.cpp src/server/listener.cpp src/server/network.cpp src/server/password.cpp
  src/server/player_api.cpp src/server/server.cpp
  src/server/sharing.cpp src/server/watcher.cpp "${WEB_CPP}")
target_link_libraries(lazy_server PUBLIC lazy_audio lazy_core
  PRIVATE httplib::httplib nlohmann_json::nlohmann_json
  $<IF:$<TARGET_EXISTS:efsw::efsw-static>,efsw::efsw-static,efsw::efsw>
  unofficial::nayuki-qr-code-generator::nayuki-qr-code-generator)
target_include_directories(lazy_server SYSTEM PRIVATE "${MDNS_INCLUDE_DIR}" ${FFMPEG_INCLUDE_DIRS})
if(WIN32)
  target_link_libraries(lazy_server PRIVATE ws2_32 iphlpapi)
endif()

set(APP_SOURCES src/app/main.cpp src/app/awake.cpp src/app/scan_command.cpp src/app/session.cpp
  src/desktop/startup.cpp src/desktop/window.cpp)
if(WIN32)
  list(APPEND APP_SOURCES src/desktop/system_windows.cpp)
elseif(APPLE)
  list(APPEND APP_SOURCES src/desktop/media_keys_mac.mm)
  set_source_files_properties(src/desktop/media_keys_mac.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
else()
  list(APPEND APP_SOURCES src/desktop/media_keys_linux.cpp)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(GIO REQUIRED IMPORTED_TARGET gio-2.0)  # GTK already needs it
endif()
add_library(lazy_app OBJECT ${APP_SOURCES})
target_compile_definitions(lazy_app PRIVATE LAZY_VERSION="${PROJECT_VERSION}")
target_link_libraries(lazy_app PUBLIC lazy_core lazy_server webview::core nlohmann_json::nlohmann_json)

add_executable(lazyplayer)
target_link_libraries(lazyplayer PRIVATE lazy_app)
if(WIN32)
  # "Lazy Player.exe" is for the Start menu. It is the same program as lazyplayer.exe, but
  # Windows does not open a console window for it.
  add_executable(lazyplayer_window WIN32)
  set_target_properties(lazyplayer_window PROPERTIES OUTPUT_NAME "Lazy Player")
  target_link_options(lazyplayer_window PRIVATE /ENTRY:wmainCRTStartup)
  target_link_libraries(lazyplayer_window PRIVATE lazy_app)
  target_link_libraries(lazy_app PUBLIC advapi32 comctl32 shell32 runtimeobject)
  set_source_files_properties(src/desktop/resources/app.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/src/desktop/resources/icon.ico")
  foreach(app lazyplayer lazyplayer_window)
    target_sources(${app} PRIVATE src/desktop/resources/app.rc)
    target_compile_definitions(${app} PRIVATE LAZY_VERSION="${PROJECT_VERSION}"
      LAZY_VERSION_NUMBERS=${PROJECT_VERSION_MAJOR},${PROJECT_VERSION_MINOR},${PROJECT_VERSION_PATCH},0)
  endforeach()
elseif(APPLE)
  target_link_libraries(lazy_app PUBLIC "-framework IOKit" "-framework CoreFoundation"
    "-framework AppKit" "-framework MediaPlayer")
else()
  target_link_libraries(lazy_app PUBLIC PkgConfig::GIO)
endif()

# --- Tests ----------------------------------------------------------------------
enable_testing()
add_executable(lazy_tests tests/main.cpp tests/health_test.cpp tests/library_test.cpp tests/organise_test.cpp
  tests/player_test.cpp tests/queue_test.cpp tests/server_test.cpp tests/startup_test.cpp src/app/session.cpp src/desktop/startup.cpp)
target_compile_definitions(lazy_tests PRIVATE TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data")
target_link_libraries(lazy_tests PRIVATE lazy_core lazy_server miniaudio_impl SQLiteCpp TagLib::tag doctest::doctest httplib::httplib
  nlohmann_json::nlohmann_json)
# Separate processes, so "ctest -j" can run them at the same time.
# Changes what this computer starts at sign-in, so it only runs when LAZY_TEST_STARTUP is set, as on GitHub.
add_test(NAME startup COMMAND lazy_tests --source-file=*startup_test.cpp)
add_test(NAME health COMMAND lazy_tests --source-file=*health_test.cpp)
add_test(NAME library COMMAND lazy_tests --source-file=*library_test.cpp)
add_test(NAME organise COMMAND lazy_tests --source-file=*organise_test.cpp)
add_test(NAME player COMMAND lazy_tests --source-file=*player_test.cpp)
add_test(NAME queue COMMAND lazy_tests --source-file=*queue_test.cpp)
if(UNIX AND NOT APPLE)
  target_sources(lazy_tests PRIVATE tests/media_keys_test.cpp src/desktop/media_keys_linux.cpp)
  target_link_libraries(lazy_tests PRIVATE PkgConfig::GIO)
  add_test(NAME media_keys COMMAND lazy_tests --source-file=*media_keys_test.cpp)
endif()
# The server tests mostly wait, so they are split by name. Every test is in exactly one part.
set(NETWORK_TESTS "*shar*,*device*,*hear*,*copies*,*copy*")
add_test(NAME server COMMAND lazy_tests --source-file=*server_test.cpp "--test-case-exclude=${NETWORK_TESTS},*noticed*")
add_test(NAME watching COMMAND lazy_tests --source-file=*server_test.cpp "--test-case=*noticed*")
add_test(NAME sharing COMMAND lazy_tests --source-file=*server_test.cpp "--test-case=${NETWORK_TESTS}")

include(cmake/Package.cmake)
