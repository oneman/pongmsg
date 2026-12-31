#pragma once

#include <QByteArray>
#include <QObject>
#include <QProcess>

#include "pingpacket.h"

// Runs the capture helper and hands on the pings it reports.
class Capture : public QObject {
    Q_OBJECT

public:
    explicit Capture(const QString &program, QObject *parent = nullptr);
    ~Capture() override;

    // "off", "starting", "listening", "permission", "missing" or "stopped"
    QString state() const { return m_state; }
    QString program() const { return m_program; }
    void start();

    // Beside the app in a build directory, in ../lib when installed.
    static QString findProgram();

signals:
    void stateChanged();
    void received(const PingRecord &record, const QByteArray &text);

private:
    void setState(const QString &state);
    void read();

    QString m_program;
    QString m_state = "off";
    QProcess m_process;
    QByteArray m_buffer;
};
