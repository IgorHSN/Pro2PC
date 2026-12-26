cmake_minimum_required(VERSION 3.21)
project(Pro2PC VERSION 1.3.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Single executable, no Visual C++ Redistributable required.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_compile_options(/utf-8 /W4 /permissive- /EHsc)
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)

add_library(s2core STATIC
    src/protocol.cpp src/mapping.cpp src/usb_link.cpp src/bluetooth_link.cpp
    src/simulated_link.cpp src/vigem.cpp src/dsu_server.cpp src/engine.cpp)
target_include_directories(s2core PUBLIC src)
target_link_libraries(s2core PUBLIC
    windowsapp bcrypt setupapi cfgmgr32 hid winusb ws2_32 ole32 user32 advapi32)

add_executable(Pro2PC WIN32 src/main.cpp src/theme.cpp src/app.rc)
target_link_libraries(Pro2PC PRIVATE s2core gdiplus gdi32 comctl32 shell32 uxtheme dwmapi)
set_target_properties(Pro2PC PROPERTIES LINK_FLAGS "/MANIFEST:NO")

add_executable(pro2pc-cli src/cli.cpp)
target_link_libraries(pro2pc-cli PRIVATE s2core)

add_executable(pro2pc-tests tests/tests.cpp)
target_link_libraries(pro2pc-tests PRIVATE s2core)

enable_testing()
add_test(NAME pro2pc-tests COMMAND pro2pc-tests)
