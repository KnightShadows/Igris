#include "browser_engine.hpp"
#include "css.hpp"
#include "ddg.hpp"
#include "display_list.hpp"
#include "dom.hpp"
#include "graphics.hpp"
#include "html.hpp"
#include "index.hpp"
#include "layout.hpp"
#include "storage.hpp"
#include "media.hpp"
#include "tokenizer.hpp"
#include "net.hpp"

#include <cassert>
#include <cstdio>
#include <iostream>
#include <string>

static void test_tokenizer() {
    auto tokens = scout::tokenize("The quick, brown fox jumps over the lazy dog!");
    assert(tokens.size() == 7);
    assert(tokens[0].text == "quick");
    assert(tokens[1].text == "brown");
    assert(tokens[2].text == "fox");
    // Original position of "quick" is 1 (after stopword "the" at 0)
    assert(tokens[0].position == 1);
    assert(tokens[1].position == 2);
}

static void test_bm25_and_modes() {
    scout::InvertedIndex idx;
    idx.add_document("doc1.md", "BM25 Guide", "BM25 ranking algorithm for fast search engines. Search relevance matters.");
    idx.add_document("doc2.md", "Inverted Index", "Inverted index maps terms to posting lists for full text search.");
    idx.add_document("doc3.md", "Compilers", "Lexing, parsing, and code generation in modern C++ compilers.");

    // AND search
    auto r1 = idx.search("search ranking");
    assert(r1.size() == 1);
    assert(r1[0].path == "doc1.md");

    // OR search
    scout::SearchOptions or_opts;
    or_opts.mode = scout::QueryMode::Or;
    auto r2 = idx.search("bm25 compilers", or_opts);
    assert(r2.size() == 2);

    // Inline OR syntax
    auto r3 = idx.search("bm25 OR compilers");
    assert(r3.size() == 2);

    // Negation
    auto r4 = idx.search("search -ranking");
    assert(r4.size() == 1);
    assert(r4[0].path == "doc2.md");
}

static void test_phrase_and_prefix() {
    scout::InvertedIndex idx;
    idx.add_document("a.md", "A", "fast inverted index supports phrase search");
    idx.add_document("b.md", "B", "inverted files and fast search engines");

    auto p = idx.search("\"inverted index\"");
    assert(p.size() == 1);
    assert(p[0].path == "a.md");

    auto pref = idx.search("sear*");
    assert(pref.size() == 2);

    auto pref2 = idx.search("eng*");
    assert(pref2.size() == 1);
    assert(pref2[0].path == "b.md");
}

static void test_persistence() {
    const std::string tmp_path = "test_scout_tmp.idx";
    {
        scout::InvertedIndex idx;
        idx.add_document("hello.md", "Hello", "Persistent binary index for scout search engine");
        idx.add_document("world.md", "World", "C++20 makes fast command line tools easy");
        idx.save(tmp_path);
    }

    auto loaded = scout::InvertedIndex::load(tmp_path);
    assert(loaded.stats().doc_count == 2);
    auto r = loaded.search("\"binary index\"");
    assert(r.size() == 1);
    assert(r[0].path == "hello.md");

    std::remove(tmp_path.c_str());
}

static void test_url_and_html() {
    assert(scout::looks_like_url("example.com"));
    assert(scout::looks_like_url("https://news.ycombinator.com/news"));
    assert(scout::looks_like_url("localhost:8080"));
    assert(!scout::looks_like_url("bm25 ranking"));
    assert(!scout::looks_like_url("ber*"));

    assert(scout::normalize_url("example.com") == "https://example.com");
    assert(scout::resolve_url("https://example.com/a/b", "/c") == "https://example.com/c");
    assert(scout::resolve_url("https://example.com/a/b", "d.html") == "https://example.com/a/d.html");

    const std::string html =
        "<html><head><title>Test &amp; Demo</title><style>body{color:red}</style></head>"
        "<body><h1>Hello World</h1><p>Visit <a href=\"/docs\">Docs</a> today.</p>"
        "<ul><li>Fast</li><li>Native</li></ul></body></html>";
    auto page = scout::parse_html(html, "https://example.com/", 80);
    assert(page.title == "Test & Demo");
    assert(page.links.size() == 1);
    assert(page.links[0].url == "https://example.com/docs");
    assert(page.links[0].text == "Docs");
    assert(!page.lines.empty());
}

