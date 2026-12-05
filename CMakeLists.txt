cmake_minimum_required(VERSION 3.16)
project(SerialSessionApp VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt5 5.15 REQUIRED COMPONENTS Core Gui Widgets SerialPort Network)
find_package(libssh 0.12.2 REQUIRED CONFIG)

include(CheckCXXSourceCompiles)

if(NOT TARGET ssh)
    message(FATAL_ERROR "libssh 0.12.2 or newer must provide the shared CMake target 'ssh'.")
endif()
get_target_property(LIBSSH_TARGET_TYPE ssh TYPE)
if(NOT LIBSSH_TARGET_TYPE STREQUAL "SHARED_LIBRARY")
    message(FATAL_ERROR "SSH v1 requires dynamically linked libssh; configure a shared-library package/triplet.")
endif()

set(CMAKE_REQUIRED_LIBRARIES ssh)
check_cxx_source_compiles("#include <libssh/libssh.h>
#include <libssh/sftp.h>
#include <cstddef>
static_assert(offsetof(struct sftp_attributes_struct, name) == 0,
              \"SFTP attributes name offset changed\");
static_assert(offsetof(struct sftp_attributes_struct, longname) == sizeof(char *),
              \"SFTP attributes public layout must remain ABI-compatible\");
static_assert(sizeof(struct sftp_attributes_struct)
                  == ((offsetof(struct sftp_attributes_struct, extended_data) + sizeof(ssh_string)
                       + alignof(struct sftp_attributes_struct) - 1)
                      / alignof(struct sftp_attributes_struct))
                         * alignof(struct sftp_attributes_struct),
              \"SFTP attributes public size must remain ABI-compatible\");
static_assert(sizeof(struct sftp_session_struct)
                  == ((offsetof(struct sftp_session_struct, outstanding_ids) + sizeof(struct ssh_list *)
                       + alignof(struct sftp_session_struct) - 1)
                      / alignof(struct sftp_session_struct))
                         * alignof(struct sftp_session_struct),
              \"SFTP session public size must remain ABI-compatible\");
template <typename Previous, typename Next>
constexpr size_t next_field_offset(size_t previousOffset) {
    const size_t alignment = alignof(Next);
    return ((previousOffset + sizeof(Previous) + alignment - 1) / alignment) * alignment;
}
#define ASSERT_NEXT_FIELD(type, previous, next) static_assert(offsetof(type, next) == next_field_offset<decltype(((type *)nullptr)->previous), decltype(((type *)nullptr)->next)>(offsetof(type, previous)), \"SFTP public field offset changed\")
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, name, longname);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, longname, flags);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, flags, type);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, type, size);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, size, uid);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, uid, gid);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, gid, owner);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, owner, group);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, group, permissions);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, permissions, atime64);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, atime64, atime);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, atime, atime_nseconds);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, atime_nseconds, createtime);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, createtime, createtime_nseconds);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, createtime_nseconds, mtime64);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, mtime64, mtime);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, mtime, mtime_nseconds);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, mtime_nseconds, acl);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, acl, extended_count);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, extended_count, extended_type);
ASSERT_NEXT_FIELD(struct sftp_attributes_struct, extended_type, extended_data);
static_assert(offsetof(struct sftp_session_struct, session) == 0,
              \"SFTP session first field offset changed\");
ASSERT_NEXT_FIELD(struct sftp_session_struct, session, channel);
ASSERT_NEXT_FIELD(struct sftp_session_struct, channel, server_version);
ASSERT_NEXT_FIELD(struct sftp_session_struct, server_version, client_version);
ASSERT_NEXT_FIELD(struct sftp_session_struct, client_version, version);
ASSERT_NEXT_FIELD(struct sftp_session_struct, version, queue);
ASSERT_NEXT_FIELD(struct sftp_session_struct, queue, id_counter);
ASSERT_NEXT_FIELD(struct sftp_session_struct, id_counter, errnum);
ASSERT_NEXT_FIELD(struct sftp_session_struct, errnum, handles);
ASSERT_NEXT_FIELD(struct sftp_session_struct, handles, ext);
ASSERT_NEXT_FIELD(struct sftp_session_struct, ext, read_packet);
ASSERT_NEXT_FIELD(struct sftp_session_struct, read_packet, limits);
ASSERT_NEXT_FIELD(struct sftp_session_struct, limits, outstanding_ids);
#undef ASSERT_NEXT_FIELD
int main() {
    sftp_session (*volatile create_sftp)(ssh_session) = sftp_new;
    ssize_t (*volatile read_file)(sftp_file, void *, size_t) = sftp_read;
    ssize_t (*volatile write_file)(sftp_file, const void *, size_t) = sftp_write;
    int (*volatile rename_no_replace)(sftp_session, const char *, const char *) = sftp_rename_no_replace;
    int (*volatile rename_replace)(sftp_session, const char *, const char *) = sftp_rename_replace;
    void (*volatile release_local)(sftp_file) = sftp_file_release_local;
    int (*volatile version)(sftp_session) = sftp_server_version;
    int (*volatile bounded_write)(ssh_channel, const void *, uint32_t, int) = ssh_channel_write_timeout;
    uint32_t (*volatile packet_limit)(void) = sftp_packet_size_limit;
    return create_sftp == 0 || read_file == 0 || write_file == 0 || rename_no_replace == 0
        || rename_replace == 0 || release_local == 0 || version == 0
        || bounded_write == 0 || packet_limit == 0;
}" LIBSSH_HAS_REQUIRED_SFTP_API)
unset(CMAKE_REQUIRED_LIBRARIES)
if(NOT LIBSSH_HAS_REQUIRED_SFTP_API)
    message(FATAL_ERROR "SFTP requires patched shared libssh with WITH_SFTP=ON, blocking file I/O, explicit rename/release APIs, bounded channel-write API, and the original public SFTP struct layouts.")
endif()

add_executable(serial-session
    app/main.cpp
    app/MainWindow.cpp
    app/MainWindow.h
    app/SessionProfile.cpp
    app/SessionProfile.h
    app/LegacySerialProfileMigration.cpp
    app/LegacySerialProfileMigration.h
    app/SessionCatalogStore.cpp
    app/SessionCatalogStore.h
    app/SessionCatalogDialog.cpp
    app/SessionCatalogDialog.h
    app/SessionProfileEditorDialog.cpp
    app/SessionProfileEditorDialog.h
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
    app/SftpSession.cpp
    app/SftpSession.h
    app/SftpWorker.cpp
    app/SftpWorker.h
    app/SftpTransferPaths.cpp
    app/SftpTransferPaths.h
    app/SftpBrowserDialog.cpp
    app/SftpBrowserDialog.h
    app/TerminalModel.cpp
    app/TerminalModel.h
    app/TerminalParser.cpp
    app/TerminalParser.h
    app/TerminalWidget.cpp
    app/TerminalWidget.h
    app/Unicode13GeneralCategoryMark.h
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

include(CTest)
if(BUILD_TESTING)
    add_executable(session-catalog-tests
        app/tests/SessionCatalogTests.cpp
        app/LegacySerialProfileMigration.cpp
        app/LegacySerialProfileMigration.h
        app/SessionProfile.cpp
        app/SessionProfile.h
        app/SessionCatalogStore.cpp
        app/SessionCatalogStore.h
    )
    target_link_libraries(session-catalog-tests PRIVATE Qt5::Core Qt5::SerialPort)
    if(WIN32)
        target_link_libraries(session-catalog-tests PRIVATE Advapi32)
    endif()
    add_test(NAME session-catalog-vectors COMMAND session-catalog-tests)

    add_executable(terminal-core-tests
        app/tests/TerminalCoreTests.cpp
        app/TerminalModel.cpp
        app/TerminalModel.h
        app/TerminalParser.cpp
        app/TerminalParser.h
        app/Unicode13GeneralCategoryMark.h
        app/Unicode13EastAsianWidth.h
    )
    target_link_libraries(terminal-core-tests PRIVATE Qt5::Core)
    add_test(NAME terminal-core-vectors COMMAND terminal-core-tests)

    add_executable(sftp-transfer-api-tests
        app/tests/SftpTransferApiTests.cpp
        app/SftpTransferPaths.cpp
        app/SftpTransferPaths.h
    )
    target_link_libraries(sftp-transfer-api-tests PRIVATE Qt5::Core ssh)
    add_test(NAME sftp-transfer-api-vectors COMMAND sftp-transfer-api-tests)
endif()
