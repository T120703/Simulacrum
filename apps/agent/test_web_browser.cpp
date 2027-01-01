#include "thinking.hpp"
#include "web_browser.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace agent = simulacrum::agent;

void check(bool ok, const std::string& msg) {
    if (!ok) throw std::runtime_error(msg);
}
} // namespace

int main() {
    // 1. URL scheme security guard
    check(agent::WebBrowser::is_allowed_url("https://example.com/page"), "https must be allowed");
    check(agent::WebBrowser::is_allowed_url("http://127.0.0.1:8080/test"), "http must be allowed");
    check(!agent::WebBrowser::is_allowed_url("file:///etc/passwd"), "file:// must be blocked");
    check(!agent::WebBrowser::is_allowed_url("ftp://example.com/a"), "ftp:// must be blocked");
    check(!agent::WebBrowser::is_allowed_url("javascript:alert(1)"), "javascript: must be blocked");

    // 2. Relative URL resolution
    check(agent::WebBrowser::resolve_url("https://en.wikipedia.org/wiki/Voyager_1", "/wiki/Voyager_2") ==
          "https://en.wikipedia.org/wiki/Voyager_2", "root-relative resolve failed");
    check(agent::WebBrowser::resolve_url("https://example.com/docs/intro.html", "guide.html") ==
          "https://example.com/docs/guide.html", "relative resolve failed");
    check(agent::WebBrowser::resolve_url("https://example.com/a", "//cdn.example.com/b") ==
          "https://cdn.example.com/b", "protocol-relative resolve failed");
    check(agent::WebBrowser::resolve_url("https://example.com/a", "#section").empty(),
          "fragment-only link should be ignored");
    check(agent::WebBrowser::resolve_url("https://example.com/a", "mailto:test@example.com").empty(),
          "mailto link should be ignored");

    // 3. HTML stripping & title extraction
    const std::string html =
        "<html><head><title>Voyager &amp; Helios &quot;Mission&quot;</title>"
        "<style>body { color: red; }</style>"
        "<script>const secret = 'SHOULD_NOT_APPEAR';</script></head>"
        "<body><!-- hidden comment --><h1>Misi Voyager 1</h1>"
        "<p>Diluncurkan pada 5 September 1977 &nbsp; oleh NASA&#39;s JPL.</p>"
        "<a href=\"/wiki/Voyager_2\">Voyager 2</a>"
        "<a href=\"https://science.nasa.gov/voyager\">NASA Voyager</a>"
        "<a href=\"#top\">Top</a>"
        "</body></html>";
    std::string title;
    const auto text = agent::WebBrowser::strip_html_to_text(html, &title);
    check(title == "Voyager & Helios \"Mission\"", "unexpected title: " + title);
    check(text.find("SHOULD_NOT_APPEAR") == std::string::npos, "script content leaked");
    check(text.find("color: red") == std::string::npos, "style content leaked");
    check(text.find("hidden comment") == std::string::npos, "html comment leaked");
    check(text.find("5 September 1977") != std::string::npos, "body text missing");
    check(text.find("NASA's JPL") != std::string::npos, "html entity decode failed: " + text);

    // 4. Link extraction
    const auto links = agent::WebBrowser::extract_links(html, "https://en.wikipedia.org/wiki/Voyager_1", 10);
    check(links.size() == 2, "expected 2 valid links, got " + std::to_string(links.size()));
    check(links[0].url == "https://en.wikipedia.org/wiki/Voyager_2" && links[0].text == "Voyager 2",
          "first link mismatch: " + links[0].url);
    check(links[1].url == "https://science.nasa.gov/voyager" && links[1].text == "NASA Voyager",
          "second link mismatch: " + links[1].url);

    // 5. Blocked scheme fetch returns ok=false without crashing
    const auto blocked = agent::WebBrowser::fetch("file:///etc/passwd", "", 400);
    check(!blocked.ok && !blocked.error.empty(), "file:// fetch should fail cleanly");

    // 6. Web research cues (positive and negative)
    check(agent::needs_web_research("Buka https://example.com dan ringkas isinya"), "URL should trigger web research");
    check(agent::needs_web_research("Kumpulkan informasi dari Wikipedia tentang Voyager 1 dan Voyager 2"),
          "Wikipedia/collect info cue should trigger web research");
    check(!agent::needs_web_research("Siapa presiden Mars?"), "plain memory-miss question must NOT trigger web research");
    check(!agent::needs_web_research("Apa kode otorisasi mode hemat Proyek Helios-9?"),
          "local memory question must NOT trigger web research");

    // 7. Role config includes read-only `web` Worker in both compact and standard profiles
    const auto roles = agent::AgentRolesConfig::defaults();
    const auto* w_compact = roles.compact.worker("web");
    const auto* w_standard = roles.standard.worker("web");
    check(w_compact && w_compact->read_only, "compact web worker missing or not read-only");
    check(w_standard && w_standard->read_only, "standard web worker missing or not read-only");

    std::cout << "agent-web-browser-tests passed\n";
    return 0;
}
