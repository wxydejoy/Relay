// 开发期自测：读取真实的 %APPDATA%\k20-desk\desk.json，向 K20 网关发送若干次
// 心跳并打印状态变化，不弹界面、不参与发布打包。退出时不发 offline。
#include "k20/K20Reporter.h"
#include <QCoreApplication>
#include <QTextStream>
#include <QTimer>

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QTextStream out(stdout);

    K20Reporter reporter;
    QObject::connect(&reporter, &K20Reporter::statusChanged, &app, [&]() {
        out << "status: " << reporter.statusText() << Qt::endl;
    });

    out << "config: " << K20Reporter::configPath() << Qt::endl;
    reporter.setEnabled(true);
    out << "initial: " << reporter.statusText() << Qt::endl;

    QTimer::singleShot(12000, &app, &QCoreApplication::quit);
    return app.exec();
}
