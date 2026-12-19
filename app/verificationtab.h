// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef ALETHEIA_VERIFICATIONTAB_H
#define ALETHEIA_VERIFICATIONTAB_H

#include <QJsonObject>
#include <QWidget>

class MainWindow;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

/* Member 1 panel: case overview, verification match/mismatch, event timeline
 * and report download. */
class VerificationTab : public QWidget
{
    Q_OBJECT
public:
    explicit VerificationTab(MainWindow *window, QWidget *parent = nullptr);

public slots:
    void setStatus(const QJsonObject &status);
    void setCaseDir(const QString &dir);

private slots:
    void verifySelected();
    void saveReportHtml();
    void saveReportJson();
    void onCommandFinished(const QStringList &args, int code,
                           const QString &out, const QString &err);

private:
    void saveReport(const QString &format);

    MainWindow *m_window = nullptr;
    QString m_caseDir;
    QLabel *m_overview = nullptr;
    QLabel *m_verdict = nullptr;
    QTableWidget *m_evidence = nullptr;
    QPushButton *m_verifyBtn = nullptr;
    QListWidget *m_timeline = nullptr;
    QPlainTextEdit *m_output = nullptr;
};

#endif // ALETHEIA_VERIFICATIONTAB_H
