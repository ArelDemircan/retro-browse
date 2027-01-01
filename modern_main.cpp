#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTextStream>
#include <QTimer>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>
#include <QWebEngineCookieStore>
#include <QWebEngineDownloadRequest>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineSettings>
#include <QWebEngineView>

#include <algorithm>
#include <array>
#include <functional>
#include <vector>

namespace {

constexpr const char* kAppVersion        = "0.8.1";
constexpr const char* kBrandTitle        = "Retro Browse";
constexpr const char* kNewTabUrl         = "retro:newtab";
constexpr const char* kLatestApiUrl      = "https://api.github.com/repos/ArelDemircan/retro-browse/releases/latest";
constexpr const char* kReleasesUrl       = "https://github.com/ArelDemircan/retro-browse/releases/latest";
constexpr std::size_t kMaxHistoryEntries = 500;

bool g_cookies_enabled = true;

struct SearchEngineInfo {
    const char* id;
    const char* name;
    const char* home_url;
    const char* form_action;
    const char* query_param;
    const char* search_prefix;
};

constexpr std::array<SearchEngineInfo, 7> kEngines = {{
    {"ddg",     "DuckDuckGo",     "https://duckduckgo.com",   "https://duckduckgo.com/",              "q",      "https://duckduckgo.com/?q="},
    {"google",  "Google",         "https://www.google.com",   "https://www.google.com/search",        "q",      "https://www.google.com/search?q="},
    {"bing",    "Bing",           "https://www.bing.com",     "https://www.bing.com/search",          "q",      "https://www.bing.com/search?q="},
    {"brave",   "Brave Search",   "https://search.brave.com", "https://search.brave.com/search",      "q",      "https://search.brave.com/search?q="},
    {"yandex",  "Yandex",         "https://yandex.com",       "https://yandex.com/search/",           "text",   "https://yandex.com/search/?text="},
    {"wiki_tr", "Wikipedia (TR)", "https://tr.wikipedia.org", "https://tr.wikipedia.org/w/index.php", "search", "https://tr.wikipedia.org/w/index.php?search="},
    {"wiki_en", "Wikipedia (EN)", "https://en.wikipedia.org", "https://en.wikipedia.org/w/index.php", "search", "https://en.wikipedia.org/w/index.php?search="},
}};

const SearchEngineInfo& get_engine(const QString& id) {
    for (const auto& e : kEngines) {
        if (id == QLatin1String(e.id)) return e;
    }
    return kEngines[0];
}

bool is_known_engine_home(const QString& url) {
    QString u = url.trimmed().toLower();
    while (u.endsWith('/')) u.chop(1);
    for (const auto& e : kEngines) {
        QString h = QString::fromLatin1(e.home_url).toLower();
        while (h.endsWith('/')) h.chop(1);
        if (u == h) return true;
    }
    return false;
}

std::array<int, 3> parse_semver(QString v) {
    v = v.trimmed();
    if (v.startsWith('v') || v.startsWith('V')) v.remove(0, 1);
    int dash = v.indexOf('-');
    if (dash >= 0) v = v.left(dash);
    QStringList parts = v.split('.');
    std::array<int, 3> out = {0, 0, 0};
    for (int i = 0; i < 3 && i < parts.size(); ++i) {
        out[static_cast<std::size_t>(i)] = parts[i].toInt();
    }
    return out;
}

bool is_newer_version(const QString& remoteTag, const QString& currentVer) {
    return parse_semver(remoteTag) > parse_semver(currentVer);
}

QString sanitize_tsv(QString s) {
    s.replace('\t', ' ');
    s.replace('\r', ' ');
    s.replace('\n', ' ');
    return s.trimmed();
}

QString sanitize_download_name(const QString& raw) {
    QString name = QFileInfo(raw).fileName().trimmed();
    while (name.startsWith('.')) name.remove(0, 1);
    name.replace('/', '_');
    name.replace('\\', '_');
    if (name.isEmpty() || name == "." || name == "..") return QStringLiteral("download.bin");
    return name;
}

QString unique_download_name(const QString& dir, const QString& cleanName) {
    QFileInfo fi(cleanName);
    QString base = fi.completeBaseName();
    QString ext = fi.suffix();
    if (base.isEmpty()) base = QStringLiteral("download");

    QString candidate = cleanName;
    int counter = 1;
    while (QFile::exists(dir + "/" + candidate)) {
        candidate = ext.isEmpty()
            ? QString("%1 (%2)").arg(base).arg(counter++)
            : QString("%1 (%2).%3").arg(base).arg(counter++).arg(ext);
    }
    return candidate;
}

struct BookmarkItem {
    QString url;
    QString title;
};

struct HistoryItem {
    QString timestamp;
    QString url;
    QString title;
};

struct BrowserStorage {
    std::vector<BookmarkItem> bookmarks;
    std::vector<HistoryItem> history;

    QString config_dir() const { return QDir::homePath() + "/.config/retro-browse"; }
    QString bookmarks_path() const { return config_dir() + "/bookmarks.tsv"; }
    QString history_path() const { return config_dir() + "/history.tsv"; }

    void load_bookmarks() {
        bookmarks.clear();
        QFile f(bookmarks_path());
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return;
        QTextStream in(&f);
        while (!in.atEnd()) {
            const QString line = in.readLine().trimmed();
            if (line.isEmpty()) continue;
            const int tab = line.indexOf('\t');
            BookmarkItem item;
            if (tab < 0) {
                item.url = line;
                item.title = line;
            } else {
                item.url = line.left(tab).trimmed();
                item.title = line.mid(tab + 1).trimmed();
                if (item.title.isEmpty()) item.title = item.url;
            }
            if (!item.url.isEmpty()) bookmarks.push_back(item);
        }
    }

