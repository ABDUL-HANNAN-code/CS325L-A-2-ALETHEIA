// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef ALETHEIA_MAINWINDOW_H
#define ALETHEIA_MAINWINDOW_H

#include <QJsonObject>
#include <QMainWindow>
#include <QProcess>
#include <QStringList>

class QComboBox;
class QLabel;
class QPushButton;
class QTabWidget;
class QTimer;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(const QString &casesRoot, const QString &initialCase = QString(),
                        QWidget *parent = nullptr);

    QString aletheiaBin() const;
    QString casesRoot() const { return m_casesRoot; }
    QString currentCaseDir() const { return m_caseDir; }
    QJsonObject status() const { return m_status; }
    QStringList caseDirs() const { return m_caseDirs; }
    bool isBusy() const;

    bool runAletheia(const QStringList &args, const QString &reloadDir = QString());
    void selectCase(const QString &dir);

    /* Start custodyd and aletheia-verify for the open case, unless they
     * already listen. Returns true when both are listening. */
    bool startServices();
    void stopServices();
    void shutdown();

signals:
    void statusChanged(const QJsonObject &status);
    void casesChanged(const QStringList &dirs);
    void caseDirChanged(const QString &dir);
    void servicesChanged(const QString &text);
    void commandStarted(const QStringList &args);
    void commandFinished(const QStringList &args, int exitCode,
                         const QString &out, const QString &err);

private slots:
    void onComboChanged(int index);
    void onRefreshClicked();
    void onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void onProcessError(QProcess::ProcessError error);

private:
    void reloadCases();
    void loadStatus(const QString &dir);
    void scanProcessOutput();
    void updateHeader();
    void startService(const QString &name, const QStringList &args, const QString &log);
    void updateServices();
    void pollCase();
    QString caseFingerprint() const;

    QString m_casesRoot;
    QString m_caseDir;
    QStringList m_caseDirs;
    QJsonObject m_status;
    QComboBox *m_combo = nullptr;
    QLabel *m_header = nullptr;
    QLabel *m_badge = nullptr;
    QTabWidget *m_tabs = nullptr;
    QProcess *m_proc = nullptr;
    QPushButton *m_services = nullptr;
    QTimer *m_poll = nullptr;
    QList<QProcess *> m_children;   // services this window started
    QString m_childrenDir;          // the case they serve
    QString m_fingerprint;
    QStringList m_procArgs;
    QString m_procReloadDir;
    QString m_out;
    QString m_err;
    bool m_busy = false;
};

#endif // ALETHEIA_MAINWINDOW_H
