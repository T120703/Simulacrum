#pragma once
#include <atomic>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::agent {

struct WebLink {
    std::string text;
    std::string url;
};

struct WebPageResult {
    bool ok = false;
    long http_status = 0;
    std::string final_url;
    std::string title;
    std::string excerpt;
    bool truncated = false;
    size_t total_chars = 0;
    std::vector<WebLink> links;
    std::string error;
};

struct WebSearchHit {
    std::string title;
    std::string url;
    std::string snippet;
};

struct WebSearchResult {
    bool ok = false;
    std::string engine;
    std::vector<WebSearchHit> hits;
    std::string error;
};

// Lightweight, bounded, read-only HTTP/HTML browser primitives for the `web` Worker.
class WebBrowser {
public:
    static bool is_allowed_url(const std::string& url);
    static std::string resolve_url(const std::string& base_url, const std::string& href);
    static std::string strip_html_to_text(const std::string& html, std::string* title_out = nullptr);
    static std::vector<WebLink> extract_links(const std::string& html,
                                              const std::string& base_url,
                                              size_t max_links = 12);

    static WebPageResult fetch(const std::string& url,
                               const std::string& focus = {},
                               size_t max_excerpt_chars = 1200,
                               const std::shared_ptr<std::atomic<bool>>& cancel = nullptr);

    static WebSearchResult search(const std::string& query,
                                  const std::string& source = "wikipedia_en",
                                  size_t max_hits = 5,
                                  const std::shared_ptr<std::atomic<bool>>& cancel = nullptr);
};

// Deterministic cue check for whether a user request asks to browse or search external web sources.
bool needs_web_research(const std::string& input);

} // namespace simulacrum::agent
