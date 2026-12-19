// SPDX-License-Identifier: GPL-3.0-or-later
#include "verificationtab.h"

#include "mainwindow.h"

#include <QAbstractItemView>
#include <QColor>
#include <QDateTime>
#include <QFileDialog>
#include <QFont>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>

VerificationTab::VerificationTab(MainWindow *window, QWidget *parent)
    : QWidget(parent), m_window(window)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(14, 14, 14, 14);
    root->setSpacing(10);

    auto *overviewBox = new QGroupBox(QStringLiteral("Case overview"), this);
    auto *ov = new QVBoxLayout(overviewBox);
    m_overview = new QLabel(QStringLiteral("No case loaded."), overviewBox);
    m_overview->setWordWrap(true);
    m_overview->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_verdict = new QLabel(QStringLiteral("Verification: no evidence yet."), overviewBox);
    m_verdict->setStyleSheet(QStringLiteral("font-weight:700; color:#0f5f58;"));
    ov->addWidget(m_overview);
    ov->addWidget(m_verdict);
    root->addWidget(overviewBox);

    auto *split = new QSplitter(Qt::Vertical, this);

    auto *evBox = new QGroupBox(QStringLiteral("Evidence — verification match / mismatch"), split);
    auto *evLayout = new QVBoxLayout(evBox);
    m_evidence = new QTableWidget(0, 8, evBox);
    m_evidence->setHorizontalHeaderLabels({
        QStringLiteral("ID"), QStringLiteral("Label"), QStringLiteral("Size"),
        QStringLiteral("Status"), QStringLiteral("Expected SHA-256 (acquired)"),
        QStringLiteral("Actual SHA-256 (verified)"), QStringLiteral("Match"),
        QStringLiteral("BLAKE2b-256")});
    m_evidence->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_evidence->horizontalHeader()->setStretchLastSection(true);
    m_evidence->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_evidence->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_evidence->setSelectionMode(QAbstractItemView::SingleSelection);
    m_evidence->setAlternatingRowColors(true);
    evLayout->addWidget(m_evidence);
    auto *btns = new QHBoxLayout();
    m_verifyBtn = new QPushButton(QStringLiteral("Verify selected evidence"), evBox);
    m_verifyBtn->setObjectName("primary");
    auto *htmlBtn = new QPushButton(QStringLiteral("Download HTML report…"), evBox);
    auto *jsonBtn = new QPushButton(QStringLiteral("Download JSON report…"), evBox);
    btns->addWidget(m_verifyBtn);
    btns->addStretch(1);
    btns->addWidget(htmlBtn);
    btns->addWidget(jsonBtn);
    evLayout->addLayout(btns);
    split->addWidget(evBox);

    auto *bottom = new QWidget(split);
    auto *bottomLayout = new QHBoxLayout(bottom);
    bottomLayout->setContentsMargins(0, 0, 0, 0);
    auto *tlBox = new QGroupBox(QStringLiteral("Event timeline"), bottom);
    auto *tlLayout = new QVBoxLayout(tlBox);
    m_timeline = new QListWidget(tlBox);
    m_timeline->setWordWrap(true);
    tlLayout->addWidget(m_timeline);
    auto *outBox = new QGroupBox(QStringLiteral("Command output"), bottom);
    auto *outLayout = new QVBoxLayout(outBox);
    m_output = new QPlainTextEdit(outBox);
    m_output->setReadOnly(true);
    m_output->setMaximumBlockCount(400);
    outLayout->addWidget(m_output);
    bottomLayout->addWidget(tlBox, 3);
    bottomLayout->addWidget(outBox, 2);
    split->addWidget(bottom);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    root->addWidget(split, 1);

    connect(m_verifyBtn, &QPushButton::clicked, this, &VerificationTab::verifySelected);
    connect(htmlBtn, &QPushButton::clicked, this, &VerificationTab::saveReportHtml);
    connect(jsonBtn, &QPushButton::clicked, this, &VerificationTab::saveReportJson);
    connect(m_window, &MainWindow::statusChanged, this, &VerificationTab::setStatus);
    connect(m_window, &MainWindow::caseDirChanged, this, &VerificationTab::setCaseDir);
    connect(m_window, &MainWindow::commandFinished, this, &VerificationTab::onCommandFinished);
    setCaseDir(m_window->currentCaseDir());
}

