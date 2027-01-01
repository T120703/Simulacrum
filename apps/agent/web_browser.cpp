#include "web_browser.hpp"
#include "memory_retriever.hpp"
#include <algorithm>
#include <cctype>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>

#ifdef SIMULACRUM_HAS_CURL
#include <curl/curl.h>
#endif

namespace simulacrum::agent {
namespace {
using Json = nlohmann::json;

constexpr size_t kMaxDownloadBytes = 256 * 1024;
constexpr long kConnectTimeoutSec = 8;
constexpr long kTransferTimeoutSec = 15;
constexpr const char* kUserAgent = "SimulacrumAgent/1.0 (https://github.com/T120703/Simulacrum)";

std::string to_lower_copy(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim_ws(const std::string& s) {
    const auto l = s.find_first_not_of(" \t\r\n");
    if (l == std::string::npos) return {};
    const auto r = s.find_last_not_of(" \t\r\n");
    return s.substr(l, r - l + 1);
}

std::string collapse_ws(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool in_ws = false;
    for (unsigned char c : s) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v') {
            if (!in_ws && !out.empty()) out.push_back(' ');
            in_ws = true;
        } else {
            out.push_back(static_cast<char>(c));
            in_ws = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string decode_html_entities(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '&') {
            const auto semi = s.find(';', i + 1);
            if (semi != std::string::npos && semi - i <= 10) {
                const std::string ent = s.substr(i + 1, semi - i - 1);
                if (ent == "amp") { out.push_back('&'); i = semi; continue; }
                if (ent == "lt") { out.push_back('<'); i = semi; continue; }
                if (ent == "gt") { out.push_back('>'); i = semi; continue; }
                if (ent == "quot") { out.push_back('"'); i = semi; continue; }
                if (ent == "apos" || ent == "#39" || ent == "#x27") { out.push_back('\''); i = semi; continue; }
                if (ent == "nbsp" || ent == "#160") { out.push_back(' '); i = semi; continue; }
                if (ent == "ndash" || ent == "#8211") { out += "-"; i = semi; continue; }
                if (ent == "mdash" || ent == "#8212") { out += " - "; i = semi; continue; }
                if (!ent.empty() && ent[0] == '#') {
                    try {
                        int code = (ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X'))
                            ? std::stoi(ent.substr(2), nullptr, 16)
                            : std::stoi(ent.substr(1), nullptr, 10);
                        if (code >= 32 && code < 127) {
                            out.push_back(static_cast<char>(code));
                            i = semi;
                            continue;
                        }
                    } catch (...) {}
                }
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string url_encode(const std::string& s) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0x0F]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

std::string remove_tag_blocks(const std::string& html, const std::string& tag_name) {
    std::string out;
    out.reserve(html.size());
    const std::string low = to_lower_copy(html);
    const std::string open_tag = "<" + tag_name;
    const std::string close_tag = "</" + tag_name;
    size_t pos = 0;
    while (pos < html.size()) {
        const auto start = low.find(open_tag, pos);
        if (start == std::string::npos) {
            out.append(html, pos, html.size() - pos);
            break;
        }
        // Ensure tag boundary (space, '>', or '/')
        const size_t after = start + open_tag.size();
        if (after < html.size() && std::isalnum(static_cast<unsigned char>(html[after]))) {
            out.append(html, pos, after - pos);
            pos = after;
            continue;
        }
        out.append(html, pos, start - pos);
        const auto end = low.find(close_tag, after);
        if (end == std::string::npos) break;
        const auto close_gt = low.find('>', end + close_tag.size());
        if (close_gt == std::string::npos) break;
        out.push_back(' ');
        pos = close_gt + 1;
    }
    return out;
}

#ifdef SIMULACRUM_HAS_CURL
struct CurlWriteState {
    std::string body;
    size_t max_bytes = kMaxDownloadBytes;
    std::shared_ptr<std::atomic<bool>> cancel;
};

size_t curl_write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* st = static_cast<CurlWriteState*>(userdata);
    if (st->cancel && st->cancel->load()) return 0;
    const size_t total = size * nmemb;
    if (st->body.size() >= st->max_bytes) return total; // discard excess gracefully
    const size_t keep = std::min(total, st->max_bytes - st->body.size());
    st->body.append(ptr, keep);
    return total;
}

int curl_progress_cb(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    auto* cancel = static_cast<std::atomic<bool>*>(clientp);
    return (cancel && cancel->load()) ? 1 : 0;
}

struct HttpRawResponse {
    bool ok = false;
    long status = 0;
    std::string final_url;
    std::string content_type;
    std::string body;
    std::string error;
};

HttpRawResponse http_get(const std::string& url,
                         const std::shared_ptr<std::atomic<bool>>& cancel) {
    HttpRawResponse res;
    if (!WebBrowser::is_allowed_url(url)) {
        res.error = "Skema URL tidak diizinkan (hanya http:// atau https://).";
        return res;
    }
    CURL* curl = curl_easy_init();
    if (!curl) {
        res.error = "Gagal menginisialisasi libcurl.";
        return res;
    }
    CurlWriteState st;
    st.cancel = cancel;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, kUserAgent);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, kConnectTimeoutSec);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, kTransferTimeoutSec);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &st);
    if (cancel) {
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curl_progress_cb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, cancel.get());
    }

