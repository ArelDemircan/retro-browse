#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include <bcrypt.h>
#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

namespace fs = std::filesystem;

namespace {

constexpr const wchar_t* kReleaseBase =
    L"https://github.com/ArelDemircan/retro-browse/releases/latest/download/";
constexpr const wchar_t* kModernAsset = L"RetroBrowse-Modern-win64.zip";
constexpr const wchar_t* kLegacyAsset = L"RetroBrowse-Legacy-win64.zip";
constexpr const wchar_t* kSumsAsset   = L"SHA256SUMS.txt";

constexpr int kIdRadioModern = 101;
constexpr int kIdRadioLegacy = 102;
constexpr int kIdChkLaunch   = 103;
constexpr int kIdBtnInstall  = 104;
constexpr int kIdBtnCancel   = 105;

constexpr UINT WM_APP_PROGRESS = WM_APP + 1;
constexpr UINT WM_APP_STATUS   = WM_APP + 2;
constexpr UINT WM_APP_DONE     = WM_APP + 3;

struct AppUi {
    HWND hwnd = nullptr;
    HWND radioModern = nullptr;
    HWND radioLegacy = nullptr;
    HWND chkLaunch = nullptr;
    HWND lblStatus = nullptr;
    HWND progress = nullptr;
    HWND btnInstall = nullptr;
    HWND btnCancel = nullptr;
    std::atomic<bool> installing{false};
    std::atomic<bool> cancelRequested{false};
    bool recommendModern = true;
} g_ui;

void PostStatus(const std::wstring& msg) {
    auto* copy = new std::wstring(msg);
    PostMessageW(g_ui.hwnd, WM_APP_STATUS, 0, reinterpret_cast<LPARAM>(copy));
}

void PostProgress(int pct) {
    PostMessageW(g_ui.hwnd, WM_APP_PROGRESS, static_cast<WPARAM>(pct), 0);
}

void PostDone(bool ok, const std::wstring& msg) {
    auto* copy = new std::wstring(msg);
    PostMessageW(g_ui.hwnd, WM_APP_DONE, ok ? 1 : 0, reinterpret_cast<LPARAM>(copy));
}

struct SystemSpecs {
    double ramGB = 0.0;
    DWORD cpuCores = 1;
    bool recommendModern = true;
};

SystemSpecs DetectSystem() {
    SystemSpecs s;
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        s.ramGB = static_cast<double>(ms.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0);
    }
    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);
    s.cpuCores = si.dwNumberOfProcessors > 0 ? si.dwNumberOfProcessors : 1;
    s.recommendModern = (s.ramGB >= 3.5 && s.cpuCores >= 2);
    return s;
}

std::wstring GetSystemDirPath() {
    wchar_t buf[MAX_PATH]{};
    UINT len = GetSystemDirectoryW(buf, MAX_PATH);
    return (len > 0 && len < MAX_PATH) ? std::wstring(buf, len) : L"C:\\Windows\\System32";
}

