/*
 * SPDX-FileCopyrightText: 2006 Peter Penz <peter.penz19@gmail.com>
 * SPDX-FileCopyrightText: 2006 Stefan Monov <logixoul@gmail.com>
 * SPDX-FileCopyrightText: 2015 Mathieu Tarral <mathieu.tarral@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "admin/workerintegration.h"
#include "config-dolphin.h"
#include "dbusinterface.h"
#include "dolphin_generalsettings.h"
#include "dolphin_version.h"
#include "dolphindebug.h"
#include "dolphinmainwindow.h"
#include "global.h"
#ifdef Q_OS_MACOS
#include "macos/colorscheme.h"
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
#include "windows/windowsdefaults.h"
#endif
#ifdef Q_OS_WIN
#include "windows/windowsfont.h"
#endif
#if HAVE_KUSERFEEDBACK
#include "userfeedback/dolphinfeedbackprovider.h"
#endif

#include <KAboutData>
#include <KConfigGui>
#include <KCrash>
#include <KDBusService>
#include <KIO/PreviewJob>
#include <KIconTheme>
#include <KLocalizedString>
#include <KWindowSystem>

#define HAVE_STYLE_MANAGER __has_include(<KStyleManager>)
#if HAVE_STYLE_MANAGER
#include <KStyleManager>
#endif

#include <QApplication>
#include <QCommandLineParser>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QIcon>
#include <QSessionManager>
#include <QTimer>

#if HAVE_X11
#include <private/qtx11extras_p.h>
#endif

#ifndef Q_OS_WIN
#include <unistd.h>
#endif
#include <iostream>

#ifdef Q_OS_MACOS
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QLocale>
#include <QPointer>
#include <QTranslator>
#include <libproc.h>

// Through an .app symlink Qt can resolve qt.conf relative to Contents/MacOS.
// Set the physical bundle's path before QApplication needs Cocoa. KIO workers
// run outside the bundle and inherit the same path for thumbnail creators.
static void prepareMacPluginPath()
{
    char executable[PROC_PIDPATHINFO_MAXSIZE];
    if (proc_pidpath(getpid(), executable, sizeof(executable)) <= 0) {
        return;
    }

    QDir plugins = QFileInfo(QFile::decodeName(executable)).absoluteDir();
    if (!plugins.path().endsWith(QStringLiteral(".app/Contents/MacOS")) || !plugins.cdUp() || !plugins.cd(QStringLiteral("PlugIns"))) {
        return;
    }

    // A colon in a folder name cannot be escaped in QT_PLUGIN_PATH. Keep
    // the directory intact in Qt's list instead of exporting fragments.
    if (plugins.path().contains(QDir::listSeparator())) {
        QCoreApplication::setLibraryPaths(QStringList{plugins.path()} + QCoreApplication::libraryPaths());
        return;
    }

    const auto inherited = qgetenv("QT_PLUGIN_PATH");
    const QByteArray pluginPath = QFile::encodeName(plugins.path()) + (inherited.isEmpty() ? QByteArray() : ':' + inherited);
    qputenv("QT_PLUGIN_PATH", pluginPath);
}

// macOS sends "open folder" and "reveal file" requests as Apple Events, which Qt delivers as QFileOpenEvent.
class FileOpenEventFilter : public QObject
{
public:
    explicit FileOpenEventFilter(DolphinMainWindow *window)
        : m_window(window)
    {
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() != QEvent::FileOpen || !m_window) {
            return QObject::eventFilter(watched, event);
        }
        const QUrl url = static_cast<QFileOpenEvent *>(event)->url();
        if (QFileInfo(url.toLocalFile()).isDir()) {
            m_window->openDirectories({url}, false);
        } else {
            m_window->openFiles({url}, false);
        }
        m_window->show();
        m_window->raise();
        m_window->QWidget::activateWindow(); // DolphinMainWindow::activateWindow(token) hides this overload
        return true;
    }

private:
    QPointer<DolphinMainWindow> m_window;
};
#endif

constexpr auto dolphinTranslationDomain{"dolphin"};

int main(int argc, char **argv)
{
#ifdef Q_OS_MACOS
    // LaunchServices may supply a generic C.UTF-8 locale. gettext suppresses
    // translations in that locale even when LANGUAGE explicitly selects Japanese.
    if (qgetenv("LC_ALL") == "C.UTF-8" && qEnvironmentVariableIsEmpty("LC_MESSAGES")) {
        qunsetenv("LC_ALL");
        qputenv("LANG", QLocale::system().name().toUtf8().append(".UTF-8"));
    }
    // Without a session bus, both Dolphin and its KIO workers block in dbus_bus_register.
    if (!qEnvironmentVariableIsSet("DBUS_SESSION_BUS_ADDRESS")) {
        qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    }
    prepareMacPluginPath();
#endif
#ifndef Q_OS_WIN
    // Prohibit using sudo or kdesu (but allow using the root user directly)
    if (getuid() == 0 && (!qEnvironmentVariableIsEmpty("SUDO_USER") || !qEnvironmentVariableIsEmpty("KDESU_USER"))) {
        QCoreApplication app(argc, argv); // Needed for the xi18ndc() call below.
        std::cout << qPrintable(
            xi18ndc(dolphinTranslationDomain,
                    "@info:shell %1 is a terminal command",
                    "Running <application>Dolphin</application> with <command>sudo</command> is discouraged. Please run <icode>%1</icode> instead.",
                    QStringLiteral("dolphin --sudo")))
                  << '\n';
        // We could perform a privilege de-escalation here and continue as normal. It is a bit safer though to simply let the user restart without sudo.
        return EXIT_FAILURE;
    }
#endif

    /**
     * trigger initialisation of proper icon theme
     */
    KIconTheme::initTheme();

    QApplication app(argc, argv);
