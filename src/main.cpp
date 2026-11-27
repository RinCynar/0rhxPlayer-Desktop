#include <QApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlProperty>
#include <QFontDatabase>
#include <QFont>
#include <QIcon>
#include <QDir>
#include <QFileInfo>
#include <QDebug>

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QStandardPaths>
#include <QTextStream>
#include <QSystemTrayIcon>
#include <QMenu>
#include <QAction>
#include <QTranslator>
#include <QPointer>
#include <QTimer>
#include <QPixmapCache>
#include <QElapsedTimer>
#include <QImage>
#include <QBuffer>
#include <QEventLoop>
#include <QPainter>
#include <QQuickItem>
#include <QUrl>
#include "core/PathManager.h"
#include "audio/AudioEngine.h"
#include "ui/SvgIcon.h"
#include "ui/RoundedImage.h"
#include "library/LibraryManager.h"
#include "config/ConfigManager.h"
#include "plugin/PluginManager.h"
#include "plugin/PluginTaskModel.h"
#include "model/TrackModel.h"
#include "model/AlbumModel.h"
#include "model/LyricModel.h"

#include <QQuickWindow>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <QAbstractNativeEventFilter>

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

#ifndef DWMWCP_ROUND
enum DWM_WINDOW_CORNER_PREFERENCE {
    DWMWCP_DEFAULT = 0,
    DWMWCP_DONOTROUND = 1,
    DWMWCP_ROUND = 2,
    DWMWCP_ROUNDSMALL = 3
};
#endif

class FramelessNativeFilter : public QAbstractNativeEventFilter {
public:
    explicit FramelessNativeFilter(HWND hwnd) : m_hwnd(hwnd) {}

    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override {
        if (eventType.startsWith("windows_")) {
            MSG *msg = static_cast<MSG*>(message);
            if (msg->hwnd == m_hwnd && msg->message == WM_NCCALCSIZE) {
                if (msg->wParam == TRUE) {
                    *result = 0;
                    return true;
                }
            }
        }
        return false;
    }
private:
    HWND m_hwnd;
};
#endif

void customLogHandler(QtMsgType type, const QMessageLogContext &context, const QString &msg)
{
    Q_UNUSED(type);
    Q_UNUSED(context);
    static QFile logFile;
    if (!logFile.isOpen()) {
        QString logPath = PathManager::instance()->appLogFile();
        QFileInfo fi(logPath);
        QDir().mkpath(fi.dir().absolutePath());
        logFile.setFileName(logPath);
        logFile.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
    }
    if (logFile.isOpen()) {
        QTextStream out(&logFile);
        out << msg << "\n";
        out.flush();
    }
    fprintf(stderr, "%s\n", qPrintable(msg));
    fflush(stderr);
}

struct BootStage {
    QString name;
    qint64 startMs;
    qint64 durationMs;
};

class BootProfiler {
public:
    static BootProfiler& instance() {
        static BootProfiler s_instance;
        return s_instance;
    }

    void start() {
        m_timer.start();
        m_lastMark = 0;
    }

    void mark(const QString &stageName) {
        qint64 now = m_timer.elapsed();
        qint64 duration = now - m_lastMark;
        m_stages.append({ stageName, m_lastMark, duration });
        m_lastMark = now;
        qInfo().noquote() << QString("[BootProfiler] +%1 ms (Total: %2 ms) -> %3")
            .arg(duration, 4)
            .arg(now, 5)
            .arg(stageName);
    }

    qint64 totalElapsed() const {
        return m_timer.elapsed();
    }

    void dumpReport() {
        if (m_dumped) return;
        m_dumped = true;
        qint64 total = m_timer.elapsed();
        QString report;
        report += "\n=======================================================\n";
        report += "               COLD BOOT PROFILER REPORT               \n";
        report += "=======================================================\n";
        report += QString("%1 | %2 | %3\n")
            .arg("Stage", -40)
            .arg("Duration", 10)
            .arg("Cumulative", 10);
        report += "-------------------------------------------------------\n";
        for (const auto &stage : m_stages) {
            report += QString("%1 | %2 ms | %3 ms%4\n")
                .arg(stage.name, -40)
                .arg(QString::number(stage.durationMs), 7)
                .arg(QString::number(stage.startMs + stage.durationMs), 7)
                .arg(stage.durationMs >= 20 ? "  [!] >=20ms" : "");
        }
        report += "-------------------------------------------------------\n";
        report += QString("%1 | %2 ms\n")
            .arg("Total Time to First Frame", -40)
            .arg(QString::number(total), 7);
        report += "=======================================================\n";
        qInfo().noquote() << report;

        QString outLog = QDir::currentPath() + "/build/boot_profile.log";
        QFile f(outLog);
        if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QTextStream ts(&f);
            ts << report;
            f.close();
        }
    }

    const QList<BootStage>& stages() const { return m_stages; }

private:
    QElapsedTimer m_timer;
    qint64 m_lastMark = 0;
    QList<BootStage> m_stages;
    bool m_dumped = false;
};

