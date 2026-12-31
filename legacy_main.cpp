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
#endif

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Browser.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Help_View.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Tabs.H>
#include <FL/Fl_Window.H>
#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

static const std::size_t kMaxHistory = 40;
static const std::size_t kKeepTail = 24;
static const std::size_t kMaxDownloadBytes = 25 * 1024 * 1024;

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
static void make_dir_one(const std::string& d) {
#if defined(_WIN32)
    if (d.size() == 2 && d[1] == ':') return;
    _mkdir(d.c_str());
#else
    mkdir(d.c_str(), 0755);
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
static std::string find_ca_bundle(const char* argv0) {
    (void)argv0;
    const char* env_ca = std::getenv("RETRO_CA_BUNDLE");
    if (env_ca && *env_ca && file_exists(env_ca)) return std::string(env_ca);
    std::string dir = ".";
#if defined(_WIN32)
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        std::string full(buf, n);
        std::size_t p = full.find_last_of("/\\");
        if (p != std::string::npos) dir = full.substr(0, p);
    }
#else
    if (argv0 && *argv0) {
        std::string a(argv0);
        std::size_t p = a.find_last_of("/\\");
        if (p != std::string::npos) dir = (p == 0 ? "/" : a.substr(0, p));
    }
#endif
    const char* rels[] = { "/cacert.pem", "/../share/retro-browse/cacert.pem" };
    for (std::size_t i = 0; i < 2; ++i) {
        std::string c = dir + rels[i];
        if (file_exists(c)) return c;
    }
    return "";
}

struct LegacyConfig {
    std::string search_engine;
    std::string home_url;
    std::string download_dir;
    std::size_t max_fetch_kb;
    std::size_t max_js_kb;
    LegacyConfig()
        : search_engine("ddg"), home_url("retro:home"),
          download_dir(get_home_dir() + "/Downloads"),
          max_fetch_kb(512), max_js_kb(64) {}

    std::string path() const { return get_home_dir() + "/.config/retro-browse/legacy.conf"; }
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
        }
    }
    void save() const {
        ensure_dir(get_home_dir() + "/.config/retro-browse");
        std::ofstream f(path().c_str(), std::ios::out | std::ios::trunc);
        if (!f) return;
        f << "search_engine=" << search_engine << "\n"
          << "home_url=" << home_url << "\n"
          << "download_dir=" << download_dir << "\n"
          << "max_fetch_kb=" << max_fetch_kb << "\n"
          << "max_js_kb=" << max_js_kb << "\n";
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
    return safe.empty() ? "download.bin" : safe;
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
    std::string status_text;
    TabPage(int X, int Y, int W, int H) : Fl_Group(X, Y, W, H, "New Tab"), history_index(-1), status_text("Ready") {
        view = new Fl_Help_View(X, Y, W, H);
        view->textsize(15);
        end();
        resizable(view);
    }
};

struct AppState {
    Fl_Window* win;
    Fl_Button* back_btn; Fl_Button* fwd_btn;
    Fl_Input* url_input;
    Fl_Tabs* tabs;
    Fl_Box* status;

    Fl_Window* dl_win;
    Fl_Input* dl_url_in;
    Fl_Browser* dl_list;

    Fl_Window* set_win;
    Fl_Choice* set_se;
    Fl_Input* set_home;
    Fl_Input* set_dldir;
    Fl_Input* set_maxhtml;
    Fl_Input* set_maxjs;

    CURL* curl;
    LegacyConfig cfg;
    std::string ca_bundle, pending_url;

    AppState()
        : win(NULL), back_btn(NULL), fwd_btn(NULL), url_input(NULL), tabs(NULL), status(NULL),
          dl_win(NULL), dl_url_in(NULL), dl_list(NULL),
          set_win(NULL), set_se(NULL), set_home(NULL), set_dldir(NULL), set_maxhtml(NULL), set_maxjs(NULL),
          curl(NULL) {}
};

