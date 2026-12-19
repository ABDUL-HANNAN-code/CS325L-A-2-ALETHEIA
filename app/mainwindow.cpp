// SPDX-License-Identifier: GPL-3.0-or-later
#include "mainwindow.h"

#include "acquisitiontab.h"
#include "custodytab.h"
#include "verificationtab.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QPushButton>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <fcntl.h>
#include <unistd.h>

static QString findAletheiaBinary()
{
    const QByteArray env = qgetenv("ALETHEIA_BIN");
    if (!env.isEmpty() && QFileInfo::exists(QString::fromLocal8Bit(env)))
        return QString::fromLocal8Bit(env);
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        appDir + "/aletheia",
        appDir + "/../aletheia",
        appDir + "/../build/aletheia",
        QDir::currentPath() + "/build/aletheia",
        QDir::currentPath() + "/aletheia",
    };
    for (const QString &c : candidates) {
        QFileInfo fi(c);
        if (fi.exists() && fi.isExecutable())
            return fi.absoluteFilePath();
    }
    const QString found = QStandardPaths::findExecutable("aletheia");
    return found.isEmpty() ? QStringLiteral("aletheia") : found;
}

MainWindow::MainWindow(const QString &casesRoot, const QString &initialCase, QWidget *parent)
    : QMainWindow(parent), m_casesRoot(QDir(casesRoot).absolutePath())
{
    setWindowTitle(QStringLiteral("ALETHEIA OS — Forensic Workstation"));
    resize(1280, 860);

    auto *central = new QWidget(this);
    auto *layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *top = new QWidget(central);
    top->setObjectName("topbar");
    auto *topLayout = new QHBoxLayout(top);
    topLayout->setContentsMargins(20, 12, 20, 12);
    auto *title = new QLabel(QStringLiteral("ALETHEIA OS"), top);
    title->setObjectName("brand");
    m_header = new QLabel(QStringLiteral("No case selected"), top);
    m_header->setObjectName("caseHeader");
    m_badge = new QLabel(QStringLiteral("chain —"), top);
    m_badge->setObjectName("badge");
    auto *comboLabel = new QLabel(QStringLiteral("Case:"), top);
    m_combo = new QComboBox(top);
    m_combo->setMinimumWidth(280);
    auto *refresh = new QPushButton(QStringLiteral("Refresh"), top);
    topLayout->addWidget(title);
    topLayout->addSpacing(18);
    topLayout->addWidget(m_header, 1);
    topLayout->addWidget(m_badge);
    topLayout->addSpacing(14);
    topLayout->addWidget(comboLabel);
    topLayout->addWidget(m_combo);
    topLayout->addWidget(refresh);
    m_services = new QPushButton(QStringLiteral("Start services"), top);
    m_services->setToolTip(QStringLiteral("custodyd and aletheia-verify for the open case"));
    topLayout->addWidget(m_services);
    layout->addWidget(top);

    m_tabs = new QTabWidget(central);
    m_tabs->addTab(new VerificationTab(this), QStringLiteral("Member 1 · Verification && Reports (242757)"));
    m_tabs->addTab(new CustodyTab(this), QStringLiteral("Member 2 · Custody && Protection (242709)"));
    m_tabs->addTab(new AcquisitionTab(this), QStringLiteral("Member 3 · Acquisition (242727)"));
    layout->addWidget(m_tabs, 1);
    setCentralWidget(central);

    setStyleSheet(QStringLiteral(
        "QMainWindow { background:#f4f7fa; }"
        "#topbar { background:#12233a; color:#e8eef6; }"
        "#brand { font-size:18px; font-weight:700; letter-spacing:3px; color:#7fe3d4; }"
        "#caseHeader { color:#dbe7f3; font-size:13px; }"
        "#badge { padding:4px 10px; border-radius:10px; background:#24405f; font-weight:600; }"
        "#topbar QLabel { color:#e8eef6; }"
        "#topbar QComboBox { color:#12233a; background:#ffffff; padding:4px 8px; border-radius:4px; }"
        "#topbar QPushButton { padding:5px 12px; border-radius:4px; border:1px solid #5d7795; background:#1b3350; color:#e8eef6; }"
        "QTabWidget::pane { border:0; }"
        "QTabBar::tab { padding:9px 16px; background:#e3eaf2; color:#23364e; border:0; }"
        "QTabBar::tab:selected { background:#ffffff; color:#0f766e; font-weight:700; }"
        "QGroupBox { background:#ffffff; border:1px solid #dbe3ec; border-radius:8px; margin-top:12px; padding-top:10px; font-weight:600; }"
        "QGroupBox::title { subcontrol-origin: margin; left:10px; padding:0 4px; color:#0f5f58; }"
        "QPushButton { padding:6px 12px; border:1px solid #b9c6d6; border-radius:5px; background:#ffffff; }"
        "QPushButton:hover { border-color:#0f766e; }"
        "QPushButton:disabled { color:#98a6b7; background:#eef2f7; }"
        "QPushButton#primary { background:#0f766e; color:#ffffff; border-color:#0f766e; font-weight:600; }"
        "QTableWidget { background:#ffffff; border:1px solid #dbe3ec; border-radius:6px; gridline-color:#e8eef4; }"
        "QHeaderView::section { background:#eef3f8; border:0; border-bottom:1px solid #dbe3ec; padding:5px; font-weight:600; color:#3a4d63; }"
        "QLineEdit, QComboBox { padding:5px 7px; border:1px solid #b9c6d6; border-radius:4px; background:#ffffff; color:#14243a; }"
        "QProgressBar { border:1px solid #b9c6d6; border-radius:5px; text-align:center; background:#eef2f7; height:20px; }"
        "QProgressBar::chunk { background:#0f766e; }"
        "QPlainTextEdit { background:#0f1c2e; color:#cfe3f7; border-radius:5px; font-family:Consolas,monospace; }"
        "QListWidget { background:#ffffff; border:1px solid #dbe3ec; border-radius:6px; }"
    ));

    m_proc = new QProcess(this);
    m_proc->setProcessChannelMode(QProcess::SeparateChannels);
    connect(m_proc, &QProcess::readyReadStandardOutput, this, [this]() {
        m_out += QString::fromLocal8Bit(m_proc->readAllStandardOutput());
    });
    connect(m_proc, &QProcess::readyReadStandardError, this, [this]() {
        m_err += QString::fromLocal8Bit(m_proc->readAllStandardError());
    });
    connect(m_proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &MainWindow::onProcessFinished);
    connect(m_proc, &QProcess::errorOccurred, this, &MainWindow::onProcessError);
    connect(m_combo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onComboChanged);
    connect(refresh, &QPushButton::clicked, this, &MainWindow::onRefreshClicked);

    connect(m_services, &QPushButton::clicked, this, [this]() {
        if (m_children.isEmpty())
            startServices();
        else
            stopServices();
    });
    // The services write to the case on their own; show it without a click.
    m_poll = new QTimer(this);
    m_poll->setInterval(1000);
    connect(m_poll, &QTimer::timeout, this, &MainWindow::pollCase);
    m_poll->start();

    reloadCases();
    if (!initialCase.isEmpty()) {
        const QString abs = QDir(initialCase).absolutePath();
        selectCase(abs);
    }
}

