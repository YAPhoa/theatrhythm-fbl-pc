// SPDX-License-Identifier: GPL-2.0-or-later
// TFFScores' browser login for the setup, the way limen123's fork logs the game in: the browser opens
// tffscores.com's /auth/game-authorize?port=N&state=S, where the player is logged in, and the site
// sends the browser on to http://127.0.0.1:N/callback?token=..&username=..&user_id=..&state=S. The
// setup listens on 127.0.0.1 only, only while it waits, and takes the answer only when its state is
// the random one it sent. The token is the setup's login, which Install writes to
// tffscores_token.txt; it is never logged or shown. The page opens in a small app window when the
// default browser is Chromium-based (open_app_window), else in a tab.
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <shellapi.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "setup.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

namespace setup {
namespace {

#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket kNoSocket = INVALID_SOCKET;
void close_socket(Socket s) { closesocket(s); }
#else
using Socket = int;
constexpr Socket kNoSocket = -1;
void close_socket(Socket s) { close(s); }
#endif

constexpr auto kAfterLogin = std::chrono::seconds(3);

std::string random_state() {
    std::random_device random;
    std::string state;
    for (int i = 0; i < 16; ++i) {
        char hex[3];
        std::snprintf(hex, sizeof hex, "%02x", static_cast<unsigned>(random() & 0xff));
        state += hex;
    }
    return state;
}

int hex_digit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

std::string url_decode(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        int hi, lo;
        if (s[i] == '%' && i + 2 < s.size() && (hi = hex_digit(s[i + 1])) >= 0 && (lo = hex_digit(s[i + 2])) >= 0) {
            out += static_cast<char>(hi * 16 + lo);
            i += 2;
        } else {
            out += s[i] == '+' ? ' ' : s[i];
        }
    }
    return out;
}

// The page the browser shows after the redirect.
void answer(Socket client, bool ok) {
    const std::string page =
        std::string("<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Theatrhythm Final Bar Line</title></head>"
                    "<body style=\"font-family:sans-serif;text-align:center;padding:48px\"><h2>") +
        (ok ? "Logged in to TFFScores" : "This login was not started by the setup") + "</h2><p>" +
        (ok ? "You can close this window and go back to the setup." : "Use the setup's Log in button again.") +
        "</p>" + (ok ? "<script>setTimeout(function () { window.close(); }, 1500);</script>" : "") +
        "</body></html>";
    const std::string response = std::string(ok ? "HTTP/1.1 200 OK" : "HTTP/1.1 400 Bad Request") +
                                 "\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\n"
                                 "Content-Length: " + std::to_string(page.size()) + "\r\nConnection: close\r\n\r\n" + page;
    send(client, response.data(), static_cast<int>(response.size()), 0);
}

// Closes a client after its answer: the end of the answer first, then what the browser still sends, so
// it reads the whole page (closing with unread bytes would reset the connection).
void finish(Socket client) {
#ifdef _WIN32
    shutdown(client, SD_SEND);
#else
    shutdown(client, SHUT_WR);
#endif
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    char buffer[512];
    while (std::chrono::steady_clock::now() < until) {
        fd_set read;
        FD_ZERO(&read);
        FD_SET(client, &read);
        timeval wait{0, 100000};
        if (select(static_cast<int>(client) + 1, &read, nullptr, nullptr, &wait) > 0 &&
            recv(client, buffer, sizeof buffer, 0) <= 0)
            break;
    }
    close_socket(client);
}

// The request head from a client of the listener, at most 8 KiB, waiting at most 5 s.
std::string read_head(Socket client) {
    std::string head;
    char buffer[2048];
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (head.size() < 8192 && head.find("\r\n\r\n") == std::string::npos && std::chrono::steady_clock::now() < until) {
        fd_set read;
        FD_ZERO(&read);
        FD_SET(client, &read);
        timeval wait{0, 200000};
        if (select(static_cast<int>(client) + 1, &read, nullptr, nullptr, &wait) <= 0)
            continue;
        const int n = static_cast<int>(recv(client, buffer, sizeof buffer, 0));
        if (n <= 0)
            break;
        head.append(buffer, static_cast<size_t>(n));
    }
    return head;
}

} // namespace

