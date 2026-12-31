#include "MainWindow.h"
#include "network/AdminUtils.h"
#include "k20/K20Reporter.h"
#include "ProcessSelectorCard.h"
#include "StatusPage.h"
#include "mic/VirtualMicPage.h"
#include <QApplication>
#include <QCloseEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QGraphicsDropShadowEffect>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFrame>
#include <QScrollArea>

namespace {

QHBoxLayout *makeOptionRow(const QString &label, QPushButton *toggle)
{
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(12);

    auto *text = new QLabel(label);
    text->setObjectName("optionLabel");

    toggle->setObjectName("toggleBtn");
    toggle->setCheckable(true);
    toggle->setFixedSize(72, 28);
    toggle->setCursor(Qt::PointingHandCursor);

    row->addWidget(text);
    row->addStretch();
    row->addWidget(toggle);
    return row;
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent),
      m_audioManager(new AudioManager(this)),
      m_gameMonitor(new ProcessMonitor(this)),
      m_networkGameMonitor(new ProcessMonitor(this)),
      m_settingsManager(new SettingsManager(this)),
      m_controller(new AudioSwitchController(m_audioManager, m_gameMonitor,
                                            m_settingsManager, this)),
      m_networkController(new NetworkAdapterController(m_networkGameMonitor, m_settingsManager, this)),
      m_k20Reporter(new K20Reporter(this)),
      m_shortcutManager(new ShortcutManager(this))
{
    setWindowFlags(Qt::FramelessWindowHint | Qt::Window);
    setAttribute(Qt::WA_TranslucentBackground);
    // 高度比原来少 16px：内容分页后每页更短，整体更紧凑
    setFixedSize(420, 620);

    setupUi();
    setupShortcuts();
    loadSettingsToUi();
    initProcessPickers();
    refreshDevices();

    // 音频与网卡各用一份独立的触发进程列表，互不影响
    m_gameMonitor->setTargetProcesses(m_settingsManager->monitoredProcesses(QStringLiteral("audio")));
    m_networkGameMonitor->setTargetProcesses(m_settingsManager->monitoredProcesses(QStringLiteral("network")));
    m_controller->reloadSettings();

    m_networkGameMonitor->setPollIntervalMs(m_settingsManager->pollIntervalMs());
    m_networkController->reloadSettings();
    if (m_settingsManager->networkSwitchEnabled())
        m_networkGameMonitor->start();

    refreshAdminStatus();
    updateStatus();

    // K20 屏状态上报：默认开启，退出时向网关发 offline
    connect(m_k20Reporter, &K20Reporter::statusChanged, this, &MainWindow::updateK20Status);
    connect(qApp, &QCoreApplication::aboutToQuit, m_k20Reporter, &K20Reporter::sendOfflineNow);
    m_k20Reporter->setEnabled(m_settingsManager->k20ReportEnabled());

    connect(m_controller, &AudioSwitchController::statusChanged, this, &MainWindow::updateStatus);
    connect(m_networkController, &NetworkAdapterController::statusChanged, this, &MainWindow::updateStatus);
    if (m_statusPage) {
        connect(m_controller, &AudioSwitchController::statusChanged, m_statusPage, &StatusPage::refresh);
        connect(m_networkController, &NetworkAdapterController::statusChanged, m_statusPage, &StatusPage::refresh);
        connect(m_k20Reporter, &K20Reporter::statusChanged, m_statusPage, &StatusPage::refresh);
    }
    connect(m_audioManager, &AudioManager::devicesChanged, this, [this]() {
        populateDeviceCombo();
        updateStatus();
    });
}

void MainWindow::restoreNetworkAdapter()
{
    m_networkController->restoreNow();
}

void MainWindow::setActivePage(int index)
{
    if (!m_pages)
        return;
    if (index < 0 || index >= m_pages->count())
        return;
    m_pages->setCurrentIndex(index);
    for (int i = 0; i < 5; ++i) {
        if (m_tabBtns[i])
            m_tabBtns[i]->setChecked(i == index);
    }
    if (index == 4 && m_statusPage)
        m_statusPage->refresh();
}

void MainWindow::setupShortcuts()
{
    connect(m_shortcutManager, &ShortcutManager::shortcutActivated, this, &MainWindow::onGlobalShortcut);
    m_shortcutManager->registerShortcut(HK_TOGGLE_WINDOW, MOD_CONTROL | MOD_ALT, 'H', "Show/Hide");

    const auto saved = m_settingsManager->loadShortcuts();
    for (auto it = saved.begin(); it != saved.end(); ++it) {
        const ShortcutConfig &cfg = it.value();
        HotkeyDef cur = m_shortcutManager->getHotkey(cfg.id);
        m_shortcutManager->unregisterShortcut(cfg.id);
        m_shortcutManager->registerShortcut(cfg.id, static_cast<UINT>(cfg.modifiers),
                                            static_cast<UINT>(cfg.vk), cur.description);
    }
}

void MainWindow::onGlobalShortcut(int id)
{
    if (id == HK_TOGGLE_WINDOW) {
        if (isVisible())
            hide();
        else {
            show();
            raise();
            activateWindow();
        }
    }
}

void MainWindow::setupUi()
{
    QWidget *central = new QWidget(this);
    central->setObjectName("m_centralWidget");
    central->setAttribute(Qt::WA_StyledBackground);
    setCentralWidget(central);

    QVBoxLayout *mainLayout = new QVBoxLayout(central);
    mainLayout->setContentsMargins(10, 10, 10, 10);

    QWidget *wrapper = new QWidget();
    wrapper->setObjectName("contentWrapper");
    wrapper->setAttribute(Qt::WA_StyledBackground);
    QVBoxLayout *wrapperLayout = new QVBoxLayout(wrapper);
    wrapperLayout->setContentsMargins(0, 0, 0, 0);
    wrapperLayout->setSpacing(0);

    auto *shadow = new QGraphicsDropShadowEffect(this);
    shadow->setBlurRadius(20);
    shadow->setColor(QColor(0, 0, 0, 60));
    shadow->setOffset(0, 0);
    wrapper->setGraphicsEffect(shadow);

    QWidget *titleBar = new QWidget();
    titleBar->setObjectName("titleBar");
    titleBar->setAttribute(Qt::WA_StyledBackground);
    titleBar->setFixedHeight(44);
    QHBoxLayout *titleLayout = new QHBoxLayout(titleBar);
    titleLayout->setContentsMargins(18, 0, 8, 0);
    QLabel *title = new QLabel("Relay");
    title->setObjectName("windowTitle");
    titleLayout->addWidget(title);
    titleLayout->addStretch();

    QPushButton *minBtn = new QPushButton("–");
    minBtn->setObjectName("titleBtn");
    minBtn->setFixedSize(28, 28);
    connect(minBtn, &QPushButton::clicked, this, &MainWindow::showMinimized);

    QPushButton *closeBtn = new QPushButton("✕");
    closeBtn->setObjectName("closeBtn");
    closeBtn->setFixedSize(28, 28);
    connect(closeBtn, &QPushButton::clicked, this, &MainWindow::hide);

    titleLayout->addWidget(minBtn);
    titleLayout->addWidget(closeBtn);
    wrapperLayout->addWidget(titleBar);

    QWidget *body = new QWidget();
    body->setObjectName("body");
    body->setAttribute(Qt::WA_StyledBackground);
    QVBoxLayout *bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(18, 10, 18, 14);
    bodyLayout->setSpacing(9);

    // 页签：每块功能单独一页
    QHBoxLayout *tabRow = new QHBoxLayout();
    tabRow->setSpacing(16);
    const QStringList tabNames = {"麦克风", "音频", "网卡", "常规", "状态"};
    for (int i = 0; i < tabNames.size(); ++i) {
        auto *tab = new QPushButton(tabNames.at(i));
        tab->setObjectName("tabBtn");
        tab->setCheckable(true);
        tab->setChecked(i == 0);
        tab->setCursor(Qt::PointingHandCursor);
        tabRow->addWidget(tab);
        m_tabBtns[i] = tab;
        connect(tab, &QPushButton::clicked, this, [this, i]() { setActivePage(i); });
    }
    tabRow->addStretch();
    bodyLayout->addLayout(tabRow);

    m_pages = new QStackedWidget();
    m_pages->setObjectName("pageStack");
    bodyLayout->addWidget(m_pages, 1);

    auto makePage = [this]() {
        auto *page = new QWidget();
        page->setObjectName("pageBody");
        page->setAttribute(Qt::WA_StyledBackground);
        auto *layout = new QVBoxLayout(page);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(9);
        m_pages->addWidget(page);
        return layout;
    };

    m_micPage = new VirtualMicPage();
    m_pages->addWidget(m_micPage);

    // 五个开关：创建与信号连接保持原样，只是分布到不同页
    m_autoSwitchBtn = new QPushButton("开启");
    m_networkSwitchBtn = new QPushButton("开启");
    m_restoreBtn = new QPushButton("开启");
    m_autoStartBtn = new QPushButton("开启");
    m_silentStartBtn = new QPushButton("开启");
    m_k20ReportBtn = new QPushButton("开启");

    connect(m_autoSwitchBtn, &QPushButton::toggled, this, [this](bool on) {
        m_autoSwitchBtn->setText(on ? "开启" : "关闭");
        onAutoSwitchToggled(on);
    });
    connect(m_networkSwitchBtn, &QPushButton::toggled, this, [this](bool on) {
        m_networkSwitchBtn->setText(on ? "开启" : "关闭");
        onNetworkSwitchToggled(on);
    });
    connect(m_restoreBtn, &QPushButton::toggled, this, [this](bool on) {
        m_restoreBtn->setText(on ? "开启" : "关闭");
        onRestoreToggled(on);
    });
    connect(m_autoStartBtn, &QPushButton::toggled, this, [this](bool on) {
        m_autoStartBtn->setText(on ? "开启" : "关闭");
        onAutoStartToggled(on);
    });
    connect(m_silentStartBtn, &QPushButton::toggled, this, [this](bool on) {
        m_silentStartBtn->setText(on ? "开启" : "关闭");
        onSilentStartToggled(on);
    });
    connect(m_k20ReportBtn, &QPushButton::toggled, this, [this](bool on) {
        m_k20ReportBtn->setText(on ? "开启" : "关闭");
        onK20ReportToggled(on);
    });

    /* ---------------- 音频 ---------------- */
    QVBoxLayout *audioLayout = makePage();

    QHBoxLayout *statusRow = new QHBoxLayout();
    statusRow->setSpacing(8);
    m_statusDot = new QLabel();
    m_statusDot->setObjectName("statusDot");
    m_statusDot->setFixedSize(8, 8);
    m_statusLabel = new QLabel("检测中...");
    m_statusLabel->setObjectName("statusText");
    statusRow->addWidget(m_statusDot, 0, Qt::AlignVCenter);
    statusRow->addWidget(m_statusLabel, 1, Qt::AlignVCenter);
    audioLayout->addLayout(statusRow);

    m_currentDeviceLabel = new QLabel();
    m_currentDeviceLabel->setObjectName("statusSubtext");
    audioLayout->addWidget(m_currentDeviceLabel);

    m_audioPicker = new ProcessSelectorCard(
        QStringLiteral("触发进程（音频：任意运行即切到目标设备）"), this);
    audioLayout->addWidget(m_audioPicker);

    QFrame *audioCard = new QFrame();
    audioCard->setObjectName("settingsCard");
    QVBoxLayout *cardLayout = new QVBoxLayout(audioCard);
    cardLayout->setContentsMargins(14, 12, 14, 12);
    cardLayout->setSpacing(8);

    QLabel *deviceLabel = new QLabel("目标音频设备");
    deviceLabel->setObjectName("sectionLabel");
    cardLayout->addWidget(deviceLabel);

    QHBoxLayout *deviceRow = new QHBoxLayout();
    deviceRow->setSpacing(8);
    m_deviceCombo = new QComboBox();
    m_deviceCombo->setObjectName("deviceCombo");
    m_deviceCombo->setFixedHeight(32);
    connect(m_deviceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onDeviceChanged);

    QPushButton *refreshBtn = new QPushButton("↻");
    refreshBtn->setObjectName("iconBtn");
    refreshBtn->setFixedSize(32, 32);
    refreshBtn->setCursor(Qt::PointingHandCursor);
    refreshBtn->setToolTip("刷新设备列表");
    connect(refreshBtn, &QPushButton::clicked, this, &MainWindow::refreshDevices);

    deviceRow->addWidget(m_deviceCombo, 1);
    deviceRow->addWidget(refreshBtn);
    cardLayout->addLayout(deviceRow);

    QFrame *divider = new QFrame();
    divider->setObjectName("divider");
    divider->setFixedHeight(1);
    cardLayout->addWidget(divider);

    cardLayout->addLayout(makeOptionRow("进程触发音频切换", m_autoSwitchBtn));
    audioLayout->addWidget(audioCard);
    audioLayout->addStretch();

    /* ---------------- 网卡 ---------------- */
    QVBoxLayout *networkLayout = makePage();

    QFrame *networkCard = new QFrame();
    networkCard->setObjectName("settingsCard");
    QVBoxLayout *networkCardLayout = new QVBoxLayout(networkCard);
    networkCardLayout->setContentsMargins(14, 12, 14, 12);
    networkCardLayout->setSpacing(8);

    QLabel *networkSection = new QLabel("有线网卡");
    networkSection->setObjectName("sectionLabel");
    networkCardLayout->addWidget(networkSection);

    m_networkStatusLabel = new QLabel();
    m_networkStatusLabel->setObjectName("networkStatus");
    m_networkStatusLabel->setWordWrap(true);
    networkCardLayout->addWidget(m_networkStatusLabel);

    QFrame *networkDivider = new QFrame();
    networkDivider->setObjectName("divider");
    networkDivider->setFixedHeight(1);
    networkCardLayout->addWidget(networkDivider);

    networkCardLayout->addLayout(makeOptionRow("进程运行时启用 WiFi 并禁用有线网卡", m_networkSwitchBtn));

    QFrame *wifiDivider = new QFrame();
    wifiDivider->setObjectName("divider");
    wifiDivider->setFixedHeight(1);
    networkCardLayout->addWidget(wifiDivider);

    // 无线网卡名称（留空自动检测）
    QHBoxLayout *wifiRow = new QHBoxLayout();
    wifiRow->setSpacing(8);
    QLabel *wifiLabel = new QLabel("无线网卡名称");
    wifiLabel->setObjectName("optionLabel");
    m_wifiAdapterEdit = new QLineEdit();
    m_wifiAdapterEdit->setObjectName("processInput");
    m_wifiAdapterEdit->setFixedSize(130, 28);
    m_wifiAdapterEdit->setPlaceholderText("留空自动检测（如 WLAN）");
    m_wifiAdapterEdit->setToolTip("进程启动时先启用该无线网卡并确认联网，再禁用有线网卡");
    connect(m_wifiAdapterEdit, &QLineEdit::editingFinished,
            this, &MainWindow::onWifiAdapterNameChanged);
    wifiRow->addWidget(wifiLabel);
    wifiRow->addStretch();
    wifiRow->addWidget(m_wifiAdapterEdit);
    networkCardLayout->addLayout(wifiRow);

    // 管理员权限检查与获取
    QHBoxLayout *adminRow = new QHBoxLayout();
    adminRow->setSpacing(8);
    QLabel *adminLabel = new QLabel("管理员权限");
    adminLabel->setObjectName("optionLabel");
    m_adminStatusLabel = new QLabel("检测中...");
    m_adminStatusLabel->setObjectName("hintLabel");
    m_elevateBtn = new QPushButton("获取权限");
    m_elevateBtn->setObjectName("toggleBtn");
    m_elevateBtn->setFixedSize(72, 28);
    m_elevateBtn->setCursor(Qt::PointingHandCursor);
    m_elevateBtn->setToolTip("以管理员身份重新启动程序（会弹出 UAC 确认）");
    connect(m_elevateBtn, &QPushButton::clicked, this, &MainWindow::onElevateClicked);
    adminRow->addWidget(adminLabel);
    adminRow->addStretch();
    adminRow->addWidget(m_adminStatusLabel);
    adminRow->addWidget(m_elevateBtn);
    networkCardLayout->addLayout(adminRow);

    networkLayout->addWidget(networkCard);

    m_networkPicker = new ProcessSelectorCard(
        QStringLiteral("触发进程（网卡：任意运行即禁用有线网卡）"), this);
    networkLayout->addWidget(m_networkPicker);

    auto *networkHint = new QLabel(
        QStringLiteral("这份列表与「音频」页各自独立，互不影响。禁用前会确认还有别的网卡在线，没有就拒绝执行。"));
    networkHint->setObjectName("hintLabel");
    networkHint->setWordWrap(true);
    networkLayout->addWidget(networkHint);
    networkLayout->addStretch();

    /* ---------------- 常规 ---------------- */
    QVBoxLayout *generalLayout = makePage();

    QFrame *generalCard = new QFrame();
    generalCard->setObjectName("settingsCard");
    QVBoxLayout *generalCardLayout = new QVBoxLayout(generalCard);
    generalCardLayout->setContentsMargins(14, 12, 14, 12);
    generalCardLayout->setSpacing(8);

    QLabel *generalSection = new QLabel("启动与退出");
    generalSection->setObjectName("sectionLabel");
    generalCardLayout->addWidget(generalSection);

    generalCardLayout->addLayout(makeOptionRow("退出时恢复", m_restoreBtn));
    generalCardLayout->addLayout(makeOptionRow("开机自启", m_autoStartBtn));
    generalCardLayout->addLayout(makeOptionRow("静默启动", m_silentStartBtn));
    generalLayout->addWidget(generalCard);

    // K20 屏状态上报（原独立的 k20-desk-rs 后台程序）
    QFrame *k20Card = new QFrame();
    k20Card->setObjectName("settingsCard");
    QVBoxLayout *k20Layout = new QVBoxLayout(k20Card);
    k20Layout->setContentsMargins(14, 12, 14, 12);
    k20Layout->setSpacing(8);

    QLabel *k20Section = new QLabel("K20 屏状态上报");
    k20Section->setObjectName("sectionLabel");
    k20Layout->addWidget(k20Section);

    m_k20StatusLabel = new QLabel("检测中...");
    m_k20StatusLabel->setObjectName("networkStatus");
    m_k20StatusLabel->setWordWrap(true);
    k20Layout->addWidget(m_k20StatusLabel);

    QFrame *k20Divider = new QFrame();
    k20Divider->setObjectName("divider");
    k20Divider->setFixedHeight(1);
    k20Layout->addWidget(k20Divider);

    k20Layout->addLayout(makeOptionRow("后台向 K20 屏上报主机状态", m_k20ReportBtn));
    generalLayout->addWidget(k20Card);

    m_generalHint = new QLabel();
    m_generalHint->setObjectName("hintLabel");
    m_generalHint->setWordWrap(true);
    generalLayout->addWidget(m_generalHint);
    generalLayout->addStretch();

    /* ---------------- 状态 ---------------- */
    m_statusPage = new StatusPage(m_audioManager, m_controller, m_networkController,
                                  m_k20Reporter, m_settingsManager);
    m_pages->addWidget(m_statusPage);

    wrapperLayout->addWidget(body);
    mainLayout->addWidget(wrapper);
}

void MainWindow::loadSettingsToUi()
{
    auto applyToggle = [](QPushButton *btn, bool checked) {
        btn->blockSignals(true);
        btn->setChecked(checked);
        btn->setText(checked ? "开启" : "关闭");
        btn->blockSignals(false);
    };

    applyToggle(m_autoSwitchBtn, m_settingsManager->autoSwitchEnabled());
    applyToggle(m_networkSwitchBtn, m_settingsManager->networkSwitchEnabled());
    applyToggle(m_restoreBtn, m_settingsManager->restoreOnExit());
    applyToggle(m_autoStartBtn, m_settingsManager->isAutoStart());
    applyToggle(m_silentStartBtn, m_settingsManager->silentStart());
    applyToggle(m_k20ReportBtn, m_settingsManager->k20ReportEnabled());
    if (m_wifiAdapterEdit)
        m_wifiAdapterEdit->setText(m_settingsManager->wifiAdapterName());
    refreshAdminStatus();

    updateAutoStartHint();
}

void MainWindow::refreshAdminStatus()
{
    if (!m_adminStatusLabel || !m_elevateBtn)
        return;
    if (AdminUtils::isRunningAsAdmin()) {
        m_adminStatusLabel->setText("已获取");
        m_adminStatusLabel->setStyleSheet("color: #2E7D32; font-size: 11px; font-weight: 600;");
        m_elevateBtn->setVisible(false);
    } else {
        m_adminStatusLabel->setText("未获取");
        m_adminStatusLabel->setStyleSheet("color: #BA1A1A; font-size: 11px; font-weight: 600;");
        m_elevateBtn->setVisible(true);
    }
}

void MainWindow::notifyElevationFailed(const QString &error)
{
    refreshAdminStatus();
    QMessageBox::warning(this,
                         QStringLiteral("获取管理员权限失败"),
                         error.trimmed().isEmpty()
                             ? QStringLiteral("无法以管理员身份重新启动程序。")
                             : error.trimmed());
}

void MainWindow::onElevateClicked()
{
    if (AdminUtils::isRunningAsAdmin()) {
        refreshAdminStatus();
        return;
    }
    emit elevationRequested();
}

void MainWindow::onWifiAdapterNameChanged()
{
    if (!m_wifiAdapterEdit)
        return;
    m_settingsManager->setWifiAdapterName(m_wifiAdapterEdit->text().trimmed());
    m_wifiAdapterEdit->setText(m_settingsManager->wifiAdapterName());
    m_networkController->reloadSettings();
}

void MainWindow::updateAutoStartHint()
{
    if (!m_generalHint)
        return;

    QString autoStart;
    if (!m_settingsManager->isAutoStart()) {
        autoStart = QStringLiteral("开机自启：已关闭。");
    } else if (m_settingsManager->autoStartMethod() == QStringLiteral("task")) {
        autoStart = QStringLiteral("开机自启：已注册为登录任务，登录即以管理员权限启动，不会弹确认框。");
    } else {
        autoStart = QStringLiteral("开机自启：已写入启动项。开机时可能出现 UAC 确认框，需要点“是”才生效。");
    }

    m_generalHint->setText(
        autoStart
        + QStringLiteral("\n全局热键 Ctrl+Alt+H 显示/隐藏窗口。关闭窗口只是收进托盘，托盘菜单里可以退出。"));
}

void MainWindow::populateDeviceCombo()
{
    const QString savedId = m_settingsManager->targetDeviceId();
    m_deviceCombo->blockSignals(true);
    m_deviceCombo->clear();

    const auto devices = m_audioManager->listOutputDevices();
    int selected = -1;
    for (int i = 0; i < devices.size(); ++i) {
        m_deviceCombo->addItem(devices[i].name, devices[i].id);
        if (devices[i].id == savedId)
            selected = i;
    }

    if (selected >= 0)
        m_deviceCombo->setCurrentIndex(selected);
    else if (!devices.isEmpty())
        m_deviceCombo->setCurrentIndex(0);

    m_deviceCombo->blockSignals(false);

    if (m_deviceCombo->currentIndex() >= 0) {
        const QString id = m_deviceCombo->currentData().toString();
        if (id != savedId)
            m_settingsManager->setTargetDeviceId(id);
    }
}

void MainWindow::initProcessPickers()
{
    auto bindPicker = [this](ProcessSelectorCard *picker, const QString &scope,
                             ProcessMonitor *monitor, bool isNetwork) {
        picker->setCustomProcesses(m_settingsManager->customProcesses(scope));
        picker->setSelectedProcesses(m_settingsManager->monitoredProcesses(scope));

        connect(picker, &ProcessSelectorCard::selectionChanged, this,
                [this, scope, monitor, isNetwork](const QStringList &selected) {
                    m_settingsManager->setMonitoredProcesses(scope, selected);
                    monitor->setTargetProcesses(selected);
                    if (monitor->isActive())
                        monitor->refresh();
                    // 触发集合变了要重新判定一次状态，避免停留在旧的“已切换/已禁用”
                    if (isNetwork)
                        m_networkController->reloadSettings();
                    updateStatus();
                });

        connect(picker, &ProcessSelectorCard::customProcessesChanged, this,
                [this, scope](const QStringList &custom) {
                    m_settingsManager->setCustomProcesses(scope, custom);
                });
    };

    bindPicker(m_audioPicker, QStringLiteral("audio"), m_gameMonitor, false);
    bindPicker(m_networkPicker, QStringLiteral("network"), m_networkGameMonitor, true);
}

void MainWindow::refreshDevices()
{
    populateDeviceCombo();
    updateStatus();
}

void MainWindow::onAutoSwitchToggled(bool checked)
{
    m_settingsManager->setAutoSwitchEnabled(checked);
    m_controller->reloadSettings();
}

void MainWindow::onNetworkSwitchToggled(bool checked)
{
    m_settingsManager->setNetworkSwitchEnabled(checked);
    if (checked)
        m_networkGameMonitor->start();
    else
        m_networkGameMonitor->stop();
    m_networkController->reloadSettings();
}

void MainWindow::onRestoreToggled(bool checked)
{
    m_settingsManager->setRestoreOnExit(checked);
}

void MainWindow::onAutoStartToggled(bool checked)
{
    m_settingsManager->setAutoStart(checked);
    updateAutoStartHint();
}

void MainWindow::onSilentStartToggled(bool checked)
{
    m_settingsManager->setSilentStart(checked);
}

void MainWindow::onK20ReportToggled(bool checked)
{
    m_settingsManager->setK20ReportEnabled(checked);
    if (m_k20Reporter)
        m_k20Reporter->setEnabled(checked);
}

QString MainWindow::k20StatusText() const
{
    switch (m_k20Reporter->state()) {
    case K20Reporter::State::Online:
        return QStringLiteral("K20 屏：") + m_k20Reporter->statusText(); // 在线 · 渠道名
    case K20Reporter::State::Connecting:
        return QStringLiteral("K20 屏：连接中…");
    case K20Reporter::State::NotConfigured:
        return QStringLiteral("K20 屏：未配置");
    case K20Reporter::State::Failed:
        return QStringLiteral("K20 屏：上报失败");
    case K20Reporter::State::Disabled:
    default:
        return QStringLiteral("K20 屏：已关闭");
    }
}

void MainWindow::updateK20Status()
{
    if (m_k20StatusLabel) {
        const K20Reporter::State state = m_k20Reporter->state();
        m_k20StatusLabel->setText(m_k20Reporter->statusText());
        QString color = QStringLiteral("#6B6572");
        switch (state) {
        case K20Reporter::State::Disabled: color = QStringLiteral("#9A94A3"); break;
        case K20Reporter::State::NotConfigured: color = QStringLiteral("#B26A00"); break;
        case K20Reporter::State::Connecting: color = QStringLiteral("#B26A00"); break;
        case K20Reporter::State::Online: color = QStringLiteral("#2E7D32"); break;
        case K20Reporter::State::Failed: color = QStringLiteral("#BA1A1A"); break;
        }
        m_k20StatusLabel->setStyleSheet(
            QStringLiteral("color: %1; font-size: 11px; font-weight: 600;").arg(color));
    }
    emit k20StatusChanged(k20StatusText());
}

void MainWindow::onDeviceChanged(int index)
{
    if (index < 0)
        return;
    m_settingsManager->setTargetDeviceId(m_deviceCombo->itemData(index).toString());
    if (m_controller->gameRunning())
        m_controller->retrySwitch();
    else
        updateStatus();
}

void MainWindow::updateStatus()
{
    const QString currentName = m_audioManager->deviceName(m_audioManager->defaultDeviceId());

    auto setActive = [this](const QString &text, const QString &dotColor) {
        m_statusLabel->setText(text);
        m_statusDot->setStyleSheet(QString(
            "background-color: %1; border-radius: 4px;").arg(dotColor));
    };

    if (m_controller->gameRunning()
               && m_settingsManager->autoSwitchEnabled()) {
        switch (m_controller->switchState()) {
        case SwitchState::NoTargetDevice:
            setActive("程序已启动 · 未选择设备", "#E46962");
            break;
        case SwitchState::AlreadyOnTarget:
            setActive("程序已启动 · 已是目标设备", "#34A853");
            break;
        case SwitchState::Switched:
            setActive("程序已启动 · 已切换", "#34A853");
            break;
        case SwitchState::SwitchFailed:
            setActive("程序已启动 · 切换失败", "#E46962");
            break;
        default:
            setActive("程序已启动", "#34A853");
            break;
        }
    } else {
        setActive("待机中", "#C8C5CA");
    }

    QString detail = m_controller->statusDetail();
    if (!detail.isEmpty())
        m_currentDeviceLabel->setText(detail);
    else
        m_currentDeviceLabel->setText(QString("当前输出：%1").arg(
            currentName.isEmpty() ? "未知" : currentName));

    // 网卡切换状态
    if (!m_settingsManager->networkSwitchEnabled()) {
        m_networkStatusLabel->setText("网卡切换：关闭");
        m_networkStatusLabel->setStyleSheet("color: #9A94A3; font-size: 11px;");
        return;
    }
    switch (m_networkController->state()) {
    case NetworkSwitchState::PreparingWifi:
        m_networkStatusLabel->setText("◐ " + m_networkController->statusDetail());
        m_networkStatusLabel->setStyleSheet("color: #B26A00; font-size: 11px; font-weight: 600;");
        break;
    case NetworkSwitchState::Disabled:
        m_networkStatusLabel->setText("● 网卡切换：" + m_networkController->statusDetail());
        m_networkStatusLabel->setStyleSheet("color: #6750A4; font-size: 11px; font-weight: 600;");
        break;
    case NetworkSwitchState::Failed:
        m_networkStatusLabel->setText("● " + m_networkController->statusDetail());
        m_networkStatusLabel->setStyleSheet("color: #BA1A1A; font-size: 11px;");
        break;
    case NetworkSwitchState::RestorePending:
    case NetworkSwitchState::Idle:
    default:
        m_networkStatusLabel->setText("○ " + m_networkController->statusDetail());
        m_networkStatusLabel->setStyleSheet("color: #6B6572; font-size: 11px;");
        break;
    }
}

void MainWindow::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        hide();
        return;
    }
    QMainWindow::keyPressEvent(event);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (isVisible()) {
        hide();
        event->ignore();
    }
}

void MainWindow::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_dragPosition = event->globalPosition().toPoint() - frameGeometry().topLeft();
        event->accept();
    }
}

void MainWindow::mouseMoveEvent(QMouseEvent *event)
{
    if (event->buttons() & Qt::LeftButton) {
        move(event->globalPosition().toPoint() - m_dragPosition);
        event->accept();
    }
}