static void test_ddg_parser() {
    assert(scout::url_encode("c++ search engine") == "c%2B%2B+search+engine");
    assert(scout::url_decode("https%3A%2F%2Fexample.com%2Fa%20b") == "https://example.com/a b");
    assert(scout::unwrap_ddg_url("//duckduckgo.com/l/?uddg=https%3A%2F%2Fcppreference.com%2F&amp;rut=123")
           == "https://cppreference.com/");

    const std::string ddg_html =
        "<div class=\"result\">"
        "<h2><a class=\"result__a\" href=\"//duckduckgo.com/l/?uddg=https%3A%2F%2Fexample.org%2F&amp;rut=1\">"
        "Example <b>Org</b></a></h2>"
        "<a class=\"result__snippet\" href=\"#\">Fast &amp; clean <b>search</b> snippet.</a>"
        "</div>";
    auto res = scout::parse_ddg_html(ddg_html);
    assert(res.size() == 1);
    assert(res[0].title == "Example Org");
    assert(res[0].url == "https://example.org/");
    assert(res[0].snippet == "Fast & clean search snippet.");
}

static void test_rich_html() {
    const std::string rich =
        "<html><body>"
        "<h3>Subheading</h3>"
        "<blockquote>Quoted text</blockquote>"
        "<pre>int main() {\n  return 0;\n}</pre>"
        "<ol><li>First</li><li>Second</li></ol>"
        "<table><tr><th>Name</th><th>Speed</th></tr><tr><td>Igris</td><td>Fast</td></tr></table>"
        "<img src=\"logo.png\" alt=\"Igris Logo\"/>"
        "</body></html>";
    auto page = scout::parse_html(rich, "https://example.com/", 80);
    bool has_sub = false, has_quote = false, has_code = false, has_ol = false, has_table = false, has_img = false;
    for (const auto& l : page.lines) {
        if (l.kind == scout::RenderedLineKind::SubHeading) has_sub = true;
        if (l.kind == scout::RenderedLineKind::Quote) has_quote = true;
        if (l.kind == scout::RenderedLineKind::Code) has_code = true;
        if (l.kind == scout::RenderedLineKind::ListItem && l.text.rfind("1. ", 0) == 0) has_ol = true;
        if (l.kind == scout::RenderedLineKind::TableRow && l.text.find("Igris | Fast") != std::string::npos) has_table = true;
        if (l.kind == scout::RenderedLineKind::Image && l.text == "[img: Igris Logo]") has_img = true;
    }
    assert(has_sub && has_quote && has_code && has_ol && has_table && has_img);

    // HTML5 <video>, <audio>, and <source> extraction
    const std::string media_html =
        "<html><body>"
        "<video src=\"/clip.mp4\"></video>"
        "<audio><source src=\"https://example.com/song.mp3\"></audio>"
        "</body></html>";
    auto mpage = scout::parse_html(media_html, "https://example.com/", 80);
    assert(mpage.links.size() == 2);
    assert(mpage.links[0].url == "https://example.com/clip.mp4");
    assert(mpage.links[1].url == "https://example.com/song.mp3");
}

