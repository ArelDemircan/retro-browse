#include <stddef.h>
#include <stdint.h>
// RETRO_WIN32_PATCHED
#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <direct.h>
  #include <windows.h>
#else
  #include <sys/stat.h>
  #include <unistd.h>
#endif

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Browser.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Help_View.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Tabs.H>
#include <FL/Fl_Window.H>
#include <FL/fl_ask.H>
#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

static const char* kLegacyVersion = "0.8.1";
static const char* kBrandTitle    = "Retro Browse";
static const char* kLatestApiUrl  = "https://api.github.com/repos/ArelDemircan/retro-browse/releases/latest";
static const char* kReleasesUrl   = "https://github.com/ArelDemircan/retro-browse/releases/latest";

static const std::size_t kMaxTabHistory    = 40;
static const std::size_t kMaxSavedHistory  = 500;
static const std::size_t kKeepTail         = 24;
static const std::size_t kMaxDownloadBytes = 25 * 1024 * 1024;

struct SearchEngineDef {
    const char* id;
    const char* label;
    const char* home_url;
    const char* search_prefix;
};

static const SearchEngineDef kEngines[] = {
    {"ddg",      "DuckDuckGo Lite", "https://lite.duckduckgo.com/lite/",       "https://lite.duckduckgo.com/lite/?q="},
    {"google",   "Google",          "https://www.google.com",                  "https://www.google.com/search?q="},
    {"bing",     "Bing",            "https://www.bing.com",                    "https://www.bing.com/search?q="},
    {"brave",    "Brave Search",    "https://search.brave.com",                "https://search.brave.com/search?q="},
    {"frogfind", "FrogFind",        "http://frogfind.com/",                    "http://frogfind.com/?q="},
    {"wiki_tr",  "Wikipedia (TR)",  "https://tr.wikipedia.org/wiki/Ana_Sayfa", "https://tr.wikipedia.org/w/index.php?search="},
    {"wiki_en",  "Wikipedia (EN)",  "https://en.wikipedia.org/wiki/Main_Page", "https://en.wikipedia.org/w/index.php?search="}
};
static const std::size_t kEngineCount = sizeof(kEngines) / sizeof(kEngines[0]);

static const SearchEngineDef& find_engine(const std::string& id) {
    for (std::size_t i = 0; i < kEngineCount; ++i) {
        if (id == kEngines[i].id) return kEngines[i];
    }
    return kEngines[0];
}

static std::string to_lower(const std::string& s) {
    std::string out(s);
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(out[i])));
    return out;
}
static std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}
static std::string sanitize_tsv(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        out += (c == '\t' || c == '\r' || c == '\n') ? ' ' : c;
    }
    return trim(out);
}
static std::string current_timestamp() {
    std::time_t now = std::time(NULL);
    std::tm* lt = std::localtime(&now);
    char buf[32] = "0000-00-00 00:00";
    if (lt) std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", lt);
    return std::string(buf);
}
static bool starts_with(const std::string& s, const std::string& p) {
    return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}
static bool ends_with(const std::string& s, const std::string& p) {
    return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}
static std::string escape_html(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}
static bool file_exists(const std::string& p) {
    if (p.empty()) return false;
    std::FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}
static void restrict_file_perms(const std::string& p) {
#if !defined(_WIN32)
    chmod(p.c_str(), 0600);
#else
    (void)p;
#endif
}
static void make_dir_one(const std::string& d) {
#if defined(_WIN32)
    if (d.size() == 2 && d[1] == ':') return;
    _mkdir(d.c_str());
#else
    mkdir(d.c_str(), 0700);
#endif
}
static void ensure_dir(const std::string& path) {
    std::string cur;
    for (std::size_t i = 0; i < path.size(); ++i) {
        cur += path[i];
        if ((path[i] == '/' || path[i] == '\\') && cur.size() > 1) make_dir_one(cur);
    }
    if (!cur.empty()) make_dir_one(cur);
}
static std::string get_home_dir() {
#if defined(_WIN32)
    const char* h = std::getenv("USERPROFILE");
    if (h && *h) return std::string(h);
#endif
    const char* h2 = std::getenv("HOME");
    return (h2 && *h2) ? std::string(h2) : ".";
}
// Calisma klasorunden (./cacert.pem) sertifika yuklenmez; Linux'ta /proc/self/exe kullanilir
static std::string find_ca_bundle(const char* argv0) {
    (void)argv0;
    const char* env_ca = std::getenv("RETRO_CA_BUNDLE");
    if (env_ca && *env_ca && file_exists(env_ca)) return std::string(env_ca);
    std::string dir;
#if defined(_WIN32)
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        std::string full(buf, n);
        std::size_t p = full.find_last_of("/\\");
        if (p != std::string::npos) dir = full.substr(0, p);
    }
#elif defined(__linux__)
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        std::string full(buf);
        std::size_t p = full.find_last_of('/');
        if (p != std::string::npos) dir = (p == 0 ? "/" : full.substr(0, p));
    }
#endif
    if (!dir.empty()) {
        const char* rels[] = { "/cacert.pem", "/../share/retro-browse/cacert.pem" };
        for (std::size_t i = 0; i < 2; ++i) {
            std::string c = dir + rels[i];
            if (file_exists(c)) return c;
        }
    }
    return "";
}
static bool is_known_engine_home(const std::string& url) {
    std::string u = to_lower(trim(url));
    while (!u.empty() && u[u.size() - 1] == '/') u.erase(u.size() - 1);
    for (std::size_t i = 0; i < kEngineCount; ++i) {
        std::string h = to_lower(kEngines[i].home_url);
        while (!h.empty() && h[h.size() - 1] == '/') h.erase(h.size() - 1);
        if (u == h) return true;
    }
    return false;
}
static void parse_semver(const std::string& raw, int out[3]) {
    out[0] = out[1] = out[2] = 0;
    std::string v = trim(raw);
    if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(0, 1);
    std::size_t dash = v.find('-');
    if (dash != std::string::npos) v = v.substr(0, dash);
    int idx = 0;
    std::size_t start = 0;
    while (idx < 3 && start <= v.size()) {
        std::size_t dot = v.find('.', start);
        std::string part = (dot == std::string::npos) ? v.substr(start) : v.substr(start, dot - start);
        out[idx++] = std::atoi(part.c_str());
        if (dot == std::string::npos) break;
        start = dot + 1;
    }
}
static bool is_newer_version(const std::string& remote, const std::string& current) {
    int r[3], c[3];
    parse_semver(remote, r);
    parse_semver(current, c);
    for (int i = 0; i < 3; ++i) {
        if (r[i] != c[i]) return r[i] > c[i];
    }
    return false;
}
static std::string extract_json_string(const std::string& json, const std::string& key) {
    std::string pat = "\"" + key + "\"";
    std::size_t p = json.find(pat);
    if (p == std::string::npos) return "";
    p = json.find(':', p + pat.size());
    if (p == std::string::npos) return "";
    p = json.find('"', p + 1);
    if (p == std::string::npos) return "";
    ++p;
    std::string out;
    while (p < json.size() && json[p] != '"') {
        if (json[p] == '\\' && p + 1 < json.size()) { ++p; out += json[p++]; }
        else out += json[p++];
    }
    return out;
}

struct BookmarkEntry { std::string url, title; };
struct HistoryEntry  { std::string timestamp, url, title; };

struct LegacyConfig {
    std::string search_engine;
    std::string home_url;
    std::string download_dir;
    std::size_t max_fetch_kb;
    std::size_t max_js_kb;
    bool cookies_enabled;
    bool history_enabled;

    LegacyConfig()
        : search_engine("ddg"), home_url("retro:home"),
          download_dir(get_home_dir() + "/Downloads"),
          max_fetch_kb(512), max_js_kb(64), cookies_enabled(true), history_enabled(true) {}

    std::string config_dir() const { return get_home_dir() + "/.config/retro-browse"; }
    std::string path() const { return config_dir() + "/legacy.conf"; }
    std::string cookie_path() const { return config_dir() + "/cookies.txt"; }
    std::string bookmarks_path() const { return config_dir() + "/bookmarks.tsv"; }
    std::string history_path() const { return config_dir() + "/history.tsv"; }

