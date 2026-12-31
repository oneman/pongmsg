#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "address.h"
#include "overlay.h"
#include "theme.h"
#include "translator.h"
#include "tray.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

// An IPv6 packet holding an ICMPv6 message of this type.
QByteArray packet(const QByteArray &payload, char type = char(128), const QByteArray &extension = {}) {
    const QByteArray body = extension + QByteArray(1, type) + QByteArray(7, 0) + payload;
    QByteArray p(40, 0);
    p[0] = 0x60;
    p[4] = char(body.size() >> 8);
    p[5] = char(body.size());
    p[6] = extension.isEmpty() ? 58 : 0;
    p[8] = 0x20;
    p[9] = 0x01;
    p[23] = 7;
    return p + body;
}

bool parse(const QByteArray &p, PingRecord *record, QByteArray *text) {
    const char *payload = nullptr;
    if (!parsePing(reinterpret_cast<const uint8_t *>(p.constData()), size_t(p.size()), record, &payload))
        return false;
    *text = QByteArray(payload, record->textLength);
    return true;
}

// A ping with this text from 2001::<last>.
void ping(Backend &backend, const QByteArray &text, int last = 7) {
    PingRecord record{};
    record.source.s6_addr[0] = 0x20;
    record.source.s6_addr[1] = 0x01;
    record.source.s6_addr[14] = uint8_t(last >> 8);
    record.source.s6_addr[15] = uint8_t(last);
    record.size = uint32_t(text.isEmpty() ? 56 : text.size());
    record.textLength = uint32_t(text.size());
    backend.receive(record, text);
}

QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QString script(const QString &path, const QByteArray &body) {
    write(path, "#!/bin/bash\n" + body);
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return path;
}

QString messageAt(Chat *chat, int row, int role = MessageModel::TextRole) {
    return chat->messages()->data(chat->messages()->index(row), role).toString();
}

// Quick, silent, and kept to a temp directory.
struct Fixture {
    QTemporaryDir dir;
    QList<QPair<QString, QByteArray>> sent;
    int sendError = 0;
    Backend::Options options;

    Fixture() {
        options.dataDirectory = dir.filePath("data");
        options.configFile = dir.filePath("config.ini");
        options.holdScale = .02;
        options.send = [this](const QString &address, const QByteArray &payload) {
            if (!sendError)
                sent.append({address, payload});
            return sendError;
        };
    }
};

} // namespace

class QtechbryoTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QQuickStyle::setStyle("Material");
        QGuiApplication::setQuitOnLastWindowClosed(false);
    }

    void packetsAreRead() {
        PingRecord record;
        QByteArray text;
        QVERIFY(parse(packet("hello"), &record, &text));
        QCOMPARE(text, QByteArray("hello"));
        QCOMPARE(record.size, 5u);
        QCOMPARE(addressText(record.source, 2), QString("2001::7"));

        // Padding after the packet isn't part of the message.
        QVERIFY(parse(packet("hi") + QByteArray(20, 0), &record, &text));
        QCOMPARE(text, QByteArray("hi"));
        // A hop-by-hop header comes first.
        QVERIFY(parse(packet("hop", char(128), QByteArray("\x3a\0\0\0\0\0\0\0", 8)), &record, &text));
        QCOMPARE(text, QByteArray("hop"));

        for (const QByteArray &quiet : {QByteArray(), QByteArray("tab\there"), QByteArray("\xc3\xa6")}) {
            QVERIFY(parse(packet(quiet), &record, &text));
            QCOMPARE(record.textLength, 0u);
            QCOMPARE(record.size, uint32_t(quiet.size()));
        }
        QVERIFY(parse(packet(QByteArray(9000, 'a')), &record, &text));
        QCOMPARE(record.size, 9000u);
        QCOMPARE(record.textLength, PingTextMax);

        QVERIFY(!parse(packet("reply", char(129)), &record, &text));
        // Cut short anywhere, it is refused rather than read past its end.
        const QByteArray whole = packet("hop", char(128), QByteArray("\x3a\0\0\0\0\0\0\0", 8));
        for (int n = 0; n < whole.size(); ++n)
            QVERIFY(!parse(whole.left(n), &record, &text));
        QVERIFY(!parse(packet("hop", char(128), QByteArray("\x3a\xff\0\0\0\0\0\0", 8)), &record, &text));
    }

    void addressesHaveOneSpelling() {
        QCOMPARE(canonicalAddress(" 2001:DB8:0::0001 "), QString("2001:db8::1"));
        QCOMPARE(canonicalAddress("127.0.0.1"), QString());
        QCOMPARE(canonicalAddress("example.com"), QString());
        QCOMPARE(canonicalAddress(""), QString());
    }

    void messagesAreLoggedAndComeBack() {
        Fixture f;
        {
            Backend backend(f.options);
            ping(backend, "hello <b>there</b>");
            ping(backend, {}, 9);
            QCOMPARE(backend.unread(), 1);
            QCOMPARE(backend.chats()->rowCount(), 2);
            QCOMPARE(backend.chats()->at(0)->address(), QString("2001::9"));
            QCOMPARE(backend.send(backend.chats()->find("2001::7"), "hi"), QString());
            QCOMPARE(backend.chats()->at(0)->address(), QString("2001::7"));
        }
        const QByteArray log = read(f.options.dataDirectory + "/logs/2001::7.log");
        QCOMPARE(log.count('\n'), 2);
        QVERIFY(log.contains(" < hello <b>there</b>\n"));
        QVERIFY(log.endsWith(" > hi\n"));
        // A ping without a message is shown, not logged.
        QVERIFY(!QFile::exists(f.options.dataDirectory + "/logs/2001::9.log"));

        Backend again(f.options);
        QCOMPARE(again.chats()->rowCount(), 1);
        QCOMPARE(messageAt(again.chats()->at(0), 0), QString("hi"));
        QCOMPARE(messageAt(again.chats()->at(0), 1), QString("hello <b>there</b>"));
        QCOMPARE(again.unread(), 0);
    }

    void repeatedPingsAreOneLine() {
        Fixture f;
        Backend backend(f.options);
        for (int i = 0; i < 5; ++i)
            ping(backend, {});
        Chat *chat = backend.chats()->at(0);
        QCOMPARE(chat->messages()->rowCount(), 1);
        QCOMPARE(messageAt(chat, 0, MessageModel::PingsRole), QString("5"));
    }

    void theLogStopsAtItsLimit() {
        Fixture f;
        QVERIFY(write(f.options.configFile, "log_limit=3\n"));
        {
            Backend backend(f.options);
            QSignalSpy full(&backend, &Backend::logFullChanged);
            for (int i = 0; i < 5; ++i)
                ping(backend, "again");
            QCOMPARE(full.count(), 1);
            QCOMPARE(backend.chats()->at(0)->messages()->rowCount(), 5);
        }
        QCOMPARE(lines(f.options.dataDirectory + "/logs/2001::7.log"), 3);
        QVERIFY(Backend(f.options).logFull());
        QTemporaryDir fresh;
        f.options.configFile = fresh.filePath("config.ini");
        QCOMPARE(Backend(f.options).logLimit(), 4096);
    }

    void longMessagesAreSplit() {
        Fixture f;
        Backend backend(f.options);
        QVERIFY(backend.openAddress("2001::7"));
        QCOMPARE(backend.send(backend.current(), QString(600, 'a')), QString());
        QCOMPARE(f.sent.size(), 3);
        QCOMPARE(f.sent[0].second.size(), 280);
        QCOMPARE(f.sent[2].second.size(), 40);
    }

    void whatCannotBeSentStays() {
        Fixture f;
        Backend backend(f.options);
        QVERIFY(!backend.openAddress("nonsense"));
        QVERIFY(backend.openAddress("2001::7"));
        QCOMPARE(backend.send(backend.current(), "blåbær"), QString("blåbær"));
        QCOMPARE(backend.current()->problem(), QString("ascii"));
        f.sendError = ENETUNREACH;
        QCOMPARE(backend.send(backend.current(), "hello"), QString("hello"));
        QCOMPARE(backend.current()->problem(), QString("send"));
        QCOMPARE(backend.current()->messages()->rowCount(), 0);
        f.sendError = 0;
        QCOMPARE(backend.send(backend.current(), "hello"), QString());
        QCOMPARE(backend.current()->problem(), QString());
    }

    void namesAreKept() {
        Fixture f;
        {
            Backend backend(f.options);
            QVERIFY(backend.openAddress("2001::7"));
            QVERIFY(!backend.rename(backend.current(), QString(48, 'a')));
            QVERIFY(!backend.rename(backend.current(), "Søren"));
            QVERIFY(backend.rename(backend.current(), QString(47, 'a')));
            QVERIFY(backend.rename(backend.current(), "bro@work"));
        }
        QCOMPARE(read(f.options.dataDirectory + "/names"), QByteArray("bro@work@2001::7\n"));
        Backend again(f.options);
        QCOMPARE(again.current()->title(), QString("bro@work"));
        QVERIFY(again.rename(again.current(), ""));
        QCOMPARE(again.current()->title(), QString("2001::7"));
    }

    void namesAreImportedAndExported() {
        Fixture f;
        Backend backend(f.options);
        QVERIFY(backend.openAddress("2001::1"));
        const QString file = f.dir.filePath("in.txt");
        QVERIFY(write(file, "alice@2001:0::1\r\nbob@2001::2\n\n@2001::3\nnobody\ncarol@10.0.0.1\n"));
        backend.importFrom(QUrl::fromLocalFile(file));
        QCOMPARE(backend.notice().value("added").toInt(), 2);
        QCOMPARE(backend.notice().value("skipped").toInt(), 3);
        QCOMPARE(backend.current()->name(), QString("alice"));
        const QString out = f.dir.filePath("out.txt");
        backend.exportTo(QUrl::fromLocalFile(out));
        QCOMPARE(read(out), QByteArray("alice@2001::1\nbob@2001::2\n"));
        backend.exportTo(QUrl::fromLocalFile(f.dir.filePath("missing/out.txt")));
        QCOMPARE(backend.notice().value("code").toString(), QString("export"));
    }

    void aFloodOfAddressesForgetsStrangersOnly() {
        Fixture f;
        Backend backend(f.options);
        ping(backend, {}, 1);
        QVERIFY(backend.rename(backend.chats()->find("2001::1"), "friend"));
        ping(backend, {}, 2);
        backend.setCurrent(backend.chats()->find("2001::2"));
        for (int i = 3; i < 800; ++i)
            ping(backend, {}, i);
        QCOMPARE(backend.chats()->rowCount(), 512);
        QVERIFY(backend.chats()->find("2001::1"));
        QVERIFY(backend.chats()->find("2001::2"));
        QVERIFY(!backend.chats()->find("2001::3"));
    }

    void newsIsReadOutInTurn() {
        Fixture f;
        const QString heard = f.dir.filePath("heard");
        f.options.speechCommand = QStringList{script(f.dir.filePath("speak"), "cat >> '" + heard.toUtf8() + "'\n")};
        Backend backend(f.options);
        QSignalSpy sounds(backend.announcer(), &Announcer::soundWanted);
        ping(backend, "$(reboot); --help");
        QVERIFY(backend.announcer()->showing());
        QCOMPARE(backend.announcer()->who(), QString("2001::7"));
        QVERIFY(backend.rename(backend.current(), "bro"));
        ping(backend, "second");
        QCOMPARE(backend.announcer()->text(), QString("$(reboot); --help"));
        QTRY_COMPARE(backend.announcer()->text(), QString("second"));
        QTRY_VERIFY(!backend.announcer()->showing());
        QCOMPARE(read(heard), QByteArray("$(reboot); --help\nbro. second\n"));
        QCOMPARE(sounds.count(), 2);
    }

    void settingsQuietTheNews() {
        Fixture f;
        {
            Backend backend(f.options);
            backend.setBanner(false);
            backend.setSound(false);
            backend.setSpeech(false);
            ping(backend, "psst");
            QVERIFY(!backend.announcer()->showing());
            QCOMPARE(backend.unread(), 1);
        }
        Backend again(f.options);
        QVERIFY(!again.banner() && !again.sound() && !again.speech());
    }

    void theListenerIsFollowed() {
        QTemporaryDir dir;
        // Two records in one go, the second arriving in pieces.
        PingRecord hello{}, record{};
        hello.size = PingHello;
        record.size = record.textLength = 5;
        const QByteArray bytes = QByteArray(reinterpret_cast<char *>(&hello), sizeof(hello))
                               + QByteArray(reinterpret_cast<char *>(&record), sizeof(record)) + "hello";
        const QByteArray at = dir.path().toUtf8();
        QVERIFY(write(dir.filePath("a"), bytes.left(50)));
        QVERIFY(write(dir.filePath("b"), bytes.mid(50)));
        Capture capture(script(dir.filePath("listen"), "cat '" + at + "/a'; sleep .1; cat '" + at + "/b'; read; exit 0\n"));
        QByteArray text;
        connect(&capture, &Capture::received, this, [&](const PingRecord &, const QByteArray &t) { text = t; });
        capture.start();
        QTRY_COMPARE(capture.state(), QString("listening"));
        QTRY_COMPARE(text, QByteArray("hello"));

        Capture denied(script(dir.filePath("denied"), "exit 2\n"));
        denied.start();
        QTRY_COMPARE(denied.state(), QString("permission"));
        Capture missing(dir.filePath("nothing"));
        missing.start();
        QTRY_COMPARE(missing.state(), QString("missing"));
    }

    void soundsAreAudibleAndDoNotClip() {
        for (const auto clip : {Sound::Pong, Sound::BadaBoom}) {
            const std::vector<float> samples = Sound::render(clip);
            const auto [low, high] = std::minmax_element(samples.begin(), samples.end());
            QVERIFY(*high > .3f && *high <= 1 && *low >= -1);
            QVERIFY(std::abs(samples.back()) < .01f);
        }
    }

    void trayIconTurnsRed() {
        Tray tray;
        const QByteArray quiet = tray.pixmaps().first().argb;
        QCOMPARE(quiet.size(), 48 * 48 * 4);
        QCOMPARE(quiet.mid((36 * 48 + 12) * 4, 4), QByteArray("\xff\xff\xff\xff"));
        tray.update(Qt::white, 1);
        QCOMPARE(tray.pixmaps().first().argb.mid((36 * 48 + 12) * 4, 4), QByteArray("\xff\xe5\x19\x2b"));
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Fixture f;
        f.options.speechCommand = QStringList{"true"};
        f.options.holdScale = 1;
        Backend backend(f.options);
        Overlay overlay;

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("overlay", &overlay);
        engine.rootContext()->setContextProperty("startHidden", false);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto type = [&](const char *text) {
            for (const char *c = text; *c; ++c)
                QTest::keyClick(window, *c);
        };
        auto *empty = item(window->contentItem(), "empty");
        QVERIFY(empty && empty->isVisible());

        // Ctrl+N asks for an address, again if it isn't one.
        auto *address = window->findChild<QObject *>("addressDialog");
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier);
        QTRY_VERIFY(address->property("opened").toBool());
        type("nope");
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(window->findChild<QQuickItem *>("addressProblem")->isVisible());
        QTRY_VERIFY(address->property("opened").toBool());
        window->findChild<QQuickItem *>("addressField")->setProperty("text", "");
        type("2001::7");
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!address->property("visible").toBool());
        QVERIFY(backend.current());
        QVERIFY(!empty->isVisible());

        // What is typed is sent, and shown as plain text.
        type("<b>hi</b>");
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(f.sent.size(), 1);
        QCOMPARE(f.sent[0].second, QByteArray("<b>hi</b>"));
        QCOMPARE(item(window->contentItem(), "messageField")->property("text").toString(), QString());

        // Ctrl+R names the chat.
        auto *rename = window->findChild<QObject *>("renameDialog");
        QTest::keyClick(window, Qt::Key_R, Qt::ControlModifier);
        QTRY_VERIFY(rename->property("opened").toBool());
        type("bro");
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!rename->property("visible").toBool());
        QCOMPARE(item(window->contentItem(), "chatTitle")->property("text").toString(), QString("bro"));

        // The chat being looked at is read right away, another one isn't.
        ping(backend, "<img src='http://example.com'>");
        QCOMPARE(backend.unread(), 0);
        ping(backend, "over here", 9);
        QCOMPARE(backend.unread(), 1);
        QTest::keyClick(window, Qt::Key_Up, Qt::ControlModifier);
        QCOMPARE(backend.current()->address(), QString("2001::9"));
        QCOMPARE(backend.unread(), 0);

        // The banner shows the first of the two, and a click opens its chat.
        QQuickWindow *banner = nullptr;
        auto findBanner = [&] {
            for (QWindow *w : QGuiApplication::allWindows())
                if (w->objectName() == "banner" && w->isVisible())
                    banner = qobject_cast<QQuickWindow *>(w);
            return banner;
        };
        QTRY_VERIFY(findBanner());
        auto *text = item(banner->contentItem(), "bannerText");
        QCOMPARE(text->property("text").toString(), QString("<img src='http://example.com'>"));
        QCOMPARE(text->property("textFormat").toInt(), int(Qt::PlainText));
        if (const QString shot = qEnvironmentVariable("QTECHBRYO_BANNER"); !shot.isEmpty())
            banner->grabWindow().save(shot);
        QTest::mouseClick(banner, Qt::LeftButton, {}, QPoint(200, 80));
        QCOMPARE(backend.current()->title(), QString("bro"));
        QCOMPARE(backend.announcer()->text(), QString("over here"));
        backend.announcer()->dismiss();
        QVERIFY(!backend.announcer()->showing());

        // Ctrl+O gives the chat a window of its own, once.
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTest::keyClick(window, Qt::Key_O, Qt::ControlModifier);
        QVERIFY(backend.current()->detached());
        QQuickWindow *own = nullptr;
        for (QWindow *w : QGuiApplication::allWindows())
            if (w != window && w->isVisible() && w->title() == "bro")
                own = qobject_cast<QQuickWindow *>(w);
        QVERIFY(own);
        own->close();
        QTRY_VERIFY(!backend.current()->detached());
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, Qt::Key_F1);
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        // Closed to the tray, and back again.
        QTest::keyClick(window, Qt::Key_W, Qt::ControlModifier);
        QTRY_VERIFY(!window->isVisible());
        emit backend.windowWanted();
        QTRY_VERIFY(window->isVisible());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(QtechbryoTests)
#include "qtechbryo_tests.moc"