static void test_youtube_and_spa() {
    const std::string yt_html =
        "<html><head><title>YouTube</title></head><body><script>var ytInitialData = {"
        "\"videoRenderer\":{\"videoId\":\"dQw4w9WgXcQ\","
        "\"title\":{\"runs\":[{\"text\":\"Solo Leveling OST\"}]},"
        "\"ownerText\":{\"runs\":[{\"text\":\"Aniplex\"}]},"
        "\"shortViewCountText\":{\"simpleText\":\"1.2M views\"}}"
        "};</script></body></html>";
    auto yt = scout::parse_html(yt_html, "https://www.youtube.com/results?search_query=solo+leveling", 80);
    assert(yt.links.size() == 1);
    assert(yt.links[0].url == "https://www.youtube.com/watch?v=dQw4w9WgXcQ");
    assert(yt.links[0].text == "Solo Leveling OST");

    const std::string spa_html =
        "<html><head>"
        "<meta property=\"og:title\" content=\"Modern SPA\"/>"
        "<meta name=\"description\" content=\"Client-side rendered web application.\"/>"
        "</head><body><div id=\"root\"></div></body></html>";
    auto spa = scout::parse_html(spa_html, "https://spa.example.com/", 80);
    assert(spa.title == "Modern SPA");
    assert(!spa.lines.empty());
}

static void test_browser_engine() {
    assert(scout::extract_host("https://www.Example.COM:8080/path?q=1") == "www.example.com");
    assert(scout::is_blocked_url("https://pagead2.googlesyndication.com/pagead/js/adsbygoogle.js"));
    assert(scout::is_blocked_url("https://doubleclick.net/pixel"));
    assert(!scout::is_blocked_url("https://en.wikipedia.org/wiki/Solo_Leveling"));

    scout::BrowserEngine eng;
    eng.store_set_cookies("https://example.com/login", {"session=abc123; Path=/; HttpOnly", "theme=dark; Max-Age=3600"});
    const std::string hdr = eng.build_cookie_header("https://sub.example.com/app");
    assert(hdr.find("session=abc123") != std::string::npos);
    assert(hdr.find("theme=dark") != std::string::npos);
    assert(eng.build_cookie_header("https://other.org/").empty());

    assert(scout::BrowserEngine::json_escape("a\"b\\c\nd") == "a\\\"b\\\\c\\nd");
    auto blocked_res = eng.navigate("https://doubleclick.net/track", 80, true, true);
    assert(blocked_res.blocked);
    assert(eng.blocked_count() == 1);
}

static void test_graphics_protocols() {
    assert(igris::graphics::parse_protocol("sixel") == igris::graphics::GraphicsProtocol::Sixel);
    assert(igris::graphics::parse_protocol("kitty") == igris::graphics::GraphicsProtocol::Kitty);
    assert(igris::graphics::parse_protocol("halfblock") == igris::graphics::GraphicsProtocol::HalfBlock);
    assert(igris::graphics::parse_protocol("unknown") == igris::graphics::GraphicsProtocol::Auto);

    const auto detected = igris::graphics::detect_graphics_protocol();
    assert(detected != igris::graphics::GraphicsProtocol::Auto);

    // 4x6 crimson/blue test frame
    std::vector<std::uint8_t> rgb(4 * 6 * 3, 0);
    for (int y = 0; y < 6; ++y) {
        for (int x = 0; x < 4; ++x) {
            const std::size_t idx = static_cast<std::size_t>((y * 4 + x) * 3);
            rgb[idx + 0] = (y < 3) ? 225 : 20;
            rgb[idx + 1] = (y < 3) ? 58  : 80;
            rgb[idx + 2] = (y < 3) ? 72  : 200;
        }
    }
    igris::graphics::FrameBuffer fb{4, 6, rgb.data()};

    const std::string sixel = igris::graphics::encode_sixel_rgb24(fb);
    assert(sixel.rfind("\x1bPq", 0) == 0);
    assert(sixel.size() > 10 && sixel.compare(sixel.size() - 2, 2, "\x1b\\") == 0);

    const std::string kitty = igris::graphics::encode_kitty_rgb24(fb);
    assert(kitty.rfind("\x1b_Ga=T,f=24,s=4,v=6,m=0;", 0) == 0);
    assert(kitty.size() > 20 && kitty.compare(kitty.size() - 2, 2, "\x1b\\") == 0);

    const std::string hb = igris::graphics::encode_halfblock_rgb24(fb);
    assert(hb.find("\x1b[38;2;") != std::string::npos);
    assert(hb.find("\u2580") != std::string::npos);
}

