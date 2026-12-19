// SPDX-License-Identifier: GPL-3.0-or-later
#include "acquisitiontab.h"

#include "mainwindow.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

static QString humanBytes(double n)
{
    const char *units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    int i = 0;
    while (n >= 1024.0 && i < 4) { n /= 1024.0; ++i; }
    return QString::number(n, 'f', i == 0 ? 0 : 1) + " " + units[i];
}

AcquisitionTab::AcquisitionTab(MainWindow *window, QWidget *parent)
    : QWidget(parent), m_window(window)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(14, 14, 14, 14);
    root->setSpacing(10);

    auto *formBox = new QGroupBox(QStringLiteral("Acquire evidence image"), this);
    auto *form = new QVBoxLayout(formBox);
    auto *row1 = new QHBoxLayout();
    m_source = new QLineEdit(formBox);
    m_source->setPlaceholderText(QStringLiteral("/dev/sdb or /path/to/source.raw"));
    auto *browse = new QPushButton(QStringLiteral("Browse…"), formBox);
    auto *protectWrap = new QPushButton(QStringLiteral("Check protection"), formBox);
    m_protectToggle = new QPushButton(QStringLiteral("Protection: unprotected"), formBox);
    m_protectToggle->setCheckable(true);
    m_protectLabel = new QLabel(QStringLiteral("protection: unknown"), formBox);
    row1->addWidget(new QLabel(QStringLiteral("Source:"), formBox));
    row1->addWidget(m_source, 1);
    row1->addWidget(browse);
    row1->addWidget(protectWrap);
    row1->addWidget(m_protectToggle);
    row1->addWidget(m_protectLabel);
    form->addLayout(row1);

    auto *row2 = new QHBoxLayout();
    m_id = new QLineEdit(formBox);
    m_id->setPlaceholderText(QStringLiteral("EV-001"));
    m_label = new QLineEdit(formBox);
    m_label->setPlaceholderText(QStringLiteral("Suspect laptop disk"));
    m_algo = new QComboBox(formBox);
    m_algo->addItem(QStringLiteral("B — ring buffer (2 threads)"), QStringLiteral("B"));
    m_algo->addItem(QStringLiteral("A — single-thread read→write"), QStringLiteral("A"));
    m_allowUnprotected = new QCheckBox(QStringLiteral("Allow unprotected (test only)"), formBox);
    m_startBtn = new QPushButton(QStringLiteral("Start acquisition"), formBox);
    m_startBtn->setObjectName("primary");
    row2->addWidget(new QLabel(QStringLiteral("Evidence ID:"), formBox));
    row2->addWidget(m_id);
    row2->addWidget(new QLabel(QStringLiteral("Label:"), formBox));
    row2->addWidget(m_label, 1);
    row2->addWidget(new QLabel(QStringLiteral("Algorithm:"), formBox));
    row2->addWidget(m_algo);
    row2->addWidget(m_allowUnprotected);
    row2->addWidget(m_startBtn);
    form->addLayout(row2);
    root->addWidget(formBox);

    auto *split = new QSplitter(Qt::Vertical, this);
    auto *infoBox = new QGroupBox(QStringLiteral("Source identity, destination and progress"), split);
    auto *infoLayout = new QVBoxLayout(infoBox);
    auto *idRow = new QHBoxLayout();
    m_evidenceSelect = new QComboBox(infoBox);
    m_evidenceSelect->setMinimumWidth(180);
    m_identity = new QLabel(QStringLiteral("identity: (none acquired yet)"), infoBox);
    m_identity->setWordWrap(true);
    m_identity->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_destination = new QLabel(QStringLiteral("destination: —"), infoBox);
    m_destination->setWordWrap(true);
    m_destination->setTextInteractionFlags(Qt::TextSelectableByMouse);
    idRow->addWidget(new QLabel(QStringLiteral("Evidence:"), infoBox));
    idRow->addWidget(m_evidenceSelect);
    idRow->addWidget(m_identity, 1);
    infoLayout->addLayout(idRow);
    infoLayout->addWidget(m_destination);
    auto *progRow = new QHBoxLayout();
    m_progress = new QProgressBar(infoBox);
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_progressStatus = new QLabel(QStringLiteral("idle"), infoBox);
    m_progressStatus->setMinimumWidth(240);
    m_progressBytes = new QLabel(QStringLiteral("0 B / 0 B"), infoBox);
    progRow->addWidget(m_progress, 1);
    progRow->addWidget(m_progressStatus);
    progRow->addWidget(m_progressBytes);
    infoLayout->addLayout(progRow);
    m_identity->setFont(QFont(QStringLiteral("Consolas"), 9));
    m_destination->setFont(QFont(QStringLiteral("Consolas"), 9));
    split->addWidget(infoBox);

    auto *histBox = new QGroupBox(QStringLiteral("Acquired evidence in this case"), split);
    auto *histLayout = new QVBoxLayout(histBox);
    m_history = new QTableWidget(0, 6, histBox);
    m_history->setHorizontalHeaderLabels({
        QStringLiteral("ID"), QStringLiteral("Label"), QStringLiteral("Bytes"),
        QStringLiteral("Status"), QStringLiteral("Protection"), QStringLiteral("Destination")});
    m_history->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_history->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_history->setAlternatingRowColors(true);
    m_history->horizontalHeader()->setStretchLastSection(true);
    histLayout->addWidget(m_history);
    split->addWidget(histBox);

    auto *outBox = new QGroupBox(QStringLiteral("Worker output (pipe P1 / CLI)"), split);
    auto *outLayout = new QVBoxLayout(outBox);
    m_output = new QPlainTextEdit(outBox);
    m_output->setReadOnly(true);
    m_output->setMaximumBlockCount(400);
    outLayout->addWidget(m_output);
    split->addWidget(outBox);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 2);
    split->setStretchFactor(2, 1);
    root->addWidget(split, 1);

    m_timer = new QTimer(this);
    m_timer->setInterval(250);

    connect(browse, &QPushButton::clicked, this, &AcquisitionTab::browseSource);
    connect(protectWrap, &QPushButton::clicked, this, [this]() { refreshSourceInfo(); });
    connect(m_protectToggle, &QPushButton::toggled, this, &AcquisitionTab::onProtectToggled);
    connect(m_startBtn, &QPushButton::clicked, this, &AcquisitionTab::startAcquisition);
    connect(m_source, &QLineEdit::editingFinished, this, [this]() { refreshSourceInfo(); });
    connect(m_evidenceSelect, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &AcquisitionTab::onEvidenceSelected);
    connect(m_timer, &QTimer::timeout, this, &AcquisitionTab::pollProgress);
    connect(m_window, &MainWindow::statusChanged, this, &AcquisitionTab::setStatus);
    connect(m_window, &MainWindow::caseDirChanged, this, &AcquisitionTab::setCaseDir);
    connect(m_window, &MainWindow::commandFinished, this, &AcquisitionTab::onFinished);
    setCaseDir(m_window->currentCaseDir());
    refreshSourceInfo();
}

