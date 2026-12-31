#include "VirtualMicPage.h"

#include "audio/AudioManager.h"
#include "VirtualMicEngine.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#include <utility>

namespace {

const char *kKeySerial = "virtualmic/serial";
const char *kKeyDevice = "virtualmic/outputDevice";
const char *kKeyGain = "virtualmic/gainDb";
const char *kKeyAutoStart = "virtualmic/autoStartOnLaunch";

QLabel *makeSectionLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setObjectName("sectionLabel");
    return label;
}

// 与主界面 makeOptionRow 同款：左文字右开关
QHBoxLayout *makeToggleRow(const QString &label, QPushButton *toggle, QWidget *parent)
{
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(12);

    auto *text = new QLabel(label, parent);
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

QPushButton *makeRefreshButton(QWidget *parent, const QString &tip)
{
    auto *button = new QPushButton(QStringLiteral("↻"), parent);
    button->setObjectName("iconBtn");
    button->setFixedSize(32, 32);
    button->setCursor(Qt::PointingHandCursor);
    button->setToolTip(tip);
    return button;
}

} // namespace

VirtualMicPage::VirtualMicPage(QWidget *parent)
    : QWidget(parent),
      m_audioManager(new AudioManager(this)),
      m_engine(new VirtualMicEngine(this))
{
    buildUi();
    loadSettings();
    refreshPhones();

    // 输出目标不再由用户配置：删掉旧版本留下的设备 ID，避免下次启动又读回蓝牙耳机
    {
        QSettings settings;
        settings.remove(QString::fromLatin1(kKeyDevice));
    }
    setState(QStringLiteral("未启动"), QStringLiteral("#C8C5CA"));

    connect(m_engine, &VirtualMicEngine::levelChanged, this, &VirtualMicPage::onLevel);
    connect(m_engine, &VirtualMicEngine::linkChanged, this, &VirtualMicPage::onLinkChanged);
    connect(m_engine, &VirtualMicEngine::failed, this, &VirtualMicPage::onFailed);

    // 默认开麦：等界面画完第一帧再连，避免启动时卡窗口
    QTimer::singleShot(300, this, [this]() { autoStartIfAvailable(); });

    // 手机可能开机后才插、也可能中途掉线重连：每 3 秒探测一次，在线就自动连上。
    // 只在"没在运行"时工作；运行中的断线由引擎自己重建转发。
    m_autoConnectTimer = new QTimer(this);
    m_autoConnectTimer->setInterval(3000);
    connect(m_autoConnectTimer, &QTimer::timeout, this, &VirtualMicPage::probeAndAutoConnect);
    m_autoConnectTimer->start();
}

VirtualMicPage::~VirtualMicPage()
{
    shutdown();
}