static void test_sqlite_storage() {
    igris::storage::BrowserStore store(":memory:");
    assert(store.is_open());

    assert(store.upsert_bookmark("Example", "https://example.com"));
    assert(store.upsert_bookmark("Example Updated", "https://example.com"));
    auto bms = store.list_bookmarks();
    assert(bms.size() == 1 && bms[0].title == "Example Updated");
    assert(store.remove_bookmark("https://example.com"));
    assert(store.list_bookmarks().empty());

    assert(store.add_history("Search", "solo leveling", false));
    assert(store.add_history("Wiki", "https://en.wikipedia.org/wiki/Solo_Leveling", true));
    auto hist = store.list_history(10);
    assert(hist.size() == 2 && hist[0].is_url && !hist[1].is_url);

    assert(store.upsert_cookie("example.com", "sid", "xyz"));
    auto cookies = store.list_cookies();
    assert(cookies.size() == 1 && cookies[0].value == "xyz");

    assert(store.add_download("downloads/page.txt", "https://example.com", 4096));
    auto dls = store.list_downloads(10);
    assert(dls.size() == 1 && dls[0].bytes == 4096);
}

static void test_dom_css_layout() {
    const std::string html =
        "<!DOCTYPE html><html><head><style>"
        "p { color: #112233; }"
        ".hidden { display: none; }"
        "#hero { color: #e13a48; font-weight: bold; }"
        "</style></head><body>"
        "<h1 id=\"hero\">Igris Engine</h1>"
        "<p class=\"intro\">Real <a href=\"https://example.com\">DOM</a> + CSS + Layout.</p>"
        "<div class=\"hidden\">Should not lay out</div>"
        "</body></html>";

    auto dom = igris::engine::parse_dom(html);
    assert(dom != nullptr);
    auto hero = dom->query_id("hero");
    assert(hero != nullptr && hero->inner_text() == "Igris Engine");
    assert(dom->query_class("intro").size() == 1);
    assert(dom->query_tag("a").size() == 1);

    const std::string css_text = igris::engine::collect_stylesheets(*dom);
    auto sheet = igris::engine::parse_css(css_text);
    assert(sheet.rules.size() == 3);

    auto hero_style = igris::engine::compute_style(*hero, sheet);
    assert(hero_style.color.set && hero_style.color.r == 0xe1 && hero_style.bold);

    auto hidden_nodes = dom->query_class("hidden");
    assert(hidden_nodes.size() == 1);
    assert(igris::engine::compute_style(*hidden_nodes[0], sheet).display == igris::engine::Display::None);

    auto layout = igris::engine::compute_layout(*dom, sheet, 60);
    assert(layout.total_height > 0);
    assert(!layout.boxes.empty());
    bool found_hidden = false;
    bool found_link = false;
    for (const auto& b : layout.boxes) {
        if (b.text.find("Should not lay out") != std::string::npos) found_hidden = true;
        if (b.href == "https://example.com") found_link = true;
    }
    assert(!found_hidden && found_link);

    auto dl = igris::engine::build_display_list(layout);
    assert(!dl.items.empty());
    assert(dl.links.size() == 1 && dl.links[0] == "https://example.com");
}

int main() {
    test_tokenizer();
    test_bm25_and_modes();
    test_phrase_and_prefix();
    test_persistence();
    test_url_and_html();
    test_rich_html();
    test_youtube_and_spa();
    assert(scout::looks_like_image_url("https://example.com/photo.png?size=large"));
    assert(scout::looks_like_image_url("https://example.com/pic.JPG"));
    assert(!scout::looks_like_image_url("https://example.com/index.html"));
    assert(scout::is_image_content_type("image/jpeg; charset=binary"));
    assert(scout::looks_like_video_url("https://www.youtube.com/watch?v=dQw4w9WgXcQ"));
    assert(scout::looks_like_video_url("https://example.com/clip.mp4"));
    assert(!scout::looks_like_video_url("https://example.com/article"));

    test_graphics_protocols();
    test_sqlite_storage();
    test_dom_css_layout();
    test_browser_engine();
    test_ddg_parser();
    std::cout << "scout: all tests passed!\n";
    return 0;
}