std::optional<Login> parse_login_callback(std::string_view request, std::string_view state) {
    constexpr std::string_view prefix = "GET /callback?";
    if (state.empty() || request.substr(0, prefix.size()) != prefix)
        return std::nullopt;
    std::string_view query = request.substr(prefix.size());
    query = query.substr(0, query.find_first_of(" \r\n"));
    Login login;
    std::string got_state;
    bool has_token = false;
    while (!query.empty()) {
        const size_t amp = query.find('&');
        const std::string_view pair = query.substr(0, amp);
        query = amp == std::string_view::npos ? std::string_view() : query.substr(amp + 1);
        const size_t eq = pair.find('=');
        const std::string_view key = pair.substr(0, eq);
        const std::string value = eq == std::string_view::npos ? std::string() : url_decode(pair.substr(eq + 1));
        if (key == "token") {
            login.token = value;
            has_token = true;
        } else if (key == "username") {
            login.username = value;
        } else if (key == "state") {
            got_state = value;
        }
    }
    if (got_state != state || !has_token)
        return std::nullopt;
    try {
        login.token = clean_token(login.token);
    } catch (const Error&) {
        return std::nullopt;
    }
    if (login.token.empty())
        return std::nullopt;
    return login;
}

std::optional<Login> browser_login(const std::function<void(const std::string&)>& open, const std::atomic<bool>& cancel,
                                   int port, int seconds, const std::string& server) {
#ifdef _WIN32
    static const bool started = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    if (!started)
        throw Error{L"Cannot log in: the network is not available."};
#endif
    Socket listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == kNoSocket)
        throw Error{L"Cannot log in: the network is not available."};
    int on = 1;
#ifdef _WIN32
    setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&on), sizeof on);
#else
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(static_cast<unsigned short>(port));
    if (bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0 || listen(listener, 4) != 0) {
        close_socket(listener);
        throw Error{L"Cannot log in: port " + std::to_wstring(port) +
                    L" on this PC is in use (another setup or game logging in?). Close it and try again."};
    }
    const std::string state = random_state();
    try {
        open(server + "/auth/game-authorize?port=" + std::to_string(port) + "&state=" + state);
    } catch (...) {
        close_socket(listener);
        throw;
    }
    std::optional<Login> login;
    auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    // Once the login is in, the port still answers for kAfterLogin: the browser asks again right away
    // (its icon, and sometimes the page itself), which would otherwise show "refused" over the page.
    while ((login || !cancel.load()) && std::chrono::steady_clock::now() < until) {
        fd_set read;
        FD_ZERO(&read);
        FD_SET(listener, &read);
        timeval wait{0, 250000};
        if (select(static_cast<int>(listener) + 1, &read, nullptr, nullptr, &wait) <= 0)
            continue;
        Socket client = accept(listener, nullptr, nullptr);
        if (client == kNoSocket)
            continue;
        const std::string head = read_head(client);
        const std::optional<Login> got = parse_login_callback(head, state);
        if (got && !login) {
            login = got;
            until = std::min(until, std::chrono::steady_clock::now() + kAfterLogin);
        }
        // Anything else (a favicon, a stale tab, a page that is not this login's) is turned away.
        answer(client, got.has_value());
        finish(client);
    }
    close_socket(listener);
    return login;
}

std::string app_window_browser(std::string_view name) {
    std::string n(name);
    std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (n.find("msedge") != std::string::npos || n.find("microsoft-edge") != std::string::npos)
        return "edge";
    for (const char* browser : {"brave", "vivaldi", "chromium", "chrome"})
        if (n.find(browser) != std::string::npos)
            return browser;
    return "";
}