static AppState* g_app = NULL;

static TabPage* current_tab(AppState* app) {
    return dynamic_cast<TabPage*>(app->tabs->value());
}
static void update_chrome(AppState* app) {
    TabPage* t = current_tab(app);
    if (!t) return;
    app->url_input->value(t->current_url == "retro:home" ? "" : t->current_url.c_str());
    app->status->copy_label(t->status_text.c_str());
    if (t->history_index > 0) app->back_btn->activate(); else app->back_btn->deactivate();
    if (t->history_index + 1 < static_cast<int>(t->history.size())) app->fwd_btn->activate();
    else app->fwd_btn->deactivate();
}
static std::string make_home_html(const AppState* app, std::vector<std::string>& out_links) {
    out_links.clear();
    std::ostringstream oss;
    oss << "<html><head><title>Retro Browse Legacy</title></head><body>"
        << "<h1>Retro Browse Legacy (Low RAM)</h1>"
        << "<p>JavaScript disabled. Type a URL or search query above. Click + for a new tab.</p>"
        << "<ul>"
        << "<li><a href=\"" << register_link(out_links, "https://example.com") << "\">Example.com</a></li>"
        << "<li><a href=\"" << register_link(out_links, "https://tr.wikipedia.org/wiki/Ana_Sayfa") << "\">Vikipedi (Turkce)</a></li>"
        << "<li><a href=\"" << register_link(out_links, "https://lite.duckduckgo.com/lite/") << "\">DuckDuckGo Lite</a></li>"
        << "<li><a href=\"" << register_link(out_links, "https://news.ycombinator.com") << "\">Hacker News</a></li>"
        << "<li><a href=\"" << register_link(out_links, "https://example.com/bundle.js") << "\">JS Block Test (0 bytes)</a></li>"
        << "</ul><hr><p><i>Search: " << escape_html(app->cfg.search_engine)
        << " | HTML limit: " << app->cfg.max_fetch_kb << " KB | Inline JS cap: " << app->cfg.max_js_kb
        << " KB | Downloads: " << escape_html(app->cfg.download_dir) << "</i></p></body></html>";
    return oss.str();
}
static std::string resolve_user_input(AppState* app, const std::string& raw_in) {
    std::string s = trim(raw_in);
    if (s.empty() || s == "retro:home") return app->cfg.home_url;
    std::string low = to_lower(s);
    if (starts_with(low, "http://") || starts_with(low, "https://")) return s;
    if (s.find(' ') == std::string::npos && s.find('.') != std::string::npos) return "https://" + s;
    char* esc = curl_easy_escape(app->curl, s.c_str(), static_cast<int>(s.size()));
    std::string q = esc ? std::string(esc) : s;
    if (esc) curl_free(esc);
    if (app->cfg.search_engine == "wiki_tr") return "https://tr.wikipedia.org/w/index.php?search=" + q;
    if (app->cfg.search_engine == "wiki_en") return "https://en.wikipedia.org/w/index.php?search=" + q;
    if (app->cfg.search_engine == "frogfind") return "http://frogfind.com/?q=" + q;
    return "https://lite.duckduckgo.com/lite/?q=" + q;
}
static void download_file(AppState* app, const std::string& url) {
    std::string blocked = check_blocked_url(url);
    app->dl_win->show();
    if (!blocked.empty()) {
        app->dl_list->add(("Blocked: " + blocked).c_str());
        return;
    }
    ensure_dir(app->cfg.download_dir);
    std::string fname = suggest_filename(url);
    std::string dest = app->cfg.download_dir + "/" + fname;
    std::FILE* fp = std::fopen(dest.c_str(), "wb");
    if (!fp) { app->dl_list->add(("Failed: cannot create " + dest).c_str()); return; }

    app->dl_list->add(("Downloading: " + fname + " ...").c_str());
    Fl::check();

    FileDlCtx dctx(fp);
    curl_easy_reset(app->curl);
    curl_easy_setopt(app->curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(app->curl, CURLOPT_WRITEFUNCTION, file_write_cb);
    curl_easy_setopt(app->curl, CURLOPT_WRITEDATA, &dctx);
    curl_easy_setopt(app->curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(app->curl, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(app->curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(app->curl, CURLOPT_USERAGENT, "RetroBrowseLegacy/0.5");
    if (!app->ca_bundle.empty()) curl_easy_setopt(app->curl, CURLOPT_CAINFO, app->ca_bundle.c_str());
    CURLcode res = curl_easy_perform(app->curl);
    std::fclose(fp);

    if (dctx.overflow) {
        std::remove(dest.c_str());
        app->dl_list->add(("Cancelled: " + fname + " exceeds 25 MB Legacy limit").c_str());
    } else if (res != CURLE_OK) {
        std::remove(dest.c_str());
        app->dl_list->add(("Failed: " + fname + " (" + curl_easy_strerror(res) + ")").c_str());
    } else {
        std::ostringstream oss;
        oss << "Completed: " << fname << " (" << (dctx.bytes / 1024) << " KB) -> " << dest;
        app->dl_list->add(oss.str().c_str());
    }
}
static void load_in_tab(AppState* app, TabPage* tab, const std::string& target_url, bool push_hist) {
    if (!tab) return;
    std::string final_url = target_url.empty() ? "retro:home" : target_url;
    if (final_url == "retro:home") {
        std::string h = make_home_html(app, tab->links);
        tab->view->value(h.c_str());
        tab->view->topline(0);
        tab->copy_label("Home");
        tab->current_url = "retro:home";
        tab->status_text = "Ready [Legacy - No JS]";
    } else {
        std::string blocked = check_blocked_url(final_url);
        if (!blocked.empty()) {
            std::string err = "<html><body><h1>Blocked</h1><p>" + escape_html(blocked) + "</p></body></html>";
            tab->view->value(err.c_str());
            tab->copy_label("Blocked");
            tab->current_url = final_url;
            tab->status_text = "Blocked (0 bytes)";
        } else {
            app->status->copy_label("Loading...");
            Fl::check();
            FetchContext ctx(app->cfg.max_fetch_kb * 1024, app->cfg.max_js_kb * 1024, 240000);
            curl_easy_reset(app->curl);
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
            curl_easy_setopt(app->curl, CURLOPT_USERAGENT, "RetroBrowseLegacy/0.5");
            if (!app->ca_bundle.empty()) curl_easy_setopt(app->curl, CURLOPT_CAINFO, app->ca_bundle.c_str());
            CURLcode res = curl_easy_perform(app->curl);
            ctx.js_filter.finish();

            char* eff_cstr = NULL;
            curl_easy_getinfo(app->curl, CURLINFO_EFFECTIVE_URL, &eff_cstr);
            std::string eff = (eff_cstr && *eff_cstr) ? std::string(eff_cstr) : final_url;
            final_url = eff;

            if (ctx.abort_kind == ABORT_DOWNLOAD_FILE) {
                download_file(app, eff);
                tab->status_text = "Sent to Downloads (" + ctx.abort_msg + ")";
                update_chrome(app);
                return;
            } else if (ctx.abort_kind == ABORT_BLOCKED_JS) {
                std::string h = "<html><body><h1>JavaScript Blocked</h1><p>" + escape_html(ctx.abort_msg) + "</p></body></html>";
                tab->view->value(h.c_str());
                tab->copy_label("Blocked");
                tab->status_text = "Blocked JS (0 bytes)";
            } else if (res != CURLE_OK && ctx.abort_kind == ABORT_NONE) {
                std::string h = "<html><body><h1>Connection Error</h1><p>" + escape_html(curl_easy_strerror(res)) + "</p></body></html>";
                tab->view->value(h.c_str());
                tab->copy_label("Error");
                tab->status_text = "Connection error";
            } else {
                std::string title, note = ctx.abort_msg;
                std::string cleaned = clean_html(ctx.js_filter.output(), eff, 240000, note, title, tab->links);
                tab->view->value(cleaned.c_str());
                tab->view->topline(0);
                tab->copy_label((title.size() > 18 ? title.substr(0, 18) : title).c_str());
                std::ostringstream st;
                st << "Done (" << (ctx.total_bytes / 1024) << " KB";
                if (ctx.js_filter.skipped_bytes() > 0) st << ", ~" << std::max<std::size_t>(1, ctx.js_filter.skipped_bytes() / 1024) << " KB JS skipped";
                st << ")";
                tab->status_text = st.str();
            }
            tab->current_url = final_url;
        }
    }
    if (push_hist) {
        if (tab->history_index + 1 < static_cast<int>(tab->history.size()))
            tab->history.erase(tab->history.begin() + tab->history_index + 1, tab->history.end());
        tab->history.push_back(final_url);
        if (tab->history.size() > kMaxHistory) tab->history.erase(tab->history.begin());
        tab->history_index = static_cast<int>(tab->history.size()) - 1;
    }
    app->tabs->redraw();
    update_chrome(app);
}

static void deferred_load_cb(void* d) {
    AppState* app = static_cast<AppState*>(d);
    load_in_tab(app, current_tab(app), app->pending_url, true);
}
static const char* link_cb(Fl_Widget*, const char* uri) {
    if (!uri || !*uri || !g_app) return NULL;
    std::string t(uri);
    std::size_t pos = t.find("retro_link_");
    if (pos != std::string::npos) {
        std::size_t idx = static_cast<std::size_t>(std::strtoull(t.c_str() + pos + 11, NULL, 10));
        TabPage* tab = current_tab(g_app);
        if (tab && idx < tab->links.size()) {
            g_app->pending_url = tab->links[idx];
            Fl::remove_timeout(deferred_load_cb, g_app);
            Fl::add_timeout(0.0, deferred_load_cb, g_app);
        }
        return NULL;
    }
    if (t == "retro:home" || starts_with(t, "http://") || starts_with(t, "https://")) {
        g_app->pending_url = t;
        Fl::remove_timeout(deferred_load_cb, g_app);
        Fl::add_timeout(0.0, deferred_load_cb, g_app);
    }
    return NULL;
}
static TabPage* create_tab(AppState* app, const std::string& url) {
    int tx = app->tabs->x(), ty = app->tabs->y() + 26, tw = app->tabs->w(), th = app->tabs->h() - 26;
    app->tabs->begin();
    TabPage* tp = new TabPage(tx, ty, tw, th);
    tp->view->link(link_cb);
    app->tabs->end();
    app->tabs->value(tp);
    load_in_tab(app, tp, url, true);
    return tp;
}
static void go_cb(Fl_Widget*, void* d) {
    AppState* app = static_cast<AppState*>(d);
    std::string raw = app->url_input->value() ? app->url_input->value() : "";
    load_in_tab(app, current_tab(app), resolve_user_input(app, raw), true);
}
static void back_cb(Fl_Widget*, void* d) {
    AppState* app = static_cast<AppState*>(d); TabPage* t = current_tab(app);
    if (t && t->history_index > 0) load_in_tab(app, t, t->history[static_cast<std::size_t>(--t->history_index)], false);
}
static void fwd_cb(Fl_Widget*, void* d) {
    AppState* app = static_cast<AppState*>(d); TabPage* t = current_tab(app);
    if (t && t->history_index + 1 < static_cast<int>(t->history.size()))
        load_in_tab(app, t, t->history[static_cast<std::size_t>(++t->history_index)], false);
}
static void home_cb(Fl_Widget*, void* d) {
    AppState* app = static_cast<AppState*>(d);
    load_in_tab(app, current_tab(app), app->cfg.home_url, true);
}
static void new_tab_cb(Fl_Widget*, void* d) {
    AppState* app = static_cast<AppState*>(d);
    create_tab(app, app->cfg.home_url);
}
static void close_tab_cb(Fl_Widget*, void* d) {
    AppState* app = static_cast<AppState*>(d);
    TabPage* t = current_tab(app);
    if (!t) return;
    if (app->tabs->children() <= 1) { load_in_tab(app, t, "retro:home", true); return; }
    app->tabs->remove(t);
    Fl::delete_widget(t);
    app->tabs->value(app->tabs->child(0));
    app->tabs->redraw();
    update_chrome(app);
}
static void tab_cb(Fl_Widget*, void* d) { update_chrome(static_cast<AppState*>(d)); }
static void open_dl_cb(Fl_Widget*, void* d) { static_cast<AppState*>(d)->dl_win->show(); }
static void start_dl_cb(Fl_Widget*, void* d) {
    AppState* app = static_cast<AppState*>(d);
    std::string u = trim(app->dl_url_in->value() ? app->dl_url_in->value() : "");
    if (!u.empty()) download_file(app, u);
}
static void clear_dl_cb(Fl_Widget*, void* d) { static_cast<AppState*>(d)->dl_list->clear(); }
static void open_set_cb(Fl_Widget*, void* d) {
    AppState* app = static_cast<AppState*>(d);
    int idx = 0;
    if (app->cfg.search_engine == "wiki_tr") idx = 1;
    else if (app->cfg.search_engine == "wiki_en") idx = 2;
    else if (app->cfg.search_engine == "frogfind") idx = 3;
    app->set_se->value(idx);
    app->set_home->value(app->cfg.home_url.c_str());
    app->set_dldir->value(app->cfg.download_dir.c_str());
    app->set_maxhtml->value(std::to_string(app->cfg.max_fetch_kb).c_str());
    app->set_maxjs->value(std::to_string(app->cfg.max_js_kb).c_str());
    app->set_win->show();
}
static void save_set_cb(Fl_Widget*, void* d) {
    AppState* app = static_cast<AppState*>(d);
    const char* keys[] = { "ddg", "wiki_tr", "wiki_en", "frogfind" };
    int v = app->set_se->value();
    app->cfg.search_engine = (v >= 0 && v < 4) ? keys[v] : "ddg";
    std::string h = trim(app->set_home->value() ? app->set_home->value() : "");
    app->cfg.home_url = h.empty() ? "retro:home" : h;
    std::string dl = trim(app->set_dldir->value() ? app->set_dldir->value() : "");
    if (!dl.empty()) app->cfg.download_dir = dl;
    int mh = std::atoi(app->set_maxhtml->value()); if (mh >= 64) app->cfg.max_fetch_kb = static_cast<std::size_t>(mh);
    int mj = std::atoi(app->set_maxjs->value()); if (mj >= 8) app->cfg.max_js_kb = static_cast<std::size_t>(mj);
    app->cfg.save();
    app->set_win->hide();
    app->status->copy_label("Settings saved.");
}

int main(int argc, char** argv) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    AppState app; g_app = &app;
    app.cfg.load();
    app.ca_bundle = find_ca_bundle(argc > 0 ? argv[0] : "");
    std::string initial_url = app.cfg.home_url;
    for (int i = 1; i < argc; ++i) {
        std::string a(argv[i]);
        if (a == "--profile" && i + 1 < argc) { ++i; }
        else if (a == "--max-fetch-kb" && i + 1 < argc) { int v = std::atoi(argv[++i]); if (v >= 64) app.cfg.max_fetch_kb = static_cast<std::size_t>(v); }
        else if (a == "--max-js-kb" && i + 1 < argc) { int v = std::atoi(argv[++i]); if (v >= 8) app.cfg.max_js_kb = static_cast<std::size_t>(v); }
        else if (!a.empty() && a[0] != '-') initial_url = a;
    }
    app.curl = curl_easy_init();
    if (!app.curl) { curl_global_cleanup(); return 1; }

    Fl_Window win(980, 650, "Retro Browse Legacy");
    Fl_Group tb(0, 0, 980, 40);
    Fl_Button back_btn(6, 6, 30, 28, "<");
    Fl_Button fwd_btn(40, 6, 30, 28, ">");
    Fl_Button home_btn(74, 6, 48, 28, "Home");
    Fl_Button new_btn(126, 6, 28, 28, "+");
    Fl_Button cls_btn(158, 6, 28, 28, "x");
    Fl_Input url_in(192, 6, 560, 28);
    Fl_Button go_btn(758, 6, 42, 28, "Go");
    Fl_Button dl_btn(804, 6, 86, 28, "Downloads");
    Fl_Button set_btn(894, 6, 78, 28, "Settings");
    tb.end(); tb.resizable(&url_in);

    Fl_Tabs tabs(0, 40, 980, 584);
    tabs.end();
    Fl_Box status(0, 624, 980, 26, "Ready [Legacy]");
    status.box(FL_FLAT_BOX); status.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    win.end(); win.resizable(&tabs);

    // English Downloads Window
    Fl_Window dl_win(520, 300, "Downloads");
    Fl_Input dl_url_in(70, 10, 340, 28, "URL:");
    Fl_Button dl_go(416, 10, 94, 28, "Download");
    Fl_Browser dl_list(10, 46, 500, 206);
    Fl_Button dl_clr(416, 260, 94, 28, "Clear");
    dl_win.end();
    dl_go.callback(start_dl_cb, &app);
    dl_clr.callback(clear_dl_cb, &app);

    // Settings Window
    Fl_Window set_win(440, 240, "Settings - Retro Browse Legacy");
    Fl_Choice set_se(140, 14, 280, 28, "Search Engine:");
    set_se.add("DuckDuckGo Lite|Wikipedia (TR)|Wikipedia (EN)|FrogFind");
    Fl_Input set_home(140, 50, 280, 28, "Home Page:");
    Fl_Input set_dldir(140, 86, 280, 28, "Download Dir:");
    Fl_Input set_maxhtml(140, 122, 110, 28, "Max HTML (KB):");
    Fl_Input set_maxjs(140, 158, 110, 28, "Max JS (KB):");
    Fl_Button set_save(330, 198, 90, 28, "Save");
    set_win.end();
    set_save.callback(save_set_cb, &app);

    app.win = &win; app.back_btn = &back_btn; app.fwd_btn = &fwd_btn;
    app.url_input = &url_in; app.tabs = &tabs; app.status = &status;
    app.dl_win = &dl_win; app.dl_url_in = &dl_url_in; app.dl_list = &dl_list;
    app.set_win = &set_win; app.set_se = &set_se; app.set_home = &set_home;
    app.set_dldir = &set_dldir; app.set_maxhtml = &set_maxhtml; app.set_maxjs = &set_maxjs;

    back_btn.callback(back_cb, &app); fwd_btn.callback(fwd_cb, &app);
    home_btn.callback(home_cb, &app); new_btn.callback(new_tab_cb, &app);
    cls_btn.callback(close_tab_cb, &app); go_btn.callback(go_cb, &app);
    dl_btn.callback(open_dl_cb, &app); set_btn.callback(open_set_cb, &app);
    tabs.callback(tab_cb, &app);
    url_in.when(FL_WHEN_ENTER_KEY | FL_WHEN_NOT_CHANGED);
    url_in.callback(go_cb, &app);

    win.show();
    create_tab(&app, resolve_user_input(&app, initial_url));
    int rc = Fl::run();
    curl_easy_cleanup(app.curl);
    curl_global_cleanup();
    return rc;
}
