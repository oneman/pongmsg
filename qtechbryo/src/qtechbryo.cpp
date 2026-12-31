// qtechbryo — chat over ping, announced like breaking news.

#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <cstdio>
#include <cstring>

#include "address.h"
#include "backend.h"
#include "overlay.h"
#include "portalfilepicker.h"
#include "theme.h"
#include "translator.h"
#include "tray.h"

int main(int argc, char *argv[]) {
    // QGuiApplication aborts without a display, so these come before it.
    bool hidden = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--hidden")) {
            hidden = true;
        } else if (!std::strcmp(argv[i], "--version")) {
            std::puts("qtechbryo 0.1.0");
            return 0;
        } else if (!std::strcmp(argv[i], "--help")) {
            std::puts("Usage: qtechbryo [--hidden]\n\n  --hidden   start in the tray, without a window\n  --version  print the version");
            return 0;
        }
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName("qtechbryo");
    app.setApplicationVersion("0.1.0");

    // Matches the window to qtechbryo.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("qtechbryo");
    app.setWindowIcon(QIcon::fromTheme("qtechbryo", QIcon(":/qtechbryo.svg")));

    // Closing the window leaves the app listening, with its icon in the tray.
    app.setQuitOnLastWindowClosed(false);

    // `omarchy agent look app` only draws the window: it doesn't listen, make
    // noise or take the running app's place, and it shows made-up chats when
    // QTECHBRYO_DATA points at some.
    const bool looking = qEnvironmentVariableIsSet("OMARCHY_LOOK_SCREENSHOT");
    Tray tray;
    if (!looking && !tray.claim(hidden))
        return 0;

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    Overlay overlay;
    PortalFilePicker picker;
    Backend::Options options;
    options.dataDirectory = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/qtechbryo";
    options.configFile = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/qtechbryo/config.ini";
    options.speechCommand = Announcer::findSpeechCommand();
    options.send = sendPing;
    options.picker = &picker;
    if (looking) {
        options.dataDirectory = qEnvironmentVariable("QTECHBRYO_DATA", QDir::tempPath() + "/qtechbryo-look");
        options.configFile = options.dataDirectory + "/config.ini";
        options.speechCommand = QStringList{"true"};
    } else {
        options.captureProgram = Capture::findProgram();
        options.playSound = true;
    }
    Backend backend(options);

    if (!looking) {
        auto update = [&] { tray.update(theme.foreground(), backend.unread()); };
        QObject::connect(&theme, &Theme::changed, &tray, update);
        QObject::connect(&backend, &Backend::unreadChanged, &tray, update);
        QObject::connect(&tray, &Tray::activated, &backend, &Backend::windowWanted);
        QObject::connect(&tray, &Tray::muteToggled, &backend, [&] { backend.setSound(!backend.sound()); });
        update();
        tray.show();
    }

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("overlay", &overlay);
    engine.rootContext()->setContextProperty("startHidden", hidden);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
