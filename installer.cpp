#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

const std::string kModernUrl =
    "https://github.com/ArelDemircan/retro-browse/releases/latest/download/RetroBrowse-Modern-linux-x86_64.tar.gz";
const std::string kLegacyUrl =
    "https://github.com/ArelDemircan/retro-browse/releases/latest/download/RetroBrowse-Legacy-linux-x86_64.tar.gz";

struct SystemSpecs {
    double ramGB = 0.0;
    long cpuCores = 1;
    bool recommendModern = true;
};

SystemSpecs DetectSystem() {
    SystemSpecs s;
    std::ifstream mem("/proc/meminfo");
    std::string key;
    unsigned long long kb = 0;
    while (mem >> key >> kb) {
        if (key == "MemTotal:") {
            s.ramGB = static_cast<double>(kb) / (1024.0 * 1024.0);
            break;
        }
        std::string rest;
        std::getline(mem, rest);
    }

    long cores = sysconf(_SC_NPROCESSORS_ONLN);
    s.cpuCores = cores > 0 ? cores : 1;
    s.recommendModern = (s.ramGB >= 3.5 && s.cpuCores >= 2);
    return s;
}

bool HasCommand(const std::string& cmd) {
    std::string check = "command -v " + cmd + " >/dev/null 2>&1";
    return std::system(check.c_str()) == 0;
}

std::string RunCapture(const std::string& cmd, int& exitCode) {
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) {
        exitCode = -1;
        return "";
    }
    std::string out;
    char buf[256];
    while (fgets(buf, sizeof(buf), pipe) != nullptr) {
        out += buf;
    }
    int status = pclose(pipe);
    exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
        out.pop_back();
    }
    return out;
}

std::string ShellQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
}

fs::path FindExecutable(const fs::path& root, const std::string& targetName) {
    std::error_code ec;
    if (!fs::exists(root, ec)) return {};
    for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
        if (entry.is_regular_file(ec) && entry.path().filename() == targetName) {
            return entry.path();
        }
    }
    return {};
}

bool CreateDesktopEntry(const fs::path& home, bool modern, const fs::path& execPath) {
    fs::path appDir = home / ".local" / "share" / "applications";
    std::error_code ec;
    fs::create_directories(appDir, ec);

    std::string id = modern ? "retro-browse-modern" : "retro-browse-legacy";
    std::string name = modern ? "Retro Browse Modern" : "Retro Browse Legacy";
    std::string comment = modern
        ? "Modern WebEngine web tarayicisi"
        : "Eski donanimlar icin ultra hafif FLTK tarayici";

    fs::path desktopFile = appDir / (id + ".desktop");
    std::ofstream f(desktopFile);
    if (!f) return false;

    f << "[Desktop Entry]\n"
      << "Type=Application\n"
      << "Name=" << name << "\n"
      << "Comment=" << comment << "\n"
      << "Exec=\"" << execPath.string() << "\" %u\n"
      << "Icon=web-browser\n"
      << "Terminal=false\n"
      << "Categories=Network;WebBrowser;\n"
      << "StartupNotify=true\n";
    f.close();

    chmod(desktopFile.c_str(), 0755);
    return true;
}

bool DownloadAndExtract(const std::string& url, const fs::path& installDir, bool useZenity) {
    std::error_code ec;
    fs::path tmpDir = fs::temp_directory_path(ec) / ("retro-browse-install-" + std::to_string(getpid()));
    fs::create_directories(tmpDir, ec);
    fs::path archive = tmpDir / "package.tar.gz";
    fs::path statusFile = tmpDir / "status.txt";

    fs::remove_all(installDir, ec);
    fs::create_directories(installDir, ec);

    std::string dlCmd;
    if (HasCommand("curl")) {
        dlCmd = "curl -fSL " + std::string(useZenity ? "-sS " : "--progress-bar ") +
                "-o " + ShellQuote(archive.string()) + " " + ShellQuote(url);
    } else if (HasCommand("wget")) {
        dlCmd = "wget " + std::string(useZenity ? "-q " : "--show-progress ") +
                "-O " + ShellQuote(archive.string()) + " " + ShellQuote(url);
    } else {
        std::cerr << "Hata: Sistemde 'curl' veya 'wget' bulunamadi.\n";
        fs::remove_all(tmpDir, ec);
        return false;
    }

    std::string extractCmd =
        "tar -xzf " + ShellQuote(archive.string()) + " -C " + ShellQuote(installDir.string());

    bool ok = false;
    if (useZenity) {
        std::string script =
            "( echo '# GitHub Releases uzerinden paket indiriliyor...'; " +
            dlCmd + " && echo '# Arsiv cikariliyor...' && " + extractCmd +
            "; echo $? > " + ShellQuote(statusFile.string()) +
            " ) | zenity --progress --pulsate --auto-close --no-cancel "
            "--title='Retro Browse Yukleyici' --width=420";
        std::system(script.c_str());

        std::ifstream sf(statusFile);
        int code = 1;
        if (sf >> code) ok = (code == 0);
    } else {
        std::cout << "\nGitHub Releases uzerinden indiriliyor...\n";
        if (std::system(dlCmd.c_str()) == 0) {
            std::cout << "Arsiv cikariliyor: " << installDir.string() << "\n";
            ok = (std::system(extractCmd.c_str()) == 0);
        }
    }

    fs::remove_all(tmpDir, ec);
    return ok;
}

} // namespace

