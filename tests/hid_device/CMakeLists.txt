cmake_minimum_required(VERSION 3.20)
project(hid_device_tests CXX)
enable_testing()
# Off for Clang in the buildbox, which has no sanitizer runtime.
option(SANITIZE "Build with ASan and UBSan" ON)

function(add_component_test name)
  add_executable(${name} ${name}.cpp ${ARGN})
  target_compile_features(${name} PRIVATE cxx_std_20)
  set_target_properties(${name} PROPERTIES CXX_EXTENSIONS OFF)
  target_compile_options(${name} PRIVATE
    -Wall -Wextra -Wpedantic -Werror -Wshadow -Wconversion -Wsign-conversion -Wold-style-cast
    -Wcast-align -Wunused -Wdouble-promotion -Wformat=2 -Wnull-dereference -Wimplicit-fallthrough
    -O1 -g -fno-omit-frame-pointer)
  target_compile_definitions(${name} PRIVATE
    USE_HID_DEVICE_KEYBOARD USE_HID_DEVICE_MOUSE USE_HID_DEVICE_MEDIA USE_HID_DEVICE_GAMEPAD
    USE_HID_DEVICE_PAD_GENERIC USE_HID_DEVICE_PAD_XINPUT USE_HID_DEVICE_PAD_XBOX_BLE USE_HID_DEVICE_PAD_DS4)
  if(SANITIZE)
    target_compile_options(${name} PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all)
    target_link_options(${name} PRIVATE -fsanitize=address,undefined)
  endif()
  add_test(NAME ${name} COMMAND ${name})
endfunction()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(generated ${CMAKE_CURRENT_BINARY_DIR}/generated/test_descriptors.h)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/generated)
add_custom_command(OUTPUT ${generated}
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generate_descriptors.py ${generated}
  DEPENDS generate_descriptors.py ../../components/hid_device/descriptors.py)

add_component_test(soft_usb_engine_test ${generated})
target_include_directories(soft_usb_engine_test PRIVATE
  ${CMAKE_CURRENT_BINARY_DIR}/generated ${CMAKE_CURRENT_SOURCE_DIR})
add_component_test(keymap_test ../../components/hid_device/keymap.cpp)
add_component_test(input_engine_test ../../components/hid_device/input_engine.cpp)
# The same tests with the packet recorder, which changes how an answer starts.
add_component_test(soft_usb_engine_trace_test ${generated})
target_compile_definitions(soft_usb_engine_trace_test PRIVATE USE_HID_DEVICE_TRACE)
target_include_directories(soft_usb_engine_trace_test PRIVATE
  ${CMAKE_CURRENT_BINARY_DIR}/generated ${CMAKE_CURRENT_SOURCE_DIR})
