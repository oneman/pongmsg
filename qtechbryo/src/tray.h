#pragma once

#include <QByteArray>
#include <QColor>
#include <QDBusAbstractAdaptor>
#include <QDBusArgument>
#include <QDBusServiceWatcher>
#include <QObject>

struct TrayPixmap {
    int width = 0;
    int height = 0;
    QByteArray argb; // big endian
};
using TrayPixmaps = QList<TrayPixmap>;

struct TrayToolTip {
    QString icon;
    TrayPixmaps pixmaps;
    QString title;
    QString text;
};

Q_DECLARE_METATYPE(TrayPixmap)
Q_DECLARE_METATYPE(TrayToolTip)

QDBusArgument &operator<<(QDBusArgument &argument, const TrayPixmap &pixmap);
const QDBusArgument &operator>>(const QDBusArgument &argument, TrayPixmap &pixmap);
QDBusArgument &operator<<(QDBusArgument &argument, const TrayToolTip &tip);
const QDBusArgument &operator>>(const QDBusArgument &argument, TrayToolTip &tip);

// The icon in the bar. QSystemTrayIcon would need all of Qt Widgets, so this
// speaks the StatusNotifierItem protocol itself. It also owns the app's name on
// the session bus, which is how a second start finds the first.
class Tray : public QObject {
    Q_OBJECT

public:
    explicit Tray(QObject *parent = nullptr);

    // Whether this is the only instance. If not, the other one shows its
    // window, unless asked to stay quiet.
    bool claim(bool quiet);
    void show();
    void update(const QColor &color, int unread);

    TrayPixmaps pixmaps() const;
    int unread() const { return m_unread; }

signals:
    void activated();
    void muteToggled();
    void changed();

private:
    void announce();

    QDBusServiceWatcher m_watcher;
    QColor m_color = Qt::white;
    int m_unread = 0;
};

class TrayAdaptor : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.StatusNotifierItem")
    Q_PROPERTY(QString Category READ category)
    Q_PROPERTY(QString Id READ id)
    Q_PROPERTY(QString Title READ title)
    Q_PROPERTY(QString Status READ status)
    Q_PROPERTY(int WindowId READ windowId)
    Q_PROPERTY(QString IconName READ iconName)
    Q_PROPERTY(TrayPixmaps IconPixmap READ iconPixmap)
    Q_PROPERTY(TrayToolTip ToolTip READ toolTip)
    Q_PROPERTY(bool ItemIsMenu READ itemIsMenu)

public:
    explicit TrayAdaptor(Tray *tray);

    QString category() const { return "Communications"; }
    QString id() const { return "qtechbryo"; }
    QString title() const { return "Qtechbryo"; }
    QString status() const { return "Active"; }
    int windowId() const { return 0; }
    QString iconName() const { return {}; }
    TrayPixmaps iconPixmap() const { return m_tray->pixmaps(); }
    TrayToolTip toolTip() const;
    bool itemIsMenu() const { return false; }

public slots:
    void Activate(int, int) { emit m_tray->activated(); }
    void ContextMenu(int, int) { emit m_tray->activated(); }
    void SecondaryActivate(int, int) { emit m_tray->muteToggled(); }
    void Scroll(int, const QString &) {}

signals:
    void NewIcon();
    void NewToolTip();

private:
    Tray *m_tray;
};