    const CURLcode code = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.status);
    char* eff_url = nullptr;
    if (curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &eff_url) == CURLE_OK && eff_url) {
        res.final_url = eff_url;
    } else {
        res.final_url = url;
    }
    char* ct = nullptr;
    if (curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &ct) == CURLE_OK && ct) {
        res.content_type = to_lower_copy(ct);
    }
    curl_easy_cleanup(curl);

    if (code != CURLE_OK) {
        res.error = std::string("HTTP request gagal: ") + curl_easy_strerror(code);
        return res;
    }
    if (res.status < 200 || res.status >= 400) {
        res.error = "HTTP status " + std::to_string(res.status);
        return res;
    }
    res.ok = true;
    res.body = std::move(st.body);
    return res;
}
#endif

} // namespace

bool WebBrowser::is_allowed_url(const std::string& url) {
    const std::string low = to_lower_copy(trim_ws(url));
    return low.rfind("http://", 0) == 0 || low.rfind("https://", 0) == 0;
}

std::string WebBrowser::resolve_url(const std::string& base_url, const std::string& href_raw) {
    const std::string href = trim_ws(decode_html_entities(href_raw));
    if (href.empty() || href[0] == '#') return {};
    const std::string low = to_lower_copy(href);
    if (low.rfind("javascript:", 0) == 0 || low.rfind("mailto:", 0) == 0 || low.rfind("tel:", 0) == 0) {
        return {};
    }
    if (low.rfind("http://", 0) == 0 || low.rfind("https://", 0) == 0) return href;

    const auto scheme_pos = base_url.find("://");
    if (scheme_pos == std::string::npos) return {};
    const std::string scheme = base_url.substr(0, scheme_pos);
    const auto host_start = scheme_pos + 3;
    const auto path_start = base_url.find('/', host_start);
    const std::string origin = (path_start == std::string::npos)
        ? base_url
        : base_url.substr(0, path_start);

    if (href.rfind("//", 0) == 0) return scheme + ":" + href;
    if (href[0] == '/') return origin + href;

    if (path_start == std::string::npos) return origin + "/" + href;
    const auto last_slash = base_url.rfind('/');
    const std::string dir = (last_slash != std::string::npos && last_slash >= path_start)
        ? base_url.substr(0, last_slash + 1)
        : (origin + "/");
    return dir + href;
}

std::string WebBrowser::strip_html_to_text(const std::string& html, std::string* title_out) {
    if (title_out) {
        title_out->clear();
        const std::string low = to_lower_copy(html);
        const auto t_open = low.find("<title");
        if (t_open != std::string::npos) {
            const auto gt = low.find('>', t_open);
            const auto t_close = (gt != std::string::npos) ? low.find("</title>", gt) : std::string::npos;
            if (gt != std::string::npos && t_close != std::string::npos && t_close > gt + 1) {
                *title_out = collapse_ws(decode_html_entities(html.substr(gt + 1, t_close - gt - 1)));
            }
        }
    }

    // Remove HTML comments
    std::string cleaned;
    cleaned.reserve(html.size());
    size_t pos = 0;
    while (pos < html.size()) {
        const auto c_start = html.find("<!--", pos);
        if (c_start == std::string::npos) {
            cleaned.append(html, pos, html.size() - pos);
            break;
        }
        cleaned.append(html, pos, c_start - pos);
        const auto c_end = html.find("-->", c_start + 4);
        if (c_end == std::string::npos) break;
        pos = c_end + 3;
    }

    cleaned = remove_tag_blocks(cleaned, "script");
    cleaned = remove_tag_blocks(cleaned, "style");
    cleaned = remove_tag_blocks(cleaned, "noscript");
    cleaned = remove_tag_blocks(cleaned, "svg");

    std::string text;
    text.reserve(cleaned.size());
    bool in_tag = false;
    for (size_t i = 0; i < cleaned.size(); ++i) {
        if (cleaned[i] == '<') {
            in_tag = true;
            text.push_back(' ');
            continue;
        }
        if (cleaned[i] == '>') {
            in_tag = false;
            continue;
        }
        if (!in_tag) text.push_back(cleaned[i]);
    }
    return collapse_ws(decode_html_entities(text));
}

