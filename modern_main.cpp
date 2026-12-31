#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>
#include <QWebEngineDownloadRequest>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineSettings>
#include <QWebEngineView>

#include <functional>

class RetroWebView : public QWebEngineView {
public:
    std::function<QWebEngineView*()> on_new_tab;
    explicit RetroWebView(QWidget* parent = nullptr) : QWebEngineView(parent) {}

protected:
    QWebEngineView* createWindow(QWebEnginePage::WebWindowType) override {
        if (on_new_tab) return on_new_tab();
        return nullptr;
    }
};

struct ModernConfig {
    QString search_engine = "ddg";
    QString home_url = "https://duckduckgo.com";
    QString download_dir;
    bool js_enabled = true;

    QString config_path() const {
        return QDir::homePath() + "/.config/retro-browse/modern.ini";
    }

    void load() {
        download_dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
        if (download_dir.isEmpty()) download_dir = QDir::homePath() + "/Downloads";
        QSettings st(config_path(), QSettings::IniFormat);
        search_engine = st.value("search_engine", search_engine).toString();
        home_url = st.value("home_url", home_url).toString();
        download_dir = st.value("download_dir", download_dir).toString();
        js_enabled = st.value("js_enabled", true).toBool();
    }

    void save() const {
        QDir().mkpath(QDir::homePath() + "/.config/retro-browse");
        QSettings st(config_path(), QSettings::IniFormat);
        st.setValue("search_engine", search_engine);
        st.setValue("home_url", home_url);
        st.setValue("download_dir", download_dir);
        st.setValue("js_enabled", js_enabled);
        st.sync();
    }

    QUrl resolve_input(const QString& raw_in) const {
        QString s = raw_in.trimmed();
        if (s.isEmpty()) return QUrl::fromUserInput(home_url);
        QString low = s.toLower();
        if (low.startsWith("http://") || low.startsWith("https://") ||
            low.startsWith("file://") || low.startsWith("about:")) {
            return QUrl(s);
        }
        if (!s.contains(' ') && s.contains('.')) {
            return QUrl("https://" + s);
        }
        QString enc = QString::fromUtf8(QUrl::toPercentEncoding(s));
        if (search_engine == "google") return QUrl("https://www.google.com/search?q=" + enc);
        if (search_engine == "wiki_tr") return QUrl("https://tr.wikipedia.org/w/index.php?search=" + enc);
        if (search_engine == "wiki_en") return QUrl("https://en.wikipedia.org/w/index.php?search=" + enc);
        if (search_engine == "bing") return QUrl("https://www.bing.com/search?q=" + enc);
        return QUrl("https://duckduckgo.com/?q=" + enc);
    }
};

