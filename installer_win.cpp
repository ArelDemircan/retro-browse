#ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
  #define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <direct.h>

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Multiline_Output.H>
#include <FL/Fl_Progress.H>
#include <FL/Fl_Round_Button.H>
#include <FL/Fl_Window.H>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

struct Specs {
    std::string arch, reason;
    unsigned long long ram_mb;
    int cores;
    bool is_modern;
    Specs() : arch("x86_64"), ram_mb(0), cores(1), is_modern(true) {}
};

static bool file_exists(const std::string& p) {
    DWORD attr = GetFileAttributesA(p.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY));
}

static void ensure_dir(const std::string& path) {
    std::string cur;
    for (std::size_t i = 0; i < path.size(); ++i) {
        char c = path[i];
        cur += c;
        if ((c == '\\' || c == '/') && cur.size() > 2 && cur[cur.size() - 2] != ':') {
            _mkdir(cur.c_str());
        }
    }
    if (!cur.empty()) _mkdir(cur.c_str());
}

static std::string get_exe_dir() {
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return ".";
    std::string full(buf, n);
    std::size_t p = full.find_last_of("\\/");
    return (p == std::string::npos) ? "." : full.substr(0, p);
}

static std::string get_install_dir() {
    const char* lad = std::getenv("LOCALAPPDATA");
    if (lad && *lad) return std::string(lad) + "\\RetroBrowse";
    const char* up = std::getenv("USERPROFILE");
    if (up && *up) return std::string(up) + "\\RetroBrowse";
    return "C:\\RetroBrowse";
}

static Specs detect_specs() {
    Specs s;
#if defined(_M_X64) || defined(__x86_64__)
    s.arch = "x86_64";
#else
    s.arch = "x86";
#endif
    MEMORYSTATUSEX mem;
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        s.ram_mb = static_cast<unsigned long long>(mem.ullTotalPhys / (1024ULL * 1024ULL));
    }
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    if (si.dwNumberOfProcessors > 0) s.cores = static_cast<int>(si.dwNumberOfProcessors);

    if (s.ram_mb > 0 && s.ram_mb < 2048ULL) {
        s.is_modern = false; s.reason = "low RAM";
    } else if (s.cores <= 2 && s.ram_mb > 0 && s.ram_mb < 4096ULL) {
        s.is_modern = false; s.reason = "limited CPU/RAM";
    } else {
        s.is_modern = true; s.reason = "modern Windows hardware";
    }
    return s;
}