std::vector<WebLink> WebBrowser::extract_links(const std::string& html,
                                               const std::string& base_url,
                                               size_t max_links) {
    std::vector<WebLink> out;
    if (max_links == 0) return out;
    const std::string low = to_lower_copy(html);
    std::set<std::string> seen;
    size_t pos = 0;
    while (pos < html.size() && out.size() < max_links) {
        const auto a_start = low.find("<a", pos);
        if (a_start == std::string::npos) break;
        const size_t after = a_start + 2;
        if (after >= html.size() || !std::isspace(static_cast<unsigned char>(html[after]))) {
            pos = after;
            continue;
        }
        const auto tag_end = html.find('>', after);
        if (tag_end == std::string::npos) break;
        const auto a_close = low.find("</a>", tag_end + 1);
        if (a_close == std::string::npos) break;

        const std::string attrs = html.substr(after, tag_end - after);
        const std::string attrs_low = low.substr(after, tag_end - after);
        const auto href_pos = attrs_low.find("href=");
        if (href_pos != std::string::npos) {
            size_t val_start = href_pos + 5;
            while (val_start < attrs.size() && std::isspace(static_cast<unsigned char>(attrs[val_start]))) {
                ++val_start;
            }
            std::string href;
            if (val_start < attrs.size() && (attrs[val_start] == '"' || attrs[val_start] == '\'')) {
                const char q = attrs[val_start++];
                const auto q_end = attrs.find(q, val_start);
                if (q_end != std::string::npos) href = attrs.substr(val_start, q_end - val_start);
            } else {
                const auto sp = attrs.find_first_of(" \t\r\n>", val_start);
                href = attrs.substr(val_start, sp == std::string::npos ? std::string::npos : sp - val_start);
            }
            const std::string resolved = resolve_url(base_url, href);
            const std::string label = strip_html_to_text(html.substr(tag_end + 1, a_close - tag_end - 1));
            if (!resolved.empty() && !label.empty() && label.size() >= 2 && seen.insert(resolved).second) {
                out.push_back({truncate_utf8_safe(label, 80), resolved});
            }
        }
        pos = a_close + 4;
    }
    return out;
}

WebPageResult WebBrowser::fetch(const std::string& url,
                                const std::string& focus,
                                size_t max_excerpt_chars,
                                const std::shared_ptr<std::atomic<bool>>& cancel) {
    WebPageResult out;
#ifndef SIMULACRUM_HAS_CURL
    (void)url; (void)focus; (void)max_excerpt_chars; (void)cancel;
    out.error = "Browser tool tidak aktif (dibangun tanpa libcurl).";
    return out;
#else
    auto raw = http_get(url, cancel);
    out.http_status = raw.status;
    out.final_url = raw.final_url;
    if (!raw.ok) {
        out.error = raw.error;
        return out;
    }
    const bool is_json = raw.content_type.find("json") != std::string::npos;
    const bool is_plain = raw.content_type.find("text/plain") != std::string::npos;
    std::string clean_text;
    if (is_json || is_plain) {
        clean_text = collapse_ws(raw.body);
    } else {
        clean_text = strip_html_to_text(raw.body, &out.title);
        out.links = extract_links(raw.body, out.final_url, 10);
    }
    out.total_chars = clean_text.size();
    const size_t cap = std::max<size_t>(120, max_excerpt_chars);
    if (clean_text.size() > cap) {
        out.truncated = true;
        out.excerpt = focus.empty()
            ? truncate_utf8_safe(clean_text, cap)
            : MemoryRetriever::extract_focused_excerpt(clean_text, focus, cap);
    } else {
        out.truncated = false;
        out.excerpt = std::move(clean_text);
    }
    out.ok = true;
    return out;
#endif
}

