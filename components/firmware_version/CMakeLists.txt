cmake_minimum_required(VERSION 3.16)

find_package(Python3 COMPONENTS Interpreter REQUIRED)

set(FIRMWARE_VERSION_GENERATED_DIR
    "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(FIRMWARE_VERSION_GENERATED_HEADER
    "${FIRMWARE_VERSION_GENERATED_DIR}/firmware_version_generated.h")
set(FIRMWARE_VERSION_GENERATED_MANIFEST
    "${FIRMWARE_VERSION_GENERATED_DIR}/firmware_version.manifest.json")
set(FIRMWARE_VERSION_GENERATOR
    "${CMAKE_CURRENT_LIST_DIR}/generate_firmware_version.py")

file(MAKE_DIRECTORY "${FIRMWARE_VERSION_GENERATED_DIR}")

execute_process(
    COMMAND
        "${Python3_EXECUTABLE}"
        "${FIRMWARE_VERSION_GENERATOR}"
        --output-header "${FIRMWARE_VERSION_GENERATED_HEADER}"
        --output-manifest "${FIRMWARE_VERSION_GENERATED_MANIFEST}"
    RESULT_VARIABLE FIRMWARE_VERSION_CONFIGURE_RESULT
)
if(NOT FIRMWARE_VERSION_CONFIGURE_RESULT EQUAL 0)
    message(FATAL_ERROR
        "Could not generate firmware version metadata during CMake configuration")
endif()

idf_component_register(
    SRCS "firmware_version.c"
    INCLUDE_DIRS
        "include"
        "${FIRMWARE_VERSION_GENERATED_DIR}"
)

set(FIRMWARE_VERSION_GENERATE_TARGET
    "${COMPONENT_LIB}_generate")
add_custom_target(
    "${FIRMWARE_VERSION_GENERATE_TARGET}" ALL
    COMMAND
        "${Python3_EXECUTABLE}"
        "${FIRMWARE_VERSION_GENERATOR}"
        --output-header "${FIRMWARE_VERSION_GENERATED_HEADER}"
        --output-manifest "${FIRMWARE_VERSION_GENERATED_MANIFEST}"
    BYPRODUCTS
        "${FIRMWARE_VERSION_GENERATED_HEADER}"
        "${FIRMWARE_VERSION_GENERATED_MANIFEST}"
    VERBATIM
)
add_dependencies("${COMPONENT_LIB}" "${FIRMWARE_VERSION_GENERATE_TARGET}")
