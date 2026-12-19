// SPDX-License-Identifier: GPL-3.0-or-later
#include "custodytab.h"

#include "mainwindow.h"

#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>

CustodyTab::CustodyTab(MainWindow *window, QWidget *parent)
    : QWidget(parent), m_window(window)
{
    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(14, 14, 14, 14);
    root->setSpacing(10);

    // Left: case list
    auto *leftBox = new QGroupBox(QStringLiteral("Cases"), this);
    auto *leftLayout = new QVBoxLayout(leftBox);
    m_cases = new QListWidget(leftBox);
    m_cases->setMaximumWidth(260);
    leftLayout->addWidget(m_cases);
    auto *leftWrap = new QWidget(this);
    auto *leftWrapLayout = new QVBoxLayout(leftWrap);
    leftWrapLayout->setContentsMargins(0, 0, 0, 0);
    leftWrapLayout->addWidget(leftBox);
    leftWrap->setMaximumWidth(250);
    root->addWidget(leftWrap);

    auto *right = new QVBoxLayout();
    right->setSpacing(10);

    auto *sumBox = new QGroupBox(QStringLiteral("Chain of custody status"), this);
    auto *sumLayout = new QVBoxLayout(sumBox);
    m_chainState = new QLabel(QStringLiteral("No custody chain loaded."), sumBox);
    m_chainState->setWordWrap(true);
    m_chainState->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_checkpoint = new QLabel(QStringLiteral("No checkpoint recorded."), sumBox);
    m_checkpoint->setWordWrap(true);
    m_servicesLabel = new QLabel(QStringLiteral("Services: unknown"), sumBox);
    auto *btnRow = new QHBoxLayout();
    auto *checkBtn = new QPushButton(QStringLiteral("Re-check chain (chain_check)"), sumBox);
    checkBtn->setObjectName("primary");
    auto *daemonBtn = new QPushButton(QStringLiteral("Start services"), sumBox);
    btnRow->addWidget(checkBtn);
    btnRow->addWidget(daemonBtn);
    btnRow->addStretch(1);
    sumLayout->addWidget(m_chainState);
    sumLayout->addWidget(m_checkpoint);
    sumLayout->addWidget(m_servicesLabel);
    sumLayout->addLayout(btnRow);
    right->addWidget(sumBox);

    auto *split = new QSplitter(Qt::Vertical, this);
    auto *histBox = new QGroupBox(QStringLiteral("Custody history"), split);
    auto *histLayout = new QVBoxLayout(histBox);
    m_custody = new QTableWidget(0, 8, histBox);
    m_custody->setHorizontalHeaderLabels({
        QStringLiteral("Seq"), QStringLiteral("Time"), QStringLiteral("Actor"),
        QStringLiteral("Event"), QStringLiteral("Subject"), QStringLiteral("Detail"),
        QStringLiteral("Prev hash"), QStringLiteral("Hash")});
    m_custody->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_custody->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_custody->setAlternatingRowColors(true);
    m_custody->horizontalHeader()->setStretchLastSection(true);
    histLayout->addWidget(m_custody);
    split->addWidget(histBox);

    auto *mid = new QWidget(split);
    auto *midLayout = new QHBoxLayout(mid);
    midLayout->setContentsMargins(0, 0, 0, 0);
    auto *cpBox = new QGroupBox(QStringLiteral("Checkpoints"), mid);
    auto *cpLayout = new QVBoxLayout(cpBox);
    m_checkpoints = new QTableWidget(0, 5, cpBox);
    m_checkpoints->setHorizontalHeaderLabels({
        QStringLiteral("#"), QStringLiteral("Time"), QStringLiteral("Entries"),
        QStringLiteral("Result"), QStringLiteral("Chain hash")});
    m_checkpoints->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_checkpoints->horizontalHeader()->setStretchLastSection(true);
    m_checkpoints->setMaximumHeight(150);
    cpLayout->addWidget(m_checkpoints);

    auto *protBox = new QGroupBox(QStringLiteral("Evidence protection (kernel block flag)"), mid);
    auto *protLayout = new QVBoxLayout(protBox);
    auto *devRow = new QHBoxLayout();
    m_device = new QLineEdit(protBox);
    m_device->setPlaceholderText(QStringLiteral("/dev/sdb"));
    auto *stBtn = new QPushButton(QStringLiteral("Status"), protBox);
    auto *onBtn = new QPushButton(QStringLiteral("Protect"), protBox);
    auto *offBtn = new QPushButton(QStringLiteral("Unprotect"), protBox);
    devRow->addWidget(m_device);
    devRow->addWidget(stBtn);
    devRow->addWidget(onBtn);
    devRow->addWidget(offBtn);
    protLayout->addLayout(devRow);
    m_protection = new QTableWidget(0, 3, protBox);
    m_protection->setHorizontalHeaderLabels({
        QStringLiteral("Device"), QStringLiteral("State"), QStringLiteral("Updated")});
    m_protection->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_protection->horizontalHeader()->setStretchLastSection(true);
    m_protection->setMaximumHeight(110);
    protLayout->addWidget(m_protection);
    midLayout->addWidget(cpBox, 1);
    midLayout->addWidget(protBox, 1);
    split->addWidget(mid);

    auto *outBox = new QGroupBox(QStringLiteral("Command output"), split);
    auto *outLayout = new QVBoxLayout(outBox);
    m_output = new QPlainTextEdit(outBox);
    m_output->setReadOnly(true);
    m_output->setMaximumBlockCount(300);
    outLayout->addWidget(m_output);
    split->addWidget(outBox);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 1);
    split->setStretchFactor(2, 1);
    right->addWidget(split, 1);

    root->addLayout(right, 1);

    connect(m_cases, &QListWidget::itemClicked, this, &CustodyTab::onCaseClicked);
    connect(checkBtn, &QPushButton::clicked, this, &CustodyTab::checkChain);
    connect(daemonBtn, &QPushButton::clicked, this, &CustodyTab::startDaemon);
    connect(stBtn, &QPushButton::clicked, this, &CustodyTab::protectStatus);
    connect(onBtn, &QPushButton::clicked, this, &CustodyTab::protectOn);
    connect(offBtn, &QPushButton::clicked, this, &CustodyTab::protectOff);
    connect(m_window, &MainWindow::statusChanged, this, &CustodyTab::setStatus);
    connect(m_window, &MainWindow::casesChanged, this, &CustodyTab::setCases);
    connect(m_window, &MainWindow::caseDirChanged, this, &CustodyTab::setCaseDir);
    connect(m_window, &MainWindow::servicesChanged, m_servicesLabel, &QLabel::setText);
    connect(m_window, &MainWindow::commandFinished, this, &CustodyTab::onCommandFinished);
    setCases(m_window->caseDirs());
    setCaseDir(m_window->currentCaseDir());
}

