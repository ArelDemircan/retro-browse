#include <stddef.h>
#include <stdint.h>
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
#include <fstream>
#include <sstream>
#include <string>

struct Specs {
    std::string arch, reason;
    unsigned long long ram_mb;
    int cores;
    bool is_modern;
    Specs() : arch("x86_64"), ram_mb(0), cores(1), is_modern(true) {}
};

static bool starts_with(const std::string& s, const std::string& p) {
    return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}
static bool file_exists(const std::string& p) {
    std::FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}
static std::string dir_of(const std::string& p) {
    std::size_t pos = p.find_last_of('/');
    if (pos == std::string::npos) return ".";
    return pos == 0 ? "/" : p.substr(0, pos);
}
static std::string sh_quote(const std::string& s) {
    std::string out = "'";
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\'') out += "'\\''"; else out += s[i];
    }
    return out + "'";
}
static Specs detect_specs() {
    Specs s;
#if defined(__aarch64__)
    s.arch = "arm64";
#elif defined(__i386__)
    s.arch = "i686"; s.is_modern = false; s.reason = "32-bit x86 architecture";
#elif defined(__powerpc__) || defined(__ppc__)
    s.arch = "ppc"; s.is_modern = false; s.reason = "PowerPC architecture";
#elif defined(__arm__)
    s.arch = "arm"; s.is_modern = false; s.reason = "32-bit ARM architecture";
#else
    s.arch = "x86_64";
#endif
    std::ifstream mem("/proc/meminfo");
    std::string line;
    while (std::getline(mem, line)) {
        if (starts_with(line, "MemTotal:")) {
            std::istringstream iss(line.substr(9));
            unsigned long long kb = 0;
            if (iss >> kb) s.ram_mb = kb / 1024ULL;
            break;
        }
    }
    int c = 0;
    std::ifstream cpu("/proc/cpuinfo");
    while (std::getline(cpu, line)) {
        if (starts_with(line, "processor")) {
            std::size_t p = 9;
            while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
            if (p < line.size() && line[p] == ':') ++c;
        }
    }
    if (c > 0) s.cores = c;
    if (!s.is_modern) return s;
    if (s.ram_mb > 0 && s.ram_mb < 2048ULL) { s.is_modern = false; s.reason = "low RAM"; }
    else if (s.cores <= 2 && s.ram_mb > 0 && s.ram_mb < 4096ULL) { s.is_modern = false; s.reason = "limited CPU/RAM"; }
    else { s.is_modern = true; s.reason = "modern hardware"; }
    return s;
}

