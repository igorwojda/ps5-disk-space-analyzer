cmake_minimum_required(VERSION 3.16)

project(disk-space-analyzer VERSION 1.7.0 LANGUAGES C CXX)
# The version above is the last release; only the Release workflow changes it. A
# release build (-DAPP_RELEASE=ON, make RELEASE=1) reports it as is; every other
# build reports the next patch, -local (-dev on CI, where CI is set) and its
# build id: 1.6.2-local+3f9c2a1 (scripts/build_id.py). -DAPP_VERSION=... reports another version, e.g. to try
# the update on an older one.
option(APP_RELEASE "A release build: the version without -dev/-local+<build id>" OFF)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Threads REQUIRED)

# ---- web UI files compiled into the payload
# url path | MIME type | source
set(WEB_ASSETS
  "/index.html|text/html|web/index.html"
  "/app.css|text/css|web/app.css"
  "/app.js|application/javascript|web/app.js"
  "/i18n.js|application/javascript|web/i18n.js"
  "/server_text.js|application/javascript|web/server_text.js"
  "/update.js|application/javascript|web/update.js"
  "/dialog.js|application/javascript|web/dialog.js"
  "/toast.js|application/javascript|web/toast.js"
  "/support_qr.js|application/javascript|web/support_qr.js"
  "/report.html|text/html|web/report.html"
  "/icon0.png|image/png|assets/icon.png"
  "/manifest.webmanifest|application/manifest+json|web/manifest.webmanifest"
  "/fonts/Lato-Regular.ttf|font/ttf|assets/fonts/LatoLatin-Regular.ttf"
  "/fonts/Lato-Bold.ttf|font/ttf|assets/fonts/LatoLatin-Bold.ttf"
  # Scripts the PS5 has no font for: Hindi and Bengali.
  "/fonts/NotoSansDevanagari-Regular.ttf|font/ttf|assets/fonts/NotoSansDevanagari-Regular.ttf"
  "/fonts/NotoSansDevanagari-Bold.ttf|font/ttf|assets/fonts/NotoSansDevanagari-Bold.ttf"
  "/fonts/NotoSansBengali-Regular.ttf|font/ttf|assets/fonts/NotoSansBengali-Regular.ttf"
  "/fonts/NotoSansBengali-Bold.ttf|font/ttf|assets/fonts/NotoSansBengali-Bold.ttf"
)
# One file per language but English (web/i18n.js), served as /i18n/<code>.json.
file(GLOB LANG_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS web/i18n/*.json)
list(SORT LANG_FILES)
foreach(f ${LANG_FILES})
  get_filename_component(code ${f} NAME)
  list(APPEND WEB_ASSETS "/i18n/${code}|application/json|${f}")
endforeach()

set(GEN ${CMAKE_CURRENT_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${GEN})
set(ASSET_SOURCES)
set(ASSET_DECLS "")
set(ASSET_ROWS "")
set(i 0)
foreach(entry ${WEB_ASSETS})
  string(REPLACE "|" ";" parts "${entry}")
  list(GET parts 0 url)
  list(GET parts 1 mime)
  list(GET parts 2 src)
  set(sym asset_${i})
  set(out ${GEN}/${sym}.c)
  add_custom_command(OUTPUT ${out}
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/${src} -DOUT=${out} -DSYM=${sym}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${src} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
    COMMENT "Embedding ${src}")
  list(APPEND ASSET_SOURCES ${out})
  string(APPEND ASSET_DECLS "extern const unsigned char ${sym}[];\nextern const size_t ${sym}_len;\n")
  string(APPEND ASSET_ROWS "  {\"${url}\", \"${mime}\", ${sym}, ${sym}_len},\n")
  math(EXPR i "${i} + 1")
endforeach()
# The table is filled in before main() and never written again: every request thread
# reads it without a lock.
file(WRITE ${GEN}/web_assets_table.cpp.in
  "#include <cstring>\n#include \"web_assets.h\"\n"
  "extern \"C\" {\n${ASSET_DECLS}}\n"
  "static const Asset g_assets[] = {\n${ASSET_ROWS}};\n"
  "const Asset* FindAsset(const char* path) {\n"
  "  for (const Asset& a : g_assets)\n"
  "    if (!std::strcmp(a.path, path)) return &a;\n"
  "  return nullptr;\n"
  "}\n"
  "const Asset* AssetAt(size_t i) {\n"
  "  return i < sizeof g_assets / sizeof g_assets[0] ? &g_assets[i] : nullptr;\n"
  "}\n")
configure_file(${GEN}/web_assets_table.cpp.in ${GEN}/web_assets_table.cpp COPYONLY)

# ---- the payload
add_executable(disk-space-analyzer
  src/main.cpp
  src/api.cpp
  src/app_identity.cpp
  src/browser_layout.cpp
  src/cleanup.cpp
  src/game_dump/disk_image.cpp
  src/game_dump/game_dump.cpp
  src/game_dump/param.cpp
  src/game_dump/pkg_file.cpp
  src/game_names.cpp
  src/games.cpp
  src/http.cpp
  src/https.cpp
  src/launcher.cpp
  src/password.cpp
  src/platform.cpp
  src/report.cpp
  src/settings.cpp
  src/system.cpp
  src/tree.cpp
  src/uninstall.cpp
  src/update/json.cpp
  src/update/payload_manager.cpp
  src/update/release_notes.cpp
  src/update/update.cpp
  src/update/version.cpp
  src/build_info.cpp
  ${GEN}/web_assets_table.cpp
  ${ASSET_SOURCES}
)
target_include_directories(disk-space-analyzer PRIVATE src)
# The build id changes with every edit: it goes into a header that only
# src/build_info.cpp includes, rewritten only when it changes, so an edit
# recompiles that one file and not the whole payload.
set(BUILD_INFO_H ${GEN}/build_info_values.h)
set(BUILD_INFO_ARGS --header ${BUILD_INFO_H})
if(APP_RELEASE)
  list(APPEND BUILD_INFO_ARGS --release)
endif()
if(APP_VERSION)
  list(APPEND BUILD_INFO_ARGS --override ${APP_VERSION})
endif()
add_custom_target(build_info
  COMMAND python3 -I ${CMAKE_CURRENT_SOURCE_DIR}/scripts/build_id.py ${BUILD_INFO_ARGS}
  BYPRODUCTS ${BUILD_INFO_H}
  COMMENT "Version and build id")
add_dependencies(disk-space-analyzer build_info)
set_source_files_properties(src/build_info.cpp PROPERTIES OBJECT_DEPENDS ${BUILD_INFO_H})
target_include_directories(disk-space-analyzer PRIVATE ${GEN})
target_compile_options(disk-space-analyzer PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(disk-space-analyzer PRIVATE Threads::Threads)

if(PS5)
  # ---- browser full screen: vendor/browser-fullscreen (upstream copy, see
  # vendor/README.md), copied and patched for running inside this payload
  # (patches/browser-fullscreen-embed.patch).
  set(FS_SRC ${CMAKE_CURRENT_SOURCE_DIR}/vendor/browser-fullscreen/src)
  set(FS_PATCH ${CMAKE_CURRENT_SOURCE_DIR}/patches/browser-fullscreen-embed.patch)
  set(FS_OUT ${CMAKE_CURRENT_BINARY_DIR}/browser-fullscreen)
  if(NOT EXISTS ${FS_SRC}/main.c)
    message(FATAL_ERROR "vendor/browser-fullscreen/src/main.c is missing: see vendor/README.md")
  endif()
  file(GLOB FS_FILES ${FS_SRC}/*.c ${FS_SRC}/*.h)
  add_custom_command(OUTPUT ${FS_OUT}/main.c ${FS_OUT}/hbc_patch.c
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${FS_OUT}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${FS_OUT}
    COMMAND ${CMAKE_COMMAND} -E copy ${FS_FILES} ${FS_OUT}
    COMMAND patch -s -p1 -d ${FS_OUT} -i ${FS_PATCH}
    DEPENDS ${FS_FILES} ${FS_PATCH}
    COMMENT "Preparing browser-fullscreen")
  target_sources(disk-space-analyzer PRIVATE src/browser_patch.c ${FS_OUT}/hbc_patch.c)
  set_source_files_properties(src/browser_patch.c PROPERTIES
    INCLUDE_DIRECTORIES ${FS_OUT} OBJECT_DEPENDS ${FS_OUT}/main.c COMPILE_OPTIONS "-w")
  set_source_files_properties(${FS_OUT}/hbc_patch.c PROPERTIES COMPILE_OPTIONS "-w")

  # Frame pointers: the crash handler follows them to log who called the
  # function that crashed (src/system.cpp, OnFatalSignal).
  target_compile_options(disk-space-analyzer PRIVATE -fno-omit-frame-pointer)
  set_target_properties(disk-space-analyzer PROPERTIES SUFFIX ".elf")
  # libSceAppInstUtil needs libSceIpmi loaded first: linked alone (or loaded
  # with sceKernelLoadStartModule) the payload hangs before main() and never
  # logs anything. Same set and order as ps5-web-file-manager.
  target_link_libraries(disk-space-analyzer PRIVATE
    SceIpmi SceAppInstUtil SceUserService SceSystemService kernel_sys)

  # ---- the SDK's startup code (crt1.o), built from a pinned commit instead of the one in
  # the SDK package. It holds the kernel offsets of each firmware and stops the payload
  # before main() on one it does not know: the pinned package (ps5PayloadDev=v0.41.1) ends
  # at 13.60, this commit has 14.00 to 14.42. Remove this block once ps5PayloadDev is a
  # release that has them.
  set(CRT_COMMIT ca939c8d983adfce23df9d58d803695452424e3b)
  set(CRT_SRC ${CMAKE_CURRENT_BINARY_DIR}/ps5-sdk-${CRT_COMMIT})
  set(CRT1 ${CRT_SRC}/crt/crt1.o)
  add_custom_command(OUTPUT ${CRT1}
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${CRT_SRC}
    COMMAND git init -q ${CRT_SRC}
    COMMAND git -C ${CRT_SRC} fetch -q --depth 1 https://github.com/ps5-payload-dev/sdk.git ${CRT_COMMIT}
    COMMAND git -C ${CRT_SRC} -c advice.detachedHead=false checkout -q FETCH_HEAD
    COMMAND make -C ${CRT_SRC}/crt crt1.o
    VERBATIM
    COMMENT "Building the PS5 SDK's startup code")
  add_custom_target(sdk_crt DEPENDS ${CRT1})
  add_dependencies(disk-space-analyzer sdk_crt)
  # -nostartfiles leaves out the package's crt1.o; link options come before the objects,
  # so _start stays first in the payload.
  target_link_options(disk-space-analyzer PRIVATE -nostartfiles ${CRT1})
  set_property(TARGET disk-space-analyzer APPEND PROPERTY LINK_DEPENDS ${CRT1})

  # ---- HTTPS for the update check and game names: the toolchain's libcurl and OpenSSL,
  # with its CA list built in (the console has none a payload can use).
  set(HB ${PS5_PAYLOAD_SDK}/target/user/homebrew)
  if(NOT EXISTS ${HB}/lib/libcurl.a OR NOT EXISTS ${HB}/etc/ca-bundle.crt)
    message(FATAL_ERROR "libcurl not found in ${HB}: run make toolchain")
  endif()
  add_custom_command(OUTPUT ${GEN}/ca_bundle.c
    COMMAND ${CMAKE_COMMAND} -DIN=${HB}/etc/ca-bundle.crt -DOUT=${GEN}/ca_bundle.c -DSYM=ca_bundle
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${HB}/etc/ca-bundle.crt ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
    COMMENT "Embedding ca-bundle.crt")
  target_sources(disk-space-analyzer PRIVATE ${GEN}/ca_bundle.c)
  target_include_directories(disk-space-analyzer PRIVATE ${HB}/include)
  target_link_libraries(disk-space-analyzer PRIVATE
    ${HB}/lib/libcurl.a ${HB}/lib/libpsl.a ${HB}/lib/libssl.a ${HB}/lib/libcrypto.a
    ${HB}/lib/libzstd.a ${HB}/lib/libz.a)
else()
  find_package(CURL REQUIRED)
  find_package(ZLIB REQUIRED)
  target_link_libraries(disk-space-analyzer PRIVATE CURL::libcurl ZLIB::ZLIB)

  # ---- unit test of the install and launch IDs (make test-identity)
  add_executable(app_identity_test
    tests/app_identity_test.cpp src/app_identity.cpp src/settings.cpp src/system.cpp src/update/json.cpp)
  target_include_directories(app_identity_test PRIVATE src)
  target_compile_options(app_identity_test PRIVATE -Wall -Wextra -Wno-unused-parameter)
  target_link_libraries(app_identity_test PRIVATE Threads::Threads)
endif()