int main(int argc, char *argv[])
{
    BootProfiler::instance().start();
#if defined(_WIN32)
    // On Windows with Direct3D11, Qt Quick's default threaded render loop
    // fails to throttle when the window is occluded/minimized (DXGI_STATUS_OCCLUDED),
    // causing a 23% GPU spin loop and deadlocking GUI event queues on memory trim.
    // Switching to the basic render loop binds rendering to WM_PAINT on the main thread,
    // dropping GPU to 0.0% when occluded/minimized and preventing deadlocks.
    if (qEnvironmentVariableIsEmpty("QSG_RENDER_LOOP")) {
        qputenv("QSG_RENDER_LOOP", "basic");
    }
#endif
    BootProfiler::instance().mark("QSG Render Loop Config");

    // ------------------------------------------------------------------------
    // P37-T5: Lyrics fallback chain test. Runs before QApplication construction
    // because LyricModel is pure QtCore (QAbstractListModel, QFile,
    // QXmlStreamReader) and needs no GUI, window, or audio subsystem. This also
    // avoids the GUI platform plugin, which can hang in headless environments.
    // Resolves: embedded word/line -> embedded TTML -> same-name external LRC
    // -> explicit no-lyrics, and verifies precedence and malformed handling.
    // ------------------------------------------------------------------------
    bool hasT5Arg = false;
    for (int i = 1; i < argc; ++i) {
        if (QString::fromLocal8Bit(argv[i]) == QLatin1String("--test-p37-t5")) {
            hasT5Arg = true;
            break;
        }
    }
    if (hasT5Arg) {
        fprintf(stderr, "=== Testing P37-T5: Lyrics Fallback Chain ===\n"); fflush(stderr);

        bool pass = true;
        auto fail = [&](const QString &msg) {
            fprintf(stderr, "[Test-P37-T5] %s\n", qPrintable(msg)); fflush(stderr);
            pass = false;
        };

        const QString tempDir = QDir::tempPath() + QStringLiteral("/p37_t5_lyrics");
        QDir().mkpath(tempDir);

        // Build a minimal ID3v2.3 file carrying a USLT tag with the given text.
        auto buildId3UsltFile = [](const QString &text) -> QByteArray {
            QByteArray payload;
            payload.append(static_cast<char>(0x00)); // encoding: ISO-1 Latin1
            payload.append("eng"); // language code
            payload.append(static_cast<char>(0x00)); // empty description (null-terminated)
            payload.append(text.toLatin1());

            QByteArray frame;
            frame.append("USLT");
            const qint64 sz = payload.size();
            frame.append(static_cast<char>((sz >> 24) & 0xFF));
            frame.append(static_cast<char>((sz >> 16) & 0xFF));
            frame.append(static_cast<char>((sz >> 8) & 0xFF));
            frame.append(static_cast<char>(sz & 0xFF));
            frame.append(static_cast<char>(0x00)); // flags
            frame.append(static_cast<char>(0x00));
            frame.append(payload);

            const qint64 tagSize = frame.size();
            QByteArray header;
            header.append("ID3");
            header.append(static_cast<char>(0x03)); // version 2.3
            header.append(static_cast<char>(0x00));
            header.append(static_cast<char>(0x00)); // flags
            header.append(static_cast<char>((tagSize >> 21) & 0x7F));
            header.append(static_cast<char>((tagSize >> 14) & 0x7F));
            header.append(static_cast<char>((tagSize >> 7) & 0x7F));
            header.append(static_cast<char>(tagSize & 0x7F));

            QByteArray data = header + frame;
            data.append(static_cast<char>(0xFF)); // plausible MPEG frame
            data.append(static_cast<char>(0xFB));
            data.append(static_cast<char>(0x90));
            data.append(static_cast<char>(0x00));
            return data;
        };

        auto writeFile = [](const QString &path, const QByteArray &bytes) {
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly)) return false;
            f.write(bytes);
            return true;
        };

        LyricModel model;

        // 1. Embedded word/line lyrics (ID3 USLT carrying LRC word timing).
        {
            const QString lrc = QStringLiteral("[00:01.00]hello <00:01.20>world\n[00:03.00]foo <00:03.20>bar\n");
            const QString path = tempDir + "/embedded_word.mp3";
            if (!writeFile(path, buildId3UsltFile(lrc))) {
                fail("Test1: cannot write fixture");
            } else {
                model.loadLyrics(path);
                if (!model.hasLyrics()) {
                    fail("Test1: embedded word/line lyrics not detected");
                } else {
                    if (model.count() != 2) fail(QStringLiteral("Test1: expected 2 lines, got") + QString::number(model.count()));
                    if (!model.hasWords(0)) fail("Test1: line 0 should have word timing");
                    if (model.fromExternalFallback()) fail("Test1: must not be reported as external fallback");
                }
            }
        }

        // 2. Embedded TTML (raw TTML bytes in the file).
        {
            const QString ttml = QStringLiteral(
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                "<tt xmlns=\"http://www.w3.org/ns/ttml\" frameRate=\"25\">"
                "<body><div>"
                "<p begin=\"00:00:01.000\" end=\"00:00:04.000\">hello <s begin=\"00:00:01.200\" end=\"00:00:01.600\">world</s></p>"
                "<p begin=\"00:00:05.000\" end=\"00:00:08.000\">foo <s begin=\"00:00:05.200\" end=\"00:00:05.600\">bar</s></p>"
                "</div></body></tt>");
            const QString path = tempDir + "/embedded_ttml.m4a";
            if (!writeFile(path, ttml.toUtf8())) {
                fail("Test2: cannot write fixture");
            } else {
                model.loadLyrics(path);
                if (!model.hasLyrics()) {
                    fail("Test2: embedded TTML not detected");
                } else {
                    if (model.count() != 2) fail(QStringLiteral("Test2: expected 2 lines, got") + QString::number(model.count()));
                    if (!model.hasWords(0)) fail("Test2: line 0 should have word timing");
                    if (model.fromExternalFallback()) fail("Test2: must not be reported as external fallback");
                }
            }
        }

        // 3. Precedence: embedded word/line beats same-name external LRC.
        {
            const QString embedded = QStringLiteral("[00:01.00]embedded alpha\n[00:02.00]embedded beta\n");
            const QString external = QStringLiteral("[00:00.00]external line\n");
            const QString base = tempDir + "/prec_word";
            writeFile(base + ".mp3", buildId3UsltFile(embedded));
            writeFile(base + ".lrc", external.toUtf8());

            model.loadLyrics(base + ".mp3");
            if (!model.hasLyrics()) {
                fail("Test3: embedded word/line did not win precedence");
            } else {
                const QString text0 = model.data(model.index(0), LyricModel::TextRole).toString();
                if (text0.contains(QStringLiteral("external"))) {
                    fail("Test3: external LRC incorrectly took precedence over embedded");
                } else if (!text0.contains(QStringLiteral("embedded"))) {
                    fail(QStringLiteral("Test3: unexpected line0 text:") + text0);
                }
                if (model.fromExternalFallback()) fail("Test3: embedded source must not be flagged as external fallback");
            }
        }

        // 4. Precedence: embedded TTML beats same-name external LRC.
        {
            const QString ttml = QStringLiteral(
                "<tt frameRate=\"25\"><body><div>"
                "<p begin=\"00:00:01.000\" end=\"00:00:04.000\">embedded ttml alpha</p>"
                "</div></body></tt>");
            const QString external = QStringLiteral("[00:00.00]external line\n");
            const QString base = tempDir + "/prec_ttml";
            writeFile(base + ".m4a", ttml.toUtf8());
            writeFile(base + ".lrc", external.toUtf8());

            model.loadLyrics(base + ".m4a");
            if (!model.hasLyrics()) {
                fail("Test4: embedded TTML did not win precedence");
            } else {
                const QString text0 = model.data(model.index(0), LyricModel::TextRole).toString();
                if (text0.contains(QStringLiteral("external"))) {
                    fail("Test4: external LRC incorrectly took precedence over embedded TTML");
                } else if (!text0.contains(QStringLiteral("embedded ttml"))) {
                    fail(QStringLiteral("Test4: unexpected line0 text:") + text0);
                }
                if (model.fromExternalFallback()) fail("Test4: embedded TTML must not be flagged as external fallback");
            }
        }

        // 5. External LRC fallback when no embedded source exists.
        {
            const QString external = QStringLiteral("[00:01.00]external fallback line\n");
            const QString base = tempDir + "/ext_only";
            writeFile(base + ".flac", QByteArray("NOTAUDIO"));
            writeFile(base + ".lrc", external.toUtf8());

            model.loadLyrics(base + ".flac");
            if (!model.hasLyrics()) {
                fail("Test5: external LRC fallback not used");
            } else {
                if (!model.fromExternalFallback()) fail("Test5: external fallback not flagged");
                const QString text0 = model.data(model.index(0), LyricModel::TextRole).toString();
                if (!text0.contains(QStringLiteral("external fallback"))) {
                    fail(QStringLiteral("Test5: unexpected line0 text:") + text0);
                }
            }
        }

        // 6. Missing external LRC and no embedded source -> no lyrics, no crash.
        {
            const QString base = tempDir + "/no_lyrics";
            writeFile(base + ".flac", QByteArray("NOTAUDIO"));

            model.loadLyrics(base + ".flac");
            if (model.hasLyrics()) fail("Test6: should have no lyrics when sources are absent");
            if (model.count() != 0) fail("Test6: count should be 0 when no lyrics");
        }

        // 7. Malformed embedded ID3 must not crash and falls through.
        {
            const QString base = tempDir + "/malformed_id3";
            QByteArray bad;
            bad.append("ID3");
            bad.append(static_cast<char>(0x03));
            bad.append(static_cast<char>(0x00));
            bad.append(static_cast<char>(0x00));
            bad.append(static_cast<char>(0x00)); // syncsafe tag size 0
            bad.append(static_cast<char>(0x00));
            bad.append(static_cast<char>(0x00));
            bad.append(static_cast<char>(0x00));
            bad.append(QByteArray(8, '\0'));
            writeFile(base + ".mp3", bad);

            model.loadLyrics(base + ".mp3");
            if (model.hasLyrics()) fail("Test7: malformed ID3 should yield no lyrics");
        }

        // 8. Malformed TTML via direct API must not crash.
        {
            model.loadTtmlContent(QStringLiteral("<tt><body><p begin=\"bad\">oops<s"));
            fprintf(stderr, "[Test-P37-T5] malformed TTML parsed without crash, lines: %d\n", model.count()); fflush(stderr);
        }

        // 9. Explicit no-lyrics state after clear.
        {
            model.clear();
            if (model.hasLyrics()) fail("Test9: clear should produce explicit no-lyrics state");
            if (model.count() != 0) fail("Test9: count should be 0 after clear");
        }

        // Cleanup fixtures.
        QDir(tempDir).removeRecursively();

        fprintf(stderr, "=== P37-T5 Lyrics Fallback Chain Test Result: %s ===\n", pass ? "PASSED" : "FAILED"); fflush(stderr);
        return pass ? 0 : 1;
    }

    // High DPI scaling is enabled by default in Qt 6
    QApplication app(argc, argv);
    app.setApplicationName("0rhxPlayer");
    app.setOrganizationName("");
    app.setOrganizationDomain("");
    app.setApplicationVersion("1.2.2");
    app.setWindowIcon(QIcon(":/assets/icons/icon.svg"));
    BootProfiler::instance().mark("QApplication Construction");

    PathManager::instance()->ensureDirsExist();
    qInstallMessageHandler(customLogHandler);
    BootProfiler::instance().mark("PathManager & Dirs Ensure");
    // ------------------------------------------------------------------------
    // Step 2: Load Noto Sans CJK SC / JP fonts and set as default font
    // ------------------------------------------------------------------------
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList fontFiles = {
        "NotoSansSC-Regular.ttf",
        "NotoSansSC-Bold.ttf",
        "NotoSansJP-Regular.ttf",
        "NotoSansJP-Bold.ttf"
    };

    QString loadedPrimaryFamily;
    for (const QString &file : fontFiles) {
        QString candidate = appDir + "/assets/fonts/" + file;
        if (!QFileInfo::exists(candidate)) {
            candidate = QDir::currentPath() + "/assets/fonts/" + file;
        }

        if (QFileInfo::exists(candidate)) {
            int id = QFontDatabase::addApplicationFont(candidate);
            if (id != -1) {
                const QStringList families = QFontDatabase::applicationFontFamilies(id);
                qDebug() << "[Font] Successfully registered font:" << candidate << "families:" << families;
                if (loadedPrimaryFamily.isEmpty() && !families.isEmpty()) {
                    loadedPrimaryFamily = families.first();
                }
            } else {
                qWarning() << "[Font] Failed to register font:" << candidate;
            }
        } else {
            qWarning() << "[Font] Font file not found at:" << candidate;
        }
    }

    QFont appFont(loadedPrimaryFamily.isEmpty() ? "Noto Sans SC" : loadedPrimaryFamily);
    appFont.setFamilies({ "Noto Sans SC", "Noto Sans JP", "Noto Sans CJK SC", "Noto Sans", "Segoe UI", "sans-serif" });
    appFont.setPixelSize(14);
    QGuiApplication::setFont(appFont);
    qDebug() << "[Font] Application default font set to:" << appFont.families();
    BootProfiler::instance().mark("Font Database Registration");

    // ------------------------------------------------------------------------
    // Core Singletons Initialization (Non-blocking Facades)
    // ------------------------------------------------------------------------
    auto *audioEng = AudioEngine::instance();
    BootProfiler::instance().mark("AudioEngine Singleton Init");

    auto *libMgr = LibraryManager::instance();
    BootProfiler::instance().mark("LibraryManager Singleton Init");

    auto *cfgMgr = ConfigManager::instance();
    BootProfiler::instance().mark("ConfigManager Singleton Init");

    auto *pluginMgr = PluginManager::instance();
    BootProfiler::instance().mark("PluginManager Singleton Init");

    // Fast-path awaken audio hardware if an audio file was directly supplied via CLI
    for (int i = 1; i < argc; ++i) {
        QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg.endsWith(".flac", Qt::CaseInsensitive) ||
            arg.endsWith(".mp3", Qt::CaseInsensitive) ||
            arg.endsWith(".wav", Qt::CaseInsensitive) ||
            arg.endsWith(".ogg", Qt::CaseInsensitive) ||
            arg.endsWith(".m4a", Qt::CaseInsensitive)) {
            AudioEngine::instance()->prewarm();
            break;
        }
    }

    // ------------------------------------------------------------------------
    // Step 5: Register native AudioEngine & LibraryManager singletons to QML
    qmlRegisterSingletonInstance("rhx.core", 1, 0, "PathManager", PathManager::instance());
    qmlRegisterSingletonInstance("rhx.audio", 1, 0, "AudioEngine", AudioEngine::instance());
    qmlRegisterSingletonInstance("rhx.library", 1, 0, "LibraryManager", LibraryManager::instance());
    qmlRegisterSingletonInstance("rhx.config", 1, 0, "ConfigManager", ConfigManager::instance());
    qmlRegisterSingletonInstance("rhx.plugin", 1, 0, "PluginManager", PluginManager::instance());
    qmlRegisterType<PluginTaskModel>("rhx.plugin", 1, 0, "PluginTaskModel");
    qmlRegisterType<SvgIcon>("rhx.ui", 1, 0, "SvgIcon");
    qmlRegisterType<RoundedImage>("rhx.ui", 1, 0, "RoundedImage");
    qmlRegisterType<TrackModel>("rhx.model", 1, 0, "TrackModel");
    qmlRegisterType<AlbumModel>("rhx.model", 1, 0, "AlbumModel");
    qmlRegisterType<LyricModel>("rhx.model", 1, 0, "LyricModel");
    qmlRegisterSingletonType(QUrl(QStringLiteral("qrc:/src/qml/Theme.qml")), "rhx.theme", 1, 0, "Theme");
    qmlRegisterSingletonType(QUrl(QStringLiteral("qrc:/src/qml/I18n.qml")), "rhx.i18n", 1, 0, "I18n");
    BootProfiler::instance().mark("QML Types & Singletons Registration");

    // ------------------------------------------------------------------------
    // System Tray Management & Application Lifecycle
    // ------------------------------------------------------------------------
    QApplication::setQuitOnLastWindowClosed(!ConfigManager::instance()->systemTray());
    QObject::connect(ConfigManager::instance(), &ConfigManager::systemTrayChanged, []() {
        QApplication::setQuitOnLastWindowClosed(!ConfigManager::instance()->systemTray());
    });

    QSystemTrayIcon *trayIcon = new QSystemTrayIcon(QIcon(":/assets/icons/icon.svg"), &app);
    trayIcon->setToolTip("0rhxPlayer");

    QMenu *trayMenu = new QMenu();
    QAction *restoreAction = trayMenu->addAction(QCoreApplication::translate("TrayMenu", "Show Main Window"));
    trayMenu->addSeparator();
    QAction *playPauseAction = trayMenu->addAction(QCoreApplication::translate("TrayMenu", "Play / Pause"));
    QAction *nextAction = trayMenu->addAction(QCoreApplication::translate("TrayMenu", "Next Track"));
    QAction *prevAction = trayMenu->addAction(QCoreApplication::translate("TrayMenu", "Previous Track"));
    trayMenu->addSeparator();
    QAction *quitAction = trayMenu->addAction(QCoreApplication::translate("TrayMenu", "Exit"));
    trayIcon->setContextMenu(trayMenu);

    auto updateTrayTexts = [restoreAction, playPauseAction, nextAction, prevAction, quitAction]() {
        restoreAction->setText(QCoreApplication::translate("TrayMenu", "Show Main Window"));
        playPauseAction->setText(QCoreApplication::translate("TrayMenu", "Play / Pause"));
        nextAction->setText(QCoreApplication::translate("TrayMenu", "Next Track"));
        prevAction->setText(QCoreApplication::translate("TrayMenu", "Previous Track"));
        quitAction->setText(QCoreApplication::translate("TrayMenu", "Exit"));
    };

    QObject::connect(playPauseAction, &QAction::triggered, []() {
        if (AudioEngine::instance()->playbackState() == AudioEngine::PlaybackState::Playing) {
            AudioEngine::instance()->pause();
        } else {
            AudioEngine::instance()->resume();
        }
    });
    QObject::connect(nextAction, &QAction::triggered, []() {
        AudioEngine::instance()->playNext();
    });
    QObject::connect(prevAction, &QAction::triggered, []() {
        AudioEngine::instance()->playPrevious();
    });
    QObject::connect(quitAction, &QAction::triggered, [&app]() {
        QApplication::quit();
    });

    auto updateTrayVisibility = [trayIcon]() {
        if (ConfigManager::instance()->systemTray()) {
            trayIcon->show();
        } else {
            trayIcon->hide();
        }
    };
    updateTrayVisibility();
    QObject::connect(ConfigManager::instance(), &ConfigManager::systemTrayChanged, updateTrayVisibility);
    BootProfiler::instance().mark("System Tray Setup");

    // ------------------------------------------------------------------------
    // Step 1: Launch QML Application Engine
    // ------------------------------------------------------------------------
    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed,
        &app, []() { QCoreApplication::exit(-1); },
        Qt::QueuedConnection);
    engine.rootContext()->setContextProperty("PathManager", PathManager::instance());

    // ------------------------------------------------------------------------
    // Multi-language Application & Qt Translator with Dynamic Hot Retranslation
    // ------------------------------------------------------------------------
    static QTranslator s_appTranslator;
    static QTranslator s_qtTranslator;

    auto updateAppTranslation = [&app, &engine, updateTrayTexts](const QString &langConfig) {
        QString effectiveLang = (langConfig == "system")
            ? ConfigManager::instance()->effectiveLanguage()
            : langConfig;

        app.removeTranslator(&s_appTranslator);
        app.removeTranslator(&s_qtTranslator);

        QString qmApp;
        QString qmQt;
        if (effectiveLang == "zh") {
            qmApp = "0rhxplayer_zh_CN.qm";
            qmQt = "qt_zh_CN.qm";
        } else if (effectiveLang == "ja") {
            qmApp = "0rhxplayer_ja_JP.qm";
            qmQt = "qt_ja.qm";
        } else {
            qmApp = "";
            qmQt = "qt_en.qm";
        }

        if (!qmApp.isEmpty()) {
            if (s_appTranslator.load(":/translations/" + qmApp) ||
                s_appTranslator.load(QCoreApplication::applicationDirPath() + "/translations/" + qmApp) ||
                s_appTranslator.load(QDir::currentPath() + "/translations/" + qmApp)) {
                app.installTranslator(&s_appTranslator);
                qDebug() << "[I18n] Successfully installed application translator:" << qmApp << "(effective:" << effectiveLang << "config:" << langConfig << ")";
            } else {
                qWarning() << "[I18n] Failed to load application translator:" << qmApp;
            }
        } else {
            qDebug() << "[I18n] Switched to English (built-in source strings). (effective:" << effectiveLang << "config:" << langConfig << ")";
        }

        if (!qmQt.isEmpty()) {
            if (s_qtTranslator.load(QCoreApplication::applicationDirPath() + "/translations/" + qmQt) ||
                s_qtTranslator.load(QDir::currentPath() + "/translations/" + qmQt)) {
                app.installTranslator(&s_qtTranslator);
            }
        }

        updateTrayTexts();
        engine.retranslate();
    };

    updateAppTranslation(ConfigManager::instance()->language());
    QObject::connect(ConfigManager::instance(), &ConfigManager::languageChanged, &app, [updateAppTranslation]() {
        updateAppTranslation(ConfigManager::instance()->language());
    });
    BootProfiler::instance().mark("I18n Translation Setup");

    // Sync initial configuration states
    AudioEngine::instance()->setExclusiveMode(ConfigManager::instance()->audioDriver() == "WASAPI Exclusive");
    BootProfiler::instance().mark("AudioEngine Config Sync");

    engine.load(QUrl(QStringLiteral("qrc:/src/qml/Main.qml")));
    BootProfiler::instance().mark("QQmlApplicationEngine Load Main.qml");

    if (!ConfigManager::instance()->scannedFolders().isEmpty()) {
        QTimer::singleShot(100, []() {
            LibraryManager::instance()->scanFolders(ConfigManager::instance()->scannedFolders());
        });
    }

    QPointer<QQuickWindow> mainWindow = nullptr;
    if (!engine.rootObjects().isEmpty()) {
        mainWindow = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    }

    bool isTestRun = false;
    for (int i = 1; i < argc; ++i) {
        QString arg = QString::fromLocal8Bit(argv[i]);
        if ((arg.contains("--test-") || arg.contains("--demo-")) && !arg.contains("--test-phase19") && !arg.contains("--test-phase32")) {
            isTestRun = true;
            break;
        }
    }

    if (isTestRun) {
        if (mainWindow) {
            mainWindow->setProperty("isTestRun", true);
            QMetaObject::invokeMethod(mainWindow, "loadAllViews");
        }
        LibraryManager::instance()->ensureDataLoaded();
        AudioEngine::instance()->waitForInitialization(3000);
        PluginManager::instance()->initialize();
        QCoreApplication::processEvents();
    }

    if (mainWindow) {
        auto *frameConn = new QMetaObject::Connection();
        *frameConn = QObject::connect(mainWindow, &QQuickWindow::frameSwapped, [frameConn, &app, isTestRun]() {
            QObject::disconnect(*frameConn);
            delete frameConn;
            BootProfiler::instance().mark("First Frame Rendered (frameSwapped)");
            BootProfiler::instance().dumpReport();

            // Asynchronously dispatch background subsystem tasks after first frame display
            if (!isTestRun) {
                LibraryManager::instance()->loadDataAsync();
                AudioEngine::instance()->prewarm();
                PluginManager::instance()->initialize();
            }

            if (app.arguments().contains("--profile-boot") || app.arguments().contains("--benchmark-boot")) {
                QTimer::singleShot(1000, &app, []() {
                    QCoreApplication::exit(0);
                });
            }
        });
    }

    if (app.arguments().contains("--profile-boot") || app.arguments().contains("--benchmark-boot")) {
        QTimer::singleShot(6000, &app, []() {
            qWarning() << "[BootProfiler] Benchmark safety timeout reached.";
            BootProfiler::instance().dumpReport();
            QCoreApplication::exit(0);
        });
    }

    QPixmapCache::setCacheLimit(8192); // 8MB pixmap cache bound

    auto trimDeepMemory = [&engine](bool trimWorkingSet = false) {
        engine.trimComponentCache();
        QPixmapCache::clear();
        RoundedImage::trimCache();
#if defined(_WIN32)
        if (trimWorkingSet) {
            SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
        }
#endif
    };

    QObject::connect(ConfigManager::instance(), &ConfigManager::trimMemoryRequested, &app, [&engine]() {
        engine.trimComponentCache();
    });

    // Settle working set after startup burst (font loading, D3D pipeline, initial QML compilation)
    QTimer::singleShot(2500, [trimDeepMemory]() {
        trimDeepMemory(true);
    });

    // After library scanning finishes, purge compilation and image caches
    QObject::connect(LibraryManager::instance(), &LibraryManager::isScanningChanged, &app, [trimDeepMemory]() {
        if (!LibraryManager::instance()->isScanning()) {
            QTimer::singleShot(500, [trimDeepMemory]() {
                trimDeepMemory(true);
            });
        }
    });

    if (mainWindow) {
        QObject::connect(mainWindow, &QWindow::visibilityChanged, &app, [mainWindow, trimDeepMemory](QWindow::Visibility v) {
            if (v == QWindow::Minimized || v == QWindow::Hidden) {
                mainWindow->releaseResources();
                trimDeepMemory(true);
            } else if (v == QWindow::Windowed || v == QWindow::Maximized) {
                mainWindow->requestUpdate();
            }
        });
    }

    // Periodic idle component cache trim every 15 seconds to keep baseline RAM low
    QTimer *idleTrimTimer = new QTimer(&app);
    idleTrimTimer->setInterval(15000);
    QObject::connect(idleTrimTimer, &QTimer::timeout, [&app, mainWindow, trimDeepMemory]() {
        if (!LibraryManager::instance()->isScanning()) {
            bool isBg = !mainWindow || mainWindow->visibility() == QWindow::Minimized || mainWindow->visibility() == QWindow::Hidden;
            trimDeepMemory(isBg);
        }
    });
    idleTrimTimer->start();

    if (mainWindow && app.arguments().contains("--tab-settings")) {
        mainWindow->setProperty("currentTab", "settings");
    }

    if (mainWindow && app.arguments().contains("--tab-library")) {
        mainWindow->setProperty("currentTab", "library");
    }

    if (mainWindow && app.arguments().contains("--tab-search")) {
        mainWindow->setProperty("currentTab", "search");
    }

    if (mainWindow && app.arguments().contains("--tab-queue")) {
        mainWindow->setProperty("currentTab", "queue");
    }

    if (mainWindow && (app.arguments().contains("--tab-plugins") || app.arguments().contains("--tab-plugin"))) {
        mainWindow->setProperty("currentTab", "home");
    }

    if (app.arguments().contains("--demo-library")) {
        TrackItem t1;
        t1.path = "C:/Music/Alpha.flac";
        t1.title = "7 Days to Know";
        t1.artist = "thom";
        t1.album = "7 Days to Know";
        t1.durationMs = 208000;
        t1.format = "FLAC";
        t1.bitrateKbps = 940;
        t1.fileSizeBytes = 25000000;

        TrackItem t2;
        t2.path = "C:/Music/Beta.mp3";
        t2.title = "Sayonara Hatsukoi (feat. Megurine Luka)";
        t2.artist = "crafTUNER/å·¡éŸ³ãƒ«ã‚«";
        t2.album = "Azuressence";
        t2.durationMs = 203000;
        t2.format = "MP3";
        t2.bitrateKbps = 320;
        t2.fileSizeBytes = 8100000;

        TrackItem t3;
        t3.path = "C:/Music/Gamma.flac";
        t3.title = "Shelter";
        t3.artist = "Porter Robinson & Madeon";
        t3.album = "Shelter";
        t3.durationMs = 218000;
        t3.format = "FLAC";
        t3.bitrateKbps = 1010;
        t3.fileSizeBytes = 28000000;

        TrackItem t4;
        t4.path = "C:/Music/Delta.flac";
        t4.title = "World.Execute (Me);";
        t4.artist = "Mili";
        t4.album = "Miracle Milk";
        t4.durationMs = 211000;
        t4.format = "FLAC";
        t4.bitrateKbps = 980;
        TrackItem t5;
        t5.path = "C:/Music/Epsilon.flac";
        t5.title = "Ghost City Tokyo";
        t5.artist = "Ayase";
        t5.album = "Ghost City Tokyo";
        t5.durationMs = 195000;
        t5.format = "FLAC";
        t5.bitrateKbps = 950;
        t5.fileSizeBytes = 24000000;

        TrackItem t6;
        t6.path = "C:/Music/Zeta.flac";
        t6.title = "Yoru ni Kakeru";
        t6.artist = "YOASOBI";
        t6.album = "THE BOOK";
        t6.durationMs = 261000;
        t6.format = "FLAC";
        t6.bitrateKbps = 1020;
        t6.fileSizeBytes = 32000000;

        TrackItem t7;
        t7.path = "C:/Music/Eta.flac";
        t7.title = "Tracing A Dream";
        t7.artist = "YOASOBI";
        t7.album = "THE BOOK";
        t7.durationMs = 242000;
        t7.format = "FLAC";
        t7.bitrateKbps = 990;
        t7.fileSizeBytes = 29000000;

        TrackItem t8;
        t8.path = "C:/Music/Theta.flac";
        t8.title = "Tabun";
        t8.artist = "YOASOBI";
        t8.album = "THE BOOK";
        t8.durationMs = 258000;
        t8.format = "FLAC";
        t8.bitrateKbps = 960;
        t8.fileSizeBytes = 30000000;

        LibraryManager::instance()->setLibraryTracks({t1, t2, t3, t4, t5, t6, t7, t8});
    }

    if (mainWindow && app.arguments().contains("--demo-artist")) {
        QObject *libView = mainWindow->findChild<QObject*>("libraryView");
        if (libView) {
            libView->setProperty("currentTab", "artists");
            LibraryManager::instance()->filterTracksByArtist("thom");
            QVariantMap group;
            group["type"] = "artist";
            group["name"] = "thom";
            group["subTitle"] = "1 Track";
            group["coverUrl"] = "";
            libView->setProperty("selectedGroup", group);
        }
    }

    if (mainWindow && app.arguments().contains("--demo-folders")) {
        QObject *libView = mainWindow->findChild<QObject*>("libraryView");
        if (libView) {
            libView->setProperty("currentTab", "folders");
            libView->setProperty("viewMode", "grid");
        }
    }

    if (mainWindow && app.arguments().contains("--demo-artists-tab")) {
        QObject *libView = mainWindow->findChild<QObject*>("libraryView");
        if (libView) {
            libView->setProperty("currentTab", "artists");
            libView->setProperty("viewMode", "grid");
        }
    }

    if (mainWindow && app.arguments().contains("--demo-albums")) {
        QObject *libView = mainWindow->findChild<QObject*>("libraryView");
        if (libView) {
            libView->setProperty("currentTab", "albums");
            libView->setProperty("viewMode", "list");
        }
    }

    if (mainWindow && app.arguments().contains("--demo-albums-grid")) {
        QObject *libView = mainWindow->findChild<QObject*>("libraryView");
        if (libView) {
            libView->setProperty("currentTab", "albums");
            libView->setProperty("viewMode", "grid");
        }
    }

    if (mainWindow && app.arguments().contains("--demo-grid")) {
        QObject *libView = mainWindow->findChild<QObject*>("libraryView");
        if (libView) {
            libView->setProperty("viewMode", "grid");
        }
    }

    if (mainWindow && app.arguments().contains("--demo-queue")) {
        mainWindow->setProperty("currentTab", "queue");
        TrackItem t1;
        t1.path = "C:/Music/Alpha.flac";
        t1.title = "7 Days to Know";
        t1.artist = "thom";
        t1.album = "7 Days to Know";
        t1.durationMs = 208000;
        t1.format = "FLAC";

        TrackItem t2;
        t2.path = "C:/Music/Beta.mp3";
        t2.title = "Sayonara Hatsukoi (feat. Megurine Luka)";
        t2.artist = "crafTUNER/å·¡éŸ³ãƒ«ã‚«";
        t2.album = "Azuressence";
        t2.durationMs = 203000;
        t2.format = "MP3";

        TrackItem t3;
        t3.path = "C:/Music/Gamma.flac";
        t3.title = "Shelter";
        t3.artist = "Porter Robinson & Madeon";
        t3.album = "Shelter";
        t3.durationMs = 218000;
        t3.format = "FLAC";

        TrackItem t4;
        t4.path = "C:/Music/Delta.flac";
        t4.title = "World.Execute (Me);";
        t4.artist = "Mili";
        t4.album = "Miracle Milk";
        t4.durationMs = 211000;
        t4.format = "FLAC";

        TrackItem t5;
        t5.path = "C:/Music/Epsilon.flac";
        t5.title = "Ghost City Tokyo";
        t5.artist = "Ayase";
        t5.album = "Ghost City Tokyo";
        t5.durationMs = 195000;
        t5.format = "FLAC";

        LibraryManager::instance()->setLibraryTracks({t1, t2, t3, t4, t5});
        AudioEngine::instance()->setPlaylist({t1.path, t2.path, t3.path, t4.path, t5.path}, 1);
    }

    if (mainWindow && app.arguments().contains("--demo-nav-dialog")) {
        QObject *dialog = mainWindow->findChild<QObject*>("navCustomDialog");
        if (dialog) {
            dialog->setProperty("isOpen", true);
        }
    }

    if (mainWindow && app.arguments().contains("--demo-nowplaying")) {
        mainWindow->setProperty("isNowPlayingOpen", true);
    }

    if (mainWindow && app.arguments().contains("--demo-search")) {
        mainWindow->setProperty("currentTab", "search");
    }

    if (mainWindow && app.arguments().contains("--demo-settings")) {
        mainWindow->setProperty("currentTab", "settings");
    }

    if (mainWindow && app.arguments().contains("--demo-playlist")) {
        mainWindow->setProperty("currentTab", "playlist");
    }

    if (app.arguments().contains("--test-library")) {
        qInfo() << "=== Testing LibraryManager & LibraryView Integration ===";
        bool pass = true;

        QObject *libView = mainWindow ? mainWindow->findChild<QObject*>("libraryView") : nullptr;
        qInfo() << "[Test] libraryView object found:" << (libView != nullptr);
        if (!libView) pass = false;

        LibraryManager *libMgr = LibraryManager::instance();
        qInfo() << "[Test] allTracks model:" << (libMgr->allTracks() != nullptr);
        qInfo() << "[Test] allAlbums model:" << (libMgr->allAlbums() != nullptr);
        qInfo() << "[Test] allArtists model:" << (libMgr->allArtists() != nullptr);
        qInfo() << "[Test] allFolders model:" << (libMgr->allFolders() != nullptr);
        qInfo() << "[Test] filteredTracks model:" << (libMgr->filteredTracks() != nullptr);

        if (!libMgr->allTracks() || !libMgr->allAlbums() || !libMgr->allArtists() ||
            !libMgr->allFolders() || !libMgr->filteredTracks()) {
            pass = false;
        }

        TrackItem t1;
        t1.path = "C:/Music/artist_a/album_1/01.flac";
        t1.title = "Zeta Song";
        t1.artist = "Artist Beta / Artist Gamma";
        t1.album = "Album Omega";
        t1.durationMs = 180000;
        t1.format = "FLAC";
        t1.bitrateKbps = 900;
        t1.fileSizeBytes = 25000000;
        t1.dateAdded = 1000;
        t1.dateModified = 3000;

        TrackItem t2;
        t2.path = "C:/Music/artist_b/album_2/02.mp3";
        t2.title = "Alpha Song";
        t2.artist = "Artist Alpha";
        t2.album = "Album Alpha";
        t2.durationMs = 240000;
        t2.format = "MP3";
        t2.bitrateKbps = 320;
        t2.fileSizeBytes = 8000000;
        t2.dateAdded = 2000;
        t2.dateModified = 1000;

        TrackItem t3;
        t3.path = "C:/Music/artist_a/album_1/03.flac";
        t3.title = "Beta Song";
        t3.artist = "Artist Beta";
        t3.album = "Album Omega";
        t3.durationMs = 120000;
        t3.format = "FLAC";
        t3.bitrateKbps = 1411;
        t3.fileSizeBytes = 40000000;
        t3.dateAdded = 3000;
        t3.dateModified = 2000;

        libMgr->setLibraryTracks({t1, t2, t3});
        qInfo() << "[Test] Track count:" << libMgr->allTracks()->rowCount();
        qInfo() << "[Test] Album count:" << libMgr->allAlbums()->rowCount();
        qInfo() << "[Test] Artist count:" << libMgr->allArtists()->rowCount();
        qInfo() << "[Test] Folder count:" << libMgr->allFolders()->rowCount();

        if (libMgr->allAlbums()->rowCount() != 2) {
            qWarning() << "[Test] Expected 2 albums, got:" << libMgr->allAlbums()->rowCount();
            pass = false;
        }

        if (libMgr->allArtists()->rowCount() != 3) {
            qWarning() << "[Test] Expected 3 artists, got:" << libMgr->allArtists()->rowCount();
            pass = false;
        }

        libMgr->sortTracks("title_asc");
        QString firstTitle = libMgr->allTracks()->tracks().first().title;
        qInfo() << "[Test] Sort tracks by title ASC first:" << firstTitle;
        if (firstTitle != "Alpha Song") pass = false;

        // Test Bitrate sorting
        libMgr->sortTracks("bitrate_desc");
        qInfo() << "[Test] Sort tracks by bitrate DESC first:" << libMgr->allTracks()->tracks().first().title
                << "bitrate:" << libMgr->allTracks()->tracks().first().bitrateKbps;
        if (libMgr->allTracks()->tracks().first().title != "Beta Song") pass = false;

        libMgr->sortTracks("bitrate_asc");
        qInfo() << "[Test] Sort tracks by bitrate ASC first:" << libMgr->allTracks()->tracks().first().title
                << "bitrate:" << libMgr->allTracks()->tracks().first().bitrateKbps;
        if (libMgr->allTracks()->tracks().first().title != "Alpha Song") pass = false;

        // Test File Size sorting
        libMgr->sortTracks("size_desc");
        qInfo() << "[Test] Sort tracks by size DESC first:" << libMgr->allTracks()->tracks().first().title
                << "size:" << libMgr->allTracks()->tracks().first().fileSizeBytes;
        if (libMgr->allTracks()->tracks().first().title != "Beta Song") pass = false;

        libMgr->sortTracks("size_asc");
        qInfo() << "[Test] Sort tracks by size ASC first:" << libMgr->allTracks()->tracks().first().title
                << "size:" << libMgr->allTracks()->tracks().first().fileSizeBytes;
        if (libMgr->allTracks()->tracks().first().title != "Alpha Song") pass = false;

        // Test Date Added sorting
        libMgr->sortTracks("date_added_desc");
        qInfo() << "[Test] Sort tracks by date added DESC first:" << libMgr->allTracks()->tracks().first().title;
        if (libMgr->allTracks()->tracks().first().title != "Beta Song") pass = false;

        libMgr->sortTracks("date_added_asc");
        qInfo() << "[Test] Sort tracks by date added ASC first:" << libMgr->allTracks()->tracks().first().title;
        if (libMgr->allTracks()->tracks().first().title != "Zeta Song") pass = false;

        // Test Date Modified sorting
        libMgr->sortTracks("date_modified_desc");
        qInfo() << "[Test] Sort tracks by date modified DESC first:" << libMgr->allTracks()->tracks().first().title;
        if (libMgr->allTracks()->tracks().first().title != "Zeta Song") pass = false;

        libMgr->sortTracks("date_modified_asc");
        qInfo() << "[Test] Sort tracks by date modified ASC first:" << libMgr->allTracks()->tracks().first().title;
        if (libMgr->allTracks()->tracks().first().title != "Alpha Song") pass = false;

        // Test ViewMode persistence
        ConfigManager::instance()->setLibraryViewMode("grid");
        qInfo() << "[Test] ConfigManager viewMode set to grid:" << (ConfigManager::instance()->libraryViewMode() == "grid");
        if (ConfigManager::instance()->libraryViewMode() != "grid") pass = false;
        ConfigManager::instance()->setLibraryViewMode("list");
        if (ConfigManager::instance()->libraryViewMode() != "list") pass = false;

        // Test Per-Tab ViewMode persistence and tab helpers (CCCC defaults)
        ConfigManager *cfg = ConfigManager::instance();
        cfg->setTracksViewMode("compact");
        cfg->setAlbumsViewMode("compact");
        cfg->setArtistsViewMode("compact");
        cfg->setFoldersViewMode("compact");
        qInfo() << "[Test] Tracks view mode:" << cfg->tracksViewMode();
        qInfo() << "[Test] Albums view mode:" << cfg->albumsViewMode();
        qInfo() << "[Test] Artists view mode:" << cfg->artistsViewMode();
        qInfo() << "[Test] Folders view mode:" << cfg->foldersViewMode();
        if (cfg->tracksViewMode() != "compact" || cfg->albumsViewMode() != "compact" ||
            cfg->artistsViewMode() != "compact" || cfg->foldersViewMode() != "compact") {
            qWarning() << "[Test] Per-tab view mode defaults CCCC check failed";
            pass = false;
        }

        cfg->setViewModeForTab("tracks", "card");
        cfg->setViewModeForTab("folders", "compact");
        if (cfg->viewModeForTab("tracks") != "card" || cfg->viewModeForTab("folders") != "compact") {
            qWarning() << "[Test] setViewModeForTab helper check failed";
            pass = false;
        }
        cfg->setViewModeForTab("tracks", "compact");
        cfg->setViewModeForTab("folders", "compact");

        libMgr->filterTracksByAlbum("Album Omega");
        qInfo() << "[Test] Filtered tracks by Album Omega count:" << libMgr->filteredTracks()->rowCount();
        if (libMgr->filteredTracks()->rowCount() != 2) pass = false;

        libMgr->filterTracksByArtist("Artist Alpha");
        qInfo() << "[Test] Filtered tracks by Artist Alpha count:" << libMgr->filteredTracks()->rowCount();
        if (libMgr->filteredTracks()->rowCount() != 1) pass = false;

        // Verify artistAlbums populated for Artist Beta
        libMgr->filterTracksByArtist("Artist Beta");
        qInfo() << "[Test] Filtered tracks for Artist Beta count:" << libMgr->filteredTracks()->rowCount();
        qInfo() << "[Test] Artist Beta albums count:" << (libMgr->artistAlbums() ? libMgr->artistAlbums()->rowCount() : -1);
        if (!libMgr->artistAlbums() || libMgr->artistAlbums()->rowCount() != 1) pass = false;
        if (libMgr->artistAlbums() && libMgr->artistAlbums()->albums().first().name != "Album Omega") pass = false;

        QStringList paths = libMgr->getTrackPaths(libMgr->filteredTracks());
        qInfo() << "[Test] Track paths count for Artist Beta:" << paths.size();
        if (paths.size() != 2) pass = false;

        // Test Cache Persistence (Cold Start Instant Hydration)
        libMgr->saveLibraryCache();
        int countBeforeClear = libMgr->trackCount();
        libMgr->clearLibrary();
        if (libMgr->trackCount() != 0) {
            qWarning() << "[Test] clearLibrary failed to reset track count";
            pass = false;
        }
        libMgr->setLibraryTracks({t1, t2, t3});
        libMgr->saveLibraryCache();
        libMgr->loadLibraryCache();
        qInfo() << "[Test] Cache reloaded track count:" << libMgr->trackCount();
        if (libMgr->trackCount() != countBeforeClear) {
            qWarning() << "[Test] Cache reload failed to restore tracks";
            pass = false;
        }

        updateAppTranslation("zh");
        QString zhTracks = QCoreApplication::translate("LibraryView", "Tracks");
        QString zhTitles = QCoreApplication::translate("LibraryView", "Titles");
        QString zhAlbums = QCoreApplication::translate("LibraryView", "Albums");
        QString zhPlayAll = QCoreApplication::translate("LibraryView", "Play All");
        qInfo() << "[Test] Chinese Tracks:" << zhTracks << "Titles:" << zhTitles << "Albums:" << zhAlbums << "Play All:" << zhPlayAll;
        if (zhTracks != QString::fromUtf8("å•æ›²") || zhTitles != QString::fromUtf8("å•æ›²") || zhAlbums != QString::fromUtf8("ä¸“è¾‘") || zhPlayAll != QString::fromUtf8("æ’­æ”¾å…¨éƒ¨")) {
            pass = false;
        }

        updateAppTranslation("ja");
        QString jaTracks = QCoreApplication::translate("LibraryView", "Tracks");
        QString jaTitles = QCoreApplication::translate("LibraryView", "Titles");
        QString jaAlbums = QCoreApplication::translate("LibraryView", "Albums");
        QString jaPlayAll = QCoreApplication::translate("LibraryView", "Play All");
        qInfo() << "[Test] Japanese Tracks:" << jaTracks << "Titles:" << jaTitles << "Albums:" << jaAlbums << "Play All:" << jaPlayAll;
        if (jaTracks != QString::fromUtf8("æ›²") || jaTitles != QString::fromUtf8("æ›²") || jaAlbums != QString::fromUtf8("ã‚¢ãƒ«ãƒãƒ ") || jaPlayAll != QString::fromUtf8("ã™ã¹ã¦å†ç”Ÿ")) {
            pass = false;
        }

        updateAppTranslation(ConfigManager::instance()->language());

        // Test Details View Drill-Down, Scroll-to-Top and Ghost ScrollBar Elimination
        if (libView) {
            if (mainWindow) {
                mainWindow->setProperty("currentTab", "library");
            }
            QCoreApplication::processEvents();

            libView->setProperty("currentTab", "artists");
            libMgr->filterTracksByArtist("Artist Beta");
            QVariantMap group;
            group["type"] = "artist";
            group["name"] = "Artist Beta";
            group["subTitle"] = "2 Tracks";
            group["coverUrl"] = "";
            libView->setProperty("selectedGroup", group);
            QCoreApplication::processEvents();

            QObject *detailsContainer = libView->findChild<QObject*>("detailsContainer");
            QObject *rootTabsContainer = libView->findChild<QObject*>("rootTabsContainer");
            if (detailsContainer) {
                bool dVis = detailsContainer->property("visible").toBool();
                qInfo() << "[Test] detailsContainer visible:" << dVis;
                if (!dVis) pass = false;
            }
            if (rootTabsContainer) {
                bool rVis = rootTabsContainer->property("visible").toBool();
                qInfo() << "[Test] rootTabsContainer hidden when in details:" << (!rVis);
                if (rVis) pass = false;
            }

            // Inspect all visible ScrollBar controls under libraryView
            int visibleScrollBars = 0;
            const auto allChildren = libView->findChildren<QQuickItem*>();
            for (auto *item : allChildren) {
                if (item && QString(item->metaObject()->className()).contains("ScrollBar")) {
                    if (item->isVisible() && item->opacity() > 0.05 && item->width() > 0 && item->height() > 0) {
                        visibleScrollBars++;
                        qInfo() << "[Test] Found visible ScrollBar:" << item << "geometry:" << item->x() << item->y() << item->width() << item->height();
                    }
                }
            }
            qInfo() << "[Test] Visible ScrollBar count in details view (must be <= 1):" << visibleScrollBars;
            if (visibleScrollBars > 1) {
                qWarning() << "[Test] Duplicate ghost scrollbars detected!";
                pass = false;
            }

            // Reset back to root view
            libView->setProperty("selectedGroup", QVariant());
            QCoreApplication::processEvents();
            if (rootTabsContainer) {
                bool rVis = rootTabsContainer->property("visible").toBool();
                qInfo() << "[Test] rootTabsContainer restored visible:" << rVis;
                if (!rVis) pass = false;
            }
        }

        qInfo() << "=== Library Integration Test Result:" << (pass ? "PASSED" : "FAILED") << "===";
        QTimer::singleShot(100, &app, [pass]() {
            QCoreApplication::exit(pass ? 0 : 1);
        });
    }

    if (app.arguments().contains("--test-search")) {
        qInfo() << "=== Testing SearchView & Multi-Dimensional Search Integration ===";
        bool pass = true;

        if (mainWindow) {
            mainWindow->setProperty("currentTab", "search");
        }
        QCoreApplication::processEvents();

        QObject *searchView = mainWindow ? mainWindow->findChild<QObject*>("searchView") : nullptr;
        qInfo() << "[Test] searchView object found:" << (searchView != nullptr);
        if (!searchView) pass = false;

        LibraryManager *libMgr = LibraryManager::instance();
        ConfigManager *cfg = ConfigManager::instance();

        // Populate test tracks
        TrackItem t1;
        t1.path = "C:/Music/test_a/01.flac";
        t1.title = "Zeta Song";
        t1.artist = "Artist Beta";
        t1.album = "Album Omega";
        t1.durationMs = 180000;
        t1.format = "FLAC";

        TrackItem t2;
        t2.path = "C:/Music/test_b/02.mp3";
        t2.title = "Alpha Song";
        t2.artist = "Artist Alpha";
        t2.album = "Album Alpha";
        t2.durationMs = 240000;
        t2.format = "MP3";

        TrackItem t3;
        t3.path = "C:/Music/test_c/03.flac";
        t3.title = "Beta Melody";
        t3.artist = "Artist Beta";
        t3.album = "Album Omega";
        t3.durationMs = 120000;
        t3.format = "FLAC";

        libMgr->setLibraryTracks({t1, t2, t3});
        QCoreApplication::processEvents();

        // Test 1: Search "Zeta" (only matches t1 title)
        libMgr->search("Zeta");
        QCoreApplication::processEvents();
        qInfo() << "[Test] Search 'Zeta' matched tracks count:" << libMgr->searchTracks()->rowCount();
        qInfo() << "[Test] Search 'Zeta' total matches:" << libMgr->searchTotalMatches();
        if (libMgr->searchTracks()->rowCount() != 1 || libMgr->searchTotalMatches() != 1) {
            qWarning() << "[Test] Search 'Zeta' failed";
            pass = false;
        }

        // Test 2: Search "Alpha" (matches t2 track, Album Alpha, Artist Alpha)
        libMgr->search("Alpha");
        QCoreApplication::processEvents();
        qInfo() << "[Test] Search 'Alpha' tracks:" << libMgr->searchTracks()->rowCount()
                << "albums:" << libMgr->searchAlbums()->rowCount()
                << "artists:" << libMgr->searchArtists()->rowCount()
                << "total:" << libMgr->searchTotalMatches();
        if (libMgr->searchTracks()->rowCount() != 1 ||
            libMgr->searchAlbums()->rowCount() != 1 ||
            libMgr->searchArtists()->rowCount() != 1 ||
            libMgr->searchTotalMatches() != 3) {
            qWarning() << "[Test] Search 'Alpha' multi-dimensional matching failed";
            pass = false;
        }

        // Test 3: Search "Omega" (matches t1 and t3 tracks, Album Omega)
        libMgr->search("Omega");
        QCoreApplication::processEvents();
        qInfo() << "[Test] Search 'Omega' tracks:" << libMgr->searchTracks()->rowCount()
                << "albums:" << libMgr->searchAlbums()->rowCount();
        if (libMgr->searchTracks()->rowCount() != 2 || libMgr->searchAlbums()->rowCount() != 1) {
            qWarning() << "[Test] Search 'Omega' failed";
            pass = false;
        }

        // Test 4: Search "Nonexistent"
        libMgr->search("Nonexistentxyz");
        QCoreApplication::processEvents();
        qInfo() << "[Test] Search 'Nonexistentxyz' total matches (must be 0):" << libMgr->searchTotalMatches();
        if (libMgr->searchTotalMatches() != 0) {
            qWarning() << "[Test] Zero match test failed";
            pass = false;
        }

        // Test 5: Clear Search
        libMgr->clearSearch();
        QCoreApplication::processEvents();
        qInfo() << "[Test] Clear search total matches (must be 0):" << libMgr->searchTotalMatches();
        if (libMgr->searchTotalMatches() != 0 || libMgr->isSearching()) {
            qWarning() << "[Test] Clear search failed";
            pass = false;
        }

        // Test 6: Search History Persistence
        cfg->clearSearchHistory();
        if (!cfg->searchHistory().isEmpty()) {
            qWarning() << "[Test] clearSearchHistory failed";
            pass = false;
        }
        cfg->addSearchHistory("Keyword 1");
        cfg->addSearchHistory("Keyword 2");
        qInfo() << "[Test] Search history count:" << cfg->searchHistory().size()
                << "latest:" << (cfg->searchHistory().isEmpty() ? "" : cfg->searchHistory().first());
        if (cfg->searchHistory().size() != 2 || cfg->searchHistory().first() != "Keyword 2") {
            qWarning() << "[Test] addSearchHistory failed";
            pass = false;
        }
        cfg->removeSearchHistory("Keyword 1");
        if (cfg->searchHistory().size() != 1 || cfg->searchHistory().contains("Keyword 1")) {
            qWarning() << "[Test] removeSearchHistory failed";
            pass = false;
        }
        cfg->clearSearchHistory();

        // Test 7: Translations
        // updateAppTranslation("zh");
        // QString zhSearch = QCoreApplication::translate("SearchView", "Search");
        // QString zhNoRes = QCoreApplication::translate("SearchView", "No Results");
        // QString zhHist = QCoreApplication::translate("SearchView", "Search History");
        // qInfo() << "[Test] Chinese Search:" << zhSearch << "No Results:" << zhNoRes << "History:" << zhHist;
        // if (zhSearch != QString::fromUtf8("æœç´¢") || zhNoRes != QString::fromUtf8("æ— åŒ¹é…ç»“æžœ") || zhHist != QString::fromUtf8("æœç´¢åŽ†å²")) {
        //     qWarning() << "[Test] Chinese search translations mismatch";
        //     pass = false;
        // }

        // updateAppTranslation("ja");
        // QString jaSearch = QCoreApplication::translate("SearchView", "Search");
        // QString jaNoRes = QCoreApplication::translate("SearchView", "No Results");
        // QString jaHist = QCoreApplication::translate("SearchView", "Search History");
        // qInfo() << "[Test] Japanese Search:" << jaSearch << "No Results:" << jaNoRes << "History:" << jaHist;
        // if (jaSearch != QString::fromUtf8("æ¤œç´¢") || jaNoRes != QString::fromUtf8("æ¤œç´¢ç»“æžœãªã—") || jaHist != QString::fromUtf8("æ¤œç´¢å±¥æ­´")) {
        //     qWarning() << "[Test] Japanese search translations mismatch";
        //     pass = false;
        // }
        // updateAppTranslation(ConfigManager::instance()->language());
        // QCoreApplication::processEvents();

        qInfo() << "=== Search Integration Test Result:" << (pass ? "PASSED" : "FAILED") << "===";
        QTimer::singleShot(100, &app, [pass]() {
            QCoreApplication::exit(pass ? 0 : 1);
        });
    }

    if (app.arguments().contains("--test-tray")) {
        qDebug() << "=== Testing Tray Menu & System Language Dynamic Localization ===";
        QObject *langCombo = mainWindow ? mainWindow->findChild<QObject*>("langComboBox") : nullptr;
        qDebug() << "[Test] langComboBox found:" << (langCombo != nullptr);

        auto logModel = [langCombo](const QString &step) {
            if (!langCombo) return;
            QVariant val = langCombo->property("model");
            QVariantList list = val.toList();
            for (int i = 0; i < list.size(); ++i) {
                QVariantMap m = list[i].toMap();
                qDebug().noquote() << QString("[%1] Item %2 -> value: '%3', label: '%4'")
                    .arg(step).arg(i).arg(m.value("value").toString()).arg(m.value("label").toString());
            }
        };

        // 1. Test "system"
        ConfigManager::instance()->setLanguage("system");
        qDebug() << "[Test] System config language:" << ConfigManager::instance()->language()
                 << "effective:" << ConfigManager::instance()->effectiveLanguage()
                 << "restoreAction:" << restoreAction->text();
        if (langCombo) {
            qDebug().noquote() << "[Test] QML langComboBox currentValue:" << langCombo->property("currentValue").toString()
                               << "displayText:" << langCombo->property("displayText").toString();
            logModel("System");
        }

        // 2. Test "en"
        ConfigManager::instance()->setLanguage("en");
        qDebug() << "[Test] English restoreAction:" << restoreAction->text();
        qDebug() << "[Test] English playPauseAction:" << playPauseAction->text();
        qDebug() << "[Test] English quitAction:" << quitAction->text();
        if (langCombo) {
            qDebug().noquote() << "[Test] QML English langComboBox currentValue:" << langCombo->property("currentValue").toString()
                               << "displayText:" << langCombo->property("displayText").toString();
            logModel("English");
        }

        // 3. Test "zh"
        ConfigManager::instance()->setLanguage("zh");
        qDebug().noquote() << "[Test] Chinese restoreAction:" << restoreAction->text();
        qDebug().noquote() << "[Test] Chinese playPauseAction:" << playPauseAction->text();
        qDebug().noquote() << "[Test] Chinese quitAction:" << quitAction->text();
        if (langCombo) {
            qDebug().noquote() << "[Test] QML Chinese langComboBox currentValue:" << langCombo->property("currentValue").toString()
                               << "displayText:" << langCombo->property("displayText").toString();
            logModel("Chinese");
        }

        // 4. Test "ja"
        ConfigManager::instance()->setLanguage("ja");
        qDebug().noquote() << "[Test] Japanese restoreAction:" << restoreAction->text();
        qDebug().noquote() << "[Test] Japanese playPauseAction:" << playPauseAction->text();
        qDebug().noquote() << "[Test] Japanese quitAction:" << quitAction->text();
        if (langCombo) {
            qDebug().noquote() << "[Test] QML Japanese langComboBox currentValue:" << langCombo->property("currentValue").toString()
                               << "displayText:" << langCombo->property("displayText").toString();
            logModel("Japanese");
        }

        // 5. Switch back to system
        ConfigManager::instance()->setLanguage("system");
        qDebug() << "[Test] Reverted to system, language:" << ConfigManager::instance()->language()
                 << "effective:" << ConfigManager::instance()->effectiveLanguage()
                 << "restoreAction:" << restoreAction->text();
        if (langCombo) {
            qDebug().noquote() << "[Test] QML Reverted langComboBox currentValue:" << langCombo->property("currentValue").toString()
                               << "displayText:" << langCombo->property("displayText").toString();
            logModel("RevertedSystem");
        }

        bool pass = (ConfigManager::instance()->language() == "system" &&
                     !ConfigManager::instance()->effectiveLanguage().isEmpty() &&
                     !restoreAction->text().isEmpty());

        // Assert Chinese translation
        ConfigManager::instance()->setLanguage("zh");
        if (langCombo) {
            QVariantList list = langCombo->property("model").toList();
            QString zhLabel = list[0].toMap().value("label").toString();
            bool zhOk = (zhLabel == QString::fromUtf8("è·Ÿéšç³»ç»Ÿ")) && (restoreAction->text() == QString::fromUtf8("æ˜¾ç¤ºä¸»ç•Œé¢"));
            qDebug() << "[Assert] Chinese 'System' -> 'è·Ÿéšç³»ç»Ÿ':" << zhOk << "actual:" << zhLabel;
            pass = pass && zhOk;
        }

        // Assert English translation
        ConfigManager::instance()->setLanguage("en");
        if (langCombo) {
            QVariantList list = langCombo->property("model").toList();
            QString enLabel = list[0].toMap().value("label").toString();
            bool enOk = (enLabel == "System") && (restoreAction->text() == "Show Main Window");
            qDebug() << "[Assert] English 'System' -> 'System':" << enOk << "actual:" << enLabel;
            pass = pass && enOk;
        }

        // Assert Japanese translation
        ConfigManager::instance()->setLanguage("ja");
        if (langCombo) {
            QVariantList list = langCombo->property("model").toList();
            QString jaLabel = list[0].toMap().value("label").toString();
            bool jaOk = (jaLabel == QString::fromUtf8("ã‚·ã‚¹ãƒ†ãƒ ")) && (restoreAction->text() == QString::fromUtf8("ãƒ¡ã‚¤ãƒ³ç”»é¢ã‚’è¡¨ç¤º"));
            qDebug() << "[Assert] Japanese 'System' -> 'ã‚·ã‚¹ãƒ†ãƒ ':" << jaOk << "actual:" << jaLabel;
            pass = pass && jaOk;
        }

        // Switch back to system and verify
        ConfigManager::instance()->setLanguage("system");
        if (langCombo) {
            pass = pass && (langCombo->property("currentValue").toString() == "system");
        }
        qDebug() << "=== Tray Menu & I18n Localization Test Result:" << (pass ? "PASSED" : "FAILED") << "===";
        QTimer::singleShot(100, &app, &QCoreApplication::quit);
    }

    if (app.arguments().contains("--test-occlusion")) {
        qDebug() << "=== Testing Architecture-level Occlusion Culling & Throttling ===";
        QTimer::singleShot(250, [&app, mainWindow]() {
            QObject *container = mainWindow ? mainWindow->findChild<QObject*>("viewContainer") : nullptr;
            QObject *stack = mainWindow ? mainWindow->findChild<QObject*>("mainStackLayout") : nullptr;
            QObject *np = mainWindow ? mainWindow->findChild<QObject*>("nowPlayingView") : nullptr;
            QObject *navRail = mainWindow ? mainWindow->findChild<QObject*>("navRail") : nullptr;
            qDebug() << "[Test] viewContainer found:" << (container != nullptr);
            qDebug() << "[Test] mainStackLayout found:" << (stack != nullptr);
            qDebug() << "[Test] nowPlayingView found:" << (np != nullptr);
            qDebug() << "[Test] navRail found:" << (navRail != nullptr);

            if (!container || !stack || !np || !navRail) {
                QTimer::singleShot(50, [&app]() { QCoreApplication::exit(1); });
                return;
            }

            // Check z-index of nowPlayingView
            qreal npZ = np->property("z").toReal();
            qDebug() << "[Test] nowPlayingView z-index (must be 100):" << npZ;

            // 1. Initial State: NowPlaying is closed
            mainWindow->setProperty("isNowPlayingOpen", false);
            bool collapsed = np->property("isFullyCollapsed").toBool();
            bool expanded = np->property("isFullyExpanded").toBool();
            bool containerVisible = container->property("visible").toBool();
            bool containerEnabled = container->property("enabled").toBool();
            bool isLayerActive = container->property("isLayerEnabled").isValid() && container->property("isLayerEnabled").toBool();
            bool railCollapsed = navRail->property("collapsed").toBool();
            qreal initW = container->property("width").toReal();
            qreal initH = container->property("height").toReal();
            qDebug() << "[Test] Initial State - collapsed:" << collapsed << "expanded:" << expanded
                     << "containerVisible:" << containerVisible << "containerEnabled:" << containerEnabled
                     << "isLayerActive (Zero-FBO check):" << isLayerActive << "railCollapsed:" << railCollapsed
                     << "geometry:" << initW << "x" << initH;

            if (!containerVisible || !containerEnabled || expanded || !collapsed || npZ < 100 || railCollapsed || isLayerActive) {
                qWarning() << "[Test] Initial state failed!";
                QTimer::singleShot(50, [&app]() { QCoreApplication::exit(1); });
                return;
            }

            // 2. Open NowPlaying: starts expanding (Zero-FBO Overlay mode)
            bool autoCollapseConfig = ConfigManager::instance()->autoCollapseRail();
            mainWindow->setProperty("isNowPlayingOpen", true);
            bool animating = np->property("isAnimating").toBool();
            bool layerActiveDuringAnim = container->property("isLayerEnabled").isValid() && container->property("isLayerEnabled").toBool();
            bool containerEnabledDuringAnim = container->property("enabled").toBool();
            qreal animW = container->property("width").toReal();
            qreal animH = container->property("height").toReal();
            qDebug() << "[Test] Expanding State - animating:" << animating
                     << "layerActive (must be false in Zero-FBO):" << layerActiveDuringAnim
                     << "containerEnabled (must be false):" << containerEnabledDuringAnim
                     << "geometry:" << animW << "x" << animH;

            // 3. Wait for 380ms animation to finish (700ms margin), then test fully expanded culling and auto-collapsed rail
            QTimer::singleShot(700, [&app, mainWindow, container, stack, np, navRail, initW, initH, autoCollapseConfig, containerEnabledDuringAnim, layerActiveDuringAnim]() {
                bool passTimer = true;
                if (containerEnabledDuringAnim || layerActiveDuringAnim) passTimer = false;

                bool expanded = np->property("isFullyExpanded").toBool();
                bool isOpen = np->property("isOpen").toBool();
                bool isAnim = np->property("isAnimating").toBool();
                qreal currentY = np->property("y").toReal();
                qreal currentH = np->property("height").toReal();
                bool containerVisible = container->property("visible").toBool();
                bool isLayerActive = container->property("isLayerEnabled").isValid() && container->property("isLayerEnabled").toBool();
                bool railCollapsed = navRail->property("collapsed").toBool();
                qreal expW = container->property("width").toReal();
                qreal expH = container->property("height").toReal();
                // P32-T1 invariant: main layout width is strictly governed by manual rail intent,
                // decoupled from temporary NowPlaying auto-collapse. Thus expectedExpW is always initW.
                qreal expectedExpW = initW;
                qDebug() << "[Test] Fully Expanded State - isFullyExpanded:" << expanded
                         << "isOpen:" << isOpen << "isAnimating:" << isAnim
                         << "y:" << currentY << "height:" << currentH
                         << "containerVisible (should be false):" << containerVisible
                         << "isLayerActive (should be false):" << isLayerActive
                         << "railCollapsed (should match config):" << railCollapsed
                         << "geometry:" << expW << "x" << expH << "expected width:" << expectedExpW;

                if (!expanded || containerVisible || isLayerActive || expW != expectedExpW || expH != initH) {
                    passTimer = false;
                }
                if (autoCollapseConfig && !railCollapsed) {
                    qWarning() << "[Test] Navigation rail did not auto-collapse!";
                    passTimer = false;
                }

                // 4. Start collapsing: in frame 0, container must immediately become visible
                mainWindow->setProperty("isNowPlayingOpen", false);
                bool closingExpanded = np->property("isFullyExpanded").toBool();
                bool closingVisible = container->property("visible").toBool();
                bool closingLayer = container->property("isLayerEnabled").isValid() && container->property("isLayerEnabled").toBool();
                qreal closingW = container->property("width").toReal();
                qreal closingH = container->property("height").toReal();
                qDebug() << "[Test] Start Collapsing Frame 0 - isFullyExpanded:" << closingExpanded
                         << "containerVisible (must be true):" << closingVisible
                         << "closingLayer (Zero-FBO must be false):" << closingLayer
                         << "geometry:" << closingW << "x" << closingH;
                if (closingExpanded || !closingVisible || closingLayer || closingH != initH || closingW != initW) {
                    passTimer = false;
                }

                // 5. Wait for collapse animation to finish, verify restored to interactive and rail restored
                QTimer::singleShot(700, [&app, container, np, navRail, initW, initH, passTimer]() {
                    bool finalPass = passTimer;
                    bool finalCollapsed = np->property("isFullyCollapsed").toBool();
                    bool finalVisible = container->property("visible").toBool();
                    bool finalEnabled = container->property("enabled").toBool();
                    bool finalLayer = container->property("isLayerEnabled").isValid() && container->property("isLayerEnabled").toBool();
                    bool railCollapsed = navRail->property("collapsed").toBool();
                    qreal finalW = container->property("width").toReal();
                    qreal finalH = container->property("height").toReal();
                    qDebug() << "[Test] Fully Collapsed State - isFullyCollapsed:" << finalCollapsed
                             << "containerVisible:" << finalVisible << "containerEnabled:" << finalEnabled
                             << "isLayerActive (must be false):" << finalLayer
                             << "railCollapsed (must be restored to false):" << railCollapsed
                             << "geometry:" << finalW << "x" << finalH;
                    if (!finalCollapsed || !finalVisible || !finalEnabled || finalLayer || finalW != initW || finalH != initH) {
                        finalPass = false;
                    }
                    if (railCollapsed) {
                        qWarning() << "[Test] Navigation rail did not restore to expanded!";
                        finalPass = false;
                    }

                    qDebug() << "=== Occlusion Culling, Motion & Rail Linkage Test Result:" << (finalPass ? "PASSED" : "FAILED") << "===";
                    QCoreApplication::exit(finalPass ? 0 : 1);
                });
            });
        });
    }

    if (app.arguments().contains("--test-phase6")) {
        qInfo() << "=== Testing Phase 6.3: Strict Header Alignment & Cleanse ===";
        bool pass = true;

        if (mainWindow) {
            mainWindow->setProperty("currentTab", "search");
        }
        QCoreApplication::processEvents();

        QObject *searchView = mainWindow ? mainWindow->findChild<QObject*>("searchView") : nullptr;
        QObject *searchField = searchView ? searchView->findChild<QObject*>("searchField") : nullptr;
        QObject *searchFlickable = searchView ? searchView->findChild<QObject*>("searchFlickable") : nullptr;
        QObject *searchHeaderCol = searchView ? searchView->findChild<QObject*>("searchHeaderCol") : nullptr;
        QObject *heroBrandArea = searchView ? searchView->findChild<QObject*>("heroBrandArea") : nullptr;

        qInfo() << "[Test] searchView found:" << (searchView != nullptr)
                << "searchField found:" << (searchField != nullptr)
                << "searchFlickable found:" << (searchFlickable != nullptr)
                << "searchHeaderCol found:" << (searchHeaderCol != nullptr)
                << "heroBrandArea absent (must be true):" << (heroBrandArea == nullptr);

        if (!searchView || !searchField || !searchFlickable || !searchHeaderCol || heroBrandArea != nullptr) {
            pass = false;
        } else {
            // 1. Verify SearchView Header Position (x: 32, y: 64)
            qreal sHeaderX = searchHeaderCol->property("x").toReal();
            qreal sHeaderY = searchHeaderCol->property("y").toReal();
            qInfo() << "[Test] SearchView Header - x:" << sHeaderX << "y:" << sHeaderY;
            if (sHeaderX != 32.0 || sHeaderY != 64.0) {
                qWarning() << "[Test] SearchView Header must be at x=32, y=64!";
                pass = false;
            }

            // 2. Verify Search Bar positions
            bool initialHasQuery = searchView->property("hasQuery").toBool();
            qreal topAnchorY = searchView->property("topAnchorY").toReal();
            qreal centerAnchorY = searchView->property("centerAnchorY").toReal();
            qInfo() << "[Test] Empty State - hasQuery (must be false):" << initialHasQuery
                    << "topAnchorY:" << topAnchorY
                    << "centerAnchorY:" << centerAnchorY;

            if (initialHasQuery) pass = false;
            if (topAnchorY != 144.0 || centerAnchorY <= topAnchorY) {
                qWarning() << "[Test] topAnchorY should be 144 and centerAnchorY > topAnchorY!";
                pass = false;
            }

            // 3. Type search text -> hasQuery becomes true
            searchField->setProperty("text", "TestSong");
            QCoreApplication::processEvents();

            bool activeHasQuery = searchView->property("hasQuery").toBool();
            qInfo() << "[Test] Active State - hasQuery (must be true):" << activeHasQuery;
            if (!activeHasQuery) pass = false;

            // 4. Clear text -> hasQuery becomes false, contentY resets
            searchField->setProperty("text", "");
            QCoreApplication::processEvents();

            bool clearedHasQuery = searchView->property("hasQuery").toBool();
            qreal flickY = searchFlickable->property("contentY").toReal();
            qInfo() << "[Test] Cleared State - hasQuery (must be false):" << clearedHasQuery
                    << "searchFlickable contentY:" << flickY;
            if (clearedHasQuery || flickY != 0.0) pass = false;
        }

        // 5. Verify SettingsView Header Position (x: 32, y: 64) and no redundant back button
        if (mainWindow) {
            mainWindow->setProperty("currentTab", "settings");
        }
        QCoreApplication::processEvents();
        QObject *settingsView = mainWindow ? mainWindow->findChild<QObject*>("settingsView") : nullptr;
        QObject *settingsMainCol = settingsView ? settingsView->findChild<QObject*>("settingsMainCol") : nullptr;
        qInfo() << "[Test] settingsView found:" << (settingsView != nullptr)
                << "settingsMainCol found:" << (settingsMainCol != nullptr);
        if (!settingsView || !settingsMainCol) {
            pass = false;
        } else {
            qreal setHeaderX = settingsMainCol->property("x").toReal();
            qreal setHeaderY = settingsMainCol->property("y").toReal();
            qInfo() << "[Test] SettingsView Header - x:" << setHeaderX << "y:" << setHeaderY;
            if (setHeaderX != 32.0 || setHeaderY != 64.0) {
                qWarning() << "[Test] SettingsView Header must be at x=32, y=64!";
                pass = false;
            }

            qreal setWidth = settingsMainCol->property("width").toReal();
            qInfo() << "[Test] SettingsView mainCol width:" << setWidth;
            // When window width is 980, available width is 980, with 32px margins width is 916px (previously clamped to 800)
            if (setWidth <= 800.0 && mainWindow && mainWindow->property("width").toReal() >= 960.0) {
                qWarning() << "[Test] SettingsView width should not be clamped to 800px!";
                pass = false;
            }

            bool hasBackButton = false;
            const auto children = settingsView->findChildren<QQuickItem*>();
            for (auto *c : children) {
                if (c && c->property("text").toString() == "<") {
                    hasBackButton = true;
                    break;
                }
            }
            qInfo() << "[Test] settingsView has redundant back button:" << hasBackButton;
            if (hasBackButton) pass = false;

            // Verify SettingsView uses M3ScrollBar matching NowPlaying capsule spec (width: 10, thumb width: 4, rightMargin: 6, radius: 2)
            auto setScrollBars = settingsView->findChildren<QQuickItem*>("m3ScrollBar");
            qInfo() << "[Test] settingsView M3ScrollBar found:" << (!setScrollBars.isEmpty());
            if (setScrollBars.isEmpty()) pass = false;
            else {
                QQuickItem *sb = setScrollBars.first();
                qreal barW = sb->property("width").toReal();
                qreal rMargin = QQmlProperty(sb, "anchors.rightMargin").read().toReal();
                QQuickItem *ci = sb->property("contentItem").value<QQuickItem*>();
                auto mapped = sb->mapToItem(nullptr, QPointF(0, 0));
                qreal ciW = ci ? ci->property("width").toReal() : -1.0;
                qreal ciR = ci ? ci->property("radius").toReal() : -1.0;
                qInfo() << "[Test] settingsView M3ScrollBar width:" << barW
                        << "anchors.rightMargin (must be 6):" << rMargin
                        << "thumb width (must be 4):" << ciW
                        << "thumb radius (must be 2):" << ciR
                        << "mapped:" << mapped;
                if (rMargin != 6.0) {
                    qWarning() << "[Test] anchors.rightMargin must be 6.0, got:" << rMargin;
                    pass = false;
                }
                if (barW != 10.0 || ciW != 4.0 || ciR != 2.0) {
                    qWarning() << "[Test] M3ScrollBar width/thumb specs mismatch";
                    pass = false;
                }
            }
        }

        // 6. Verify LibraryView Header Position (y: 64, leftMargin: 32) & M3ScrollBar
        if (mainWindow) {
            mainWindow->setProperty("currentTab", "library");
        }
        QCoreApplication::processEvents();
        QObject *libView = mainWindow ? mainWindow->findChild<QObject*>("libraryView") : nullptr;
        QObject *libMask = libView ? libView->findChild<QObject*>("libraryTitleBarMask") : nullptr;
        QObject *libCol = libView ? libView->findChild<QObject*>("libraryMainContentCol") : nullptr;
        qInfo() << "[Test] libraryView found:" << (libView != nullptr)
                << "libMask found:" << (libMask != nullptr)
                << "libCol found:" << (libCol != nullptr);
        if (!libView || !libMask || !libCol) {
            pass = false;
        } else {
            qreal maskH = libMask->property("height").toReal();
            qreal colY = libCol->property("y").toReal();
            qInfo() << "[Test] libMask height:" << maskH << "libCol y position:" << colY;
            if (maskH != 48.0 || colY != 64.0) {
                qWarning() << "[Test] Library header position should be at y=64!";
                pass = false;
            }

            auto libScrollBars = libView->findChildren<QQuickItem*>("m3ScrollBar");
            qInfo() << "[Test] libraryView M3ScrollBar instances found:" << libScrollBars.size();
            if (libScrollBars.isEmpty()) pass = false;
            else {
                qreal rMargin = QQmlProperty(libScrollBars.first(), "anchors.rightMargin").read().toReal();
                qInfo() << "[Test] libraryView M3ScrollBar anchors.rightMargin:" << rMargin;
                if (rMargin != 6.0) pass = false;
            }
        }

        // 7. Verify SearchView M3ScrollBar
        if (searchView) {
            auto searchScrollBars = searchView->findChildren<QQuickItem*>("m3ScrollBar");
            qInfo() << "[Test] searchView M3ScrollBar instances found:" << searchScrollBars.size();
            if (searchScrollBars.isEmpty()) pass = false;
            else {
                qreal rMargin = QQmlProperty(searchScrollBars.first(), "anchors.rightMargin").read().toReal();
                qInfo() << "[Test] searchView M3ScrollBar anchors.rightMargin:" << rMargin;
                if (rMargin != 6.0) pass = false;
            }
        }

        // 8. Verify HomeView is mounted and healthy
        if (mainWindow) {
            mainWindow->setProperty("currentTab", "home");
        }
        QCoreApplication::processEvents();
        QObject *homeView = mainWindow ? mainWindow->findChild<QObject*>("homeView") : nullptr;
        qInfo() << "[Test] homeView found:" << (homeView != nullptr);
        if (!homeView) pass = false;
        else {
            auto homeScrollBars = homeView->findChildren<QQuickItem*>("m3ScrollBar");
            qInfo() << "[Test] homeView M3ScrollBar found:" << (!homeScrollBars.isEmpty());
            if (homeScrollBars.isEmpty()) pass = false;
            else {
                qreal rMargin = QQmlProperty(homeScrollBars.first(), "anchors.rightMargin").read().toReal();
                qInfo() << "[Test] homeView M3ScrollBar anchors.rightMargin:" << rMargin;
                if (rMargin != 6.0) pass = false;
            }
        }

        // 9. Verify NowPlaying Lyrics Hitbox Strict Bounding
        if (mainWindow) {
            AudioEngine::instance()->lyrics()->loadLrcContent("[00:01.00]Yeah\n[00:04.00]Testing Strict Lyric Hitbox\n");
            AudioEngine::instance()->lyrics()->updatePosition(1500);
            mainWindow->setProperty("isNowPlayingOpen", true);

            // Allow animation and layout passes to settle and trigger render/polish
            for (int i = 0; i < 15; ++i) {
                QCoreApplication::processEvents();
                QThread::msleep(25);
            }
            mainWindow->grabWindow();
            QCoreApplication::processEvents();

            QQuickItem *npView = mainWindow->findChild<QQuickItem*>("nowPlayingView");
            QQuickItem *lv = mainWindow->findChild<QQuickItem*>("lyricsListView");
            qInfo() << "[Test] nowPlayingView found:" << (npView != nullptr)
                    << "lyricsListView found:" << (lv != nullptr);
            if (lv) {
                QQuickItem *ci = lv->property("contentItem").value<QQuickItem*>();
                qInfo() << "[Test] lyricsListView count:" << lv->property("count").toInt()
                        << "height:" << lv->height()
                        << "visible:" << lv->isVisible()
                        << "contentItem children count:" << (ci ? ci->childItems().size() : -1);
            QQuickItem *lyricDelegate = nullptr;
            QQuickItem *textWrapper = nullptr;
            QQuickItem *mouseArea = nullptr;

            if (ci) {
                for (auto *c : ci->childItems()) {
                    if (c->objectName() == "lyricLineDelegate") {
                        lyricDelegate = c;
                        textWrapper = c->findChild<QQuickItem*>("lyricTextWrapper");
                        mouseArea = c->findChild<QQuickItem*>("lyricMouseArea");
                        break;
                    }
                }
            }

            qInfo() << "[Test] lyricLineDelegate found:" << (lyricDelegate != nullptr)
                    << "lyricTextWrapper found:" << (textWrapper != nullptr)
                    << "lyricMouseArea found:" << (mouseArea != nullptr);

            if (!lyricDelegate || !textWrapper || !mouseArea) {
                qWarning() << "[Test] Lyrics delegate components missing";
                pass = false;
            } else {
                qreal delW = lyricDelegate->width();
                qreal wrapW = textWrapper->width();
                qreal mouseW = mouseArea->width();
                qInfo() << "[Test] delegate width:" << delW
                        << "wrapper width:" << wrapW
                        << "mouseArea width:" << mouseW;

                // MouseArea must be strictly bounded to textWrapper + 16 (8px margins on each side)
                if (qAbs(mouseW - (wrapW + 16.0)) > 2.0) {
                    qWarning() << "[Test] MouseArea width should be wrapper width + 16!";
                    pass = false;
                }
                // For short text, mouseArea must NOT cover the whole delegate line
                if (mouseW >= (delW - 50.0)) {
                    qWarning() << "[Test] MouseArea width is not restricted to text!";
                    pass = false;
                }
            }
            }
            mainWindow->setProperty("isNowPlayingOpen", false);
            QCoreApplication::processEvents();
        }

        qInfo() << "=== Phase 6.6 Integration Test Result:" << (pass ? "PASSED" : "FAILED") << "===";
        QTimer::singleShot(100, &app, [pass]() {
            QCoreApplication::exit(pass ? 0 : 1);
        });
    }

    if (app.arguments().contains("--test-queue") || app.arguments().contains("--test-phase7")) {
        qInfo() << "=== Testing Phase 7: Queue View Parity & Dynamic Operations ===";
        bool pass = true;

        if (mainWindow) {
            mainWindow->setProperty("currentTab", "queue");
        }
        QCoreApplication::processEvents();

        QObject *queueView = mainWindow ? mainWindow->findChild<QObject*>("queueView") : nullptr;
        qInfo() << "[Test] queueView found:" << (queueView != nullptr);
        if (!queueView) {
            pass = false;
        } else {
            // 1. Verify Header Alignment & Baseline Coordinates (y=64, mask height=48)
            QObject *titleMask = queueView->findChild<QObject*>("queueTitleBarMask");
            QObject *mainList = queueView->findChild<QObject*>("queueListView");
            QObject *heroBanner = queueView->findChild<QObject*>("queueHeroBanner");
            QObject *segContainer = queueView->findChild<QObject*>("queueSegmentedContainer");
            qInfo() << "[Test] queueTitleBarMask found:" << (titleMask != nullptr)
                    << "queueListView found:" << (mainList != nullptr)
                    << "queueHeroBanner found:" << (heroBanner != nullptr)
                    << "queueSegmentedContainer found:" << (segContainer != nullptr);
            if (!titleMask || !mainList || !heroBanner || !segContainer) {
                pass = false;
            } else {
                qreal maskH = titleMask->property("height").toReal();
                qreal listY = mainList->property("y").toReal();
                qreal bannerRadius = heroBanner->property("radius").toReal();
                qInfo() << "[Test] titleMask height:" << maskH << "queueListView y:" << listY << "bannerRadius:" << bannerRadius;
                if (maskH != 48.0 || listY != 64.0 || bannerRadius != 20.0) {
                    qWarning() << "[Test] Queue header baseline coordinate or banner radius mismatch! Expected maskH=48, listY=64, radius=20";
                    pass = false;
                }
            }

            // 2. Verify M3ScrollBar on Queue List has 6px safe floating right margin
            auto scrollBars = queueView->findChildren<QQuickItem*>("m3ScrollBar");
            qInfo() << "[Test] QueueView M3ScrollBar instances found:" << scrollBars.size();
            if (scrollBars.isEmpty()) {
                pass = false;
            } else {
                qreal rMargin = QQmlProperty(scrollBars.first(), "anchors.rightMargin").read().toReal();
                qInfo() << "[Test] QueueView M3ScrollBar rightMargin:" << rMargin;
                if (rMargin != 6.0) {
                    qWarning() << "[Test] Expected M3ScrollBar anchors.rightMargin == 6.0, got:" << rMargin;
                    pass = false;
                }
            }

            // 3. Test Empty State
            AudioEngine::instance()->clearQueue(false);
            QCoreApplication::processEvents();
            int emptyTotal = queueView->property("totalQueueCount").toInt();
            int emptyCur = queueView->property("currentListCount").toInt();
            QQuickItem *emptyGuide = queueView->findChild<QQuickItem*>("queueEmptyState");
            QQuickItem *queueList = queueView->findChild<QQuickItem*>("queueListView");
            qInfo() << "[Test] Empty queue totalCount:" << emptyTotal
                    << "currentListCount:" << emptyCur
                    << "emptyGuide found:" << (emptyGuide != nullptr)
                    << "emptyGuide visible:" << (emptyGuide ? emptyGuide->isVisible() : false);
            if (emptyTotal != 0 || emptyCur != 0 || !emptyGuide || !emptyGuide->isVisible()) {
                qWarning() << "[Test] Queue empty state verification failed!";
                pass = false;
            }

            // 4. Test Populated State & Dynamic Progression across playNext()
            TrackItem t1;
            t1.path = "C:/Music/test_queue_1.flac";
            t1.title = "Queue Track One";
            t1.artist = "Artist A";
            t1.album = "Album Alpha";
            t1.durationMs = 180000;
            t1.format = "FLAC";

            TrackItem t2;
            t2.path = "C:/Music/test_queue_2.mp3";
            t2.title = "Queue Track Two";
            t2.artist = "Artist B";
            t2.album = "Album Beta";
            t2.durationMs = 210000;
            t2.format = "MP3";

            TrackItem t3;
            t3.path = "C:/Music/test_queue_3.wav";
            t3.title = "Queue Track Three";
            t3.artist = "Artist C";
            t3.album = "Album Gamma";
            t3.durationMs = 120000;
            t3.format = "WAV";

            LibraryManager::instance()->setLibraryTracks({t1, t2, t3});
            AudioEngine::instance()->setPlaylist({t1.path, t2.path, t3.path}, 0);
            QCoreApplication::processEvents();

            int populatedTotal = queueView->property("totalQueueCount").toInt();
            int currentIdx = AudioEngine::instance()->currentIndex();
            int playedCount = AudioEngine::instance()->playedModel()->rowCount();
            int nextCount = AudioEngine::instance()->nextModel()->rowCount();
            QString nextFirst0 = nextCount > 0 ? AudioEngine::instance()->nextModel()->tracks().first().title : "";
            qInfo() << "[Test] Initially at index 0: totalCount:" << populatedTotal
                    << "currentIndex:" << currentIdx
                    << "playedModel count:" << playedCount
                    << "nextModel count:" << nextCount
                    << "nextModel first track:" << nextFirst0;

            if (populatedTotal != 3 || currentIdx != 0 || playedCount != 0 || nextCount != 2 ||
                nextFirst0 != "Queue Track Two") {
                qWarning() << "[Test] Initial queue slicing verification failed!";
                pass = false;
            }

            // Step 4b: Trigger playNext() -> Must dynamically transition to Track Two (index 1)
            // PlayedModel becomes [Track One]
            // NextModel becomes [Track Three] (Track Two must NOT remain in NextModel!)
            AudioEngine::instance()->playNext();
            QCoreApplication::processEvents();

            currentIdx = AudioEngine::instance()->currentIndex();
            playedCount = AudioEngine::instance()->playedModel()->rowCount();
            nextCount = AudioEngine::instance()->nextModel()->rowCount();
            QString playedFirst1 = playedCount > 0 ? AudioEngine::instance()->playedModel()->tracks().first().title : "";
            QString nextFirst1 = nextCount > 0 ? AudioEngine::instance()->nextModel()->tracks().first().title : "";
            qInfo() << "[Test] After playNext(): currentIndex:" << currentIdx
                    << "playedModel count:" << playedCount << "playedFirst:" << playedFirst1
                    << "nextModel count:" << nextCount << "nextFirst:" << nextFirst1;

            if (currentIdx != 1 || playedCount != 1 || nextCount != 1 ||
                playedFirst1 != "Queue Track One" || nextFirst1 != "Queue Track Three") {
                qWarning() << "[Test] Dynamic queue progression on playNext() failed! nextFirst must be Track Three, got:" << nextFirst1;
                pass = false;
            }

            // Test Segmented Filter Toggle
            queueView->setProperty("subTab", "played");
            QCoreApplication::processEvents();
            int playedListCount = queueView->property("currentListCount").toInt();
            qInfo() << "[Test] subTab 'played' currentListCount:" << playedListCount;
            if (playedListCount != 1) {
                qWarning() << "[Test] Played tab currentListCount should be 1!";
                pass = false;
            }

            queueView->setProperty("subTab", "nexts");
            QCoreApplication::processEvents();
            int nextListCount = queueView->property("currentListCount").toInt();
            qInfo() << "[Test] subTab 'nexts' currentListCount:" << nextListCount;
            if (nextListCount != 1) {
                qWarning() << "[Test] Nexts tab currentListCount should be 1!";
                pass = false;
            }

            // 5. Test Physical clearQueue(true) - keeping only current track
            AudioEngine::instance()->clearQueue(true);
            QCoreApplication::processEvents();

            int clearedTotal = queueView->property("totalQueueCount").toInt();
            int clearedPlayed = AudioEngine::instance()->playedModel()->rowCount();
            int clearedNext = AudioEngine::instance()->nextModel()->rowCount();
            qInfo() << "[Test] After clearQueue(true) - totalCount:" << clearedTotal
                    << "playedCount:" << clearedPlayed
                    << "nextCount:" << clearedNext
                    << "currentTrack:" << AudioEngine::instance()->currentTrack();

            if (clearedTotal != 1 || clearedPlayed != 0 || clearedNext != 0) {
                qWarning() << "[Test] clearQueue(true) failed! Expected totalCount=1, played=0, next=0";
                pass = false;
            }

            // Verify playNext() on single-track queue does NOT revive previous tracks or whole library
            AudioEngine::instance()->playNext();
            QCoreApplication::processEvents();
            int afterNextTotal = queueView->property("totalQueueCount").toInt();
            qInfo() << "[Test] After playNext on single-track queue - totalCount:" << afterNextTotal;
            if (afterNextTotal != 1) {
                qWarning() << "[Test] playNext revived old tracks or library! totalCount became:" << afterNextTotal;
                pass = false;
            }

            // 6. Test Full clearQueue(false)
            AudioEngine::instance()->clearQueue(false);
            QCoreApplication::processEvents();
            int fullyClearedTotal = queueView->property("totalQueueCount").toInt();
            qInfo() << "[Test] After clearQueue(false) - totalCount:" << fullyClearedTotal
                    << "emptyGuide visible:" << emptyGuide->isVisible();
            if (fullyClearedTotal != 0 || !emptyGuide->isVisible()) {
                qWarning() << "[Test] clearQueue(false) full clear failed!";
                pass = false;
            }

            // 9. Test Translations
            updateAppTranslation("zh");
            QString zhQueue = QCoreApplication::translate("QueueView", "Playback Queue");
            QString zhEmpty = QCoreApplication::translate("QueueView", "Queue is empty");
            QString zhNoPlayed = QCoreApplication::translate("QueueView", "No played tracks");
            QString zhPlayed = QCoreApplication::translate("QueueView", "Played");
            QString zhNexts = QCoreApplication::translate("QueueView", "Nexts");
            qInfo() << "[Test] Chinese - Queue:" << zhQueue << "Empty:" << zhEmpty << "NoPlayed:" << zhNoPlayed
                    << "Played:" << zhPlayed << "Nexts:" << zhNexts;
            if (zhQueue != QString::fromUtf8("æ’­æ”¾é˜Ÿåˆ—") ||
                zhEmpty != QString::fromUtf8("é˜Ÿåˆ—ä¸­æš‚æ— æ›²ç›®") ||
                zhNoPlayed != QString::fromUtf8("æš‚æ— å·²æ’­æ”¾æ›²ç›®") ||
                zhPlayed != QString::fromUtf8("å·²æ’­æ”¾") ||
                zhNexts != QString::fromUtf8("å³å°†æ’­æ”¾")) {
                qWarning() << "[Test] Chinese QueueView translation mismatch!";
                pass = false;
            }

            updateAppTranslation("ja");
            QString jaQueue = QCoreApplication::translate("QueueView", "Playback Queue");
            QString jaEmpty = QCoreApplication::translate("QueueView", "Queue is empty");
            QString jaNoPlayed = QCoreApplication::translate("QueueView", "No played tracks");
            QString jaPlayed = QCoreApplication::translate("QueueView", "Played");
            QString jaNexts = QCoreApplication::translate("QueueView", "Nexts");
            qInfo() << "[Test] Japanese - Queue:" << jaQueue << "Empty:" << jaEmpty << "NoPlayed:" << jaNoPlayed
                    << "Played:" << jaPlayed << "Nexts:" << jaNexts;
            if (jaQueue != QString::fromUtf8("å†ç”Ÿã‚­ãƒ¥ãƒ¼") ||
                jaEmpty != QString::fromUtf8("ã‚­ãƒ¥ãƒ¼ã¯ç©ºã§ã™") ||
                jaNoPlayed != QString::fromUtf8("å†ç”Ÿå±¥æ­´ã¯ã‚ã‚Šã¾ã›ã‚“") ||
                jaPlayed != QString::fromUtf8("å†ç”Ÿæ¸ˆã¿") ||
                jaNexts != QString::fromUtf8("æ¬¡å†ç”Ÿ")) {
                qWarning() << "[Test] Japanese QueueView translation mismatch!";
                pass = false;
            }

            updateAppTranslation(ConfigManager::instance()->language());
        }

        qInfo() << "=== Phase 7 Queue Integration Test Result:" << (pass ? "PASSED" : "FAILED") << "===";
        QTimer::singleShot(100, &app, [pass]() {
            QCoreApplication::exit(pass ? 0 : 1);
        });
    }

    if (app.arguments().contains("--test-phase8") || app.arguments().contains("--test-playlist") || app.arguments().contains("--test-eq")) {
        qInfo() << "=== Testing Phase 8: SearchView i18n, PlaylistsView & EqualizerView Parity ===";
        bool pass = true;

        if (mainWindow) {
            // 1. Verify SearchView i18n translations
            updateAppTranslation("zh");
            QString zhSearchSub = QCoreApplication::translate("SearchView", "Search tracks, artists, and albums");
            qInfo() << "[Test] Chinese SearchView subtitle:" << zhSearchSub;
            if (zhSearchSub != QString::fromUtf8("æœç´¢æ­Œæ›²ã€æ­Œæ‰‹æˆ–ä¸“è¾‘")) {
                qWarning() << "[Test] Chinese SearchView subtitle translation mismatch!" << zhSearchSub;
                pass = false;
            }

            updateAppTranslation("ja");
            QString jaSearchSub = QCoreApplication::translate("SearchView", "Search tracks, artists, and albums");
            qInfo() << "[Test] Japanese SearchView subtitle:" << jaSearchSub;
            if (jaSearchSub != QString::fromUtf8("ãƒˆãƒ©ãƒƒã‚¯ã€ã‚¢ãƒ¼ãƒ†ã‚£ã‚¹ãƒˆã€ã‚¢ãƒ«ãƒãƒ ã‚’æ¤œç´¢")) {
                qWarning() << "[Test] Japanese SearchView subtitle translation mismatch!" << jaSearchSub;
                pass = false;
            }
            updateAppTranslation(ConfigManager::instance()->language());

            // 2. Verify PlaylistsView mounting and features
            mainWindow->setProperty("currentTab", "playlist");
            QCoreApplication::processEvents();

            QObject *plView = mainWindow->findChild<QObject*>("playlistsView");
            qInfo() << "[Test] playlistsView object found:" << (plView != nullptr);
            if (!plView) {
                qWarning() << "[Test] playlistsView QML component missing!";
                pass = false;
            }

            auto *libMgr = LibraryManager::instance();

            // Test Favorites
            int initialFavs = libMgr->favoriteCount();
            QString testTrack = "C:/rhx_test_track_favorites.flac";
            libMgr->toggleFavorite(testTrack);
            if (!libMgr->isFavorite(testTrack) || libMgr->favoriteCount() != initialFavs + 1) {
                qWarning() << "[Test] toggleFavorite add failed!";
                pass = false;
            }

            libMgr->selectPlaylist("__favorites__");
            if (!libMgr->currentPlaylistIsFavorites()) {
                qWarning() << "[Test] currentPlaylistIsFavorites failed!";
                pass = false;
            }

            libMgr->toggleFavorite(testTrack);
            if (libMgr->isFavorite(testTrack) || libMgr->favoriteCount() != initialFavs) {
                qWarning() << "[Test] toggleFavorite remove failed!";
                pass = false;
            }

            // Test Custom Playlist lifecycle (create, rename, add track, remove track, delete)
            int initialPlCount = libMgr->playlistCount();
            libMgr->createPlaylist("Rock Classics 1980s");
            int afterCreateCount = libMgr->playlistCount();
            if (afterCreateCount != initialPlCount + 1) {
                qWarning() << "[Test] createPlaylist failed! count:" << afterCreateCount;
                pass = false;
            }

            // Find created playlist ID
            QString createdId;
            const auto &pls = libMgr->playlistsModel()->playlists();
            for (const auto &p : pls) {
                if (p.name == "Rock Classics 1980s") {
                    createdId = p.id;
                    break;
                }
            }

            if (createdId.isEmpty()) {
                qWarning() << "[Test] Could not find created playlist!";
                pass = false;
            } else {
                // Rename
                libMgr->renamePlaylist(createdId, "Hard Rock Anthems");
                PlaylistItem renamedItem = libMgr->playlistsModel()->findPlaylist(createdId);
                if (renamedItem.name != "Hard Rock Anthems") {
                    qWarning() << "[Test] renamePlaylist failed! Name:" << renamedItem.name;
                    pass = false;
                }

                // Add track
                QString sampleSong = "C:/rhx_sample_song.flac";
                libMgr->addTrackToPlaylist(createdId, sampleSong);
                libMgr->selectPlaylist(createdId);
                if (libMgr->currentPlaylistName() != "Hard Rock Anthems") {
                    qWarning() << "[Test] selectPlaylist failed! Current name:" << libMgr->currentPlaylistName();
                    pass = false;
                }
                if (libMgr->playlistTracksModel()->count() != 1) {
                    qWarning() << "[Test] addTrackToPlaylist failed! Track count:" << libMgr->playlistTracksModel()->count();
                    pass = false;
                }

                // Remove track
                libMgr->removeTrackFromPlaylist(createdId, sampleSong);
                if (libMgr->playlistTracksModel()->count() != 0) {
                    qWarning() << "[Test] removeTrackFromPlaylist failed! Track count:" << libMgr->playlistTracksModel()->count();
                    pass = false;
                }

                // Delete playlist
                libMgr->deletePlaylist(createdId);
                if (libMgr->playlistCount() != initialPlCount) {
                    qWarning() << "[Test] deletePlaylist failed! Count:" << libMgr->playlistCount();
                    pass = false;
                }
            }

            // 3. Verify EqualizerView mounting and AudioEngine EQ
            mainWindow->setProperty("currentTab", "eq");
            QCoreApplication::processEvents();

            QObject *eqView = mainWindow->findChild<QObject*>("equalizerView");
            qInfo() << "[Test] equalizerView object found:" << (eqView != nullptr);
            if (!eqView) {
                qWarning() << "[Test] equalizerView QML component missing!";
                pass = false;
            }

            auto *audioEng = AudioEngine::instance();

            // Test EQ Enabled
            audioEng->setEqEnabled(true);
            if (!audioEng->eqEnabled()) {
                qWarning() << "[Test] setEqEnabled(true) failed!";
                pass = false;
            }

            // Test Preamp
            audioEng->setEqPreamp(4.5f);
            if (std::abs(audioEng->eqPreamp() - 4.5f) > 0.05f) {
                qWarning() << "[Test] setEqPreamp(4.5) failed! Value:" << audioEng->eqPreamp();
                pass = false;
            }

            // Test Preset Apply (Rock)
            audioEng->applyEqPreset("Rock");
            if (audioEng->eqPreset() != "Rock") {
                qWarning() << "[Test] applyEqPreset(Rock) failed! Preset:" << audioEng->eqPreset();
                pass = false;
            }
            if (audioEng->eqBands().size() != 10 || std::abs(audioEng->eqBands()[0] - 4.5f) > 0.05f || std::abs(audioEng->eqBands()[9] - 4.0f) > 0.05f) {
                qWarning() << "[Test] Rock preset bands mismatch! 31Hz:" << audioEng->eqBands()[0] << "16kHz:" << audioEng->eqBands()[9];
                pass = false;
            }

            // Test Custom Band Modification
            audioEng->setEqBand(0, -6.0f);
            if (audioEng->eqPreset() != "Custom") {
                qWarning() << "[Test] Modifying band did not switch to Custom preset! Got:" << audioEng->eqPreset();
                pass = false;
            }
            if (std::abs(audioEng->eqBands()[0] - (-6.0f)) > 0.05f) {
                qWarning() << "[Test] setEqBand failed! Band 0:" << audioEng->eqBands()[0];
                pass = false;
            }

            // Test Reset (Phase 9 requirement: Reset only zeroes 10 bands without turning off EQ)
            audioEng->setEqEnabled(true);
            audioEng->resetEq();
            if (!audioEng->eqEnabled()) {
                qWarning() << "[Test] resetEq should NOT disable EQ!";
                pass = false;
            }
            if (std::abs(audioEng->eqPreamp()) > 0.05f) {
                qWarning() << "[Test] resetEq did not reset preamp!";
                pass = false;
            }
            if (audioEng->eqPreset() != "Flat") {
                qWarning() << "[Test] resetEq did not set preset to Flat! Got:" << audioEng->eqPreset();
                pass = false;
            }
            for (int b = 0; b < 10; ++b) {
                if (std::abs(audioEng->eqBands()[b]) > 0.05f) {
                    qWarning() << "[Test] resetEq band" << b << "not zero:" << audioEng->eqBands()[b];
                    pass = false;
                }
            }

            // 4. Test PlaylistsView and EqualizerView i18n
            updateAppTranslation("zh");
            QString zhPlTitle = QCoreApplication::translate("PlaylistsView", "Create Playlist");
            QString zhEqTitle = QCoreApplication::translate("EqualizerView", "Equalizer");
            qInfo() << "[Test] Chinese - PlTitle:" << zhPlTitle << "EqTitle:" << zhEqTitle;
            if (zhPlTitle != QString::fromUtf8("æ–°å»ºæ­Œå•") || zhEqTitle != QString::fromUtf8("å‡è¡¡å™¨")) {
                qWarning() << "[Test] Chinese Playlists/EQ translations mismatch!";
                pass = false;
            }

            updateAppTranslation("ja");
            QString jaPlTitle = QCoreApplication::translate("PlaylistsView", "Create Playlist");
            QString jaEqTitle = QCoreApplication::translate("EqualizerView", "Equalizer");
            qInfo() << "[Test] Japanese - PlTitle:" << jaPlTitle << "EqTitle:" << jaEqTitle;
            if (jaPlTitle != QString::fromUtf8("ãƒ—ãƒ¬ã‚¤ãƒªã‚¹ãƒˆã‚’ä½œæˆ") || jaEqTitle != QString::fromUtf8("ã‚¤ã‚³ãƒ©ã‚¤ã‚¶ãƒ¼")) {
                qWarning() << "[Test] Japanese Playlists/EQ translations mismatch!";
                pass = false;
            }
            updateAppTranslation(ConfigManager::instance()->language());
        }

        qInfo() << "=== Phase 8 Playlists & Equalizer Parity Test Result:" << (pass ? "PASSED" : "FAILED") << "===";
        QTimer::singleShot(100, &app, [pass]() {
            QCoreApplication::exit(pass ? 0 : 1);
        });
    }

    if (app.arguments().contains("--test-phase9")) {
        qInfo() << "=== Testing Phase 9: Desktop Core, Native Integration, Multi-Selection & EQ Concurrency ===";
        bool pass = true;

        auto *audioEng = AudioEngine::instance();
        auto *libMgr = LibraryManager::instance();

        // 1. Verify EQ Reset State Machine (bands reset to Flat, eqEnabled remains true)
        audioEng->setEqEnabled(true);
        audioEng->setEqBand(2, 6.0f);
        audioEng->setEqPreamp(3.0f);
        audioEng->resetEq();
        if (!audioEng->eqEnabled()) {
            qWarning() << "[Test-Phase9] EQ was unexpectedly disabled after resetEq()!";
            pass = false;
        }
        if (audioEng->eqPreset() != "Flat" || std::abs(audioEng->eqPreamp()) > 0.01f || std::abs(audioEng->eqBands()[2]) > 0.01f) {
            qWarning() << "[Test-Phase9] EQ gains were not zeroed after resetEq()!";
            pass = false;
        }

        // 2. High-Frequency EQ Concurrency Guard (Test rapid parameter changes without crash)
        for (int step = 0; step < 50; ++step) {
            float val = (step % 2 == 0) ? 6.0f : -6.0f;
            audioEng->setEqBand(step % 10, val);
            audioEng->setEqPreamp(val * 0.5f);
        }
        audioEng->resetEq();
        qInfo() << "[Test-Phase9] High-frequency EQ adjustment completed cleanly without deadlock.";

        // 3. AudioEngine insertTracksNext
        QStringList queueInsertTest = { "C:/rhx_test_track_1.mp3", "C:/rhx_test_track_2.mp3" };
        audioEng->insertTracksNext(queueInsertTest);
        qInfo() << "[Test-Phase9] insertTracksNext executed without errors.";

        // 4. LibraryManager Desktop Batch Methods
        // Batch Favorites
        QStringList favBatch = { "C:/fav_track_a.flac", "C:/fav_track_b.flac" };
        libMgr->toggleFavorites(favBatch);
        if (!libMgr->isFavorite("C:/fav_track_a.flac") || !libMgr->isFavorite("C:/fav_track_b.flac")) {
            qWarning() << "[Test-Phase9] Batch toggleFavorites add failed!";
            pass = false;
        }
        libMgr->toggleFavorites(favBatch); // toggle back
        if (libMgr->isFavorite("C:/fav_track_a.flac") || libMgr->isFavorite("C:/fav_track_b.flac")) {
            qWarning() << "[Test-Phase9] Batch toggleFavorites remove failed!";
            pass = false;
        }

        // Batch Add to Playlist & Batch Remove from Playlist (Phase 9.1)
        libMgr->createPlaylist("Phase 9 Batch Playlist");
        QString batchPlId;
        for (const auto &p : libMgr->playlistsModel()->playlists()) {
            if (p.name == "Phase 9 Batch Playlist") {
                batchPlId = p.id;
                break;
            }
        }
        if (batchPlId.isEmpty()) {
            qWarning() << "[Test-Phase9] Failed to create Phase 9 Batch Playlist!";
            pass = false;
        } else {
            libMgr->addTracksToPlaylist(batchPlId, { "C:/test_pl_1.mp3", "C:/test_pl_2.mp3" });
            libMgr->selectPlaylist(batchPlId);
            if (libMgr->playlistTracksModel()->count() < 2) {
                qWarning() << "[Test-Phase9] addTracksToPlaylist batch failed! count:" << libMgr->playlistTracksModel()->count();
                pass = false;
            }

            // Test Phase 9.1: Playlist Sorting
            libMgr->sortPlaylistTracks("title_asc");
            qInfo() << "[Test-Phase9] sortPlaylistTracks executed successfully.";

            // Test Phase 9.1: Batch Remove from Playlist
            libMgr->removeTracksFromPlaylist(batchPlId, { "C:/test_pl_1.mp3", "C:/test_pl_2.mp3" });
            libMgr->selectPlaylist(batchPlId);
            if (libMgr->playlistTracksModel()->count() != 0) {
                qWarning() << "[Test-Phase9] removeTracksFromPlaylist batch failed! count:" << libMgr->playlistTracksModel()->count();
                pass = false;
            } else {
                qInfo() << "[Test-Phase9] removeTracksFromPlaylist verified: 0 tracks remain.";
            }

            libMgr->deletePlaylist(batchPlId);
        }

        // Test Phase 9.1: Brand Vector Icon Validity
        QSvgRenderer brandSvg(QStringLiteral(":/assets/icons/app_icon.svg"));
        if (!brandSvg.isValid()) {
            qWarning() << "[Test-Phase9] app_icon.svg failed to load into QSvgRenderer!";
            pass = false;
        } else {
            qInfo() << "[Test-Phase9] app_icon.svg loaded successfully. Default size:" << brandSvg.defaultSize();
        }

        // TrackModel Range Selection API
        TrackModel testModel;
        TrackItem ti1; ti1.path = "track_1.mp3";
        TrackItem ti2; ti2.path = "track_2.mp3";
        TrackItem ti3; ti3.path = "track_3.mp3";
        testModel.addTrack(ti1);
        testModel.addTrack(ti2);
        testModel.addTrack(ti3);
        QStringList range = testModel.getPathsInRange(0, 2);
        if (range.size() != 3 || range[0] != "track_1.mp3" || range[2] != "track_3.mp3") {
            qWarning() << "[Test-Phase9] TrackModel getPathsInRange failed!" << range;
            pass = false;
        }
        if (testModel.pathAt(1) != "track_2.mp3") {
            qWarning() << "[Test-Phase9] TrackModel pathAt failed!" << testModel.pathAt(1);
            pass = false;
        }

        // Track Details Metadata Map
        QVariantMap details = libMgr->getTrackDetails("C:/rhx_test_track_1.mp3");
        if (!details.contains("title") || !details.contains("durationStr") || !details.contains("fileSizeStr")) {
            qWarning() << "[Test-Phase9] getTrackDetails missing expected fields!" << details;
            pass = false;
        }

        // 5. Verify UI Dialogs and Components in QML Root
        if (mainWindow) {
            QObject *trackDlg = mainWindow->findChild<QObject*>("trackInfoDialog");
            QObject *plDlg = mainWindow->findChild<QObject*>("playlistSelectDialog");
            QObject *ctxMenu = mainWindow->findChild<QObject*>("m3ContextMenu");
            QObject *splash = mainWindow->findChild<QObject*>("splashScreen");

            qInfo() << "[Test-Phase9] trackInfoDialog found:" << (trackDlg != nullptr);
            qInfo() << "[Test-Phase9] playlistSelectDialog found:" << (plDlg != nullptr);
            qInfo() << "[Test-Phase9] m3ContextMenu found:" << (ctxMenu != nullptr);
            qInfo() << "[Test-Phase9] splashScreen found:" << (splash != nullptr);

            if (!trackDlg || !plDlg || !ctxMenu || !splash) {
                qWarning() << "[Test-Phase9] One or more required QML modal/dialog components missing!";
                pass = false;
            }

            // Test Context Menu show & close methods
            if (ctxMenu) {
                QMetaObject::invokeMethod(ctxMenu, "show",
                    Q_ARG(QVariant, 100),
                    Q_ARG(QVariant, 100),
                    Q_ARG(QVariant, QStringList{"C:/rhx_test_track_1.mp3"}),
                    Q_ARG(QVariant, "Test Title"),
                    Q_ARG(QVariant, "Test Artist"),
                    Q_ARG(QVariant, "library"));
                QMetaObject::invokeMethod(ctxMenu, "close");
            }

            // Test Playlist Select Dialog open & close
            if (plDlg) {
                QMetaObject::invokeMethod(plDlg, "openForTracks",
                    Q_ARG(QVariant, QStringList{"C:/rhx_test_track_1.mp3"}));
                QMetaObject::invokeMethod(plDlg, "close");
            }

            // Test Track Info Dialog show & close
            if (trackDlg) {
                QMetaObject::invokeMethod(trackDlg, "showTrack",
                    Q_ARG(QVariant, "C:/rhx_test_track_1.mp3"));
                QMetaObject::invokeMethod(trackDlg, "close");
            }

            // Test Dynamic Seed Color Changing & Automatic QSettings Persistence (No Save button needed)
            ConfigManager::instance()->setSeedColor("#DE3730");
            QSettings testSettings(PathManager::instance()->configFile(), QSettings::IniFormat);
            if (ConfigManager::instance()->seedColor().toUpper() != "#DE3730" ||
                testSettings.value("Appearance/SeedColor").toString().toUpper() != "#DE3730") {
                qWarning() << "[Test-Phase9] Dynamic seed color change or auto-save failed!";
                pass = false;
            }
            ConfigManager::instance()->setSeedColor("#39C5BB"); // restore Miku Teal
            if (testSettings.value("Appearance/SeedColor").toString().toUpper() != "#39C5BB") {
                qWarning() << "[Test-Phase9] Reset seed color auto-save failed!";
                pass = false;
            }
            qInfo() << "[Test-Phase9.7] Live seed color change and immediate QSettings auto-save verified.";

            // Phase 10.1 Automated Assertions: PathManager Directory Topology & Portable Mode Isolation
            auto *pm = PathManager::instance();
            if (pm->configDir().isEmpty() || pm->dataDir().isEmpty() || pm->cacheDir().isEmpty()) {
                qWarning() << "[Test-Phase10.1] Standard directories are empty!";
                pass = false;
            }
            if (!pm->configFile().endsWith("/config.ini")) {
                qWarning() << "[Test-Phase10.1] configFile does not end with config.ini! Actual:" << pm->configFile();
                pass = false;
            }
            if (!pm->libraryCacheFile().endsWith("/library_cache.json")) {
                qWarning() << "[Test-Phase10.1] libraryCacheFile does not end with library_cache.json!";
                pass = false;
            }
            if (!pm->playlistsFile().endsWith("/playlists.json")) {
                qWarning() << "[Test-Phase10.1] playlistsFile does not end with playlists.json!";
                pass = false;
            }
            if (!pm->favoritesFile().endsWith("/favorites.json")) {
                qWarning() << "[Test-Phase10.1] favoritesFile does not end with favorites.json!";
                pass = false;
            }

            // Verify directories exist on disk
            pm->ensureDirsExist();
            if (!QDir(pm->configDir()).exists() || !QDir(pm->dataDir()).exists() || !QDir(pm->cacheDir()).exists()) {
                qWarning() << "[Test-Phase10.1] ensureDirsExist failed to create directories!";
                pass = false;
            }

            // Verify Portable Mode simulation
            bool originalPortable = pm->isPortable();
            QString originalConfigDir = pm->configDir();
            pm->setPortableMode(true);
            if (!pm->isPortable()) {
                qWarning() << "[Test-Phase10.1] Failed to toggle portable mode!";
                pass = false;
            }
            if (!pm->configDir().contains("portable")) {
                qWarning() << "[Test-Phase10.1] Portable configDir does not contain 'portable'!";
                pass = false;
            }
            pm->setPortableMode(originalPortable);
            if (pm->configDir() != originalConfigDir) {
                qWarning() << "[Test-Phase10.1] Failed to restore standard paths!";
                pass = false;
            }

            // Verify Avatar Local Copy & Reset
            {
                QString dummyAvatar = QDir::tempPath() + "/0rhx_dummy_avatar.png";
                QFile dummyFile(dummyAvatar);
                if (dummyFile.open(QIODevice::WriteOnly)) {
                    dummyFile.write("DUMMY_AVATAR_IMAGE");
                    dummyFile.close();
                    ConfigManager::instance()->setAvatar(dummyAvatar);
                    QString setAv = ConfigManager::instance()->avatar();
                    if (setAv.isEmpty() || !setAv.contains("user_avatar")) {
                        qWarning() << "[Test-Phase10.1] setAvatar did not copy avatar to avatarsDir! Current:" << setAv;
                        pass = false;
                    }
                    ConfigManager::instance()->resetAvatar();
                    if (ConfigManager::instance()->hasCustomAvatar()) {
                        qWarning() << "[Test-Phase10.1] resetAvatar failed to clear custom avatar!";
                        pass = false;
                    }
                    if (ConfigManager::instance()->avatar().contains("user_avatar")) {
                        qWarning() << "[Test-Phase10.1] resetAvatar did not revert avatar to default!";
                        pass = false;
                    }
                    QFile::remove(dummyAvatar);
                }
            }
            qInfo() << "[Test-Phase10.1] PathManager topology, portable mode isolation & avatar persistence verified.";

            // Phase 13 Automated Assertions: Single Standard AppData Directory & Legacy Migration
            if (!QCoreApplication::organizationName().isEmpty()) {
                qWarning() << "[Test-Phase13.1] organizationName should be empty to prevent nested directories! Got:"
                           << QCoreApplication::organizationName();
                pass = false;
            }
            {
#if defined(Q_OS_WIN)
                QString localBase = QString::fromLocal8Bit(qgetenv("LOCALAPPDATA"));
                if (localBase.isEmpty()) localBase = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
                QString legacyDir = QDir::cleanPath(QDir::fromNativeSeparators(localBase) + "/0rhx");
                QString targetDir = QDir::cleanPath(QDir::fromNativeSeparators(localBase) + "/0rhxPlayer");
#else
                QString legacyDir = QDir::homePath() + "/.config/0rhx";
                QString targetDir = QDir::homePath() + "/.config/0rhxPlayer";
#endif
                QDir().mkpath(legacyDir);
                QFile testLegacy(legacyDir + "/migration_test.tmp");
                if (testLegacy.open(QIODevice::WriteOnly)) {
                    testLegacy.write("MIGRATION_OK");
                    testLegacy.close();
                }
                pm->migrateLegacyDirs();
                if (QDir(legacyDir).exists()) {
                    qWarning() << "[Test-Phase13.1] Legacy directory still exists after migrateLegacyDirs():" << legacyDir;
                    pass = false;
                }
                QString migratedFile = targetDir + "/migration_test.tmp";
                if (!QFile::exists(migratedFile)) {
                    qWarning() << "[Test-Phase13.1] Migrated file not found in target dir:" << migratedFile;
                    pass = false;
                } else {
                    QFile::remove(migratedFile);
                }
                qInfo() << "[Test-Phase13.1] Legacy 0rhx directory migration and cleanup verified.";
            }

            // Phase 9.8 Automated Assertions: Symmetrical Palette Padding & Bottom Inset
            QObject *palPopup = mainWindow->findChild<QObject*>("palettePopup");
            if (!palPopup) {
                qWarning() << "[Test-Phase9.8] palettePopup not found in QML hierarchy!";
                pass = false;
            } else {
                qreal pPad = palPopup->property("padding").toReal();
                qreal pTopPad = palPopup->property("topPadding").toReal();
                qreal pBottomPad = palPopup->property("bottomPadding").toReal();
                qreal pLeftPad = palPopup->property("leftPadding").toReal();
                qreal pRightPad = palPopup->property("rightPadding").toReal();
                qreal pWidth = palPopup->property("width").toReal();
                qInfo() << "[Test-Phase9.8] palettePopup geometry verified - padding:" << pPad
                        << "topPadding:" << pTopPad << "bottomPadding:" << pBottomPad
                        << "leftPadding:" << pLeftPad << "rightPadding:" << pRightPad
                        << "width:" << pWidth;
                if (pPad != 16.0 || pTopPad != 16.0 || pBottomPad != 16.0 ||
                    pLeftPad != 16.0 || pRightPad != 16.0) {
                    qWarning() << "[Test-Phase9.8] palettePopup does not have symmetrical 16px padding!";
                    pass = false;
                }
            }

            // Phase 10 / 12 Automated Assertions: Application Version 1.2.2
            if (QCoreApplication::applicationVersion() != "1.2.2") {
                qWarning() << "[Test-Phase10] Application version is not 1.2.2! Current:" << QCoreApplication::applicationVersion();
                pass = false;
            } else {
                qInfo() << "[Test-Phase10] Application version verified:" << QCoreApplication::applicationVersion();
            }

            // Phase 9.4 Automated Assertions:
            // 1. Inline playlist creation with returned ID
            QString inlinePlId = libMgr->createPlaylist("Phase 9.4 Inline Test PL");
            if (inlinePlId.isEmpty()) {
                qWarning() << "[Test-Phase9.4] createPlaylist failed to return valid ID!";
                pass = false;
            }
            // 2. createPlaylistWithTracks
            QString inlinePlId2 = libMgr->createPlaylistWithTracks("Phase 9.4 Auto Add PL", QStringList{"C:/auto_add_1.mp3", "C:/auto_add_2.mp3"});
            if (inlinePlId2.isEmpty()) {
                qWarning() << "[Test-Phase9.4] createPlaylistWithTracks failed to return valid ID!";
                pass = false;
            }
            PlaylistItem foundPl = libMgr->playlistsModel()->findPlaylist(inlinePlId2);
            if (foundPl.trackPaths.size() != 2) {
                qWarning() << "[Test-Phase9.4] createPlaylistWithTracks did not add tracks properly!" << foundPl.trackPaths;
                pass = false;
            }
            libMgr->deletePlaylist(inlinePlId);
            libMgr->deletePlaylist(inlinePlId2);

            // 3. Path normalization for isFavorite / toggleFavorite
            libMgr->toggleFavorite("C:/music/track_test.mp3");
            if (!libMgr->isFavorite("c:\\music\\track_test.mp3")) {
                qWarning() << "[Test-Phase9.4] isFavorite failed case/slash-insensitive check!";
                pass = false;
            }
            libMgr->toggleFavorite("c:\\music\\track_test.mp3");
            if (libMgr->isFavorite("C:/music/track_test.mp3")) {
                qWarning() << "[Test-Phase9.4] toggleFavorite failed to remove on different slash/case!";
                pass = false;
            }

            // 4. Verify new SVGs: heart_outline.svg and playlist_add.svg
            QSvgRenderer heartOutSvg(QStringLiteral(":/assets/icons/heart_outline.svg"));
            QSvgRenderer plAddSvg(QStringLiteral(":/assets/icons/playlist_add.svg"));
            if (!heartOutSvg.isValid() || !plAddSvg.isValid()) {
                qWarning() << "[Test-Phase9.4] heart_outline.svg or playlist_add.svg failed to load into QSvgRenderer!";
                pass = false;
            }
        }

        qInfo() << "=== Phase 9 Live Automation Test Result:" << (pass ? "PASSED" : "FAILED") << "===";
        QTimer::singleShot(100, &app, [pass]() {
            QCoreApplication::exit(pass ? 0 : 1);
        });
    }

    if (app.arguments().contains("--test-plugin") || app.arguments().contains("--test-phase16")) {
        bool pass = true;
        qInfo() << "=== Starting Plugin Architecture Integration Test (Phase 16) ===";

            // 1. Verify PathManager plugin directories
            auto *pm = PathManager::instance();
            QString pDir = pm->pluginsDir();
            QString pcDir = pm->pluginsCacheDir();
            if (pDir.isEmpty() || pcDir.isEmpty()) {
                qWarning() << "[Test-Plugin] pluginsDir or pluginsCacheDir is empty!";
                pass = false;
            }
            if (!QDir(pDir).exists() || !QDir(pcDir).exists()) {
                qWarning() << "[Test-Plugin] pluginsDir or pluginsCacheDir does not exist on disk!";
                pass = false;
            }

            // 2. Verify ConfigManager plugin source settings
            auto *cm = ConfigManager::instance();
            QString defaultSrc = cm->pluginSource();
            if (defaultSrc != "https://raw.githubusercontent.com/RinCynar/0rhxPlayer-Plugins/main/index.md") {
                qWarning() << "[Test-Plugin] Unexpected default plugin source:" << defaultSrc;
                pass = false;
            }
            cm->setPluginSource("https://custom-mirror.example.com/index.md");
            if (cm->pluginSource() != "https://custom-mirror.example.com/index.md") {
                qWarning() << "[Test-Plugin] Failed to set custom plugin source!";
                pass = false;
            }
            cm->resetPluginSource();
            if (cm->pluginSource() != "https://raw.githubusercontent.com/RinCynar/0rhxPlayer-Plugins/main/index.md") {
                qWarning() << "[Test-Plugin] Failed to reset plugin source!";
                pass = false;
            }

            // 3. Verify Markdown Index Parser & Relative Path Resolution
            auto *mgr = PluginManager::instance();
            QString sampleIndex =
                "---\n"
                "plugins:\n"
                "  - id: \"com.test.stream\"\n"
                "    name: \"Stream Test\"\n"
                "    version: \"1.2.0\"\n"
                "    author: \"Tester\"\n"
                "    description: \"Streaming audio service\"\n"
                "    category: \"NetService\"\n"
                "    path: \"Test/gunmu.0px\"\n"
                "  - id: \"com.test.lrc\"\n"
                "    name: \"Lyrics Test\"\n"
                "    version: \"2.0.0\"\n"
                "    author: \"Tester\"\n"
                "    description: \"Lyrics fetcher\"\n"
                "    category: \"Lyrics\"\n"
                "---\n"
                "# Market Index Document\n";
            bool parseOk = mgr->parseIndexMarkdown(sampleIndex);
            if (!parseOk || mgr->marketPlugins().size() < 2) {
                qWarning() << "[Test-Plugin] parseIndexMarkdown failed or returned insufficient items! Count:" << mgr->marketPlugins().size();
                pass = false;
            } else {
                QVariantMap first = mgr->marketPlugins().first().toMap();
                if (first["packageUrl"].toString() != "https://raw.githubusercontent.com/RinCynar/0rhxPlayer-Plugins/main/Test/gunmu.0px") {
                    qWarning() << "[Test-Plugin] Relative path resolution mismatch:" << first["packageUrl"].toString();
                    pass = false;
                }

                // Verify Dynamic Categories Extraction
                QStringList cats = mgr->categories();
                if (!cats.contains("All") || !cats.contains("Installed") || !cats.contains("NetService") || !cats.contains("Lyrics")) {
                    qWarning() << "[Test-Plugin] Categories dynamic extraction missing expected items:" << cats;
                    pass = false;
                }
                if (cats.contains("Metadata")) {
                    qWarning() << "[Test-Plugin] Categories contained ghost/hardcoded items not present in data:" << cats;
                    pass = false;
                }
            }

            // 4. Test Installing a mock .0px plugin
            QString tempPkgDir = pm->pluginsCacheDir() + "/mock_package_src";
            QDir().mkpath(tempPkgDir + "/views");
            QDir().mkpath(tempPkgDir + "/scripts");

            QFile manifest(tempPkgDir + "/plugin.json");
            if (manifest.open(QIODevice::WriteOnly)) {
                QJsonObject root;
                root["id"] = "com.rincynar.echotest";
                root["name"] = "Echo Test Plugin";
                root["version"] = "1.0.0";
                root["author"] = "RinCynar";
                root["description"] = "Mock test extension for Phase 16 validation";
                root["category"] = "Test";
                
                QJsonObject sidebar;
                sidebar["title"] = "Echo View";
                sidebar["icon"] = "qrc:/assets/icons/pen.svg";
                sidebar["route"] = "echo_view";
                sidebar["schema"] = "views/main.json";
                root["sidebar"] = sidebar;

                QJsonObject hooks;
                hooks["search"] = true;
                hooks["lyricsProvider"] = true;
                root["hooks"] = hooks;

                manifest.write(QJsonDocument(root).toJson());
                manifest.close();
            }

            QFile schemaFile(tempPkgDir + "/views/main.json");
            if (schemaFile.open(QIODevice::WriteOnly)) {
                QJsonObject sc;
                sc["type"] = "page";
                sc["title"] = "Echo View Native Page";
                schemaFile.write(QJsonDocument(sc).toJson());
                schemaFile.close();
            }

            QFile scriptFile(tempPkgDir + "/scripts/main.js");
            if (scriptFile.open(QIODevice::WriteOnly)) {
                QString jsCode =
                    "module.exports = {\n"
                    "    onHook: function(hookType, params) {\n"
                    "        if (hookType === 'search') {\n"
                    "            return [{ title: 'Echo Night Song', artist: 'Echo Artist', album: 'Echo Album' }];\n"
                    "        }\n"
                    "        if (hookType === 'lyricsProvider') {\n"
                    "            return { lrc: '[00:01.00]Echo Lyric Line 1\\n[00:05.00]Echo Lyric Line 2' };\n"
                    "        }\n"
                    "        return null;\n"
                    "    }\n"
                    "};\n";
                scriptFile.write(jsCode.toUtf8());
                scriptFile.close();
            }

            // Install directly from folder archive extraction
            bool installed = mgr->installPluginFrom0px(tempPkgDir);
            if (!installed || !mgr->isPluginEnabled("com.rincynar.echotest")) {
                qWarning() << "[Test-Plugin] installPluginFrom0px failed or plugin not enabled! Last error:" << mgr->lastErrorMessage();
                pass = false;
            }

            // Verify sidebar registration in ConfigManager
            bool navFound = false;
            for (const auto &item : cm->allNavItems()) {
                QVariantMap m = item.toMap();
                if (m.value("id").toString() == "plugin:com.rincynar.echotest") {
                    navFound = true;
                    if (m.value("title").toString() != "Echo View") {
                        qWarning() << "[Test-Plugin] Sidebar nav title mismatch:" << m.value("title").toString();
                        pass = false;
                    }
                    break;
                }
            }
            if (!navFound) {
                qWarning() << "[Test-Plugin] Sidebar item plugin:com.rincynar.echotest not registered in allNavItems!";
                pass = false;
            }

            // Verify Schema Retrieval
            QVariantMap schemaMap = mgr->getPluginViewSchema("com.rincynar.echotest");
            if (schemaMap.value("title").toString() != "Echo View Native Page") {
                qWarning() << "[Test-Plugin] Failed to read schema main.json! Got title:" << schemaMap.value("title").toString();
                pass = false;
            }

            // Verify Search Hook Execution
            QVariantList searchRes = mgr->executeSearchHook("Echo");
            if (searchRes.isEmpty() || searchRes[0].toMap().value("title").toString() != "Echo Night Song") {
                qWarning() << "[Test-Plugin] executeSearchHook failed to return expected results from script!";
                pass = false;
            }

            // Verify Lyrics Provider Hook Execution
            QVariantMap lyricRes = mgr->executeLyricsHook("Echo Song", "Echo Artist");
            if (!lyricRes.contains("lrc") || !lyricRes.value("lrc").toString().contains("Echo Lyric Line 1")) {
                qWarning() << "[Test-Plugin] executeLyricsHook failed to return expected lyrics from script!";
                pass = false;
            }

            // Verify Toggle Enable / Disable
            mgr->setPluginEnabled("com.rincynar.echotest", false);
            if (mgr->isPluginEnabled("com.rincynar.echotest")) {
                qWarning() << "[Test-Plugin] setPluginEnabled(false) failed!";
                pass = false;
            }
            bool visibleInNav = false;
            for (const auto &item : cm->visibleNavItems()) {
                if (item.toMap().value("id").toString() == "plugin:com.rincynar.echotest") {
                    visibleInNav = true;
                    break;
                }
            }
            if (visibleInNav) {
                qWarning() << "[Test-Plugin] Disabled plugin nav item still visible in visibleNavItems!";
                pass = false;
            }

            // Re-enable
            mgr->setPluginEnabled("com.rincynar.echotest", true);
            if (!mgr->isPluginEnabled("com.rincynar.echotest")) {
                qWarning() << "[Test-Plugin] setPluginEnabled(true) failed!";
                pass = false;
            }

            // Test Uninstall
            bool uninstalled = mgr->uninstallPlugin("com.rincynar.echotest");
            if (!uninstalled || mgr->isPluginEnabled("com.rincynar.echotest")) {
                qWarning() << "[Test-Plugin] uninstallPlugin failed!";
                pass = false;
            }
            bool stillInNav = false;
            for (const auto &item : cm->allNavItems()) {
                if (item.toMap().value("id").toString() == "plugin:com.rincynar.echotest") {
                    stillInNav = true;
                    break;
                }
            }
            if (stillInNav) {
                qWarning() << "[Test-Plugin] Uninstalled plugin nav item still found in allNavItems!";
                pass = false;
            }

            // Clean up temporary files
            QDir(tempPkgDir).removeRecursively();

            // 5. Phase 17: Full Host API Surface & Event Bus Verification
            qInfo() << "[Test-Plugin] Verifying Phase 17 Host APIs...";
            if (mgr->getAppVersion() != "1.2.2") {
                qWarning() << "[Test-Plugin] getAppVersion mismatch:" << mgr->getAppVersion();
                pass = false;
            }

            // Audio & Playback Controls
            float origVol = mgr->getVolume();
            mgr->setVolume(0.75f);
            if (std::abs(mgr->getVolume() - 0.75f) > 0.01f) {
                qWarning() << "[Test-Plugin] setVolume / getVolume failed! Got:" << mgr->getVolume();
                pass = false;
            }
            mgr->setVolume(origVol);

            int origMode = mgr->getPlayMode();
            mgr->setPlayMode(2); // Shuffle
            if (mgr->getPlayMode() != 2) {
                qWarning() << "[Test-Plugin] setPlayMode(2) failed!";
                pass = false;
            }
            mgr->setPlayMode(origMode);

            // Equalizer Controls
            bool origEq = mgr->isEqEnabled();
            mgr->setEqEnabled(true);
            mgr->setEqPreamp(2.5f);
            if (!mgr->isEqEnabled() || std::abs(mgr->getEqPreamp() - 2.5f) > 0.1f) {
                qWarning() << "[Test-Plugin] Equalizer host controls failed!";
                pass = false;
            }
            mgr->setEqEnabled(origEq);

            // Lyrics Feed Controls
            bool lyricLoadOk = mgr->loadLrcContent("[00:01.00]Line 1\n[00:04.00]Line 2\n[00:08.00]Line 3");
            if (!lyricLoadOk || !mgr->hasLyrics() || mgr->getLyricCount() != 3) {
                qWarning() << "[Test-Plugin] loadLrcContent failed! hasLyrics:" << mgr->hasLyrics() << "count:" << mgr->getLyricCount();
                pass = false;
            }
            QVariantMap line1 = mgr->getLyricLine(1);
            if (line1.value("text").toString() != "Line 2") {
                qWarning() << "[Test-Plugin] getLyricLine(1) mismatch:" << line1.value("text").toString();
                pass = false;
            }
            mgr->clearLyrics();
            if (mgr->hasLyrics() || mgr->getLyricCount() != 0) {
                qWarning() << "[Test-Plugin] clearLyrics failed!";
                pass = false;
            }

            // Official Reserved Prefix Validation (top.rincynar.*)
            if (!PluginMetadata::isOfficialPluginId("top.rincynar.netease")) {
                qWarning() << "[Test-Plugin] isOfficialPluginId failed for top.rincynar.netease!";
                pass = false;
            }
            if (PluginMetadata::isOfficialPluginId("com.rincynar.plugin") || PluginMetadata::isOfficialPluginId("top.0rhx.test")) {
                qWarning() << "[Test-Plugin] isOfficialPluginId falsely matched non-official prefix!";
                pass = false;
            }

            // Injected Context Menu & Control Slots Verification
            QString slotPkgDir = pm->pluginsCacheDir() + "/slot_test_pkg";
            QDir().mkpath(slotPkgDir);
            QFile slotManifest(slotPkgDir + "/plugin.json");
            if (slotManifest.open(QIODevice::WriteOnly)) {
                QJsonObject root;
                root["id"] = "top.rincynar.slottest";
                root["name"] = "Slot Test Plugin";
                root["version"] = "1.0.0";
                root["author"] = "RinCynar";
                root["description"] = "Test slot injections";
                root["minAppVersion"] = "1.2.2";

                QJsonObject entries;
                QJsonObject ctxMenu;
                QJsonObject trackAction;
                trackAction["id"] = "test_track_action";
                trackAction["title"] = "Test Injected Action";
                trackAction["icon"] = "qrc:/assets/icons/info.svg";
                ctxMenu["track"] = trackAction;
                entries["contextMenu"] = ctxMenu;

                QJsonObject pbCtrl;
                pbCtrl["id"] = "test_bar_ctrl";
                pbCtrl["title"] = "Test Bar Action";
                pbCtrl["icon"] = "qrc:/assets/icons/plugin.svg";
                entries["playbackControl"] = pbCtrl;

                root["entries"] = entries;
                slotManifest.write(QJsonDocument(root).toJson());
                slotManifest.close();
            }

            if (mgr->installPluginFrom0px(slotPkgDir)) {
                QVariantList menuItems = mgr->getInjectedMenuItems("track");
                bool foundAction = false;
                for (const auto &item : menuItems) {
                    if (item.toMap().value("id").toString() == "test_track_action") {
                        foundAction = true;
                        break;
                    }
                }
                if (!foundAction) {
                    qWarning() << "[Test-Plugin] getInjectedMenuItems('track') did not find injected action!";
                    pass = false;
                }

                QVariantList pbControls = mgr->getInjectedPlaybackControls();
                bool foundControl = false;
                for (const auto &c : pbControls) {
                    if (c.toMap().value("id").toString() == "test_bar_ctrl") {
                        foundControl = true;
                        break;
                    }
                }
                if (!foundControl) {
                    qWarning() << "[Test-Plugin] getInjectedPlaybackControls() did not find injected control!";
                    pass = false;
                }

                bool actionSignalReceived = false;
                QMetaObject::Connection actConn = QObject::connect(mgr, &PluginManager::pluginActionTriggered,
                    [&actionSignalReceived](const QString &pid, const QString &aid, const QString &st, const QVariantMap &data) {
                        Q_UNUSED(st);
                        Q_UNUSED(data);
                        if (pid == "top.rincynar.slottest" && aid == "test_track_action") {
                            actionSignalReceived = true;
                        }
                    });
                mgr->triggerPluginAction("top.rincynar.slottest", "test_track_action", "track");
                if (!actionSignalReceived) {
                    qWarning() << "[Test-Plugin] triggerPluginAction failed to dispatch signal!";
                    pass = false;
                }
                QObject::disconnect(actConn);

                mgr->uninstallPlugin("top.rincynar.slottest");
            } else {
                qWarning() << "[Test-Plugin] Failed to install slot test plugin!";
                pass = false;
            }
            QDir(slotPkgDir).removeRecursively();

            // Phase 20: Persistent Plugin State Store Verification
            qInfo() << "[Test-Plugin] Verifying Phase 20 Persistent Plugin State Store...";
            QString testPid = "top.rincynar.statetest";
            if (mgr->getPluginState(testPid, "quality", "default_val").toString() != "default_val") {
                qWarning() << "[Test-Plugin] State Store fallback default failed!";
                pass = false;
            }
            mgr->setPluginState(testPid, "format", "FLAC");
            mgr->setPluginState(testPid, "sampleRate", "96.0 kHz");
            if (mgr->getPluginState(testPid, "format").toString() != "FLAC" ||
                mgr->getPluginState(testPid, "sampleRate").toString() != "96.0 kHz") {
                qWarning() << "[Test-Plugin] State Store set/get failed!";
                pass = false;
            }
            QVariantMap allSt = mgr->getAllPluginState(testPid);
            if (allSt.value("format").toString() != "FLAC" || allSt.value("sampleRate").toString() != "96.0 kHz") {
                qWarning() << "[Test-Plugin] State Store getAllPluginState failed!";
                pass = false;
            }

            // Phase 20: True Async Task Model & Process Bus Verification
            qInfo() << "[Test-Plugin] Verifying Phase 20 PluginTaskModel async bus...";
            auto *tm = mgr->taskModel();
            if (!tm) {
                qWarning() << "[Test-Plugin] PluginTaskModel instance is null!";
                pass = false;
            } else {
                tm->setPluginFilter("top.rincynar.tasktest");
                QString tid = tm->addTask("top.rincynar.tasktest", "Async Track", "C:/Music/test.flac", "C:/Music/test.wav", "WAV");
                if (tm->count() != 1 || tm->getTask(tid).value("status").toString() != "pending") {
                    qWarning() << "[Test-Plugin] PluginTaskModel addTask failed! count:" << tm->count();
                    pass = false;
                }
                tm->setPluginFilter("other.filter");
                if (tm->count() != 0) {
                    qWarning() << "[Test-Plugin] PluginTaskModel filter failed! Expected 0 got:" << tm->count();
                    pass = false;
                }
                tm->setPluginFilter("top.rincynar.tasktest");
                if (tm->count() != 1) {
                    qWarning() << "[Test-Plugin] PluginTaskModel filter restore failed!";
                    pass = false;
                }
                tm->cancelTask(tid);
                if (tm->getTask(tid).value("status").toString() != "canceled") {
                    qWarning() << "[Test-Plugin] PluginTaskModel cancelTask failed!";
                    pass = false;
                }
                tm->retryTask(tid);
                if (tm->getTask(tid).value("status").toString() != "pending") {
                    qWarning() << "[Test-Plugin] PluginTaskModel retryTask failed!";
                    pass = false;
                }
                tm->clearTasks("top.rincynar.tasktest");
                if (tm->count() != 0) {
                    qWarning() << "[Test-Plugin] PluginTaskModel clearTasks failed!";
                    pass = false;
                }

                // Verify real non-blocking async process execution via startAsyncTask
                mgr->grantPluginPermission("top.rincynar.tasktest", "system:process:execute");
                QVariantMap taskMeta;
                taskMeta["title"] = "Async Echo Task";
                taskMeta["sourcePath"] = "C:/Music/echo.flac";
                QString asyncId = mgr->startAsyncTask("top.rincynar.tasktest", "cmd", QStringList() << "/c" << "echo Task Completed", QString(), taskMeta);
                if (asyncId.isEmpty()) {
                    qWarning() << "[Test-Plugin] startAsyncTask failed to spawn task!";
                    pass = false;
                } else {
                    for (int w = 0; w < 20; ++w) {
                        QCoreApplication::processEvents();
                        QThread::msleep(50);
                        if (tm->getTask(asyncId).value("status").toString() == "completed") break;
                    }
                    QString finalSt = tm->getTask(asyncId).value("status").toString();
                    qInfo() << "[Test-Plugin] startAsyncTask final status:" << finalSt;
                    if (finalSt != "completed") {
                        qWarning() << "[Test-Plugin] startAsyncTask did not complete normally! Got:" << finalSt;
                        pass = false;
                    }
                }
                tm->clearTasks("top.rincynar.tasktest");
            }

            // 6. Test generic QJSEngine script execution and dynamic queue retrieval
            qInfo() << "[Test-Plugin] Testing JavaScript runtime and transcode queue...";
            {
                QJSEngine testEngine;
                QJSValue testObj = testEngine.evaluate(
                    "({ queue: [], onAction: function(a, s, p) { if (a === 'add_to_convert_queue') this.queue.push(p); else if (a === 'clear_queue') this.queue = []; }, "
                    "getQueue: function() { return this.queue; }, clearQueue: function() { this.queue = []; }, "
                    "setFormat: function(f) { this.format = f; } })"
                );
                mgr->registerPluginObject("top.test.actionqueue", testObj, &testEngine);

                QVariantMap trackPayload;
                trackPayload["filePath"] = "C:/Music/test_audio.flac";
                trackPayload["path"] = "C:/Music/test_audio.flac";
                trackPayload["title"] = "Test Audio Track";
                trackPayload["artist"] = "Test Artist";

                mgr->triggerPluginAction("top.test.actionqueue", "add_to_convert_queue", "track", trackPayload);
                QVariantList q = mgr->getPluginQueue("top.test.actionqueue");
                if (q.isEmpty()) {
                    qWarning() << "[Test-Plugin] getPluginQueue returned empty after add_to_convert_queue!";
                    pass = false;
                } else {
                    qInfo() << "[Test-Plugin] Successfully verified mock action queue count:" << q.size();
                }

                // Verify setFormat via callPluginMethod
                mgr->callPluginMethod("top.test.actionqueue", "setFormat", QVariantList() << "wav");

                // Verify runProcess with ffmpeg
                bool procOk = mgr->runProcess("ffmpeg", QStringList() << "-version");
                qInfo() << "[Test-Plugin] runProcess ffmpeg -version result:" << procOk;
                if (!procOk) {
                    qWarning() << "[Test-Plugin] runProcess failed to execute ffmpeg -version!";
                }

                // Clear queue
                mgr->clearPluginQueue("top.test.actionqueue");
                QVariantList emptyQ = mgr->getPluginQueue("top.test.actionqueue");
                if (!emptyQ.isEmpty()) {
                    qWarning() << "[Test-Plugin] clearPluginQueue failed, queue still contains items!";
                    pass = false;
                }
            }

            // 7. Verify Phase 21: SemVer Guard, Permission Sandbox & Atomic Safety
            qInfo() << "[Test-Plugin] Verifying Phase 21 SemVer, Permission Sandbox & Atomic Safety...";
            if (!PluginManager::isVersionCompatible("1.1.1", "1.1.0") ||
                !PluginManager::isVersionCompatible("1.1.1", "1.1.1") ||
                PluginManager::isVersionCompatible("1.1.1", "1.2.0") ||
                PluginManager::isVersionCompatible("1.1.1", "2.0.0")) {
                qWarning() << "[Test-Plugin] Phase 21 SemVer compatibility validation failed!";
                pass = false;
            } else {
                qInfo() << "[Test-Plugin] Phase 21 SemVer compatibility validation: PASSED";
            }

            if (!PluginManager::isSemVerNewer("1.2.0", "1.1.1") ||
                PluginManager::isSemVerNewer("1.1.1", "1.2.0") ||
                PluginManager::isSemVerNewer("1.1.1", "1.1.1")) {
                qWarning() << "[Test-Plugin] Phase 21 SemVer newer comparison failed!";
                pass = false;
            } else {
                qInfo() << "[Test-Plugin] Phase 21 SemVer newer comparison: PASSED";
            }

            // Permission Sandbox: verify unauthorized startAsyncTask rejection
            QString unauthorizedTask = mgr->startAsyncTask("top.unauthorized.plugin", "ffmpeg", QStringList() << "-version");
            if (!unauthorizedTask.isEmpty()) {
                qWarning() << "[Test-Plugin] Phase 21 Sandbox failed: unauthorized startAsyncTask was not rejected!";
                pass = false;
            } else {
                qInfo() << "[Test-Plugin] Phase 21 Sandbox unauthorized startAsyncTask correctly blocked: PASSED";
            }

            // Atomic update safety: verify corrupted package is safely rejected without damaging installed plugins
            QString badPkgPath = PathManager::instance()->pluginsCacheDir() + "/bad_test_pkg.0px";
            QFile badFile(badPkgPath);
            if (badFile.open(QIODevice::WriteOnly)) {
                badFile.write("NOT_A_VALID_ZIP_OR_PACKAGE");
                badFile.close();
                bool badInstall = mgr->installPluginFrom0px(badPkgPath);
                if (badInstall) {
                    qWarning() << "[Test-Plugin] Phase 21 Atomic install should have failed on corrupted package!";
                    pass = false;
                } else {
                    qInfo() << "[Test-Plugin] Phase 21 Atomic rollback on corrupt package verified: PASSED";
                }
                QFile::remove(badPkgPath);
            }

            // 8. Verify Phase 22: Multi-Source Lyrics Pipeline, Metadata Provider & MediaSource Resolver
            qInfo() << "[Test-Plugin] Verifying Phase 22 Full Hook Pipeline (Lyrics, Metadata, MediaSource)...";
            // 8.1 Multi-Source Lyrics: mock two distinct lyrics providers
            mgr->grantPluginPermission("top.test.lyrics1", "lyrics:read");
            mgr->grantPluginPermission("top.test.lyrics1", "lyrics:write");
            mgr->setPluginHookEnabled("top.test.lyrics1", "lyricsProvider", true);

            mgr->grantPluginPermission("top.test.lyrics2", "lyrics:read");
            mgr->grantPluginPermission("top.test.lyrics2", "lyrics:write");
            mgr->setPluginHookEnabled("top.test.lyrics2", "lyricsProvider", true);

            QJSEngine testEngine1;
            QJSValue obj1 = testEngine1.evaluate("({ fetchLyricsCandidates: function(title, artist) { return [{ id: 'alpha_1', title: title, artist: artist, lrc: '[00:01.00]Alpha Line 1\\n[00:03.00]Alpha Line 2' }]; } })");
            mgr->registerPluginObject("top.test.lyrics1", obj1, &testEngine1);

            QJSEngine testEngine2;
            QJSValue obj2 = testEngine2.evaluate("({ fetchLyricsCandidates: function(title, artist) { return [{ id: 'beta_1', title: title, artist: artist, lrc: '[00:01.00]Beta Line 1\\n[00:04.00]Beta Line 2' }]; } })");
            mgr->registerPluginObject("top.test.lyrics2", obj2, &testEngine2);

            QVariantList lrcCandidates = mgr->fetchLyricsCandidates("Test Song", "Test Artist", 180000);
            if (lrcCandidates.size() < 2) {
                qWarning() << "[Test-Plugin] Multi-source lyrics candidate collection failed! Expected >= 2 got:" << lrcCandidates.size();
                pass = false;
            } else {
                qInfo() << "[Test-Plugin] Successfully collected" << lrcCandidates.size() << "lyrics candidates from multiple plugins.";
                bool applyOk = mgr->applyLyricCandidate(lrcCandidates.at(1).toMap());
                if (!applyOk || !AudioEngine::instance()->lyrics()->hasLyrics()) {
                    qWarning() << "[Test-Plugin] Failed to apply lyric candidate!";
                    pass = false;
                } else {
                    qInfo() << "[Test-Plugin] Multi-source lyrics application verified: PASSED";
                }
            }

            // 8.2 Metadata Provider Preview & Write
            mgr->grantPluginPermission("top.test.metadata", "library:read");
            mgr->grantPluginPermission("top.test.metadata", "library:write");
            mgr->setPluginHookEnabled("top.test.metadata", "metadataProvider", true);

            QJSEngine metaEngine;
            QJSValue metaObj = metaEngine.evaluate("({ fetchMetadata: function(orig) { return { title: 'Enhanced ' + orig.title, artist: 'Enhanced ' + orig.artist, album: 'Enhanced Album', year: 2026, genre: 'Hi-Res' }; } })");
            mgr->registerPluginObject("top.test.metadata", metaObj, &metaEngine);

            QVariantMap mockTrack;
            mockTrack["path"] = "C:/Music/test_track.flac";
            mockTrack["title"] = "Original Title";
            mockTrack["artist"] = "Original Artist";
            QVariantMap metaPreview = mgr->fetchMetadataCandidates("C:/Music/test_track.flac", mockTrack);
            if (!metaPreview.contains("proposed") || metaPreview.value("proposed").toMap().value("title").toString() != "Enhanced Original Title") {
                qWarning() << "[Test-Plugin] Metadata candidate scraping preview failed!";
                pass = false;
            } else {
                qInfo() << "[Test-Plugin] Metadata candidate scraping preview verified: PASSED";
            }

            // 8.3 MediaSource Search & Stream Resolving
            mgr->grantPluginPermission("top.test.mediasource", "audio:control");
            mgr->setPluginHookEnabled("top.test.mediasource", "mediaSource", true);

            QJSEngine mediaEngine;
            QJSValue mediaObj = mediaEngine.evaluate("({ searchMediaSource: function(q) { return [{ id: 'track_998', title: 'Remote ' + q, artist: 'Stream Artist', duration: 240000 }]; }, resolveMediaSource: function(id) { return 'http://stream.example.com/' + id + '.flac'; } })");
            mgr->registerPluginObject("top.test.mediasource", mediaObj, &mediaEngine);

            QVariantList mediaResults = mgr->searchMediaSource("Cyberpunk");
            if (mediaResults.isEmpty() || mediaResults.first().toMap().value("id").toString() != "track_998") {
                qWarning() << "[Test-Plugin] MediaSource search failed!";
                pass = false;
            } else {
                qInfo() << "[Test-Plugin] MediaSource search verified: PASSED (found:" << mediaResults.size() << "items)";
                QString resolvedUrl = mgr->resolveMediaStream("top.test.mediasource", "track_998");
                if (resolvedUrl != "http://stream.example.com/track_998.flac") {
                    qWarning() << "[Test-Plugin] MediaSource dynamic stream resolution failed! Got:" << resolvedUrl;
                    pass = false;
                } else {
                    qInfo() << "[Test-Plugin] MediaSource stream resolution verified: PASSED (" << resolvedUrl << ")";
                }
            }

            // 9. Verify Phase 23: M3 Components and HCT Color Space
            qInfo() << "[Test-Plugin] Verifying Phase 23 M3 Component Kit and HCT Color System...";

            // 9.2 Verify M3 Shared Components in QRC
            QStringList reqComponents = {
                ":/src/qml/components/M3Button.qml",
                ":/src/qml/components/M3IconButton.qml",
                ":/src/qml/components/M3Chip.qml",
                ":/src/qml/components/M3TextField.qml",
                ":/src/qml/components/M3Badge.qml",
                ":/src/qml/components/M3Dialog.qml",
                ":/src/qml/components/M3eMorphingLoader.qml",
                ":/src/qml/components/qmldir"
            };
            bool compOk = true;
            for (const auto &compPath : reqComponents) {
                if (!QFile::exists(compPath)) {
                    qWarning() << "[Test-Plugin] Missing required M3 component in QRC:" << compPath;
                    compOk = false;
                    pass = false;
                }
            }
            if (compOk) {
                qInfo() << "[Test-Plugin] Phase 23 Unified M3 Component Kit (all 7 components + qmldir): PASSED";
            }

            // Cleanup test script engines and mock objects
            mgr->unloadPluginScriptEngine("top.test.actionqueue");
            mgr->unloadPluginScriptEngine("top.test.lyrics1");
            mgr->unloadPluginScriptEngine("top.test.lyrics2");
            mgr->unloadPluginScriptEngine("top.test.metadata");
            mgr->unloadPluginScriptEngine("top.test.mediasource");

        qInfo() << "=== Plugin Integration Test Result:" << (pass ? "PASSED" : "FAILED") << "===";
        QTimer::singleShot(150, &app, [pass]() {
            QCoreApplication::exit(pass ? 0 : 1);
        });
    }

    if (app.arguments().contains("--test-phase19")) {
        qInfo() << "=== Testing Phase 19: Dynamic Page Lifecycle, State Snapshot & M3 Transitions ===";
        bool pass = true;

        if (mainWindow) {
            mainWindow->setProperty("isTestRun", false); // Test full dynamic lifecycle
            mainWindow->setProperty("keepAllViewsLoaded", false);
            QCoreApplication::processEvents();

            auto getMemStats = []() -> QPair<double, double> {
#if defined(_WIN32)
                PROCESS_MEMORY_COUNTERS_EX pmc;
                if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc))) {
                    double ws = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
                    double priv = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
                    return {ws, priv};
                }