    void save_bookmarks() const {
        QDir().mkpath(config_dir());
        QFile f(bookmarks_path());
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) return;
        QTextStream out(&f);
        for (const auto& b : bookmarks) {
            out << sanitize_tsv(b.url) << '\t' << sanitize_tsv(b.title) << '\n';
        }
        f.close();
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }

    int find_bookmark(const QString& url) const {
        for (std::size_t i = 0; i < bookmarks.size(); ++i) {
            if (bookmarks[i].url == url) return static_cast<int>(i);
        }
        return -1;
    }

    bool toggle_bookmark(const QString& url, const QString& title) {
        const int idx = find_bookmark(url);
        if (idx >= 0) {
            bookmarks.erase(bookmarks.begin() + idx);
            save_bookmarks();
            return false;
        }
        BookmarkItem item;
        item.url = sanitize_tsv(url);
        item.title = sanitize_tsv(title.isEmpty() ? url : title);
        bookmarks.push_back(item);
        save_bookmarks();
        return true;
    }

    void load_history() {
        history.clear();
        QFile f(history_path());
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return;
        QTextStream in(&f);
        while (!in.atEnd()) {
            const QString line = in.readLine().trimmed();
            if (line.isEmpty()) continue;
            const QStringList parts = line.split('\t');
            if (parts.size() < 2) continue;
            HistoryItem item;
            item.timestamp = parts[0].trimmed();
            item.url = parts[1].trimmed();
            item.title = (parts.size() >= 3 && !parts[2].trimmed().isEmpty()) ? parts[2].trimmed() : item.url;
            if (!item.url.isEmpty()) history.push_back(item);
        }
        if (history.size() > kMaxHistoryEntries) {
            history.erase(history.begin(), history.end() - static_cast<std::ptrdiff_t>(kMaxHistoryEntries));
        }
    }

    void save_history() const {
        QDir().mkpath(config_dir());
        QFile f(history_path());
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) return;
        QTextStream out(&f);
        for (const auto& h : history) {
            out << sanitize_tsv(h.timestamp) << '\t'
                << sanitize_tsv(h.url) << '\t'
                << sanitize_tsv(h.title) << '\n';
        }
        f.close();
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }

    void add_history(const QString& url, const QString& title) {
        const QString cleanUrl = sanitize_tsv(url);
        if (cleanUrl.isEmpty()) return;
        const QString cleanTitle = sanitize_tsv(title.isEmpty() ? cleanUrl : title);
        const QString now = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm");

        if (!history.empty() && history.back().url == cleanUrl) {
            history.back().timestamp = now;
            if (!cleanTitle.isEmpty()) history.back().title = cleanTitle;
        } else {
            history.push_back({now, cleanUrl, cleanTitle});
            if (history.size() > kMaxHistoryEntries) {
                history.erase(history.begin());
            }
        }
        save_history();
    }
};

} // namespace

class RetroWebView : public QWebEngineView {
public:
    std::function<QWebEngineView*()> on_new_tab;
    bool is_newtab_page = false;

    RetroWebView(QWebEngineProfile* profile, QWidget* parent = nullptr)
        : QWebEngineView(parent) {
        setPage(new QWebEnginePage(profile, this));
    }

protected:
    QWebEngineView* createWindow(QWebEnginePage::WebWindowType) override {
        if (on_new_tab) return on_new_tab();
        return nullptr;
    }
};

struct ModernConfig {
    QString search_engine = "ddg";
    QString home_url = kNewTabUrl;
    QString download_dir;
    bool js_enabled = true;
    bool cookies_enabled = true;
    bool history_enabled = true;
    bool show_bookmarks_bar = true;

    QString config_path() const {
        return QDir::homePath() + "/.config/retro-browse/modern.ini";
    }

    void load() {
        download_dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
        if (download_dir.isEmpty()) download_dir = QDir::homePath() + "/Downloads";

        QSettings st(config_path(), QSettings::IniFormat);
        int cfg_ver = st.value("config_ver", 1).toInt();
        search_engine = st.value("search_engine", search_engine).toString();
        home_url = st.value("home_url", home_url).toString();
        download_dir = st.value("download_dir", download_dir).toString();
        js_enabled = st.value("js_enabled", true).toBool();
        cookies_enabled = st.value("cookies_enabled", true).toBool();
        history_enabled = st.value("history_enabled", true).toBool();
        show_bookmarks_bar = st.value("show_bookmarks_bar", true).toBool();

        if (cfg_ver < 2 && (home_url.isEmpty() || home_url == "https://duckduckgo.com")) {
            home_url = kNewTabUrl;
            save();
        }
    }

