#ifndef ADMINUTILS_H
#define ADMINUTILS_H

#include <QString>

namespace AdminUtils {

// 当前进程是否已具备管理员权限（提权后的令牌）
bool isRunningAsAdmin();

// 以管理员身份重新启动本程序（触发 UAC 确认）。
// 返回 true 表示新进程已成功拉起，调用方应关闭当前实例；
// 返回 false 时 error 给出原因（如用户取消 UAC）。
bool relaunchElevated(const QString &extraArgs = QString(), QString *error = nullptr);

} // namespace AdminUtils

#endif // ADMINUTILS_H