void VirtualMicPage::buildUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(10);

    /* ---------- 手机 ---------- */
    auto *phoneCard = new QFrame(this);
    phoneCard->setObjectName("settingsCard");
    auto *phoneLayout = new QVBoxLayout(phoneCard);
    phoneLayout->setContentsMargins(14, 12, 14, 12);
    phoneLayout->setSpacing(8);
    phoneLayout->addWidget(makeSectionLabel(QStringLiteral("手机（USB 调试）"), phoneCard));

    auto *phoneRow = new QHBoxLayout();
    phoneRow->setSpacing(8);
    m_phoneCombo = new QComboBox(phoneCard);
    m_phoneCombo->setObjectName("deviceCombo");
    m_phoneCombo->setFixedHeight(32);
    phoneRow->addWidget(m_phoneCombo, 1);

    auto *phoneRefresh = makeRefreshButton(phoneCard, QStringLiteral("重新检测手机"));
    connect(phoneRefresh, &QPushButton::clicked, this, &VirtualMicPage::refreshPhones);
    phoneRow->addWidget(phoneRefresh);
    phoneLayout->addLayout(phoneRow);

    auto *stateRow = new QHBoxLayout();
    stateRow->setSpacing(8);
    m_stateDot = new QLabel(phoneCard);
    m_stateDot->setObjectName("statusDot");
    m_stateDot->setFixedSize(8, 8);
    m_stateLabel = new QLabel(QStringLiteral("未启动"), phoneCard);
    m_stateLabel->setObjectName("micState");
    stateRow->addWidget(m_stateDot, 0, Qt::AlignVCenter);
    stateRow->addWidget(m_stateLabel, 1, Qt::AlignVCenter);
    phoneLayout->addLayout(stateRow);
    root->addWidget(phoneCard);

    /* ---------- 输出与增益 ---------- */
    auto *outCard = new QFrame(this);
    outCard->setObjectName("settingsCard");
    auto *outLayout = new QVBoxLayout(outCard);
    outLayout->setContentsMargins(14, 12, 14, 12);
    outLayout->setSpacing(8);
    outLayout->addWidget(makeSectionLabel(QStringLiteral("输出设备"), outCard));

    // 固定写入 CABLE Input，不再提供下拉框：选错设备会把麦克风送进耳机/扬声器，
    // 导致其他软件收不到声音。按设备名解析，驱动重装后 GUID 变化也能跟上。
    auto *fixedLabel = new QLabel(
        QStringLiteral("CABLE Input (VB-Audio Virtual Cable) · 固定"), outCard);
    fixedLabel->setObjectName("hintLabel");
    outLayout->addWidget(fixedLabel);

    auto *divider = new QFrame(outCard);
    divider->setObjectName("divider");
    divider->setFixedHeight(1);
    outLayout->addWidget(divider);

    auto *gainRow = new QHBoxLayout();
    gainRow->setSpacing(8);
    auto *gainLabel = new QLabel(QStringLiteral("接收端增益"), outCard);
    gainLabel->setObjectName("optionLabel");
    m_gainValue = new QLabel(QStringLiteral("+0 dB"), outCard);
    m_gainValue->setObjectName("gainValue");
    gainRow->addWidget(gainLabel);
    gainRow->addStretch();
    gainRow->addWidget(m_gainValue);
    outLayout->addLayout(gainRow);

    m_gainSlider = new QSlider(Qt::Horizontal, outCard);
    m_gainSlider->setObjectName("gainSlider");
    m_gainSlider->setRange(0, 24);
    m_gainSlider->setSingleStep(1);
    m_gainSlider->setPageStep(2);
    m_gainSlider->setCursor(Qt::PointingHandCursor);
    connect(m_gainSlider, &QSlider::valueChanged, this, &VirtualMicPage::onGainChanged);
    outLayout->addWidget(m_gainSlider);

    auto *levelRow = new QHBoxLayout();
    levelRow->setSpacing(8);
    m_levelBar = new QProgressBar(outCard);
    m_levelBar->setObjectName("levelBar");
    m_levelBar->setRange(0, 1000);
    m_levelBar->setValue(0);
    m_levelBar->setTextVisible(false);
    m_levelBar->setFixedHeight(10);
    m_clipLabel = new QLabel(QStringLiteral("CLIP"), outCard);
    m_clipLabel->setObjectName("clipLabel");
    levelRow->addWidget(m_levelBar, 1, Qt::AlignVCenter);
    levelRow->addWidget(m_clipLabel, 0, Qt::AlignVCenter);
    outLayout->addLayout(levelRow);

    auto *autoStartDivider = new QFrame(outCard);
    autoStartDivider->setObjectName("divider");
    autoStartDivider->setFixedHeight(1);
    outLayout->addWidget(autoStartDivider);

    m_autoStartBtn = new QPushButton(QStringLiteral("开启"), outCard);
    m_autoStartBtn->setChecked(true);
    connect(m_autoStartBtn, &QPushButton::toggled, this, &VirtualMicPage::onAutoStartToggled);
    outLayout->addLayout(makeToggleRow(QStringLiteral("启动时自动开麦"), m_autoStartBtn, outCard));

    root->addWidget(outCard);

    m_hintLabel = new QLabel(
        QStringLiteral("其他软件里选择麦克风 “CABLE Output (VB-Audio Virtual Cable)”"),
        this);
    m_hintLabel->setObjectName("hintLabel");
    m_hintLabel->setWordWrap(true);
    root->addWidget(m_hintLabel);

    root->addStretch();

    m_runButton = new QPushButton(QStringLiteral("启动麦克风"), this);
    m_runButton->setObjectName("primaryBtn");
    m_runButton->setCheckable(true);
    m_runButton->setFixedHeight(40);
    m_runButton->setCursor(Qt::PointingHandCursor);
    connect(m_runButton, &QPushButton::toggled, this, &VirtualMicPage::onToggleRunning);
    root->addWidget(m_runButton);
}

void VirtualMicPage::loadSettings()
{
    QSettings settings;
    m_gainSlider->blockSignals(true);
    m_gainSlider->setValue(settings.value(QString::fromLatin1(kKeyGain), 0).toInt());
    m_gainSlider->blockSignals(false);
    onGainChanged(m_gainSlider->value());

    m_autoStartBtn->blockSignals(true);
    m_autoStartBtn->setChecked(settings.value(QString::fromLatin1(kKeyAutoStart), true).toBool());
    m_autoStartWanted = m_autoStartBtn->isChecked();   // 开着自动开麦 = 用户希望麦克风开着
    m_autoStartBtn->setText(m_autoStartBtn->isChecked() ? QStringLiteral("开启")
                                                       : QStringLiteral("关闭"));
    m_autoStartBtn->blockSignals(false);
}

