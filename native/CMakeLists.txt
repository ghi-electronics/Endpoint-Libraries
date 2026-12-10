# libendpoint: the board's hardware for Python and C++ (the .NET libraries
# have their own C# code). Build for the board:
#
#   cmake --preset endpoint
#   cmake --build --preset endpoint
#
# Output in build/: libendpoint.so (loaded by the Python package) and
# libendpoint.a (linked into C++ programs); libusb-1.0.so and
# libhidapi-libusb.so, link-only stand-ins for the board's libusb and hidapi.

cmake_minimum_required(VERSION 3.20)

# The version is in include/endpoint/Version.h, the one place to change it
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS include/endpoint/Version.h)
file(STRINGS include/endpoint/Version.h ENDPOINT_VERSION_LINES REGEX "^#define ENDPOINT_VERSION_(MAJOR|MINOR|PATCH) ")
string(REGEX REPLACE ".*MAJOR ([0-9]+).*MINOR ([0-9]+).*PATCH ([0-9]+).*" "\\1.\\2.\\3"
       ENDPOINT_VERSION "${ENDPOINT_VERSION_LINES}")
project(libendpoint VERSION ${ENDPOINT_VERSION} LANGUAGES C CXX)
message(STATUS "libendpoint ${PROJECT_VERSION}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# Only the functions marked for export are visible in libendpoint.so
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

file(GLOB ENDPOINT_SOURCES CONFIGURE_DEPENDS src/*.cpp)

# Display.cpp has two chip-specific siblings — DisplayStm32.cpp and
# DisplayNuvoton.cpp — and the preset picks exactly one. Compiling both
# would collide on Chip::ApplyPanel / Chip::UnloadPanel; compiling neither
# leaves Display.cpp unresolved. ENDPOINT_ARCH comes from CMakePresets.json.
list(REMOVE_ITEM ENDPOINT_SOURCES
     "${CMAKE_CURRENT_SOURCE_DIR}/src/DisplayStm32.cpp"
     "${CMAKE_CURRENT_SOURCE_DIR}/src/DisplayNuvoton.cpp")
if(ENDPOINT_ARCH STREQUAL "arm")
    list(APPEND ENDPOINT_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/DisplayStm32.cpp")
elseif(ENDPOINT_ARCH STREQUAL "aarch64")
    list(APPEND ENDPOINT_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/DisplayNuvoton.cpp")
else()
    message(FATAL_ERROR "ENDPOINT_ARCH must be 'arm' (STM32) or 'aarch64' (Nuvoton); got '${ENDPOINT_ARCH}'")
endif()

add_library(endpoint_objects OBJECT ${ENDPOINT_SOURCES})
# MP3 decoding (third-party/minimp3, public domain), for SoundDevice.PlayMp3
target_sources(endpoint_objects PRIVATE third-party/minimp3/minimp3.c)
set_source_files_properties(third-party/minimp3/minimp3.c PROPERTIES COMPILE_OPTIONS "-w")
# JPEG encoding (third-party/stb, public domain), for Camera with cameras that send raw YUYV
target_sources(endpoint_objects PRIVATE third-party/stb/stb_image_write.c)
set_source_files_properties(third-party/stb/stb_image_write.c PROPERTIES COMPILE_OPTIONS "-w")
# JPEG / PNG / BMP / GIF / TGA decoding (third-party/stb), for Canvas.DrawImage(jpegBytes)
target_sources(endpoint_objects PRIVATE third-party/stb/stb_image_impl.c)
set_source_files_properties(third-party/stb/stb_image_impl.c PROPERTIES COMPILE_OPTIONS "-w")
# TTF / OTF font loading + glyph rasterization (third-party/stb), for Canvas.DrawText
target_sources(endpoint_objects PRIVATE third-party/stb/stb_truetype_impl.c)
set_source_files_properties(third-party/stb/stb_truetype_impl.c PROPERTIES COMPILE_OPTIONS "-w")
# LVGL (third-party/lvgl v9.2.2, MIT), the widget runtime behind the UI API.
# All .c files under src/ compile into endpoint_objects. lv_conf.h sits next
# to lvgl.h in third-party/lvgl/ and is found via LV_CONF_INCLUDE_SIMPLE.
# Third-party warnings silenced; LVGL itself needs a non-strict dialect
# (-Wno-unused-parameter -Wno-sign-compare).
file(GLOB_RECURSE LVGL_SOURCES CONFIGURE_DEPENDS third-party/lvgl/src/*.c)
target_sources(endpoint_objects PRIVATE ${LVGL_SOURCES})
set_source_files_properties(${LVGL_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")
target_include_directories(endpoint_objects PUBLIC include PRIVATE src third-party third-party/lvgl)
target_compile_definitions(endpoint_objects PRIVATE LV_CONF_INCLUDE_SIMPLE)
target_compile_options(endpoint_objects PRIVATE -Wall -Wextra)

# The coprocessor (Cortex-M4) firmware travels inside the library, so an app
# always brings the firmware made for its library version. It comes from the
# endpoint_firmware_m4 repository (its "publish" target copies it here).
if(ENDPOINT_ARCH STREQUAL "arm")
    set(_copro_file "${CMAKE_CURRENT_SOURCE_DIR}/third-party/coprocessor/endpoint-coprocessor-stm32mp15.elf")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_copro_file}")
    file(READ "${_copro_file}" _copro_hex HEX)
    string(LENGTH "${_copro_hex}" _copro_hex_length)
    math(EXPR _copro_size "${_copro_hex_length} / 2")
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _copro_bytes "${_copro_hex}")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/CoprocessorFirmware.cpp"
        "// Generated from third-party/coprocessor/endpoint-coprocessor-stm32mp15.elf: do not edit\n"
        "#include <cstddef>\n"
        "namespace GHIElectronics::Endpoint::Internal::Coprocessor {\n"
        "extern const unsigned char FirmwareImage[];\n"
        "extern const std::size_t FirmwareImageSize;\n"
        "extern const char FirmwareFileName[];\n"
        "const unsigned char FirmwareImage[] = {${_copro_bytes}};\n"
        "const std::size_t FirmwareImageSize = ${_copro_size};\n"
        "const char FirmwareFileName[] = \"endpoint-coprocessor-stm32mp15.elf\";\n"
        "}\n")
    target_sources(endpoint_objects PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/CoprocessorFirmware.cpp")
    target_compile_definitions(endpoint_objects PRIVATE ENDPOINT_HAS_COPROCESSOR_FIRMWARE=1)
endif()

# Release: no debug information (libendpoint.a is linked into customers' programs)
target_compile_options(endpoint_objects PRIVATE $<$<CONFIG:Release>:-g0>)

add_library(endpoint SHARED $<TARGET_OBJECTS:endpoint_objects>)
# Release: no debug information in the library the Python package carries
target_link_options(endpoint PRIVATE $<$<CONFIG:Release>:-s>)
# Only the C functions are exported (src/libendpoint.map): the C++ runtime
# inside libendpoint.so stays private, so a program that loads the system's C++
# library too (.NET does) does not mix the two. Without this, libstdc++'s
# __cxa_end_cleanup replaced ours and a C++ error ended the .NET program.
target_link_options(endpoint PRIVATE -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/libendpoint.map)
set_property(TARGET endpoint APPEND PROPERTY LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/libendpoint.map)
add_library(endpoint_static STATIC $<TARGET_OBJECTS:endpoint_objects>)
set_target_properties(endpoint_static PROPERTIES OUTPUT_NAME endpoint)

# Link-only stand-ins for the board's libusb and hidapi (third-party/, made by
# update_from_firmware.py): C/C++ programs link against them and use the
# firmware's libraries on the board. build/libusb-1.0.so, build/libhidapi-libusb.so.
add_library(usb-1.0 SHARED third-party/libusb/stub.c)
target_link_options(usb-1.0 PRIVATE -nostdlib -Wl,-soname,libusb-1.0.so.0)
add_library(hidapi-libusb SHARED third-party/hidapi/stub.c)
target_link_options(hidapi-libusb PRIVATE -nostdlib -Wl,-soname,libhidapi-libusb.so.0)
# Their names on the board (not CMake's own); nothing in them but names (no unwind tables)
set_target_properties(usb-1.0 hidapi-libusb PROPERTIES NO_SONAME ON)
target_compile_options(usb-1.0 PRIVATE -fno-unwind-tables -fno-asynchronous-unwind-tables)
target_compile_options(hidapi-libusb PRIVATE -fno-unwind-tables -fno-asynchronous-unwind-tables)

# Board tests of the internal parts (run as root on the board)
add_executable(foundation-test tests/FoundationTest.cpp)
target_include_directories(foundation-test PRIVATE src)
target_link_libraries(foundation-test PRIVATE endpoint_static)

# Board test of the public C++ API (endpoint.h), as a customer would use it
add_executable(cpp-api-test tests/CppApiTest.cpp)
target_include_directories(cpp-api-test PRIVATE include)
target_link_libraries(cpp-api-test PRIVATE endpoint_static)

# Board test of Mouse, Keyboard and Joystick (with tests/virtual_input.py)
add_executable(cpp-input-test tests/CppInputTest.cpp)
target_include_directories(cpp-input-test PRIVATE include)
target_link_libraries(cpp-input-test PRIVATE endpoint_static)

# Board test of SoundDevice and Printer (with the test sound cards snd-aloop and snd-dummy)
add_executable(cpp-media-test tests/CppMediaTest.cpp)
target_include_directories(cpp-media-test PRIVATE include)
target_link_libraries(cpp-media-test PRIVATE endpoint_static)

# Board test of SaiController, SaiPlayback and SaiRecording (EPN256 I2S0 or EPM815 I2S2)
add_executable(cpp-sai-test tests/CppSaiTest.cpp)
target_include_directories(cpp-sai-test PRIVATE include)
target_link_libraries(cpp-sai-test PRIVATE endpoint_static)

# Board test of Camera (with a USB webcam)
add_executable(cpp-camera-test tests/CppCameraTest.cpp)
target_include_directories(cpp-camera-test PRIVATE include)
target_link_libraries(cpp-camera-test PRIVATE endpoint_static)

# Header compilation check: Drawing.h + UI.h together, with the new sibling
# namespace layout (Endpoint::Drawing is no longer nested under Endpoint::UI).
add_executable(drawing-ui-header-test tests/DrawingUiHeaderTest.cpp)
target_include_directories(drawing-ui-header-test PRIVATE include)
target_link_libraries(drawing-ui-header-test PRIVATE endpoint_static)
