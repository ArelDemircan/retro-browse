#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include <winhttp.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <objbase.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 0x00000800
#endif
#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif

namespace {

constexpr wchar_t kRepoHost[] = L"github.com";
constexpr wchar_t kModernPath[] = L"/ArelDemircan/retro-browse/releases/latest/download/RetroBrowse-Modern-win64.zip";
constexpr wchar_t kLegacyPath[] = L"/ArelDemircan/retro-browse/releases/latest/download/RetroBrowse-Legacy-win64.zip";
constexpr wchar_t kUserAgent[]  = L"RetroBrowse-Online-Installer/0.6";

enum ControlId {
    IDC_RADIO_MODERN = 101,
    IDC_RADIO_LEGACY = 102,
    IDC_CHK_SHORTCUT = 103,
    IDC_CHK_LAUNCH   = 104,
    IDC_PROGRESS     = 105,
    IDC_STATUS       = 106,
    IDC_BTN_INSTALL  = 107,
    IDC_BTN_CANCEL   = 108,
};

constexpr UINT WM_APP_STATUS   = WM_APP + 1;
constexpr UINT WM_APP_PROGRESS = WM_APP + 2;
constexpr UINT WM_APP_DONE     = WM_APP + 3;

struct SystemSpecs {
    DWORD winMajor = 10;
    DWORD winMinor = 0;
    DWORD winBuild = 0;
    double ramGB = 0.0;
    DWORD cpuCores = 1;
    bool recommendModern = true;
    std::wstring osName;
};

struct InstallConfig {
    bool modern = true;
    bool createShortcuts = true;
    bool launchAfter = true;
};

HWND g_hwnd = nullptr;
HWND g_radioModern = nullptr;
HWND g_radioLegacy = nullptr;
HWND g_chkShortcut = nullptr;
HWND g_chkLaunch   = nullptr;
HWND g_progress    = nullptr;
HWND g_status      = nullptr;
HWND g_btnInstall  = nullptr;
HWND g_btnCancel   = nullptr;
HFONT g_fontTitle  = nullptr;
HFONT g_fontBody   = nullptr;
HFONT g_fontBold   = nullptr;

SystemSpecs g_specs;
std::thread g_worker;
std::atomic<bool> g_installing{false};
std::atomic<bool> g_cancel{false};
std::wstring g_installedExe;

void PostStatus(const std::wstring& text) {
    if (!g_hwnd) return;
    auto* copy = new std::wstring(text);
    PostMessageW(g_hwnd, WM_APP_STATUS, 0, reinterpret_cast<LPARAM>(copy));
}

void PostProgress(int percent, bool marquee = false) {
    if (!g_hwnd) return;
    PostMessageW(g_hwnd, WM_APP_PROGRESS, static_cast<WPARAM>(percent), static_cast<LPARAM>(marquee ? 1 : 0));
}

SystemSpecs DetectSystem() {
    SystemSpecs s;

    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        s.ramGB = static_cast<double>(mem.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0);
    }

    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    s.cpuCores = si.dwNumberOfProcessors > 0 ? si.dwNumberOfProcessors : 1;

    using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
        if (fn) {
            RTL_OSVERSIONINFOW rovi{};
            rovi.dwOSVersionInfoSize = sizeof(rovi);
            if (fn(&rovi) == 0) {
                s.winMajor = rovi.dwMajorVersion;
                s.winMinor = rovi.dwMinorVersion;
                s.winBuild = rovi.dwBuildNumber;
            }
        }
    }

    if (s.winMajor >= 10 && s.winBuild >= 22000) {
        s.osName = L"Windows 11";
    } else if (s.winMajor >= 10) {
        s.osName = L"Windows 10";
    } else if (s.winMajor == 6 && s.winMinor == 3) {
        s.osName = L"Windows 8.1";
    } else if (s.winMajor == 6 && s.winMinor == 2) {
        s.osName = L"Windows 8";
    } else if (s.winMajor == 6 && s.winMinor == 1) {
        s.osName = L"Windows 7";
    } else {
        s.osName = L"Windows";
    }

    // Modern surum (Qt6 WebEngine / Chromium): Windows 10+, >= 3.5 GB RAM, >= 2 cekirdek
    s.recommendModern = (s.winMajor >= 10) && (s.ramGB >= 3.5) && (s.cpuCores >= 2);
    return s;
}

