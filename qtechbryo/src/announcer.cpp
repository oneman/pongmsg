#include "announcer.h"

#include <QStandardPaths>

namespace {
constexpr int TextMax = 280;
// Anyone can ping us, so a flood isn't announced for hours afterwards.
constexpr int QueueMax = 8;
}

Announcer::Announcer(const QStringList &speechCommand, double holdScale, QObject *parent)
    : QObject(parent), m_speechCommand(speechCommand), m_holdScale(holdScale) {
    for (QTimer *timer : {&m_hold, &m_speechDelay, &m_speechLimit})
        timer->setSingleShot(true);
    m_speechLimit.setInterval(60000);
    m_speech.setStandardOutputFile(QProcess::nullDevice());
    connect(&m_hold, &QTimer::timeout, this, &Announcer::finish);
    connect(&m_speechDelay, &QTimer::timeout, this, &Announcer::speak);
    connect(&m_speechLimit, &QTimer::timeout, &m_speech, &QProcess::kill);
    connect(&m_speech, &QProcess::finished, this, &Announcer::finish);
    connect(&m_speech, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish();
    });
}

Announcer::~Announcer() {
    m_speech.disconnect(this);
    if (m_speech.state() != QProcess::NotRunning) {
        m_speech.kill();
        m_speech.waitForFinished(500);
    }
}

QStringList Announcer::findSpeechCommand() {
    for (const char *program : {"espeak-ng", "espeak"})
        if (const QString path = QStandardPaths::findExecutable(program); !path.isEmpty())
            return {path, "--stdin"};
    return {};
}

void Announcer::add(const Item &item) {
    if ((!m_channels.banner && !m_channels.sound && !m_channels.speech) || m_queue.size() >= QueueMax)
        return;
    m_queue.enqueue(item);
    if (m_queue.last().text.size() > TextMax)
        m_queue.last().text = m_queue.last().text.left(TextMax) + "...";
    if (!m_busy)
        next();
}

void Announcer::dismiss() {
    if (!m_busy)
        return;
    m_hold.stop();
    m_speechDelay.stop();
    m_speech.kill();
    finish();
}

void Announcer::next() {
    m_busy = !m_queue.isEmpty();
    m_item = m_busy ? m_queue.dequeue() : Item();
    m_banner = m_busy && m_channels.banner;
    if (m_busy) {
        const int hold = m_banner ? 5000 + 40 * int(m_item.text.size()) : 1700;
        m_hold.start(int(hold * m_holdScale));
        if (m_channels.speech && !m_speechCommand.isEmpty())
            m_speechDelay.start(int((m_channels.sound ? 1500 : 100) * m_holdScale));
        if (m_channels.sound)
            emit soundWanted();
    }
    emit changed();
}

void Announcer::speak() {
    // The text came off the network, so it goes in on standard input and never
    // near a shell or an argument. An address is no fun to listen to.
    const QString words = m_item.named ? m_item.who + ". " + m_item.text : m_item.text;
    m_speech.start(m_speechCommand.first(), m_speechCommand.mid(1));
    m_speech.write(words.toUtf8() + '\n');
    m_speech.closeWriteChannel();
    m_speechLimit.start();
}

void Announcer::finish() {
    if (m_speech.state() == QProcess::NotRunning)
        m_speechLimit.stop();
    if (m_busy && !m_hold.isActive() && !m_speechDelay.isActive() && m_speech.state() == QProcess::NotRunning)
        next();
}