void VirtualMicPage::onAutoStartToggled(bool on)
{
    m_autoStartBtn->setText(on ? QStringLiteral("开启") : QStringLiteral("关闭"));
    QSettings settings;
    settings.setValue(QString::fromLatin1(kKeyAutoStart), on);
    if (on)
        m_autoStartWanted = true;   // 重新打开自动开麦后，下次探测到手机即自动连
}

void VirtualMicPage::saveSettings()
{
    QSettings settings;
    settings.setValue(QString::fromLatin1(kKeyGain), m_gainSlider->value());
    if (!selectedSerial().isEmpty())
        settings.setValue(QString::fromLatin1(kKeySerial), selectedSerial());
}

void VirtualMicPage::refreshPhones()
{
    QSettings settings;
    const QString saved = settings.value(QString::fromLatin1(kKeySerial)).toString();

    m_phoneCombo->blockSignals(true);
    m_phoneCombo->clear();

    rebuildPhoneCombo(VirtualMicEngine::listAdbDevices());
}

void VirtualMicPage::rebuildPhoneCombo(const QVector<AdbDeviceInfo> &devices)
{
    QSettings settings;
    const QString saved = settings.value(QString::fromLatin1(kKeySerial)).toString();

    // 只保留状态为"已授权可用"的设备，并记住每个的下拉框序号
    QVector<AdbDeviceInfo> usable;
    for (const AdbDeviceInfo &device : devices) {
        if (device.state == QLatin1String("device"))
            usable.append(device);
    }

    // 列表没变就不动下拉框：探测每 3 秒跑一次，不能把用户正在选的项重置掉
    bool same = (m_phoneCombo->count() == usable.size());
    for (int i = 0; same && i < usable.size(); ++i) {
        same = m_phoneCombo->itemData(i).toString() == usable.at(i).serial;
    }
    if (same && usable.size() > 0)
        return;

    m_phoneCombo->blockSignals(true);
    m_phoneCombo->clear();

    int selected = -1;
    for (const AdbDeviceInfo &device : std::as_const(usable)) {
        m_phoneCombo->addItem(QStringLiteral("%1 · %2").arg(device.model, device.serial),
                              device.serial);
        if (device.serial == saved)
            selected = m_phoneCombo->count() - 1;
    }

    if (m_phoneCombo->count() == 0) {
        m_phoneCombo->addItem(QStringLiteral("未检测到手机（插 USB 后自动连接）"), QString());
        m_phoneCombo->setCurrentIndex(0);
    } else {
        m_phoneCombo->setCurrentIndex(selected >= 0 ? selected : 0);
    }
    m_phoneCombo->blockSignals(false);
    saveSettings();
}

QString VirtualMicPage::selectedSerial() const
{
    if (!m_phoneCombo || m_phoneCombo->currentIndex() < 0)
        return {};
    return m_phoneCombo->currentData().toString();
}

QString VirtualMicPage::fixedCableInputId() const
{
    // 每次启动都重新枚举：VB-Cable 驱动重装 / 设备重新枚举后 GUID 会变，
    // 只有按名字找才不会写到一个已经不存在的旧端点上。
    const auto devices = m_audioManager->listOutputDevices();
    for (const AudioDevice &device : devices) {
        if (device.name.contains(QStringLiteral("CABLE Input"), Qt::CaseInsensitive))
            return device.id;
    }
    return {};
}

void VirtualMicPage::setState(const QString &text, const QString &dotColor)
{
    m_stateLabel->setText(text);
    m_stateDot->setStyleSheet(
        QStringLiteral("background-color: %1; border-radius: 4px;").arg(dotColor));
}

void VirtualMicPage::setRunningUi(bool running)
{
    m_runButton->blockSignals(true);
    m_runButton->setChecked(running);
    m_runButton->setText(running ? QStringLiteral("停止麦克风")
                                 : QStringLiteral("启动麦克风"));
    m_runButton->blockSignals(false);
    m_phoneCombo->setEnabled(!running);
}