#ifdef Q_OS_MACOS
    const QDir contents(QCoreApplication::applicationDirPath() + QStringLiteral("/.."));
    KLocalizedString::addDomainLocaleDir(dolphinTranslationDomain, contents.absoluteFilePath(QStringLiteral("Resources/locale")));
    // ECM loads framework catalogs. Qt's standard dialog buttons need qtbase separately.
    // As in ECM, prefer the per-application UI language over the macOS locale.
    QTranslator qtTranslator;
    const QString preferredLanguage = qEnvironmentVariable("LANGUAGE").section(QLatin1Char(':'), 0, 0);
    const QLocale uiLocale = preferredLanguage.isEmpty() ? QLocale::system() : QLocale(preferredLanguage);
    if (qtTranslator.load(uiLocale, QStringLiteral("qtbase"), QStringLiteral("_"), contents.absoluteFilePath(QStringLiteral("Resources/translations")))) {
        app.installTranslator(&qtTranslator);
    }
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    QIcon dolphinIcon;
#ifdef Q_OS_WIN
    for (const int size : {16, 20, 22, 24, 32, 40, 48, 64, 128, 256}) {
        dolphinIcon.addFile(QStringLiteral(":/dolphin/windows/icons/%1-apps-org.kde.dolphin.png").arg(size));
    }
#else
    // Keep the running app and its dialogs in sync with the Finder icon.
    dolphinIcon.addFile(contents.absoluteFilePath(QStringLiteral("Resources/dolphin.icns")));
#endif
    app.setWindowIcon(dolphinIcon.availableSizes().isEmpty() ? QIcon::fromTheme(QStringLiteral("org.kde.dolphin"), app.windowIcon()) : dolphinIcon);
#else
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("org.kde.dolphin"), app.windowIcon()));
#endif

#if HAVE_STYLE_MANAGER
    /**
     * trigger initialisation of proper application style
     */
    KStyleManager::initStyle();
