cmake_minimum_required(VERSION 3.21)
project(QuirewiseGraphics VERSION 0.1.0 LANGUAGES C)

# Quirewise Graphics: gradient ramps and shading parameters (first slice).
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)

option(QUIREWISE_GRAPHICS_BUILD_SHARED "Build quirewise_graphics as a shared library" OFF)
option(QUIREWISE_GRAPHICS_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(QUIREWISE_GRAPHICS_BUILD_EXAMPLES "Build example programs" OFF)
if(QUIREWISE_GRAPHICS_BUILD_SHARED)
    set(QGR_LIBRARY_TYPE SHARED)
else()
    set(QGR_LIBRARY_TYPE STATIC)
endif()

add_library(quirewise_graphics ${QGR_LIBRARY_TYPE}
    src/shading.c
    src/display_list.c)
add_library(Quirewise::Graphics ALIAS quirewise_graphics)
set_target_properties(quirewise_graphics PROPERTIES
    EXPORT_NAME Graphics
    OUTPUT_NAME quirewise_graphics
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)
target_include_directories(quirewise_graphics
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
if(QUIREWISE_GRAPHICS_BUILD_SHARED)
    target_compile_definitions(quirewise_graphics
        PRIVATE QUIREWISE_GRAPHICS_EXPORTS
        PUBLIC QUIREWISE_GRAPHICS_SHARED)
    if(NOT WIN32)
        set_target_properties(quirewise_graphics PROPERTIES
            C_VISIBILITY_PRESET hidden
            VISIBILITY_INLINES_HIDDEN ON)
    endif()
endif()
if(NOT WIN32 AND NOT MSVC)
    target_link_libraries(quirewise_graphics PUBLIC m)
endif()

function(qgr_apply_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
        if(QUIREWISE_GRAPHICS_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow
            -Wstrict-prototypes -Wmissing-prototypes)
        if(QUIREWISE_GRAPHICS_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()
qgr_apply_warnings(quirewise_graphics)

install(TARGETS quirewise_graphics EXPORT QuirewiseGraphicsTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES
    include/quirewise/graphics/graphics.h
    include/quirewise/graphics/display_list.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/quirewise/graphics)
install(EXPORT QuirewiseGraphicsTargets
    NAMESPACE Quirewise::
    FILE QuirewiseGraphicsTargets.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseGraphics)
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/QuirewiseGraphicsConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseGraphicsConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseGraphics)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseGraphicsConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseGraphicsConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseGraphicsConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseGraphics)
install(FILES README.md CHANGELOG.md VERSION LICENSE DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/doc/quirewise-graphics)
install(DIRECTORY docs/ DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/doc/quirewise-graphics)

if(BUILD_TESTING)
    function(qgr_test name source)
        add_executable(${name} ${source})
        target_link_libraries(${name} PRIVATE Quirewise::Graphics)
        qgr_apply_warnings(${name})
        add_test(NAME ${name} COMMAND ${name})
    endfunction()
    qgr_test(quirewise_graphics_test tests/graphics_test.c)
    qgr_test(quirewise_graphics_display_list_test tests/display_list_test.c)
    include(CheckLanguage)
    check_language(CXX)
    if(CMAKE_CXX_COMPILER)
        enable_language(CXX)
        add_executable(quirewise_graphics_cpp_test tests/cpp_test.cpp)
        target_compile_features(quirewise_graphics_cpp_test PRIVATE cxx_std_11)
        target_link_libraries(quirewise_graphics_cpp_test PRIVATE Quirewise::Graphics)
        add_test(NAME quirewise_graphics_cpp_test COMMAND quirewise_graphics_cpp_test)
        if(CMAKE_BUILD_TYPE)
            set(QGR_CTEST_BUILD_TYPE "${CMAKE_BUILD_TYPE}")
        else()
            set(QGR_CTEST_BUILD_TYPE "Debug")
        endif()
        add_test(NAME quirewise_graphics_install_consumer
            COMMAND ${CMAKE_COMMAND}
                "-DQUIREWISE_GRAPHICS_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
                "-DQUIREWISE_GRAPHICS_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}"
                "-DQUIREWISE_GRAPHICS_BUILD_TYPE=${QGR_CTEST_BUILD_TYPE}"
                "-DQUIREWISE_GRAPHICS_GENERATOR=${CMAKE_GENERATOR}"
                "-DQUIREWISE_GRAPHICS_C_COMPILER=${CMAKE_C_COMPILER}"
                "-DQUIREWISE_GRAPHICS_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
                "-DQUIREWISE_GRAPHICS_EXPECT_SHARED=${QUIREWISE_GRAPHICS_BUILD_SHARED}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/install_consumer.cmake")
        set_tests_properties(quirewise_graphics_install_consumer PROPERTIES RUN_SERIAL TRUE)
    endif()
endif()

if(QUIREWISE_GRAPHICS_BUILD_EXAMPLES)
    add_executable(quirewise_graphics_quickstart examples/quickstart.c)
    target_link_libraries(quirewise_graphics_quickstart PRIVATE Quirewise::Graphics)
    qgr_apply_warnings(quirewise_graphics_quickstart)
endif()
