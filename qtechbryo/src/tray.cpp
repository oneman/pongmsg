#include "tray.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusPendingCall>
#include <QImage>
#include <QLocale>
#include <QPainter>
#include <QtEndian>

namespace {
const QString Service = QStringLiteral("app.qtechbryo");
const QString Path = QStringLiteral("/StatusNotifierItem");
const QString Watcher = QStringLiteral("org.kde.StatusNotifierWatcher");
}

QDBusArgument &operator<<(QDBusArgument &argument, const TrayPixmap &pixmap) {
    argument.beginStructure();
    argument << pixmap.width << pixmap.height << pixmap.argb;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, TrayPixmap &pixmap) {
    argument.beginStructure();
    argument >> pixmap.width >> pixmap.height >> pixmap.argb;
    argument.endStructure();
    return argument;
}

QDBusArgument &operator<<(QDBusArgument &argument, const TrayToolTip &tip) {
    argument.beginStructure();
    argument << tip.icon << tip.pixmaps << tip.title << tip.text;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, TrayToolTip &tip) {
    argument.beginStructure();
    argument >> tip.icon >> tip.pixmaps >> tip.title >> tip.text;
    argument.endStructure();
    return argument;
}

Tray::Tray(QObject *parent) : QObject(parent) {
    qDBusRegisterMetaType<TrayPixmap>();
    qDBusRegisterMetaType<TrayPixmaps>();
    qDBusRegisterMetaType<TrayToolTip>();
    new TrayAdaptor(this);
}

bool Tray::claim(bool quiet) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    // Without a session bus there is no other instance to find either.
    if (!bus.isConnected())
        return true;
    // The object comes first, so whoever finds the name can already call it.
    bus.registerObject(Path, this, QDBusConnection::ExportAdaptors);
    if (bus.registerService(Service))
        return true;
    if (!quiet) {
        QDBusMessage call = QDBusMessage::createMethodCall(Service, Path, "org.kde.StatusNotifierItem", "Activate");
        call << 0 << 0;
        bus.call(call, QDBus::Block, 2000);
    }
    return false;
}

void Tray::show() {
    // The bar restarts now and then, and forgets its icons when it does.
    m_watcher.setConnection(QDBusConnection::sessionBus());
    m_watcher.addWatchedService(Watcher);
    m_watcher.setWatchMode(QDBusServiceWatcher::WatchForRegistration);
    connect(&m_watcher, &QDBusServiceWatcher::serviceRegistered, this, &Tray::announce);
    announce();
}

void Tray::announce() {
    QDBusConnection bus = QDBusConnection::sessionBus();
    QDBusMessage call = QDBusMessage::createMethodCall(Watcher, "/StatusNotifierWatcher", Watcher,
                                                       "RegisterStatusNotifierItem");
    call << bus.baseService();
    bus.asyncCall(call);
}

void Tray::update(const QColor &color, int unread) {
    if (color == m_color && unread == m_unread)
        return;
    m_color = color;
    m_unread = unread;
    emit changed();
}

// A dot with waves coming off it, red when there is something to read.
TrayPixmaps Tray::pixmaps() const {
    QImage image(48, 48, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor color = m_unread ? QColor("#e5192b") : m_color;
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawEllipse(QPointF(12, 36), 6, 6);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(color, 5, Qt::SolidLine, Qt::RoundCap));
    for (const int r : {16, 28})
        painter.drawArc(QRect(12 - r, 36 - r, 2 * r, 2 * r), 0, 90 * 16);
    painter.end();

    TrayPixmap pixmap{image.width(), image.height(), QByteArray(image.sizeInBytes(), Qt::Uninitialized)};
    qToBigEndian<quint32>(image.constBits(), image.sizeInBytes() / 4, pixmap.argb.data());
    return {pixmap};
}

TrayAdaptor::TrayAdaptor(Tray *tray) : QDBusAbstractAdaptor(tray), m_tray(tray) {
    connect(tray, &Tray::changed, this, &TrayAdaptor::NewIcon);
    connect(tray, &Tray::changed, this, &TrayAdaptor::NewToolTip);
}

TrayToolTip TrayAdaptor::toolTip() const {
    return {{}, {}, title(), m_tray->unread() ? QLocale().toString(m_tray->unread()) : QString()};
}
