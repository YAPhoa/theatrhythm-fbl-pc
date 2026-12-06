// The setup's TFFScores token (setup/setup.cpp): what a typed or pasted token becomes, and its file
// in the save folder, written whole through a temporary file (owner-only on Linux) or removed; and the
// browser login (setup/login.cpp), with this test as the browser.
#undef NDEBUG // the checks are asserts; release builds define NDEBUG
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include "../setup/setup.h"

#include <atomic>
#include <thread>

#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;

static std::string contents(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

static bool rejected(std::string_view typed) {
    try {
        setup::clean_token(typed);
        return false;
    } catch (const setup::Error&) {
        return true;
    }
}

// The browser's side: one request to 127.0.0.1:port, and the status line of the answer.
static std::string browse(int port, const std::string& request) {
#ifdef _WIN32
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#else
    int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(static_cast<unsigned short>(port));
    std::string reply;
    if (connect(s, reinterpret_cast<const sockaddr*>(&a), sizeof a) == 0) {
        send(s, request.data(), static_cast<int>(request.size()), 0);
        char buffer[4096];
        for (int n; (n = static_cast<int>(recv(s, buffer, sizeof buffer, 0))) > 0;)
            reply.append(buffer, static_cast<size_t>(n));
    }
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
    return reply.substr(0, reply.find("\r\n"));
}

static void test_app_window_browser() {
    assert(setup::app_window_browser("msedge.exe") == "edge");
    assert(setup::app_window_browser("MSEDGE.EXE") == "edge");
    assert(setup::app_window_browser("microsoft-edge.desktop") == "edge");
    assert(setup::app_window_browser("chrome.exe") == "chrome");
    assert(setup::app_window_browser("google-chrome.desktop") == "chrome");
    assert(setup::app_window_browser("chromium_chromium.desktop") == "chromium");
    assert(setup::app_window_browser("chromium-browser.desktop") == "chromium");
    assert(setup::app_window_browser("brave.exe") == "brave");
    assert(setup::app_window_browser("brave-browser.desktop") == "brave");
    assert(setup::app_window_browser("vivaldi.exe") == "vivaldi");
    assert(setup::app_window_browser("firefox.exe").empty());
    assert(setup::app_window_browser("firefox_firefox.desktop").empty());
    assert(setup::app_window_browser("org.gnome.Epiphany.desktop").empty());
    assert(setup::app_window_browser("").empty());
}

static void test_login() {
    const std::string_view st = "0123abcd";
    auto login = setup::parse_login_callback(
        "GET /callback?token=AbC-12_x%2Ey&username=ann%20ace&user_id=7&state=0123abcd HTTP/1.1\r\nHost: x\r\n\r\n", st);
    assert(login && login->token == "AbC-12_x.y" && login->username == "ann ace");
    assert(!setup::parse_login_callback("GET /callback?token=abc&state=other HTTP/1.1\r\n", st));
    assert(!setup::parse_login_callback("GET /callback?token=abc&state= HTTP/1.1\r\n", st));
    assert(!setup::parse_login_callback("GET /callback?token=abc HTTP/1.1\r\n", st));
    assert(!setup::parse_login_callback("GET /callback?username=a&state=0123abcd HTTP/1.1\r\n", st));
    assert(!setup::parse_login_callback("GET /callback?token=&state=0123abcd HTTP/1.1\r\n", st));
    assert(!setup::parse_login_callback("GET /callback?token=a%20b&state=0123abcd HTTP/1.1\r\n", st));
    assert(!setup::parse_login_callback("GET /other?token=abc&state=0123abcd HTTP/1.1\r\n", st));
    assert(!setup::parse_login_callback("POST /callback?token=abc&state=0123abcd HTTP/1.1\r\n", st));
    assert(!setup::parse_login_callback("GET /callback?token=abc&state=0123abcd HTTP/1.1\r\n", ""));

    // A whole login with this test as the browser: what is not this login's answer is turned away.
    const int port = 47000 + static_cast<int>(std::chrono::steady_clock::now().time_since_epoch().count() % 900);
    std::atomic<bool> cancel{false};
    std::string url, statuses[5];
    std::thread browser;
    auto open = [&](const std::string& u) {
        url = u;
        browser = std::thread([&, u] {
            const std::string state = u.substr(u.find("&state=") + 7);
            statuses[0] = browse(port, "GET /favicon.ico HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
            statuses[1] = browse(port, "GET /callback?token=forged&state=" + std::string(32, 'f') + " HTTP/1.1\r\n\r\n");
            const std::string callback = "GET /callback?token=the-game-token&username=ann&user_id=7&state=" + state +
                                         " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
            statuses[2] = browse(port, callback);
            // After the login the port still answers for a moment: the icon, and the page asked again.
            statuses[3] = browse(port, "GET /favicon.ico HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
            statuses[4] = browse(port, callback);
        });
    };
    auto got = setup::browser_login(open, cancel, port, 20, "https://example.invalid");
    browser.join();
    assert(url.rfind("https://example.invalid/auth/game-authorize?port=" + std::to_string(port) + "&state=", 0) == 0);
    assert(url.size() == url.find("&state=") + 7 + 32); // 16 random bytes in hex
    assert(statuses[0] == "HTTP/1.1 400 Bad Request" && statuses[1] == "HTTP/1.1 400 Bad Request");
    assert(statuses[2] == "HTTP/1.1 200 OK");
    assert(statuses[3] == "HTTP/1.1 400 Bad Request" && statuses[4] == "HTTP/1.1 200 OK");
    assert(got && got->token == "the-game-token" && got->username == "ann");

    // Cancelled, and nobody answering in time: no login, and the port is free again.
    std::thread stop([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        cancel = true;
    });
    const auto t0 = std::chrono::steady_clock::now();
    assert(!setup::browser_login([](const std::string&) {}, cancel, port, 20, "https://example.invalid"));
    stop.join();
    assert(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(3));
    cancel = false;
    assert(!setup::browser_login([](const std::string&) {}, cancel, port, 1, "https://example.invalid"));
    // A second login on a port that is taken says so.
    std::atomic<bool> first_cancel{false};
    bool refused = false;
    std::thread first([&] { setup::browser_login([](const std::string&) {}, first_cancel, port, 5, "https://example.invalid"); });
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    try {
        setup::browser_login([](const std::string&) {}, cancel, port, 1, "https://example.invalid");
    } catch (const setup::Error&) {
        refused = true;
    }
    first_cancel = true;
    first.join();
    assert(refused);
}

int main() {
    assert(setup::clean_token("") == "");
    assert(setup::clean_token("  \r\n") == "");
    assert(setup::clean_token(" \"abc-123_XYZ.|=\"\r\n") == "abc-123_XYZ.|=");
    assert(setup::clean_token("'quoted'") == "quoted");
    assert(rejected("two words"));
    assert(rejected("tab\tinside"));
    assert(rejected("caf\xc3\xa9"));
    assert(rejected(std::string(257, 'a')));
    assert(setup::clean_token(std::string(256, 'a')).size() == 256);

    const fs::path save = fs::temp_directory_path() /
                          ("setup-token-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(save);
    const fs::path file = save / setup::kTokenFile;
    assert(setup::read_token(save) == "");
    setup::write_token(save, ""); // nothing to remove: no error
    setup::write_token(save, "first-token");
    assert(contents(file) == "first-token\n");
    assert(setup::read_token(save) == "first-token");
    assert(setup::read_login_name(save) == "");
    setup::write_token(save, "second-token", "ann ace");
    assert(contents(file) == "second-token\nann ace\n");
    assert(setup::read_token(save) == "second-token" && setup::read_login_name(save) == "ann ace");
    setup::write_token(save, "second-token", "\tbad\nname\x7f ");
    assert(setup::read_login_name(save) == "badname");
    setup::write_token(save, "second-token", std::string(62, 'x') + "\xC3\xA9\xC3\xA9");
    assert(setup::read_login_name(save) == std::string(62, 'x') + "\xC3\xA9"); // 64 bytes, whole characters
    setup::write_token(save, "second-token");
    assert(contents(file) == "second-token\n");
    assert(!fs::exists(save / "tffscores_token.txt.tmp"));
#ifndef _WIN32
    const fs::perms others = fs::perms::group_all | fs::perms::others_all;
    assert((fs::status(file).permissions() & others) == fs::perms::none);
#endif
    {
        std::ofstream f(file, std::ios::binary | std::ios::trunc);
        f << "\xEF\xBB\xBF  edited-by-hand \r\n";
    }
    assert(setup::read_token(save) == "edited-by-hand" && setup::read_login_name(save) == "");
    {
        std::ofstream f(file, std::ios::binary | std::ios::trunc);
        f << "\r\n tok \r\n\r\n ann \r\n";
    }
    assert(setup::read_token(save) == "tok" && setup::read_login_name(save) == "ann");
    setup::write_token(save, "");
    assert(!fs::exists(file));
    fs::remove_all(save);
    test_login();
    test_app_window_browser();
    std::fputs("setup token: ok\n", stderr);
    return 0;
}