bool EnsureDirExists(const std::wstring& dir) {
    if (dir.empty()) return false;
    DWORD attr = GetFileAttributesW(dir.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
        return true;
    }
    size_t pos = dir.find_last_of(L"\\/");
    if (pos != std::wstring::npos && pos > 2) {
        EnsureDirExists(dir.substr(0, pos));
    }
    return CreateDirectoryW(dir.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

bool FileExists(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring GetFolder(int csidl) {
    wchar_t buf[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, csidl, nullptr, SHGFP_TYPE_CURRENT, buf))) {
        return std::wstring(buf);
    }
    return L"";
}

bool DownloadFileHttps(const std::wstring& urlPath, const std::wstring& outFile, std::wstring& errOut) {
    HINTERNET hSession = WinHttpOpen(
        kUserAgent,
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0
    );
    if (!hSession) {
        errOut = L"WinHTTP oturumu a\u00E7\u0131lamad\u0131.";
        return false;
    }

    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(hSession, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    WinHttpSetTimeouts(hSession, 15000, 15000, 30000, 60000);

    HINTERNET hConnect = WinHttpConnect(hSession, kRepoHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        errOut = L"GitHub sunucusuna ba\u011Flan\u0131lamad\u0131.";
        return false;
    }

    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect,
        L"GET",
        urlPath.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE
    );
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        errOut = L"\u0130ndirme iste\u011Fi olu\u015Fturulamad\u0131.";
        return false;
    }

    bool ok = false;
    if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, nullptr)) {

        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(
            hRequest,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &statusCode,
            &statusSize,
            WINHTTP_NO_HEADER_INDEX
        );

        if (statusCode != 200) {
            wchar_t msg[160];
            std::swprintf(msg, 160, L"Sunucu hatas\u0131 (HTTP %lu). GitHub Releases paketini kontrol edin.", statusCode);
            errOut = msg;
        } else {
            uint64_t totalBytes = 0;
            wchar_t clBuf[64]{};
            DWORD clSize = sizeof(clBuf);
            if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, clBuf, &clSize, WINHTTP_NO_HEADER_INDEX)) {
                totalBytes = std::wcstoull(clBuf, nullptr, 10);
            }

            HANDLE hFile = CreateFileW(outFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile == INVALID_HANDLE_VALUE) {
                errOut = L"Ge\u00E7ici dosya olu\u015Fturulamad\u0131.";
            } else {
                std::vector<char> buffer(65536);
                uint64_t downloaded = 0;
                ULONGLONG lastUiTick = 0;
                bool ioError = false;

                while (!g_cancel.load()) {
                    DWORD bytesRead = 0;
                    if (!WinHttpReadData(hRequest, buffer.data(), static_cast<DWORD>(buffer.size()), &bytesRead)) {
                        errOut = L"\u0130ndirme s\u0131ras\u0131nda ba\u011Flant\u0131 koptu.";
                        ioError = true;
                        break;
                    }
                    if (bytesRead == 0) {
                        break;
                    }
                    DWORD written = 0;
                    if (!WriteFile(hFile, buffer.data(), bytesRead, &written, nullptr) || written != bytesRead) {
                        errOut = L"Diske yazma hatas\u0131 (bo\u015F alan kontrol edin).";
                        ioError = true;
                        break;
                    }
                    downloaded += bytesRead;

                    ULONGLONG now = GetTickCount64();
                    if (now - lastUiTick >= 100) {
                        lastUiTick = now;
                        double dlMB = static_cast<double>(downloaded) / (1024.0 * 1024.0);
                        wchar_t line[160];
                        if (totalBytes > 0) {
                            double totMB = static_cast<double>(totalBytes) / (1024.0 * 1024.0);
                            int pct = static_cast<int>((downloaded * 100) / totalBytes);
                            if (pct > 100) pct = 100;
                            PostProgress(pct, false);
                            std::swprintf(line, 160, L"\u0130ndiriliyor: %.1f MB / %.1f MB (%d%%)", dlMB, totMB, pct);
                        } else {
                            PostProgress(0, true);
                            std::swprintf(line, 160, L"\u0130ndiriliyor: %.1f MB...", dlMB);
                        }
                        PostStatus(line);
                    }
                }

                CloseHandle(hFile);

                if (g_cancel.load()) {
                    DeleteFileW(outFile.c_str());
                    errOut = L"Kurulum kullan\u0131c\u0131 taraf\u0131ndan iptal edildi.";
                } else if (!ioError) {
                    PostProgress(100, false);
                    ok = true;
                } else {
                    DeleteFileW(outFile.c_str());
                }
            }
        }
    } else {
        errOut = L"GitHub'dan yan\u0131t al\u0131namad\u0131. \u0130nternet ba\u011Flant\u0131n\u0131z\u0131 kontrol edin.";
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

bool RunHiddenCommand(std::wstring cmdLine) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, &cmdLine[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return exitCode == 0;
}

std::wstring EscapePsSingleQuotes(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c == L'\'') out += L"''";
        else out += c;
    }
    return out;
}

