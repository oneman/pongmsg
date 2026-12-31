#include "backend.h"

#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <algorithm>
#include <cstring>

#include "address.h"

namespace {

constexpr int NameMax = 47;
constexpr int PayloadMax = 280;
constexpr int ChatsMax = 512;
const QString TimeFormat = QStringLiteral("yyyy-MM-dd HH:mm:ss");

bool printable(const QString &text) {
    const QByteArray bytes = text.toUtf8();
    return printableAscii(bytes.constData(), size_t(bytes.size()));
}

bool write(const QString &path, const QByteArray &contents, QString *error) {
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size() && file.commit())
        return true;
    *error = file.errorString();
    return false;
}

} // namespace

Backend::Backend(const Options &options, QObject *parent)
    : QObject(parent), m_options(options), m_logDirectory(options.dataDirectory + "/logs"),
      m_namesFile(options.dataDirectory + "/names"), m_settings(options.configFile, QSettings::IniFormat),
      m_logLimit(std::max(0, m_settings.value("log_limit", 4096).toInt())),
      m_announcer(options.speechCommand, options.holdScale), m_capture(options.captureProgram) {
    // Who pings you is nobody else's business on a shared machine.
    QDir().mkpath(m_logDirectory);
    QFile::setPermissions(options.dataDirectory, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

    m_channels.banner = m_settings.value("banner", true).toBool();
    m_channels.sound = m_settings.value("sound", true).toBool();
    m_channels.speech = m_settings.value("speech", true).toBool();
    m_announcer.setChannels(m_channels);
    // Written out, so the ones without a switch can be found in the file.
    const double volume = std::clamp(m_settings.value("volume", .6).toDouble(), 0.0, 1.0);
    m_settings.setValue("log_limit", m_logLimit);
    m_settings.setValue("volume", volume);

    if (options.playSound) {
        m_sound = std::make_unique<Sound>(volume);
        connect(&m_announcer, &Announcer::soundWanted, m_sound.get(), [this] { m_sound->play(Sound::BadaBoom); });
    }
    if (options.picker) {
        connect(options.picker, &FilePicker::openSelected, this, &Backend::importFrom);
        connect(options.picker, &FilePicker::saveSelected, this, &Backend::exportTo);
        connect(options.picker, &FilePicker::failed, this,
                [this](const QString &detail) { setNotice("picker", {{"detail", detail}}); });
    }

    QFile names(m_namesFile);
    if (names.open(QIODevice::ReadOnly)) {
        const QByteArray contents = names.readAll();
        int added = 0, skipped = 0;
        parseNames(contents, &added, &skipped);
        // The next save drops the lines that made no sense, such as addresses
        // on an interface that is unplugged, so a copy keeps them.
        QString error;
        if (skipped)
            write(m_namesFile + ".bak", contents, &error);
    }
    loadLogs();
    m_chats.sort();
    setCurrent(m_chats.at(0));

    connect(&m_capture, &Capture::stateChanged, this, &Backend::listeningChanged);
    connect(&m_capture, &Capture::received, this, &Backend::receive);
    m_capture.start();
}

QString Backend::permissionCommand() const {
    return "sudo setcap cap_net_raw+ep " + m_capture.program();
}

int Backend::unread() const {
    int total = 0;
    for (const Chat *chat : m_chats.chats())
        total += chat->unread();
    return total;
}

void Backend::setCurrent(Chat *chat) {
    if (chat == m_current)
        return;
    m_current = chat;
    emit currentChanged();
}

void Backend::setChannel(bool Announcer::Channels::*channel, const char *key, bool on) {
    if (m_channels.*channel == on)
        return;
    m_channels.*channel = on;
    m_settings.setValue(key, on);
    m_announcer.setChannels(m_channels);
    emit settingsChanged();
}

void Backend::setNotice(const QString &code, const QVariantMap &values) {
    m_notice = values;
    m_notice.insert("code", code);
    emit noticeChanged();
}

// Addresses are free on the internet, so the stalest chat nobody named or is
// looking at makes way. Its log stays on disk.
void Backend::makeRoom() {
    if (m_chats.chats().size() < ChatsMax)
        return;
    for (auto it = m_chats.chats().crbegin(); it != m_chats.chats().crend(); ++it) {
        Chat *stale = *it;
        if (!stale->name().isEmpty() || stale == m_current || stale->detached())
            continue;
        m_chats.remove(stale);
        stale->deleteLater();
        emit unreadChanged();
        return;
    }
}

Chat *Backend::chat(const QString &address) {
    if (Chat *known = m_chats.find(address))
        return known;
    makeRoom();
    auto *chat = new Chat(address, this);
    connect(chat, &Chat::unreadChanged, this, &Backend::unreadChanged);
    m_chats.add(chat);
    return chat;
}

bool Backend::isAddress(const QString &text) const {
    return !canonicalAddress(text).isEmpty();
}

bool Backend::openAddress(const QString &text) {
    const QString address = canonicalAddress(text);
    if (address.isEmpty())
        return false;
    setCurrent(chat(address));
    return true;
}

void Backend::openAnnounced() {
    if (Chat *known = m_chats.find(m_announcer.address())) {
        setCurrent(known);
        emit windowWanted();
    }
    m_announcer.dismiss();
}

void Backend::receive(const PingRecord &record, const QByteArray &text) {
    const QString address = addressText(record.source, record.interfaceIndex);
    if (address.isEmpty())
        return;
    const QDateTime now = QDateTime::currentDateTime();
    Chat *from = chat(address);
    if (text.isEmpty()) {
        from->add(MessageModel::Ping, now);
        if (m_sound && m_channels.sound)
            m_sound->play(Sound::Pong);
    } else {
        QString message = QString::fromLatin1(text);
        if (record.size > record.textLength)
            message += QStringLiteral(" [...]");
        from->add(MessageModel::Received, now, message);
        log(from, now, '<', message);
        // The window marks it read again if someone is looking at it.
        from->addUnread();
        m_announcer.add({address, from->title(), message, !from->name().isEmpty()});
    }
    m_chats.toFront(from);
    if (!m_current)
        setCurrent(from);
}

QString Backend::send(Chat *to, const QString &text) {
    if (!to || text.isEmpty())
        return text;
    if (!printable(text)) {
        to->setProblem("ascii");
        return text;
    }
    qsizetype at = 0;
    while (at < text.size()) {
        const QString part = text.mid(at, PayloadMax);
        const int error = m_options.send ? m_options.send(to->address(), part.toLatin1()) : 0;
        if (error) {
            to->setProblem("send", QString::fromLocal8Bit(std::strerror(error)));
            return text.mid(at);
        }
        const QDateTime now = QDateTime::currentDateTime();
        to->add(MessageModel::Sent, now, part);
        log(to, now, '>', part);
        at += part.size();
    }
    to->setProblem({});
    m_chats.toFront(to);
    return {};
}

bool Backend::rename(Chat *chat, const QString &text) {
    const QString name = text.trimmed();
    if (!chat || (!name.isEmpty() && (name.size() > NameMax || !printable(name))))
        return false;
    chat->setName(name);
    saveNames();
    return true;
}

// ---- The log: "2026-12-31 14:02:11 < hello", one file per address ----

void Backend::log(Chat *chat, const QDateTime &time, char direction, const QString &text) {
    if (logFull())
        return;
    QFile file(m_logDirectory + "/" + chat->address() + ".log");
    const QByteArray line = time.toString(TimeFormat).toLatin1() + ' ' + direction + ' ' + text.toLatin1() + '\n';
    if (!file.open(QIODevice::Append) || file.write(line) != line.size() || !file.flush()) {
        setNotice("log", {{"detail", file.errorString()}});
        return;
    }
    ++m_logged;
    if (logFull())
        emit logFullChanged();
}

void Backend::loadLogs() {
    for (const QFileInfo &info : QDir(m_logDirectory).entryInfoList({"*.log"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        // An address on an interface that is gone doesn't parse, but its log
        // counts, and is there when the interface is back.
        const QString address = canonicalAddress(info.fileName().chopped(4));
        Chat *owner = nullptr;
        while (!file.atEnd()) {
            QByteArray line = file.readLine();
            if (line.endsWith('\n'))
                line.chop(1);
            ++m_logged;
            if (address.isEmpty() || line.size() < 23 || !printableAscii(line.constData(), size_t(line.size()))
                || line[19] != ' ' || line[21] != ' ' || (line[20] != '<' && line[20] != '>'))
                continue;
            const QDateTime time = QDateTime::fromString(QString::fromLatin1(line.left(19)), TimeFormat);
            if (!time.isValid())
                continue;
            if (!owner)
                owner = chat(address);
            owner->add(line[20] == '<' ? MessageModel::Received : MessageModel::Sent, time,
                       QString::fromLatin1(line.mid(22)));
        }
    }
}

// ---- Names, kept in the same name@address lines they are exported as ----

QByteArray Backend::formatNames() const {
    QStringList lines;
    for (const Chat *chat : m_chats.chats())
        if (!chat->name().isEmpty())
            lines << chat->name() + "@" + chat->address() + "\n";
    lines.sort();
    return lines.join("").toUtf8();
}

void Backend::parseNames(const QByteArray &names, int *added, int *skipped) {
    for (const QByteArray &raw : names.split('\n')) {
        const QString line = QString::fromUtf8(raw).trimmed();
        if (line.isEmpty())
            continue;
        // A name may have an @ in it, an address can't.
        const qsizetype at = line.lastIndexOf('@');
        const QString name = line.left(std::max<qsizetype>(at, 0)).trimmed();
        const QString address = canonicalAddress(line.mid(at + 1));
        if (at < 0 || name.size() > NameMax || !printable(name) || address.isEmpty()) {
            ++*skipped;
            continue;
        }
        chat(address)->setName(name);
        ++*added;
    }
}

void Backend::saveNames() {
    QString error;
    if (!write(m_namesFile, formatNames(), &error))
        setNotice("names", {{"detail", error}});
}

void Backend::importNames(const QString &title) {
    if (m_options.picker)
        m_options.picker->open(title);
}

void Backend::exportNames(const QString &title) {
    if (m_options.picker)
        m_options.picker->save(title, "qtechbryo-names.txt");
}

void Backend::importFrom(const QUrl &url) {
    QFile file(url.toLocalFile());
    if (!file.open(QIODevice::ReadOnly)) {
        setNotice("import", {{"detail", file.errorString()}});
        return;
    }
    int added = 0, skipped = 0;
    parseNames(file.readAll(), &added, &skipped);
    setNotice("imported", {{"added", added}, {"skipped", skipped}});
    if (added)
        saveNames();
    if (!m_current)
        setCurrent(m_chats.at(0));
}

void Backend::exportTo(const QUrl &url) {
    const QByteArray names = formatNames();
    QString error;
    if (write(url.toLocalFile(), names, &error))
        setNotice("exported", {{"added", int(names.count('\n'))}});
    else
        setNotice("export", {{"detail", error}});
}