#else
    /**
     * For Windows and macOS: use Breeze if available
     * Of all tested styles that works the best for us
     */
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    QApplication::setStyle(QStringLiteral("breeze"));
#endif
#endif

    KLocalizedString::setApplicationDomain(dolphinTranslationDomain);

    KAboutData aboutData(
        QStringLiteral("dolphin"),
#ifdef Q_OS_WIN
        i18n("Dolphin") + QStringLiteral(" m-home"),
        QStringLiteral(DOLPHIN_VERSION_STRING "-m-home.19"),
#elif defined(Q_OS_MACOS)
        QStringLiteral("Shirofin"),
        QStringLiteral(DOLPHIN_VERSION_STRING "-shirofin.macos." M_HOME_MACOS_REVISION),
#else
        i18n("Dolphin"),
        QStringLiteral(DOLPHIN_VERSION_STRING),
#endif
        i18nc("@title", "File Manager"),
        KAboutLicense::GPL,
        i18nc("@info:credit", "© 2006–%1 The Dolphin Developers", QStringLiteral("2026"))); // years term not localized, pass as string, not int
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    aboutData.setProgramLogo(app.windowIcon());
#endif
    aboutData.setHomepage(QStringLiteral("https://apps.kde.org/dolphin"));
    aboutData.addAuthor(i18nc("@info:credit", "Felix Ernst"),
                        i18nc("@info:credit", "Maintainer (since 2021) and developer"),
                        QStringLiteral("felixernst@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "Méven Car"),
                        i18nc("@info:credit", "Maintainer (since 2021) and developer (since 2019)"),
                        QStringLiteral("meven@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "Elvis Angelaccio"),
                        i18nc("@info:credit", "Maintainer (2018–2021) and developer"),
                        QStringLiteral("elvis.angelaccio@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "Emmanuel Pescosta"),
                        i18nc("@info:credit", "Maintainer (2014–2018) and developer"),
                        QStringLiteral("emmanuelpescosta099@gmail.com"));
    aboutData.addAuthor(i18nc("@info:credit", "Frank Reininghaus"),
                        i18nc("@info:credit", "Maintainer (2012–2014) and developer"),
                        QStringLiteral("frank78ac@googlemail.com"));
    aboutData.addAuthor(i18nc("@info:credit", "Peter Penz"),
                        i18nc("@info:credit", "Maintainer and developer (2006–2012)"),
                        QStringLiteral("peter.penz19@gmail.com"));
    aboutData.addAuthor(i18nc("@info:credit", "Sebastian Trüg"), i18nc("@info:credit", "Developer"), QStringLiteral("trueg@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "David Faure"), i18nc("@info:credit", "Developer"), QStringLiteral("faure@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "Aaron J. Seigo"), i18nc("@info:credit", "Developer"), QStringLiteral("aseigo@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "Rafael Fernández López"), i18nc("@info:credit", "Developer"), QStringLiteral("ereslibre@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "Kevin Ottens"), i18nc("@info:credit", "Developer"), QStringLiteral("ervin@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "Holger Freyther"), i18nc("@info:credit", "Developer"), QStringLiteral("freyther@gmx.net"));
    aboutData.addAuthor(i18nc("@info:credit", "Max Blazejak"), i18nc("@info:credit", "Developer"), QStringLiteral("m43ksrocks@gmail.com"));
    aboutData.addAuthor(i18nc("@info:credit", "Michael Austin"), i18nc("@info:credit", "Documentation"), QStringLiteral("tuxedup@users.sourceforge.net"));
    aboutData.addAuthor(i18nc("@info:credit", "Yuma Kakei"), i18nc("@info:credit", "Documentation"), QStringLiteral("yumasansansan@gmail.com"));

    KAboutData::setApplicationData(aboutData);
    KCrash::initialize();

    QCommandLineParser parser;
    aboutData.setupCommandLine(&parser);

    // command line options
    parser.addOption(QCommandLineOption(QStringList() << QStringLiteral("select"),
                                        i18nc("@info:shell",
                                              "The files and folders passed as arguments "
                                              "will be selected.")));
    parser.addOption(QCommandLineOption(QStringList() << QStringLiteral("split"), i18nc("@info:shell", "Dolphin will get started with a split view.")));
    parser.addOption(QCommandLineOption(QStringList() << QStringLiteral("new-window"), i18nc("@info:shell", "Dolphin will explicitly open in a new window.")));
    parser.addOption(QCommandLineOption(QStringList() << QStringLiteral("sudo") << QStringLiteral("admin"),
                                        i18nc("@info:shell", "Set up Dolphin for administrative tasks.")));
    parser.addOption(
        QCommandLineOption(QStringList() << QStringLiteral("daemon"), i18nc("@info:shell", "Start Dolphin Daemon (only required for DBus Interface).")));
#ifdef BUILD_TESTING
    {
        QCommandLineOption selfTestOption(QStringLiteral("self-test"));
        parser.addOption(selfTestOption);
    }
#endif
    parser.addPositionalArgument(QStringLiteral("+[Url]"), i18nc("@info:shell", "Document to open"));

    parser.process(app);
    aboutData.processCommandLine(&parser);

#ifdef Q_OS_MACOS
    MacColorScheme::initialize();
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    const bool arrangeDocks = !parser.isSet(QStringLiteral("daemon")) && WindowsDefaults::initialize();
#endif
    const bool splitView = parser.isSet(QStringLiteral("split")) || GeneralSettings::splitView();
    const bool openFiles = parser.isSet(QStringLiteral("select"));
    const bool adminWorkerInfoWanted = parser.isSet(QStringLiteral("sudo")) || parser.isSet(QStringLiteral("admin"));
    const QStringList args = parser.positionalArguments();
    QList<QUrl> urls = Dolphin::validateUris(args);
    // We later mutate urls, so we need to store if it was empty originally
    const bool startedWithURLs = !urls.isEmpty();

    if (adminWorkerInfoWanted || std::any_of(urls.cbegin(), urls.cend(), [](const QUrl &url) {
            return url.scheme() == QStringLiteral("admin");
        })) {
        Admin::guideUserTowardsInstallingAdminWorker();
    }

    if (parser.isSet(QStringLiteral("daemon"))) {
        // Prevent KApplicationLauncherJob from cause the application to quit on job finish.
        QCoreApplication::setQuitLockEnabled(false);

        // Disable session management for the daemonized version
        // See https://bugs.kde.org/show_bug.cgi?id=417219
        auto disableSessionManagement = [](QSessionManager &sm) {
            sm.setRestartHint(QSessionManager::RestartNever);
        };
        QObject::connect(&app, &QGuiApplication::commitDataRequest, disableSessionManagement);
        QObject::connect(&app, &QGuiApplication::saveStateRequest, disableSessionManagement);

#ifdef FLATPAK
        KDBusService dolphinDBusService(KDBusService::NoExitOnFailure);
#else
        KDBusService dolphinDBusService;
#endif
        DBusInterface interface;
        interface.setAsDaemon();
        return app.exec();
    }

    if (!parser.isSet(QStringLiteral("new-window"))) {
        QString token;
        if (KWindowSystem::isPlatformWayland()) {
            token = qEnvironmentVariable("XDG_ACTIVATION_TOKEN");
        } else if (KWindowSystem::isPlatformX11()) {
#if HAVE_X11
            token = QX11Info::nextStartupId();
#endif
        }

        if (Dolphin::attachToExistingInstance(urls, openFiles, splitView, QString(), token)) {
            // Successfully attached to existing instance of Dolphin
            return 0;
        }
    }

    urls = Dolphin::startupUrls(urls, splitView);

#ifdef Q_OS_WIN
    WindowsFont::applyApplicationFont();
#endif
    DolphinMainWindow *mainWindow = new DolphinMainWindow();
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    if (arrangeDocks) {
        WindowsDefaults::arrangeDocks(mainWindow);
    }
#endif

    if (openFiles) {
        mainWindow->openFiles(urls, splitView);
    } else {
        mainWindow->openDirectories(urls, splitView);
    }

    mainWindow->show();

    // Allow starting Dolphin on a system that is not running DBus:
    KDBusService::StartupOptions serviceOptions = KDBusService::Multiple;
    if (!QDBusConnection::sessionBus().isConnected()) {
        serviceOptions |= KDBusService::NoExitOnFailure;
    }
    KDBusService dolphinDBusService(serviceOptions);
    DBusInterface interface;

    if (!app.isSessionRestored()) {
        KConfigGui::setSessionConfig(QStringLiteral("dolphin"), QStringLiteral("dolphin"));
    }

    // Only restore session if:
    // 1. Not explicitly opening a new instance
    // 2. The "remember state" setting is enabled or session restoration after
    //    reboot is in use
    // 3. This is the first instance or restoring multiple instances with
    //    session restoration after reboot enabled
    // 4. There is a session available to restore
    if (app.isSessionRestored() || (!parser.isSet(QStringLiteral("new-window")) && GeneralSettings::rememberOpenedTabs())) {
        // Get saved state data for the last-closed Dolphin instance
        const QString serviceName = QStringLiteral("org.kde.dolphin-%1").arg(QCoreApplication::applicationPid());
        const auto instancesCount = Dolphin::dolphinGuiInstances(serviceName).size();
        if (instancesCount == 1 || (app.isSessionRestored() && instancesCount > 0)) {
            const QString className = KXmlGuiWindow::classNameOfToplevel(1);
            if (className == QLatin1String("DolphinMainWindow")) {
                mainWindow->restore(1);
                // If the user passed any URLs to Dolphin, open those in the
                // window after session-restoring it
                if (startedWithURLs) {
                    if (openFiles) {
                        mainWindow->openFiles(urls, splitView);
                    } else {
                        mainWindow->openDirectories(urls, splitView);
                    }
                }
            } else {
                qCWarning(DolphinDebug) << "Unknown class " << className << " in session saved data!";
            }
        }
    } else if (splitView) {
        // if split mode is set by default and we do not restore last session view
        // we need to call it to properly activate dolphin view
        if (openFiles) {
            mainWindow->openFiles(urls, splitView);
        } else {
            mainWindow->openDirectories(urls, splitView);
        }
    }

    mainWindow->setSessionAutoSaveEnabled(GeneralSettings::rememberOpenedTabs());

#ifdef Q_OS_MACOS
    app.installEventFilter(new FileOpenEventFilter(mainWindow));
#endif

    if (adminWorkerInfoWanted) {
        Admin::guideUserTowardsUsingAdminWorker();
    }

#if HAVE_KUSERFEEDBACK
    auto feedbackProvider = DolphinFeedbackProvider::instance();
    Q_UNUSED(feedbackProvider)
#endif

#ifdef BUILD_TESTING
    if (parser.isSet(QStringLiteral("self-test"))) {
        QTimer::singleShot(std::chrono::milliseconds(500), &app, &QCoreApplication::quit);
    }
#endif

    return app.exec(); // krazy:exclude=crash;
}
