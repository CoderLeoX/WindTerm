#pragma once

#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <memory>

// Best-effort, privacy-filtered ETW observation for one diagnostic child.
// Failure to start or consume ETW never changes the diagnostic scenario result.
class WindowsFileIoEtwCapture final {
public:
    WindowsFileIoEtwCapture();
    ~WindowsFileIoEtwCapture();

    WindowsFileIoEtwCapture(const WindowsFileIoEtwCapture &) = delete;
    WindowsFileIoEtwCapture &operator=(const WindowsFileIoEtwCapture &) = delete;

    bool start();
    void setTargetProcessId(quint32 processId);
    void finish();
    QStringList report() const;
    static QString privacyRedactionVectorResultForTests();

private:
    struct State;
    std::shared_ptr<State> m_state;
};