    void load() {
        std::ifstream f(path().c_str());
        std::string line;
        while (std::getline(f, line)) {
            std::size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = trim(line.substr(0, eq));
            std::string v = trim(line.substr(eq + 1));
            if (k == "search_engine" && !v.empty()) search_engine = v;
            else if (k == "home_url" && !v.empty()) home_url = v;
            else if (k == "download_dir" && !v.empty()) download_dir = v;
            else if (k == "max_fetch_kb") { int n = std::atoi(v.c_str()); if (n >= 64) max_fetch_kb = static_cast<std::size_t>(n); }
            else if (k == "max_js_kb") { int n = std::atoi(v.c_str()); if (n >= 8) max_js_kb = static_cast<std::size_t>(n); }
            else if (k == "cookies_enabled") cookies_enabled = (v != "0" && to_lower(v) != "false");
            else if (k == "history_enabled") history_enabled = (v != "0" && to_lower(v) != "false");
        }
    }
    void save() const {
        ensure_dir(config_dir());
        std::ofstream f(path().c_str(), std::ios::out | std::ios::trunc);
        if (!f) return;
        f << "search_engine=" << search_engine << "\n"
          << "home_url=" << home_url << "\n"
          << "download_dir=" << download_dir << "\n"
          << "max_fetch_kb=" << max_fetch_kb << "\n"
          << "max_js_kb=" << max_js_kb << "\n"
          << "cookies_enabled=" << (cookies_enabled ? "1" : "0") << "\n"
          << "history_enabled=" << (history_enabled ? "1" : "0") << "\n";
        f.close();
        restrict_file_perms(path());
    }
};

struct ParsedUrl {
    std::string scheme, authority, host, path;
    bool valid;
    ParsedUrl() : valid(false) {}
};
static ParsedUrl parse_url(const std::string& url) {
    ParsedUrl u;
    std::size_t sp = url.find("://");
    if (sp == std::string::npos) return u;
    u.scheme = to_lower(url.substr(0, sp));
    if (u.scheme != "http" && u.scheme != "https") return u;
    std::size_t rs = sp + 3;
    std::size_t ae = url.find_first_of("/?#", rs);
    if (ae == std::string::npos) { u.authority = url.substr(rs); u.path = "/"; }
    else {
        u.authority = url.substr(rs, ae - rs);
        std::size_t hp = url.find('#', ae);
        u.path = url.substr(ae, hp == std::string::npos ? std::string::npos : hp - ae);
        if (u.path.empty() || u.path[0] != '/') u.path = "/" + u.path;
    }
    if (u.authority.empty()) return u;
    std::size_t at = u.authority.rfind('@');
    std::string hp = (at == std::string::npos) ? u.authority : u.authority.substr(at + 1);
    std::size_t col = hp.find(':');
    u.host = to_lower(col == std::string::npos ? hp : hp.substr(0, col));
    u.valid = !u.host.empty();
    return u;
}
static std::string resolve_url(const std::string& base_url, const std::string& raw_href) {
    std::string href = trim(raw_href);
    std::size_t hp = href.find('#');
    if (hp != std::string::npos) href = href.substr(0, hp);
    if (href.empty()) return "";
    std::string low = to_lower(href);
    if (starts_with(low, "javascript:") || starts_with(low, "mailto:") ||
        starts_with(low, "tel:") || starts_with(low, "data:")) return "";
    if (starts_with(low, "http://") || starts_with(low, "https://")) return href;
    ParsedUrl base = parse_url(base_url);
    if (!base.valid) return "";
    if (starts_with(href, "//")) return base.scheme + ":" + href;
    if (href[0] == '/') return base.scheme + "://" + base.authority + href;
    std::size_t qp = base.path.find('?');
    std::string only = (qp == std::string::npos) ? base.path : base.path.substr(0, qp);
    if (href[0] == '?') return base.scheme + "://" + base.authority + only + href;
    std::size_t ls = only.rfind('/');
    std::string dir = (ls == std::string::npos) ? "/" : only.substr(0, ls + 1);
    return base.scheme + "://" + base.authority + dir + href;
}
static std::string check_blocked_url(const std::string& url) {
    ParsedUrl u = parse_url(url);
    if (!u.valid) return "";
    const char* kHosts[] = { "googletagmanager.com","google-analytics.com","doubleclick.net","googlesyndication.com","connect.facebook.net" };
    for (std::size_t i = 0; i < 5; ++i) {
        std::string d(kHosts[i]);
        if (u.host == d || ends_with(u.host, "." + d)) return "Blocked JS/tracker host (0 bytes): " + u.host;
    }
    std::size_t qp = u.path.find('?');
    std::string cp = to_lower(qp == std::string::npos ? u.path : u.path.substr(0, qp));
    const char* kExts[] = { ".js",".mjs",".cjs",".jsx",".ts",".tsx",".wasm",".map" };
    for (std::size_t i = 0; i < 8; ++i)
        if (ends_with(cp, kExts[i])) return "Blocked JavaScript/WASM file (0 bytes): " + cp;
    return "";
}
static std::string suggest_filename(const std::string& url) {
    ParsedUrl u = parse_url(url);
    std::string p = u.path;
    std::size_t qp = p.find('?');
    if (qp != std::string::npos) p = p.substr(0, qp);
    std::size_t sl = p.rfind('/');
    std::string name = (sl == std::string::npos) ? p : p.substr(sl + 1);
    std::string safe;
    for (std::size_t i = 0; i < name.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(name[i]);
        if (std::isalnum(c) || c == '.' || c == '-' || c == '_') safe += static_cast<char>(c);
    }
    while (!safe.empty() && safe[0] == '.') safe.erase(0, 1);
    return safe.empty() ? "download.bin" : safe;
}
static std::string unique_dest_path(const std::string& dir, const std::string& raw_name) {
    std::string name = raw_name;
    while (!name.empty() && name[0] == '.') name.erase(0, 1);
    if (name.empty()) name = "download.bin";

    std::size_t dot = name.rfind('.');
    std::string base = (dot == std::string::npos) ? name : name.substr(0, dot);
    std::string ext  = (dot == std::string::npos) ? "" : name.substr(dot);

    std::string candidate = dir + "/" + name;
    int idx = 1;
    while (file_exists(candidate) || file_exists(candidate + ".part")) {
        std::ostringstream oss;
        oss << dir << "/" << base << " (" << idx++ << ")" << ext;
        candidate = oss.str();
    }
    return candidate;
}

class StreamScriptFilter {
public:
    explicit StreamScriptFilter(std::size_t max_out) : max_out_(max_out), in_script_(false), skipped_(0) {}
    void feed(const char* data, std::size_t len) {
        std::string buf = carry_;
        buf.append(data, len);
        carry_.clear();
        while (!buf.empty()) {
            if (!in_script_) {
                std::size_t pos = find_open(buf);
                if (pos == std::string::npos) {
                    if (buf.size() > kKeepTail) { append_kept(buf.data(), buf.size() - kKeepTail); carry_ = buf.substr(buf.size() - kKeepTail); }
                    else carry_ = buf;
                    break;
                }
                append_kept(buf.data(), pos);
                buf.erase(0, pos + 7);
                in_script_ = true;
            } else {
                std::size_t clen = 0, pos = find_close(buf, clen);
                if (pos == std::string::npos) {
                    if (buf.size() > kKeepTail) { skipped_ += buf.size() - kKeepTail; carry_ = buf.substr(buf.size() - kKeepTail); }
                    else carry_ = buf;
                    break;
                }
                skipped_ += pos + clen;
                buf.erase(0, pos + clen);
                in_script_ = false;
            }
        }
    }
    void finish() {
        if (!in_script_ && !carry_.empty()) append_kept(carry_.data(), carry_.size());
        else if (in_script_) skipped_ += carry_.size();
        carry_.clear();
    }
    const std::string& output() const { return kept_; }
    std::size_t skipped_bytes() const { return skipped_; }
private:
    static bool match_ci(const std::string& s, std::size_t p, const char* lit, std::size_t n) {
        if (p + n > s.size()) return false;
        for (std::size_t i = 0; i < n; ++i)
            if (std::tolower(static_cast<unsigned char>(s[p + i])) != lit[i]) return false;
        return true;
    }
    static std::size_t find_open(const std::string& s) {
        std::size_t p = 0;
        while ((p = s.find('<', p)) != std::string::npos) {
            if (match_ci(s, p, "<script", 7) && p + 7 < s.size()) {
                char nx = s[p + 7];
                if (std::isspace(static_cast<unsigned char>(nx)) || nx == '>' || nx == '/') return p;
            }
            ++p;
        }
        return std::string::npos;
    }
    static std::size_t find_close(const std::string& s, std::size_t& out_len) {
        std::size_t p = 0;
        while ((p = s.find('<', p)) != std::string::npos) {
            if (match_ci(s, p, "</script", 8)) {
                std::size_t j = p + 8;
                while (j < s.size() && std::isspace(static_cast<unsigned char>(s[j]))) ++j;
                if (j < s.size() && s[j] == '>') { out_len = (j - p) + 1; return p; }
            }
            ++p;
        }
        return std::string::npos;
    }
    void append_kept(const char* d, std::size_t n) {
        if (kept_.size() >= max_out_) return;
        kept_.append(d, std::min(n, max_out_ - kept_.size()));
    }
    std::size_t max_out_; bool in_script_; std::size_t skipped_; std::string carry_, kept_;
};