void VirtualMicPage::onToggleRunning(bool running)
{
    if (!running) {
        // 手动停止 = 用户明确不想开麦克风，自动重连随之关闭；再点启动会重新打开
        m_autoStartWanted = false;
        m_engine->stop();
        VirtualMicEngine::stopPhoneService(selectedSerial());
        setRunningUi(false);
        setState(QStringLiteral("未启动"), QStringLiteral("#C8C5CA"));
        m_levelBar->setValue(0);
        m_clipLabel->setStyleSheet(QString());
        return;
    }
    m_autoStartWanted = true;

    const QString serial = selectedSerial();
    if (serial.isEmpty()) {
        setRunningUi(false);
        setState(QStringLiteral("未检测到手机"), QStringLiteral("#BA1A1A"));
        return;
    }

    // 输出固定为 CABLE Input，按名字找当前端点 ID，不再读配置里的旧值
    const QString deviceId = fixedCableInputId();
    if (deviceId.isEmpty()) {
        setRunningUi(false);
        setState(QStringLiteral("未找到 CABLE Input 虚拟声卡"), QStringLiteral("#BA1A1A"));
        m_retryNotBefore = QDateTime::currentMSecsSinceEpoch() + 15000;
        return;
    }

    saveSettings();

    setState(QStringLiteral("启动中…"), QStringLiteral("#6750A4"));
    QCoreApplication::processEvents();

    QString error;
    if (!m_engine->start(deviceId, serial, float(m_gainSlider->value()), &error)) {
        setRunningUi(false);
        setState(error, QStringLiteral("#BA1A1A"));
        // 启动失败先退避 15 秒，避免每 3 秒起一次 adb 刷屏
        m_retryNotBefore = QDateTime::currentMSecsSinceEpoch() + 15000;
        return;
    }

    setRunningUi(true);
    setState(QStringLiteral("已启动 · 等待手机音频…"), QStringLiteral("#6750A4"));
}

void VirtualMicPage::onGainChanged(int value)
{
    m_gainValue->setText(QStringLiteral("+%1 dB").arg(value));
    m_engine->setGainDb(float(value));

    QSettings settings;
    settings.setValue(QString::fromLatin1(kKeyGain), value);
}

void VirtualMicPage::onLevel(float dbfs, bool clipped)
{
    const float bounded = qBound(-60.0f, dbfs, 0.0f);
    m_levelBar->setValue(int((bounded + 60.0f) / 60.0f * 1000.0f));

    if (clipped) {
        m_clipLabel->setStyleSheet(QStringLiteral("color: #BA1A1A; font-weight: 700;"));
        QTimer::singleShot(400, this, [this]() {
            m_clipLabel->setStyleSheet(QString());
        });
    }
}

void VirtualMicPage::onLinkChanged(bool connected, const QString &detail)
{
    if (!m_runButton->isChecked())
        return;
    setState(detail, connected ? QStringLiteral("#34A853") : QStringLiteral("#E46962"));
}

void VirtualMicPage::onFailed(const QString &message)
{
    m_engine->stop();
    VirtualMicEngine::stopPhoneService(selectedSerial());
    setRunningUi(false);
    setState(message, QStringLiteral("#BA1A1A"));
    m_levelBar->setValue(0);
    // 硬失败（如目标声卡被拔掉）退避 15 秒再试，否则会原地无限重启
    m_retryNotBefore = QDateTime::currentMSecsSinceEpoch() + 15000;
}

void VirtualMicPage::shutdown()
{
    if (m_autoConnectTimer)
        m_autoConnectTimer->stop();
    if (m_engine) {
        m_engine->stop();
        VirtualMicEngine::stopPhoneService(selectedSerial());
    }
}

void VirtualMicPage::autoStartIfAvailable()
{
    if (m_runButton->isChecked())
        return;

    QSettings settings;
    if (!settings.value(QString::fromLatin1(kKeyAutoStart), true).toBool()) {
        setState(QStringLiteral("未启动 · 自动开麦已关闭"), QStringLiteral("#C8C5CA"));
        return;
    }

    if (selectedSerial().isEmpty()) {
        setState(QStringLiteral("未检测到手机（插 USB 后自动连接）"), QStringLiteral("#C8C5CA"));
        return;
    }

    m_runButton->setChecked(true);
}

void VirtualMicPage::probeAndAutoConnect()
{
    if (m_runButton->isChecked() || !m_autoStartWanted || m_probing)
        return;
    if (QDateTime::currentMSecsSinceEpoch() < m_retryNotBefore)
        return;

    QSettings settings;
    if (!settings.value(QString::fromLatin1(kKeyAutoStart), true).toBool())
        return;

    m_probing = true;
    VirtualMicEngine::listAdbDevicesAsync([this](const QVector<AdbDeviceInfo> &devices) {
        m_probing = false;
        if (m_runButton->isChecked() || !m_autoStartWanted)
            return;

        bool online = false;
        for (const AdbDeviceInfo &device : devices) {
            if (device.state == QLatin1String("device"))
                online = true;
        }
        if (!online)
            return;

        rebuildPhoneCombo(devices);
        autoStartIfAvailable();
    });
}