void AcquisitionTab::setCaseDir(const QString &dir)
{
    m_caseDir = dir;
    refreshSourceInfo();
}

void AcquisitionTab::browseSource()
{
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Select source file or device"));
    if (path.isEmpty())
        return;
    m_source->setText(path);
    refreshSourceInfo();
}

void AcquisitionTab::refreshSourceInfo()
{
    const QString path = m_source->text().trimmed();
    if (path.isEmpty()) {
        m_protectLabel->setText(QStringLiteral("protection: unknown"));
        return;
    }
    const QFileInfo fi(path);
    if (!fi.exists()) {
        m_protectLabel->setText(QStringLiteral("protection: source not found"));
        return;
    }
    // For anything that is not a regular file (e.g. /dev/sdb), ask
    // protect_ctl for the live kernel flag state.
    if (!fi.isFile()) {
        QProcess p;
        p.start(m_window->aletheiaBin(), {QStringLiteral("protect"), path, QStringLiteral("status")});
        if (p.waitForFinished(3000)) {
            const QString out = QString::fromLocal8Bit(p.readAllStandardOutput());
            const QString state = out.contains(QStringLiteral("|protected|")) ? QStringLiteral("protected")
                                : out.contains(QStringLiteral("|unprotected|")) ? QStringLiteral("unprotected")
                                : out.contains(QStringLiteral("unsupported")) ? QStringLiteral("unsupported")
                                : QStringLiteral("unknown");
            showProtection(state);
            return;
        }
    } else {
        showProtection(QStringLiteral("regular-file"));
    }
}