static bool in_word_list(const std::string& tag, const char* const* list, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) if (tag == list[i]) return true;
    return false;
}
static std::string extract_href_attr(const std::string& inner) {
    std::size_t i = 0;
    while (i < inner.size() && !std::isspace(static_cast<unsigned char>(inner[i]))) ++i;
    while (i < inner.size()) {
        while (i < inner.size() && std::isspace(static_cast<unsigned char>(inner[i]))) ++i;
        std::size_t ns = i;
        while (i < inner.size() && !std::isspace(static_cast<unsigned char>(inner[i])) && inner[i] != '=' && inner[i] != '/') ++i;
        std::string name = to_lower(inner.substr(ns, i - ns));
        while (i < inner.size() && std::isspace(static_cast<unsigned char>(inner[i]))) ++i;
        std::string val;
        if (i < inner.size() && inner[i] == '=') {
            ++i;
            while (i < inner.size() && std::isspace(static_cast<unsigned char>(inner[i]))) ++i;
            if (i < inner.size() && (inner[i] == '"' || inner[i] == '\'')) {
                char q = inner[i++]; std::size_t vs = i;
                while (i < inner.size() && inner[i] != q) ++i;
                val = inner.substr(vs, i - vs);
                if (i < inner.size()) ++i;
            } else {
                std::size_t vs = i;
                while (i < inner.size() && !std::isspace(static_cast<unsigned char>(inner[i]))) ++i;
                val = inner.substr(vs, i - vs);
            }
        }
        if (name == "href") return val;
        if (name.empty() && i < inner.size()) ++i;
    }
    return "";
}
static std::string register_link(std::vector<std::string>& links, const std::string& url) {
    std::size_t idx = links.size();
    links.push_back(url);
    return "retro_link_" + std::to_string(idx);
}
static std::string clean_html(
    const std::string& src, const std::string& base_url,
    std::size_t max_out, const std::string& notice, std::string& out_title, std::vector<std::string>& out_links
) {
    static const char* const kSkip[] = {"script","style","noscript","svg","iframe","canvas","video","audio","object","embed","template","head","select","textarea","option","button"};
    static const char* const kAllow[] = {"h1","h2","h3","h4","h5","h6","p","b","i","u","ul","ol","li","pre","code","blockquote","table","tr","td","th"};
    static const char* const kBlock[] = {"div","section","article","main","header","footer","nav"};
    out_links.clear();
    std::string body, title_text;
    body.reserve(std::min<std::size_t>(src.size(), max_out));
    std::vector<bool> open_links;
    int skip_depth = 0; bool in_title = false, last_br = false;
    std::size_t i = 0;
    while (i < src.size() && body.size() < max_out) {
        if (src[i] == '<') {
            if (i + 3 < src.size() && src.compare(i, 4, "<!--") == 0) {
                std::size_t ec = src.find("-->", i + 4);
                i = (ec == std::string::npos) ? src.size() : ec + 3; continue;
            }
            std::size_t j = i + 1; char q = 0;
            while (j < src.size()) {
                char c = src[j];
                if (q) { if (c == q) q = 0; }
                else { if (c == '"' || c == '\'') q = c; else if (c == '>') break; }
                ++j;
            }
            if (j >= src.size()) break;
            std::string inner = trim(src.substr(i + 1, j - i - 1));
            i = j + 1;
            if (inner.empty() || inner[0] == '!' || inner[0] == '?') continue;
            bool is_close = (inner[0] == '/');
            std::size_t ns = is_close ? 1 : 0;
            while (ns < inner.size() && std::isspace(static_cast<unsigned char>(inner[ns]))) ++ns;
            std::size_t ne = ns;
            while (ne < inner.size() && std::isalnum(static_cast<unsigned char>(inner[ne]))) ++ne;
            std::string tag = to_lower(inner.substr(ns, ne - ns));
            bool self_close = (!is_close && inner[inner.size() - 1] == '/');
            if (tag.empty()) continue;
            if (tag == "title") in_title = !is_close;
            if (in_word_list(tag, kSkip, 16)) {
                if (!self_close) skip_depth = is_close ? std::max(0, skip_depth - 1) : skip_depth + 1;
                continue;
            }
            if (skip_depth > 0) continue;
            if (tag == "strong") tag = "b"; else if (tag == "em") tag = "i";
            if (tag == "a") {
                if (!is_close) {
                    std::string res = resolve_url(base_url, extract_href_attr(inner));
                    if (!res.empty()) { body += "<a href=\"" + register_link(out_links, res) + "\">"; open_links.push_back(true); last_br = false; }
                    else open_links.push_back(false);
                } else if (!open_links.empty()) { bool was = open_links.back(); open_links.pop_back(); if (was) body += "</a>"; }
            } else if (tag == "br" || tag == "hr") {
                if (!is_close) { body += "<" + tag + ">"; last_br = (tag == "br"); }
            } else if (in_word_list(tag, kAllow, 20)) {
                if (is_close) body += "</" + tag + ">"; else if (!self_close) body += "<" + tag + ">";
                last_br = false;
            } else if (in_word_list(tag, kBlock, 7)) {
                if (!last_br) { body += "<br>\n"; last_br = true; }
            }
        } else {
            std::size_t nlt = src.find('<', i);
            std::string chunk = (nlt == std::string::npos) ? src.substr(i) : src.substr(i, nlt - i);
            i = (nlt == std::string::npos) ? src.size() : nlt;
            if (in_title && title_text.size() < 120) title_text += chunk;
            if (skip_depth == 0) { body += chunk; last_br = false; }
        }
    }
    while (!open_links.empty()) { if (open_links.back()) body += "</a>"; open_links.pop_back(); }
    out_title = trim(title_text);
    if (out_title.empty()) out_title = base_url;
    std::string nh = notice.empty() ? "" : "<p><i>" + escape_html(notice) + "</i></p>";
    return "<!DOCTYPE HTML PUBLIC \"-//W3C//DTD HTML 4.01 Transitional//EN\">\n"
           "<html><head><meta http-equiv=\"Content-Type\" content=\"text/html; charset=utf-8\">"
           "<title>" + escape_html(out_title) + "</title></head>\n<body>\n<h1>" + escape_html(out_title) + "</h1>"
           "<p><i>Source: " + escape_html(base_url) + "</i></p>" + nh + "<hr>\n" + body + "\n</body></html>";
}

enum AbortKind { ABORT_NONE = 0, ABORT_BLOCKED_JS, ABORT_DOWNLOAD_FILE, ABORT_TOO_LARGE, ABORT_HEAVY_JS };
struct FetchContext {
    std::size_t max_fetch, max_js, content_len, total_bytes;
    StreamScriptFilter js_filter;
    int status_code; bool has_cl;
    std::string content_type, abort_msg;
    AbortKind abort_kind;
    FetchContext(std::size_t mf, std::size_t mj, std::size_t mo)
        : max_fetch(mf), max_js(mj), content_len(0), total_bytes(0),
          js_filter(mo), status_code(0), has_cl(false), abort_kind(ABORT_NONE) {}
};
static std::size_t header_cb(char* buf, std::size_t size, std::size_t nitems, void* userp) {
    std::size_t total = size * nitems;
    FetchContext* ctx = static_cast<FetchContext*>(userp);
    std::string tr = trim(std::string(buf, total));
    if (starts_with(to_lower(tr), "http/")) {
        ctx->status_code = 0; ctx->content_type.clear(); ctx->has_cl = false; ctx->content_len = 0;
        std::size_t sp = tr.find(' ');
        if (sp != std::string::npos) ctx->status_code = std::atoi(tr.c_str() + sp + 1);
        return total;
    }
    if (tr.empty()) {
        if (ctx->status_code >= 300 && ctx->status_code < 400) return total;
        if (!ctx->content_type.empty() && ctx->content_type != "text/html" &&
            ctx->content_type != "application/xhtml+xml" && ctx->content_type != "text/plain") {
            if (ctx->content_type.find("javascript") != std::string::npos ||
                ctx->content_type.find("ecmascript") != std::string::npos ||
                ctx->content_type.find("wasm") != std::string::npos) {
                ctx->abort_kind = ABORT_BLOCKED_JS;
                ctx->abort_msg = "Blocked " + ctx->content_type + " (0 bytes downloaded).";
            } else {
                ctx->abort_kind = ABORT_DOWNLOAD_FILE;
                ctx->abort_msg = ctx->content_type;
            }
            return 0;
        }
        if (ctx->has_cl && ctx->content_len > ctx->max_fetch) {
            ctx->abort_kind = ABORT_TOO_LARGE;
            ctx->abort_msg = "Page size exceeds Legacy limit.";
            return 0;
        }
        return total;
    }
    std::size_t col = tr.find(':');
    if (col != std::string::npos) {
        std::string k = to_lower(trim(tr.substr(0, col)));
        std::string v = trim(tr.substr(col + 1));
        if (k == "content-type") {
            std::size_t semi = v.find(';');
            ctx->content_type = to_lower(trim(semi == std::string::npos ? v : v.substr(0, semi)));
        } else if (k == "content-length") {
            ctx->has_cl = true;
            ctx->content_len = static_cast<std::size_t>(std::strtoull(v.c_str(), NULL, 10));
        }
    }
    return total;
}
static std::size_t write_cb(void* contents, std::size_t size, std::size_t nmemb, void* userp) {
    std::size_t total = size * nmemb;
    FetchContext* ctx = static_cast<FetchContext*>(userp);
    if (ctx->status_code >= 300 && ctx->status_code < 400) return total;
    ctx->total_bytes += total;
    if (ctx->total_bytes > ctx->max_fetch) {
        ctx->abort_kind = ABORT_TOO_LARGE; ctx->abort_msg = "HTML download limit reached."; return 0;
    }
    ctx->js_filter.feed(static_cast<const char*>(contents), total);
    if (ctx->js_filter.skipped_bytes() > ctx->max_js) {
        ctx->abort_kind = ABORT_HEAVY_JS; ctx->abort_msg = "Stopped early due to heavy inline JS."; return 0;
    }
    return total;
}
static std::size_t string_write_cb(void* ptr, std::size_t size, std::size_t nmemb, void* userp) {
    std::size_t total = size * nmemb;
    std::string* out = static_cast<std::string*>(userp);
    if (out->size() + total > 131072) return 0;
    out->append(static_cast<const char*>(ptr), total);
    return total;
}
struct FileDlCtx {
    std::FILE* fp; std::size_t bytes; bool overflow;
    FileDlCtx(std::FILE* f) : fp(f), bytes(0), overflow(false) {}
};
static std::size_t file_write_cb(void* ptr, std::size_t size, std::size_t nmemb, void* userp) {
    FileDlCtx* d = static_cast<FileDlCtx*>(userp);
    std::size_t total = size * nmemb;
    if (d->bytes + total > kMaxDownloadBytes) { d->overflow = true; return 0; }
    std::size_t w = std::fwrite(ptr, 1, total, d->fp);
    d->bytes += w;
    return w;
}