void VerificationTab::setCaseDir(const QString &dir)
{
    m_caseDir = dir;
}

static QString prettyBytes(qint64 n)
{
    const char *units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    double v = static_cast<double>(n);
    int i = 0;
    while (v >= 1024.0 && i < 4) { v /= 1024.0; ++i; }
    return QString::number(v, 'f', i == 0 ? 0 : 1) + " " + units[i];
}

void VerificationTab::setStatus(const QJsonObject &status)
{
    if (status.isEmpty() || !status.value("case").isObject()) {
        m_overview->setText(QStringLiteral("No case loaded. Create a case with:\n"
                                           "aletheia init <case-dir> --case-id ID --examiner NAME"));
        m_evidence->setRowCount(0);
        m_timeline->clear();
        m_evidence->setRowCount(0);
        return;
    }
    const QJsonObject c = status.value("case").toObject();
    const QJsonObject chain = status.value("chain").toObject();
    const QJsonObject summary = status.value("summary").toObject();
    m_overview->setText(QStringLiteral(
        "Case %1 · Examiner: %2 · Created: %3\nChain algorithm: %4 (%5) · Root: %6")
        .arg(c.value("case_id").toString(), c.value("examiner").toString(),
             c.value("created_at").toString(), c.value("chain_algo").toString(),
             c.value("chain_algo").toString() == "B" ? "BLAKE2b-256" : "SHA-256",
             c.value("root").toString()));

    const QJsonArray ev = status.value("evidence").toArray();
    int verified = 0, mismatch = 0, complete = 0;
    m_evidence->setRowCount(ev.size());
    for (int i = 0; i < ev.size(); ++i) {
        const QJsonObject e = ev.at(i).toObject();
        const QString id = e.value("id").toString();
        const QString status = e.value("status").toString();
        const QString expected = e.value("sha256").toString();
        const QString actual = e.value("verified_sha256").toString();
        if (status == QStringLiteral("verified")) verified++;
        if (status == QStringLiteral("mismatch")) mismatch++;
        if (status == QStringLiteral("complete")) complete++;
        const QString match = actual.isEmpty() ? QStringLiteral("—")
                              : (actual == expected ? QStringLiteral("MATCH")
                                                    : QStringLiteral("MISMATCH"));
        const QStringList cols = {
            id, e.value("label").toString(),
            prettyBytes(static_cast<qint64>(e.value("size").toDouble())),
            status, expected, actual.isEmpty() ? QStringLiteral("—") : actual,
            match, e.value("blake2b").toString()};
        for (int col = 0; col < cols.size(); ++col) {
            auto *item = new QTableWidgetItem(cols.at(col));
            if (col == 4 || col == 5 || col == 7) {
                item->setToolTip(cols.at(col));
                item->setText(cols.at(col).left(24) + (cols.at(col).size() > 24 ? QStringLiteral("…") : QString()));
                item->setFont(QFont(QStringLiteral("Consolas"), 9));
            }
            if (col == 6) {
                if (match == QStringLiteral("MATCH"))
                    item->setForeground(QColor("#067647"));
                else if (match == QStringLiteral("MISMATCH")) {
                    item->setForeground(QColor("#b42318"));
                    item->setFont(QFont(QString(), -1, QFont::Bold));
                }
            }
            if (status == QStringLiteral("mismatch"))
                item->setBackground(QColor("#fdecec"));
            m_evidence->setItem(i, col, item);
        }
    }
    m_evidence->resizeColumnsToContents();

    const QString chainText = chain.value("valid").toBool()
        ? QStringLiteral("chain VALID (%1 entries, algo %2)")
              .arg(chain.value("entries").toInt()).arg(chain.value("algo").toString())
        : QStringLiteral("chain BROKEN at seq %1").arg(chain.value("broken_seq").toInt());
    QString verdict = QStringLiteral("Verification summary: %1 evidence · %2 complete · %3 verified · %4 mismatch · %5")
                          .arg(ev.size()).arg(complete).arg(verified).arg(mismatch).arg(chainText);
    if (summary.contains("verified"))
        verdict += QStringLiteral(" (report summary agrees)");
    m_verdict->setText(verdict);
    m_verdict->setStyleSheet(mismatch > 0 || !chain.value("valid").toBool()
                                 ? QStringLiteral("font-weight:700; color:#b42318;")
                                 : QStringLiteral("font-weight:700; color:#0f5f58;"));

    m_timeline->clear();
    const QJsonArray custody = status.value("custody").toArray();
    for (int i = custody.size() - 1; i >= 0; --i) {
        const QJsonObject e = custody.at(i).toObject();
        const QString event = e.value("event").toString();
        const QString line = QStringLiteral("%1  ·  %2  ·  %3  ·  %4\n%5  [%6]")
            .arg(e.value("ts").toString(), e.value("actor").toString(), event,
                 e.value("subject").toString(), e.value("detail").toString(),
                 e.value("hash").toString().left(16));
        auto *item = new QListWidgetItem(line, m_timeline);
        if (event.contains("MISMATCH") || event.contains("FAILED") || event.contains("BROKEN"))
            item->setForeground(QColor("#b42318"));
        else if (event.contains("PARTIAL"))
            item->setForeground(QColor("#b54708"));
        else if (event.contains("ACQUIRED") || event.contains("VERIFIED") || event.contains("PROTECTED"))
            item->setForeground(QColor("#067647"));
    }
}

