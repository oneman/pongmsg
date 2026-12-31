#include "chat.h"

#include <algorithm>

namespace {
constexpr int MessagesMax = 2000;
constexpr qsizetype CharactersMax = 256 * 1024;
}

int MessageModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : int(m_messages.size());
}

QVariant MessageModel::data(const QModelIndex &index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid))
        return {};
    const Message &message = m_messages[index.row()];
    switch (role) {
    case KindRole: return message.kind == Received ? "received" : message.kind == Sent ? "sent" : "ping";
    case TimeRole: return message.time;
    case TextRole: return message.text;
    case PingsRole: return message.pings;
    }
    return {};
}

QHash<int, QByteArray> MessageModel::roleNames() const {
    return {{KindRole, "kind"}, {TimeRole, "time"}, {TextRole, "message"}, {PingsRole, "pings"}};
}

void MessageModel::add(Kind kind, const QDateTime &time, const QString &text) {
    // Someone's `ping` left running is one line that counts, not a full window.
    if (kind == Ping && !m_messages.isEmpty() && m_messages.first().kind == Ping) {
        m_messages.first().time = time;
        ++m_messages.first().pings;
        emit dataChanged(index(0), index(0), {TimeRole, PingsRole});
        return;
    }
    beginInsertRows({}, 0, 0);
    m_messages.prepend({kind, time, text, 1});
    m_characters += text.size();
    endInsertRows();

    // The log on disk keeps the rest.
    while (m_messages.size() > MessagesMax || (m_characters > CharactersMax && m_messages.size() > 1)) {
        const int row = int(m_messages.size()) - 1;
        beginRemoveRows({}, row, row);
        m_characters -= m_messages.takeLast().text.size();
        endRemoveRows();
    }
}

Chat::Chat(const QString &address, QObject *parent) : QObject(parent), m_address(address) {}

void Chat::setName(const QString &name) {
    if (name == m_name)
        return;
    m_name = name;
    emit nameChanged();
}

void Chat::setProblem(const QString &problem, const QString &detail) {
    if (problem == m_problem && detail == m_problemDetail)
        return;
    m_problem = problem;
    m_problemDetail = detail;
    emit problemChanged();
}

void Chat::add(MessageModel::Kind kind, const QDateTime &time, const QString &text) {
    m_messages.add(kind, time, text);
    m_last = time;
    emit lastChanged();
}

void Chat::addUnread() {
    ++m_unread;
    emit unreadChanged();
}

void Chat::markRead() {
    if (m_unread == 0)
        return;
    m_unread = 0;
    emit unreadChanged();
}

int ChatListModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : int(m_chats.size());
}

QVariant ChatListModel::data(const QModelIndex &index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid) || role != ChatRole)
        return {};
    return QVariant::fromValue(m_chats[index.row()]);
}

QHash<int, QByteArray> ChatListModel::roleNames() const {
    return {{ChatRole, "chat"}};
}

Chat *ChatListModel::find(const QString &address) const {
    return m_byAddress.value(address);
}

void ChatListModel::add(Chat *chat) {
    const int row = int(m_chats.size());
    beginInsertRows({}, row, row);
    m_chats.append(chat);
    m_byAddress.insert(chat->address(), chat);
    endInsertRows();
}

void ChatListModel::remove(Chat *chat) {
    const int row = indexOf(chat);
    if (row < 0)
        return;
    beginRemoveRows({}, row, row);
    m_chats.removeAt(row);
    m_byAddress.remove(chat->address());
    endRemoveRows();
}

void ChatListModel::toFront(Chat *chat) {
    const int row = indexOf(chat);
    if (row <= 0)
        return;
    beginMoveRows({}, row, row, {}, 0);
    m_chats.move(row, 0);
    endMoveRows();
}

void ChatListModel::sort() {
    beginResetModel();
    std::stable_sort(m_chats.begin(), m_chats.end(), [](Chat *a, Chat *b) { return a->last() > b->last(); });
    endResetModel();
}
