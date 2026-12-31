#include "AdminUtils.h"

#include <QCoreApplication>
#include <QDir>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace AdminUtils {

bool isRunningAsAdmin()
{
#ifdef Q_OS_WIN
    // 1) 是否属于内置管理员组
    BOOL isAdmin = FALSE;
    PSID adminGroup = nullptr;
    SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
    if (AllocateAndInitializeSid(&ntAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                 DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0,
                                 &adminGroup)) {
        CheckTokenMembership(nullptr, adminGroup, &isAdmin);
        FreeSid(adminGroup);
    }
    if (isAdmin)
        return true;

    // 2) UAC 批准模式下组成员身份可能被过滤，补充检查令牌提升状态
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        TOKEN_ELEVATION elevation{};
        DWORD size = sizeof(elevation);
        if (GetTokenInformation(token, TokenElevation, &elevation, size, &size))
            isAdmin = elevation.TokenIsElevated != 0;
        CloseHandle(token);
    }
    return isAdmin != FALSE;
#else
    return true;
#endif
}

bool relaunchElevated(const QString &extraArgs, QString *error)
{
#ifdef Q_OS_WIN
    const QString exe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    const std::wstring file = exe.toStdWString();
    const std::wstring args = extraArgs.toStdWString();

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = file.c_str();
    sei.lpParameters = args.empty() ? nullptr : args.c_str();
    sei.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&sei)) {
        const DWORD code = GetLastError();
        if (error) {
            *error = (code == ERROR_CANCELLED)
                         ? QStringLiteral("已取消管理员授权（UAC）")
                         : QStringLiteral("无法以管理员身份启动（错误码 %1）").arg(code);
        }
        return false;
    }
    if (sei.hProcess)
        CloseHandle(sei.hProcess);
    if (error) error->clear();
    return true;
#else
    Q_UNUSED(extraArgs);
    if (error) *error = QStringLiteral("当前平台无需提权");
    return true;
#endif
}

} // namespace AdminUtils