void VerificationTab::verifySelected()
{
    const int row = m_evidence->currentRow();
    if (row < 0 || row >= m_evidence->rowCount()) {
        m_output->appendPlainText(QStringLiteral("Select an evidence row first."));
        return;
    }
    if (m_caseDir.isEmpty()) {
        m_output->appendPlainText(QStringLiteral("No case directory selected."));
        return;
    }
    const QString id = m_evidence->item(row, 0)->text();
    m_output->appendPlainText(QStringLiteral("$ aletheia verify %1 %2").arg(m_caseDir, id));
    m_window->runAletheia({QStringLiteral("verify"), m_caseDir, id}, m_caseDir);
}

void VerificationTab::saveReportHtml() { saveReport(QStringLiteral("html")); }
void VerificationTab::saveReportJson() { saveReport(QStringLiteral("json")); }

void VerificationTab::saveReport(const QString &format)
{
    if (m_caseDir.isEmpty()) {
        m_output->appendPlainText(QStringLiteral("No case directory selected."));
        return;
    }
    QString caseId = QStringLiteral("case");
    if (m_window->status().value("case").isObject())
        caseId = m_window->status().value("case").toObject().value("case_id").toString(caseId);
    const QString ext = format == QStringLiteral("json") ? QStringLiteral("json") : QStringLiteral("html");
    const QString suggested = QStringLiteral("aletheia-%1-report.%2").arg(caseId, ext);
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save ALETHEIA %1 report").arg(ext.toUpper()), suggested,
        ext == QStringLiteral("json") ? QStringLiteral("JSON files (*.json)") : QStringLiteral("HTML files (*.html)"));
    if (path.isEmpty())
        return;
    m_output->appendPlainText(QStringLiteral("$ aletheia report %1 --format %2 --out %3").arg(m_caseDir, format, path));
    m_window->runAletheia({QStringLiteral("report"), m_caseDir, QStringLiteral("--format"), format,
                          QStringLiteral("--out"), path});
}

void VerificationTab::onCommandFinished(const QStringList &args, int code,
                                        const QString &out, const QString &err)
{
    if (args.value(0) != QStringLiteral("verify") && args.value(0) != QStringLiteral("report"))
        return;
    m_output->appendPlainText(QStringLiteral("exit code %1").arg(code));
    if (!out.trimmed().isEmpty())
        m_output->appendPlainText(out.trimmed());
    if (!err.trimmed().isEmpty())
        m_output->appendPlainText(err.trimmed());
}