bool WinHttpFetchToFile(const std::wstring& url, const fs::path& destPath, bool reportProgress, std::wstring& errOut) {
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;

    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
        errOut = L"Geçersiz indirme adresi.";
        return false;
    }

    HINTERNET hSession = WinHttpOpen(L"RetroBrowseInstaller/0.8.1",
                                     WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) { errOut = L"WinHTTP oturumu açılamadı."; return false; }

    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hSession, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

    HINTERNET hConnect = WinHttpConnect(hSession, host, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        errOut = L"Sunucuya bağlanılamadı.";
        return false;
    }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path, nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        errOut = L"HTTP isteği oluşturulamadı.";
        return false;
    }

    bool ok = false;
    if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, nullptr)) {

        DWORD statusCode = 0, statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
        if (statusCode != 200) {
            errOut = L"Sunucu hatası (HTTP " + std::to_wstring(statusCode) + L").";
        } else {
            ULONGLONG totalLen = 0;
            wchar_t clBuf[64]{};
            DWORD clSize = sizeof(clBuf);
            if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH,
                                    WINHTTP_HEADER_NAME_BY_INDEX, clBuf, &clSize, WINHTTP_NO_HEADER_INDEX)) {
                totalLen = _wcstoui64(clBuf, nullptr, 10);
            }

            std::ofstream out(destPath, std::ios::binary | std::ios::trunc);
            if (!out) {
                errOut = L"Geçici dosya yazılamadı.";
            } else {
                std::vector<char> buf(65536);
                ULONGLONG downloaded = 0;
                ok = true;
                while (true) {
                    if (g_ui.cancelRequested.load()) {
                        errOut = L"Kurulum kullanıcı tarafından iptal edildi.";
                        ok = false;
                        break;
                    }
                    DWORD avail = 0;
                    if (!WinHttpQueryDataAvailable(hRequest, &avail)) { ok = false; errOut = L"Veri okuma hatası."; break; }
                    if (avail == 0) break;
                    DWORD toRead = (std::min)(avail, static_cast<DWORD>(buf.size()));
                    DWORD readBytes = 0;
                    if (!WinHttpReadData(hRequest, buf.data(), toRead, &readBytes)) { ok = false; errOut = L"İndirme kesildi."; break; }
                    if (readBytes == 0) break;
                    out.write(buf.data(), readBytes);
                    downloaded += readBytes;
                    if (reportProgress && totalLen > 0) {
                        int pct = static_cast<int>((downloaded * 100ULL) / totalLen);
                        PostProgress((std::min)(100, pct));
                        std::wostringstream ss;
                        ss << std::fixed << std::setprecision(1)
                           << L"İndiriliyor: " << (downloaded / (1024.0 * 1024.0))
                           << L" MB / " << (totalLen / (1024.0 * 1024.0)) << L" MB (" << pct << L"%)";
                        PostStatus(ss.str());
                    }
                }
                out.close();
            }
        }
    } else {
        errOut = L"GitHub Releases bağlantısı başarısız oldu.";
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

std::string ComputeFileSHA256Hex(const fs::path& filePath) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return "";

    DWORD hashObjLen = 0, cbData = 0, hashLen = 0;
    BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&hashObjLen), sizeof(hashObjLen), &cbData, 0);
    BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &cbData, 0);

    std::vector<UCHAR> hashObj(hashObjLen), digest(hashLen);
    std::string hexOut;
    if (BCryptCreateHash(hAlg, &hHash, hashObj.data(), hashObjLen, nullptr, 0, 0) == 0) {
        std::ifstream in(filePath, std::ios::binary);
        std::vector<char> buf(65536);
        bool readOk = static_cast<bool>(in);
        while (in) {
            in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
            std::streamsize got = in.gcount();
            if (got > 0) {
                if (BCryptHashData(hHash, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(got), 0) != 0) {
                    readOk = false;
                    break;
                }
            }
        }
        if (readOk && BCryptFinishHash(hHash, digest.data(), hashLen, 0) == 0) {
            std::ostringstream oss;
            oss << std::hex << std::setfill('0');
            for (UCHAR b : digest) oss << std::setw(2) << static_cast<int>(b);
            hexOut = oss.str();
        }
        BCryptDestroyHash(hHash);
    }
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return hexOut;
}

std::string FindExpectedSha256(const fs::path& sumsPath, const std::string& assetName) {
    std::ifstream f(sumsPath);
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream iss(line);
        std::string hash, fname;
        if (!(iss >> hash >> fname)) continue;
        if (!fname.empty() && fname[0] == '*') fname.erase(0, 1);
        if (fname == assetName && hash.size() == 64) {
            std::transform(hash.begin(), hash.end(), hash.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return hash;
        }
    }
    return "";
}

