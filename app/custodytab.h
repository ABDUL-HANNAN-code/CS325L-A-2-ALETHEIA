// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef ALETHEIA_CUSTODYTAB_H
#define ALETHEIA_CUSTODYTAB_H

#include <QJsonObject>
#include <QWidget>

class MainWindow;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QTableWidget;

/* Member 2 panel: case list, custody history, chain valid/broken, last
 * checkpoint time/result, and evidence protection controls. */
class CustodyTab : public QWidget
{
    Q_OBJECT
public:
    explicit CustodyTab(MainWindow *window, QWidget *parent = nullptr);

public slots:
    void setStatus(const QJsonObject &status);
    void setCases(const QStringList &dirs);
    void setCaseDir(const QString &dir);

private slots:
    void onCaseClicked();
    void checkChain();
    void startDaemon();
    void protectStatus();
    void protectOn();
    void protectOff();
    void onCommandFinished(const QStringList &args, int code,
                           const QString &out, const QString &err);

private:
    void runProtect(const QString &action);

    MainWindow *m_window = nullptr;
    QString m_caseDir;
    QListWidget *m_cases = nullptr;
    QLabel *m_chainState = nullptr;
    QLabel *m_checkpoint = nullptr;
    QLabel *m_servicesLabel = nullptr;
    QTableWidget *m_custody = nullptr;
    QTableWidget *m_checkpoints = nullptr;
    QTableWidget *m_protection = nullptr;
    QLineEdit *m_device = nullptr;
    QPlainTextEdit *m_output = nullptr;
};

#endif // ALETHEIA_CUSTODYTAB_H