struct TabPage : public Fl_Group {
    Fl_Help_View* view;
    std::vector<std::string> history;
    std::vector<std::string> links;
    int history_index;
    std::string current_url;
    std::string page_title;
    std::string status_text;
    TabPage(int X, int Y, int W, int H)
        : Fl_Group(X, Y, W, H, kBrandTitle), history_index(-1), page_title(kBrandTitle), status_text("Ready") {
        view = new Fl_Help_View(X, Y, W, H);
        view->textsize(15);
        end();
        resizable(view);
    }
};

struct AppState {
    Fl_Window* win;
    Fl_Button* back_btn; Fl_Button* fwd_btn;
    Fl_Button* bm_star_btn; Fl_Button* upd_btn;
    Fl_Input* url_input;
    Fl_Tabs* tabs;
    Fl_Box* status;

    Fl_Window* dl_win;
    Fl_Input* dl_url_in;
    Fl_Browser* dl_list;

    Fl_Window* bm_win;
    Fl_Browser* bm_list;

    Fl_Window* hist_win;
    Fl_Input* hist_filter;
    Fl_Browser* hist_list;
    std::vector<std::size_t> hist_filtered_idx;

    Fl_Window* set_win;
    Fl_Choice* set_se;
    Fl_Input* set_home;
    Fl_Input* set_dldir;
    Fl_Input* set_maxhtml;
    Fl_Input* set_maxjs;
    Fl_Check_Button* set_cookies;
    Fl_Check_Button* set_history;

    CURL* curl;
    LegacyConfig cfg;
    std::vector<BookmarkEntry> bookmarks;
    std::vector<HistoryEntry> saved_history;
    std::string ca_bundle, pending_url, pending_dl_url;
    std::string update_tag, update_url;

    AppState()
        : win(NULL), back_btn(NULL), fwd_btn(NULL), bm_star_btn(NULL), upd_btn(NULL), url_input(NULL), tabs(NULL), status(NULL),
          dl_win(NULL), dl_url_in(NULL), dl_list(NULL),
          bm_win(NULL), bm_list(NULL),
          hist_win(NULL), hist_filter(NULL), hist_list(NULL),
          set_win(NULL), set_se(NULL), set_home(NULL), set_dldir(NULL), set_maxhtml(NULL), set_maxjs(NULL),
          set_cookies(NULL), set_history(NULL),
          curl(NULL), update_url(kReleasesUrl) {}
};

static AppState* g_app = NULL;

static int find_bookmark(const AppState* app, const std::string& url) {
    for (std::size_t i = 0; i < app->bookmarks.size(); ++i) {
        if (app->bookmarks[i].url == url) return static_cast<int>(i);
    }
    return -1;
}
static void load_bookmarks(AppState* app) {
    app->bookmarks.clear();
    std::ifstream f(app->cfg.bookmarks_path().c_str());
    std::string line;
    while (std::getline(f, line)) {
        line = trim(line);
        if (line.empty()) continue;
        std::size_t tab = line.find('\t');
        BookmarkEntry b;
        if (tab == std::string::npos) { b.url = line; b.title = line; }
        else {
            b.url = trim(line.substr(0, tab));
            b.title = trim(line.substr(tab + 1));
            if (b.title.empty()) b.title = b.url;
        }
        if (!b.url.empty()) app->bookmarks.push_back(b);
    }
}
static void save_bookmarks(const AppState* app) {
    ensure_dir(app->cfg.config_dir());
    std::ofstream f(app->cfg.bookmarks_path().c_str(), std::ios::out | std::ios::trunc);
    if (!f) return;
    for (std::size_t i = 0; i < app->bookmarks.size(); ++i) {
        f << sanitize_tsv(app->bookmarks[i].url) << "\t" << sanitize_tsv(app->bookmarks[i].title) << "\n";
    }
    f.close();
    restrict_file_perms(app->cfg.bookmarks_path());
}
static void load_history(AppState* app) {
    app->saved_history.clear();
    std::ifstream f(app->cfg.history_path().c_str());
    std::string line;
    while (std::getline(f, line)) {
        line = trim(line);
        if (line.empty()) continue;
        std::size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        std::size_t t2 = line.find('\t', t1 + 1);
        HistoryEntry h;
        h.timestamp = trim(line.substr(0, t1));
        if (t2 == std::string::npos) {
            h.url = trim(line.substr(t1 + 1));
            h.title = h.url;
        } else {
            h.url = trim(line.substr(t1 + 1, t2 - t1 - 1));
            h.title = trim(line.substr(t2 + 1));
            if (h.title.empty()) h.title = h.url;
        }
        if (!h.url.empty()) app->saved_history.push_back(h);
    }
    if (app->saved_history.size() > kMaxSavedHistory) {
        app->saved_history.erase(app->saved_history.begin(),
                                 app->saved_history.begin() + (app->saved_history.size() - kMaxSavedHistory));
    }
}
static void save_history(const AppState* app) {
    ensure_dir(app->cfg.config_dir());
    std::ofstream f(app->cfg.history_path().c_str(), std::ios::out | std::ios::trunc);
    if (!f) return;
    for (std::size_t i = 0; i < app->saved_history.size(); ++i) {
        f << sanitize_tsv(app->saved_history[i].timestamp) << "\t"
          << sanitize_tsv(app->saved_history[i].url) << "\t"
          << sanitize_tsv(app->saved_history[i].title) << "\n";
    }
    f.close();
    restrict_file_perms(app->cfg.history_path());
}
static void record_history(AppState* app, const std::string& url, const std::string& title) {
    if (!app->cfg.history_enabled || url.empty() || url == "retro:home" || url == "retro:newtab") return;
    std::string cu = sanitize_tsv(url);
    std::string ct = sanitize_tsv(title.empty() ? cu : title);
    std::string ts = current_timestamp();
    if (!app->saved_history.empty() && app->saved_history.back().url == cu) {
        app->saved_history.back().timestamp = ts;
        if (!ct.empty()) app->saved_history.back().title = ct;
    } else {
        HistoryEntry h; h.timestamp = ts; h.url = cu; h.title = ct;
        app->saved_history.push_back(h);
        if (app->saved_history.size() > kMaxSavedHistory) {
            app->saved_history.erase(app->saved_history.begin());
        }
    }
    save_history(app);
}

