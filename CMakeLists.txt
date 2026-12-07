cmake_minimum_required(VERSION 3.16)
project(SerialSessionApp VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)
find_package(Threads REQUIRED)

find_package(Qt5 5.15 REQUIRED COMPONENTS Core Gui Widgets SerialPort Network)
find_package(libssh 0.12.2 REQUIRED CONFIG)

include(CheckCXXSourceCompiles)

if(UNIX AND NOT WIN32)
    if(APPLE)
        set(LOCAL_SHELL_PTY_HEADER "util.h")
    else()
        set(LOCAL_SHELL_PTY_HEADER "pty.h")
    endif()
    find_library(LOCAL_SHELL_UTIL_LIBRARY util REQUIRED)
    set(CMAKE_REQUIRED_LIBRARIES ${LOCAL_SHELL_UTIL_LIBRARY})
    check_cxx_source_compiles("#include <${LOCAL_SHELL_PTY_HEADER}>\nint main() { int master = -1; return forkpty(&master, nullptr, nullptr, nullptr); }"
        LOCAL_SHELL_HAS_FORKPTY)
    unset(CMAKE_REQUIRED_LIBRARIES)
    if(NOT LOCAL_SHELL_HAS_FORKPTY)
        message(FATAL_ERROR "Local Shell requires a platform forkpty implementation and its development headers.")
    endif()
endif()

if(WIN32)
    set(CMAKE_REQUIRED_DEFINITIONS -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00)
    check_cxx_source_compiles("#include <windows.h>\n#include <processthreadsapi.h>\n#include <consoleapi3.h>\nint main() { HPCON console = nullptr; COORD size{80,24}; HANDLE in = nullptr, out = nullptr; return FAILED(CreatePseudoConsole(size, in, out, 0, &console)) ? 1 : (ResizePseudoConsole(console, size), ClosePseudoConsole(console), 0); }"
        LOCAL_SHELL_HAS_CONPTY)
    unset(CMAKE_REQUIRED_DEFINITIONS)
    if(NOT LOCAL_SHELL_HAS_CONPTY)
        message(FATAL_ERROR "Local Shell requires Windows SDK ConPTY APIs (Windows 10 1809 or newer SDK headers).")
    endif()
endif()

function(configure_windows_application_target target)
    if(WIN32)
        target_compile_definitions(${target} PRIVATE NOMINMAX WINVER=0x0A00 _WIN32_WINNT=0x0A00)
        target_link_libraries(${target} PRIVATE Advapi32 ws2_32)
    endif()
endfunction()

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
    app/WorkspaceTab.cpp
    app/WorkspaceTab.h
    app/WorkspaceTabCloseController.cpp
    app/WorkspaceTabCloseController.h
    app/SessionWorkspacePolicy.h
    app/WorkspaceStateStore.cpp
    app/WorkspaceStateStore.h
    app/WorkspaceStatePolicy.cpp
    app/WorkspaceStatePolicy.h
    app/SftpWorkspaceOperationGate.h
    app/SessionProfile.cpp
    app/SessionProfile.h
    app/SerialBaudRateOptions.h
    app/LegacySerialProfileMigration.cpp
    app/LegacySerialProfileMigration.h
    app/SessionCatalogStore.cpp
    app/SessionCatalogStore.h
    app/SessionCatalogDialog.cpp
    app/SessionCatalogDialog.h
    app/SessionTreeWidget.cpp
    app/SessionTreeWidget.h
    app/SessionTreeOpenController.cpp
    app/SessionTreeOpenController.h
    app/SessionProfileEditorDialog.cpp
    app/SessionProfileEditorDialog.h
    app/SerialHexPayload.h
    app/SerialTextPayload.h
    app/SerialRxHexDump.h
    app/PasteDialog.cpp
    app/PasteDialog.h
    app/ByteSession.h
    app/GenerationSealNotifier.h
    app/LocalShellSession.cpp
    app/LocalShellSession.h
    app/LocalShellWorker.cpp
    app/LocalShellWorker.h
    app/AtomicSharedState.h
    app/WriteGenerationGate.h
    app/NativeHandleTransfer.h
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
    app/SshLocalForwardSocket.cpp
    app/SshLocalForwardSocket.h
    app/SshLocalForwardPolicy.h
    app/SftpSession.cpp
    app/SftpSession.h
    app/SftpWorker.cpp
    app/SftpWorker.h
    app/SftpTransferPaths.cpp
    app/SftpTransferPaths.h
    app/SftpBrowserDialog.cpp
    app/SftpBrowserDialog.h
    app/SftpPromptCoordinator.cpp
    app/SftpPromptCoordinator.h
    app/SftpWorkspaceBrowserRouter.cpp
    app/SftpWorkspaceBrowserRouter.h
    app/SftpWorkspaceBindings.cpp
    app/SftpWorkspaceBindings.h
    app/TerminalModel.cpp
    app/TerminalModel.h
    app/TerminalParser.cpp
    app/TerminalParser.h
    app/TerminalWidget.cpp
    app/TerminalWidget.h
    app/TerminalColorScheme.cpp
    app/TerminalColorScheme.h
    app/TerminalMiddleClickPaste.h
    app/TerminalRightClickPaste.h
    app/TerminalColorSchemeController.cpp
    app/TerminalColorSchemeController.h
    app/SessionTabColor.h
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
    Threads::Threads
)