// Yalnizca System32 icindeki tam yollu tar.exe ile arsiv acma (EXE hijacking onlemi)
bool ExtractZipSecure(const fs::path& zipPath, const fs::path& destDir) {
    std::wstring tarExe = GetSystemDirPath() + L"\\tar.exe";
    std::wstring cmdLine = L"\"" + tarExe + L"\" -xf \"" + zipPath.wstring() + L"\" -C \"" + destDir.wstring() + L"\"";
    std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};

    if (!CreateProcessW(tarExe.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return exitCode == 0;
}

void CreateShortcut(const fs::path& targetExe, const fs::path& lnkPath, const std::wstring& desc) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return;
    IShellLinkW* psl = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                   reinterpret_cast<void**>(&psl)))) {
        psl->SetPath(targetExe.wstring().c_str());
        psl->SetWorkingDirectory(targetExe.parent_path().wstring().c_str());
        psl->SetDescription(desc.c_str());
        IPersistFile* ppf = nullptr;
        if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&ppf)))) {
            ppf->Save(lnkPath.wstring().c_str(), TRUE);
            ppf->Release();
        }
        psl->Release();
    }
    CoUninitialize();
}

fs::path FindExeRecursive(const fs::path& root, const std::wstring& exeName) {
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
        if (entry.is_regular_file(ec) && entry.path().filename().wstring() == exeName) {
            return entry.path();
        }
    }
    return {};
}

