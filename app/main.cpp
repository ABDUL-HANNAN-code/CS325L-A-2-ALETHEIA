// SPDX-License-Identifier: GPL-3.0-or-later
#include "mainwindow.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QSocketNotifier>
#include <QTimer>

#include <csignal>
#include <sys/socket.h>
#include <unistd.h>

/* SIGINT/SIGTERM/SIGHUP: Qt calls are not async-signal-safe, so the handler
 * only writes one byte to a socket. The event loop reads it and quits, and
 * MainWindow::shutdown() then stops the services in order. */
static int g_sigfd[2] = {-1, -1};

static void onSignal(int)
{
    const char byte = 1;
    const ssize_t n = ::write(g_sigfd[0], &byte, 1);
    (void)n;
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("aletheia-gui"));
    app.setApplicationVersion(QStringLiteral("1.0.0"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("ALETHEIA OS forensic workstation GUI"));
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption rootOpt(QStringLiteral("cases-root"),
                               QStringLiteral("Directory holding ALETHEIA cases"),
                               QStringLiteral("dir"));
    QCommandLineOption caseOpt(QStringLiteral("case"),
                               QStringLiteral("Case directory to open"),
                               QStringLiteral("dir"));
    QCommandLineOption selftestOpt(QStringLiteral("selftest"),
                                   QStringLiteral("Build the window, process events and exit"));
    parser.addOption(rootOpt);
    parser.addOption(caseOpt);
    parser.addOption(selftestOpt);
    QCommandLineOption servicesOpt(QStringLiteral("start-services"),
                                   QStringLiteral("Start custodyd and aletheia-verify for the open case"));
    parser.addOption(servicesOpt);
    parser.process(app);

    QString casesRoot = parser.value(rootOpt);
    if (casesRoot.isEmpty()) {
        const QByteArray env = qgetenv("ALETHEIA_ROOT");
        casesRoot = env.isEmpty() ? QDir::currentPath() + QStringLiteral("/cases")
                                  : QString::fromLocal8Bit(env) + QStringLiteral("/cases");
    }
    const QString initialCase = parser.value(caseOpt);

    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, g_sigfd) != 0)
        qFatal("cannot create the signal socket");
    QSocketNotifier signalNotifier(g_sigfd[1], QSocketNotifier::Read);
    QObject::connect(&signalNotifier, &QSocketNotifier::activated, &app, [&]() {
        char byte;
        while (::read(g_sigfd[1], &byte, 1) > 0) { }
        fprintf(stderr, "aletheia-gui: signal received, shutting down\n");
        app.quit();
    });
    struct sigaction sa = {};
    sa.sa_handler = onSignal;
    sa.sa_flags = SA_RESTART;
    sigemptyset(&sa.sa_mask);
    for (int sig : {SIGINT, SIGTERM, SIGHUP})
        sigaction(sig, &sa, nullptr);

    MainWindow window(QDir(casesRoot).absolutePath(), initialCase);
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &window, &MainWindow::shutdown);
    window.show();
    if (parser.isSet(servicesOpt) && !window.startServices())
        fprintf(stderr, "aletheia-gui: services did not start; see the case's runtime logs\n");

    if (parser.isSet(selftestOpt)) {
        QTimer::singleShot(150, &app, &QCoreApplication::quit);
        const int rc = app.exec();
        printf("ALETHEIA-GUI-SELFTEST OK (cases root: %s, cases: %d)\n",
               qPrintable(window.casesRoot()), static_cast<int>(window.caseDirs().size()));
        return rc;
    }
    return app.exec();
}
