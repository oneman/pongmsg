#pragma once

#include <QObject>
#include <QSettings>
#include <QVariantMap>
#include <functional>
#include <memory>

#include "announcer.h"
#include "capture.h"
#include "chat.h"
#include "filepicker.h"
#include "sound.h"

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(ChatListModel *chats READ chats CONSTANT)
    Q_PROPERTY(Announcer *announcer READ announcer CONSTANT)
    Q_PROPERTY(Chat *current READ current WRITE setCurrent NOTIFY currentChanged)
    Q_PROPERTY(bool banner READ banner WRITE setBanner NOTIFY settingsChanged)
    Q_PROPERTY(bool sound READ sound WRITE setSound NOTIFY settingsChanged)
    Q_PROPERTY(bool speech READ speech WRITE setSpeech NOTIFY settingsChanged)
    Q_PROPERTY(QString listening READ listening NOTIFY listeningChanged)
    Q_PROPERTY(QString permissionCommand READ permissionCommand CONSTANT)
    Q_PROPERTY(bool soundMissing READ soundMissing CONSTANT)
    Q_PROPERTY(bool speechMissing READ speechMissing CONSTANT)
    Q_PROPERTY(bool logFull READ logFull NOTIFY logFullChanged)
    Q_PROPERTY(int logLimit READ logLimit CONSTANT)
    // The outcome of the last action as a code and its values, which QML puts
    // into words so they follow a language switch.
    Q_PROPERTY(QVariantMap notice READ notice NOTIFY noticeChanged)

public:
    struct Options {
        QString dataDirectory;
        QString configFile;
        QString captureProgram;      // empty: don't listen
        QStringList speechCommand;   // empty: none installed
        bool playSound = false;
        double holdScale = 1;
        std::function<int(const QString &, const QByteArray &)> send;
        FilePicker *picker = nullptr; // not owned
    };

    explicit Backend(const Options &options, QObject *parent = nullptr);

    ChatListModel *chats() { return &m_chats; }
    Announcer *announcer() { return &m_announcer; }
    Chat *current() const { return m_current; }
    void setCurrent(Chat *chat);
    bool banner() const { return m_channels.banner; }
    bool sound() const { return m_channels.sound; }
    bool speech() const { return m_channels.speech; }
    void setBanner(bool on) { setChannel(&Announcer::Channels::banner, "banner", on); }
    void setSound(bool on) { setChannel(&Announcer::Channels::sound, "sound", on); }
    void setSpeech(bool on) { setChannel(&Announcer::Channels::speech, "speech", on); }
    QString listening() const { return m_capture.state(); }
    QString permissionCommand() const;
    bool soundMissing() const { return m_sound && !m_sound->available(); }
    bool speechMissing() const { return m_options.speechCommand.isEmpty(); }
    bool logFull() const { return m_logged >= m_logLimit; }
    int logLimit() const { return m_logLimit; }
    QVariantMap notice() const { return m_notice; }
    int unread() const;

    Q_INVOKABLE bool isAddress(const QString &text) const;
    // Shows the chat with this address, and says whether it was one.
    Q_INVOKABLE bool openAddress(const QString &text);
    // Returns what couldn't be sent, for the field to keep.
    Q_INVOKABLE QString send(Chat *chat, const QString &text);
    // An empty name goes back to showing the address.
    Q_INVOKABLE bool rename(Chat *chat, const QString &name);
    Q_INVOKABLE void importNames(const QString &title);
    Q_INVOKABLE void exportNames(const QString &title);
    Q_INVOKABLE void retryListening() { m_capture.start(); }
    // Follows the banner to its chat.
    Q_INVOKABLE void openAnnounced();

    void receive(const PingRecord &record, const QByteArray &text);
    void importFrom(const QUrl &url);
    void exportTo(const QUrl &url);

signals:
    void currentChanged();
    void settingsChanged();
    void listeningChanged();
    void logFullChanged();
    void noticeChanged();
    void unreadChanged();
    // Something outside the window asks for it: the tray, the banner, a second start.
    void windowWanted();

private:
    Chat *chat(const QString &address);
    void makeRoom();
    void setChannel(bool Announcer::Channels::*channel, const char *key, bool on);
    void setNotice(const QString &code, const QVariantMap &values = {});
    void log(Chat *chat, const QDateTime &time, char direction, const QString &text);
    void loadLogs();
    QByteArray formatNames() const;
    void parseNames(const QByteArray &names, int *added, int *skipped);
    void saveNames();

    Options m_options;
    QString m_logDirectory;
    QString m_namesFile;
    QSettings m_settings;
    int m_logLimit;
    int m_logged = 0;
    Announcer::Channels m_channels;
    Announcer m_announcer;
    Capture m_capture;
    std::unique_ptr<Sound> m_sound;
    ChatListModel m_chats;
    Chat *m_current = nullptr;
    QVariantMap m_notice;
};
