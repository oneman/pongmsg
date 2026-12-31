// From Omacut (MIT, David Heinemeier Hansson), without its video filters.
#include "portalfilepicker.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QRandomGenerator>

namespace {
const QString Service = QStringLiteral("org.freedesktop.portal.Desktop");
const QString Request = QStringLiteral("org.freedesktop.portal.Request");
}

PortalFilePicker::~PortalFilePicker() {
    closePendingRequest();
}

void PortalFilePicker::open(const QString &title) {
    requestFile("OpenFile", title, {{"modal", true}, {"multiple", false}}, Action::Open);
}

void PortalFilePicker::save(const QString &title, const QString &suggestedName) {
    requestFile("SaveFile", title, {{"modal", true}, {"current_name", suggestedName}}, Action::Save);
}

bool PortalFilePicker::connectToRequestPath(const QString &path) {
    m_pendingPath = path;
    return QDBusConnection::sessionBus().connect(Service, m_pendingPath, Request, "Response", this,
                                                 SLOT(handleResponse(uint,QVariantMap)));
}

void PortalFilePicker::closePendingRequest() {
    if (m_pendingPath.isEmpty())
        return;
    // Sent directly rather than through QDBusInterface, whose constructor
    // blocks on a synchronous Introspect and could stall shutdown if the
    // portal hung.
    QDBusConnection::sessionBus().send(QDBusMessage::createMethodCall(Service, m_pendingPath, Request, "Close"));
}

void PortalFilePicker::requestFile(const QString &method, const QString &title, QVariantMap options, Action action) {
    // A request whose Response never arrives (the portal crashed or was killed
    // with the dialog up) must not wedge every later dialog behind it: close
    // the stuck one best-effort and replace it.
    if (m_pendingAction != Action::None) {
        closePendingRequest();
        clearPending();
    }

    // Subscribe to the Response signal at the request path the portal will
    // derive from our handle_token before making the call, so a response can't
    // slip past while our match rule is still being installed.
    QDBusConnection bus = QDBusConnection::sessionBus();
    const QString token = QStringLiteral("qtechbryo_%1").arg(QRandomGenerator::global()->generate());
    options.insert("handle_token", token);
    QString sender = bus.baseService().mid(1);
    sender.replace('.', '_');

    m_pendingAction = action;
    if (!connectToRequestPath(QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token))) {
        clearPending();
        emit failed(bus.lastError().message());
        return;
    }

    const int generation = ++m_pendingGeneration;
    QDBusMessage call = QDBusMessage::createMethodCall(Service, "/org/freedesktop/portal/desktop",
                                                       "org.freedesktop.portal.FileChooser", method);
    call << QString() << title << options;
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(call), this);
    m_pendingWatcher = watcher;
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, generation] {
        const QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        watcher->deleteLater();
        if (m_pendingWatcher == watcher)
            m_pendingWatcher = nullptr;

        // Superseded by a newer request, or a response may already have been
        // handled while the reply was in flight.
        if (generation != m_pendingGeneration || m_pendingAction == Action::None)
            return;
        if (reply.isError()) {
            clearPending();
            emit failed(reply.error().message());
            return;
        }

        // Old portal versions can hand back a different request path than the
        // handle_token predicts; move our subscription over if so.
        const QString actualPath = reply.value().path();
        if (actualPath != m_pendingPath) {
            QDBusConnection::sessionBus().disconnect(Service, m_pendingPath, Request, "Response", this,
                                                     SLOT(handleResponse(uint,QVariantMap)));
            if (!connectToRequestPath(actualPath)) {
                clearPending();
                emit failed(QDBusConnection::sessionBus().lastError().message());
            }
        }
    });
}

void PortalFilePicker::handleResponse(uint response, const QVariantMap &results) {
    const Action action = m_pendingAction;
    clearPending();
    const QStringList uris = results.value("uris").toStringList();
    if (response != 0 || uris.isEmpty())
        return;
    if (action == Action::Open)
        emit openSelected(QUrl(uris.first()));
    else if (action == Action::Save)
        emit saveSelected(QUrl(uris.first()));
}

void PortalFilePicker::clearPending() {
    // A caller that never gets its reply must not outlive the request it
    // belonged to (repeated stuck requests would otherwise pile them up).
    if (m_pendingWatcher) {
        m_pendingWatcher->deleteLater();
        m_pendingWatcher = nullptr;
    }
    if (!m_pendingPath.isEmpty())
        QDBusConnection::sessionBus().disconnect(Service, m_pendingPath, Request, "Response", this,
                                                 SLOT(handleResponse(uint,QVariantMap)));
    m_pendingPath.clear();
    m_pendingAction = Action::None;
}