void RunInstallWorker(bool chooseModern, bool launchAfter) {
    std::error_code ec;
    wchar_t tmpRoot[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmpRoot);
    fs::path tmpDir = fs::path(tmpRoot) / (L"RetroBrowseSetup-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    fs::create_directories(tmpDir, ec);

    const std::wstring assetW = chooseModern ? kModernAsset : kLegacyAsset;
    const std::string  assetA = chooseModern ? "RetroBrowse-Modern-win64.zip" : "RetroBrowse-Legacy-win64.zip";
    const fs::path sumsPath = tmpDir / kSumsAsset;
    const fs::path zipPath  = tmpDir / assetW;

    std::wstring err;
    PostStatus(L"SHA-256 doğrulama listesi indiriliyor...");
    if (!WinHttpFetchToFile(std::wstring(kReleaseBase) + kSumsAsset, sumsPath, false, err)) {
        fs::remove_all(tmpDir, ec);
        PostDone(false, L"SHA256SUMS.txt indirilemedi: " + err);
        return;
    }

    std::string expectedHash = FindExpectedSha256(sumsPath, assetA);
    if (expectedHash.empty()) {
        fs::remove_all(tmpDir, ec);
        PostDone(false, L"SHA256SUMS.txt içinde paket özeti bulunamadı.");
        return;
    }

    PostStatus(L"Paket indiriliyor...");
    if (!WinHttpFetchToFile(std::wstring(kReleaseBase) + assetW, zipPath, true, err)) {
        fs::remove_all(tmpDir, ec);
        PostDone(false, err);
        return;
    }

    PostStatus(L"SHA-256 bütünlük doğrulaması yapılıyor...");
    std::string actualHash = ComputeFileSHA256Hex(zipPath);
    if (actualHash.empty() || actualHash != expectedHash) {
        fs::remove_all(tmpDir, ec);
        PostDone(false, L"SHA-256 doğrulaması başarısız! Dosya bozuk veya değiştirilmiş olabilir.");
        return;
    }

    PWSTR localAppData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) || !localAppData) {
        fs::remove_all(tmpDir, ec);
        PostDone(false, L"LocalAppData klasörü bulunamadı.");
        return;
    }
    fs::path installDir = fs::path(localAppData) / L"RetroBrowse" / (chooseModern ? L"modern" : L"legacy");
    CoTaskMemFree(localAppData);

    PostStatus(L"Arşiv çıkarılıyor...");
    fs::remove_all(installDir, ec);
    fs::create_directories(installDir, ec);

    if (!ExtractZipSecure(zipPath, installDir)) {
        fs::remove_all(tmpDir, ec);
        PostDone(false, L"Arşiv açılamadı (System32\\tar.exe).");
        return;
    }
    fs::remove_all(tmpDir, ec);

    std::wstring exeName = chooseModern ? L"retro-browse-modern.exe" : L"retro-browse-legacy.exe";
    fs::path exePath = FindExeRecursive(installDir, exeName);
    if (exePath.empty()) {
        PostDone(false, L"Kurulan arşiv içinde " + exeName + L" bulunamadı.");
        return;
    }

    PWSTR desktopPath = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktopPath)) && desktopPath) {
        fs::path lnk = fs::path(desktopPath) / (chooseModern ? L"Retro Browse.lnk" : L"Retro Browse Legacy.lnk");
        CreateShortcut(exePath, lnk, L"Retro Browse");
        CoTaskMemFree(desktopPath);
    }

    PostProgress(100);
    if (launchAfter) {
        ShellExecuteW(nullptr, L"open", exePath.wstring().c_str(), nullptr,
                      exePath.parent_path().wstring().c_str(), SW_SHOWNORMAL);
    }
    PostDone(true, L"Kurulum tamamlandı ve doğrulandı!\nKonum: " + installDir.wstring());
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        HFONT hTitleFont = CreateFontW(22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                       DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        HFONT hFont = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");

        SystemSpecs specs = DetectSystem();
        g_ui.recommendModern = specs.recommendModern;

        HWND lblTitle = CreateWindowW(L"STATIC", L"Retro Browse Çevrimiçi Yükleyici",
                                      WS_VISIBLE | WS_CHILD, 20, 16, 480, 28, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(lblTitle, WM_SETFONT, reinterpret_cast<WPARAM>(hTitleFont), TRUE);

        std::wostringstream ss;
        ss << std::fixed << std::setprecision(1)
           << L"Algılanan Sistem: " << specs.ramGB << L" GB RAM | " << specs.cpuCores
           << L" Çekirdek — Önerilen: " << (specs.recommendModern ? L"Modern Sürüm" : L"Legacy Sürüm");
        HWND lblSpec = CreateWindowW(L"STATIC", ss.str().c_str(),
                                     WS_VISIBLE | WS_CHILD, 20, 50, 480, 20, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(lblSpec, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);

        g_ui.radioModern = CreateWindowW(L"BUTTON",
            specs.recommendModern ? L"Modern Sürüm (Önerilen) — Qt6 WebEngine" : L"Modern Sürüm — Qt6 WebEngine (4 GB+ RAM önerilir)",
            WS_VISIBLE | WS_CHILD | BS_AUTORADIOBUTTON | WS_GROUP,
            24, 84, 470, 24, hwnd, reinterpret_cast<HMENU>(kIdRadioModern), nullptr, nullptr);
        g_ui.radioLegacy = CreateWindowW(L"BUTTON",
            !specs.recommendModern ? L"Legacy Sürüm (Önerilen) — Eski PC / düşük RAM" : L"Legacy Sürüm — Eski PC / düşük RAM (FLTK)",
            WS_VISIBLE | WS_CHILD | BS_AUTORADIOBUTTON,
            24, 114, 470, 24, hwnd, reinterpret_cast<HMENU>(kIdRadioLegacy), nullptr, nullptr);

        SendMessageW(g_ui.radioModern, BM_SETCHECK, specs.recommendModern ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(g_ui.radioLegacy, BM_SETCHECK, specs.recommendModern ? BST_UNCHECKED : BST_CHECKED, 0);

        g_ui.chkLaunch = CreateWindowW(L"BUTTON", L"Kurulum bitince Retro Browse'u başlat",
            WS_VISIBLE | WS_CHILD | BS_AUTOCHECKBOX,
            24, 150, 380, 24, hwnd, reinterpret_cast<HMENU>(kIdChkLaunch), nullptr, nullptr);
        SendMessageW(g_ui.chkLaunch, BM_SETCHECK, BST_CHECKED, 0);

        g_ui.lblStatus = CreateWindowW(L"STATIC", L"Hazır. Başlamak için \"İndir ve Kur\" butonuna tıklayın.",
            WS_VISIBLE | WS_CHILD, 20, 188, 480, 22, hwnd, nullptr, nullptr, nullptr);

        g_ui.progress = CreateWindowExW(0, PROGRESS_CLASSW, nullptr,
            WS_VISIBLE | WS_CHILD | PBS_SMOOTH, 20, 214, 480, 22, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(g_ui.progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

        g_ui.btnInstall = CreateWindowW(L"BUTTON", L"İndir ve Kur",
            WS_VISIBLE | WS_CHILD | BS_DEFPUSHBUTTON,
            280, 254, 110, 30, hwnd, reinterpret_cast<HMENU>(kIdBtnInstall), nullptr, nullptr);
        g_ui.btnCancel = CreateWindowW(L"BUTTON", L"İptal",
            WS_VISIBLE | WS_CHILD,
            400, 254, 100, 30, hwnd, reinterpret_cast<HMENU>(kIdBtnCancel), nullptr, nullptr);

        for (HWND h : {g_ui.radioModern, g_ui.radioLegacy, g_ui.chkLaunch, g_ui.lblStatus, g_ui.btnInstall, g_ui.btnCancel}) {
            SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);
        }
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == kIdBtnInstall && !g_ui.installing.load()) {
            g_ui.installing = true;
            g_ui.cancelRequested = false;
            bool modern = (SendMessageW(g_ui.radioModern, BM_GETCHECK, 0, 0) == BST_CHECKED);
            bool launch = (SendMessageW(g_ui.chkLaunch, BM_GETCHECK, 0, 0) == BST_CHECKED);
            EnableWindow(g_ui.radioModern, FALSE);
            EnableWindow(g_ui.radioLegacy, FALSE);
            EnableWindow(g_ui.chkLaunch, FALSE);
            EnableWindow(g_ui.btnInstall, FALSE);
            std::thread(RunInstallWorker, modern, launch).detach();
        } else if (id == kIdBtnCancel) {
            if (g_ui.installing.load()) {
                g_ui.cancelRequested = true;
                SetWindowTextW(g_ui.lblStatus, L"İptal ediliyor...");
            } else {
                DestroyWindow(hwnd);
            }
        }
        return 0;
    }
    case WM_APP_PROGRESS:
        SendMessageW(g_ui.progress, PBM_SETPOS, wp, 0);
        return 0;
    case WM_APP_STATUS: {
        auto* s = reinterpret_cast<std::wstring*>(lp);
        if (s) { SetWindowTextW(g_ui.lblStatus, s->c_str()); delete s; }
        return 0;
    }
    case WM_APP_DONE: {
        auto* s = reinterpret_cast<std::wstring*>(lp);
        g_ui.installing = false;
        if (wp == 1) {
            SetWindowTextW(g_ui.lblStatus, L"Kurulum tamamlandı ve doğrulandı!");
            SetWindowTextW(g_ui.btnCancel, L"Kapat");
            if (s) MessageBoxW(hwnd, s->c_str(), L"Retro Browse Yükleyici", MB_OK | MB_ICONINFORMATION);
        } else {
            EnableWindow(g_ui.radioModern, TRUE);
            EnableWindow(g_ui.radioLegacy, TRUE);
            EnableWindow(g_ui.chkLaunch, TRUE);
            EnableWindow(g_ui.btnInstall, TRUE);
            SendMessageW(g_ui.progress, PBM_SETPOS, 0, 0);
            if (s) {
                SetWindowTextW(g_ui.lblStatus, (L"Hata: " + *s).c_str());
                MessageBoxW(hwnd, s->c_str(), L"Retro Browse Yükleyici", MB_OK | MB_ICONERROR);
            }
        }
        delete s;
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&icc);

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"RetroBrowseOnlineInstaller";
    RegisterClassW(&wc);

    g_ui.hwnd = CreateWindowExW(
        0, wc.lpszClassName, L"Retro Browse Yükleyici",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 536, 336,
        nullptr, nullptr, hInst, nullptr
    );
    ShowWindow(g_ui.hwnd, nCmdShow);
    UpdateWindow(g_ui.hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
