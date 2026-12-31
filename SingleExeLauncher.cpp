#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <fstream>
#include <vector>
#include <string>
#include <filesystem>
#include <cstring>
#include <sstream>

namespace fs = std::filesystem;

static constexpr char kMagic[] = {'V', 'A', 'S', '1'};

static void showError(const wchar_t *msg)
{
    MessageBoxW(nullptr, msg, L"Relay", MB_OK | MB_ICONERROR);
}

static fs::path installDir()
{
    wchar_t buf[MAX_PATH] = {};
    SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, buf);
    return fs::path(buf) / L"Relay";
}

static fs::path tempZipPath()
{
    wchar_t buf[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, buf);
    return fs::path(buf) / L"Relay_payload.zip";
}

static bool readPayload(const fs::path &self, std::vector<char> &zip, uint64_t &zipSize)
{
    std::ifstream in(self, std::ios::binary | std::ios::ate);
    if (!in)
        return false;

    const auto fileSize = static_cast<uint64_t>(in.tellg());
    if (fileSize < 12)
        return false;

    in.seekg(static_cast<std::streamoff>(fileSize - 4));
    char magic[4] = {};
    in.read(magic, 4);
    if (std::memcmp(magic, kMagic, 4) != 0)
        return false;

    in.seekg(static_cast<std::streamoff>(fileSize - 12));
    in.read(reinterpret_cast<char *>(&zipSize), sizeof(zipSize));
    if (zipSize == 0 || fileSize < zipSize + 12)
        return false;

    const uint64_t zipOffset = fileSize - 12 - zipSize;
    in.seekg(static_cast<std::streamoff>(zipOffset));
    zip.resize(static_cast<size_t>(zipSize));
    in.read(zip.data(), static_cast<std::streamsize>(zipSize));
    return static_cast<uint64_t>(in.gcount()) == zipSize;
}

static bool runHidden(const std::wstring &app, const std::wstring &args)
{
    std::wstring cmd = L"\"" + app + L"\" " + args;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    if (!CreateProcessW(app.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return false;

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return code == 0;
}

static bool extractZip(const fs::path &zipPath, const fs::path &dest)
{
    std::error_code ec;
    fs::create_directories(dest, ec);

    wchar_t sysDir[MAX_PATH] = {};
    GetSystemDirectoryW(sysDir, MAX_PATH);
    const fs::path tarPath = fs::path(sysDir) / L"tar.exe";

    if (fs::exists(tarPath)) {
        const std::wstring args = L"-xf \"" + zipPath.wstring() + L"\" -C \"" + dest.wstring() + L"\"";
        if (runHidden(tarPath.wstring(), args))
            return true;
    }

    // Fallback: PowerShell Expand-Archive
    const fs::path psPath = fs::path(sysDir) / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe";
    if (!fs::exists(psPath))
        return false;

    const std::wstring args =
        L"-NoProfile -ExecutionPolicy Bypass -Command \"Expand-Archive -LiteralPath '"
        + zipPath.wstring() + L"' -DestinationPath '" + dest.wstring() + L"' -Force\"";
    return runHidden(psPath.wstring(), args);
}

static bool launchApp(const fs::path &appPath)
{
    // 主程序带 requireAdministrator manifest。未提权的 Launcher 用 CreateProcessW
    // 启动会失败并报 ERROR_ELEVATION_REQUIRED(740)，必须用 ShellExecuteExW 的
    // "runas" 动词触发 UAC，否则单文件版无法启动。
    const std::wstring file = appPath.wstring();
    const std::wstring dir = appPath.parent_path().wstring();
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"runas";
    sei.lpFile = file.c_str();
    sei.lpDirectory = dir.c_str();
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
    wchar_t self[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, self, MAX_PATH)) {
        showError(L"无法定位程序自身路径。");
        return 1;
    }

    std::vector<char> zip;
    uint64_t zipSize = 0;
    if (!readPayload(self, zip, zipSize)) {
        showError(L"安装包数据损坏或格式不正确。");
        return 2;
    }

    const fs::path dir = installDir();
    const fs::path appPath = dir / L"Relay.exe";
    const fs::path marker = dir / L".payload_size";
    const fs::path zipPath = tempZipPath();

    bool needExtract = !fs::exists(appPath);
    if (!needExtract && fs::exists(marker)) {
        std::ifstream m(marker, std::ios::binary);
        uint64_t saved = 0;
        m.read(reinterpret_cast<char *>(&saved), sizeof(saved));
        if (saved != zipSize)
            needExtract = true;
    } else if (!needExtract) {
        needExtract = true;
    }

    if (needExtract) {
        {
            std::ofstream out(zipPath, std::ios::binary | std::ios::trunc);
            if (!out) {
                showError(L"无法写入临时解压文件。");
                return 3;
            }
            out.write(zip.data(), static_cast<std::streamsize>(zip.size()));
            if (!out.good()) {
                showError(L"写入临时解压文件失败。");
                return 3;
            }
        }

        if (!extractZip(zipPath, dir)) {
            showError(L"解压失败。请确认系统存在 tar.exe，或手动解压便携包。");
            std::error_code ec;
            fs::remove(zipPath, ec);
            return 3;
        }
        std::error_code ec;
        fs::remove(zipPath, ec);

        if (!fs::exists(appPath)) {
            showError(L"解压完成但未找到主程序。");
            return 3;
        }

        std::ofstream m(marker, std::ios::binary | std::ios::trunc);
        m.write(reinterpret_cast<const char *>(&zipSize), sizeof(zipSize));
    }

    if (!launchApp(appPath)) {
        showError(L"无法启动主程序。");
        return 4;
    }
    return 0;
}