#endif
                return {0.0, 0.0};
            };

            auto initMem = getMemStats();
            qInfo() << "[Test-Phase19] Initial boot memory - WorkingSet:" << QString::number(initMem.first, 'f', 2)
                    << "MB | Real Private Bytes:" << QString::number(initMem.second, 'f', 2) << "MB";

            // 1. Initial State: Only homeLoader should be active
            QObject *homeL = mainWindow->findChild<QObject*>("homeLoader");
            QObject *libL = mainWindow->findChild<QObject*>("libraryLoader");
            QObject *searchL = mainWindow->findChild<QObject*>("searchLoader");
            bool homeActive = homeL ? homeL->property("active").toBool() : false;
            bool libActive = libL ? libL->property("active").toBool() : false;
            bool searchActive = searchL ? searchL->property("active").toBool() : false;
            qInfo() << "[Test-Phase19] Initial active state - home:" << homeActive << "library:" << libActive << "search:" << searchActive;
            if (!homeActive || libActive || searchActive) {
                qWarning() << "[Test-Phase19] Initial active state failed: non-active loaders must be inactive!";
                pass = false;
            }

            // 2. Switch to library
            mainWindow->setProperty("currentTab", "library");
            QCoreApplication::processEvents();
            QThread::msleep(260); // allow 200ms transition to finish
            QCoreApplication::processEvents();

            homeActive = homeL ? homeL->property("active").toBool() : false;
            libActive = libL ? libL->property("active").toBool() : false;
            qInfo() << "[Test-Phase19] After switch to library - home active (must be false):" << homeActive
                    << "library active (must be true):" << libActive;
            if (homeActive || !libActive) {
                qWarning() << "[Test-Phase19] Single-page active requirement failed!";
                pass = false;
            }

            // 3. Set library state: select album and scroll content
            QObject *libView = libL ? libL->property("item").value<QObject*>() : nullptr;
            if (!libView) libView = mainWindow->findChild<QObject*>("libraryView");
            qInfo() << "[Test-Phase19] libView found in step 3:" << libView;
            if (libView) {
                libView->setProperty("currentTab", "albums");
                QVariantMap grp;
                grp["type"] = "album";
                grp["name"] = "Snapshot Test Album";
                libView->setProperty("selectedGroup", grp);
            }
            QCoreApplication::processEvents();

            // 4. Switch to settings
            mainWindow->setProperty("currentTab", "settings");
            QCoreApplication::processEvents();
            QThread::msleep(260);
            QCoreApplication::processEvents();

            QObject *setL = mainWindow->findChild<QObject*>("settingsLoader");
            bool setActive = setL ? setL->property("active").toBool() : false;
            libActive = libL ? libL->property("active").toBool() : false;
            qInfo() << "[Test-Phase19] After switch to settings - settings active:" << setActive
                    << "library active (must be false):" << libActive;
            if (!setActive || libActive) {
                qWarning() << "[Test-Phase19] LibraryView was not dynamically unloaded!";
                pass = false;
            }

            // 5. Switch back to library -> verify state snapshot restored!
            mainWindow->setProperty("currentTab", "library");
            QCoreApplication::processEvents();
            QThread::msleep(260);
            QCoreApplication::processEvents();

            libView = libL ? libL->property("item").value<QObject*>() : nullptr;
            if (!libView) libView = mainWindow->findChild<QObject*>("libraryView");
            if (!libView) {
                qWarning() << "[Test-Phase19] LibraryView failed to recreate!";
                pass = false;
            } else {
                QString tabRestored = libView->property("currentTab").toString();
                QVariant grpRestored = libView->property("selectedGroup");
                qInfo() << "[Test-Phase19] Restored library currentTab:" << tabRestored
                        << "selectedGroup name:" << grpRestored.toMap().value("name").toString();
                if (tabRestored != "albums" || grpRestored.toMap().value("name").toString() != "Snapshot Test Album") {
                    qWarning() << "[Test-Phase19] State snapshot restoration failed!";
                    pass = false;
                }
            }

            // 6. Test NowPlaying full-screen occlusion & complete view unloading
            mainWindow->setProperty("isNowPlayingOpen", true);
            QCoreApplication::processEvents();
            QThread::msleep(450); // wait for 380ms NowPlaying expansion
            QCoreApplication::processEvents();

            libActive = libL ? libL->property("active").toBool() : false;
            setActive = setL ? setL->property("active").toBool() : false;
            homeActive = homeL ? homeL->property("active").toBool() : false;
            qInfo() << "[Test-Phase19] With NowPlaying fully expanded - library active:" << libActive
                    << "settings active:" << setActive << "home active:" << homeActive;
            if (libActive || setActive || homeActive) {
                qWarning() << "[Test-Phase19] Underlying views were not unloaded when NowPlaying expanded!";
                pass = false;
            }

            auto npMem = getMemStats();
            qInfo() << "[Test-Phase19] Full NowPlaying memory - WorkingSet:" << QString::number(npMem.first, 'f', 2)
                    << "MB | Real Private Bytes:" << QString::number(npMem.second, 'f', 2) << "MB";

            // 7. Close NowPlaying -> verify underlying view restored
            mainWindow->setProperty("isNowPlayingOpen", false);
            QCoreApplication::processEvents();
            QThread::msleep(400); // wait for 320ms collapse
            QCoreApplication::processEvents();

            libActive = libL ? libL->property("active").toBool() : false;
            qInfo() << "[Test-Phase19] After NowPlaying collapsed - library active (must be true):" << libActive;
            if (!libActive) {
                qWarning() << "[Test-Phase19] Underlying view failed to restore after NowPlaying closed!";
                pass = false;
            }

            auto finalMem = getMemStats();
            qInfo() << "[Test-Phase19] Post-recycle memory - WorkingSet:" << QString::number(finalMem.first, 'f', 2)
                    << "MB | Real Private Bytes:" << QString::number(finalMem.second, 'f', 2) << "MB";
        }

        qInfo() << "=== Phase 19 Lifecycle & Transition Test Result:" << (pass ? "PASSED" : "FAILED") << "===";
        QTimer::singleShot(150, &app, [pass]() {
            QCoreApplication::exit(pass ? 0 : 1);
        });
    }

    if (app.arguments().contains("--test-phase31") || app.arguments().contains("--test-p31")) {
        qInfo() << "=== Testing Phase 31: Native Functional Purity & Complete Plugin UI Removal ===";
        bool pass = true;

        auto *cm = ConfigManager::instance();
        // 1. Navigation items audit in ConfigManager
        const auto allItems = cm->allNavItems();
        for (const auto &itemVal : allItems) {
            QVariantMap item = itemVal.toMap();
            QString id = item.value("id").toString();
            if (id == "plugins" || id.startsWith("plugin:") || item.value("isPlugin").toBool()) {
                qWarning() << "[Test-Phase31] Obsolete plugin item found in allNavItems:" << id;
                pass = false;
            }
        }

        const auto visibleItems = cm->visibleNavItems();
        for (const auto &itemVal : visibleItems) {
            QVariantMap item = itemVal.toMap();
            QString id = item.value("id").toString();
            if (id == "plugins" || id.startsWith("plugin:") || item.value("isPlugin").toBool()) {
                qWarning() << "[Test-Phase31] Obsolete plugin item found in visibleNavItems:" << id;
                pass = false;
            }
        }
        qInfo() << "[Test-Phase31] Nav items audit passed. Total items:" << allItems.size() << "visible:" << visibleItems.size();

        // 2. QML Object Hierarchy and Routing Audit
        if (mainWindow) {
            // Verify pluginsLoader and pluginSchemaLoader are completely removed
            if (mainWindow->findChild<QObject*>("pluginsLoader")) {
                qWarning() << "[Test-Phase31] pluginsLoader unexpectedly found in mainWindow!";
                pass = false;
            }
            if (mainWindow->findChild<QObject*>("pluginSchemaLoader")) {
                qWarning() << "[Test-Phase31] pluginSchemaLoader unexpectedly found in mainWindow!";
                pass = false;
            }

            // Verify obsolete route fallback
            mainWindow->setProperty("currentTab", "plugins");
            QCoreApplication::processEvents();
            if (mainWindow->property("currentTab").toString() == "plugins") {
                qWarning() << "[Test-Phase31] Setting currentTab to 'plugins' did not fallback to home!";
                pass = false;
            }
            mainWindow->setProperty("currentTab", "plugin:com.foo.bar");
            QCoreApplication::processEvents();
            if (mainWindow->property("currentTab").toString().startsWith("plugin:")) {
                qWarning() << "[Test-Phase31] Setting currentTab to 'plugin:...' did not fallback to home!";
                pass = false;
            }
            mainWindow->setProperty("currentTab", "home");
            QCoreApplication::processEvents();

            // Verify NowPlaying lyrics source button is absent
            if (mainWindow->findChild<QObject*>("lyricsSourceBtn")) {
                qWarning() << "[Test-Phase31] lyricsSourceBtn unexpectedly found in NowPlayingView!";
                pass = false;
            }
            if (mainWindow->findChild<QObject*>("lyricsCandidatesPopup")) {
                qWarning() << "[Test-Phase31] lyricsCandidatesPopup unexpectedly found in NowPlayingView!";
                pass = false;
            }

            // Verify Settings view has no plugins card
            mainWindow->setProperty("currentTab", "settings");
            QCoreApplication::processEvents();
            QThread::msleep(260);
            QCoreApplication::processEvents();
            if (mainWindow->findChild<QObject*>("pluginsCol")) {
                qWarning() << "[Test-Phase31] pluginsCol unexpectedly found in SettingsView!";
                pass = false;
            }
            if (mainWindow->findChild<QObject*>("pluginSourceInput")) {
                qWarning() << "[Test-Phase31] pluginSourceInput unexpectedly found in SettingsView!";
                pass = false;
            }

            mainWindow->setProperty("currentTab", "home");
            QCoreApplication::processEvents();
            QThread::msleep(260);
            QCoreApplication::processEvents();
            qInfo() << "[Test-Phase31] UI tree, routing fallback, NowPlaying and Settings verification:" << (pass ? "PASSED" : "FAILED");

            // 3. Phase 31 T2: Now Playing M3 Spring Physics, Drag Ownership, and Active Line Scaling
            qInfo() << "[Test-Phase31] Beginning T2: Now Playing M3 Spring Physics & Motion Verification...";
            mainWindow->setProperty("isNowPlayingOpen", true);
            QCoreApplication::processEvents();
            QThread::msleep(450); // Wait for NowPlaying slide-up animation
            QCoreApplication::processEvents();

            QObject *lyricsList = mainWindow->findChild<QObject*>("lyricsListView");
            QObject *nowPlayingView = mainWindow->findChild<QObject*>("nowPlayingView");
            if (!lyricsList || !nowPlayingView) {
                qWarning() << "[Test-Phase31] lyricsListView or nowPlayingView not found in mainWindow!";
                pass = false;
            } else {
                QDir().mkpath(QDir::currentPath() + "/build/captures/verify_p31_t2_captures");

                // Synthetic LRC content with line-timed, wrapped, closely timed, and word-timed lyrics
                QString syntheticLrc =
                    "[00:00.00]Intro line at first boundary\n"
                    "[00:02.00]Line 1 standard natural lyric line\n"
                    "[00:04.00]Line 2 very long wrapped lyric line designed to verify that multi-line text wrapping does not jitter or jump during spring animation\n"
                    "[00:06.00]Line 3 closely timed A\n"
                    "[00:06.35]Line 4 closely timed B\n"
                    "[00:08.00]<00:08.00>Word1 <00:08.30>Word2 <00:08.60>Word3 <00:08.90>Word4\n"
                    "[00:10.00]Final boundary lyric line at end of track\n";

                auto *audio = AudioEngine::instance();
                audio->lyrics()->loadLrcContent(syntheticLrc);
                for (int i = 0; i < 10; ++i) {
                    QCoreApplication::processEvents();
                    QThread::msleep(30);
                }

                int lyricCount = audio->lyrics()->count();
                qInfo() << "[Test-Phase31] Synthetic lyrics loaded. Total lines:" << lyricCount;
                if (lyricCount != 7) {
                    qWarning() << "[Test-Phase31] Expected 7 synthetic lyric lines, got:" << lyricCount;
                    pass = false;
                }

                // Initial position at Line 0
                audio->lyrics()->updatePosition(200);
                QCoreApplication::processEvents();
                QMetaObject::invokeMethod(nowPlayingView, "scrollToActiveLine", Q_ARG(QVariant, true));
                for (int i = 0; i < 5; ++i) {
                    QCoreApplication::processEvents();
                    QThread::msleep(20);
                }

                double initialY = lyricsList->property("contentY").toDouble();
                qInfo() << "[Test-Phase31] Line 0 initial contentY:" << initialY;

                // Capture initial state
                QImage img0 = mainWindow->grabWindow();
                img0.save(QDir::currentPath() + "/build/captures/verify_p31_t2_captures/frame_01_line0_initial.png");

                // --- Test 3A: Natural M3 Spring with overshoot on line transition ---
                audio->lyrics()->updatePosition(2100); // Advance to Line 1
                QCoreApplication::processEvents();

                double targetY1 = lyricsList->property("springTargetY").toDouble();
                double springOvershoot = lyricsList->property("springOvershoot").toDouble();
                qInfo() << "[Test-Phase31] Line 1 targetContentY:" << targetY1 << "configured overshoot factor:" << springOvershoot;

                if (springOvershoot <= 1.0) {
                    qWarning() << "[Test-Phase31] Normal mode spring overshoot factor must be > 1.0, got:" << springOvershoot;
                    pass = false;
                }

                // Sample trajectory over 550ms to record overshoot and settle
                QList<QPair<int, double>> samples;
                double maxSampledY = initialY;
                for (int t = 0; t <= 550; t += 30) {
                    QThread::msleep(30);
                    QCoreApplication::processEvents();
                    double curY = lyricsList->property("contentY").toDouble();
                    samples.append({t, curY});
                    if (curY > maxSampledY) {
                        maxSampledY = curY;
                    }
                }

                double finalY1 = lyricsList->property("contentY").toDouble();
                double overshootPixels = maxSampledY - targetY1;
                qInfo() << "[Test-Phase31] Line 1 spring trajectory: max contentY:" << maxSampledY
                        << "| settled contentY:" << finalY1
                        << "| peak overshoot pixels:" << overshootPixels;

                if (overshootPixels <= 0.1) {
                    qWarning() << "[Test-Phase31] Expected subtle spring overshoot (peak > target), got peak:" << maxSampledY << "target:" << targetY1;
                    pass = false;
                } else if (qAbs(finalY1 - targetY1) > 1.5) {
                    qWarning() << "[Test-Phase31] Spring failed to settle at target! settled:" << finalY1 << "target:" << targetY1;
                    pass = false;
                } else {
                    qInfo() << "[Test-Phase31] Natural M3 Spring overshoot and settling verified: PASSED";
                }

                QImage img1 = mainWindow->grabWindow();
                img1.save(QDir::currentPath() + "/build/captures/verify_p31_t2_captures/frame_02_line1_settled.png");

                // --- Test 3B: Manual drag ownership & follow restoration ---
                // User drags away by 150px
                lyricsList->setProperty("userInteracting", true);
                lyricsList->setProperty("contentY", finalY1 + 150.0);
                QCoreApplication::processEvents();

                double draggedY = lyricsList->property("contentY").toDouble();
                qInfo() << "[Test-Phase31] User manual drag applied. contentY:" << draggedY;

                // Advance playback to Line 2 while userInteracting is true
                audio->lyrics()->updatePosition(4100);
                QCoreApplication::processEvents();
                QThread::msleep(100);
                QCoreApplication::processEvents();

                double postAdvanceY = lyricsList->property("contentY").toDouble();
                if (qAbs(postAdvanceY - draggedY) > 0.5) {
                    qWarning() << "[Test-Phase31] Auto-follow fought manual drag! Expected:" << draggedY << "got:" << postAdvanceY;
                    pass = false;
                } else {
                    qInfo() << "[Test-Phase31] Drag ownership respected (zero fighting from auto-follow): PASSED";
                }

                QImage imgDrag = mainWindow->grabWindow();
                imgDrag.save(QDir::currentPath() + "/build/captures/verify_p31_t2_captures/frame_03_drag_held.png");

                // User releases and inactivity timer expires: trigger restoration
                lyricsList->setProperty("userInteracting", false);
                QMetaObject::invokeMethod(nowPlayingView, "scrollToActiveLine", Q_ARG(QVariant, false));
                QCoreApplication::processEvents();

                double targetY2 = lyricsList->property("springTargetY").toDouble();
                qInfo() << "[Test-Phase31] Follow restoration triggered towards Line 2 targetContentY:" << targetY2;

                // Wait for spring return to settle
                QThread::msleep(500);
                QCoreApplication::processEvents();

                double restoredY = lyricsList->property("contentY").toDouble();
                qInfo() << "[Test-Phase31] Post-drag return settled at:" << restoredY << "(target:" << targetY2 << ")";
                if (qAbs(restoredY - targetY2) > 1.5) {
                    qWarning() << "[Test-Phase31] Post-drag follow restoration failed to settle at active line target!";
                    pass = false;
                } else {
                    qInfo() << "[Test-Phase31] Post-drag follow restoration with spring return verified: PASSED";
                }

                QImage imgRestore = mainWindow->grabWindow();
                imgRestore.save(QDir::currentPath() + "/build/captures/verify_p31_t2_captures/frame_04_post_drag_settled.png");

                // --- Test 3D: Rapid interrupted transitions & boundaries ---
                // Rapidly switch between closely timed lines 3 and 4
                audio->lyrics()->updatePosition(6360); // Line 4 (closely timed line)
                QCoreApplication::processEvents();
                QThread::msleep(40);
                QCoreApplication::processEvents();
                audio->lyrics()->updatePosition(8100); // Line 5 (word-timed line)
                QCoreApplication::processEvents();
                QThread::msleep(500);
                QCoreApplication::processEvents();

                double line5Y = lyricsList->property("contentY").toDouble();
                double line5Target = lyricsList->property("springTargetY").toDouble();
                if (qAbs(line5Y - line5Target) > 2.0) {
                    qWarning() << "[Test-Phase31] Interrupted transition left scrolling stuck! cur:" << line5Y << "target:" << line5Target;
                    pass = false;
                } else {
                    qInfo() << "[Test-Phase31] Closely timed interrupted transitions resolved cleanly: PASSED";
                }

                // Verify single-source word timing active
                QVariantList words = audio->lyrics()->getWords(5);
                if (words.isEmpty() || !audio->lyrics()->hasWords(5)) {
                    qWarning() << "[Test-Phase31] Word-timed line missing words!";
                    pass = false;
                } else {
                    qInfo() << "[Test-Phase31] Phase 30 Single-source word timing preserved on active line: PASSED";
                }

                // Test boundary clamping: Last line (Line 6)
                audio->lyrics()->updatePosition(10500); // Line 6
                QCoreApplication::processEvents();
                QThread::msleep(400);
                QCoreApplication::processEvents();

                double maxAllowedY = lyricsList->property("contentHeight").toDouble() - lyricsList->property("height").toDouble();
                if (maxAllowedY < 0) maxAllowedY = 0;
                double line6Y = lyricsList->property("contentY").toDouble();
                if (line6Y > maxAllowedY + 1.0 || line6Y < 0.0) {
                    qWarning() << "[Test-Phase31] Boundary clamping violated on last line! contentY:" << line6Y << "maxAllowed:" << maxAllowedY;
                    pass = false;
                } else {
                    qInfo() << "[Test-Phase31] Boundary clamping on last line verified: PASSED";
                }

                // Restore settings and state
                audio->lyrics()->clear();
                mainWindow->setProperty("isNowPlayingOpen", false);
                QCoreApplication::processEvents();
                QThread::msleep(350);
                QCoreApplication::processEvents();
            }
        }

        qInfo() << "=== Phase 31 Native Functional Purity Test Result:" << (pass ? "PASSED" : "FAILED") << "===";
        QTimer::singleShot(150, &app, [pass]() {
            QCoreApplication::exit(pass ? 0 : 1);
        });
    }

    if (app.arguments().contains("--screenshot")) {
        int delay = app.arguments().contains("--screenshot-splash") ? 500 : 2500;
        QTimer::singleShot(delay, [mainWindow, &app]() {
            if (mainWindow) {
                if (!app.arguments().contains("--screenshot-splash")) {
                    QObject *splash = mainWindow->findChild<QObject*>("splashScreen");
                    if (splash) {
                        splash->setProperty("visible", false);
                        splash->setProperty("opacity", 0.0);
                    }
                }
                if (app.arguments().contains("--demo-favorites")) {
                    mainWindow->setProperty("currentTab", "playlist");
                    QObject *plView = mainWindow->findChild<QObject*>("playlistsView");
                    if (plView) {
                        plView->setProperty("selectedPlaylistId", "__favorites__");
                        LibraryManager::instance()->selectPlaylist("__favorites__");
                    }
                }
                if (app.arguments().contains("--tab-plugins") || app.arguments().contains("--demo-plugins")) {
                    mainWindow->setProperty("currentTab", "home");
                }
                QImage img = mainWindow->grabWindow();
                QString outPath = QDir::currentPath() + "/build/screenshot_actual.png";
                bool ok = img.save(outPath);
                if (!ok) {
                    outPath = QCoreApplication::applicationDirPath() + "/screenshot_actual.png";
                    img.save(outPath);
                }
                qInfo() << "[Screenshot] Successfully grabbed window to:" << outPath << "size:" << img.size();
            }
            QCoreApplication::exit(0);
        });
    }

    if (app.arguments().contains("--test-phase32")) {
        qInfo() << "=== Testing Phase 32: Navigation Rail Decoupling, Viewport Width & Preference Persistence ===";
        QTimer::singleShot(300, [&app, mainWindow]() {
            bool pass = true;
            if (!mainWindow) {
                qWarning() << "[Test-Phase32] Main window is null!";
                QCoreApplication::exit(1);
                return;
            }

            QObject *container = mainWindow->findChild<QObject*>("viewContainer");
            QObject *navRail = mainWindow->findChild<QObject*>("navRail");
            QObject *np = mainWindow->findChild<QObject*>("nowPlayingView");
            if (!container || !navRail || !np) {
                qWarning() << "[Test-Phase32] Required QML objects not found! container:" << container
                           << "navRail:" << navRail << "nowPlayingView:" << np;
                QCoreApplication::exit(1);
                return;
            }

            auto *cm = ConfigManager::instance();
            QElapsedTimer phaseTimer;
            phaseTimer.start();
            QList<qint64> frameSwapTimes;
            QMetaObject::Connection frameSwapConnection = QObject::connect(
                mainWindow, &QQuickWindow::frameSwapped, mainWindow,
                [&phaseTimer, &frameSwapTimes]() { frameSwapTimes.append(phaseTimer.elapsed()); });
            auto waitForFrames = [](int durationMs) {
                QEventLoop waitLoop;
                QTimer::singleShot(durationMs, &waitLoop, &QEventLoop::quit);
                waitLoop.exec();
            };
            auto waitForQueueView = [mainWindow, &waitForFrames]() -> QObject* {
                QElapsedTimer timeout;
                timeout.start();
                QObject *queueView = nullptr;
                while (timeout.elapsed() < 3000) {
                    QCoreApplication::processEvents();
                    queueView = mainWindow->findChild<QObject*>("queueView");
                    if (queueView) return queueView;
                    waitForFrames(20);
                }
                return nullptr;
            };

            // 1. Preference persistence across restart
            qInfo() << "[Test-Phase32] 1. Testing manual folded preference persistence";
            cm->setRailCollapsed(true);
            QSettings settings(PathManager::instance()->configFile(), QSettings::IniFormat);
            bool savedValue = settings.value("Interface/RailCollapsed", false).toBool();
            qInfo() << "[Test-Phase32] Set railCollapsed=true -> QSettings read:" << savedValue;
            if (!savedValue) {
                qWarning() << "[Test-Phase32] Failed to persist railCollapsed=true to config!";
                pass = false;
            }

            cm->setRailCollapsed(false);
            savedValue = settings.value("Interface/RailCollapsed", true).toBool();
            qInfo() << "[Test-Phase32] Set railCollapsed=false -> QSettings read:" << savedValue;
            if (savedValue) {
                qWarning() << "[Test-Phase32] Failed to persist railCollapsed=false to config!";
                pass = false;
            }

            struct GeometrySample {
                QString label;
                qreal winW;
                qreal railW;
                bool railCollapsed;
                bool manualCollapsed;
                bool autoCollapsed;
                qreal containerW;
                qreal containerX;
                qreal containerRightBound;
            };

            auto sampleState = [mainWindow, container, navRail](const QString &label) -> GeometrySample {
                GeometrySample s;
                s.label = label;
                s.winW = mainWindow->property("width").toReal();
                s.railW = navRail->property("width").toReal();
                s.railCollapsed = navRail->property("collapsed").toBool();
                s.manualCollapsed = navRail->property("manualCollapsed").toBool();
                s.autoCollapsed = navRail->property("autoCollapsed").toBool();
                s.containerW = container->property("width").toReal();
                s.containerX = s.railW + container->property("x").toReal();
                s.containerRightBound = s.containerX + s.containerW;
                return s;
            };

            auto logSample = [](const GeometrySample &s) {
                qInfo().noquote() << QString("[Test-Phase32 Sample] %1 | winW: %2 | railW: %3 | collapsed: %4 | manual: %5 | auto: %6 | contentX: %7 | containerW: %8 | rightBound: %9")
                    .arg(s.label, -32)
                    .arg(s.winW, 4)
                    .arg(s.railW, 3)
                    .arg(s.railCollapsed ? "true " : "false")
                    .arg(s.manualCollapsed ? "true " : "false")
                    .arg(s.autoCollapsed ? "true " : "false")
                    .arg(s.containerX, 5)
                    .arg(s.containerW, 5)
                    .arg(s.containerRightBound, 5);
            };

            QList<int> testWidths = { 1200, 840 };
            for (int tw : testWidths) {
                mainWindow->setProperty("width", tw);
                mainWindow->setProperty("height", tw == 1200 ? 800 : 600);
                QCoreApplication::processEvents();

                cm->setAutoCollapseRail(true);
                for (bool manualFold : { false, true }) {
                    cm->setRailCollapsed(manualFold);
                    QCoreApplication::processEvents();
                    waitForFrames(500);
                    qreal expectedBaseW = tw - (manualFold ? 72.0 : 220.0);

                    // Manual preference changes animate the content width with the rail.
                    cm->setRailCollapsed(!manualFold);
                    QCoreApplication::processEvents();
                    bool sawIntermediateManualWidth = false;
                    for (int frame = 0; frame < 15; ++frame) {
                        waitForFrames(20);
                        const auto s = sampleState(QString("Win %1 | Manual motion %2").arg(tw).arg(frame));
                        logSample(s);
                        const bool targetManualFold = !manualFold;
                        const qreal targetWidth = tw - (targetManualFold ? 72.0 : 220.0);
                        if (s.containerW > qMin(expectedBaseW, targetWidth) + 2.0
                                && s.containerW < qMax(expectedBaseW, targetWidth) - 2.0)
                            sawIntermediateManualWidth = true;
                        if (s.containerX < 0 || s.containerRightBound > tw + 1.0) {
                            qWarning() << "[Test-Phase32] Manual animation escaped the window bounds!" << s.containerX << s.containerRightBound;
                            pass = false;
                        }
                    }
                    if (!sawIntermediateManualWidth) {
                        qWarning() << "[Test-Phase32] Manual content width did not expose smooth intermediate values!";
                        pass = false;
                    }
                    waitForFrames(500);
                    cm->setRailCollapsed(manualFold);
                    QCoreApplication::processEvents();
                    waitForFrames(500);

                    // A. Initial closed state
                    mainWindow->setProperty("isNowPlayingOpen", false);
                    QCoreApplication::processEvents();
                    auto sInit = sampleState(QString("Win %1 | Man %2 | Init").arg(tw).arg(manualFold ? "Fold" : "Exp"));
                    logSample(sInit);
                    if (sInit.containerW != expectedBaseW) {
                        qWarning() << "[Test-Phase32] Initial container width mismatch! Expected:" << expectedBaseW << "Got:" << sInit.containerW;
                        pass = false;
                    }
                    if (sInit.containerRightBound > tw) {
                        qWarning() << "[Test-Phase32] Initial container overflows window right edge! rightBound:" << sInit.containerRightBound << "winW:" << tw;
                        pass = false;
                    }

                    // B. Open NowPlaying (trigger auto-collapse)
                    mainWindow->setProperty("isNowPlayingOpen", true);
                    QCoreApplication::processEvents();
                    bool sawAutoMotion = false;
                    for (int frame = 0; frame < 15; ++frame) {
                        waitForFrames(20);
                        const auto s = sampleState(QString("Win %1 | Auto open motion %2").arg(tw).arg(frame));
                        logSample(s);
                        if (s.railW > 72.0 && s.railW < 220.0)
                            sawAutoMotion = true;
                        if (qAbs(s.containerW - expectedBaseW) > 1.0
                                || qAbs(s.containerX - s.railW) > 2.0
                                || s.containerRightBound > tw + 1.0) {
                            qWarning() << "[Test-Phase32] Auto-collapse content geometry was not synchronized!";
                            pass = false;
                        }
                    }
                    if (!manualFold && !sawAutoMotion) {
                        qWarning() << "[Test-Phase32] Auto-collapse did not expose intermediate rail frames!";
                        pass = false;
                    }
                    waitForFrames(250);

                    auto sOpen = sampleState(QString("Win %1 | Man %2 | Open").arg(tw).arg(manualFold ? "Fold" : "Exp"));
                    logSample(sOpen);
                    // P32-T1 INVARIANT: container layout width must NOT change solely due to auto-collapse!
                    if (sOpen.containerW != expectedBaseW) {
                        qWarning() << "[Test-Phase32] Violation! Layout width changed during auto-collapse! Expected:" << expectedBaseW << "Got:" << sOpen.containerW;
                        pass = false;
                    }
                    if (sOpen.containerRightBound > tw) {
                        qWarning() << "[Test-Phase32] Open container overflows right edge! rightBound:" << sOpen.containerRightBound << "winW:" << tw;
                        pass = false;
                    }
                    if (!manualFold && !sOpen.autoCollapsed) {
                        qWarning() << "[Test-Phase32] Auto-collapse failed to activate!";
                        pass = false;
                    }

                    // C. Test Queue page creation and snapshot restoration while Now Playing is open
                    mainWindow->setProperty("keepAllViewsLoaded", true);
                    qInfo() << "[Test-Phase32] Enabling retained-page test mode while Now Playing remains open";
                    mainWindow->setProperty("currentTab", "queue");
                    QCoreApplication::processEvents();
                    QObject *queueLoader = mainWindow->findChild<QObject*>("queueLoader");
                    QObject *queueView = waitForQueueView();
                    if (!queueLoader || !queueView) {
                        qWarning() << "[Test-Phase32] Queue page failed to activate while Now Playing was open! loader:"
                                   << queueLoader << "queueView:" << queueView;
                        pass = false;
                    } else {
                        qInfo() << "[Test-Phase32] Queue page created while temporarily collapsed";
                        qreal qW = queueLoader->property("width").toReal();
                        qreal qvW = queueView->property("width").toReal();
                        qInfo() << "[Test-Phase32] Queue created widths | loader:" << qW << "view:" << qvW
                                << "manual baseline:" << expectedBaseW;
                        if (qW != expectedBaseW || qvW != expectedBaseW) {
                            qWarning() << "[Test-Phase32] Created Queue page width does not match manual baseline! Expected:"
                                       << expectedBaseW << "loader:" << qW << "view:" << qvW;
                            pass = false;
                        }

                        queueView->setProperty("subTab", "played");
                        mainWindow->setProperty("currentTab", "home");
                        QCoreApplication::processEvents();
                        waitForFrames(50);
                        mainWindow->setProperty("currentTab", "queue");
                        QCoreApplication::processEvents();
                        queueView = waitForQueueView();
                        if (!queueView) {
                            qWarning() << "[Test-Phase32] Queue page failed to restore while Now Playing was open!";
                            pass = false;
                        } else {
                            qInfo() << "[Test-Phase32] Queue page restored subTab:"
                                    << queueView->property("subTab").toString();
                            if (queueView->property("subTab").toString() != "played") {
                                qWarning() << "[Test-Phase32] Queue page snapshot was not restored!";
                                pass = false;
                            }
                        }
                    }
                    mainWindow->setProperty("currentTab", "home");
                    QCoreApplication::processEvents();
                    mainWindow->setProperty("keepAllViewsLoaded", false);

                    // D. Close NowPlaying (frame 0 check and settled check)
                    mainWindow->setProperty("isNowPlayingOpen", false);
                    QCoreApplication::processEvents();
                    auto sCloseF0 = sampleState(QString("Win %1 | Man %2 | Close F0").arg(tw).arg(manualFold ? "Fold" : "Exp"));
                    logSample(sCloseF0);
                    if (sCloseF0.containerW != expectedBaseW) {
                        qWarning() << "[Test-Phase32] Frame 0 closing width jump! Expected:" << expectedBaseW << "Got:" << sCloseF0.containerW;
                        pass = false;
                    }

                    for (int frame = 0; frame < 15; ++frame) {
                        waitForFrames(20);
                        const auto s = sampleState(QString("Win %1 | Auto close motion %2").arg(tw).arg(frame));
                        logSample(s);
                        if (qAbs(s.containerW - expectedBaseW) > 1.0
                                || qAbs(s.containerX - s.railW) > 2.0
                                || s.containerRightBound > tw + 1.0) {
                            qWarning() << "[Test-Phase32] Auto-expand content geometry was not synchronized!";
                            pass = false;
                        }
                    }
                    waitForFrames(250);
                    auto sSettled = sampleState(QString("Win %1 | Man %2 | Settled").arg(tw).arg(manualFold ? "Fold" : "Exp"));
                    logSample(sSettled);
                    if (sSettled.containerW != expectedBaseW) {
                        qWarning() << "[Test-Phase32] Settled width mismatch! Expected:" << expectedBaseW << "Got:" << sSettled.containerW;
                        pass = false;
                    }
                    if (sSettled.containerRightBound > tw) {
                        qWarning() << "[Test-Phase32] Settled container overflows right edge! rightBound:" << sSettled.containerRightBound << "winW:" << tw;
                        pass = false;
                    }
                    if (sSettled.manualCollapsed != manualFold) {
                        qWarning() << "[Test-Phase32] Original manual preference not restored! Expected:" << manualFold << "Got:" << sSettled.manualCollapsed;
                        pass = false;
                    }
                    if (sSettled.railCollapsed != manualFold) {
                        qWarning() << "[Test-Phase32] Settled railCollapsed state mismatch! Expected:" << manualFold << "Got:" << sSettled.railCollapsed;
                        pass = false;
                    }
                    if (qAbs(sSettled.containerX - (manualFold ? 72.0 : 220.0)) > 1.0) {
                        qWarning() << "[Test-Phase32] Auto-expand did not restore content origin!" << sSettled.containerX;
                        pass = false;
                    }

                    // Verify Queue right-edge controls if loaded
                }

                // E. Test with AutoCollapse OFF
                cm->setAutoCollapseRail(false);
                cm->setRailCollapsed(false);
                mainWindow->setProperty("isNowPlayingOpen", false);
                QCoreApplication::processEvents();
                mainWindow->setProperty("isNowPlayingOpen", true);
                QCoreApplication::processEvents();
                waitForFrames(400);
                bool railDidCollapse = navRail->property("collapsed").toBool();
                qInfo() << "[Test-Phase32] AutoCollapse OFF - NowPlaying open - railCollapsed:" << railDidCollapse;
                if (railDidCollapse) {
                    qWarning() << "[Test-Phase32] Rail collapsed when AutoCollapse config is false!";
                    pass = false;
                }
                mainWindow->setProperty("isNowPlayingOpen", false);
                QCoreApplication::processEvents();
                waitForFrames(350);
                cm->setAutoCollapseRail(true);

                // F. Rapid Reversals
                mainWindow->setProperty("isNowPlayingOpen", true);
                QCoreApplication::processEvents();
                waitForFrames(50);
                mainWindow->setProperty("isNowPlayingOpen", false);
                QCoreApplication::processEvents();
                waitForFrames(50);
                mainWindow->setProperty("isNowPlayingOpen", true);
                QCoreApplication::processEvents();
                waitForFrames(50);
                mainWindow->setProperty("isNowPlayingOpen", false);
                QCoreApplication::processEvents();
                for (int frame = 0; frame < 23; ++frame) {
                    waitForFrames(20);
                    const auto s = sampleState(QString("Win %1 | Rapid reversal motion %2").arg(tw).arg(frame));
                    logSample(s);
                    if (qAbs(s.containerW - (tw - 220.0)) > 1.0
                            || qAbs(s.containerX - s.railW) > 2.0
                            || s.containerRightBound > tw + 1.0) {
                        qWarning() << "[Test-Phase32] Rapid reversal escaped the window bounds!" << s.containerX << s.containerRightBound;
                        pass = false;
                    }
                }
                auto sReversal = sampleState(QString("Win %1 | Rapid Reversals").arg(tw));
                logSample(sReversal);
                qreal expBase = tw - 220.0;
                if (sReversal.containerW != expBase || sReversal.railCollapsed
                        || qAbs(sReversal.containerX - 220.0) > 1.0
                        || sReversal.containerRightBound > tw + 1.0) {
                    qWarning() << "[Test-Phase32] Rapid reversal settled state inconsistent! containerW:" << sReversal.containerW << "railCollapsed:" << sReversal.railCollapsed;
                    pass = false;
                }
            }

            // Restore defaults
            mainWindow->setProperty("width", 1200);
            mainWindow->setProperty("height", 800);
            mainWindow->setProperty("currentTab", "home");
            cm->setRailCollapsed(false);
            cm->setAutoCollapseRail(true);
            QCoreApplication::processEvents();

            QObject::disconnect(frameSwapConnection);
            qInfo() << "[Test-Phase32] Frame swaps sampled:" << frameSwapTimes.size()
                    << "timestamps(ms):" << frameSwapTimes;

            qInfo() << "=== Phase 32 Navigation Rail Decoupling Test Result:" << (pass ? "PASSED" : "FAILED") << "===";
            QCoreApplication::exit(pass ? 0 : 1);
        });
    }

    if (app.arguments().contains("--test-p37")) {
        qInfo() << "=== Testing P37-T2: Rescan Sort Preservation ===";
        QTimer::singleShot(300, [&app, mainWindow]() {
            bool pass = true;
            auto *cm = ConfigManager::instance();
            auto *libMgr = LibraryManager::instance();

            // 1. Set a non-default sort for tracks and verify it persists
            qInfo() << "[Test-P37] 1. Setting tracks sort to artist_desc";
            cm->setTracksSort("artist_desc");
            qInfo() << "[Test-P37] ConfigManager tracksSort:" << cm->tracksSort();
            if (cm->tracksSort() != "artist_desc") {
                qWarning() << "[Test-P37] tracksSort not set to artist_desc!";
                pass = false;
            }

            QSettings settings(PathManager::instance()->configFile(), QSettings::IniFormat);
            QString persistedTracksSort = settings.value("Library/TracksSort", "").toString();
            qInfo() << "[Test-P37] Persisted Library/TracksSort:" << persistedTracksSort;
            if (persistedTracksSort != "artist_desc") {
                qWarning() << "[Test-P37] tracksSort not persisted to config file!";
                pass = false;
            }

            // 2. Set library tracks (triggers rebuildLibraryModels which must re-apply sort)
            TrackItem t1;
            t1.path = "C:/Music/a/01.flac";
            t1.title = "Zeta Song";
            t1.artist = "Artist Beta";
            t1.album = "Album Omega";
            t1.durationMs = 180000;
            t1.format = "FLAC";
            t1.bitrateKbps = 900;
            t1.fileSizeBytes = 25000000;
            t1.dateAdded = 1000;
            t1.dateModified = 3000;

            TrackItem t2;
            t2.path = "C:/Music/b/02.mp3";
            t2.title = "Alpha Song";
            t2.artist = "Artist Alpha";
            t2.album = "Album Alpha";
            t2.durationMs = 240000;
            t2.format = "MP3";
            t2.bitrateKbps = 320;
            t2.fileSizeBytes = 8000000;
            t2.dateAdded = 2000;
            t2.dateModified = 1000;

            TrackItem t3;
            t3.path = "C:/Music/c/03.flac";
            t3.title = "Beta Song";
            t3.artist = "Artist Gamma";
            t3.album = "Album Beta";
            t3.durationMs = 120000;
            t3.format = "FLAC";
            t3.bitrateKbps = 1411;
            t3.fileSizeBytes = 40000000;
            t3.dateAdded = 3000;
            t3.dateModified = 2000;

            libMgr->setLibraryTracks({t1, t2, t3});
            qInfo() << "[Test-P37] Track count after setLibraryTracks:" << libMgr->allTracks()->rowCount();

            // With artist_desc, the first track should be "Zeta Song" (Artist Beta) is NOT first;
            // Artist Gamma > Artist Beta > Artist Alpha in descending order, so "Beta Song" (Artist Gamma) is first
            QString firstTitle = libMgr->allTracks()->tracks().first().title;
            qInfo() << "[Test-P37] First track after rebuild with artist_desc:" << firstTitle;
            if (firstTitle != "Beta Song") {
                qWarning() << "[Test-P37] Sort not preserved after rebuild! Expected 'Beta Song' (artist_desc), got:" << firstTitle;
                pass = false;
            }

            // 3. Simulate a rescan: set updated tracks (rebuildLibraryModels runs again)
            TrackItem t4;
            t4.path = "C:/Music/d/04.flac";
            t4.title = "Delta Song";
            t4.artist = "Artist Zeta";
            t4.album = "Album Delta";
            t4.durationMs = 200000;
            t4.format = "FLAC";
            t4.bitrateKbps = 990;
            t4.fileSizeBytes = 30000000;
            t4.dateAdded = 4000;
            t4.dateModified = 4000;

            libMgr->setLibraryTracks({t1, t2, t3, t4});
            qInfo() << "[Test-P37] Track count after rescan-simulated setLibraryTracks:" << libMgr->allTracks()->rowCount();

            firstTitle = libMgr->allTracks()->tracks().first().title;
            qInfo() << "[Test-P37] First track after rescan with artist_desc:" << firstTitle;
            if (firstTitle != "Delta Song") {
                qWarning() << "[Test-P37] Sort not preserved after rescan! Expected 'Delta Song' (Artist Zeta, artist_desc), got:" << firstTitle;
                pass = false;
            }

            // Verify sort field/direction unchanged
            if (cm->tracksSort() != "artist_desc") {
                qWarning() << "[Test-P37] tracksSort changed after rescan:" << cm->tracksSort();
                pass = false;
            }

            // 4. Test albums sort persistence and rebuild preservation
            qInfo() << "[Test-P37] 4. Setting albums sort to track_count_desc";
            cm->setAlbumsSort("track_count_desc");
            QString persistedAlbumsSort = settings.value("Library/AlbumsSort", "").toString();
            qInfo() << "[Test-P37] Persisted Library/AlbumsSort:" << persistedAlbumsSort;
            if (persistedAlbumsSort != "track_count_desc") {
                qWarning() << "[Test-P37] albumsSort not persisted!";
                pass = false;
            }

            // Rebuild again - albums should be sorted by track_count_desc
            libMgr->setLibraryTracks({t1, t2, t3, t4});
            int firstAlbumCount = libMgr->allAlbums()->albums().first().trackCount;
            qInfo() << "[Test-P37] First album track count after rebuild with track_count_desc:" << firstAlbumCount;
            // All albums have 1 track here, so verify the sort key is still set
            if (cm->albumsSort() != "track_count_desc") {
                qWarning() << "[Test-P37] albumsSort changed after rebuild!";
                pass = false;
            }

            // 5. Verify config reload: the config file contains all sort keys,
            // so loadSettings() will restore them on next startup
            cm->setArtistsSort("artist_desc");
            cm->setFoldersSort("folder_desc");
            QString persistedArtistsSort = settings.value("Library/ArtistsSort", "").toString();
            QString persistedFoldersSort = settings.value("Library/FoldersSort", "").toString();
            qInfo() << "[Test-P37] Persisted Library/ArtistsSort:" << persistedArtistsSort;
            qInfo() << "[Test-P37] Persisted Library/FoldersSort:" << persistedFoldersSort;
            if (persistedArtistsSort != "artist_desc") {
                qWarning() << "[Test-P37] artistsSort not persisted!";
                pass = false;
            }
            if (persistedFoldersSort != "folder_desc") {
                qWarning() << "[Test-P37] foldersSort not persisted!";
                pass = false;
            }

            // Verify in-memory values match persisted (simulating what loadSettings would restore)
            if (cm->tracksSort() != "artist_desc" || cm->albumsSort() != "track_count_desc" ||
                cm->artistsSort() != "artist_desc" || cm->foldersSort() != "folder_desc") {
                qWarning() << "[Test-P37] Sort values not consistent after all operations!";
                pass = false;
            }

            // 6. Verify sortForTab / setSortForTab mapping
            qInfo() << "[Test-P37] 6. Testing sortForTab mapping";
            if (cm->sortForTab("tracks") != "artist_desc") {
                qWarning() << "[Test-P37] sortForTab(tracks) wrong:" << cm->sortForTab("tracks");
                pass = false;
            }
            if (cm->sortForTab("albums") != "track_count_desc") {
                qWarning() << "[Test-P37] sortForTab(albums) wrong:" << cm->sortForTab("albums");
                pass = false;
            }
            if (cm->sortForTab("artists") != "artist_desc") {
                qWarning() << "[Test-P37] sortForTab(artists) wrong:" << cm->sortForTab("artists");
                pass = false;
            }
            if (cm->sortForTab("folders") != "folder_desc") {
                qWarning() << "[Test-P37] sortForTab(folders) wrong:" << cm->sortForTab("folders");
                pass = false;
            }

            // Restore defaults
            cm->setTracksSort("title_asc");
            cm->setAlbumsSort("album_asc");
            cm->setArtistsSort("artist_asc");
            cm->setFoldersSort("folder_asc");

            qInfo() << "=== P37-T2 Rescan Sort Preservation Test Result:" << (pass ? "PASSED" : "FAILED") << "===";
            QCoreApplication::exit(pass ? 0 : 1);
        });
    }

    if (app.arguments().contains("--test-p37-t3")) {
        qInfo() << "=== Testing P37-T3: Independent Sort Field & Direction ===";
        QTimer::singleShot(300, [&app, mainWindow]() {
            bool pass = true;
            auto *cm = ConfigManager::instance();
            auto *libMgr = LibraryManager::instance();

            QSettings settings(PathManager::instance()->configFile(), QSettings::IniFormat);

            // Prepare three tracks with distinct values for every sortable field.
            TrackItem t1;
            t1.path = "C:/Music/a/01.flac";
            t1.title = "Alpha";
            t1.artist = "Artist A";
            t1.album = "Album A";
            t1.durationMs = 100000;
            t1.format = "FLAC";
            t1.bitrateKbps = 320;
            t1.fileSizeBytes = 1000;
            t1.dateAdded = 100;
            t1.dateModified = 1000;

            TrackItem t2;
            t2.path = "C:/Music/b/02.mp3";
            t2.title = "Beta";
            t2.artist = "Artist B";
            t2.album = "Album B";
            t2.durationMs = 200000;
            t2.format = "MP3";
            t2.bitrateKbps = 640;
            t2.fileSizeBytes = 2000;
            t2.dateAdded = 200;
            t2.dateModified = 2000;

            TrackItem t3;
            t3.path = "C:/Music/c/03.flac";
            t3.title = "Gamma";
            t3.artist = "Artist C";
            t3.album = "Album C";
            t3.durationMs = 300000;
            t3.format = "FLAC";
            t3.bitrateKbps = 960;
            t3.fileSizeBytes = 3000;
            t3.dateAdded = 300;
            t3.dateModified = 3000;

            // All seven fields, each in ascending and descending directions.
            QList<QPair<QString, QString>> cases = {
                { "title", "asc" },     { "title", "desc" },
                { "artist", "asc" },    { "artist", "desc" },
                { "album", "asc" },     { "album", "desc" },
                { "date_modified", "asc" }, { "date_modified", "desc" },
                { "duration", "asc" },  { "duration", "desc" },
                { "bitrate", "asc" },   { "bitrate", "desc" },
                { "size", "asc" },      { "size", "desc" }
            };

            int caseIndex = 0;
            for (const auto &c : cases) {
                ++caseIndex;
                // Set field and direction independently.
                cm->setTracksSortField(c.first);
                cm->setTracksSortDir(c.second);

                QString expectedKey = c.first + "_" + c.second;
                if (cm->tracksSort() != expectedKey) {
                    qWarning() << "[Test-P37-T3] Case" << caseIndex << "tracksSort wrong:" << cm->tracksSort() << "expected:" << expectedKey;
                    pass = false;
                    continue;
                }
                if (cm->tracksSortField() != c.first) {
                    qWarning() << "[Test-P37-T3] Case" << caseIndex << "field wrong:" << cm->tracksSortField();
                    pass = false;
                    continue;
                }
                if (cm->tracksSortDir() != c.second) {
                    qWarning() << "[Test-P37-T3] Case" << caseIndex << "dir wrong:" << cm->tracksSortDir();
                    pass = false;
                    continue;
                }

                // Rebuild re-applies the persisted sort.
                libMgr->setLibraryTracks({t1, t2, t3});
                QString firstTitle = libMgr->allTracks()->tracks().first().title;
                QString expectedFirst = (c.second == "asc") ? "Alpha" : "Gamma";
                if (firstTitle != expectedFirst) {
                    qWarning() << "[Test-P37-T3] Case" << caseIndex << "field=" << c.first << "dir=" << c.second
                               << "first track wrong:" << firstTitle << "expected:" << expectedFirst;
                    pass = false;
                    continue;
                }
                qInfo() << "[Test-P37-T3] Case" << caseIndex << "OK field=" << c.first << "dir=" << c.second
                        << "first=" << firstTitle;
            }

            // Direction toggle preserves the field; field selector preserves the direction.
            cm->setTracksSortField("bitrate");
            cm->setTracksSortDir("desc");
            cm->setTracksSortDir("asc");
            if (cm->tracksSortField() != "bitrate" || cm->tracksSortDir() != "asc") {
                qWarning() << "[Test-P37-T3] Direction toggle changed field:" << cm->tracksSortField() << cm->tracksSortDir();
                pass = false;
            }
            cm->setTracksSortField("duration");
            if (cm->tracksSortField() != "duration" || cm->tracksSortDir() != "asc") {
                qWarning() << "[Test-P37-T3] Field selector changed direction:" << cm->tracksSortField() << cm->tracksSortDir();
                pass = false;
            }

            // date_added is rejected by the field setter (removed from user-facing controls).
            cm->setTracksSortField("duration");
            cm->setTracksSortField("date_added");
            if (cm->tracksSortField() == "date_added") {
                qWarning() << "[Test-P37-T3] date_added was accepted as a user-facing field!";
                pass = false;
            } else {
                qInfo() << "[Test-P37-T3] date_added correctly rejected by field setter";
            }

            // Persisted selection restore: field + direction persist to config.
            cm->setTracksSortField("size");
            cm->setTracksSortDir("desc");
            QString persistedSort = settings.value("Library/TracksSort", "").toString();
            if (persistedSort != "size_desc") {
                qWarning() << "[Test-P37-T3] Persisted TracksSort wrong:" << persistedSort << "expected size_desc";
                pass = false;
            } else {
                qInfo() << "[Test-P37-T3] Persisted TracksSort:" << persistedSort;
            }

            // Albums / artists / folders field + direction setters.
            cm->setAlbumsSortField("artist");
            cm->setAlbumsSortDir("desc");
            if (cm->albumsSort() != "artist_desc" || cm->albumsSortField() != "artist" || cm->albumsSortDir() != "desc") {
                qWarning() << "[Test-P37-T3] Albums field/dir wrong:" << cm->albumsSort();
                pass = false;
            }
            cm->setArtistsSortField("track_count");
            cm->setArtistsSortDir("desc");
            if (cm->artistsSort() != "track_count_desc") {
                qWarning() << "[Test-P37-T3] Artists field/dir wrong:" << cm->artistsSort();
                pass = false;
            }
            cm->setFoldersSortField("folder");
            cm->setFoldersSortDir("asc");
            if (cm->foldersSort() != "folder_asc") {
                qWarning() << "[Test-P37-T3] Folders field/dir wrong:" << cm->foldersSort();
                pass = false;
            }

            // sortForTab mapping reflects the independent field + direction.
            if (cm->sortForTab("tracks") != "size_desc") {
                qWarning() << "[Test-P37-T3] sortForTab(tracks) wrong:" << cm->sortForTab("tracks");
                pass = false;
            }

            // Restore defaults.
            cm->setTracksSort("title_asc");
            cm->setAlbumsSort("album_asc");
            cm->setArtistsSort("artist_asc");
            cm->setFoldersSort("folder_asc");

            qInfo() << "=== P37-T3 Independent Sort Field & Direction Test Result:" << (pass ? "PASSED" : "FAILED") << "===";
            QCoreApplication::exit(pass ? 0 : 1);
        });
    }

    if (app.arguments().contains("--test-p37-t4")) {
        qInfo() << "=== Testing P37-T4: Cookie Image Containers ===";

        // Heap-allocated state so the step timer's lambda holds valid
        // references after the singleShot callback returns.
        struct T4State {
            bool pass = true;
            int step = 0;
            int stepTicks = 0;
            double coverMaxMorphT = 0.0;
            double avatarMaxMorphT = 0.0;
            QObject *avatarCookie = nullptr;
            QObject *coverCookie = nullptr;
        };
        auto *t4 = new T4State;

        // High-contrast test covers (stripes) for the loading checks.
        // Use data: URLs so image loading is async (file:// loads synchronously).
        // Two different images avoid the image cache returning Ready instantly.
        // Small 100x100 images load quickly.
        const QString testPng = QCoreApplication::applicationDirPath() + "/p37_t4_cover.png";
        QString testDataUrl;   // cover cookie
        QString avatarDataUrl; // avatar cookie
        {
            QImage test(500, 500, QImage::Format_RGB32);
            test.fill(Qt::black);
            QPainter painter(&test);
            for (int y = 0; y < 500; y += 10) {
                painter.setPen((y / 10) % 2 == 0 ? Qt::red : Qt::blue);
                painter.drawLine(0, y, 500, y);
            }
            painter.end();
            QByteArray pngBytes;
            QBuffer buffer(&pngBytes);
            buffer.open(QIODevice::WriteOnly);
            test.save(&buffer, "PNG");
            buffer.close();
            testDataUrl = QString("data:image/png;base64,") + pngBytes.toBase64();

            QImage avatar(500, 500, QImage::Format_RGB32);
            avatar.fill(Qt::black);
            QPainter avPainter(&avatar);
            for (int x = 0; x < 500; x += 10) {
                avPainter.setPen((x / 10) % 2 == 0 ? Qt::green : Qt::yellow);
                avPainter.drawLine(x, 0, x, 500);
            }
            avPainter.end();
            QByteArray avPngBytes;
            QBuffer avBuffer(&avPngBytes);
            avBuffer.open(QIODevice::WriteOnly);
            avatar.save(&avBuffer, "PNG");
            avBuffer.close();
            avatarDataUrl = QString("data:image/png;base64,") + avPngBytes.toBase64();

            if (!test.save(testPng, "PNG")) {
                qWarning() << "[Test-P37-T4] Failed to write test cover:" << testPng;
                QCoreApplication::exit(1);
                return 1;
            }
        }

        auto fail = [t4](const QString &msg) {
            qWarning() << "[Test-P37-T4]" << msg;
            t4->pass = false;
        };

        auto luminanceVariance = [](const QImage &grab, const QRect &region) -> double {
            if (region.width() < 2 || region.height() < 2) return -1.0;
            qint64 sum = 0, sumSq = 0;
            int n = 0;
            for (int y = region.y(); y < region.bottom(); y += 2) {
                for (int x = region.x(); x < region.right(); x += 2) {
                    const QRgb px = grab.pixel(x, y);
                    const int v = (qRed(px) + qGreen(px) + qBlue(px)) / 3;
                    sum += v;
                    sumSq += v * v;
                    ++n;
                }
            }
            if (n == 0) return -1.0;
            const double mean = double(sum) / n;
            return double(sumSq) / n - mean * mean;
        };

        auto containerRegion = [mainWindow](QObject *obj) -> QRect {
            QQuickItem *item = qobject_cast<QQuickItem*>(obj);
            if (!item) return QRect();
            const QPointF glF = item->mapToGlobal(QPointF(0.0, 0.0));
            const QPointF winF = mainWindow->mapFromGlobal(glF);
            const qreal dpr = mainWindow->devicePixelRatio();
            QRect r(int(winF.x() * dpr), int(winF.y() * dpr), int(48 * dpr), int(48 * dpr));
            return r.intersected(QRect(0, 0, int(mainWindow->width() * dpr), int(mainWindow->height() * dpr)));
        };

        auto checkContainer = [t4, fail](QObject *obj, const QString &name, const QString &widthLabel) {
            QQuickItem *item = qobject_cast<QQuickItem*>(obj);
            if (!item) { fail(name + " not a QQuickItem"); return; }
            if (item->width() != 48 || item->height() != 48) {
                fail(QString("%1 size wrong at %2: %3x%4").arg(name, widthLabel).arg(item->width()).arg(item->height()));
                return;
            }
            if (!item->isVisible()) {
                fail(QString("%1 not visible at %2").arg(name, widthLabel));
                return;
            }
            qInfo() << "[Test-P37-T4]" << name << "OK at" << widthLabel;
        };

        auto checkCanvasPainted = [t4, fail](QObject *obj, const QString &name) {
            QQuickItem *item = qobject_cast<QQuickItem*>(obj);
            if (!item) { fail(name + " not a QQuickItem"); return; }
            const QList<QQuickItem*> canvasChildren = item->findChildren<QQuickItem*>();
            bool painted = false;
            for (QQuickItem *ci : canvasChildren) {
                const QString cn = QString::fromLatin1(ci->metaObject()->className());
                if (cn.contains("Canvas")) {
                    painted = ci->property("painted").toBool();
                    break;
                }
            }
            qInfo() << "[Test-P37-T4]" << name << "canvas painted:" << painted;
            if (!painted) {
                fail(name + " canvas not painted");
            }
        };

        QTimer::singleShot(400, [&app, mainWindow, t4, testPng, testDataUrl, avatarDataUrl, fail, checkContainer, checkCanvasPainted]() {
            t4->avatarCookie = mainWindow ? mainWindow->findChild<QObject*>("avatarCookie") : nullptr;
            t4->coverCookie = mainWindow ? mainWindow->findChild<QObject*>("coverCookie") : nullptr;
            qInfo() << "[Test-P37-T4] avatarCookie found:" << (t4->avatarCookie != nullptr);
            qInfo() << "[Test-P37-T4] coverCookie found:" << (t4->coverCookie != nullptr);
            if (!t4->avatarCookie || !t4->coverCookie) {
                qWarning() << "[Test-P37-T4] Cookie containers missing";
                QCoreApplication::exit(1);
                return;
            }

            constexpr int kMaxTicks = 400;  // ~12s at 30ms; prevents infinite hang.

            auto *stepTimer = new QTimer(mainWindow);
            QObject::connect(stepTimer, &QTimer::timeout, [&app, mainWindow, t4, testPng, testDataUrl, avatarDataUrl, fail, checkContainer, checkCanvasPainted, stepTimer]() {
                mainWindow->requestUpdate();
                if (t4->stepTicks++ > kMaxTicks) {
                    fail("test timed out; last step was " + QString::number(t4->step));
                    stepTimer->stop();
                    QFile::remove(testPng);
                    qInfo() << "=== P37-T4 Cookie Image Containers Test Result:" << (t4->pass ? "PASSED" : "FAILED") << "===";
                    QCoreApplication::exit(t4->pass ? 0 : 1);
                    return;
                }
                switch (t4->step) {
                case 0:
                    mainWindow->setWidth(960);
                    QCoreApplication::processEvents();
                    QCoreApplication::processEvents();
                    checkContainer(t4->avatarCookie, "avatarCookie", "compact");
                    checkContainer(t4->coverCookie, "coverCookie", "compact");
                    t4->coverCookie->setProperty("source", testDataUrl);
                    QCoreApplication::processEvents();
                    t4->step = 1;
                    break;
                case 1:
                    if (!t4->coverCookie->property("loading").toBool()) t4->step = 2;
                    break;
                case 2: {
                    const double maxT = t4->coverCookie->property("maxMorphT").toDouble();
                    qInfo() << "[Test-P37-T4] coverCookie max morphT:" << maxT;
                    if (maxT < 0.1) fail("coverCookie loading morph did not advance");
                    checkCanvasPainted(t4->coverCookie, "coverCookie");
                    t4->avatarCookie->setProperty("source", avatarDataUrl);
                    QCoreApplication::processEvents();
                    t4->step = 3;
                    break;
                }
                case 3:
                    if (!t4->avatarCookie->property("loading").toBool()) t4->step = 4;
                    break;
                case 4: {
                    const double maxT = t4->avatarCookie->property("maxMorphT").toDouble();
                    qInfo() << "[Test-P37-T4] avatarCookie max morphT:" << maxT;
                    if (maxT < 0.1) fail("avatarCookie loading morph did not advance");
                    checkCanvasPainted(t4->avatarCookie, "avatarCookie");
                    t4->coverCookie->setProperty("source", QUrl("file:///nonexistent_p37_t4_cover.png"));
                    t4->avatarCookie->setProperty("source", QUrl("file:///nonexistent_p37_t4_avatar.png"));
                    t4->step = 5;
                    break;
                }
                case 5:
                    if (!t4->coverCookie->property("loading").toBool()
                        && !t4->avatarCookie->property("loading").toBool()) t4->step = 6;
                    break;
                case 6:
                    checkCanvasPainted(t4->coverCookie, "coverCookie(fallback)");
                    checkCanvasPainted(t4->avatarCookie, "avatarCookie(fallback)");
                    mainWindow->setWidth(1600);
                    QCoreApplication::processEvents();
                    QCoreApplication::processEvents();
                    t4->step = 7;
                    break;
                case 7:
                    checkContainer(t4->avatarCookie, "avatarCookie", "expanded");
                    checkContainer(t4->coverCookie, "coverCookie", "expanded");
                    checkCanvasPainted(t4->coverCookie, "coverCookie(expanded)");
                    checkCanvasPainted(t4->avatarCookie, "avatarCookie(expanded)");
                    QFile::remove(testPng);
                    stepTimer->stop();
                    qInfo() << "=== P37-T4 Cookie Image Containers Test Result:" << (t4->pass ? "PASSED" : "FAILED") << "===";
                    QCoreApplication::exit(t4->pass ? 0 : 1);
                    break;
                default:
                    stepTimer->stop();
                    break;
                }
            });
            stepTimer->start(30);
        });
    }

    auto restoreWindow = [mainWindow]() {
        if (!mainWindow) return;
        if (mainWindow->visibility() == QWindow::Minimized || !mainWindow->isVisible()) {
            mainWindow->showNormal();
        }
        mainWindow->raise();
        mainWindow->requestActivate();
    };

    QObject::connect(restoreAction, &QAction::triggered, restoreWindow);
    QObject::connect(trayIcon, &QSystemTrayIcon::activated, [restoreWindow](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::DoubleClick || reason == QSystemTrayIcon::Trigger) {
            restoreWindow();
        }
    });