static int copy_dir_files(const std::string& src_dir, const std::string& dst_dir) {
    ensure_dir(dst_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((src_dir + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int copied = 0;
    do {
        std::string name(fd.cFileName);
        if (name == "." || name == "..") continue;
        std::string s_path = src_dir + "\\" + name;
        std::string d_path = dst_dir + "\\" + name;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            copied += copy_dir_files(s_path, d_path);
        } else if (CopyFileA(s_path.c_str(), d_path.c_str(), FALSE)) {
            ++copied;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return copied;
}

static std::string ps_escape(const std::string& s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\'') out += "''"; else out += s[i];
    }
    return out;
}

static void create_shortcut(const std::string& lnk, const std::string& target, const std::string& wdir) {
    std::string cmd =
        "powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -Command \""
        "$s=(New-Object -COM WScript.Shell).CreateShortcut('" + ps_escape(lnk) + "');"
        "$s.TargetPath='" + ps_escape(target) + "';"
        "$s.WorkingDirectory='" + ps_escape(wdir) + "';"
        "$s.Save()\"";
    std::vector<char> buf(cmd.begin(), cmd.end());
    buf.push_back('\0');
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    if (CreateProcessA(NULL, &buf[0], NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 8000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
}

struct Wizard {
    Fl_Window* win;
    Fl_Box* step_lbl[5]; Fl_Box* page_title; Fl_Group* pages[5];
    Fl_Round_Button* rb_modern; Fl_Round_Button* rb_legacy;
    Fl_Check_Button* cb_desktop; Fl_Check_Button* cb_startmenu;
    Fl_Progress* prog; Fl_Box* prog_lbl; Fl_Multiline_Output* log_box;
    Fl_Box* summary; Fl_Button* btn_launch;
    Fl_Button* btn_cancel; Fl_Button* btn_back; Fl_Button* btn_next;
    int page; bool installing; bool has_modern; bool has_legacy;
    std::string bundle_dir, install_dir, installed_exe, log_text;
    Specs specs;
    Wizard() : win(NULL), page_title(NULL), rb_modern(NULL), rb_legacy(NULL),
               cb_desktop(NULL), cb_startmenu(NULL), prog(NULL), prog_lbl(NULL),
               log_box(NULL), summary(NULL), btn_launch(NULL), btn_cancel(NULL),
               btn_back(NULL), btn_next(NULL), page(0), installing(false),
               has_modern(false), has_legacy(false) {
        for (int i = 0; i < 5; ++i) { step_lbl[i] = NULL; pages[i] = NULL; }
    }
};

static void log_step(Wizard* w, const std::string& msg, float pct, const char* st) {
    if (!w->log_text.empty()) w->log_text += "\n";
    w->log_text += msg;
    w->log_box->value(w->log_text.c_str());
    w->prog->value(pct);
    w->prog_lbl->copy_label(st);
    Fl::check();
}

static void show_page(Wizard* w, int idx) {
    static const char* kSteps[5] = { "Welcome", "Edition", "Options", "Installation", "Summary" };
    static const char* kTitles[5] = {
        "Welcome to Retro Browse Installer",
        "Hardware Detection & Edition",
        "Installation Options",
        "Installing Retro Browse...",
        "Installation Complete"
    };
    w->page = idx;
    w->page_title->copy_label(kTitles[idx]);
    for (int i = 0; i < 5; ++i) {
        if (i == idx) w->pages[i]->show(); else w->pages[i]->hide();
        std::string t = (i < idx ? "  [OK] " : (i == idx ? "  > " : "    ")) + std::string(kSteps[i]);
        w->step_lbl[i]->labelcolor(i < idx ? fl_rgb_color(22,128,61) : (i == idx ? fl_rgb_color(29,78,216) : fl_rgb_color(120,130,145)));
        w->step_lbl[i]->labelfont(i == idx ? FL_HELVETICA_BOLD : FL_HELVETICA);
        w->step_lbl[i]->copy_label(t.c_str());
    }
    if (idx == 0) { w->btn_back->deactivate(); w->btn_next->copy_label("Continue"); }
    else if (idx == 1) { w->btn_back->activate(); w->btn_next->copy_label("Continue"); }
    else if (idx == 2) { w->btn_back->activate(); w->btn_next->copy_label("Install"); }
    else if (idx == 3) { w->btn_back->deactivate(); w->btn_cancel->deactivate(); w->btn_next->deactivate(); w->btn_next->copy_label("Installing..."); }
    else { w->btn_back->deactivate(); w->btn_cancel->hide(); w->btn_next->activate(); w->btn_next->copy_label("Close"); }
    w->win->redraw();
}

static void run_install(Wizard* w) {
    w->installing = true;
    w->log_text.clear();

    bool modern = (w->rb_modern->value() != 0);
    std::string title = modern ? "Retro Browse Modern" : "Retro Browse Legacy";
    std::string ed_dir = w->bundle_dir + (modern ? "\\editions\\modern" : "\\editions\\legacy");
    std::string src_exe = ed_dir + (modern ? "\\retro-browse-modern.exe" : "\\retro-browse-legacy.exe");
    w->install_dir = get_install_dir();
    w->installed_exe = w->install_dir + "\\RetroBrowse.exe";

    log_step(w, "Selected edition: " + title, 15.0f, "Checking package files...");
    if (!file_exists(src_exe)) {
        log_step(w, "ERROR: Missing binary: " + src_exe, 100.0f, "Installation failed");
        w->summary->copy_label("Installation failed: edition binary not found next to installer.");
        w->btn_launch->hide();
        w->installing = false;
        show_page(w, 4);
        return;
    }

    log_step(w, "Copying files to: " + w->install_dir, 45.0f, "Copying files...");
    ensure_dir(w->install_dir);
    int n = copy_dir_files(ed_dir, w->install_dir);
    CopyFileA(src_exe.c_str(), w->installed_exe.c_str(), FALSE);
    if (file_exists(w->bundle_dir + "\\cacert.pem")) {
        CopyFileA((w->bundle_dir + "\\cacert.pem").c_str(), (w->install_dir + "\\cacert.pem").c_str(), FALSE);
    }

    std::ostringstream cmsg;
    cmsg << "Copied " << n << " package files + RetroBrowse.exe";
    log_step(w, cmsg.str(), 72.0f, "Creating shortcuts...");

    const char* up = std::getenv("USERPROFILE");
    if (w->cb_desktop->value() && up && *up) {
        create_shortcut(std::string(up) + "\\Desktop\\Retro Browse.lnk", w->installed_exe, w->install_dir);
        log_step(w, "Desktop shortcut created.", 85.0f, "Creating Start Menu shortcut...");
    }
    const char* ad = std::getenv("APPDATA");
    if (w->cb_startmenu->value() && ad && *ad) {
        std::string sm = std::string(ad) + "\\Microsoft\\Windows\\Start Menu\\Programs\\Retro Browse.lnk";
        create_shortcut(sm, w->installed_exe, w->install_dir);
        log_step(w, "Start Menu shortcut created.", 95.0f, "Finalizing...");
    }

    log_step(w, "Installation completed successfully.", 100.0f, "Completed!");
    std::ostringstream sum;
    sum << title << " was installed successfully.\n\n"
        << "Location: " << w->install_dir << "\n"
        << "System default browser was NOT modified.\n"
        << "All links inside Retro Browse open in its own tabs.";
    w->summary->copy_label(sum.str().c_str());
    w->btn_launch->show();
    w->installing = false;
    show_page(w, 4);
}

static void back_cb(Fl_Widget*, void* d) { Wizard* w = static_cast<Wizard*>(d); if (!w->installing && w->page > 0 && w->page < 3) show_page(w, w->page - 1); }
static void next_cb(Fl_Widget*, void* d) {
    Wizard* w = static_cast<Wizard*>(d);
    if (w->installing) return;
    if (w->page < 2) show_page(w, w->page + 1);
    else if (w->page == 2) { show_page(w, 3); run_install(w); }
    else if (w->page == 4) w->win->hide();
}
static void cancel_cb(Fl_Widget*, void* d) { Wizard* w = static_cast<Wizard*>(d); if (!w->installing) w->win->hide(); }
static void launch_cb(Fl_Widget*, void* d) {
    Wizard* w = static_cast<Wizard*>(d);
    ShellExecuteA(NULL, "open", w->installed_exe.c_str(), NULL, w->install_dir.c_str(), SW_SHOWNORMAL);
    w->win->hide();
}

int main() {
    Fl::scheme("gtk+");
    Wizard w;
    w.specs = detect_specs();
    w.bundle_dir = get_exe_dir();
    w.has_modern = file_exists(w.bundle_dir + "\\editions\\modern\\retro-browse-modern.exe");
    w.has_legacy = file_exists(w.bundle_dir + "\\editions\\legacy\\retro-browse-legacy.exe");

    Fl_Window win(670, 440, "Retro Browse Installer (Windows)");
    win.color(FL_WHITE); w.win = &win;

    Fl_Group side(0, 0, 195, 388);
    side.box(FL_FLAT_BOX); side.color(fl_rgb_color(235, 239, 245));
    Fl_Box br(16, 18, 165, 28, "Retro Browse"); br.labelfont(FL_HELVETICA_BOLD); br.labelsize(17); br.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    Fl_Box sub(16, 44, 165, 20, "Windows Setup v0.5"); sub.labelsize(12); sub.labelcolor(fl_rgb_color(100,110,125)); sub.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    for (int i = 0; i < 5; ++i) {
        w.step_lbl[i] = new Fl_Box(12, 86 + i * 32, 175, 26, "");
        w.step_lbl[i]->labelsize(13); w.step_lbl[i]->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    }
    side.end();

    Fl_Box vsep(195, 0, 1, 388); vsep.box(FL_FLAT_BOX); vsep.color(fl_rgb_color(210,216,224));
    Fl_Box ptitle(216, 18, 434, 30, ""); ptitle.labelfont(FL_HELVETICA_BOLD); ptitle.labelsize(16); ptitle.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    w.page_title = &ptitle;

    w.pages[0] = new Fl_Group(216, 66, 434, 310);
    std::ostringstream wel;
    wel << "This wizard installs Retro Browse on your Windows PC.\n\n"
        << "- Automatic hardware detection (RAM & CPU cores)\n"
        << "- Tabs, Settings, Search Engine & English Downloads\n"
        << "- Keeps your default Windows browser untouched\n\n"
        << "Detected PC: Windows (" << w.specs.arch << ") | " << w.specs.ram_mb << " MB RAM | " << w.specs.cores << " cores\n"
        << "Hardware Recommendation: " << (w.specs.is_modern ? "Retro Browse Modern" : "Retro Browse Legacy");
    Fl_Box* p0 = new Fl_Box(216, 74, 434, 250);
    p0->copy_label(wel.str().c_str()); p0->labelsize(13); p0->align(FL_ALIGN_TOP_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    w.pages[0]->end();

    w.pages[1] = new Fl_Group(216, 66, 434, 310);
    std::ostringstream hw;
    hw << "Hardware scan: " << w.specs.reason << ".\nChoose the edition to install:";
    Fl_Box* p1 = new Fl_Box(216, 74, 434, 48);
    p1->copy_label(hw.str().c_str()); p1->labelsize(13); p1->align(FL_ALIGN_TOP_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    Fl_Group* rg = new Fl_Group(216, 130, 434, 150);
    w.rb_modern = new Fl_Round_Button(222, 136, 424, 28,
        w.has_modern ? "Retro Browse Modern (Full JS & HTML5)" : "Retro Browse Modern (Not in Linux cross-build bundle)");
    w.rb_modern->type(FL_RADIO_BUTTON); w.rb_modern->labelsize(13);
    w.rb_legacy = new Fl_Round_Button(222, 180, 424, 28, "Retro Browse Legacy (Low RAM, No JS, Tabs & Downloads)");
    w.rb_legacy->type(FL_RADIO_BUTTON); w.rb_legacy->labelsize(13);
    if (w.specs.is_modern && w.has_modern) {
        w.rb_modern->value(1);
    } else {
        w.rb_legacy->value(1);
        if (!w.has_modern) w.rb_modern->deactivate();
    }
    rg->end();
    w.pages[1]->end();

    w.pages[2] = new Fl_Group(216, 66, 434, 310);
    std::string idir_lbl = "Install folder (no Admin required):\n" + get_install_dir();
    Fl_Box* p2 = new Fl_Box(216, 74, 434, 48);
    p2->copy_label(idir_lbl.c_str()); p2->labelsize(13); p2->align(FL_ALIGN_TOP_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    w.cb_desktop = new Fl_Check_Button(220, 132, 424, 28, "Create Desktop shortcut");
    w.cb_desktop->value(1); w.cb_desktop->labelsize(13);
    w.cb_startmenu = new Fl_Check_Button(220, 170, 424, 28, "Create Start Menu shortcut");
    w.cb_startmenu->value(1); w.cb_startmenu->labelsize(13);
    w.pages[2]->end();

    w.pages[3] = new Fl_Group(216, 66, 434, 310);
    w.prog_lbl = new Fl_Box(216, 76, 434, 24, "Preparing..."); w.prog_lbl->labelsize(13); w.prog_lbl->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    w.prog = new Fl_Progress(216, 106, 434, 24); w.prog->minimum(0); w.prog->maximum(100); w.prog->selection_color(fl_rgb_color(37,99,235));
    w.log_box = new Fl_Multiline_Output(216, 142, 434, 210); w.log_box->textsize(12);
    w.pages[3]->end();

    w.pages[4] = new Fl_Group(216, 66, 434, 310);
    w.summary = new Fl_Box(216, 76, 434, 180, ""); w.summary->labelsize(13); w.summary->align(FL_ALIGN_TOP_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    w.btn_launch = new Fl_Button(216, 276, 190, 34, "Launch Retro Browse");
    w.btn_launch->color(fl_rgb_color(22,163,74)); w.btn_launch->labelcolor(FL_WHITE); w.btn_launch->labelfont(FL_HELVETICA_BOLD);
    w.btn_launch->callback(launch_cb, &w);
    w.pages[4]->end();

    Fl_Box hsep(0, 388, 670, 1); hsep.box(FL_FLAT_BOX); hsep.color(fl_rgb_color(210,216,224));
    Fl_Group foot(0, 389, 670, 51); foot.box(FL_FLAT_BOX); foot.color(fl_rgb_color(246,248,250));
    w.btn_cancel = new Fl_Button(16, 399, 92, 30, "Cancel"); w.btn_cancel->callback(cancel_cb, &w);
    w.btn_back = new Fl_Button(454, 399, 92, 30, "Back"); w.btn_back->callback(back_cb, &w);
    w.btn_next = new Fl_Button(556, 399, 98, 30, "Continue");
    w.btn_next->color(fl_rgb_color(37,99,235)); w.btn_next->labelcolor(FL_WHITE); w.btn_next->labelfont(FL_HELVETICA_BOLD);
    w.btn_next->callback(next_cb, &w);
    foot.end();

    win.end();
    show_page(&w, 0);
    win.show();
    return Fl::run();
}
