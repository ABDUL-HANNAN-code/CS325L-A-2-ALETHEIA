// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef ALETHEIA_ACQUISITIONTAB_H
#define ALETHEIA_ACQUISITIONTAB_H

#include <QJsonObject>
#include <QWidget>

class MainWindow;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QTableWidget;
class QTimer;

/* Member 3 panel: source identity/destination, progress bar and bytes
 * copied, complete/failed/partial status, Protect/Unprotect toggle. */
class AcquisitionTab : public QWidget
{
    Q_OBJECT
public:
    explicit AcquisitionTab(MainWindow *window, QWidget *parent = nullptr);

public slots:
    void setStatus(const QJsonObject &status);
    void setCaseDir(const QString &dir);

private slots:
    void browseSource();
    void startAcquisition();
    void onFinished(const QStringList &args, int code,
                    const QString &out, const QString &err);
    void pollProgress();
    void onProtectToggled(bool checked);
    void onEvidenceSelected(int index);

private:
    void refreshSourceInfo();
    void showProtection(const QString &state);
    void stopPolling();

    MainWindow *m_window = nullptr;
    QString m_caseDir;
    QLineEdit *m_source = nullptr;
    QLineEdit *m_id = nullptr;
    QLineEdit *m_label = nullptr;
    QComboBox *m_algo = nullptr;
    QCheckBox *m_allowUnprotected = nullptr;
    QPushButton *m_startBtn = nullptr;
    QPushButton *m_protectToggle = nullptr;
    QLabel *m_protectLabel = nullptr;
    QLabel *m_identity = nullptr;
    QLabel *m_destination = nullptr;
    QProgressBar *m_progress = nullptr;
    QLabel *m_progressStatus = nullptr;
    QLabel *m_progressBytes = nullptr;
    QComboBox *m_evidenceSelect = nullptr;
    QTableWidget *m_history = nullptr;
    QPlainTextEdit *m_output = nullptr;
    QTimer *m_timer = nullptr;
    bool m_acquiring = false;
    bool m_syncing = false;
    bool m_haveStatus = false;
};

#endif // ALETHEIA_ACQUISITIONTAB_H
