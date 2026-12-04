cmake_minimum_required(VERSION 3.16)
project(SerialSessionApp VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt5 5.15 REQUIRED COMPONENTS Core Gui Widgets SerialPort Network)
find_package(libssh 0.12.2 REQUIRED CONFIG)

if(NOT TARGET ssh)
    message(FATAL_ERROR "libssh 0.12.2 or newer must provide the shared CMake target 'ssh'.")
endif()
get_target_property(LIBSSH_TARGET_TYPE ssh TYPE)
if(NOT LIBSSH_TARGET_TYPE STREQUAL "SHARED_LIBRARY")
    message(FATAL_ERROR "SSH v1 requires dynamically linked libssh; configure a shared-library package/triplet.")
endif()

add_executable(serial-session
    app/main.cpp
    app/MainWindow.cpp
    app/MainWindow.h
    app/ByteSession.h
    app/PayloadLogWorker.cpp
    app/PayloadLogWorker.h
    app/SerialPortWorker.cpp
    app/SerialPortWorker.h
    app/SerialSession.cpp
    app/SerialSession.h
    app/RawTcpSession.cpp
    app/RawTcpSession.h
    app/RawTcpWorker.cpp
    app/RawTcpWorker.h
    app/TelnetCodec.cpp
    app/TelnetCodec.h
    app/TelnetSession.cpp
    app/TelnetSession.h
    app/SshSession.cpp
    app/SshSession.h
    app/SshWorker.cpp
    app/SshWorker.h
    app/TerminalModel.cpp
    app/TerminalModel.h
    app/TerminalParser.cpp
    app/TerminalParser.h
    app/TerminalWidget.cpp
    app/TerminalWidget.h
    app/Unicode13EastAsianWidth.h
)

target_link_libraries(serial-session PRIVATE
    Qt5::Core
    Qt5::Gui
    Qt5::Widgets
    Qt5::SerialPort
    Qt5::Network
    ssh
)

if(WIN32)
    target_link_libraries(serial-session PRIVATE Advapi32)
endif()

install(TARGETS serial-session RUNTIME DESTINATION bin)