namespace {
// The app window: a phone-sized window, enough for the site's login and its Authorize page.
constexpr const char* kAppWindowSize = "--window-size=520,720";
} // namespace

#ifdef _WIN32
// The browser https links open with (Settings > Default apps): its ProgId's open command's exe.
static std::wstring default_browser_exe() {
    auto get = [](HKEY root, const std::wstring& key, const wchar_t* value) {
        wchar_t buffer[2048];
        DWORD size = sizeof buffer;
        if (RegGetValueW(root, key.c_str(), value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, buffer, &size) != ERROR_SUCCESS)
            return std::wstring();
        return std::wstring(buffer);
    };
    const std::wstring choice = L"Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\https\\";
    std::wstring prog = get(HKEY_CURRENT_USER, choice + L"UserChoiceLatest", L"ProgId");
    if (prog.empty())
        prog = get(HKEY_CURRENT_USER, choice + L"UserChoice", L"ProgId");
    if (prog.empty())
        return L"";
    const std::wstring command = get(HKEY_CLASSES_ROOT, prog + L"\\shell\\open\\command", nullptr);
    int argc = 0;
    wchar_t** argv = command.empty() ? nullptr : CommandLineToArgvW(command.c_str(), &argc);
    std::wstring exe = argv && argc > 0 ? argv[0] : L"";
    LocalFree(argv);
    return exe;
}

bool open_app_window(const std::string& url) {
    const std::wstring exe = default_browser_exe();
    if (exe.empty() || app_window_browser(narrow(std::filesystem::path(exe).filename().wstring())).empty())
        return false;
    const std::wstring args = L"--app=\"" + widen(url) + L"\" " + widen(kAppWindowSize);
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", exe.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL)) > 32;
}
#else
// The default browser's .desktop file (xdg-settings), and the commands its family goes by.
static std::string default_browser_desktop() {
    FILE* pipe = popen("xdg-settings get default-web-browser 2>/dev/null", "r");
    if (!pipe)
        return "";
    char buffer[256] = {};
    const bool got = std::fgets(buffer, sizeof buffer, pipe) != nullptr;
    pclose(pipe);
    std::string name = got ? buffer : "";
    while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back())))
        name.pop_back();
    return name;
}

static std::string find_in_path(const std::string& command) {
    const char* path = std::getenv("PATH");
    std::string dirs = path ? path : "/usr/local/bin:/usr/bin:/bin";
    for (size_t start = 0; start <= dirs.size();) {
        size_t end = dirs.find(':', start);
        if (end == std::string::npos)
            end = dirs.size();
        const std::string file = dirs.substr(start, end - start) + "/" + command;
        if (end > start && access(file.c_str(), X_OK) == 0)
            return file;
        start = end + 1;
    }
    return "";
}

bool open_app_window(const std::string& url) {
    const std::string browser = app_window_browser(default_browser_desktop());
    std::vector<std::string> commands;
    if (browser == "edge")
        commands = {"microsoft-edge-stable", "microsoft-edge"};
    else if (browser == "chrome")
        commands = {"google-chrome-stable", "google-chrome"};
    else if (browser == "chromium")
        commands = {"chromium", "chromium-browser"};
    else if (browser == "brave")
        commands = {"brave-browser", "brave"};
    else if (browser == "vivaldi")
        commands = {"vivaldi-stable", "vivaldi"};
    std::string exe;
    for (const std::string& command : commands)
        if (exe.empty())
            exe = find_in_path(command);
    if (exe.empty())
        return false;
    const std::string app = "--app=" + url;
    // Detached: the child starts the browser and leaves at once, so nothing waits on the browser.
    const pid_t child = fork();
    if (child < 0)
        return false;
    if (child == 0) {
        setsid();
        if (fork() == 0) {
            execl(exe.c_str(), exe.c_str(), app.c_str(), kAppWindowSize, static_cast<char*>(nullptr));
            _exit(127);
        }
        _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
#endif

} // namespace setup