struct Wizard {
    Fl_Window* win;
    Fl_Box* step_lbl[5]; Fl_Box* page_title; Fl_Group* pages[5];
    Fl_Round_Button* rb_modern; Fl_Round_Button* rb_legacy;
    Fl_Check_Button* cb_menu; Fl_Check_Button* cb_default;
    Fl_Progress* prog; Fl_Box* prog_lbl; Fl_Multiline_Output* log_box;
    Fl_Box* summary; Fl_Button* btn_launch;
    Fl_Button* btn_cancel; Fl_Button* btn_back; Fl_Button* btn_next;
    int page; bool installing;
    std::string bundle_dir, home_dir, bin_link, log_text;
    Specs specs;
    Wizard() : win(NULL), page_title(NULL), rb_modern(NULL), rb_legacy(NULL), cb_menu(NULL), cb_default(NULL),
               prog(NULL), prog_lbl(NULL), log_box(NULL), summary(NULL), btn_launch(NULL),
               btn_cancel(NULL), btn_back(NULL), btn_next(NULL), page(0), installing(false) {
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
static bool write_file(const std::string& p, const std::string& c) {
    std::ofstream f(p.c_str(), std::ios::out | std::ios::trunc);
    if (!f) return false;
    f << c; return f.good();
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
    w->installing = true; w->log_text.clear();
    bool modern = (w->rb_modern->value() != 0);
    bool make_menu = (w->cb_menu->value() != 0);
    bool make_def = (w->cb_default->value() != 0);
    std::string title = modern ? "Retro Browse Modern" : "Retro Browse Legacy";
    std::string src = w->bundle_dir + (modern ? "/editions/modern/retro-browse-modern" : "/editions/legacy/retro-browse-legacy");
    std::string idir = w->home_dir + "/.local/share/retro-browse";
    std::string bdir = w->home_dir + "/.local/bin";
    std::string adir = w->home_dir + "/.local/share/applications";
    w->bin_link = bdir + "/retro-browse";

    log_step(w, "Selected edition: " + title, 15.0f, "Preparing folders...");
    if (!file_exists(src)) {
        log_step(w, "ERROR: Binary not found: " + src, 100.0f, "Installation failed");
        w->summary->copy_label("Installation failed: selected edition binary is missing.");
        w->btn_launch->hide(); w->installing = false; show_page(w, 4); return;
    }
    int rc = std::system(("mkdir -p " + sh_quote(idir + "/lib") + " " + sh_quote(bdir) + " " + sh_quote(adir)).c_str()); (void)rc;
    log_step(w, "Copying binary and assets...", 45.0f, "Copying files...");
    rc = std::system(("cp -f " + sh_quote(src) + " " + sh_quote(idir + "/retro-browse-bin") + " && chmod +x " + sh_quote(idir + "/retro-browse-bin")).c_str());
    if (rc != 0) {
        w->summary->copy_label("Installation failed while copying binary.");
        w->btn_launch->hide(); w->installing = false; show_page(w, 4); return;
    }
    std::string extra =
        "[ -f " + sh_quote(w->bundle_dir + "/cacert.pem") + " ] && cp -f " + sh_quote(w->bundle_dir + "/cacert.pem") + " " + sh_quote(idir + "/cacert.pem") + " || true; " +
        "[ -f " + sh_quote(w->bundle_dir + "/retro-browse.svg") + " ] && cp -f " + sh_quote(w->bundle_dir + "/retro-browse.svg") + " " + sh_quote(idir + "/retro-browse.svg") + " || true";
    if (!modern) {
        extra += "; [ -d " + sh_quote(w->bundle_dir + "/lib") + " ] && cp -rf " + sh_quote(w->bundle_dir + "/lib/.") + " " + sh_quote(idir + "/lib/") + " 2>/dev/null || true";
    }
    rc = std::system(extra.c_str()); (void)rc;

    log_step(w, "Creating launcher...", 70.0f, "Writing launcher...");
    std::string launcher = "#!/bin/sh\nset -eu\nDIR=" + sh_quote(idir) + "\n";
    if (!modern) {
        launcher += "export LD_LIBRARY_PATH=\"$DIR/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}\"\n";
        launcher += "[ -f \"$DIR/cacert.pem\" ] && export RETRO_CA_BUNDLE=\"$DIR/cacert.pem\"\n";
        launcher += "exec \"$DIR/retro-browse-bin\" --max-fetch-kb 512 --max-js-kb 64 \"$@\"\n";
    } else {
        launcher += "exec \"$DIR/retro-browse-bin\" \"$@\"\n";
    }
    write_file(w->bin_link, launcher);
    rc = std::system(("chmod +x " + sh_quote(w->bin_link)).c_str()); (void)rc;

    if (make_menu || make_def) {
        log_step(w, "Adding application menu entry...", 85.0f, "Creating shortcut...");
        std::string desk =
            "[Desktop Entry]\nVersion=1.0\nType=Application\nName=" + title +
            "\nGenericName=Web Browser\nExec=" + w->bin_link + " %u\nIcon=" + idir + "/retro-browse.svg\n"
            "Categories=Network;WebBrowser;\nMimeType=x-scheme-handler/http;x-scheme-handler/https;text/html;\nTerminal=false\n";
        write_file(adir + "/retro-browse.desktop", desk);
        rc = std::system(("update-desktop-database " + sh_quote(adir) + " >/dev/null 2>&1 || true").c_str()); (void)rc;
    }
    if (make_def) {
        log_step(w, "Setting as system default browser...", 95.0f, "Updating default browser...");
        rc = std::system("xdg-settings set default-web-browser retro-browse.desktop >/dev/null 2>&1 || true"); (void)rc;
    } else {
        log_step(w, "Keeping your existing system default browser untouched.", 95.0f, "Finalizing...");
    }

    log_step(w, "Done!", 100.0f, "Completed!");
    std::ostringstream sum;
    sum << title << " was installed successfully.\n\nLocation: " << idir << "\n"
        << "System default browser: " << (make_def ? "Changed to Retro Browse" : "Unchanged (links inside Retro Browse open in its own tabs)");
    w->summary->copy_label(sum.str().c_str());
    w->btn_launch->show(); w->installing = false;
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
    int rc = std::system((sh_quote(w->bin_link) + " >/dev/null 2>&1 &").c_str()); (void)rc;
    w->win->hide();
}

int main(int argc, char** argv) {
    Fl::scheme("gtk+");
    Wizard w;
    w.specs = detect_specs();
    w.bundle_dir = (argc > 0 && argv[0]) ? dir_of(std::string(argv[0])) : ".";
    const char* h = std::getenv("HOME"); w.home_dir = (h && *h) ? std::string(h) : ".";

    Fl_Window win(670, 440, "Retro Browse Installer");
    win.color(FL_WHITE); w.win = &win;

    Fl_Group side(0, 0, 195, 388);
    side.box(FL_FLAT_BOX); side.color(fl_rgb_color(235, 239, 245));
    Fl_Box br(16, 18, 165, 28, "Retro Browse"); br.labelfont(FL_HELVETICA_BOLD); br.labelsize(17); br.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    Fl_Box sub(16, 44, 165, 20, "Installer Package v0.5"); sub.labelsize(12); sub.labelcolor(fl_rgb_color(100,110,125)); sub.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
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
    wel << "This wizard installs Retro Browse on your computer.\n\n"
        << "- Automatic hardware detection (Modern vs Legacy)\n"
        << "- Tabs, Settings, Search Engine & Built-in Downloads\n"
        << "- Opens links inside its own tabs without changing Firefox\n\n"
        << "Detected: " << w.specs.arch << " | " << w.specs.ram_mb << " MB RAM | " << w.specs.cores << " cores\n"
        << "Recommended: " << (w.specs.is_modern ? "Retro Browse Modern (Full JS & HTML5)" : "Retro Browse Legacy (Low RAM, No JS)");
    Fl_Box* p0 = new Fl_Box(216, 74, 434, 250);
    p0->copy_label(wel.str().c_str()); p0->labelsize(13); p0->align(FL_ALIGN_TOP_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    w.pages[0]->end();

    w.pages[1] = new Fl_Group(216, 66, 434, 310);
    std::ostringstream hw;
    hw << "Hardware scan result: " << w.specs.reason << ".\nChoose the edition to install:";
    Fl_Box* p1 = new Fl_Box(216, 74, 434, 48);
    p1->copy_label(hw.str().c_str()); p1->labelsize(13); p1->align(FL_ALIGN_TOP_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    Fl_Group* rg = new Fl_Group(216, 130, 434, 150);
    w.rb_modern = new Fl_Round_Button(222, 136, 420, 28, "Retro Browse Modern (Full JS, CSS3, HTML5 - QtWebEngine)");
    w.rb_modern->type(FL_RADIO_BUTTON); w.rb_modern->labelsize(13);
    w.rb_legacy = new Fl_Round_Button(222, 180, 420, 28, "Retro Browse Legacy (Ultra Low RAM, No JS - FLTK)");
    w.rb_legacy->type(FL_RADIO_BUTTON); w.rb_legacy->labelsize(13);
    if (w.specs.is_modern) w.rb_modern->value(1); else w.rb_legacy->value(1);
    rg->end();
    w.pages[1]->end();

    w.pages[2] = new Fl_Group(216, 66, 434, 310);
    Fl_Box* p2 = new Fl_Box(216, 74, 434, 40, "Install path: ~/.local/share/retro-browse (no root required)");
    p2->labelsize(13); p2->align(FL_ALIGN_TOP_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    w.cb_menu = new Fl_Check_Button(220, 122, 424, 28, "Add shortcut to Application Menu");
    w.cb_menu->value(1); w.cb_menu->labelsize(13);
    w.cb_default = new Fl_Check_Button(220, 162, 424, 28, "Set as system default browser (optional)");
    w.cb_default->value(0); w.cb_default->labelsize(13);
    Fl_Box* p2n = new Fl_Box(220, 206, 424, 70, "Left unchecked by default so your system browser stays untouched.\nLinks clicked inside Retro Browse always open in Retro Browse tabs.");
    p2n->labelsize(12); p2n->labelcolor(fl_rgb_color(95,105,120)); p2n->align(FL_ALIGN_TOP_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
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