QString MainWindow::aletheiaBin() const
{
    return findAletheiaBinary();
}

bool MainWindow::isBusy() const
{
    return m_busy;
}

void MainWindow::onRefreshClicked()
{
    reloadCases();
    if (!m_caseDir.isEmpty())
        loadStatus(m_caseDir);
}

void MainWindow::reloadCases()
{
    QDir root(m_casesRoot);
    QStringList dirs;
    if (root.exists()) {
        const QFileInfoList entries = root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo &fi : entries) {
            if (QFileInfo::exists(fi.absoluteFilePath() + "/case.db"))
                dirs << fi.absoluteFilePath();
        }
    }
    m_caseDirs = dirs;
    QSignalBlocker blocker(m_combo);
    m_combo->clear();
    for (const QString &d : dirs)
        m_combo->addItem(QFileInfo(d).fileName());
    int idx = dirs.indexOf(m_caseDir);
    if (idx >= 0)
        m_combo->setCurrentIndex(idx);
    else if (!dirs.isEmpty()) {
        m_combo->setCurrentIndex(0);
        blocker.unblock();
        emit casesChanged(dirs);    // fill the lists before choosing a case
        selectCase(dirs.first());
        return;
    } else {
        m_caseDir.clear();
        m_status = QJsonObject();
        updateHeader();
        emit caseDirChanged(QString());
        emit statusChanged(m_status);
    }
    emit casesChanged(dirs);
}

