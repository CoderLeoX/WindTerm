#pragma once

#include <QStringList>
#include <QtGlobal>

#include <memory>

// Best-effort, test-only FileIo evidence for one suspended-then-resumed child.
// It never changes the child launch result and never persists raw trace data.
class WindowsFileIoEtwCapture final {
public:
    struct State; // Internal to this test-only observer; not a library ABI.

    WindowsFileIoEtwCapture();
    ~WindowsFileIoEtwCapture();

    WindowsFileIoEtwCapture(const WindowsFileIoEtwCapture &) = delete;
    WindowsFileIoEtwCapture &operator=(const WindowsFileIoEtwCapture &) = delete;

    bool start();
    void setTargetProcessId(quint32 processId);
    void finish();
    QStringList report() const;

private:
    std::unique_ptr<State> m_state;
};