void AcquisitionTab::showProtection(const QString &state)
{
    m_protectLabel->setText(QStringLiteral("protection: %1").arg(state));
    if (state == QStringLiteral("protected"))
        m_protectLabel->setStyleSheet(QStringLiteral("color:#067647; font-weight:700;"));
    else if (state == QStringLiteral("unprotected") || state == QStringLiteral("unsupported"))
        m_protectLabel->setStyleSheet(QStringLiteral("color:#b54708; font-weight:700;"));
    else
        m_protectLabel->setStyleSheet(QStringLiteral("color:#3a4d63;"));
    m_syncing = true;
    m_protectToggle->setChecked(state == QStringLiteral("protected"));
    m_protectToggle->setText(state == QStringLiteral("protected")
                                 ? QStringLiteral("Protected — click to unprotect")
                                 : QStringLiteral("Unprotected — click to protect"));
    m_syncing = false;
}

void AcquisitionTab::onProtectToggled(bool checked)
{
    if (m_syncing)
        return;
    const QString device = m_source->text().trimmed();
    if (device.isEmpty()) {
        m_output->appendPlainText(QStringLiteral("Enter a source device before changing protection."));
        showProtection(QStringLiteral("unknown"));
        return;
    }
    const QString action = checked ? QStringLiteral("on") : QStringLiteral("off");
    QStringList args = {QStringLiteral("protect")};
    if (!m_caseDir.isEmpty())
        args << QStringLiteral("--case") << m_caseDir;
    args << device << action;
    m_output->appendPlainText(QStringLiteral("$ aletheia %1").arg(args.join(' ')));
    m_window->runAletheia(args, m_caseDir);
}

static QString stateFromProgressFile(const QString &caseDir, QJsonObject *out)
{
    QFile f(caseDir + "/runtime/progress.json");
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject())
        return QString();
    if (out)
        *out = doc.object();
    return QStringLiteral("ok");
}

void AcquisitionTab::setStatus(const QJsonObject &status)
{
    if (status.isEmpty() || !status.value("case").isObject()) {
        m_haveStatus = false;
        m_history->setRowCount(0);
        m_evidenceSelect->clear();
        return;
    }
    m_haveStatus = true;
    const QJsonArray ev = status.value("evidence").toArray();
    const QString keep = m_evidenceSelect->currentData().toString();
    m_evidenceSelect->blockSignals(true);
    m_evidenceSelect->clear();
    m_history->setRowCount(ev.size());
    for (int i = 0; i < ev.size(); ++i) {
        const QJsonObject e = ev.at(i).toObject();
        const QString id = e.value("id").toString();
        m_evidenceSelect->addItem(QStringLiteral("%1 (%2)").arg(id, e.value("status").toString()), id);
        const QStringList cols = {
            id, e.value("label").toString(),
            QString::number(static_cast<qint64>(e.value("size").toDouble())),
            e.value("status").toString(), e.value("protection").toString(),
            e.value("dest").toString()};
        for (int col = 0; col < cols.size(); ++col) {
            auto *item = new QTableWidgetItem(cols.at(col));
            if (cols.at(3) == QStringLiteral("verified") || cols.at(3) == QStringLiteral("complete"))
                item->setForeground(QColor("#067647"));
            else if (cols.at(3) == QStringLiteral("partial"))
                item->setForeground(QColor("#b54708"));
            else if (cols.at(3) == QStringLiteral("mismatch") || cols.at(3) == QStringLiteral("failed"))
                item->setForeground(QColor("#b42318"));
            m_history->setItem(i, col, item);
        }
    }
    if (!keep.isEmpty()) {
        const int idx = m_evidenceSelect->findData(keep);
        if (idx >= 0)
            m_evidenceSelect->setCurrentIndex(idx);
    } else if (m_evidenceSelect->count() > 0) {
        m_evidenceSelect->setCurrentIndex(m_evidenceSelect->count() - 1);
    }
    m_evidenceSelect->blockSignals(false);
    onEvidenceSelected(m_evidenceSelect->currentIndex());

    const QJsonObject progress = status.value("progress").toObject();
    if (!m_acquiring && !progress.isEmpty()) {
        const int pct = static_cast<int>(progress.value("percent").toDouble());
        m_progress->setValue(qBound(0, pct, 100));
        const QString st = progress.value("status").toString(QStringLiteral("idle"));
        m_progressStatus->setText(QStringLiteral("%1 · %2%")
                                      .arg(st).arg(pct));
        const double b = progress.value("bytes").toDouble();
        const double t = progress.value("total").toDouble();
        m_progressBytes->setText(QStringLiteral("%1 / %2").arg(humanBytes(b), humanBytes(t)));
        if (st == QStringLiteral("complete") || st == QStringLiteral("verified"))
            m_progressStatus->setStyleSheet(QStringLiteral("color:#067647; font-weight:700;"));
        else if (st == QStringLiteral("partial") || st == QStringLiteral("failed"))
            m_progressStatus->setStyleSheet(QStringLiteral("color:#b54708; font-weight:700;"));
        else
            m_progressStatus->setStyleSheet(QString());
    }
}