if(UNIX AND LOCAL_SHELL_UTIL_LIBRARY)
    target_link_libraries(serial-session PRIVATE ${LOCAL_SHELL_UTIL_LIBRARY})
endif()

configure_windows_application_target(serial-session)

install(TARGETS serial-session RUNTIME DESTINATION bin)

include(CTest)
if(BUILD_TESTING)
    add_executable(session-tree-tests
        app/tests/SessionTreeWidgetTests.cpp
        app/SessionTreeWidget.cpp
        app/SessionTreeWidget.h
        app/SessionTreeOpenController.cpp
        app/SessionTreeOpenController.h
        app/SessionProfile.cpp
        app/SessionProfile.h)
    target_link_libraries(session-tree-tests PRIVATE Qt5::Core Qt5::Gui Qt5::Widgets Qt5::SerialPort)
    configure_windows_application_target(session-tree-tests)
    add_test(NAME session-tree-vectors COMMAND session-tree-tests)
    set_tests_properties(session-tree-vectors PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(paste-dialog-tests
        app/tests/PasteDialogTests.cpp
        app/PasteDialog.cpp app/PasteDialog.h
        app/TerminalWidget.cpp app/TerminalWidget.h
        app/TerminalColorScheme.cpp app/TerminalColorScheme.h
        app/TerminalModel.cpp app/TerminalModel.h
        app/TerminalParser.cpp app/TerminalParser.h
        app/Unicode13GeneralCategoryMark.h
        app/Unicode13EastAsianWidth.h)
    target_link_libraries(paste-dialog-tests PRIVATE Qt5::Core Qt5::Gui Qt5::Widgets)
    configure_windows_application_target(paste-dialog-tests)
    add_test(NAME paste-dialog-vectors COMMAND paste-dialog-tests)
    set_tests_properties(paste-dialog-vectors PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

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
    configure_windows_application_target(session-catalog-tests)
    add_test(NAME session-catalog-vectors COMMAND session-catalog-tests)

    add_executable(serial-baud-options-tests
        app/tests/SerialBaudRateOptionsTests.cpp
        app/SerialBaudRateOptions.h
    )
    target_link_libraries(serial-baud-options-tests PRIVATE Qt5::Widgets)
    configure_windows_application_target(serial-baud-options-tests)
    add_test(NAME serial-baud-options-vectors COMMAND serial-baud-options-tests)
    set_tests_properties(serial-baud-options-vectors PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(serial-hex-payload-tests
        app/tests/SerialHexPayloadTests.cpp
        app/SerialHexPayload.h
        app/ByteSession.h
    )
    target_link_libraries(serial-hex-payload-tests PRIVATE Qt5::Core)
    configure_windows_application_target(serial-hex-payload-tests)
    add_test(NAME serial-hex-payload-vectors COMMAND serial-hex-payload-tests)

    add_executable(serial-text-payload-tests
        app/tests/SerialTextPayloadTests.cpp
        app/SerialTextPayload.h
        app/ByteSession.h
    )
    target_link_libraries(serial-text-payload-tests PRIVATE Qt5::Core)
    configure_windows_application_target(serial-text-payload-tests)
    add_test(NAME serial-text-payload-vectors COMMAND serial-text-payload-tests)

    add_executable(serial-rx-hex-dump-tests
        app/tests/SerialRxHexDumpTests.cpp
        app/SerialRxHexDump.h
    )
    target_link_libraries(serial-rx-hex-dump-tests PRIVATE Qt5::Core)
    configure_windows_application_target(serial-rx-hex-dump-tests)
    add_test(NAME serial-rx-hex-dump-vectors COMMAND serial-rx-hex-dump-tests)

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

    add_executable(terminal-widget-scroll-tests
        app/tests/TerminalWidgetScrollTests.cpp
        app/TerminalWidget.cpp app/TerminalWidget.h
        app/TerminalColorScheme.cpp app/TerminalColorScheme.h
        app/TerminalModel.cpp app/TerminalModel.h
        app/TerminalParser.cpp app/TerminalParser.h)
    target_link_libraries(terminal-widget-scroll-tests PRIVATE Qt5::Core Qt5::Gui Qt5::Widgets)
    add_test(NAME terminal-widget-scroll-vectors COMMAND terminal-widget-scroll-tests)
    set_tests_properties(terminal-widget-scroll-vectors PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(terminal-widget-selection-tests
        app/tests/TerminalWidgetSelectionTests.cpp
        app/TerminalWidget.cpp app/TerminalWidget.h
        app/TerminalColorScheme.cpp app/TerminalColorScheme.h
        app/TerminalModel.cpp app/TerminalModel.h
        app/TerminalParser.cpp app/TerminalParser.h)
    target_link_libraries(terminal-widget-selection-tests PRIVATE Qt5::Core Qt5::Gui Qt5::Widgets)
    add_test(NAME terminal-widget-selection-vectors COMMAND terminal-widget-selection-tests)
    set_tests_properties(terminal-widget-selection-vectors PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(terminal-widget-find-tests
        app/tests/TerminalWidgetFindTests.cpp
        app/TerminalWidget.cpp app/TerminalWidget.h
        app/TerminalColorScheme.cpp app/TerminalColorScheme.h
        app/TerminalModel.cpp app/TerminalModel.h
        app/TerminalParser.cpp app/TerminalParser.h)
    target_link_libraries(terminal-widget-find-tests PRIVATE Qt5::Core Qt5::Gui Qt5::Widgets)
    add_test(NAME terminal-widget-find-vectors COMMAND terminal-widget-find-tests)
    set_tests_properties(terminal-widget-find-vectors PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(terminal-color-scheme-tests
        app/tests/TerminalColorSchemeTests.cpp
        app/TerminalColorScheme.cpp app/TerminalColorScheme.h
        app/TerminalColorSchemeController.cpp app/TerminalColorSchemeController.h
        app/TerminalWidget.cpp app/TerminalWidget.h
        app/TerminalModel.cpp app/TerminalModel.h
        app/TerminalParser.cpp app/TerminalParser.h
        app/SessionWorkspacePolicy.h app/SessionProfile.cpp app/SessionProfile.h)
    target_link_libraries(terminal-color-scheme-tests PRIVATE Qt5::Core Qt5::Gui Qt5::Widgets)
    add_test(NAME terminal-color-scheme-vectors COMMAND terminal-color-scheme-tests)
    set_tests_properties(terminal-color-scheme-vectors PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(session-tab-color-tests app/tests/SessionTabColorTests.cpp
        app/SessionTabColor.h)
    target_link_libraries(session-tab-color-tests PRIVATE Qt5::Core Qt5::Gui Qt5::Widgets)
    configure_windows_application_target(session-tab-color-tests)
    add_test(NAME session-tab-color-vectors COMMAND session-tab-color-tests)
    set_tests_properties(session-tab-color-vectors PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(terminal-middle-click-paste-tests
        app/tests/TerminalMiddleClickPasteTests.cpp
        app/TerminalMiddleClickPaste.h
        app/TerminalWidget.cpp app/TerminalWidget.h
        app/TerminalColorScheme.cpp app/TerminalColorScheme.h
        app/TerminalModel.cpp app/TerminalModel.h
        app/TerminalParser.cpp app/TerminalParser.h)
    target_link_libraries(terminal-middle-click-paste-tests PRIVATE Qt5::Core Qt5::Gui Qt5::Widgets)
    add_test(NAME terminal-middle-click-paste-vectors COMMAND terminal-middle-click-paste-tests)
    set_tests_properties(terminal-middle-click-paste-vectors PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(terminal-right-click-paste-tests
        app/tests/TerminalRightClickPasteTests.cpp
        app/TerminalRightClickPaste.h
        app/TerminalMiddleClickPaste.h
        app/TerminalWidget.cpp app/TerminalWidget.h
        app/TerminalColorScheme.cpp app/TerminalColorScheme.h
        app/TerminalModel.cpp app/TerminalModel.h
        app/TerminalParser.cpp app/TerminalParser.h)
    target_link_libraries(terminal-right-click-paste-tests PRIVATE Qt5::Core Qt5::Gui Qt5::Widgets)
    add_test(NAME terminal-right-click-paste-vectors COMMAND terminal-right-click-paste-tests)
    set_tests_properties(terminal-right-click-paste-vectors PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(sftp-transfer-api-tests
        app/tests/SftpTransferApiTests.cpp
        app/SftpTransferPaths.cpp
        app/SftpTransferPaths.h
    )
    target_link_libraries(sftp-transfer-api-tests PRIVATE Qt5::Core ssh)
    add_test(NAME sftp-transfer-api-vectors COMMAND sftp-transfer-api-tests)

    add_executable(native-handle-transfer-tests
        app/tests/NativeHandleTransferTests.cpp
        app/AtomicSharedState.h
        app/WriteGenerationGate.h
    )
    target_link_libraries(native-handle-transfer-tests PRIVATE Threads::Threads)
    add_test(NAME native-handle-transfer-vectors COMMAND native-handle-transfer-tests)

    add_executable(session-lifecycle-tests
        app/tests/SessionLifecycleTests.cpp
        app/ByteSession.h
        app/GenerationSealNotifier.h
        app/PayloadLogWorker.cpp
        app/PayloadLogWorker.h
        app/RawTcpSession.cpp
        app/RawTcpSession.h
        app/RawTcpWorker.cpp
        app/RawTcpWorker.h
        app/ReceiveDrainGate.h
        app/SerialPortWorker.cpp
        app/SerialPortWorker.h
        app/SerialSession.cpp
        app/SerialSession.h
    )
    target_link_libraries(session-lifecycle-tests PRIVATE Qt5::Core Qt5::Network Qt5::SerialPort)
    add_test(NAME session-lifecycle-vectors COMMAND session-lifecycle-tests)
    set_tests_properties(session-lifecycle-vectors PROPERTIES TIMEOUT 15)

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(serial-port-pty-integration-tests
            app/tests/SerialPortPtyIntegrationTests.cpp
            app/ByteSession.h
            app/GenerationSealNotifier.h
            app/SerialHexPayload.h
            app/SerialTextPayload.h
            app/SerialRxHexDump.h
            app/PayloadLogWorker.cpp
            app/PayloadLogWorker.h
            app/SerialPortWorker.cpp
            app/SerialPortWorker.h
            app/SerialSession.cpp
            app/SerialSession.h
        )
        target_link_libraries(serial-port-pty-integration-tests PRIVATE
            Qt5::Core Qt5::SerialPort ${LOCAL_SHELL_UTIL_LIBRARY})
        add_test(NAME serial-port-pty-integration COMMAND serial-port-pty-integration-tests)
        set_tests_properties(serial-port-pty-integration PROPERTIES TIMEOUT 30)
    endif()

    add_executable(session-workspace-policy-tests
        app/tests/SessionWorkspacePolicyTests.cpp
        app/SessionWorkspacePolicy.h
        app/SftpWorkspaceOperationGate.h
        app/SessionProfile.h
    )
    target_link_libraries(session-workspace-policy-tests PRIVATE Qt5::Core)
    configure_windows_application_target(session-workspace-policy-tests)
    add_test(NAME session-workspace-policy-vectors COMMAND session-workspace-policy-tests)

    add_executable(workspace-state-store-tests
        app/tests/WorkspaceStateStoreTests.cpp
        app/WorkspaceStateStore.cpp
        app/WorkspaceStateStore.h)
    target_link_libraries(workspace-state-store-tests PRIVATE Qt5::Core)
    configure_windows_application_target(workspace-state-store-tests)
    add_test(NAME workspace-state-store-vectors COMMAND workspace-state-store-tests)

    add_executable(workspace-state-policy-tests
        app/tests/WorkspaceStatePolicyTests.cpp
        app/WorkspaceStatePolicy.cpp app/WorkspaceStatePolicy.h
        app/WorkspaceStateStore.cpp app/WorkspaceStateStore.h
        app/SessionProfile.h)
    target_link_libraries(workspace-state-policy-tests PRIVATE Qt5::Core)
    configure_windows_application_target(workspace-state-policy-tests)
    add_test(NAME workspace-state-policy-vectors COMMAND workspace-state-policy-tests)

    add_executable(workspace-close-right-tests
        app/tests/WorkspaceCloseRightTests.cpp
        app/WorkspaceTabCloseController.cpp app/WorkspaceTabCloseController.h
        app/WorkspaceStatePolicy.cpp app/WorkspaceStatePolicy.h
        app/WorkspaceStateStore.cpp app/WorkspaceStateStore.h
        app/SessionProfile.h)
    target_link_libraries(workspace-close-right-tests PRIVATE Qt5::Core Qt5::Gui Qt5::Widgets)
    configure_windows_application_target(workspace-close-right-tests)
    add_test(NAME workspace-close-right-vectors COMMAND workspace-close-right-tests)
    set_tests_properties(workspace-close-right-vectors PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(ssh-local-forward-policy-tests app/tests/SshLocalForwardPolicyTests.cpp)
    target_link_libraries(ssh-local-forward-policy-tests PRIVATE Qt5::Core)
    configure_windows_application_target(ssh-local-forward-policy-tests)
    add_test(NAME ssh-local-forward-policy-vectors COMMAND ssh-local-forward-policy-tests)

    if(UNIX AND NOT APPLE)
        find_program(LOCAL_FORWARD_SSHD_EXECUTABLE NAMES sshd)
        find_program(LOCAL_FORWARD_SSH_KEYGEN_EXECUTABLE NAMES ssh-keygen)
        if(LOCAL_FORWARD_SSHD_EXECUTABLE AND LOCAL_FORWARD_SSH_KEYGEN_EXECUTABLE)
            add_executable(ssh-local-forward-integration-tests
                app/tests/SshLocalForwardIntegrationTests.cpp
                app/SshSession.cpp
                app/SshSession.h
                app/SshWorker.cpp
                app/SshWorker.h
                app/SshLocalForwardSocket.cpp
                app/SshLocalForwardSocket.h
                app/SshLocalForwardPolicy.h
                app/ByteSession.h
                app/GenerationSealNotifier.h)
            target_link_libraries(ssh-local-forward-integration-tests PRIVATE
                Qt5::Core Qt5::Network ssh Threads::Threads)
            add_test(NAME ssh-local-forward-sshd-integration
                COMMAND ssh-local-forward-integration-tests
                    ${LOCAL_FORWARD_SSHD_EXECUTABLE} ${LOCAL_FORWARD_SSH_KEYGEN_EXECUTABLE})
            set_tests_properties(ssh-local-forward-sshd-integration PROPERTIES TIMEOUT 60)
        endif()
    endif()

    add_executable(session-workspace-sftp-integration-tests
        app/tests/WorkspaceSftpIntegrationTests.cpp
        app/WorkspaceTab.cpp
        app/WorkspaceTab.h
        app/SessionWorkspacePolicy.h
        app/SftpWorkspaceOperationGate.h
        app/ByteSession.h
        app/ReceiveDrainGate.h
        app/SessionProfile.h
        app/TerminalColorScheme.cpp
        app/TerminalColorScheme.h
        app/TerminalWidget.cpp
        app/TerminalWidget.h
        app/TerminalModel.cpp
        app/TerminalModel.h
        app/TerminalParser.cpp
        app/TerminalParser.h
        app/Unicode13GeneralCategoryMark.h
        app/Unicode13EastAsianWidth.h
        app/LocalShellSession.cpp
        app/LocalShellSession.h
        app/LocalShellWorker.cpp
        app/LocalShellWorker.h
        app/AtomicSharedState.h
        app/WriteGenerationGate.h
        app/NativeHandleTransfer.h
        app/SerialSession.cpp
        app/SerialSession.h
        app/SerialPortWorker.cpp
        app/SerialPortWorker.h
        app/PayloadLogWorker.cpp
        app/PayloadLogWorker.h
        app/RawTcpSession.cpp
        app/RawTcpSession.h
        app/RawTcpWorker.cpp
        app/RawTcpWorker.h
        app/TelnetSession.cpp
        app/TelnetSession.h
        app/TelnetCodec.cpp
        app/TelnetCodec.h
        app/SshSession.cpp
        app/SshSession.h
        app/SshWorker.cpp
        app/SshWorker.h
        app/SshLocalForwardSocket.cpp
        app/SshLocalForwardSocket.h
        app/SftpSession.cpp
        app/SftpSession.h
        app/SftpWorker.cpp
        app/SftpWorker.h
        app/SftpTransferPaths.cpp
        app/SftpTransferPaths.h
        app/SftpBrowserDialog.cpp
        app/SftpBrowserDialog.h
        app/SftpPromptCoordinator.cpp
        app/SftpPromptCoordinator.h
        app/SftpWorkspaceBrowserRouter.cpp
        app/SftpWorkspaceBrowserRouter.h
        app/SftpWorkspaceBindings.cpp
        app/SftpWorkspaceBindings.h
    )
    target_link_libraries(session-workspace-sftp-integration-tests PRIVATE
        Qt5::Core Qt5::Gui Qt5::Widgets Qt5::SerialPort Qt5::Network ssh Threads::Threads)
    configure_windows_application_target(session-workspace-sftp-integration-tests)
    if(UNIX AND LOCAL_SHELL_UTIL_LIBRARY)
        target_link_libraries(session-workspace-sftp-integration-tests PRIVATE ${LOCAL_SHELL_UTIL_LIBRARY})
    endif()
    add_test(NAME session-workspace-sftp-integration
        COMMAND session-workspace-sftp-integration-tests)
    set_tests_properties(session-workspace-sftp-integration PROPERTIES
        TIMEOUT 30 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    if(UNIX AND LOCAL_SHELL_HAS_FORKPTY)
        add_executable(local-shell-integration-tests
            app/tests/LocalShellIntegrationTests.cpp
            app/ByteSession.h
            app/LocalShellSession.cpp
            app/LocalShellSession.h
            app/LocalShellWorker.cpp
            app/LocalShellWorker.h
        )
        target_link_libraries(local-shell-integration-tests PRIVATE Qt5::Core Threads::Threads)
        if(LOCAL_SHELL_UTIL_LIBRARY)
            target_link_libraries(local-shell-integration-tests PRIVATE ${LOCAL_SHELL_UTIL_LIBRARY})
        endif()
        add_test(NAME local-shell-pty-integration COMMAND local-shell-integration-tests)
        set_tests_properties(local-shell-pty-integration PROPERTIES TIMEOUT 45)
    endif()

    if(WIN32 AND LOCAL_SHELL_HAS_CONPTY)
        add_executable(windows-conpty-launch-diagnostic-tests
            app/tests/WindowsConPtyLaunchDiagnostic.cpp
            app/tests/WindowsFileIoEtwCapture.cpp
            app/tests/WindowsFileIoEtwCapture.h
        )
        target_link_libraries(windows-conpty-launch-diagnostic-tests PRIVATE Qt5::Core Tdh Ole32)
        configure_windows_application_target(windows-conpty-launch-diagnostic-tests)
        add_test(NAME windows-conpty-launch-diagnostic
            COMMAND windows-conpty-launch-diagnostic-tests)
        set_tests_properties(windows-conpty-launch-diagnostic PROPERTIES TIMEOUT 240)

        add_executable(windows-local-shell-integration-tests
            app/tests/WindowsLocalShellIntegrationTests.cpp
            app/ByteSession.h
            app/LocalShellSession.cpp
            app/LocalShellSession.h
            app/LocalShellWorker.cpp
            app/LocalShellWorker.h
            app/AtomicSharedState.h
            app/WriteGenerationGate.h
            app/NativeHandleTransfer.h
        )
        target_link_libraries(windows-local-shell-integration-tests PRIVATE
            Qt5::Core Threads::Threads)
        configure_windows_application_target(windows-local-shell-integration-tests)
        add_test(NAME windows-local-shell-conpty-integration
            COMMAND windows-local-shell-integration-tests)
        set_tests_properties(windows-local-shell-conpty-integration PROPERTIES TIMEOUT 120)
    endif()
endif()