static TabPage* current_tab(AppState* app) {
    return dynamic_cast<TabPage*>(app->tabs->value());
}
static void update_chrome(AppState* app) {
    TabPage* t = current_tab(app);
    if (!t) return;
    app->url_input->value(t->current_url == "retro:home" ? "" : t->current_url.c_str());
    app->url_input->position(0);
    app->status->copy_label(t->status_text.c_str());
    if (t->history_index > 0) app->back_btn->activate(); else app->back_btn->deactivate();
    if (t->history_index + 1 < static_cast<int>(t->history.size())) app->fwd_btn->activate();
    else app->fwd_btn->deactivate();
    bool saved = (t->current_url != "retro:home" && find_bookmark(app, t->current_url) >= 0);
    app->bm_star_btn->copy_label(saved ? "*BM" : "+BM");
}
static std::string make_home_html(const AppState* app, std::vector<std::string>& out_links) {
    out_links.clear();
    const SearchEngineDef& eng = find_engine(app->cfg.search_engine);
    std::ostringstream oss;
    oss << "<html><head><title>" << kBrandTitle << "</title></head><body>"
        << "<h1>" << kBrandTitle << "</h1>";
    if (!app->update_tag.empty()) {
        oss << "<p><b>Yeni guncelleme mevcut (" << escape_html(app->update_tag) << "):</b> "
            << "<a href=\"" << register_link(out_links, app->update_url) << "\">Indirme sayfasini ac</a></p>";
    }
    oss << "<p>Varsayilan Arama Motoru: <b>" << escape_html(eng.label) << "</b> "
        << "(Yukaridaki adres cubuguna yazip Enter'a basin)</p>";
    if (!app->bookmarks.empty()) {
        oss << "<h3>Yer Imleri</h3><ul>";
        std::size_t limit = std::min<std::size_t>(app->bookmarks.size(), 8);
        for (std::size_t i = 0; i < limit; ++i) {
            oss << "<li><a href=\"" << register_link(out_links, app->bookmarks[i].url) << "\">"
                << escape_html(app->bookmarks[i].title) << "</a></li>";
        }
        oss << "</ul>";
    }
    oss << "<h3>Hizli Baglantilar</h3><ul>"
        << "<li><a href=\"" << register_link(out_links, eng.home_url) << "\">" << escape_html(eng.label) << " Ana Sayfa</a></li>"
        << "<li><a href=\"" << register_link(out_links, "https://github.com/ArelDemircan/retro-browse") << "\">GitHub</a></li>"
        << "<li><a href=\"" << register_link(out_links, "https://tr.wikipedia.org/wiki/Ana_Sayfa") << "\">Vikipedi (Turkce)</a></li>"
        << "<li><a href=\"" << register_link(out_links, "https://news.ycombinator.com") << "\">Hacker News</a></li>"
        << "<li><a href=\"" << register_link(out_links, "https://example.com") << "\">Example.com</a></li>"
        << "</ul><hr><p><i>" << kBrandTitle << " v" << kLegacyVersion
        << " | Arama: " << escape_html(eng.label)
        << " | Cerezler: " << (app->cfg.cookies_enabled ? "Acik" : "Kapali")
        << " | HTML: " << app->cfg.max_fetch_kb << " KB | JS: " << app->cfg.max_js_kb << " KB</i></p></body></html>";
    return oss.str();
}
static std::string resolve_user_input(AppState* app, const std::string& raw_in) {
    std::string s = trim(raw_in);
    if (s.empty() || s == "retro:home" || s == "retro:newtab") return app->cfg.home_url;
    std::string low = to_lower(s);
    if (starts_with(low, "http://") || starts_with(low, "https://")) return s;
    if (s.find(' ') == std::string::npos && s.find('.') != std::string::npos) return "https://" + s;
    char* esc = curl_easy_escape(app->curl, s.c_str(), static_cast<int>(s.size()));
    std::string q = esc ? std::string(esc) : s;
    if (esc) curl_free(esc);
    const SearchEngineDef& eng = find_engine(app->cfg.search_engine);
    return std::string(eng.search_prefix) + q;
}
static void apply_cookie_opts(AppState* app) {
    if (!app->cfg.cookies_enabled) {
        curl_easy_setopt(app->curl, CURLOPT_COOKIELIST, "ALL");
        return;
    }
    ensure_dir(app->cfg.config_dir());
    std::string cpath = app->cfg.cookie_path();
    curl_easy_setopt(app->curl, CURLOPT_COOKIEFILE, cpath.c_str());
    curl_easy_setopt(app->curl, CURLOPT_COOKIEJAR, cpath.c_str());
}
static void flush_cookies_secure(AppState* app) {
    if (app->cfg.cookies_enabled) {
        curl_easy_setopt(app->curl, CURLOPT_COOKIELIST, "FLUSH");
        restrict_file_perms(app->cfg.cookie_path());
    }
}
static void download_file(AppState* app, const std::string& url) {
    std::string blocked = check_blocked_url(url);
    app->dl_win->show();
    if (!blocked.empty()) { app->dl_list->add(("Blocked: " + blocked).c_str()); return; }

    std::string fname = suggest_filename(url);
    int ans = fl_choice("Bu dosya indirilsin mi?\n\nDosya: %s\nKlasor: %s",
                        "Iptal", "Indir", NULL, fname.c_str(), app->cfg.download_dir.c_str());
    if (ans != 1) {
        app->dl_list->add(("Cancelled by user: " + fname).c_str());
        return;
    }

    ensure_dir(app->cfg.download_dir);
    std::string dest = unique_dest_path(app->cfg.download_dir, fname);
    std::string tmp  = dest + ".part";
    std::FILE* fp = std::fopen(tmp.c_str(), "wb");
    if (!fp) { app->dl_list->add(("Failed: cannot create " + tmp).c_str()); return; }

    app->dl_list->add(("Downloading: " + fname + " ...").c_str());
    Fl::flush();

    FileDlCtx dctx(fp);
    curl_easy_reset(app->curl);
    apply_cookie_opts(app);
    curl_easy_setopt(app->curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(app->curl, CURLOPT_WRITEFUNCTION, file_write_cb);
    curl_easy_setopt(app->curl, CURLOPT_WRITEDATA, &dctx);
    curl_easy_setopt(app->curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(app->curl, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(app->curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(app->curl, CURLOPT_USERAGENT, "RetroBrowse/0.8.1");
    if (!app->ca_bundle.empty()) curl_easy_setopt(app->curl, CURLOPT_CAINFO, app->ca_bundle.c_str());
    CURLcode res = curl_easy_perform(app->curl);
    flush_cookies_secure(app);
    std::fclose(fp);

    if (dctx.overflow) {
        std::remove(tmp.c_str());
        app->dl_list->add(("Cancelled: " + fname + " exceeds 25 MB limit").c_str());
    } else if (res != CURLE_OK) {
        std::remove(tmp.c_str());
        app->dl_list->add(("Failed: " + fname + " (" + curl_easy_strerror(res) + ")").c_str());
    } else if (std::rename(tmp.c_str(), dest.c_str()) != 0) {
        std::remove(tmp.c_str());
        app->dl_list->add(("Failed: could not save " + dest).c_str());
    } else {
        std::ostringstream oss;
        oss << "Completed: " << fname << " (" << (dctx.bytes / 1024) << " KB) -> " << dest;
        app->dl_list->add(oss.str().c_str());
    }
}

static void deferred_dl_cb(void* data) {
    AppState* app = static_cast<AppState*>(data);
    if (!app || app->pending_dl_url.empty()) return;
    std::string u = app->pending_dl_url;
    app->pending_dl_url.clear();
    download_file(app, u);
}

static void refresh_home_tabs(AppState* app) {
    for (int i = 0; i < app->tabs->children(); ++i) {
        TabPage* t = dynamic_cast<TabPage*>(app->tabs->child(i));
        if (t && t->current_url == "retro:home") {
            std::string h = make_home_html(app, t->links);
            t->view->value(h.c_str());
        }
    }
    app->tabs->redraw();
}
static void refill_bm_list(AppState* app) {
    if (!app->bm_list) return;
    app->bm_list->clear();
    for (std::size_t i = 0; i < app->bookmarks.size(); ++i) {
        std::string row = app->bookmarks[i].title + "  --  " + app->bookmarks[i].url;
        app->bm_list->add(row.c_str());
    }
}
static void refill_hist_list(AppState* app) {
    if (!app->hist_list) return;
    app->hist_list->clear();
    app->hist_filtered_idx.clear();
    std::string q = app->hist_filter ? to_lower(trim(app->hist_filter->value())) : "";
    for (int i = static_cast<int>(app->saved_history.size()) - 1; i >= 0; --i) {
        const HistoryEntry& h = app->saved_history[static_cast<std::size_t>(i)];
        if (!q.empty() && to_lower(h.title).find(q) == std::string::npos &&
            to_lower(h.url).find(q) == std::string::npos) continue;
        std::string row = "[" + h.timestamp + "] " + h.title + "  --  " + h.url;
        app->hist_list->add(row.c_str());
        app->hist_filtered_idx.push_back(static_cast<std::size_t>(i));
    }
}

static void load_in_tab(AppState* app, TabPage* tab, const std::string& target_url, bool push_hist) {
    if (!tab) return;
    std::string final_url = (target_url.empty() || target_url == "retro:newtab") ? "retro:home" : target_url;
    if (final_url == "retro:home") {
        std::string h = make_home_html(app, tab->links);
        tab->view->value(h.c_str());
        tab->view->topline(0);
        tab->copy_label(kBrandTitle);
        tab->page_title = kBrandTitle;
        tab->current_url = "retro:home";
        tab->status_text = std::string("Ready [") + kBrandTitle + " v" + kLegacyVersion + "]";
    } else {
        std::string blocked = check_blocked_url(final_url);
        if (!blocked.empty()) {
            std::string err = "<html><body><h1>Blocked</h1><p>" + escape_html(blocked) + "</p></body></html>";
            tab->view->value(err.c_str());
            tab->copy_label("Blocked");
            tab->page_title = "Blocked";
            tab->current_url = final_url;
            tab->status_text = "Blocked (0 bytes)";
        } else {
            app->status->copy_label("Loading...");
            Fl::flush(); // Olay dongusunu isletmeden sadece ekrani gunceller (use-after-free onlemi)
            FetchContext ctx(app->cfg.max_fetch_kb * 1024, app->cfg.max_js_kb * 1024, 240000);
            curl_easy_reset(app->curl);
            apply_cookie_opts(app);
            curl_easy_setopt(app->curl, CURLOPT_URL, final_url.c_str());
            curl_easy_setopt(app->curl, CURLOPT_HEADERFUNCTION, header_cb);
            curl_easy_setopt(app->curl, CURLOPT_HEADERDATA, &ctx);
            curl_easy_setopt(app->curl, CURLOPT_WRITEFUNCTION, write_cb);
            curl_easy_setopt(app->curl, CURLOPT_WRITEDATA, &ctx);
            curl_easy_setopt(app->curl, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(app->curl, CURLOPT_MAXREDIRS, 5L);
            curl_easy_setopt(app->curl, CURLOPT_TIMEOUT, 15L);
            curl_easy_setopt(app->curl, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(app->curl, CURLOPT_ACCEPT_ENCODING, "");
            curl_easy_setopt(app->curl, CURLOPT_USERAGENT, "RetroBrowse/0.8.1");
            if (!app->ca_bundle.empty()) curl_easy_setopt(app->curl, CURLOPT_CAINFO, app->ca_bundle.c_str());
            CURLcode res = curl_easy_perform(app->curl);
            flush_cookies_secure(app);
            ctx.js_filter.finish();

            char* eff_cstr = NULL;
            curl_easy_getinfo(app->curl, CURLINFO_EFFECTIVE_URL, &eff_cstr);
            std::string eff = (eff_cstr && *eff_cstr) ? std::string(eff_cstr) : final_url;
            final_url = eff;

            if (ctx.abort_kind == ABORT_DOWNLOAD_FILE) {
                tab->status_text = "Download prompt (" + ctx.abort_msg + ")";
                update_chrome(app);
                app->pending_dl_url = eff;
                Fl::add_timeout(0.01, deferred_dl_cb, app);
                return;
            } else if (ctx.abort_kind == ABORT_BLOCKED_JS) {
                std::string h = "<html><body><h1>JavaScript Blocked</h1><p>" + escape_html(ctx.abort_msg) + "</p></body></html>";
                tab->view->value(h.c_str());
                tab->copy_label("Blocked");
                tab->page_title = "Blocked";
                tab->status_text = "Blocked JS (0 bytes)";
            } else if (res != CURLE_OK && ctx.abort_kind == ABORT_NONE) {
                std::string h = "<html><body><h1>Connection Error</h1><p>" + escape_html(curl_easy_strerror(res)) + "</p></body></html>";
                tab->view->value(h.c_str());
                tab->copy_label("Error");
                tab->page_title = "Error";
                tab->status_text = "Connection error";
            } else {
                std::string title, note = ctx.abort_msg;
                std::string cleaned = clean_html(ctx.js_filter.output(), eff, 240000, note, title, tab->links);
                tab->view->value(cleaned.c_str());
                tab->view->topline(0);
                tab->page_title = title;
                std::string short_t = title.size() > 22 ? title.substr(0, 22) : title;
                tab->copy_label(short_t.c_str());
                std::ostringstream st;
                st << "Loaded " << (ctx.total_bytes / 1024) << " KB";
                if (ctx.js_filter.skipped_bytes() > 0)
                    st << " | Skipped JS: " << (ctx.js_filter.skipped_bytes() / 1024) << " KB";
                tab->status_text = st.str();
                record_history(app, eff, title);
                if (app->hist_win && app->hist_win->shown()) refill_hist_list(app);
            }
            tab->current_url = final_url;
        }
    }

    if (push_hist) {
        if (tab->history_index + 1 < static_cast<int>(tab->history.size())) {
            tab->history.erase(tab->history.begin() + tab->history_index + 1, tab->history.end());
        }
        if (tab->history.empty() || tab->history.back() != final_url) {
            tab->history.push_back(final_url);
            if (tab->history.size() > kMaxTabHistory) tab->history.erase(tab->history.begin());
        }
        tab->history_index = static_cast<int>(tab->history.size()) - 1;
    }

    app->tabs->redraw();
    update_chrome(app);
}

static void pending_nav_cb(void* data) {
    AppState* app = static_cast<AppState*>(data);
    if (!app || app->pending_url.empty()) return;
    std::string url = app->pending_url;
    app->pending_url.clear();
    load_in_tab(app, current_tab(app), url, true);
}
static const char* link_cb(Fl_Widget* w, const char* uri) {
    if (!g_app || !uri || !*uri) return NULL;
    Fl_Help_View* hv = dynamic_cast<Fl_Help_View*>(w);
    TabPage* tab = hv ? dynamic_cast<TabPage*>(hv->parent()) : current_tab(g_app);
    if (!tab) return NULL;
    std::string s(uri);
    if (starts_with(s, "retro_link_")) {
        std::size_t idx = static_cast<std::size_t>(std::strtoul(s.c_str() + 11, NULL, 10));
        if (idx < tab->links.size()) {
            g_app->pending_url = tab->links[idx];
            Fl::add_timeout(0.01, pending_nav_cb, g_app);
        }
    } else if (starts_with(to_lower(s), "http://") || starts_with(to_lower(s), "https://")) {
        g_app->pending_url = s;
        Fl::add_timeout(0.01, pending_nav_cb, g_app);
    }
    return NULL;
}
static TabPage* create_tab(AppState* app, const std::string& initial_url, bool select_tab) {
    int rx = app->tabs->x(), ry = app->tabs->y() + 26, rw = app->tabs->w(), rh = app->tabs->h() - 26;
    app->tabs->begin();
    TabPage* tab = new TabPage(rx, ry, rw, rh);
    tab->view->link(link_cb);
    app->tabs->end();
    if (select_tab) app->tabs->value(tab);
    load_in_tab(app, tab, initial_url, true);
    return tab;
}
static void check_updates(AppState* app, bool show_uptodate_status) {
    CURL* c = curl_easy_init();
    if (!c) return;
    std::string body;
    struct curl_slist* hdrs = curl_slist_append(NULL, "Accept: application/vnd.github+json");
    curl_easy_setopt(c, CURLOPT_URL, kLatestApiUrl);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "RetroBrowse/0.8.1");
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, string_write_cb);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 2L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 4L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    if (!app->ca_bundle.empty()) curl_easy_setopt(c, CURLOPT_CAINFO, app->ca_bundle.c_str());

    CURLcode res = curl_easy_perform(c);
    curl_slist_free_all(hdrs);
    curl_easy_cleanup(c);

    if (res != CURLE_OK || body.empty()) {
        if (show_uptodate_status) app->status->copy_label("Update check failed (offline).");
        return;
    }
    std::string tag = extract_json_string(body, "tag_name");
    std::string html_url = extract_json_string(body, "html_url");
    if (!html_url.empty()) app->update_url = html_url;

    if (!tag.empty() && is_newer_version(tag, kLegacyVersion)) {
        app->update_tag = tag;
        app->upd_btn->copy_label(("Update " + tag).c_str());
        app->upd_btn->show();
        app->status->copy_label(("Yeni surum mevcut: " + tag + " (Mevcut: v" + kLegacyVersion + ")").c_str());
        refresh_home_tabs(app);
    } else if (show_uptodate_status) {
        app->status->copy_label((std::string("Retro Browse guncel! (v") + kLegacyVersion + ")").c_str());
    }
}
static void startup_update_cb(void* data) { if (data) check_updates(static_cast<AppState*>(data), false); }

static void go_cb(Fl_Widget* w, void* data) {
    (void)w;
    AppState* app = static_cast<AppState*>(data);
    load_in_tab(app, current_tab(app), resolve_user_input(app, app->url_input->value()), true);
}
static void back_cb(Fl_Widget* w, void* data) {
    (void)w;
    AppState* app = static_cast<AppState*>(data);
    TabPage* t = current_tab(app);
    if (t && t->history_index > 0) {
        t->history_index--;
        load_in_tab(app, t, t->history[static_cast<std::size_t>(t->history_index)], false);
    }
}
static void fwd_cb(Fl_Widget* w, void* data) {
    (void)w;
    AppState* app = static_cast<AppState*>(data);
    TabPage* t = current_tab(app);
    if (t && t->history_index + 1 < static_cast<int>(t->history.size())) {
        t->history_index++;
        load_in_tab(app, t, t->history[static_cast<std::size_t>(t->history_index)], false);
    }
}
static void home_cb(Fl_Widget* w, void* data) { (void)w; AppState* a = static_cast<AppState*>(data); load_in_tab(a, current_tab(a), a->cfg.home_url, true); }
static void new_tab_cb(Fl_Widget* w, void* data) { (void)w; AppState* a = static_cast<AppState*>(data); create_tab(a, a->cfg.home_url, true); }
static void close_tab_cb(Fl_Widget* w, void* data) {
    (void)w;
    AppState* app = static_cast<AppState*>(data);
    TabPage* t = current_tab(app);
    if (!t) return;
    if (app->tabs->children() <= 1) { load_in_tab(app, t, app->cfg.home_url, true); return; }
    app->tabs->remove(t);
    delete t;
    if (app->tabs->children() > 0) app->tabs->value(app->tabs->child(app->tabs->children() - 1));
    app->tabs->redraw();
    update_chrome(app);
}
static void tabs_cb(Fl_Widget* w, void* data) { (void)w; update_chrome(static_cast<AppState*>(data)); }
static void upd_btn_cb(Fl_Widget* w, void* data) { (void)w; AppState* a = static_cast<AppState*>(data); create_tab(a, a->update_url, true); }

static void toggle_bm_cb(Fl_Widget* w, void* data) {
    (void)w;
    AppState* app = static_cast<AppState*>(data);
    TabPage* t = current_tab(app);
    if (!t || t->current_url.empty() || t->current_url == "retro:home") {
        app->status->copy_label("Ana sayfa yer imlerine eklenemez.");
        return;
    }
    int idx = find_bookmark(app, t->current_url);
    if (idx >= 0) {
        app->bookmarks.erase(app->bookmarks.begin() + idx);
        app->status->copy_label("Yer imlerinden kaldirildi.");
    } else {
        BookmarkEntry b;
        b.url = sanitize_tsv(t->current_url);
        b.title = sanitize_tsv(t->page_title.empty() ? b.url : t->page_title);
        app->bookmarks.push_back(b);
        app->status->copy_label("Yer imlerine eklendi.");
    }
    save_bookmarks(app);
    update_chrome(app);
    refresh_home_tabs(app);
    if (app->bm_win->shown()) refill_bm_list(app);
}
static void bm_win_open_cb(Fl_Widget* w, void* data) { (void)w; AppState* a = static_cast<AppState*>(data); refill_bm_list(a); a->bm_win->show(); }
static void bm_open_sel(AppState* app, bool new_tab) {
    int line = app->bm_list->value();
    if (line <= 0 || static_cast<std::size_t>(line - 1) >= app->bookmarks.size()) return;
    std::string u = app->bookmarks[static_cast<std::size_t>(line - 1)].url;
    if (new_tab) create_tab(app, u, true); else load_in_tab(app, current_tab(app), u, true);
    app->bm_win->hide();
}
static void bm_list_cb(Fl_Widget* w, void* data) { (void)w; if (Fl::event_clicks() > 0) bm_open_sel(static_cast<AppState*>(data), false); }
static void bm_open_cb(Fl_Widget* w, void* data) { (void)w; bm_open_sel(static_cast<AppState*>(data), false); }
static void bm_newtab_cb(Fl_Widget* w, void* data) { (void)w; bm_open_sel(static_cast<AppState*>(data), true); }
static void bm_del_cb(Fl_Widget* w, void* data) {
    (void)w;
    AppState* app = static_cast<AppState*>(data);
    int line = app->bm_list->value();
    if (line <= 0 || static_cast<std::size_t>(line - 1) >= app->bookmarks.size()) return;
    app->bookmarks.erase(app->bookmarks.begin() + (line - 1));
    save_bookmarks(app);
    refill_bm_list(app);
    update_chrome(app);
    refresh_home_tabs(app);
}
static void bm_clear_cb(Fl_Widget* w, void* data) {
    (void)w;
    AppState* app = static_cast<AppState*>(data);
    app->bookmarks.clear();
    save_bookmarks(app);
    refill_bm_list(app);
    update_chrome(app);
    refresh_home_tabs(app);
}

static void hist_win_open_cb(Fl_Widget* w, void* data) { (void)w; AppState* a = static_cast<AppState*>(data); refill_hist_list(a); a->hist_win->show(); }
static void hist_filter_cb(Fl_Widget* w, void* data) { (void)w; refill_hist_list(static_cast<AppState*>(data)); }
static void hist_open_sel(AppState* app, bool new_tab) {
    int line = app->hist_list->value();
    if (line <= 0 || static_cast<std::size_t>(line - 1) >= app->hist_filtered_idx.size()) return;
    std::size_t idx = app->hist_filtered_idx[static_cast<std::size_t>(line - 1)];
    if (idx >= app->saved_history.size()) return;
    std::string u = app->saved_history[idx].url;
    if (new_tab) create_tab(app, u, true); else load_in_tab(app, current_tab(app), u, true);
    app->hist_win->hide();
}
static void hist_list_cb(Fl_Widget* w, void* data) { (void)w; if (Fl::event_clicks() > 0) hist_open_sel(static_cast<AppState*>(data), false); }
static void hist_open_cb(Fl_Widget* w, void* data) { (void)w; hist_open_sel(static_cast<AppState*>(data), false); }
static void hist_newtab_cb(Fl_Widget* w, void* data) { (void)w; hist_open_sel(static_cast<AppState*>(data), true); }
static void hist_del_cb(Fl_Widget* w, void* data) {
    (void)w;
    AppState* app = static_cast<AppState*>(data);
    int line = app->hist_list->value();
    if (line <= 0 || static_cast<std::size_t>(line - 1) >= app->hist_filtered_idx.size()) return;
    std::size_t idx = app->hist_filtered_idx[static_cast<std::size_t>(line - 1)];
    if (idx >= app->saved_history.size()) return;
    app->saved_history.erase(app->saved_history.begin() + static_cast<std::ptrdiff_t>(idx));
    save_history(app);
    refill_hist_list(app);
}
static void hist_clear_cb(Fl_Widget* w, void* data) {
    (void)w;
    AppState* app = static_cast<AppState*>(data);
    app->saved_history.clear();
    save_history(app);
    refill_hist_list(app);
    app->status->copy_label("Tarama gecmisi temizlendi.");
}

static void dl_open_cb(Fl_Widget* w, void* data) { (void)w; static_cast<AppState*>(data)->dl_win->show(); }
static void dl_start_cb(Fl_Widget* w, void* data) {
    (void)w;
    AppState* app = static_cast<AppState*>(data);
    std::string u = trim(app->dl_url_in->value());
    if (!u.empty()) download_file(app, u);
}
static void set_se_changed_cb(Fl_Widget* w, void* data) {
    (void)w;
    AppState* app = static_cast<AppState*>(data);
    int idx = app->set_se->value();
    if (idx < 0 || static_cast<std::size_t>(idx) >= kEngineCount) return;
    if (is_known_engine_home(trim(app->set_home->value()))) app->set_home->value(kEngines[idx].home_url);
}
static void clear_cookies_cb(Fl_Widget* w, void* data) {
    (void)w;
    AppState* app = static_cast<AppState*>(data);
    std::remove(app->cfg.cookie_path().c_str());
    curl_easy_setopt(app->curl, CURLOPT_COOKIELIST, "ALL");
    app->status->copy_label("Tum cerezler temizlendi.");
}
static void check_upd_cb(Fl_Widget* w, void* data) { (void)w; check_updates(static_cast<AppState*>(data), true); }
static void set_open_cb(Fl_Widget* w, void* data) {
    (void)w;
    AppState* app = static_cast<AppState*>(data);
    int se_idx = 0;
    for (std::size_t i = 0; i < kEngineCount; ++i) {
        if (app->cfg.search_engine == kEngines[i].id) { se_idx = static_cast<int>(i); break; }
    }
    app->set_se->value(se_idx);
    app->set_home->value(app->cfg.home_url.c_str());
    app->set_dldir->value(app->cfg.download_dir.c_str());
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%lu", static_cast<unsigned long>(app->cfg.max_fetch_kb));
    app->set_maxhtml->value(buf);
    std::snprintf(buf, sizeof(buf), "%lu", static_cast<unsigned long>(app->cfg.max_js_kb));
    app->set_maxjs->value(buf);
    app->set_cookies->value(app->cfg.cookies_enabled ? 1 : 0);
    app->set_history->value(app->cfg.history_enabled ? 1 : 0);
    app->set_win->show();
}
static void set_save_cb(Fl_Widget* w, void* data) {
    (void)w;
    AppState* app = static_cast<AppState*>(data);
    int idx = app->set_se->value();
    if (idx >= 0 && static_cast<std::size_t>(idx) < kEngineCount) app->cfg.search_engine = kEngines[idx].id;
    std::string h = trim(app->set_home->value());
    app->cfg.home_url = h.empty() ? "retro:home" : h;
    std::string d = trim(app->set_dldir->value());
    if (!d.empty()) app->cfg.download_dir = d;
    int mh = std::atoi(app->set_maxhtml->value());
    if (mh >= 64) app->cfg.max_fetch_kb = static_cast<std::size_t>(mh);
    int mj = std::atoi(app->set_maxjs->value());
    if (mj >= 8) app->cfg.max_js_kb = static_cast<std::size_t>(mj);
    app->cfg.cookies_enabled = (app->set_cookies->value() != 0);
    app->cfg.history_enabled = (app->set_history->value() != 0);
    if (!app->cfg.cookies_enabled) {
        curl_easy_setopt(app->curl, CURLOPT_COOKIELIST, "ALL");
    }
    app->cfg.save();

    refresh_home_tabs(app);
    app->status->copy_label("Settings saved.");
    app->set_win->hide();
}

int main(int argc, char** argv) {
    curl_global_init(CURL_GLOBAL_DEFAULT);

    AppState app;
    g_app = &app;
    app.curl = curl_easy_init();
    app.cfg.load();
    load_bookmarks(&app);
    load_history(&app);
    app.ca_bundle = find_ca_bundle(argc > 0 ? argv[0] : "");

    std::string initial_url;
    for (int i = 1; i < argc; ++i) {
        std::string a(argv[i]);
        if (a == "--max-fetch-kb" && i + 1 < argc) {
            int n = std::atoi(argv[++i]); if (n >= 64) app.cfg.max_fetch_kb = static_cast<std::size_t>(n);
        } else if (a == "--max-js-kb" && i + 1 < argc) {
            int n = std::atoi(argv[++i]); if (n >= 8) app.cfg.max_js_kb = static_cast<std::size_t>(n);
        } else if (a == "--profile" && i + 1 < argc) {
            ++i;
        } else if (!starts_with(a, "-")) {
            initial_url = a;
        }
    }

    app.win = new Fl_Window(980, 650, kBrandTitle);

    Fl_Group* top = new Fl_Group(0, 0, 980, 36);
    app.back_btn    = new Fl_Button(6,   5, 26, 26, "<");
    app.fwd_btn     = new Fl_Button(34,  5, 26, 26, ">");
    Fl_Button* home_b = new Fl_Button(62,  5, 46, 26, "Home");
    Fl_Button* plus_b = new Fl_Button(110, 5, 24, 26, "+");
    Fl_Button* x_b    = new Fl_Button(136, 5, 24, 26, "x");
    app.url_input   = new Fl_Input(164, 5, 336, 26);
    app.url_input->when(FL_WHEN_ENTER_KEY);
    app.bm_star_btn = new Fl_Button(504, 5, 38, 26, "+BM");
    Fl_Button* go_b   = new Fl_Button(546, 5, 34, 26, "Go");
    Fl_Button* bm_b   = new Fl_Button(584, 5, 76, 26, "Bookmarks");
    Fl_Button* hist_b = new Fl_Button(664, 5, 58, 26, "History");
    Fl_Button* dl_b   = new Fl_Button(726, 5, 76, 26, "Downloads");
    Fl_Button* set_b  = new Fl_Button(806, 5, 64, 26, "Settings");
    app.upd_btn     = new Fl_Button(874, 5, 100, 26, "Update!");
    app.upd_btn->color(fl_rgb_color(56, 189, 248));
    app.upd_btn->hide();
    top->end();
    top->resizable(app.url_input);

    app.tabs = new Fl_Tabs(0, 38, 980, 588);
    app.tabs->callback(tabs_cb, &app);
    app.tabs->end();

    app.status = new Fl_Box(0, 626, 980, 24, "Ready");
    app.status->box(FL_DOWN_BOX);
    app.status->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

    app.win->end();
    app.win->resizable(app.tabs);

    // Bookmarks Window
    app.bm_win = new Fl_Window(580, 360, "Bookmarks - Retro Browse");
    app.bm_list = new Fl_Browser(10, 10, 560, 300);
    app.bm_list->type(FL_HOLD_BROWSER);
    app.bm_list->callback(bm_list_cb, &app);
    Fl_Button* bm_open_b = new Fl_Button(10,  320, 80,  28, "Open");
    Fl_Button* bm_nt_b   = new Fl_Button(96,  320, 110, 28, "New Tab");
    Fl_Button* bm_add_b  = new Fl_Button(212, 320, 110, 28, "Toggle Current");
    Fl_Button* bm_del_b  = new Fl_Button(328, 320, 80,  28, "Delete");
    Fl_Button* bm_clr_b  = new Fl_Button(480, 320, 90,  28, "Clear All");
    app.bm_win->end();
    app.bm_win->resizable(app.bm_list);
    bm_open_b->callback(bm_open_cb, &app);
    bm_nt_b->callback(bm_newtab_cb, &app);
    bm_add_b->callback(toggle_bm_cb, &app);
    bm_del_b->callback(bm_del_cb, &app);
    bm_clr_b->callback(bm_clear_cb, &app);

    // History Window
    app.hist_win = new Fl_Window(640, 400, "History - Retro Browse");
    app.hist_filter = new Fl_Input(60, 10, 570, 26, "Filter:");
    app.hist_filter->when(FL_WHEN_CHANGED);
    app.hist_filter->callback(hist_filter_cb, &app);
    app.hist_list = new Fl_Browser(10, 44, 620, 306);
    app.hist_list->type(FL_HOLD_BROWSER);
    app.hist_list->callback(hist_list_cb, &app);
    Fl_Button* h_open_b = new Fl_Button(10,  360, 80,  28, "Open");
    Fl_Button* h_nt_b   = new Fl_Button(96,  360, 110, 28, "New Tab");
    Fl_Button* h_del_b  = new Fl_Button(212, 360, 100, 28, "Delete");
    Fl_Button* h_clr_b  = new Fl_Button(520, 360, 110, 28, "Clear History");
    app.hist_win->end();
    app.hist_win->resizable(app.hist_list);
    h_open_b->callback(hist_open_cb, &app);
    h_nt_b->callback(hist_newtab_cb, &app);
    h_del_b->callback(hist_del_cb, &app);
    h_clr_b->callback(hist_clear_cb, &app);

    // Downloads Window
    app.dl_win = new Fl_Window(520, 300, "Downloads - Retro Browse");
    app.dl_url_in = new Fl_Input(10, 10, 410, 26);
    Fl_Button* dl_go = new Fl_Button(426, 10, 84, 26, "Download");
    app.dl_list = new Fl_Browser(10, 44, 500, 246);
    app.dl_win->end();
    app.dl_win->resizable(app.dl_list);
    dl_go->callback(dl_start_cb, &app);

    // Settings Window
    app.set_win = new Fl_Window(480, 330, "Settings - Retro Browse");
    app.set_se = new Fl_Choice(150, 16, 310, 26, "Search Engine:");
    for (std::size_t i = 0; i < kEngineCount; ++i) app.set_se->add(kEngines[i].label);
    app.set_se->callback(set_se_changed_cb, &app);
    app.set_home    = new Fl_Input(150, 50, 310, 26, "Home / New Tab:");
    app.set_dldir   = new Fl_Input(150, 84, 310, 26, "Download Dir:");
    app.set_maxhtml = new Fl_Input(150, 118, 120, 26, "Max HTML (KB):");
    app.set_maxjs   = new Fl_Input(150, 152, 120, 26, "Max JS (KB):");
    app.set_cookies = new Fl_Check_Button(150, 186, 260, 24, "Enable Persistent Cookies");
    app.set_history = new Fl_Check_Button(150, 214, 260, 24, "Save Browsing History");
    Fl_Button* clr_ck_b = new Fl_Button(150, 246, 140, 26, "Clear Cookies");
    Fl_Button* chk_up_b = new Fl_Button(298, 246, 162, 26, "Check Updates");
    Fl_Button* save_b   = new Fl_Button(360, 288, 100, 28, "Save");
    app.set_win->end();
    clr_ck_b->callback(clear_cookies_cb, &app);
    chk_up_b->callback(check_upd_cb, &app);
    save_b->callback(set_save_cb, &app);

    app.back_btn->callback(back_cb, &app);
    app.fwd_btn->callback(fwd_cb, &app);
    home_b->callback(home_cb, &app);
    plus_b->callback(new_tab_cb, &app);
    x_b->callback(close_tab_cb, &app);
    app.url_input->callback(go_cb, &app);
    app.bm_star_btn->callback(toggle_bm_cb, &app);
    go_b->callback(go_cb, &app);
    bm_b->callback(bm_win_open_cb, &app);
    hist_b->callback(hist_win_open_cb, &app);
    dl_b->callback(dl_open_cb, &app);
    set_b->callback(set_open_cb, &app);
    app.upd_btn->callback(upd_btn_cb, &app);

    std::string start = initial_url.empty() ? app.cfg.home_url : resolve_user_input(&app, initial_url);
    create_tab(&app, start, true);

    app.win->show(argc, argv);
    Fl::add_timeout(0.8, startup_update_cb, &app);

    int rc = Fl::run();
    if (app.curl) curl_easy_cleanup(app.curl);
    curl_global_cleanup();
    return rc;
}