void AcquisitionTab::onEvidenceSelected(int index)
{
    (void)index;
    const QString id = m_evidenceSelect->currentData().toString();
    if (id.isEmpty() || !m_haveStatus) {
        m_identity->setText(QStringLiteral("identity: (none acquired yet)"));
        m_destination->setText(QStringLiteral("destination: —"));
        return;
    }
    const QJsonArray ev = m_window->status().value("evidence").toArray();
    for (const QJsonValue &v : ev) {
        const QJsonObject e = v.toObject();
        if (e.value("id").toString() == id) {
            m_identity->setText(QStringLiteral("identity: %1").arg(e.value("source_identity").toString()));
            m_destination->setText(QStringLiteral("destination: %1 · %2 bytes · protection %3")
                .arg(e.value("dest").toString())
                .arg(static_cast<qint64>(e.value("size").toDouble()))
                .arg(e.value("protection").toString()));
            return;
        }
    }
}

void AcquisitionTab::startAcquisition()
{
    if (m_caseDir.isEmpty()) {
        m_output->appendPlainText(QStringLiteral("No case selected. Initialize one with aletheia init."));
        return;
    }
    const QString source = m_source->text().trimmed();
    const QString id = m_id->text().trimmed();
    if (source.isEmpty() || id.isEmpty()) {
        m_output->appendPlainText(QStringLiteral("Source and evidence ID are required."));
        return;
    }
    QStringList args = {QStringLiteral("acquire"), m_caseDir, source, QStringLiteral("--id"), id};
    if (!m_label->text().trimmed().isEmpty())
        args << QStringLiteral("--label") << m_label->text().trimmed();
    args << QStringLiteral("--algo") << m_algo->currentData().toString();
    if (m_allowUnprotected->isChecked())
        args << QStringLiteral("--allow-unprotected");
    m_output->appendPlainText(QStringLiteral("$ aletheia %1").arg(args.join(' ')));
    m_acquiring = true;
    m_startBtn->setEnabled(false);
    m_progress->setValue(0);
    m_progressStatus->setText(QStringLiteral("running · starting"));
    m_progressBytes->setText(QStringLiteral("0 B / 0 B"));
    if (m_window->runAletheia(args, m_caseDir))
        m_timer->start();
    else
        m_acquiring = false;
}

