cmake_minimum_required(VERSION 3.28)

set(CMAKE_OSX_ARCHITECTURES arm64)
set(CMAKE_OSX_DEPLOYMENT_TARGET 14.0)
set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "the build type every part shares")
project(isaac LANGUAGES C CXX OBJC OBJCXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# no fused multiply-adds: floats have to round like the game's x86 code, which online play checks
set(FLAGS -mcpu=apple-m1 -ffp-contract=off)

set(GAME_VERSION 1.9.7.19)
set(GAME_BUILDID 26774712)
set(GAME_SHA256 114673659401da17e55bd44b2c9f1cb7d40ce5fd31e15690588661a8a7c60ff6)
set(GAME_DEPOTS 250902:4994611894646808503 250905:1709017229885880564 250908:7333987924869605149
  250911:7652847940910762229 3353471:4243199964268587815)
set(GAME_STEAMWORKS 1.61)

set(GAME_FILES "$ENV{HOME}/Library/Application Support/Steam/Steam.AppBundle/Steam/Contents/MacOS/steamapps/content/app_250900"
  CACHE PATH "the folder mac steam's download_depot fills, or a windows install of the game")
set(STEAMWORKS "${CMAKE_SOURCE_DIR}/sdk/steamworks" CACHE PATH "the sdk folder of steamworks sdk ${GAME_STEAMWORKS}, the one the game was built with")
set(EOS_SDK "${CMAKE_SOURCE_DIR}/sdk/eos" CACHE PATH "the SDK folder of an eos sdk for mac, as new as the one the game ships or newer")
set(CODESIGN_IDENTITY "-" CACHE STRING "who signs the app; - signs it for this mac alone")

if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
  set(CMAKE_INSTALL_PREFIX "$ENV{HOME}/Applications" CACHE PATH "where the app is installed" FORCE)
endif()

set(GAME_DOWNLOADS "")
foreach(depot IN LISTS GAME_DEPOTS)
  string(REPLACE ":" ";" depot "${depot}")
  list(GET depot 0 id)
  list(GET depot 1 manifest)
  string(APPEND GAME_DOWNLOADS "  download_depot 250900 ${id} ${manifest}\n")
endforeach()

if(EXISTS "${GAME_FILES}/isaac-ng.exe")
  set(GAME_INSTALL "${GAME_FILES}")
else()
  set(GAME_INSTALL "${CMAKE_BINARY_DIR}/game")

  if(EXISTS "${GAME_INSTALL}.depots")
    file(READ "${GAME_INSTALL}.depots" GAME_LAID_OUT)
  endif()

  if(NOT GAME_LAID_OUT STREQUAL GAME_DEPOTS)
    foreach(depot IN LISTS GAME_DEPOTS)
      string(REGEX REPLACE ":.*" "" id "${depot}")
      if(NOT IS_DIRECTORY "${GAME_FILES}/depot_${id}")
        message(FATAL_ERROR "the game's files are not in ${GAME_FILES}. open steam://open/console in mac steam and enter:\n${GAME_DOWNLOADS}")
      endif()
    endforeach()

    file(REMOVE_RECURSE "${GAME_INSTALL}")
    file(MAKE_DIRECTORY "${GAME_INSTALL}")
    foreach(depot IN LISTS GAME_DEPOTS)
      string(REGEX REPLACE ":.*" "" id "${depot}")
      execute_process(COMMAND cp -Rc "${GAME_FILES}/depot_${id}/" "${GAME_INSTALL}/" COMMAND_ERROR_IS_FATAL ANY)
    endforeach()
    file(WRITE "${GAME_INSTALL}.depots" "${GAME_DEPOTS}")
  endif()
endif()

set(GAME_EXE "${GAME_INSTALL}/isaac-ng.exe")
set(GAME_CA_BUNDLE "${GAME_INSTALL}/curl-ca-bundle.crt")

if(NOT EXISTS "${GAME_EXE}")
  message(FATAL_ERROR "${GAME_INSTALL} has no isaac-ng.exe")
endif()

file(SHA256 "${GAME_EXE}" GAME_EXE_SHA256)

if(NOT GAME_EXE_SHA256 STREQUAL GAME_SHA256)
  message(FATAL_ERROR "${GAME_EXE} is not repentance+ ${GAME_VERSION}, the version the port follows. open steam://open/console in mac steam and enter:\n${GAME_DOWNLOADS}")
endif()

set(STEAM_API "${STEAMWORKS}/redistributable_bin/osx/libsteam_api.dylib")
set(EOS_LIBRARY "${EOS_SDK}/Bin/libEOSSDK-Mac-Shipping.dylib")

if(NOT EXISTS "${STEAMWORKS}/public/steam/steam_api_flat.h" OR NOT EXISTS "${STEAM_API}")
  string(REPLACE "." "" STEAMWORKS_RELEASE "${GAME_STEAMWORKS}")
  message(FATAL_ERROR "steamworks sdk ${GAME_STEAMWORKS} is not in ${STEAMWORKS}: download steamworks_sdk_${STEAMWORKS_RELEASE}.zip from partner.steamgames.com/downloads/list and put its sdk folder there")
endif()

if(NOT EXISTS "${EOS_SDK}/Include/eos_sdk.h" OR NOT EXISTS "${EOS_LIBRARY}")
  message(FATAL_ERROR "the eos sdk is not in ${EOS_SDK}: download the sdk for mac from dev.epicgames.com/portal and put its SDK folder there")
endif()

execute_process(COMMAND xcrun -sdk macosx -f metal OUTPUT_QUIET ERROR_QUIET RESULT_VARIABLE METAL_MISSING)

if(METAL_MISSING)
  message(FATAL_ERROR "xcode's metal toolchain is missing: xcodebuild -downloadComponent MetalToolchain")
endif()

find_program(DOTNET dotnet REQUIRED)
file(GLOB_RECURSE PREP_SOURCES CONFIGURE_DEPENDS tools/prep/*.cs tools/prep/*.csproj)
set(PREP_ARTIFACTS "${CMAKE_BINARY_DIR}/dotnet")
set(PREP "${PREP_ARTIFACTS}/bin/prep/release/prep.dll")
set(LIFT "${CMAKE_BINARY_DIR}/gen/lift")
set(STEAM_BRIDGE "${CMAKE_BINARY_DIR}/gen/steam")
set(EOS_BRIDGE "${CMAKE_BINARY_DIR}/gen/eos")
set(LIFT_UNITS 64)

add_custom_command(OUTPUT "${PREP}"
  COMMAND "${DOTNET}" build "${CMAKE_SOURCE_DIR}/tools/prep" -c Release --nologo -v quiet --artifacts-path "${PREP_ARTIFACTS}"
  DEPENDS ${PREP_SOURCES} tools/prep/Directory.Build.props
  COMMENT "building prep"
  VERBATIM)

set(LIFTED "")
math(EXPR LAST_UNIT "${LIFT_UNITS} - 1")
foreach(unit RANGE ${LAST_UNIT})
  if(unit LESS 10)
    set(unit "0${unit}")
  endif()
  list(APPEND LIFTED "${LIFT}/lifted_${unit}.c")
endforeach()

add_custom_command(OUTPUT ${LIFTED} "${LIFT}/dispatch.c" "${LIFT}/imports.c" "${LIFT}/functions.h" "${LIFT}/image.h" "${LIFT}/image.bin"
  COMMAND "${DOTNET}" "${PREP}" lift "${GAME_EXE}" --output "${LIFT}" --units ${LIFT_UNITS}
  DEPENDS "${PREP}" "${GAME_EXE}"
  COMMENT "lifting isaac-ng.exe"
  VERBATIM)

add_custom_command(OUTPUT "${LIFT}/symbols.h"
  COMMAND "${DOTNET}" "${PREP}" symbols "${GAME_EXE}" "${CMAKE_SOURCE_DIR}/src/game/symbols.txt" --output "${LIFT}/symbols.h"
  DEPENDS "${PREP}" "${GAME_EXE}" src/game/symbols.txt
  COMMENT "finding the game's symbols"
  VERBATIM)

add_custom_command(OUTPUT "${STEAM_BRIDGE}/steam_bridge.cpp"
  COMMAND "${DOTNET}" "${PREP}" steam "${GAME_EXE}" --sdk "${STEAMWORKS}" --output "${STEAM_BRIDGE}"
  DEPENDS "${PREP}" "${GAME_EXE}" "${STEAMWORKS}/public/steam/steam_api_flat.h"
  COMMENT "bridging the game's steam interfaces"
  VERBATIM)

add_custom_command(OUTPUT "${EOS_BRIDGE}/eos_bridge.c" "${EOS_BRIDGE}/eos_bridge.h"
  COMMAND "${DOTNET}" "${PREP}" eos "${GAME_EXE}" --sdk "${EOS_SDK}" --output "${EOS_BRIDGE}"
  DEPENDS "${PREP}" "${GAME_EXE}" "${EOS_SDK}/Include/eos_sdk.h"
  COMMENT "bridging the game's eos imports"
  VERBATIM)

add_custom_target(generated DEPENDS "${LIFT}/functions.h" "${LIFT}/image.h" "${LIFT}/symbols.h" "${EOS_BRIDGE}/eos_bridge.h")

include(FetchContent)
FetchContent_Declare(mimalloc
  URL https://github.com/microsoft/mimalloc/archive/refs/tags/v3.6.1.tar.gz
  URL_HASH SHA256=2672e6a99d4579fb4bb32d9de0d63aa424ce600d31fbfaf06eb74d940d2e07a6
  EXCLUDE_FROM_ALL)
FetchContent_Declare(glfw
  URL https://github.com/glfw/glfw/releases/download/3.4/glfw-3.4.zip
  URL_HASH SHA256=b5ec004b2712fd08e8861dc271428f048775200a2df719ccf575143ba749a3e9
  EXCLUDE_FROM_ALL)
FetchContent_Declare(openal
  URL https://openal-soft.org/openal-releases/openal-soft-1.24.3.tar.bz2
  URL_HASH SHA256=cb5e6197a1c0da0edcf2a81024953cc8fa8545c3b9474e48c852af709d587892
  EXCLUDE_FROM_ALL)

set(MI_OVERRIDE OFF)
set(MI_BUILD_SHARED OFF)
set(MI_BUILD_OBJECT OFF)
set(MI_BUILD_TESTS OFF)

set(GLFW_BUILD_EXAMPLES OFF)
set(GLFW_BUILD_TESTS OFF)
set(GLFW_BUILD_DOCS OFF)
set(GLFW_INSTALL OFF)

set(ALSOFT_UTILS OFF)
set(ALSOFT_EXAMPLES OFF)
set(ALSOFT_TESTS OFF)
set(ALSOFT_INSTALL OFF)
set(ALSOFT_INSTALL_CONFIG OFF)
set(ALSOFT_INSTALL_HRTF_DATA OFF)
set(ALSOFT_INSTALL_AMBDEC_PRESETS OFF)
set(ALSOFT_REQUIRE_COREAUDIO ON)
foreach(backend PORTAUDIO PULSEAUDIO PIPEWIRE JACK SDL2 SDL3 OSS SOLARIS SNDIO ALSA OPENSL OBOE WAVE)
  set(ALSOFT_BACKEND_${backend} OFF)
endforeach()

FetchContent_MakeAvailable(mimalloc glfw openal)

target_compile_definitions(glfw PRIVATE
  _GLFW_EGL_LIBRARY="@executable_path/libEGL.dylib"
  _GLFW_GLESV2_LIBRARY="@executable_path/libGLESv2.dylib")

foreach(target alsoft.common OpenAL)
  target_compile_options(${target} PRIVATE -Wno-deprecated-literal-operator -Wno-deprecated-declarations)
endforeach()

include(cmake/lua.cmake)
include(cmake/angle.cmake)

file(GLOB sources CONFIGURE_DEPENDS src/runtime/*.c)
add_library(runtime OBJECT ${sources})
target_include_directories(runtime PUBLIC src/runtime "${LIFT}")
target_compile_options(runtime PRIVATE ${FLAGS} -O2 -g -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(runtime PRIVATE mimalloc-static)

add_library(lifted OBJECT ${LIFTED} "${LIFT}/dispatch.c" "${LIFT}/imports.c")
target_compile_options(lifted PRIVATE ${FLAGS} -O2 -gline-tables-only)
target_link_libraries(lifted PRIVATE runtime)

file(GLOB sources CONFIGURE_DEPENDS src/win32/*.c src/win32/*.m)
add_library(win32 OBJECT ${sources})
target_include_directories(win32 PUBLIC src/win32 PRIVATE "${angle_SOURCE_DIR}/include")
target_compile_options(win32 PRIVATE ${FLAGS} -O2 -g -Wall -Wextra -Wno-unused-parameter $<$<COMPILE_LANGUAGE:OBJC>:-fobjc-arc>)
target_link_libraries(win32 PRIVATE runtime glfw
  "-framework AppKit" "-framework CoreHaptics" "-framework GameController" "-framework IOKit" "-framework QuartzCore")

file(GLOB sources CONFIGURE_DEPENDS src/bridges/*.c src/bridges/*.cpp)
add_library(bridges OBJECT ${sources} "${STEAM_BRIDGE}/steam_bridge.cpp" "${EOS_BRIDGE}/eos_bridge.c")
target_include_directories(bridges PUBLIC src/bridges PRIVATE "${STEAMWORKS}/public/steam" "${STEAMWORKS}/public"
  "${EOS_SDK}/Include" "${EOS_BRIDGE}")
target_compile_options(bridges PRIVATE ${FLAGS} -O2 -g -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(bridges PRIVATE runtime win32 lua OpenAL "${STEAM_API}" "${EOS_LIBRARY}" curl)
set_target_properties(bridges PROPERTIES CXX_STANDARD 20)

file(GLOB sources CONFIGURE_DEPENDS src/game/*.c)
add_library(game OBJECT ${sources})
target_compile_options(game PRIVATE ${FLAGS} -O2 -g -Wall -Wextra -Wno-unused-parameter)
target_compile_definitions(game PRIVATE GAME_VERSION="${GAME_VERSION}" GAME_BUILDID=${GAME_BUILDID})
target_link_libraries(game PRIVATE runtime win32 bridges z "-framework CoreFoundation")

foreach(target lifted runtime win32 bridges game)
  add_dependencies(${target} generated)
endforeach()

# hidden, so the weak guest functions bind at link time and dyld doesn't coalesce them
foreach(target lifted runtime win32 bridges game lua)
  target_compile_options(${target} PRIVATE -fvisibility=hidden)
endforeach()

set(APP_NAME "The Binding of Isaac Repentance+")
set(APP "${CMAKE_BINARY_DIR}/${APP_NAME}.app")
set(APP_ICON "${CMAKE_BINARY_DIR}/gen/AppIcon.icns")

add_custom_command(OUTPUT "${APP_ICON}"
  COMMAND "${DOTNET}" "${PREP}" icon "${GAME_EXE}" --output "${CMAKE_BINARY_DIR}/gen/AppIcon.iconset"
  COMMAND iconutil -c icns -o "${APP_ICON}" "${CMAKE_BINARY_DIR}/gen/AppIcon.iconset"
  DEPENDS "${PREP}" "${GAME_EXE}"
  COMMENT "making the app's icon from the game's"
  VERBATIM)

add_executable(app MACOSX_BUNDLE src/app/main.m "${LIFT}/image.bin" "${APP_ICON}" "${STEAM_API}" "${EOS_LIBRARY}")
add_dependencies(app EGL GLESv2)
target_compile_options(app PRIVATE ${FLAGS} -O2 -g -Wall -Wextra -fobjc-arc)
target_link_libraries(app PRIVATE lifted runtime win32 bridges game lua)
set_target_properties(app PROPERTIES OUTPUT_NAME "${APP_NAME}" MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/src/app/Info.plist"
  MACOSX_BUNDLE_SHORT_VERSION_STRING "${GAME_VERSION}" MACOSX_BUNDLE_BUNDLE_VERSION "${GAME_VERSION}"
  BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "@executable_path")

set_source_files_properties("${LIFT}/image.bin" "${APP_ICON}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set_source_files_properties("${STEAM_API}" "${EOS_LIBRARY}" PROPERTIES MACOSX_PACKAGE_LOCATION MacOS)

set(APP_GAME "${APP}/Contents/Resources/game")
add_custom_command(OUTPUT "${APP_GAME}/isaac-ng.exe"
  COMMAND rm -rf "${APP_GAME}"
  COMMAND mkdir -p "${APP_GAME}"
  COMMAND cp -Rc "${GAME_INSTALL}/resources" "${GAME_EXE}" "${GAME_CA_BUNDLE}" "${APP_GAME}/"
  DEPENDS "${GAME_EXE}"
  COMMENT "putting the game's files into the app"
  VERBATIM)
add_custom_target(game_files DEPENDS "${APP_GAME}/isaac-ng.exe")
add_dependencies(app game_files)

add_custom_command(TARGET app POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_SONAME_FILE:OpenAL>" "$<TARGET_FILE_DIR:app>/$<TARGET_SONAME_FILE_NAME:OpenAL>"
  COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:EGL>" "$<TARGET_FILE:GLESv2>" "$<TARGET_FILE_DIR:app>"
  COMMAND xattr -cr "$<TARGET_BUNDLE_DIR:app>"
  COMMAND codesign --force --sign "${CODESIGN_IDENTITY}" "$<TARGET_BUNDLE_DIR:app>"
  VERBATIM)

install(CODE "
  set(app \"\${CMAKE_INSTALL_PREFIX}/${APP_NAME}.app\")
  message(STATUS \"Installing: \${app}\")
  file(REMOVE_RECURSE \"\${app}\")
  file(MAKE_DIRECTORY \"\${CMAKE_INSTALL_PREFIX}\")
  execute_process(COMMAND cp -Rc \"${APP}\" \"\${CMAKE_INSTALL_PREFIX}/\" COMMAND_ERROR_IS_FATAL ANY)")

add_custom_target(scan
  COMMAND "${DOTNET}" "${PREP}" scan "${GAME_EXE}"
  DEPENDS "${PREP}"
  USES_TERMINAL
  VERBATIM)

option(VERIFY "add the verify target, with unicorn 2.1.3 built for x86" OFF)

if(VERIFY)
  FetchContent_Declare(unicorn
    URL https://github.com/unicorn-engine/unicorn/archive/refs/tags/2.1.3.tar.gz
    URL_HASH SHA256=5572eecd903fff0e66694310ca438531243b18782ce331a4262eeb6f6ad675bc
    EXCLUDE_FROM_ALL)
  set(BUILD_SHARED_LIBS ON)
  set(UNICORN_ARCH x86)
  set(UNICORN_BUILD_TESTS OFF)
  set(UNICORN_INSTALL OFF)
  set(UNICORN_LEGACY_STATIC_ARCHIVE OFF)
  set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
  set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
  set(CMAKE_POLICY_DEFAULT_CMP0126 NEW)
  FetchContent_MakeAvailable(unicorn)
  unset(BUILD_SHARED_LIBS)
  unset(CMAKE_POLICY_VERSION_MINIMUM)
  unset(CMAKE_POLICY_DEFAULT_CMP0077)
  unset(CMAKE_POLICY_DEFAULT_CMP0126)

  add_custom_target(verify
    COMMAND "${DOTNET}" "${PREP}" verify "${GAME_EXE}" --unicorn "$<TARGET_FILE:unicorn>" --runtime "${CMAKE_SOURCE_DIR}/src/runtime"
      --work "${CMAKE_BINARY_DIR}/verify"
    DEPENDS "${PREP}" unicorn
    USES_TERMINAL
    VERBATIM)
endif()