static void apply_engine_settings(const ModernConfig& cfg) {
    auto* ws = QWebEngineProfile::defaultProfile()->settings();
    ws->setAttribute(QWebEngineSettings::JavascriptEnabled, cfg.js_enabled);
    ws->setAttribute(QWebEngineSettings::LocalStorageEnabled, true);
    ws->setAttribute(QWebEngineSettings::FullScreenSupportEnabled, true);
    ws->setAttribute(QWebEngineSettings::PluginsEnabled, true);
    ws->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, true);
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setApplicationName("Retro Browse Modern");

    ModernConfig cfg;
    cfg.load();
    apply_engine_settings(cfg);

    QString initial_arg;
    for (int i = 1; i < argc; ++i) {
        QString a = QString::fromLocal8Bit(argv[i]);
        if (a == "--profile" || a == "--max-fetch-kb" || a == "--max-js-kb") {
            ++i;
        } else if (!a.startsWith('-')) {
            initial_arg = a;
        }
    }

    QMainWindow win;
    win.setWindowTitle("Retro Browse Modern");
    win.resize(1120, 740);

    auto* tabs = new QTabWidget(&win);
    tabs->setTabsClosable(true);
    tabs->setMovable(true);
    win.setCentralWidget(tabs);

    auto* tb = win.addToolBar("Navigation");
    tb->setMovable(false);
    auto* btn_back = new QPushButton("<", &win);
    auto* btn_fwd = new QPushButton(">", &win);
    auto* btn_reload = new QPushButton("Reload", &win);
    auto* btn_home = new QPushButton("Home", &win);
    auto* btn_newtab = new QPushButton("+", &win);
    auto* url_bar = new QLineEdit(&win);
    url_bar->setPlaceholderText("Enter URL or search...");
    auto* btn_go = new QPushButton("Go", &win);
    auto* btn_dl = new QPushButton("Downloads", &win);
    auto* btn_set = new QPushButton("Settings", &win);

    tb->addWidget(btn_back);
    tb->addWidget(btn_fwd);
    tb->addWidget(btn_reload);
    tb->addWidget(btn_home);
    tb->addWidget(btn_newtab);
    tb->addWidget(url_bar);
    tb->addWidget(btn_go);
    tb->addWidget(btn_dl);
    tb->addWidget(btn_set);

    // English Downloads Window
    QDialog dl_dlg(&win);
    dl_dlg.setWindowTitle("Downloads");
    dl_dlg.resize(540, 320);
    auto* dl_lay = new QVBoxLayout(&dl_dlg);
    auto* dl_info = new QLabel("Save folder: " + cfg.download_dir, &dl_dlg);
    auto* dl_list = new QListWidget(&dl_dlg);
    auto* dl_clear = new QPushButton("Clear List", &dl_dlg);
    dl_lay->addWidget(dl_info);
    dl_lay->addWidget(dl_list);
    dl_lay->addWidget(dl_clear);
    QObject::connect(dl_clear, &QPushButton::clicked, dl_list, &QListWidget::clear);

    QObject::connect(QWebEngineProfile::defaultProfile(), &QWebEngineProfile::downloadRequested,
                     [&](QWebEngineDownloadRequest* req) {
        QDir().mkpath(cfg.download_dir);
        req->setDownloadDirectory(cfg.download_dir);
        QString fname = req->downloadFileName();
        if (fname.isEmpty()) fname = "download.bin";
        auto* item = new QListWidgetItem("Downloading: " + fname, dl_list);
        win.statusBar()->showMessage("Downloading: " + fname);
        dl_dlg.show();

        QObject::connect(req, &QWebEngineDownloadRequest::receivedBytesChanged, [req, item, fname]() {
            qint64 got = req->receivedBytes() / 1024;
            qint64 tot = req->totalBytes() / 1024;
            if (tot > 0) item->setText(QString("Downloading: %1 (%2 / %3 KB)").arg(fname).arg(got).arg(tot));
            else item->setText(QString("Downloading: %1 (%2 KB)").arg(fname).arg(got));
        });
        QObject::connect(req, &QWebEngineDownloadRequest::stateChanged,
                         [req, item, fname, &win, &cfg](QWebEngineDownloadRequest::DownloadState st) {
            if (st == QWebEngineDownloadRequest::DownloadCompleted) {
                item->setText("Completed: " + fname + " -> " + cfg.download_dir);
                win.statusBar()->showMessage("Download completed: " + fname, 5000);
            } else if (st == QWebEngineDownloadRequest::DownloadCancelled) {
                item->setText("Cancelled: " + fname);
            } else if (st == QWebEngineDownloadRequest::DownloadInterrupted) {
                item->setText("Failed: " + fname);
            }
        });
        req->accept();
    });

    auto current_view = [tabs]() -> RetroWebView* {
        return dynamic_cast<RetroWebView*>(tabs->currentWidget());
    };

    std::function<RetroWebView*(const QUrl&, bool)> add_tab;
    add_tab = [&](const QUrl& url, bool switch_to) -> RetroWebView* {
        auto* view = new RetroWebView(tabs);
        view->on_new_tab = [&]() -> QWebEngineView* {
            return add_tab(QUrl(), true);
        };
        int idx = tabs->addTab(view, "New Tab");
        if (switch_to) tabs->setCurrentIndex(idx);

        QObject::connect(view, &QWebEngineView::titleChanged, [tabs, view](const QString& t) {
            int i = tabs->indexOf(view);
            if (i >= 0) tabs->setTabText(i, t.isEmpty() ? "New Tab" : t.left(24));
        });
        QObject::connect(view, &QWebEngineView::urlChanged, [tabs, view, url_bar](const QUrl& u) {
            if (tabs->currentWidget() == view) url_bar->setText(u.toString());
        });
        QObject::connect(view, &QWebEngineView::loadProgress, [tabs, view, &win](int p) {
            if (tabs->currentWidget() == view)
                win.statusBar()->showMessage(p < 100 ? QString("Loading... %1%").arg(p) : "Ready");
        });

        if (url.isValid() && !url.isEmpty()) view->setUrl(url);
        return view;
    };

    QObject::connect(tabs, &QTabWidget::currentChanged, [&](int) {
        if (auto* v = current_view()) url_bar->setText(v->url().toString());
    });
    QObject::connect(tabs, &QTabWidget::tabCloseRequested, [&](int idx) {
        if (tabs->count() <= 1) {
            if (auto* v = current_view()) v->setUrl(cfg.resolve_input(cfg.home_url));
            return;
        }
        QWidget* w = tabs->widget(idx);
        tabs->removeTab(idx);
        w->deleteLater();
    });

    auto navigate_current = [&]() {
        if (auto* v = current_view()) v->setUrl(cfg.resolve_input(url_bar->text()));
    };
    QObject::connect(btn_go, &QPushButton::clicked, navigate_current);
    QObject::connect(url_bar, &QLineEdit::returnPressed, navigate_current);
    QObject::connect(btn_back, &QPushButton::clicked, [&]() { if (auto* v = current_view()) v->back(); });
    QObject::connect(btn_fwd, &QPushButton::clicked, [&]() { if (auto* v = current_view()) v->forward(); });
    QObject::connect(btn_reload, &QPushButton::clicked, [&]() { if (auto* v = current_view()) v->reload(); });
    QObject::connect(btn_home, &QPushButton::clicked, [&]() {
        if (auto* v = current_view()) v->setUrl(cfg.resolve_input(cfg.home_url));
    });
    QObject::connect(btn_newtab, &QPushButton::clicked, [&]() {
        add_tab(cfg.resolve_input(cfg.home_url), true);
    });
    QObject::connect(btn_dl, &QPushButton::clicked, [&]() {
        dl_info->setText("Save folder: " + cfg.download_dir);
        dl_dlg.show();
        dl_dlg.raise();
    });

    QObject::connect(btn_set, &QPushButton::clicked, [&]() {
        QDialog dlg(&win);
        dlg.setWindowTitle("Settings - Retro Browse Modern");
        dlg.resize(460, 240);
        auto* form = new QFormLayout(&dlg);

        auto* se_box = new QComboBox(&dlg);
        se_box->addItem("DuckDuckGo", "ddg");
        se_box->addItem("Google", "google");
        se_box->addItem("Wikipedia (TR)", "wiki_tr");
        se_box->addItem("Wikipedia (EN)", "wiki_en");
        se_box->addItem("Bing", "bing");
        int se_idx = se_box->findData(cfg.search_engine);
        if (se_idx >= 0) se_box->setCurrentIndex(se_idx);

        auto* home_in = new QLineEdit(cfg.home_url, &dlg);
        auto* dl_in = new QLineEdit(cfg.download_dir, &dlg);
        auto* js_chk = new QCheckBox("Enable JavaScript (Modern Web)", &dlg);
        js_chk->setChecked(cfg.js_enabled);

        form->addRow("Search Engine:", se_box);
        form->addRow("Home Page:", home_in);
        form->addRow("Download Folder:", dl_in);
        form->addRow("JavaScript:", js_chk);

        auto* row = new QHBoxLayout();
        auto* save_btn = new QPushButton("Save", &dlg);
        auto* cancel_btn = new QPushButton("Cancel", &dlg);
        row->addStretch();
        row->addWidget(cancel_btn);
        row->addWidget(save_btn);
        form->addRow(row);

        QObject::connect(cancel_btn, &QPushButton::clicked, &dlg, &QDialog::reject);
        QObject::connect(save_btn, &QPushButton::clicked, [&]() {
            cfg.search_engine = se_box->currentData().toString();
            cfg.home_url = home_in->text().trimmed();
            if (cfg.home_url.isEmpty()) cfg.home_url = "https://duckduckgo.com";
            cfg.download_dir = dl_in->text().trimmed();
            cfg.js_enabled = js_chk->isChecked();
            cfg.save();
            apply_engine_settings(cfg);
            dl_info->setText("Save folder: " + cfg.download_dir);
            win.statusBar()->showMessage("Settings saved.", 4000);
            dlg.accept();
        });
        dlg.exec();
    });

    QUrl start_url = initial_arg.isEmpty() ? cfg.resolve_input(cfg.home_url) : cfg.resolve_input(initial_arg);
    add_tab(start_url, true);
    win.statusBar()->showMessage("Ready [Retro Browse Modern - Full JS & HTML5]");
    win.show();
    return app.exec();
}