void AcquisitionTab::pollProgress()
{
    QJsonObject p;
    QString caseDir = m_caseDir;
    if (m_window->status().value("case").isObject())
        caseDir = m_window->status().value("case").toObject().value("root").toString(m_caseDir);
    if (stateFromProgressFile(caseDir, &p).isEmpty())
        return;
    const int pct = static_cast<int>(p.value("percent").toDouble());
    m_progress->setValue(qBound(0, pct, 100));
    const QString st = p.value("status").toString(QStringLiteral("idle"));
    const QString eid = p.value("evidence_id").toString();
    m_progressStatus->setText(QStringLiteral("%1%2 · %3%")
                                  .arg(st, eid.isEmpty() ? QString() : QStringLiteral(" " ) + eid)
                                  .arg(pct));
    const double b = p.value("bytes").toDouble();
    const double t = p.value("total").toDouble();
    m_progressBytes->setText(QStringLiteral("%1 / %2").arg(humanBytes(b), humanBytes(t)));
    if (st == QStringLiteral("partial") || st == QStringLiteral("failed"))
        m_progressStatus->setStyleSheet(QStringLiteral("color:#b54708; font-weight:700;"));
}

void AcquisitionTab::stopPolling()
{
    m_timer->stop();
}

void AcquisitionTab::onFinished(const QStringList &args, int code,
                                const QString &out, const QString &err)
{
    const QString cmd = args.value(0);
    if (cmd == QStringLiteral("protect")) {
        m_output->appendPlainText(QStringLiteral("exit code %1").arg(code));
        if (!out.trimmed().isEmpty())
            m_output->appendPlainText(out.trimmed());
        if (!err.trimmed().isEmpty())
            m_output->appendPlainText(err.trimmed());
        if (out.contains(QStringLiteral("|protected|")))
            showProtection(QStringLiteral("protected"));
        else if (out.contains(QStringLiteral("|unprotected|")))
            showProtection(QStringLiteral("unprotected"));
        else if (out.contains(QStringLiteral("unsupported")))
            showProtection(QStringLiteral("unsupported"));
        else
            refreshSourceInfo();
        return;
    }
    if (cmd != QStringLiteral("acquire"))
        return;
    stopPolling();
    m_acquiring = false;
    m_startBtn->setEnabled(true);
    m_output->appendPlainText(QStringLiteral("exit code %1").arg(code));
    if (!out.trimmed().isEmpty())
        m_output->appendPlainText(out.trimmed());
    if (!err.trimmed().isEmpty())
        m_output->appendPlainText(err.trimmed());

    QString finalState = QStringLiteral("failed");
    if (out.contains(QStringLiteral("ACQUIRE-PARTIAL|")))
        finalState = QStringLiteral("partial");
    else if (code == 0 && out.contains(QStringLiteral("ACQUIRED|")))
        finalState = QStringLiteral("complete");
    else if (code == 2)
        finalState = QStringLiteral("partial");
    QString caseDir = m_caseDir;
    if (m_window->status().value("case").isObject())
        caseDir = m_window->status().value("case").toObject().value("root").toString(m_caseDir);
    QJsonObject p;
    if (!stateFromProgressFile(caseDir, &p).isEmpty()) {
        const int pct = static_cast<int>(p.value("percent").toDouble());
        m_progress->setValue(qBound(0, pct, 100));
        m_progressBytes->setText(QStringLiteral("%1 / %2")
            .arg(humanBytes(p.value("bytes").toDouble()), humanBytes(p.value("total").toDouble())));
    }
    m_progressStatus->setText(finalState + QStringLiteral(" (exit %1)").arg(code));
    m_progressStatus->setStyleSheet(finalState == QStringLiteral("complete")
                                        ? QStringLiteral("color:#067647; font-weight:700;")
                                        : QStringLiteral("color:#b54708; font-weight:700;"));
    // Select the evidence that just finished so identity/destination refresh.
    if (m_evidenceSelect->count() > 0) {
        const int idx = m_evidenceSelect->findData(m_id->text().trimmed());
        if (idx >= 0) {
            m_evidenceSelect->blockSignals(true);
            m_evidenceSelect->setCurrentIndex(idx);
            m_evidenceSelect->blockSignals(false);
            onEvidenceSelected(idx);
        }
    }
}
