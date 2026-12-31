#include <QApplication>
#include "network/AdminUtils.h"
#include "app/MainWindow.h"
#include "app/TrayIcon.h"
#include "core/SettingsManager.h"
#include <QStyleFactory>
#include <QFile>
#include <QIcon>
#include <QLocalServer>
#include <QLocalSocket>
#include <QDir>
#include <QDateTime>
#include <QMutex>
#include <QTextStream>

namespace {

const QString kServerName = QStringLiteral("Relay");

// 界面日志落到 %LOCALAPPDATA%\Relay\relay.log，方便排查网卡/WiFi 流程问题
void relayMessageHandler(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
{
    Q_UNUSED(ctx);
    static QMutex mutex;
    QMutexLocker locker(&mutex);
    const QString dir = qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/Relay");
    QDir().mkpath(dir);
    QFile file(dir + QStringLiteral("/relay.log"));
    if (!file.open(QIODevice::Append | QIODevice::Text))
        return;
    const char *level = "INFO";
    switch (type) {
    case QtDebugMsg: level = "DEBUG"; break;
    case QtWarningMsg: level = "WARN"; break;
    case QtCriticalMsg: level = "CRIT"; break;
    case QtFatalMsg: level = "FATAL"; break;
    default: break;
    }
    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    out << QDateTime::currentDateTime().toString(QStringLiteral("MM-dd HH:mm:ss"))
        << " [" << level << "] " << msg << "\n";
}

bool activateExistingInstance()
{
    QLocalSocket socket;
    socket.connectToServer(kServerName);
    if (!socket.waitForConnected(500))
        return false;

    socket.write("show");
    socket.waitForBytesWritten(500);
    return true;
}

} // namespace

int main(int argc, char *argv[])
{
    qInstallMessageHandler(relayMessageHandler);

    QApplication app(argc, argv);
    app.setApplicationName("Relay");
    app.setOrganizationName("Relay");
    app.setQuitOnLastWindowClosed(false);

    const bool forceShow = app.arguments().contains("--show");

    int startPage = 0;
    const int tabIndex = app.arguments().indexOf(QStringLiteral("--tab"));
    if (tabIndex >= 0 && tabIndex + 1 < app.arguments().size())
        startPage = app.arguments().at(tabIndex + 1).toInt();

    if (activateExistingInstance())
        return 0;

    QLocalServer server;
    if (!server.listen(kServerName)) {
        QLocalServer::removeServer(kServerName);
        server.listen(kServerName);
    }

    QIcon appIcon(QStringLiteral(":/ui/relay.png"));
    if (appIcon.isNull())
        appIcon = app.style()->standardIcon(QStyle::SP_MediaVolume);
    app.setWindowIcon(appIcon);
    app.setStyle(QStyleFactory::create("Fusion"));

    QFile styleFile(":/ui/style.qss");
    if (styleFile.open(QFile::ReadOnly))
        app.setStyleSheet(styleFile.readAll());

    SettingsManager settings;
    MainWindow window;
    TrayIcon tray(&window);

    QObject::connect(&window, &MainWindow::k20StatusChanged, &tray, &TrayIcon::setK20Status);
    tray.setK20Status(window.k20StatusText());

    QObject::connect(&server, &QLocalServer::newConnection, [&server, &window]() {
        QLocalSocket *client = server.nextPendingConnection();
        if (!client)
            return;
        client->waitForReadyRead(200);
        client->deleteLater();
        window.show();
        window.raise();
        window.activateWindow();
    });

    // 退出时恢复可能被禁用的网卡，避免留下断网状态
    QObject::connect(&app, &QApplication::aboutToQuit, &window, &MainWindow::restoreNetworkAdapter);

    // 软件内提权：先释放单实例服务，再以管理员身份重启自身
    QObject::connect(&window, &MainWindow::elevationRequested, &app, [&]() {
        server.close();
        QLocalServer::removeServer(kServerName);
        QString error;
        if (AdminUtils::relaunchElevated(QStringLiteral("--show"), &error)) {
            app.quit();
            return;
        }
        // 用户取消 UAC 或启动失败：恢复单实例服务并提示
        if (!server.listen(kServerName)) {
            QLocalServer::removeServer(kServerName);
            server.listen(kServerName);
        }
        window.notifyElevationFailed(error);
    });

    tray.show();

    window.setActivePage(startPage);

    if (forceShow || !settings.silentStart())
        window.show();

    return app.exec();
}