    void save() const {
        QDir().mkpath(QDir::homePath() + "/.config/retro-browse");
        QSettings st(config_path(), QSettings::IniFormat);
        st.setValue("config_ver", 2);
        st.setValue("search_engine", search_engine);
        st.setValue("home_url", home_url);
        st.setValue("download_dir", download_dir);
        st.setValue("js_enabled", js_enabled);
        st.setValue("cookies_enabled", cookies_enabled);
        st.setValue("history_enabled", history_enabled);
        st.setValue("show_bookmarks_bar", show_bookmarks_bar);
        st.sync();
        QFile::setPermissions(config_path(), QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }

    QUrl resolve_input(const QString& raw_in) const {
        QString s = raw_in.trimmed();
        if (s.isEmpty() || s.compare(kNewTabUrl, Qt::CaseInsensitive) == 0 ||
            s.compare("retro:home", Qt::CaseInsensitive) == 0) {
            return QUrl(kNewTabUrl);
        }
        QString low = s.toLower();
        if (low.startsWith("http://") || low.startsWith("https://") ||
            low.startsWith("file://") || low.startsWith("about:")) {
            return QUrl(s);
        }
        if (!s.contains(' ') && s.contains('.')) {
            return QUrl("https://" + s);
        }
        QString enc = QString::fromUtf8(QUrl::toPercentEncoding(s));
        const auto& eng = get_engine(search_engine);
        return QUrl(QString::fromLatin1(eng.search_prefix) + enc);
    }
};

static QString make_newtab_html(const ModernConfig& cfg, const BrowserStorage& store) {
    const auto& eng = get_engine(cfg.search_engine);
    const QString brand      = QString::fromLatin1(kBrandTitle).toHtmlEscaped();
    const QString engName    = QString::fromLatin1(eng.name).toHtmlEscaped();
    const QString formAction = QString::fromLatin1(eng.form_action).toHtmlEscaped();
    const QString queryParam = QString::fromLatin1(eng.query_param).toHtmlEscaped();
    const QString engHome    = QString::fromLatin1(eng.home_url).toHtmlEscaped();
    const QString cookieInfo = cfg.cookies_enabled ? QStringLiteral("Çerezler: Açık") : QStringLiteral("Çerezler: Kapalı");

    QString bmHtml;
    if (!store.bookmarks.empty()) {
        bmHtml += QStringLiteral("<div class=\"section-title\">Yer İmleri</div><div class=\"links\">");
        const std::size_t limit = std::min<std::size_t>(store.bookmarks.size(), 6);
        for (std::size_t i = 0; i < limit; ++i) {
            QString lbl = store.bookmarks[i].title;
            if (lbl.size() > 24) lbl = lbl.left(24) + QStringLiteral("...");
            bmHtml += QStringLiteral("<a class=\"chip bm-chip\" href=\"%1\">&#9733; %2</a>")
                          .arg(store.bookmarks[i].url.toHtmlEscaped(), lbl.toHtmlEscaped());
        }
        bmHtml += QStringLiteral("</div>");
    }

    return QString(R"HTML(<!DOCTYPE html>
<html lang="tr">
<head>
<meta charset="utf-8">
<title>%1</title>
<style>
  * { box-sizing: border-box; margin: 0; padding: 0; }
  body {
    font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
    background: radial-gradient(circle at top, #1e293b 0%, #0f172a 65%, #090d16 100%);
    color: #e2e8f0;
    min-height: 100vh;
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    padding: 32px 16px;
  }
  .card { width: 100%; max-width: 660px; text-align: center; }
  .brand {
    font-size: 48px;
    font-weight: 800;
    letter-spacing: -0.02em;
    background: linear-gradient(135deg, #38bdf8, #818cf8);
    -webkit-background-clip: text;
    -webkit-text-fill-color: transparent;
    margin-bottom: 26px;
  }
  .search-form {
    display: flex; gap: 8px; background: #1e293b; border: 1px solid #334155;
    border-radius: 14px; padding: 8px; box-shadow: 0 12px 32px rgba(0,0,0,0.35); margin-bottom: 14px;
  }
  .search-form:focus-within { border-color: #38bdf8; }
  .search-input {
    flex: 1; background: transparent; border: none; outline: none;
    color: #f8fafc; font-size: 16px; padding: 10px 12px;
  }
  .search-btn {
    background: #38bdf8; color: #0f172a; border: none; border-radius: 10px;
    padding: 10px 22px; font-size: 15px; font-weight: 700; cursor: pointer;
  }
  .search-btn:hover { background: #7dd3fc; }
  .meta { font-size: 13px; color: #94a3b8; margin-bottom: 24px; }
  .meta strong { color: #38bdf8; }
  .section-title {
    font-size: 11px; font-weight: 700; letter-spacing: 0.1em;
    text-transform: uppercase; color: #64748b; margin-bottom: 10px;
  }
  .links { display: flex; flex-wrap: wrap; gap: 10px; justify-content: center; margin-bottom: 24px; }
  .chip {
    text-decoration: none; color: #cbd5e1; background: rgba(30,41,59,0.85);
    border: 1px solid #334155; padding: 9px 16px; border-radius: 999px; font-size: 13px; font-weight: 500;
  }
  .chip:hover { border-color: #38bdf8; color: #ffffff; }
  .bm-chip { border-color: #1d4ed8; color: #e0f2fe; }
  .footer { font-size: 12px; color: #64748b; }
</style>
</head>
<body>
  <div class="card">
    <div class="brand">%1</div>
    <form class="search-form" action="%2" method="GET">
      <input class="search-input" type="text" name="%3" placeholder="%4 ile ara..." autofocus required>
      <button class="search-btn" type="submit">Ara</button>
    </form>
    <div class="meta">Varsayılan Arama Motoru: <strong>%4</strong> &bull; %5</div>
    %6
    <div class="links">
      <a class="chip" href="%7">%4 Ana Sayfa</a>
      <a class="chip" href="https://github.com/ArelDemircan/retro-browse">GitHub</a>
      <a class="chip" href="https://tr.wikipedia.org/wiki/Ana_Sayfa">Vikipedi</a>
      <a class="chip" href="https://www.youtube.com">YouTube</a>
    </div>
    <div class="footer">%1 v%8</div>
  </div>
</body>
</html>)HTML")
        .arg(brand, formAction, queryParam, engName, cookieInfo, bmHtml, engHome, QString::fromLatin1(kAppVersion));
}

static void apply_engine_settings(QWebEngineProfile* profile, const ModernConfig& cfg) {
    g_cookies_enabled = cfg.cookies_enabled;
    profile->setPersistentCookiesPolicy(
        cfg.cookies_enabled ? QWebEngineProfile::AllowPersistentCookies : QWebEngineProfile::NoPersistentCookies
    );
    auto* ws = profile->settings();
    ws->setAttribute(QWebEngineSettings::JavascriptEnabled, cfg.js_enabled);
    ws->setAttribute(QWebEngineSettings::LocalStorageEnabled, cfg.cookies_enabled);
    ws->setAttribute(QWebEngineSettings::FullScreenSupportEnabled, true);
    ws->setAttribute(QWebEngineSettings::PluginsEnabled, true);
    ws->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, false);
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setApplicationName(kBrandTitle);
    app.setApplicationVersion(kAppVersion);

    ModernConfig cfg;
    cfg.load();
    BrowserStorage store;
    store.load_bookmarks();
    store.load_history();

    QString data_dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (data_dir.isEmpty()) data_dir = QDir::homePath() + "/.local/share/retro-browse";
    QDir().mkpath(data_dir + "/profile");
    QDir().mkpath(data_dir + "/cache");

    auto* profile = new QWebEngineProfile("RetroBrowseModern", &app);
    profile->setPersistentStoragePath(data_dir + "/profile");
    profile->setCachePath(data_dir + "/cache");
    profile->cookieStore()->setCookieFilter([](const QWebEngineCookieStore::FilterRequest&) {
        return g_cookies_enabled;
    });
    apply_engine_settings(profile, cfg);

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
    win.setWindowTitle(kBrandTitle);
    win.resize(1160, 760);

    auto* central = new QWidget(&win);
    auto* central_lay = new QVBoxLayout(central);
    central_lay->setContentsMargins(0, 0, 0, 0);
    central_lay->setSpacing(0);

    auto* update_bar = new QFrame(central);
    update_bar->setStyleSheet(
        "QFrame { background-color: #1e3a5f; border-bottom: 1px solid #38bdf8; }"
        "QLabel { color: #f8fafc; font-weight: 600; padding: 4px; }"
        "QPushButton { background-color: #38bdf8; color: #0f172a; font-weight: 700; border: none; border-radius: 4px; padding: 4px 12px; }"
        "QPushButton:hover { background-color: #7dd3fc; }"
    );
    auto* upd_lay = new QHBoxLayout(update_bar);
    upd_lay->setContentsMargins(12, 6, 12, 6);
    auto* upd_label = new QLabel(update_bar);
    auto* upd_open_btn = new QPushButton("Güncellemeyi İndir", update_bar);
    auto* upd_close_btn = new QPushButton("Kapat", update_bar);
    upd_close_btn->setStyleSheet("QPushButton { background-color: #334155; color: #e2e8f0; }");
    upd_lay->addWidget(upd_label);
    upd_lay->addStretch();
    upd_lay->addWidget(upd_open_btn);
    upd_lay->addWidget(upd_close_btn);
    update_bar->hide();

    auto* tabs = new QTabWidget(central);
    tabs->setTabsClosable(true);
    tabs->setMovable(true);

    central_lay->addWidget(update_bar);
    central_lay->addWidget(tabs, 1);
    win.setCentralWidget(central);

    auto* tb = win.addToolBar("Navigation");
    tb->setMovable(false);
    auto* btn_back   = new QPushButton("<", &win);
    auto* btn_fwd    = new QPushButton(">", &win);
    auto* btn_reload = new QPushButton("Reload", &win);
    auto* btn_home   = new QPushButton("Home", &win);
    auto* btn_newtab = new QPushButton("+", &win);
    auto* url_bar    = new QLineEdit(&win);
    auto* btn_star   = new QPushButton(QStringLiteral("☆"), &win);
    btn_star->setFixedWidth(34);
    btn_star->setToolTip("Yer İmlerine Ekle / Kaldır");
    auto* btn_go   = new QPushButton("Go", &win);
    auto* btn_bm   = new QPushButton("Bookmarks", &win);
    auto* btn_hist = new QPushButton("History", &win);
    auto* btn_dl   = new QPushButton("Downloads", &win);
    auto* btn_set  = new QPushButton("Settings", &win);

    tb->addWidget(btn_back);
    tb->addWidget(btn_fwd);
    tb->addWidget(btn_reload);
    tb->addWidget(btn_home);
    tb->addWidget(btn_newtab);
    tb->addWidget(url_bar);
    tb->addWidget(btn_star);
    tb->addWidget(btn_go);
    tb->addWidget(btn_bm);
    tb->addWidget(btn_hist);
    tb->addWidget(btn_dl);
    tb->addWidget(btn_set);

    win.addToolBarBreak();
    auto* bm_bar = win.addToolBar("Bookmarks Bar");
    bm_bar->setMovable(false);

    auto update_url_placeholder = [&]() {
        const auto& eng = get_engine(cfg.search_engine);
        url_bar->setPlaceholderText(QString("%1 ile ara veya URL gir...").arg(QString::fromLatin1(eng.name)));
    };
    update_url_placeholder();

    // Downloads Window
    QDialog dl_dlg(&win);
    dl_dlg.setWindowTitle("Downloads");
    dl_dlg.resize(540, 320);
    auto* dl_lay   = new QVBoxLayout(&dl_dlg);
    auto* dl_info  = new QLabel("Save folder: " + cfg.download_dir, &dl_dlg);
    auto* dl_list  = new QListWidget(&dl_dlg);
    auto* dl_clear = new QPushButton("Clear List", &dl_dlg);
    dl_lay->addWidget(dl_info);
    dl_lay->addWidget(dl_list);
    dl_lay->addWidget(dl_clear);
    QObject::connect(dl_clear, &QPushButton::clicked, dl_list, &QListWidget::clear);

    // Kullanici onayli ve cakismasiz indirme
    QObject::connect(profile, &QWebEngineProfile::downloadRequested, [&](QWebEngineDownloadRequest* req) {
        const QString cleanName = sanitize_download_name(req->downloadFileName());
        const QString sourceUrl = req->url().toDisplayString();

        const auto ans = QMessageBox::question(
            &win,
            "İndirme Onayı",
            QString("Bu dosya indirilsin mi?\n\nDosya: %1\nKaynak: %2\nKlasör: %3")
                .arg(cleanName, sourceUrl, cfg.download_dir),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No
        );
        if (ans != QMessageBox::Yes) {
            req->cancel();
            win.statusBar()->showMessage("İndirme iptal edildi: " + cleanName, 3000);
            return;
        }

        QDir().mkpath(cfg.download_dir);
        const QString finalName = unique_download_name(cfg.download_dir, cleanName);
        req->setDownloadDirectory(cfg.download_dir);
        req->setDownloadFileName(finalName);

        auto* item = new QListWidgetItem("Downloading: " + finalName, dl_list);
        win.statusBar()->showMessage("Downloading: " + finalName);
        dl_dlg.show();

        QObject::connect(req, &QWebEngineDownloadRequest::receivedBytesChanged, [req, item, finalName]() {
            qint64 got = req->receivedBytes() / 1024;
            qint64 tot = req->totalBytes() / 1024;
            if (tot > 0) item->setText(QString("Downloading: %1 (%2 / %3 KB)").arg(finalName).arg(got).arg(tot));
            else item->setText(QString("Downloading: %1 (%2 KB)").arg(finalName).arg(got));
        });
        QObject::connect(req, &QWebEngineDownloadRequest::stateChanged,
                         [item, finalName, &win, &cfg](QWebEngineDownloadRequest::DownloadState st) {
            if (st == QWebEngineDownloadRequest::DownloadCompleted) {
                item->setText("Completed: " + finalName + " -> " + cfg.download_dir);
                win.statusBar()->showMessage("Download completed: " + finalName, 5000);
            } else if (st == QWebEngineDownloadRequest::DownloadCancelled) {
                item->setText("Cancelled: " + finalName);
            } else if (st == QWebEngineDownloadRequest::DownloadInterrupted) {
                item->setText("Failed: " + finalName);
            }
        });
        req->accept();
    });

    auto current_view = [tabs]() -> RetroWebView* {
        return dynamic_cast<RetroWebView*>(tabs->currentWidget());
    };

    auto set_url_bar_safe = [url_bar](const QString& text) {
        url_bar->setText(text);
        url_bar->setCursorPosition(0);
    };

    auto update_star_button = [&]() {
        auto* v = current_view();
        if (!v || v->is_newtab_page || v->url().toString() == kNewTabUrl || !v->url().isValid() || v->url().isEmpty()) {
            btn_star->setText(QStringLiteral("☆"));
            btn_star->setStyleSheet("");
            return;
        }
        const bool saved = store.find_bookmark(v->url().toString()) >= 0;
        btn_star->setText(saved ? QStringLiteral("★") : QStringLiteral("☆"));
        btn_star->setStyleSheet(saved ? "color: #eab308; font-weight: bold;" : "");
    };

    auto load_newtab = [&](RetroWebView* view) {
        if (!view) return;
        view->is_newtab_page = true;
        view->setHtml(make_newtab_html(cfg, store), QUrl(kNewTabUrl));
        int idx = tabs->indexOf(view);
        if (idx >= 0) tabs->setTabText(idx, kBrandTitle);
        if (tabs->currentWidget() == view) {
            url_bar->clear();
            update_star_button();
        }
    };

    auto navigate_view = [&](RetroWebView* view, const QUrl& target) {
        if (!view) return;
        if (!target.isValid() || target.isEmpty() || target.toString() == kNewTabUrl) {
            load_newtab(view);
        } else {
            view->is_newtab_page = false;
            view->setUrl(target);
        }
    };

    auto refresh_open_newtabs = [&]() {
        for (int i = 0; i < tabs->count(); ++i) {
            if (auto* v = dynamic_cast<RetroWebView*>(tabs->widget(i))) {
                if (v->is_newtab_page || v->url().toString() == kNewTabUrl) load_newtab(v);
            }
        }
    };

    auto rebuild_bookmarks_bar = [&]() {
        bm_bar->clear();
        for (const auto& b : store.bookmarks) {
            QString lbl = b.title;
            if (lbl.size() > 22) lbl = lbl.left(22) + QStringLiteral("...");
            QAction* act = bm_bar->addAction(QStringLiteral("★ ") + lbl);
            act->setToolTip(b.url);
            QString targetUrl = b.url;
            QObject::connect(act, &QAction::triggered, [&, targetUrl]() {
                navigate_view(current_view(), QUrl(targetUrl));
            });
        }
        bm_bar->setVisible(cfg.show_bookmarks_bar && !store.bookmarks.empty());
    };
    rebuild_bookmarks_bar();

    std::function<RetroWebView*(const QUrl&, bool)> add_tab;
    add_tab = [&](const QUrl& url, bool switch_to) -> RetroWebView* {
        auto* view = new RetroWebView(profile, tabs);
        view->on_new_tab = [&]() -> QWebEngineView* {
            return add_tab(QUrl(), true);
        };
        int idx = tabs->addTab(view, kBrandTitle);
        if (switch_to) tabs->setCurrentIndex(idx);

        QObject::connect(view, &QWebEngineView::titleChanged, [tabs, view](const QString& t) {
            int i = tabs->indexOf(view);
            if (i < 0) return;
            if (view->is_newtab_page || view->url().toString() == kNewTabUrl) {
                tabs->setTabText(i, kBrandTitle);
            } else {
                tabs->setTabText(i, t.isEmpty() ? kBrandTitle : t.left(24));
            }
        });
        QObject::connect(view, &QWebEngineView::urlChanged, [&, tabs, view, url_bar](const QUrl& u) {
            bool is_nt = (u.toString() == kNewTabUrl);
            view->is_newtab_page = is_nt;
            if (tabs->currentWidget() == view) {
                if (is_nt) url_bar->clear();
                else set_url_bar_safe(u.toString());
                update_star_button();
            }
        });
        QObject::connect(view, &QWebEngineView::loadProgress, [tabs, view, &win](int p) {
            if (tabs->currentWidget() == view)
                win.statusBar()->showMessage(p < 100 ? QString("Loading... %1%").arg(p) : "Ready");
        });
        QObject::connect(view, &QWebEngineView::loadFinished, [&, view](bool ok) {
            if (!ok || !cfg.history_enabled || view->is_newtab_page) return;
            const QString u = view->url().toString();
            if (u.isEmpty() || u == kNewTabUrl || u.startsWith("about:")) return;
            store.add_history(u, view->title());
        });

        if (url.isValid() && !url.isEmpty()) navigate_view(view, url);
        return view;
    };

    // GitHub Releases guncelleme kontrolu
    auto* net_mgr = new QNetworkAccessManager(&win);
    QString latest_release_url = kReleasesUrl;

    auto check_for_updates = [&](bool interactive) {
        QNetworkRequest req{QUrl(kLatestApiUrl)};
        req.setRawHeader("User-Agent", QByteArray("RetroBrowse/") + kAppVersion);
        req.setRawHeader("Accept", "application/vnd.github+json");

        QNetworkReply* reply = net_mgr->get(req);
        QObject::connect(reply, &QNetworkReply::finished, [&, reply, interactive]() {
            reply->deleteLater();
            if (reply->error() != QNetworkReply::NoError) {
                if (interactive) {
                    QMessageBox::warning(&win, "Güncelleme Kontrolü",
                                         "Güncelleme kontrolü başarısız oldu:\n" + reply->errorString());
                }
                return;
            }
            const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
            if (!doc.isObject()) return;
            const QJsonObject obj = doc.object();
            const QString tag = obj.value("tag_name").toString().trimmed();
            const QString html_url = obj.value("html_url").toString().trimmed();
            if (!html_url.isEmpty()) latest_release_url = html_url;

            if (!tag.isEmpty() && is_newer_version(tag, kAppVersion)) {
                upd_label->setText(QString("Yeni Retro Browse sürümü mevcut: %1 (Mevcut: v%2)").arg(tag, kAppVersion));
                update_bar->show();
                win.statusBar()->showMessage("Yeni güncelleme mevcut: " + tag, 8000);
            } else if (interactive) {
                QMessageBox::information(&win, "Güncelleme Kontrolü",
                                         QString("Retro Browse güncel! (v%1)").arg(kAppVersion));
            }
        });
    };

    QObject::connect(upd_open_btn, &QPushButton::clicked, [&]() { add_tab(QUrl(latest_release_url), true); });
    QObject::connect(upd_close_btn, &QPushButton::clicked, update_bar, &QFrame::hide);

    QObject::connect(tabs, &QTabWidget::currentChanged, [&](int) {
        if (auto* v = current_view()) {
            if (v->is_newtab_page || v->url().toString() == kNewTabUrl) url_bar->clear();
            else set_url_bar_safe(v->url().toString());
        }
        update_star_button();
    });
    QObject::connect(tabs, &QTabWidget::tabCloseRequested, [&](int idx) {
        if (tabs->count() <= 1) {
            navigate_view(current_view(), cfg.resolve_input(cfg.home_url));
            return;
        }
        QWidget* w = tabs->widget(idx);
        tabs->removeTab(idx);
        w->deleteLater();
    });

    auto navigate_current = [&]() {
        if (auto* v = current_view()) navigate_view(v, cfg.resolve_input(url_bar->text()));
    };
    QObject::connect(btn_go, &QPushButton::clicked, navigate_current);
    QObject::connect(url_bar, &QLineEdit::returnPressed, navigate_current);
    QObject::connect(btn_back, &QPushButton::clicked, [&]() { if (auto* v = current_view()) v->back(); });
    QObject::connect(btn_fwd, &QPushButton::clicked, [&]() { if (auto* v = current_view()) v->forward(); });
    QObject::connect(btn_reload, &QPushButton::clicked, [&]() {
        if (auto* v = current_view()) {
            if (v->is_newtab_page || v->url().toString() == kNewTabUrl) load_newtab(v);
            else v->reload();
        }
    });
    QObject::connect(btn_home, &QPushButton::clicked, [&]() {
        navigate_view(current_view(), cfg.resolve_input(cfg.home_url));
    });
    QObject::connect(btn_newtab, &QPushButton::clicked, [&]() {
        add_tab(cfg.resolve_input(cfg.home_url), true);
    });
    QObject::connect(btn_star, &QPushButton::clicked, [&]() {
        auto* v = current_view();
        if (!v || v->is_newtab_page || v->url().toString() == kNewTabUrl || !v->url().isValid() || v->url().isEmpty()) {
            win.statusBar()->showMessage("Yeni sekme sayfası yer imlerine eklenemez.", 3000);
            return;
        }
        const bool added = store.toggle_bookmark(v->url().toString(), v->title());
        update_star_button();
        rebuild_bookmarks_bar();
        refresh_open_newtabs();
        win.statusBar()->showMessage(added ? "Yer imlerine eklendi." : "Yer imlerinden kaldırıldı.", 3000);
    });
    QObject::connect(btn_dl, &QPushButton::clicked, [&]() {
        dl_info->setText("Save folder: " + cfg.download_dir);
        dl_dlg.show();
        dl_dlg.raise();
    });

    // Bookmarks Manager Dialog
    QObject::connect(btn_bm, &QPushButton::clicked, [&]() {
        QDialog dlg(&win);
        dlg.setWindowTitle("Bookmarks - Retro Browse");
        dlg.resize(620, 400);
        auto* lay = new QVBoxLayout(&dlg);
        auto* list = new QListWidget(&dlg);
        lay->addWidget(list, 1);

        auto refill = [&]() {
            list->clear();
            for (std::size_t i = 0; i < store.bookmarks.size(); ++i) {
                const auto& b = store.bookmarks[i];
                auto* it = new QListWidgetItem(QString("%1  —  %2").arg(b.title, b.url), list);
                it->setData(Qt::UserRole, static_cast<int>(i));
            }
        };
        refill();

        auto* row = new QHBoxLayout();
        auto* open_btn   = new QPushButton("Open", &dlg);
        auto* newtab_btn = new QPushButton("Open in New Tab", &dlg);
        auto* rename_btn = new QPushButton("Rename", &dlg);
        auto* del_btn    = new QPushButton("Delete", &dlg);
        auto* clr_btn    = new QPushButton("Clear All", &dlg);
        row->addWidget(open_btn);
        row->addWidget(newtab_btn);
        row->addWidget(rename_btn);
        row->addWidget(del_btn);
        row->addStretch();
        row->addWidget(clr_btn);
        lay->addLayout(row);

        auto open_selected = [&](bool in_new_tab) {
            auto* it = list->currentItem();
            if (!it) return;
            const int idx = it->data(Qt::UserRole).toInt();
            if (idx < 0 || static_cast<std::size_t>(idx) >= store.bookmarks.size()) return;
            QUrl u(store.bookmarks[static_cast<std::size_t>(idx)].url);
            if (in_new_tab) add_tab(u, true);
            else navigate_view(current_view(), u);
            dlg.accept();
        };

        QObject::connect(list, &QListWidget::itemDoubleClicked, [&](QListWidgetItem*) { open_selected(false); });
        QObject::connect(open_btn, &QPushButton::clicked, [&]() { open_selected(false); });
        QObject::connect(newtab_btn, &QPushButton::clicked, [&]() { open_selected(true); });
        QObject::connect(rename_btn, &QPushButton::clicked, [&]() {
            auto* it = list->currentItem();
            if (!it) return;
            const int idx = it->data(Qt::UserRole).toInt();
            if (idx < 0 || static_cast<std::size_t>(idx) >= store.bookmarks.size()) return;
            bool ok = false;
            QString nt = QInputDialog::getText(&dlg, "Rename Bookmark", "Title:",
                                               QLineEdit::Normal, store.bookmarks[static_cast<std::size_t>(idx)].title, &ok);
            if (ok && !nt.trimmed().isEmpty()) {
                store.bookmarks[static_cast<std::size_t>(idx)].title = sanitize_tsv(nt);
                store.save_bookmarks();
                refill();
                rebuild_bookmarks_bar();
                refresh_open_newtabs();
            }
        });
        QObject::connect(del_btn, &QPushButton::clicked, [&]() {
            auto* it = list->currentItem();
            if (!it) return;
            const int idx = it->data(Qt::UserRole).toInt();
            if (idx < 0 || static_cast<std::size_t>(idx) >= store.bookmarks.size()) return;
            store.bookmarks.erase(store.bookmarks.begin() + idx);
            store.save_bookmarks();
            refill();
            update_star_button();
            rebuild_bookmarks_bar();
            refresh_open_newtabs();
        });
        QObject::connect(clr_btn, &QPushButton::clicked, [&]() {
            store.bookmarks.clear();
            store.save_bookmarks();
            refill();
            update_star_button();
            rebuild_bookmarks_bar();
            refresh_open_newtabs();
        });
        dlg.exec();
    });

    // History Dialog
    QObject::connect(btn_hist, &QPushButton::clicked, [&]() {
        QDialog dlg(&win);
        dlg.setWindowTitle("History - Retro Browse");
        dlg.resize(680, 440);
        auto* lay = new QVBoxLayout(&dlg);
        auto* filter_in = new QLineEdit(&dlg);
        filter_in->setPlaceholderText("Geçmişte ara (başlık veya URL)...");
        auto* list = new QListWidget(&dlg);
        lay->addWidget(filter_in);
        lay->addWidget(list, 1);

        auto refill = [&]() {
            const QString q = filter_in->text().trimmed().toLower();
            list->clear();
            for (int i = static_cast<int>(store.history.size()) - 1; i >= 0; --i) {
                const auto& h = store.history[static_cast<std::size_t>(i)];
                if (!q.isEmpty() && !h.title.toLower().contains(q) && !h.url.toLower().contains(q)) continue;
                auto* it = new QListWidgetItem(QString("[%1]  %2  —  %3").arg(h.timestamp, h.title, h.url), list);
                it->setData(Qt::UserRole, i);
            }
        };
        refill();
        QObject::connect(filter_in, &QLineEdit::textChanged, [&](const QString&) { refill(); });

        auto* row = new QHBoxLayout();
        auto* open_btn   = new QPushButton("Open", &dlg);
        auto* newtab_btn = new QPushButton("Open in New Tab", &dlg);
        auto* del_btn    = new QPushButton("Delete Selected", &dlg);
        auto* clr_btn    = new QPushButton("Clear History", &dlg);
        row->addWidget(open_btn);
        row->addWidget(newtab_btn);
        row->addWidget(del_btn);
        row->addStretch();
        row->addWidget(clr_btn);
        lay->addLayout(row);

        auto open_selected = [&](bool in_new_tab) {
            auto* it = list->currentItem();
            if (!it) return;
            const int idx = it->data(Qt::UserRole).toInt();
            if (idx < 0 || static_cast<std::size_t>(idx) >= store.history.size()) return;
            QUrl u(store.history[static_cast<std::size_t>(idx)].url);
            if (in_new_tab) add_tab(u, true);
            else navigate_view(current_view(), u);
            dlg.accept();
        };

        QObject::connect(list, &QListWidget::itemDoubleClicked, [&](QListWidgetItem*) { open_selected(false); });
        QObject::connect(open_btn, &QPushButton::clicked, [&]() { open_selected(false); });
        QObject::connect(newtab_btn, &QPushButton::clicked, [&]() { open_selected(true); });
        QObject::connect(del_btn, &QPushButton::clicked, [&]() {
            auto* it = list->currentItem();
            if (!it) return;
            const int idx = it->data(Qt::UserRole).toInt();
            if (idx < 0 || static_cast<std::size_t>(idx) >= store.history.size()) return;
            store.history.erase(store.history.begin() + idx);
            store.save_history();
            refill();
        });
        QObject::connect(clr_btn, &QPushButton::clicked, [&]() {
            store.history.clear();
            store.save_history();
            refill();
            win.statusBar()->showMessage("Tarama geçmişi temizlendi.", 3000);
        });
        dlg.exec();
    });

    // Settings Dialog
    QObject::connect(btn_set, &QPushButton::clicked, [&]() {
        QDialog dlg(&win);
        dlg.setWindowTitle("Settings - Retro Browse");
        dlg.resize(520, 350);
        auto* form = new QFormLayout(&dlg);

        auto* se_box = new QComboBox(&dlg);
        for (const auto& e : kEngines) {
            se_box->addItem(QString::fromLatin1(e.name), QString::fromLatin1(e.id));
        }
        int se_idx = se_box->findData(cfg.search_engine);
        if (se_idx >= 0) se_box->setCurrentIndex(se_idx);

        auto* home_in    = new QLineEdit(cfg.home_url, &dlg);
        home_in->setPlaceholderText("retro:newtab");
        auto* dl_in      = new QLineEdit(cfg.download_dir, &dlg);
        auto* js_chk     = new QCheckBox("Enable JavaScript (Modern Web)", &dlg);
        js_chk->setChecked(cfg.js_enabled);
        auto* cookie_chk = new QCheckBox("Enable & Save Cookies (Oturumları Hatırla)", &dlg);
        cookie_chk->setChecked(cfg.cookies_enabled);
        auto* hist_chk   = new QCheckBox("Save Browsing History (Tarama Geçmişini Kaydet)", &dlg);
        hist_chk->setChecked(cfg.history_enabled);
        auto* bmbar_chk  = new QCheckBox("Show Bookmarks Bar (Yer İmleri Çubuğunu Göster)", &dlg);
        bmbar_chk->setChecked(cfg.show_bookmarks_bar);

        QObject::connect(se_box, QOverload<int>::of(&QComboBox::currentIndexChanged), [se_box, home_in](int) {
            if (is_known_engine_home(home_in->text().trimmed())) {
                const auto& eng = get_engine(se_box->currentData().toString());
                home_in->setText(QString::fromLatin1(eng.home_url));
            }
        });

        auto* tools_row = new QHBoxLayout();
        auto* clear_cookies_btn = new QPushButton("Çerezleri Temizle", &dlg);
        auto* check_upd_btn     = new QPushButton("Güncellemeleri Kontrol Et", &dlg);
        tools_row->addWidget(clear_cookies_btn);
        tools_row->addWidget(check_upd_btn);
        tools_row->addStretch();

        QObject::connect(clear_cookies_btn, &QPushButton::clicked, [&]() {
            profile->cookieStore()->deleteAllCookies();
            win.statusBar()->showMessage("Tüm çerezler temizlendi.", 4000);
            QMessageBox::information(&dlg, "Çerezler", "Tüm kayıtlı çerezler temizlendi.");
        });
        QObject::connect(check_upd_btn, &QPushButton::clicked, [&]() { check_for_updates(true); });

        form->addRow("Search Engine:", se_box);
        form->addRow("Home / New Tab:", home_in);
        form->addRow("Download Folder:", dl_in);
        form->addRow("JavaScript:", js_chk);
        form->addRow("Cookies:", cookie_chk);
        form->addRow("History:", hist_chk);
        form->addRow("Bookmarks Bar:", bmbar_chk);
        form->addRow("Tools:", tools_row);

        auto* row = new QHBoxLayout();
        auto* save_btn   = new QPushButton("Save", &dlg);
        auto* cancel_btn = new QPushButton("Cancel", &dlg);
        row->addStretch();
        row->addWidget(cancel_btn);
        row->addWidget(save_btn);
        form->addRow(row);

        QObject::connect(cancel_btn, &QPushButton::clicked, &dlg, &QDialog::reject);
        QObject::connect(save_btn, &QPushButton::clicked, [&]() {
            cfg.search_engine = se_box->currentData().toString();
            cfg.home_url = home_in->text().trimmed();
            if (cfg.home_url.isEmpty()) cfg.home_url = kNewTabUrl;
            cfg.download_dir = dl_in->text().trimmed();
            cfg.js_enabled = js_chk->isChecked();
            cfg.cookies_enabled = cookie_chk->isChecked();
            cfg.history_enabled = hist_chk->isChecked();
            cfg.show_bookmarks_bar = bmbar_chk->isChecked();
            cfg.save();

            apply_engine_settings(profile, cfg);
            update_url_placeholder();
            rebuild_bookmarks_bar();
            refresh_open_newtabs();
            dl_info->setText("Save folder: " + cfg.download_dir);
            win.statusBar()->showMessage("Settings saved.", 4000);
            dlg.accept();
        });
        dlg.exec();
    });

    QUrl start_url = initial_arg.isEmpty() ? cfg.resolve_input(cfg.home_url) : cfg.resolve_input(initial_arg);
    add_tab(start_url, true);
    win.statusBar()->showMessage(QString("Ready [%1 v%2]").arg(kBrandTitle, kAppVersion));
    win.show();

    QTimer::singleShot(1200, &win, [&]() { check_for_updates(false); });
    return app.exec();
}