void MainWindow::selectCase(const QString &dir)
{
    if (dir.isEmpty())
        return;
    m_caseDir = QDir(dir).absolutePath();
    const int idx = m_caseDirs.indexOf(m_caseDir);
    if (idx >= 0) {
        QSignalBlocker blocker(m_combo);
        m_combo->setCurrentIndex(idx);
    }
    if (!m_children.isEmpty() && m_childrenDir != m_caseDir)
        stopServices();             // services belong to one case
    loadStatus(m_caseDir);
    emit caseDirChanged(m_caseDir);
    updateServices();
}

void MainWindow::onComboChanged(int index)
{
    if (index < 0 || index >= m_caseDirs.size())
        return;
    selectCase(m_caseDirs.at(index));
}

void MainWindow::loadStatus(const QString &dir)
{
    QProcess p;
    p.start(aletheiaBin(), {QStringLiteral("status"), dir, QStringLiteral("--json")});
    if (!p.waitForFinished(8000) || p.exitCode() != 0) {
        m_status = QJsonObject();
    } else {
        const QJsonDocument doc = QJsonDocument::fromJson(p.readAllStandardOutput());
        m_status = doc.isObject() ? doc.object() : QJsonObject();
    }
    m_fingerprint = caseFingerprint();
    updateHeader();
    emit statusChanged(m_status);
}

/* Changes whenever a service commits: SQLite writes the WAL, then the file. */
QString MainWindow::caseFingerprint() const
{
    QString fp = m_caseDir;
    for (const char *name : {"/case.db", "/case.db-wal"}) {
        const QFileInfo fi(m_caseDir + QLatin1String(name));
        fp += QStringLiteral("|%1:%2").arg(fi.size())
                  .arg(fi.exists() ? fi.lastModified().toMSecsSinceEpoch() : 0);
    }
    return fp;
}

void MainWindow::pollCase()
{
    if (m_caseDir.isEmpty())
        return;
    updateServices();
    if (!m_busy && caseFingerprint() != m_fingerprint)
        loadStatus(m_caseDir);
}