void CustodyTab::setCases(const QStringList &dirs)
{
    m_cases->clear();
    for (const QString &d : dirs) {
        auto *item = new QListWidgetItem(QFileInfo(d).fileName(), m_cases);
        item->setData(Qt::UserRole, d);
    }
    setCaseDir(m_window->currentCaseDir());
}

void CustodyTab::setCaseDir(const QString &dir)
{
    m_caseDir = dir;
    for (int i = 0; i < m_cases->count(); ++i) {
        auto *item = m_cases->item(i);
        if (item->data(Qt::UserRole).toString() == dir) {
            m_cases->setCurrentItem(item);
            break;
        }
    }
}

void CustodyTab::onCaseClicked()
{
    if (auto *item = m_cases->currentItem())
        m_window->selectCase(item->data(Qt::UserRole).toString());
}

void CustodyTab::setStatus(const QJsonObject &status)
{
    if (status.isEmpty() || !status.value("case").isObject()) {
        m_chainState->setText(QStringLiteral("No custody chain loaded."));
        m_checkpoint->setText(QStringLiteral("No checkpoint recorded."));
        m_custody->setRowCount(0);
        m_checkpoints->setRowCount(0);
        m_protection->setRowCount(0);
        return;
    }
    const QJsonObject chain = status.value("chain").toObject();
    const bool valid = chain.value("valid").toBool();
    if (valid) {
        m_chainState->setText(QStringLiteral(
            "Chain VALID · algorithm %1 (%2) · %3 entries\nTail hash: %4")
            .arg(chain.value("algo").toString())
            .arg(chain.value("algo").toString() == "B" ? "BLAKE2b-256" : "SHA-256")
            .arg(chain.value("entries").toInt())
            .arg(chain.value("tail").toString()));
        m_chainState->setStyleSheet(QStringLiteral("color:#067647; font-weight:700;"));
    } else {
        m_chainState->setText(QStringLiteral(
            "Chain BROKEN at seq %1 · algorithm %2\nExpected: %3\nFound: %4")
            .arg(chain.value("broken_seq").toInt())
            .arg(chain.value("algo").toString())
            .arg(chain.value("expected").toString())
            .arg(chain.value("found").toString()));
        m_chainState->setStyleSheet(QStringLiteral("color:#b42318; font-weight:700;"));
    }

    const QJsonArray cps = status.value("checkpoints").toArray();
    if (cps.isEmpty()) {
        m_checkpoint->setText(QStringLiteral("Last checkpoint: none recorded."));
    } else {
        const QJsonObject cp = cps.last().toObject();
        m_checkpoint->setText(QStringLiteral("Last checkpoint: %1 · result: %2 · %3 entries · hash %4")
            .arg(cp.value("ts").toString())
            .arg(cp.value("result").toString())
            .arg(cp.value("entries").toInt())
            .arg(cp.value("chain_hash").toString().left(24) + QStringLiteral("…")));
    }

    const QJsonArray cu = status.value("custody").toArray();
    m_custody->setRowCount(cu.size());
    for (int i = 0; i < cu.size(); ++i) {
        const QJsonObject e = cu.at(i).toObject();
        const QStringList cols = {
            QString::number(static_cast<qint64>(e.value("seq").toDouble())),
            e.value("ts").toString(), e.value("actor").toString(),
            e.value("event").toString(), e.value("subject").toString(),
            e.value("detail").toString(), e.value("prev_hash").toString(),
            e.value("hash").toString()};
        for (int col = 0; col < cols.size(); ++col) {
            auto *item = new QTableWidgetItem(cols.at(col));
            if (col == 6 || col == 7) {
                item->setFont(QFont(QStringLiteral("Consolas"), 8));
                item->setToolTip(cols.at(col));
                item->setText(cols.at(col).left(16) + QStringLiteral("…"));
            }
            if (col == 5)
                item->setToolTip(cols.at(col));
            if (cols.at(3).contains("MISMATCH") || cols.at(3).contains("FAILED"))
                item->setForeground(QColor("#b42318"));
            m_custody->setItem(i, col, item);
        }
    }
    m_custody->resizeColumnsToContents();

    m_checkpoints->setRowCount(cps.size());
    for (int i = 0; i < cps.size(); ++i) {
        const QJsonObject cp = cps.at(i).toObject();
        const QStringList cols = {
            QString::number(static_cast<qint64>(cp.value("id").toDouble())),
            cp.value("ts").toString(), QString::number(cp.value("entries").toInt()),
            cp.value("result").toString(), cp.value("chain_hash").toString()};
        for (int col = 0; col < cols.size(); ++col) {
            auto *item = new QTableWidgetItem(cols.at(col));
            if (col == 3) {
                item->setForeground(cp.value("result").toString() == "valid"
                                        ? QColor("#067647") : QColor("#b42318"));
            }
            m_checkpoints->setItem(i, col, item);
        }
    }

    const QJsonArray pr = status.value("protection").toArray();
    m_protection->setRowCount(pr.size());
    for (int i = 0; i < pr.size(); ++i) {
        const QJsonObject p = pr.at(i).toObject();
        m_protection->setItem(i, 0, new QTableWidgetItem(p.value("device").toString()));
        auto *stateItem = new QTableWidgetItem(p.value("state").toString());
        stateItem->setForeground(p.value("state").toString() == "protected"
                                     ? QColor("#067647") : QColor("#b54708"));
        m_protection->setItem(i, 1, stateItem);
        m_protection->setItem(i, 2, new QTableWidgetItem(p.value("updated_at").toString()));
    }
}

