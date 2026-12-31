#include "ProcessSelectorCard.h"
#include "core/SettingsManager.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPushButton>
#include <QVBoxLayout>

ProcessSelectorCard::ProcessSelectorCard(const QString &title, QWidget *parent)
    : QFrame(parent)
{
    setObjectName("settingsCard");

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);

    auto *section = new QLabel(title, this);
    section->setObjectName("sectionLabel");
    layout->addWidget(section);

    m_list = new QListWidget(this);
    m_list->setObjectName("processList");
    m_list->setFixedHeight(112);
    m_list->setSelectionMode(QAbstractItemView::NoSelection);
    m_list->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    connect(m_list, &QListWidget::itemChanged, this,
            [this](QListWidgetItem *item) { handleItemChanged(item); });
    layout->addWidget(m_list);

    auto *addRow = new QHBoxLayout();
    addRow->setSpacing(6);

    m_input = new QLineEdit(this);
    m_input->setObjectName("processInput");
    m_input->setPlaceholderText(QStringLiteral("输入进程名，如 game.exe"));
    connect(m_input, &QLineEdit::returnPressed, this, &ProcessSelectorCard::handleAdd);
    addRow->addWidget(m_input, 1);

    auto *addBtn = new QPushButton(QStringLiteral("+"), this);
    addBtn->setObjectName("smallBtn");
    addBtn->setFixedSize(30, 30);
    addBtn->setToolTip(QStringLiteral("添加自定义进程"));
    connect(addBtn, &QPushButton::clicked, this, &ProcessSelectorCard::handleAdd);
    addRow->addWidget(addBtn);

    auto *removeBtn = new QPushButton(QStringLiteral("−"), this);
    removeBtn->setObjectName("smallBtn");
    removeBtn->setFixedSize(30, 30);
    removeBtn->setToolTip(QStringLiteral("移除最后添加的自定义进程"));
    connect(removeBtn, &QPushButton::clicked, this, &ProcessSelectorCard::handleRemove);
    addRow->addWidget(removeBtn);

    layout->addLayout(addRow);

    m_hint = new QLabel(this);
    m_hint->setObjectName("hintLabel");
    m_hint->setWordWrap(true);
    layout->addWidget(m_hint);
}

void ProcessSelectorCard::setSelectedProcesses(const QStringList &selected)
{
    m_selected = selected;
    rebuild();
}

QStringList ProcessSelectorCard::selectedProcesses() const
{
    QStringList selected;
    for (int i = 0; i < m_list->count(); ++i) {
        QListWidgetItem *item = m_list->item(i);
        if (item && item->checkState() == Qt::Checked)
            selected.append(item->data(Qt::UserRole).toString());
    }
    return selected;
}

void ProcessSelectorCard::setCustomProcesses(const QStringList &custom)
{
    m_custom = custom;
    rebuild();
}

void ProcessSelectorCard::setListHeight(int height)
{
    if (m_list)
        m_list->setFixedHeight(height);
}

void ProcessSelectorCard::setHintSuffix(const QString &suffix)
{
    m_hintSuffix = suffix;
    updateHint();
}

void ProcessSelectorCard::rebuild()
{
    m_updating = true;

    QStringList all = SettingsManager::commonProcesses();
    for (const QString &exe : m_custom) {
        if (!all.contains(exe, Qt::CaseInsensitive))
            all.append(exe);
    }

    m_list->clear();
    for (const QString &exe : all) {
        auto *item = new QListWidgetItem(m_list);
        item->setText(SettingsManager::processLabel(exe));
        item->setToolTip(exe);
        item->setData(Qt::UserRole, exe);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(m_selected.contains(exe, Qt::CaseInsensitive)
                                ? Qt::Checked : Qt::Unchecked);
    }

    m_updating = false;
    updateHint();
}

void ProcessSelectorCard::updateHint()
{
    const QString suffix = m_hintSuffix.isEmpty()
        ? QStringLiteral("勾选的任意进程运行即触发")
        : m_hintSuffix;
    m_hint->setText(QStringLiteral("已选 %1 项 · %2")
                        .arg(selectedProcesses().size())
                        .arg(suffix));
}

void ProcessSelectorCard::handleItemChanged(QListWidgetItem *)
{
    if (m_updating)
        return;
    m_selected = selectedProcesses();
    updateHint();
    emit selectionChanged(m_selected);
}

void ProcessSelectorCard::handleAdd()
{
    const QString raw = m_input->text().trimmed();
    if (raw.isEmpty())
        return;

    QString exe = raw;
    const int slash = qMax(exe.lastIndexOf('/'), exe.lastIndexOf('\\'));
    if (slash >= 0)
        exe = exe.mid(slash + 1);
    if (!exe.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive))
        exe += QStringLiteral(".exe");

    bool customChanged = false;
    if (!m_custom.contains(exe, Qt::CaseInsensitive)
        && !SettingsManager::commonProcesses().contains(exe, Qt::CaseInsensitive)) {
        m_custom.append(exe);
        customChanged = true;
    }
    if (!m_selected.contains(exe, Qt::CaseInsensitive))
        m_selected.append(exe);

    m_input->clear();
    rebuild();

    if (customChanged)
        emit customProcessesChanged(m_custom);
    emit selectionChanged(selectedProcesses());
}

void ProcessSelectorCard::handleRemove()
{
    if (m_custom.isEmpty())
        return;

    const QString removed = m_custom.takeLast();
    m_selected.removeAll(removed);
    rebuild();

    emit customProcessesChanged(m_custom);
    emit selectionChanged(selectedProcesses());
}