WebSearchResult WebBrowser::search(const std::string& query,
                                   const std::string& source,
                                   size_t max_hits,
                                   const std::shared_ptr<std::atomic<bool>>& cancel) {
    WebSearchResult out;
#ifndef SIMULACRUM_HAS_CURL
    (void)query; (void)source; (void)max_hits; (void)cancel;
    out.error = "Browser tool tidak aktif (dibangun tanpa libcurl).";
    return out;
#else
    const std::string q = trim_ws(query);
    if (q.empty()) {
        out.error = "Query pencarian kosong.";
        return out;
    }
    const size_t limit = std::clamp<size_t>(max_hits, 1, 8);
    const std::string src = to_lower_copy(trim_ws(source));

    if (src == "hn" || src == "hackernews") {
        out.engine = "hn_algolia";
        const std::string api_url =
            "https://hn.algolia.com/api/v1/search?query=" + url_encode(q) +
            "&hitsPerPage=" + std::to_string(limit);
        auto raw = http_get(api_url, cancel);
        if (!raw.ok) { out.error = raw.error; return out; }
        try {
            const auto j = Json::parse(raw.body);
            if (j.contains("hits") && j.at("hits").is_array()) {
                for (const auto& h : j.at("hits")) {
                    const auto title = h.value("title", std::string());
                    std::string url = h.value("url", std::string());
                    if (url.empty() && h.contains("objectID") && h.at("objectID").is_string()) {
                        url = "https://news.ycombinator.com/item?id=" + h.at("objectID").get<std::string>();
                    }
                    if (title.empty() || url.empty()) continue;
                    std::string snip = "Points: " + std::to_string(h.value("points", 0)) +
                                       ", Comments: " + std::to_string(h.value("num_comments", 0));
                    out.hits.push_back({title, url, snip});
                }
            }
            out.ok = true;
        } catch (const std::exception& ex) {
            out.error = std::string("Gagal parse hasil HN: ") + ex.what();
        }
        return out;
    }

    auto search_wiki = [&](const std::string& lang) -> WebSearchResult {
        WebSearchResult r;
        r.engine = "wikipedia_" + lang;
        const std::string api_url =
            "https://" + lang + ".wikipedia.org/w/api.php?action=query&list=search&srsearch=" +
            url_encode(q) + "&srlimit=" + std::to_string(limit) + "&format=json";
        auto raw = http_get(api_url, cancel);
        if (!raw.ok) { r.error = raw.error; return r; }
        try {
            const auto j = Json::parse(raw.body);
            if (j.contains("query") && j.at("query").contains("search") &&
                j.at("query").at("search").is_array()) {
                for (const auto& item : j.at("query").at("search")) {
                    const auto title = item.value("title", std::string());
                    if (title.empty()) continue;
                    std::string slug = title;
                    std::replace(slug.begin(), slug.end(), ' ', '_');
                    const std::string page_url =
                        "https://" + lang + ".wikipedia.org/wiki/" + url_encode(slug);
                    const std::string snip = strip_html_to_text(item.value("snippet", std::string()));
                    r.hits.push_back({title, page_url, truncate_utf8_safe(snip, 240)});
                }
            }
            r.ok = true;
        } catch (const std::exception& ex) {
            r.error = std::string("Gagal parse hasil Wikipedia: ") + ex.what();
        }
        return r;
    };

    const std::string primary = (src == "wikipedia_id" || src == "id") ? "id" : "en";
    const std::string fallback = (primary == "id") ? "en" : "id";
    out = search_wiki(primary);
    if (out.ok && out.hits.empty()) {
        auto fb = search_wiki(fallback);
        if (fb.ok && !fb.hits.empty()) out = std::move(fb);
    }
    return out;
#endif
}

bool needs_web_research(const std::string& input) {
    const std::string low = to_lower_copy(input);
    if (low.find("http://") != std::string::npos || low.find("https://") != std::string::npos) {
        return true;
    }
    static const std::vector<std::string> kWebCues = {
        "cari di internet", "cari di web", "cari online", "telusuri web", "telusuri internet",
        "buka situs", "buka halaman", "buka url", "buka web", "akses browser", "lewat browser",
        "gunakan browser", "pakai browser", "wikipedia", "kumpulkan informasi", "riset tentang",
        "riset mendalam", "search the web", "browse ", "fetch url"
    };
    for (const auto& cue : kWebCues) {
        if (low.find(cue) != std::string::npos) return true;
    }
    return false;
}

} // namespace simulacrum::agent