bool ExtractZip(const std::wstring& zipPath, const std::wstring& destDir) {
    EnsureDirExists(destDir);

    // 1) Windows 10/11 dahili tar.exe (cok hizli)
    std::wstring tarCmd = L"tar.exe -xf \"" + zipPath + L"\" -C \"" + destDir + L"\"";
    if (RunHiddenCommand(tarCmd)) {
        return true;
    }

    // 2) Yedek: PowerShell Expand-Archive (Windows 7/8 uyumlu)
    std::wstring psCmd =
        L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \"Expand-Archive -LiteralPath '" +
        EscapePsSingleQuotes(zipPath) + L"' -DestinationPath '" +
        EscapePsSingleQuotes(destDir) + L"' -Force\"";
    return RunHiddenCommand(psCmd);
}

std::wstring FindExecutable(const std::wstring& rootDir, const std::wstring& exeName) {
    std::wstring direct = rootDir + L"\\" + exeName;
    if (FileExists(direct)) return direct;

    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW((rootDir + L"\\*").c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                wcscmp(fd.cFileName, L".") != 0 &&
                wcscmp(fd.cFileName, L"..") != 0) {
                std::wstring nested = rootDir + L"\\" + fd.cFileName + L"\\" + exeName;
                if (FileExists(nested)) {
                    FindClose(hFind);
                    return nested;
                }
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
    return L"";
}

bool CreateShortcut(const std::wstring& lnkPath, const std::wstring& targetExe, const std::wstring& desc) {
    IShellLinkW* psl = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&psl));
    if (FAILED(hr) || !psl) return false;

    psl->SetPath(targetExe.c_str());
    psl->SetDescription(desc.c_str());

    size_t slash = targetExe.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        std::wstring workDir = targetExe.substr(0, slash);
        psl->SetWorkingDirectory(workDir.c_str());
    }

    IPersistFile* ppf = nullptr;
    hr = psl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&ppf));
    bool ok = false;
    if (SUCCEEDED(hr) && ppf) {
        ok = SUCCEEDED(ppf->Save(lnkPath.c_str(), TRUE));
        ppf->Release();
    }
    psl->Release();
    return ok;
}

