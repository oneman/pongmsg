#include "capture.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <cstring>

Capture::Capture(const QString &program, QObject *parent) : QObject(parent), m_program(program) {
    m_process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &Capture::read);
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            setState("missing");
    });
    connect(&m_process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        setState(status == QProcess::NormalExit && code == CaptureNoPermission ? "permission" : "stopped");
    });
}

Capture::~Capture() {
    m_process.disconnect(this);
    if (m_process.state() == QProcess::NotRunning)
        return;
    // The helper leaves when its input closes.
    m_process.closeWriteChannel();
    if (!m_process.waitForFinished(500)) {
        m_process.kill();
        m_process.waitForFinished(500);
    }
}

QString Capture::findProgram() {
    const QDir here(QCoreApplication::applicationDirPath());
    const QString beside = here.filePath("qtechbryo-capture");
    return QFileInfo(beside).isExecutable() ? beside
                                            : QDir::cleanPath(here.filePath("../lib/qtechbryo/qtechbryo-capture"));
}

void Capture::start() {
    if (m_program.isEmpty() || m_process.state() != QProcess::NotRunning)
        return;
    m_buffer.clear();
    setState("starting");
    m_process.start(m_program, QStringList());
}

void Capture::setState(const QString &state) {
    if (state == m_state)
        return;
    m_state = state;
    emit stateChanged();
}

void Capture::read() {
    m_buffer += m_process.readAllStandardOutput();
    qsizetype at = 0;
    while (m_buffer.size() - at >= qsizetype(sizeof(PingRecord))) {
        PingRecord record;
        std::memcpy(&record, m_buffer.constData() + at, sizeof(record));
        if (record.textLength > PingTextMax) {
            m_process.kill();
            break;
        }
        if (m_buffer.size() - at < qsizetype(sizeof(record) + record.textLength))
            break;
        const QByteArray text = m_buffer.mid(at + sizeof(record), record.textLength);
        at += sizeof(record) + record.textLength;
        if (record.size == PingHello)
            setState("listening");
        else
            emit received(record, text);
    }
    m_buffer.remove(0, at);
}
