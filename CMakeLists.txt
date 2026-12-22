cmake_minimum_required(VERSION 3.22)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" STLQV_VERSION_FULL LIMIT_COUNT 1)
string(REGEX MATCH "^[0-9]+\.[0-9]+\.[0-9]+" STLQV_VERSION "${STLQV_VERSION_FULL}")
project(stlquickview VERSION ${STLQV_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
include(GNUInstallDirs)

# "2.0.0" stays as is; "2.1.0-beta" -> "2.1.0 Beta"
string(REPLACE "-" ";" _parts "${STLQV_VERSION_FULL}")
list(LENGTH _parts _count)
set(STLQV_VERSION_LABEL "${STLQV_VERSION}")
if(_count GREATER 1)
  list(GET _parts 1 _stage)
  string(SUBSTRING "${_stage}" 0 1 _first)
  string(SUBSTRING "${_stage}" 1 -1 _rest)
  string(TOUPPER "${_first}" _first)
  set(STLQV_VERSION_LABEL "${STLQV_VERSION} ${_first}${_rest}")
endif()
configure_file(src/app/version.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/version.h" @ONLY)

find_package(PkgConfig REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(Threads REQUIRED)
pkg_check_modules(GTK REQUIRED IMPORTED_TARGET gtk4>=4.14)
pkg_check_modules(ADW REQUIRED IMPORTED_TARGET libadwaita-1>=1.5)
pkg_check_modules(EPOXY REQUIRED IMPORTED_TARGET epoxy)
pkg_check_modules(PIXBUF REQUIRED IMPORTED_TARGET gdk-pixbuf-2.0)

set(STRING_TABLE "${CMAKE_CURRENT_BINARY_DIR}/generated/string_table.cpp")
add_custom_command(
  OUTPUT "${STRING_TABLE}"
  COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_strings.py"
          "${CMAKE_CURRENT_SOURCE_DIR}/src/core/strings.h"
          "${CMAKE_CURRENT_SOURCE_DIR}/lang/en-US.strings"
          "${CMAKE_CURRENT_SOURCE_DIR}/lang/zh-TW.strings"
          "${STRING_TABLE}"
  DEPENDS tools/gen_strings.py src/core/strings.h lang/en-US.strings lang/zh-TW.strings
  COMMENT "Generating string table")

add_library(stlqv_core STATIC
  src/core/mesh.cpp src/core/formats.cpp src/core/render.cpp src/core/strings.cpp "${STRING_TABLE}")
target_compile_options(stlqv_core PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
target_link_libraries(stlqv_core PUBLIC Threads::Threads)

add_executable(stlquickview src/app/viewer.cpp src/app/gl_renderer.cpp src/app/settings.cpp)
target_include_directories(stlquickview PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_options(stlquickview PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
target_link_libraries(stlquickview PRIVATE stlqv_core PkgConfig::ADW PkgConfig::GTK PkgConfig::EPOXY)

add_executable(stlquickview-thumbnailer src/thumbnailer/thumbnailer.cpp)
target_compile_options(stlquickview-thumbnailer PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(stlquickview-thumbnailer PRIVATE stlqv_core PkgConfig::PIXBUF)

set(APP_ID io.github.lamyflu.StlQuickView)
install(TARGETS stlquickview stlquickview-thumbnailer RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES data/${APP_ID}.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/${APP_ID}.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
install(FILES data/stlquickview.thumbnailer DESTINATION ${CMAKE_INSTALL_DATADIR}/thumbnailers)
install(FILES data/stlquickview-mime.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/mime/packages)
install(FILES data/icons/${APP_ID}.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE THIRD_PARTY_NOTICES.md DESTINATION ${CMAKE_INSTALL_DOCDIR})

# Debian package: cmake --build build --target package
set(CPACK_GENERATOR DEB)
set(CPACK_PACKAGE_NAME stlquickview)
set(CPACK_PACKAGE_VERSION "${STLQV_VERSION_FULL}")
string(REPLACE "-" "~" CPACK_DEBIAN_PACKAGE_VERSION "${STLQV_VERSION_FULL}")
set(CPACK_PACKAGE_VENDOR "LamyFlu")
set(CPACK_PACKAGE_CONTACT "LamyFlu <https://github.com/LamyFlu/STLQuickView-Ubuntu26>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Fast viewer and thumbnails for STL, 3MF, OBJ and PLY models")
set(CPACK_DEBIAN_PACKAGE_SECTION graphics)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA "${CMAKE_CURRENT_SOURCE_DIR}/packaging/postinst;${CMAKE_CURRENT_SOURCE_DIR}/packaging/postrm")
set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION ON)
include(CPack)