void RunInstallWorker(InstallConfig cfg) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    const std::wstring urlPath = cfg.modern ? kModernPath : kLegacyPath;
    const std::wstring subDir  = cfg.modern ? L"Modern" : L"Legacy";
    const std::wstring exeName = cfg.modern ? L"retro-browse-modern.exe" : L"retro-browse-legacy.exe";
    const std::wstring appName = cfg.modern ? L"Retro Browse Modern" : L"Retro Browse Legacy";

    wchar_t tempDir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tempDir);
    std::wstring zipPath = std::wstring(tempDir) + (cfg.modern ? L"RetroBrowse-Modern-win64.zip" : L"RetroBrowse-Legacy-win64.zip");

    PostStatus(L"GitHub Releases sunucusuna ba\u011Flan\u0131l\u0131yor...");
    PostProgress(0, true);

    std::wstring err;
    if (!DownloadFileHttps(urlPath, zipPath, err)) {
        PostStatus(L"Hata: " + err);
        PostProgress(0, false);
        CoUninitialize();
        PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
        return;
    }

    std::wstring localApp = GetFolder(CSIDL_LOCAL_APPDATA);
    if (localApp.empty()) {
        DeleteFileW(zipPath.c_str());
        PostStatus(L"Hata: Yerel uygulama klas\u00F6r\u00FC (LocalAppData) bulunamad\u0131.");
        CoUninitialize();
        PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
        return;
    }

    std::wstring installDir = localApp + L"\\RetroBrowse\\" + subDir;
    PostStatus(L"Ar\u015Fiv \u00E7\u0131kar\u0131l\u0131yor: " + installDir);
    PostProgress(0, true);

    bool extracted = ExtractZip(zipPath, installDir);
    DeleteFileW(zipPath.c_str());

    if (!extracted) {
        PostStatus(L"Hata: \u0130ndirilen paket a\u00E7\u0131lamad\u0131.");
        PostProgress(0, false);
        CoUninitialize();
        PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
        return;
    }

    std::wstring exePath = FindExecutable(installDir, exeName);
    if (exePath.empty()) {
        PostStatus(L"Hata: Paket i\u00E7inde " + exeName + L" bulunamad\u0131.");
        PostProgress(0, false);
        CoUninitialize();
        PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
        return;
    }

    g_installedExe = exePath;

    if (cfg.createShortcuts) {
        PostStatus(L"Masa\u00FCst\u00FC ve Ba\u015Flat Men\u00FCs\u00FC k\u0131sayollar\u0131 olu\u015Fturuluyor...");
        std::wstring desktop = GetFolder(CSIDL_DESKTOPDIRECTORY);
        if (!desktop.empty()) {
            CreateShortcut(desktop + L"\\" + appName + L".lnk", exePath, appName);
        }
        std::wstring programs = GetFolder(CSIDL_PROGRAMS);
        if (!programs.empty()) {
            std::wstring menuDir = programs + L"\\Retro Browse";
            EnsureDirExists(menuDir);
            CreateShortcut(menuDir + L"\\" + appName + L".lnk", exePath, appName);
        }
    }

    PostProgress(100, false);
    PostStatus(L"Kurulum tamamland\u0131! (" + appName + L")");

    if (cfg.launchAfter) {
        ShellExecuteW(nullptr, L"open", exePath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    CoUninitialize();
    PostMessageW(g_hwnd, WM_APP_DONE, 1, 0);
}

void SetControlsEnabled(bool enabled) {
    EnableWindow(g_radioModern, enabled);
    EnableWindow(g_radioLegacy, enabled);
    EnableWindow(g_chkShortcut, enabled);
    EnableWindow(g_chkLaunch, enabled);
    EnableWindow(g_btnInstall, enabled);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_fontTitle = CreateFontW(-20, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            g_fontBold  = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            g_fontBody  = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

            auto setFont = [](HWND h, HFONT f) { SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE); };

            HWND hTitle = CreateWindowW(L"STATIC", L"Retro Browse \u00C7evrimi\u00E7i Y\u00FCkleyici",
                                        WS_CHILD | WS_VISIBLE, 20, 16, 480, 28, hwnd, nullptr, nullptr, nullptr);
            setFont(hTitle, g_fontTitle);

            wchar_t specLine[256];
            std::swprintf(
                specLine, 256,
                L"Alg\u0131lanan Sistem: %ls | %.1f GB RAM | %lu \u00C7ekirdek  \u2014  \u00D6nerilen: %ls",
                g_specs.osName.c_str(),
                g_specs.ramGB,
                g_specs.cpuCores,
                g_specs.recommendModern ? L"Modern S\u00FCr\u00FCm" : L"Legacy S\u00FCr\u00FCm"
            );
            HWND hSpec = CreateWindowW(L"STATIC", specLine,
                                       WS_CHILD | WS_VISIBLE, 20, 48, 480, 22, hwnd, nullptr, nullptr, nullptr);
            setFont(hSpec, g_fontBold);

            std::wstring modernText = g_specs.recommendModern
                ? L"Modern S\u00FCr\u00FCm (\u00D6nerilen) \u2014 Chromium / Qt6 WebEngine, tam modern web deste\u011Fi"
                : L"Modern S\u00FCr\u00FCm \u2014 Chromium / Qt6 WebEngine (4 GB+ RAM ve Windows 10+ \u00F6nerilir)";
            std::wstring legacyText = !g_specs.recommendModern
                ? L"Legacy S\u00FCr\u00FCm (\u00D6nerilen) \u2014 Eski PC / D\u00FC\u015F\u00FCk RAM i\u00E7in ultra hafif FLTK motoru"
                : L"Legacy S\u00FCr\u00FCm \u2014 Eski PC / D\u00FC\u015F\u00FCk RAM i\u00E7in ultra hafif FLTK motoru (~5 MB)";

            g_radioModern = CreateWindowW(L"BUTTON", modernText.c_str(),
                                          WS_CHILD | WS_VISIBLE | WS_GROUP | BS_AUTORADIOBUTTON,
                                          24, 84, 476, 24, hwnd, reinterpret_cast<HMENU>(IDC_RADIO_MODERN), nullptr, nullptr);
            g_radioLegacy = CreateWindowW(L"BUTTON", legacyText.c_str(),
                                          WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
                                          24, 114, 476, 24, hwnd, reinterpret_cast<HMENU>(IDC_RADIO_LEGACY), nullptr, nullptr);
            setFont(g_radioModern, g_fontBody);
            setFont(g_radioLegacy, g_fontBody);
            SendMessageW(g_specs.recommendModern ? g_radioModern : g_radioLegacy, BM_SETCHECK, BST_CHECKED, 0);

            g_chkShortcut = CreateWindowW(L"BUTTON", L"Masa\u00FCst\u00FCne ve Ba\u015Flat Men\u00FCs\u00FCne k\u0131sayol olu\u015Ftur",
                                          WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                          24, 156, 460, 22, hwnd, reinterpret_cast<HMENU>(IDC_CHK_SHORTCUT), nullptr, nullptr);
            g_chkLaunch   = CreateWindowW(L"BUTTON", L"Kurulum bitince Retro Browse'u ba\u015Flat",
                                          WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                          24, 184, 460, 22, hwnd, reinterpret_cast<HMENU>(IDC_CHK_LAUNCH), nullptr, nullptr);
            setFont(g_chkShortcut, g_fontBody);
            setFont(g_chkLaunch, g_fontBody);
            SendMessageW(g_chkShortcut, BM_SETCHECK, BST_CHECKED, 0);
            SendMessageW(g_chkLaunch, BM_SETCHECK, BST_CHECKED, 0);

            g_status = CreateWindowW(L"STATIC", L"Haz\u0131r. Kuruluma ba\u015Flamak i\u00E7in \"\u0130ndir ve Kur\" butonuna t\u0131klay\u0131n.",
                                     WS_CHILD | WS_VISIBLE, 20, 224, 480, 22, hwnd, reinterpret_cast<HMENU>(IDC_STATUS), nullptr, nullptr);
            setFont(g_status, g_fontBody);

            g_progress = CreateWindowW(PROGRESS_CLASSW, nullptr,
                                       WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                                       20, 250, 480, 22, hwnd, reinterpret_cast<HMENU>(IDC_PROGRESS), nullptr, nullptr);
            SendMessageW(g_progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

            g_btnInstall = CreateWindowW(L"BUTTON", L"\u0130ndir ve Kur",
                                         WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                         270, 288, 120, 32, hwnd, reinterpret_cast<HMENU>(IDC_BTN_INSTALL), nullptr, nullptr);
            g_btnCancel  = CreateWindowW(L"BUTTON", L"\u0130ptal",
                                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                         400, 288, 100, 32, hwnd, reinterpret_cast<HMENU>(IDC_BTN_CANCEL), nullptr, nullptr);
            setFont(g_btnInstall, g_fontBold);
            setFont(g_btnCancel, g_fontBody);
            return 0;
        }

        case WM_COMMAND: {
            const int id = LOWORD(wParam);
            if (id == IDC_BTN_INSTALL && !g_installing.load()) {
                if (g_worker.joinable()) g_worker.join();
                g_cancel.store(false);
                g_installing.store(true);
                SetControlsEnabled(false);

                InstallConfig cfg;
                cfg.modern = (SendMessageW(g_radioModern, BM_GETCHECK, 0, 0) == BST_CHECKED);
                cfg.createShortcuts = (SendMessageW(g_chkShortcut, BM_GETCHECK, 0, 0) == BST_CHECKED);
                cfg.launchAfter = (SendMessageW(g_chkLaunch, BM_GETCHECK, 0, 0) == BST_CHECKED);

                g_worker = std::thread(RunInstallWorker, cfg);
            } else if (id == IDC_BTN_CANCEL) {
                if (g_installing.load()) {
                    g_cancel.store(true);
                    SetWindowTextW(g_status, L"\u0130ptal ediliyor...");
                } else {
                    DestroyWindow(hwnd);
                }
            }
            return 0;
        }

        case WM_APP_STATUS: {
            auto* text = reinterpret_cast<std::wstring*>(lParam);
            if (text) {
                SetWindowTextW(g_status, text->c_str());
                delete text;
            }
            return 0;
        }

        case WM_APP_PROGRESS: {
            const bool marquee = (lParam != 0);
            LONG_PTR style = GetWindowLongPtrW(g_progress, GWL_STYLE);
            if (marquee) {
                if (!(style & PBS_MARQUEE)) {
                    SetWindowLongPtrW(g_progress, GWL_STYLE, style | PBS_MARQUEE);
                    SendMessageW(g_progress, PBM_SETMARQUEE, TRUE, 30);
                }
            } else {
                if (style & PBS_MARQUEE) {
                    SendMessageW(g_progress, PBM_SETMARQUEE, FALSE, 0);
                    SetWindowLongPtrW(g_progress, GWL_STYLE, style & ~PBS_MARQUEE);
                }
                SendMessageW(g_progress, PBM_SETPOS, wParam, 0);
            }
            return 0;
        }

        case WM_APP_DONE: {
            g_installing.store(false);
            if (wParam == 1) {
                SetWindowTextW(g_btnCancel, L"Kapat");
                EnableWindow(g_btnCancel, TRUE);
            } else {
                SetControlsEnabled(true);
            }
            return 0;
        }

        case WM_CLOSE: {
            if (g_installing.load()) {
                g_cancel.store(true);
            }
            DestroyWindow(hwnd);
            return 0;
        }

        case WM_DESTROY: {
            g_cancel.store(true);
            if (g_worker.joinable()) g_worker.join();
            if (g_fontTitle) DeleteObject(g_fontTitle);
            if (g_fontBold)  DeleteObject(g_fontBold);
            if (g_fontBody)  DeleteObject(g_fontBody);
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int nCmdShow) {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    g_specs = DetectSystem();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"RetroBrowseOnlineInstallerClass";
    RegisterClassExW(&wc);

    const int winW = 536;
    const int winH = 372;
    const int screenW = GetSystemMetrics(SM_CXSCREEN);
    const int screenH = GetSystemMetrics(SM_CYSCREEN);

    g_hwnd = CreateWindowExW(
        0,
        wc.lpszClassName,
        L"Retro Browse Y\u00FCkleyici",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        (screenW - winW) / 2,
        (screenH - winH) / 2,
        winW,
        winH,
        nullptr,
        nullptr,
        hInst,
        nullptr
    );

    if (!g_hwnd) return 1;

    ShowWindow(g_hwnd, nCmdShow);
    UpdateWindow(g_hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}
