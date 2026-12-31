cmake_minimum_required(VERSION 3.21)
project(qtechbryo LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)
find_package(LayerShellQt REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3)

# Everything but qtechbryo.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB qtechbryo_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM qtechbryo_sources ${CMAKE_SOURCE_DIR}/src/qtechbryo.cpp)
add_library(qtechbryo_core STATIC ${qtechbryo_sources})
target_include_directories(qtechbryo_core PUBLIC src)
target_link_libraries(qtechbryo_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus
  LayerShellQt::Interface PkgConfig::PIPEWIRE)
target_compile_options(qtechbryo_core PUBLIC -Wall -Wextra)

add_executable(qtechbryo src/qtechbryo.cpp src/resources.qrc)
target_link_libraries(qtechbryo PRIVATE qtechbryo_core)

# The one part that needs CAP_NET_RAW, kept small and free of Qt.
add_executable(qtechbryo-capture capture/main.cpp src/pingpacket.cpp)
target_compile_options(qtechbryo-capture PRIVATE -Wall -Wextra)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(qtechbryo_tests tests/qtechbryo_tests.cpp src/resources.qrc)
target_link_libraries(qtechbryo_tests PRIVATE qtechbryo_core Qt6::Test)
add_test(NAME qtechbryo_tests COMMAND qtechbryo_tests)
set_tests_properties(qtechbryo_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS qtechbryo RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(TARGETS qtechbryo-capture RUNTIME DESTINATION lib/qtechbryo)
install(FILES share/qtechbryo.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/qtechbryo.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/qtechbryo)