int main(int argc, char* argv[]) {
    const char* homeEnv = std::getenv("HOME");
    if (!homeEnv || std::strlen(homeEnv) == 0) {
        std::cerr << "Hata: HOME ortami bulunamadi.\n";
        return 1;
    }
    fs::path home(homeEnv);
    SystemSpecs specs = DetectSystem();

    bool forceCli = false;
    std::string forcedEdition;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--cli") forceCli = true;
        else if (arg == "--modern") forcedEdition = "Modern";
        else if (arg == "--legacy") forcedEdition = "Legacy";
    }

    bool hasDisplay = (std::getenv("DISPLAY") != nullptr || std::getenv("WAYLAND_DISPLAY") != nullptr);
    bool useZenity = !forceCli && hasDisplay && HasCommand("zenity");

    bool chooseModern = specs.recommendModern;

    if (!forcedEdition.empty()) {
        chooseModern = (forcedEdition == "Modern");
    } else if (useZenity) {
        std::ostringstream specText;
        specText << std::fixed << std::setprecision(1)
                 << "Algilanan Sistem: " << specs.ramGB << " GB RAM | "
                 << specs.cpuCores << " Cekirdek\nOnerilen Surum: "
                 << (specs.recommendModern ? "Modern Surum" : "Legacy Surum");

        std::string cmd =
            "zenity --list --radiolist --title='Retro Browse Cevrimici Yukleyici' "
            "--text=" + ShellQuote(specText.str()) + " "
            "--column='Sec' --column='Surum' --column='Aciklama' "
            + std::string(specs.recommendModern ? "TRUE" : "FALSE") +
            " 'Modern' 'Qt6 WebEngine - Tam modern web destegi (4 GB+ RAM onerilir)' "
            + std::string(specs.recommendModern ? "FALSE" : "TRUE") +
            " 'Legacy' 'FLTK/libcurl - Eski bilgisayarlar icin ultra hafif surum' "
            "--width=620 --height=290 2>/dev/null";

        int code = 0;
        std::string choice = RunCapture(cmd, code);
        if (code != 0 || choice.empty()) {
            return 0; // Kullanici iptal etti
        }
        chooseModern = (choice == "Modern");
    } else {
        std::cout << "==============================================\n";
        std::cout << "   Retro Browse Cevrimici Yukleyici (Linux)   \n";
        std::cout << "==============================================\n";
        std::cout << std::fixed << std::setprecision(1)
                  << "Algilanan Sistem : " << specs.ramGB << " GB RAM | "
                  << specs.cpuCores << " Cekirdek\n"
                  << "Onerilen Surum   : " << (specs.recommendModern ? "Modern" : "Legacy") << "\n\n";
        std::cout << "  [1] Modern Surum (Qt6 WebEngine)" << (specs.recommendModern ? "  <-- Onerilen" : "") << "\n";
        std::cout << "  [2] Legacy Surum (FLTK / Ultra Hafif)" << (!specs.recommendModern ? "  <-- Onerilen" : "") << "\n";
        std::cout << "\nSeciminiz (Enter = Onerilen, q = Iptal): ";

        std::string line;
        std::getline(std::cin, line);
        if (line == "q" || line == "Q") return 0;
        if (line == "1") chooseModern = true;
        else if (line == "2") chooseModern = false;
    }

    const std::string url = chooseModern ? kModernUrl : kLegacyUrl;
    const std::string subDir = chooseModern ? "modern" : "legacy";
    const std::string binName = chooseModern ? "retro-browse-modern" : "retro-browse-legacy";
    const std::string appName = chooseModern ? "Retro Browse Modern" : "Retro Browse Legacy";

    fs::path installDir = home / ".local" / "share" / "retro-browse" / subDir;

    if (!DownloadAndExtract(url, installDir, useZenity)) {
        std::string err = "Paket indirilemedi veya acilamadi. Internet baglantinizi ve GitHub Releases dosyasini kontrol edin.";
        if (useZenity) {
            std::string cmd = "zenity --error --title='Retro Browse Yukleyici' --text=" + ShellQuote(err);
            std::system(cmd.c_str());
        } else {
            std::cerr << "Hata: " << err << "\n";
        }
        return 1;
    }

    fs::path binPath = FindExecutable(installDir, binName);
    if (binPath.empty()) {
        std::string err = "Kurulan arsiv icinde '" + binName + "' calistirilabilir dosyasi bulunamadi.";
        if (useZenity) {
            std::string cmd = "zenity --error --title='Retro Browse Yukleyici' --text=" + ShellQuote(err);
            std::system(cmd.c_str());
        } else {
            std::cerr << "Hata: " << err << "\n";
        }
        return 1;
    }

    chmod(binPath.c_str(), 0755);

    // ~/.local/bin altina kisayol baglantisi olustur
    fs::path localBin = home / ".local" / "bin";
    std::error_code ec;
    fs::create_directories(localBin, ec);
    fs::path linkEdition = localBin / binName;
    fs::path linkDefault = localBin / "retro-browse";
    fs::remove(linkEdition, ec);
    fs::remove(linkDefault, ec);
    fs::create_symlink(binPath, linkEdition, ec);
    fs::create_symlink(binPath, linkDefault, ec);

    CreateDesktopEntry(home, chooseModern, binPath);

    std::string doneMsg = appName + " basariyla kuruldu!\nKonum: " + installDir.string();
    if (useZenity) {
        std::string ask =
            "zenity --question --title='Kurulum Tamamlandi' --text=" +
            ShellQuote(doneMsg + "\n\nSimdi baslatilsin mi?") + " --width=420";
        if (std::system(ask.c_str()) == 0) {
            std::string launch = "nohup " + ShellQuote(binPath.string()) + " >/dev/null 2>&1 &";
            std::system(launch.c_str());
        }
    } else {
        std::cout << "\n" << doneMsg << "\n";
        std::cout << "Calistirmak icin: " << binPath.string() << "\n";
    }
    return 0;
}
