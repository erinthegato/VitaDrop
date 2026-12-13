cmake_minimum_required(VERSION 3.16)

# Use the VitaSDK compiler instead of your computer's normal one.
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain file")
  else()
    message(FATAL_ERROR "Please install VitaSDK and set the VITASDK environment variable (see README.md).")
  endif()
endif()

project(VitaDrop C)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

set(VITA_APP_NAME "VitaDrop")
set(VITA_TITLEID  "VDRP00001")
set(VITA_VERSION  "01.10")

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wl,-q -O2 -Wall")

# Leave room after the code for the tables vita-elf-create adds. Without it the
# build can fail with "Cannot allocate ... bytes for SCE data at end of segment 0".
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--defsym=__sce_headroom=0x4000")

# Download the QR code library (Nayuki's "QR Code generator", MIT licence) at build time.
include(FetchContent)
FetchContent_Declare(qrcodegen
  URL https://github.com/nayuki/QR-Code-generator/archive/refs/tags/v1.8.0.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(qrcodegen)

# cJSON (MIT licence) reads GitHub's answers. Only its source file is used.
FetchContent_Declare(cjson
  URL https://github.com/DaveGamble/cJSON/archive/refs/tags/v1.7.18.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_GetProperties(cjson)
if(NOT cjson_POPULATED)
  FetchContent_Populate(cjson)
endif()

# Download VitaShell's head.bin template (needed to install .vpk files) and turn
# it into src code. See tools/head_bin.cmake.
set(HEAD_BIN_H ${CMAKE_BINARY_DIR}/generated/head_bin.h)
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/generated)
if(NOT EXISTS ${HEAD_BIN_H})
  execute_process(
    COMMAND ${CMAKE_COMMAND} -DOUT=${HEAD_BIN_H} -P ${CMAKE_SOURCE_DIR}/tools/head_bin.cmake
    RESULT_VARIABLE head_bin_result)
  if(NOT head_bin_result EQUAL 0)
    message(FATAL_ERROR "Could not make head_bin.h")
  endif()
endif()

# The root certificates for talking to GitHub securely (see certs/README.md).
execute_process(
  COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_SOURCE_DIR}/certs/roots.pem
          -DOUT=${CMAKE_BINARY_DIR}/generated/ca_roots.h -DNAME=CA_ROOTS
          -P ${CMAKE_SOURCE_DIR}/tools/embed_file.cmake
  RESULT_VARIABLE ca_result)
if(NOT ca_result EQUAL 0)
  message(FATAL_ERROR "Could not make ca_roots.h")
endif()

add_executable(${PROJECT_NAME}
  src/main.c
  src/server.c
  src/ui.c
  src/music.c
  src/mdns.c
  src/vpk_install.c
  src/sha1.c
  src/github_update.c
  ${qrcodegen_SOURCE_DIR}/c/qrcodegen.c
  ${cjson_SOURCE_DIR}/cJSON.c
)

target_include_directories(${PROJECT_NAME} PRIVATE src ${qrcodegen_SOURCE_DIR}/c
                           ${cjson_SOURCE_DIR} ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(${PROJECT_NAME} PRIVATE VITADROP_TITLE_ID="${VITA_TITLEID}")

target_link_libraries(${PROJECT_NAME}
  curl
  ssl
  crypto
  zstd
  vita2d
  SceDisplay_stub
  SceGxm_stub
  SceSysmodule_stub
  SceCtrl_stub
  ScePgf_stub
  ScePvf_stub
  SceCommonDialog_stub
  SceAppMgr_stub
  SceAppUtil_stub
  SceNet_stub
  SceNetCtl_stub
  ScePower_stub
  SceAudio_stub
  SceLibKernel_stub
  ScePromoterUtil_stub
  freetype
  png
  jpeg
  z
  pthread
  m
  c
)

vita_create_self(eboot.bin ${PROJECT_NAME} UNSAFE)
vita_create_vpk(${PROJECT_NAME}.vpk ${VITA_TITLEID} eboot.bin
  VERSION ${VITA_VERSION}
  NAME ${VITA_APP_NAME}
  FILE sce_sys/icon0.png sce_sys/icon0.png
  FILE sce_sys/livearea/contents/bg.png sce_sys/livearea/contents/bg.png
  FILE sce_sys/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
  FILE sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml
)
