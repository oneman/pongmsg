#pragma once

#include <QAbstractListModel>
#include <QDateTime>
#include <QObject>

// A chat's messages, the newest first, since the list grows from the bottom.
class MessageModel : public QAbstractListModel {
    Q_OBJECT

public:
    enum Kind { Received, Sent, Ping };
    enum Role { KindRole = Qt::UserRole + 1, TimeRole, TextRole, PingsRole };

    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    void add(Kind kind, const QDateTime &time, const QString &text = {});

private:
    struct Message {
        Kind kind;
        QDateTime time;
        QString text;
        int pings;
    };
    QList<Message> m_messages;
    qsizetype m_characters = 0;
};

class Chat : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString address READ address CONSTANT)
    Q_PROPERTY(QString name READ name NOTIFY nameChanged)
    Q_PROPERTY(QString title READ title NOTIFY nameChanged)
    Q_PROPERTY(QDateTime last READ last NOTIFY lastChanged)
    Q_PROPERTY(int unread READ unread NOTIFY unreadChanged)
    Q_PROPERTY(MessageModel *messages READ messages CONSTANT)
    // Why the last message wasn't sent: "", "ascii", or "send" with a detail.
    Q_PROPERTY(QString problem READ problem NOTIFY problemChanged)
    Q_PROPERTY(QString problemDetail READ problemDetail NOTIFY problemChanged)
    // Whether it is open in a window of its own.
    Q_PROPERTY(bool detached MEMBER m_detached NOTIFY detachedChanged)

public:
    explicit Chat(const QString &address, QObject *parent = nullptr);

    QString address() const { return m_address; }
    QString name() const { return m_name; }
    QString title() const { return m_name.isEmpty() ? m_address : m_name; }
    QDateTime last() const { return m_last; }
    int unread() const { return m_unread; }
    MessageModel *messages() { return &m_messages; }
    QString problem() const { return m_problem; }
    QString problemDetail() const { return m_problemDetail; }
    bool detached() const { return m_detached; }

    void setName(const QString &name);
    void setProblem(const QString &problem, const QString &detail = {});
    void add(MessageModel::Kind kind, const QDateTime &time, const QString &text = {});
    void addUnread();
    Q_INVOKABLE void markRead();

signals:
    void nameChanged();
    void lastChanged();
    void unreadChanged();
    void problemChanged();
    void detachedChanged();

private:
    QString m_address;
    QString m_name;
    QDateTime m_last;
    int m_unread = 0;
    MessageModel m_messages;
    QString m_problem;
    QString m_problemDetail;
    bool m_detached = false;
};

// Every chat, the most recently active first.
class ChatListModel : public QAbstractListModel {
    Q_OBJECT

public:
    enum Role { ChatRole = Qt::UserRole + 1 };

    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    const QList<Chat *> &chats() const { return m_chats; }
    Chat *find(const QString &address) const;
    Q_INVOKABLE int indexOf(Chat *chat) const { return int(m_chats.indexOf(chat)); }
    Q_INVOKABLE Chat *at(int row) const { return m_chats.value(row); }
    void add(Chat *chat);
    void remove(Chat *chat);
    void toFront(Chat *chat);
    void sort();

private:
    QList<Chat *> m_chats;
    QHash<QString, Chat *> m_byAddress;
};