/* A FIFO can be opened for writing only while somebody reads it. */
static bool hasReader(const QString &fifo)
{
    const int fd = ::open(QFile::encodeName(fifo).constData(),
                          O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return false;
    ::close(fd);
    return true;
}

static const char kCustodyFifo[] = "/runtime/custody.fifo";
static const char kEvidenceFifo[] = "/runtime/evidence.fifo";

void MainWindow::startService(const QString &name, const QStringList &args, const QString &log)
{
    auto *p = new QProcess(this);
    p->setObjectName(name);
    p->setStandardOutputFile(log, QIODevice::Append);
    p->setStandardErrorFile(log, QIODevice::Append);
    // Own process group: Ctrl+C in the terminal then reaches only the window,
    // which stops the services in order.
    p->setChildProcessModifier([] { ::setpgid(0, 0); });
    p->start(aletheiaBin(), args);
    m_children << p;
}

bool MainWindow::startServices()
{
    if (m_caseDir.isEmpty())
        return false;
    const QString custody = m_caseDir + QLatin1String(kCustodyFifo);
    const QString evidence = m_caseDir + QLatin1String(kEvidenceFifo);
    m_childrenDir = m_caseDir;
    if (!hasReader(custody))
        startService(QStringLiteral("custodyd"),
                     {QStringLiteral("daemon"), m_caseDir, QStringLiteral("--interval"), QStringLiteral("30")},
                     m_caseDir + QStringLiteral("/runtime/custodyd.log"));
    if (!hasReader(evidence))
        startService(QStringLiteral("aletheia-verify"),
                     {QStringLiteral("verify-service"), m_caseDir},
                     m_caseDir + QStringLiteral("/runtime/verify.log"));
    QElapsedTimer t;
    t.start();
    while (!(hasReader(custody) && hasReader(evidence)) && t.elapsed() < 3000)
        QThread::msleep(20);
    updateServices();
    return hasReader(custody) && hasReader(evidence);
}

void MainWindow::stopServices()
{
    // The verifier goes first: its last audit event still needs custodyd.
    for (int i = m_children.size() - 1; i >= 0; --i) {
        QProcess *p = m_children.at(i);
        if (p->state() != QProcess::NotRunning) {
            p->terminate();
            if (!p->waitForFinished(8000)) {
                fprintf(stderr, "aletheia-gui: %s did not stop in time\n", qPrintable(p->objectName()));
                p->kill();
                p->waitForFinished(1000);
            }
        }
        fprintf(stderr, "aletheia-gui: %s stopped (exit code %d)\n",
                qPrintable(p->objectName()), p->exitCode());
        p->deleteLater();
    }
    m_children.clear();
    m_childrenDir.clear();
    updateServices();
}

void MainWindow::updateServices()
{
    // Forget a service that ended by itself.
    for (int i = m_children.size() - 1; i >= 0; --i) {
        if (m_children.at(i)->state() == QProcess::NotRunning)
            m_children.takeAt(i)->deleteLater();
    }
    const bool custody = hasReader(m_caseDir + QLatin1String(kCustodyFifo));
    const bool evidence = hasReader(m_caseDir + QLatin1String(kEvidenceFifo));
    QString text = QStringLiteral("Services: custodyd %1, aletheia-verify %2")
                       .arg(custody ? QStringLiteral("running") : QStringLiteral("stopped"),
                            evidence ? QStringLiteral("running") : QStringLiteral("stopped"));
    if (m_children.isEmpty() && custody && evidence)
        text += QStringLiteral(" (started outside this window)");
    m_services->setText(m_children.isEmpty() ? QStringLiteral("Start services")
                                             : QStringLiteral("Stop services"));
    m_services->setEnabled(!m_caseDir.isEmpty() &&
                           (!m_children.isEmpty() || !custody || !evidence));
    emit servicesChanged(text);
}

/* Runs once, when the window closes or a signal arrives. */
void MainWindow::shutdown()
{
    m_poll->stop();
    if (m_proc->state() != QProcess::NotRunning) {
        // SIGTERM: an acquisition keeps its image as .partial before exiting.
        m_proc->disconnect(this);
        m_proc->terminate();
        if (!m_proc->waitForFinished(8000))
            m_proc->kill();
    }
    stopServices();
}

void MainWindow::updateHeader()
{
    if (!m_status.isEmpty() && m_status.value("case").isObject()) {
        const QJsonObject c = m_status.value("case").toObject();
        m_header->setText(QStringLiteral("%1 · %2").arg(c.value("case_id").toString(),
                                                        c.value("examiner").toString()));
    } else {
        m_header->setText(m_caseDir.isEmpty() ? QStringLiteral("No case selected")
                                              : QStringLiteral("No case data"));
    }
    const QJsonObject chain = m_status.value("chain").toObject();
    if (chain.isEmpty()) {
        m_badge->setText(QStringLiteral("chain —"));
    } else if (chain.value("valid").toBool()) {
        m_badge->setText(QStringLiteral("chain VALID · %1 entries")
                             .arg(chain.value("entries").toInt()));
    } else {
        m_badge->setText(QStringLiteral("chain BROKEN @ %1")
                             .arg(chain.value("broken_seq").toInt()));
    }
}

bool MainWindow::runAletheia(const QStringList &args, const QString &reloadDir)
{
    if (m_busy) {
        statusBar()->showMessage(QStringLiteral("Another ALETHEIA operation is still running"), 4000);
        return false;
    }
    // These commands hand work to the services, so have them listening.
    const QString cmd = args.value(0);
    if (cmd == QStringLiteral("acquire") || cmd == QStringLiteral("verify"))
        startServices();
    m_busy = true;
    m_procArgs = args;
    m_procReloadDir = reloadDir;
    m_out.clear();
    m_err.clear();
    emit commandStarted(args);
    statusBar()->showMessage(QStringLiteral("aletheia %1").arg(args.join(' ')));
    m_proc->start(aletheiaBin(), args);
    return true;
}

void MainWindow::onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    scanProcessOutput();
    m_busy = false;
    const QString out = m_out;
    const QString err = m_err;
    const int code = exitStatus == QProcess::NormalExit ? exitCode : 128 + exitCode;
    statusBar()->showMessage(QStringLiteral("aletheia finished with exit code %1").arg(code), 6000);
    emit commandFinished(m_procArgs, code, out, err);
    if (!m_procReloadDir.isEmpty()) {
        const QString dir = m_procReloadDir;
        m_procReloadDir.clear();
        loadStatus(dir);
        reloadCases();
        selectCase(dir);
    }
}

void MainWindow::onProcessError(QProcess::ProcessError error)
{
    if (error == QProcess::FailedToStart) {
        m_busy = false;
        const QString msg = QStringLiteral("Failed to start aletheia binary: %1").arg(aletheiaBin());
        emit commandFinished(m_procArgs, 127, QString(), msg);
        statusBar()->showMessage(msg, 8000);
        m_procReloadDir.clear();
    }
}

void MainWindow::scanProcessOutput()
{
    m_out += QString::fromLocal8Bit(m_proc->readAllStandardOutput());
    m_err += QString::fromLocal8Bit(m_proc->readAllStandardError());
}