void CustodyTab::checkChain()
{
    if (m_caseDir.isEmpty())
        return;
    m_output->appendPlainText(QStringLiteral("$ aletheia custody-check %1 --json").arg(m_caseDir));
    m_window->runAletheia({QStringLiteral("custody-check"), m_caseDir, QStringLiteral("--json")}, m_caseDir);
}

void CustodyTab::startDaemon()
{
    if (m_caseDir.isEmpty())
        return;
    m_output->appendPlainText(m_window->startServices()
        ? QStringLiteral("custodyd and aletheia-verify are running")
        : QStringLiteral("services did not start; see runtime/custodyd.log and runtime/verify.log"));
}

void CustodyTab::protectStatus() { runProtect(QStringLiteral("status")); }
void CustodyTab::protectOn() { runProtect(QStringLiteral("on")); }
void CustodyTab::protectOff() { runProtect(QStringLiteral("off")); }

void CustodyTab::runProtect(const QString &action)
{
    const QString device = m_device->text().trimmed();
    if (device.isEmpty()) {
        m_output->appendPlainText(QStringLiteral("Enter a device first, e.g. /dev/sdb"));
        return;
    }
    QStringList args = {QStringLiteral("protect")};
    if (!m_caseDir.isEmpty())
        args << QStringLiteral("--case") << m_caseDir;
    args << device << action;
    m_output->appendPlainText(QStringLiteral("$ aletheia %1").arg(args.join(' ')));
    m_window->runAletheia(args, m_caseDir);
}

void CustodyTab::onCommandFinished(const QStringList &args, int code,
                                   const QString &out, const QString &err)
{
    const QString cmd = args.value(0);
    if (cmd != QStringLiteral("custody-check") && cmd != QStringLiteral("protect"))
        return;
    m_output->appendPlainText(QStringLiteral("exit code %1").arg(code));
    if (!out.trimmed().isEmpty())
        m_output->appendPlainText(out.trimmed());
    if (!err.trimmed().isEmpty())
        m_output->appendPlainText(err.trimmed());
}