#if defined(_WIN32)
    qDebug() << "[DWM] Root objects count:" << engine.rootObjects().size();
    if (!engine.rootObjects().isEmpty()) {
        QObject *rootObj = engine.rootObjects().first();
        qDebug() << "[DWM] Root object class:" << rootObj->metaObject()->className();
        if (auto *qquickWin = qobject_cast<QQuickWindow*>(rootObj)) {
            HWND hwnd = reinterpret_cast<HWND>(qquickWin->winId());
            qDebug() << "[DWM] hwnd:" << hwnd;
            if (hwnd) {
                // Install native event filter to handle WM_NCCALCSIZE and remove default chrome
                auto *filter = new FramelessNativeFilter(hwnd);
                app.installNativeEventFilter(filter);
                QObject::connect(&app, &QCoreApplication::aboutToQuit, [&app, filter]() {
                    app.removeNativeEventFilter(filter);
                    delete filter;
                });

                // 1. Enable Native Animation Styles, Taskbar Toggle & System Menu
                LONG_PTR style = GetWindowLongPtr(hwnd, GWL_STYLE);
                SetWindowLongPtr(hwnd, GWL_STYLE, style | WS_CAPTION | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU);
                SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);

                // 2. Windows 11 Native Rounded Corners (DWMWCP_ROUND = 2)
                DWORD cornerPreference = DWMWCP_ROUND;
                HRESULT hrCorner = DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPreference, sizeof(cornerPreference));
                qDebug() << "[DWM] Window corner preference result:" << hrCorner;

                // 3. Native Drop Shadow for Frameless Window (1px bottom margin)
                MARGINS margins = { 0, 0, 1, 0 };
                HRESULT hrShadow = DwmExtendFrameIntoClientArea(hwnd, &margins);
                qDebug() << "[DWM] Drop shadow margin result:" << hrShadow;

                // 4. Dynamic DWM margin and corner adjustment on maximize/restore to prevent white leak
                QObject::connect(qquickWin, &QQuickWindow::visibilityChanged, [hwnd](QWindow::Visibility visibility) {
                    if (visibility == QWindow::Maximized || visibility == QWindow::FullScreen) {
                        MARGINS maxMargins = { 0, 0, 0, 0 };
                        DwmExtendFrameIntoClientArea(hwnd, &maxMargins);
                        DWORD cp = DWMWCP_DONOTROUND;
                        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cp, sizeof(cp));
                    } else {
                        MARGINS normMargins = { 0, 0, 1, 0 };
                        DwmExtendFrameIntoClientArea(hwnd, &normMargins);
                        DWORD cp = DWMWCP_ROUND;
                        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cp, sizeof(cp));
                    }
                });
            }
        } else {
            qWarning() << "[DWM] Root object is not a QQuickWindow!";
        }
    }
#else
    // On Linux (X11 / Wayland), Qt handles frameless window management via Qt::FramelessWindowHint in Main.qml
    // Native window dragging and resizing are delegated to startSystemMove() / startSystemResize() in CustomTitleBar & WindowResizeHandler.
    qDebug() << "[Viewport] Non-Windows platform detected (" << app.platformName() << "). Using standard Qt frameless viewport.";
    if (!engine.rootObjects().isEmpty()) {
        QObject *rootObj = engine.rootObjects().first();
        if (auto *qquickWin = qobject_cast<QQuickWindow*>(rootObj)) {
            qDebug() << "[Viewport] Root window initialized successfully.";
        }
    }
#endif

    return app.exec();
}
