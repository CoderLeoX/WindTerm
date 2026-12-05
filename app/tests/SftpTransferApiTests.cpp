#include <libssh/libssh.h>
#include <libssh/sftp.h>

#include "../SftpTransferPaths.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

int main()
{
    if (SftpTransferPaths::temporaryPathForTarget("/file", "tmp") != "/tmp"
        || SftpTransferPaths::temporaryPathForTarget("file", "tmp") != "tmp"
        || SftpTransferPaths::temporaryPathForTarget("/dir/file", "tmp") != "/dir/tmp"
        || SftpTransferPaths::temporaryPathForTarget("dir/file", "tmp") != "dir/tmp")
        return 10;
    if (!SftpTransferPaths::isWithinRemotePathLimit(
            QByteArray(SftpTransferPaths::MaxRemotePathBytes, 'x'))
        || SftpTransferPaths::isWithinRemotePathLimit(
            QByteArray(SftpTransferPaths::MaxRemotePathBytes + 1, 'x')))
        return 11;

    sftp_file localOnly = static_cast<sftp_file>(std::calloc(1, sizeof(*localOnly)));
    if (!localOnly)
        return 1;
    const char name[] = "abandoned";
    localOnly->name = static_cast<char *>(std::malloc(sizeof(name)));
    if (!localOnly->name) {
        std::free(localOnly);
        return 2;
    }
    std::memcpy(localOnly->name, name, sizeof(name));
    localOnly->handle = ssh_string_new(3);
    if (!localOnly->handle) {
        std::free(localOnly->name);
        std::free(localOnly);
        return 3;
    }
    std::memcpy(ssh_string_data(localOnly->handle), "abc", 3);

    // A null session makes any accidental protocol request impossible; the
    // local-release API must free only the wrapper and its local SSH string.
    sftp_file_release_local(localOnly);
    if (sftp_rename_no_replace(nullptr, "a", "b") != -1)
        return 4;
    if (sftp_rename_replace(nullptr, "a", "b") != -1)
        return 5;

    ssh_session ssh = ssh_new();
    if (!ssh)
        return 6;
    sftp_session sftp = static_cast<sftp_session>(std::calloc(1, sizeof(*sftp)));
    if (!sftp) {
        ssh_free(ssh);
        return 7;
    }
    sftp->session = ssh;
    sftp->version = 4;
    if (sftp_rename_no_replace(sftp, "a", "b") != -1
        || sftp_rename_replace(sftp, "a", "b") != -1) {
        std::free(sftp);
        ssh_free(ssh);
        return 8;
    }
    sftp->version = 3;
    // With no advertised extension, explicit replace must fail before sending
    // any packet. The fixture has no channel or network connection.
    if (sftp_rename_replace(sftp, "a", "b") != -1) {
        std::free(sftp);
        ssh_free(ssh);
        return 9;
    }
    std::free(sftp);
    ssh_free(ssh);
    return 0;
}
