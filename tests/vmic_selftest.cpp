// 开发期自测：不开界面，直接跑通 adb 转发 + WASAPI 渲染链路，打印电平。
// 不属于产品代码。

#include <QCoreApplication>
#include <cstdio>
#include <QTimer>
#include <QDebug>
#include <QtGlobal>

#include "audio/AudioManager.h"
#include "mic/VirtualMicEngine.h"

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    const QString serial = argc > 1 ? QString::fromLocal8Bit(argv[1])
                                    : QStringLiteral("da8a8958");
    const float gain = argc > 2 ? QString::fromLocal8Bit(argv[2]).toFloat() : 0.0f;

    AudioManager audio;
    QString deviceId;
    QString deviceName;
    for (const AudioDevice &device : audio.listOutputDevices()) {
        if (device.name.contains(QStringLiteral("CABLE Input"), Qt::CaseInsensitive)) {
            deviceId = device.id;
            deviceName = device.name;
            break;
        }
    }
    std::printf("output device: %s\n", qPrintable(deviceName)); std::fflush(stdout);

    VirtualMicEngine engine;
    float peakDbfs = -120.0f;
    int reports = 0;

    QObject::connect(&engine, &VirtualMicEngine::levelChanged, [&](float db, bool clipped) {
        peakDbfs = qMax(peakDbfs, db);
        if (++reports % 4 == 0)
            std::printf("level %.1f dBFS %s\n", db, clipped ? "CLIP" : "");
            std::fflush(stdout);
    });
    QObject::connect(&engine, &VirtualMicEngine::linkChanged, [](bool connected, const QString &detail) {
        std::printf("link: %s %s\n", connected ? "up" : "down", detail.toLocal8Bit().constData()); std::fflush(stdout);
    });

    QString error;
    if (!engine.start(deviceId, serial, gain, &error)) {
        std::printf("start failed: %s\n", error.toLocal8Bit().constData()); std::fflush(stdout);
        return 1;
    }

    int runMs = qEnvironmentVariableIntValue("VMIC_TEST_MS");
    if (runMs <= 0)
        runMs = 8000;
    QTimer::singleShot(runMs, [&]() {
        engine.stop();
        std::printf("peak %.1f dBFS\n", peakDbfs); std::fflush(stdout);
        app.quit();
    });

    return app.exec();
}
