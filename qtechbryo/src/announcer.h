#pragma once

#include <QObject>
#include <QProcess>
#include <QQueue>
#include <QStringList>
#include <QTimer>

// Breaks the news one message at a time: a banner and a sound, then the message
// read out. The next one waits until both are done.
class Announcer : public QObject {
    Q_OBJECT
    // What the banner shows. The strings are empty while there is none.
    Q_PROPERTY(bool showing READ showing NOTIFY changed)
    Q_PROPERTY(QString who READ who NOTIFY changed)
    Q_PROPERTY(QString text READ text NOTIFY changed)

public:
    struct Item {
        QString address;
        QString who;
        QString text;
        bool named = false;
    };
    struct Channels {
        bool banner = true;
        bool sound = true;
        bool speech = true;
    };

    // speechCommand reads the text on its standard input; holdScale lets tests
    // hurry the banner along.
    explicit Announcer(const QStringList &speechCommand, double holdScale = 1, QObject *parent = nullptr);
    ~Announcer() override;

    bool showing() const { return m_busy && m_banner; }
    QString who() const { return m_item.who; }
    QString text() const { return m_item.text; }
    QString address() const { return m_item.address; }

    void setChannels(const Channels &channels) { m_channels = channels; }
    void add(const Item &item);
    Q_INVOKABLE void dismiss();

    // The first speech program installed, or nothing.
    static QStringList findSpeechCommand();

signals:
    void changed();
    void soundWanted();

private:
    void next();
    void speak();
    void finish();

    QStringList m_speechCommand;
    double m_holdScale;
    Channels m_channels;
    QQueue<Item> m_queue;
    Item m_item;
    bool m_busy = false;
    bool m_banner = false;
    QTimer m_hold;
    QTimer m_speechDelay;
    QTimer m_speechLimit;
    QProcess m_speech;
};
