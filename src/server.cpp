// PIP Tag Dynamic Data Monitor — local HTTP server, C++17 / POSIX sockets.
// Reads posted sensor data and serves the dashboard. No third-party dependencies.
#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstring>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <netinet/in.h>
#include <set>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace {

struct Reading {
    std::string tag;
    double rssi = 0;
    double light = 0;
    double temperature = 0;
    double humidity = 0;
    long long source_ts = 0;
    long long received_ms = 0;
    bool demo = false;
};

std::deque<Reading> history;
constexpr size_t MAX_HISTORY = 6000;
constexpr size_t MAX_REQUEST = 16384;
long long total_packets = 0;
long long rejected_packets = 0;
volatile std::sig_atomic_t running = 1;

long long current_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

void on_signal(int) { running = 0; }

std::string trim(const std::string& value) {
    const auto begin = value.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return "";
    const auto end = value.find_last_not_of(" \t\r\n");
    return value.substr(begin, end - begin + 1);
}

bool parse_int(const std::string& text, long long& out) {
    try {
        size_t pos = 0;
        out = std::stoll(text, &pos);
        return pos == text.size();
    } catch (...) { return false; }
}

bool parse_number(const std::string& text, double& out) {
    try {
        size_t pos = 0;
        out = std::stod(text, &pos);
        return pos == text.size() && std::isfinite(out);
    } catch (...) { return false; }
}

std::map<std::string, std::string> parse_pairs(const std::string& body) {
    std::map<std::string, std::string> fields;
    std::istringstream items(body);
    std::string pair;
    while (std::getline(items, pair, '&')) {
        auto sep = pair.find('=');
        if (sep != std::string::npos) {
            fields[pair.substr(0, sep)] = pair.substr(sep + 1);
        }
    }
    return fields;
}

bool parse_reading(const std::string& body, Reading& r) {
    auto f = parse_pairs(body);
    for (const auto& key : {"tag", "rssi", "light", "temperature", "humidity"}) {
        if (f.find(key) == f.end()) return false;
    }
    r.tag = f["tag"];
    if (r.tag.empty() || r.tag.size() > 20 ||
        !std::all_of(r.tag.begin(), r.tag.end(), [](char c) { return c >= '0' && c <= '9'; })) {
        return false;
    }
    if (!parse_number(f["rssi"], r.rssi) || r.rssi < -200 || r.rssi > 100 ||
        !parse_number(f["light"], r.light) || std::abs(r.light) > 10000000 ||
        !parse_number(f["temperature"], r.temperature) || std::abs(r.temperature) > 10000 ||
        !parse_number(f["humidity"], r.humidity) || std::abs(r.humidity) > 10000000) {
        return false;
    }
    if (f.count("source_ts") && (!parse_int(f["source_ts"], r.source_ts) || r.source_ts < 0)) return false;
    r.demo = f.count("demo") && f["demo"] == "1";
    r.received_ms = current_ms();
    return true;
}

std::string reading_json(const Reading& r) {
    std::ostringstream o;
    o << std::setprecision(10) << "{\"tag\":\"" << r.tag
      << "\",\"rssi\":" << r.rssi
      << ",\"light\":" << r.light
      << ",\"temperature\":" << r.temperature
      << ",\"humidity\":" << r.humidity
      << ",\"source_ts\":" << r.source_ts
      << ",\"received_ms\":" << r.received_ms
      << ",\"demo\":" << (r.demo ? "true" : "false") << "}";
    return o.str();
}

std::string read_file(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return "";
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

bool send_all(int fd, const std::string& data) {
    size_t offset = 0;
    while (offset < data.size()) {
        auto sent = send(fd, data.data() + offset, data.size() - offset, MSG_NOSIGNAL);
        if (sent <= 0) return false;
        offset += static_cast<size_t>(sent);
    }
    return true;
}

void respond(int fd, int status, const std::string& body, const std::string& type = "application/json; charset=utf-8") {
    const char* title = status == 200 ? "OK" : status == 201 ? "Created" :
                        status == 400 ? "Bad Request" : status == 404 ? "Not Found" :
                        status == 405 ? "Method Not Allowed" : "Internal Server Error";
    std::ostringstream head;
    head << "HTTP/1.1 " << status << ' ' << title << "\r\n"
         << "Content-Type: " << type << "\r\n"
         << "Content-Length: " << body.size() << "\r\n"
         << "Cache-Control: no-store\r\n"
         << "X-Content-Type-Options: nosniff\r\n"
         << "Connection: close\r\n\r\n";
    send_all(fd, head.str());
    send_all(fd, body);
}

// Reads one bounded HTTP/1.1 request, including Content-Length request bodies.
bool receive_request(int fd, std::string& method, std::string& path, std::string& body) {
    std::string data;
    char buffer[2048];
    size_t header_end = std::string::npos;
    while (data.size() < MAX_REQUEST) {
        const auto n = recv(fd, buffer, sizeof(buffer), 0);
        if (n <= 0) return false;
        data.append(buffer, static_cast<size_t>(n));
        header_end = data.find("\r\n\r\n");
        if (header_end != std::string::npos) break;
    }
    if (header_end == std::string::npos) return false;

    std::istringstream headers(data.substr(0, header_end));
    std::string first;
    if (!std::getline(headers, first)) return false;
    std::istringstream request_line(trim(first));
    std::string version;
    if (!(request_line >> method >> path >> version) || version.rfind("HTTP/", 0) != 0) return false;
    if (method != "GET" && method != "POST") return false;

    size_t content_length = 0;
    std::string line;
    while (std::getline(headers, line)) {
        auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = trim(line.substr(0, colon));
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return std::tolower(c); });
        if (key == "content-length") {
            long long parsed = 0;
            if (!parse_int(trim(line.substr(colon + 1)), parsed) || parsed < 0 || parsed > static_cast<long long>(MAX_REQUEST)) return false;
            content_length = static_cast<size_t>(parsed);
        }
        if (key == "transfer-encoding") return false; // Chunked request bodies are not supported.
    }
    if (header_end + 4 + content_length > MAX_REQUEST) return false;
    const size_t body_start = header_end + 4;
    while (data.size() - body_start < content_length) {
        const auto n = recv(fd, buffer, sizeof(buffer), 0);
        if (n <= 0) return false;
        data.append(buffer, static_cast<size_t>(n));
    }
    body = data.substr(body_start, content_length);
    return true;
}

void handle_client(int fd) {
    std::string method, path, body;
    if (!receive_request(fd, method, path, body)) {
        respond(fd, 400, "{\"error\":\"Malformed HTTP request\"}");
        return;
    }
    const auto question = path.find('?');
    const std::string route = path.substr(0, question);
    const auto query = question == std::string::npos ? std::map<std::string, std::string>{} : parse_pairs(path.substr(question + 1));

    if (route == "/api/readings" && method == "POST") {
        Reading r;
        if (!parse_reading(body, r)) {
            respond(fd, 400, "{\"error\":\"Expected tag, rssi, light, temperature and humidity\"}");
            return;
        }
        history.push_back(r);
        if (history.size() > MAX_HISTORY) history.pop_front();
        ++total_packets;
        respond(fd, 201, "{\"accepted\":true}");
        return;
    }
    if (route == "/api/rejections" && method == "POST") {
        if (body != "reason=bad_crc") {
            respond(fd, 400, "{\"error\":\"Expected reason=bad_crc\"}");
            return;
        }
        ++rejected_packets;
        respond(fd, 201, "{\"recorded\":true}");
        return;
    }
    if (route == "/api/readings" && method == "GET") {
        const std::string chosen = query.count("tag") ? query.at("tag") : "";
        std::ostringstream json;
        json << "{\"readings\":[";
        bool first = true;
        for (const auto& r : history) {
            if (!chosen.empty() && r.tag != chosen) continue;
            if (!first) json << ',';
            json << reading_json(r);
            first = false;
        }
        json << "],\"total_packets\":" << total_packets
             << ",\"rejected_packets\":" << rejected_packets << "}";
        respond(fd, 200, json.str());
        return;
    }
    if (route == "/api/tags" && method == "GET") {
        std::set<std::string> tags;
        for (const auto& r : history) tags.insert(r.tag);
        std::ostringstream json;
        json << "{\"tags\":[";
        bool first = true;
        for (const auto& tag : tags) {
            if (!first) json << ',';
            json << '"' << tag << '"';
            first = false;
        }
        json << "]}";
        respond(fd, 200, json.str());
        return;
    }
    if (route == "/api/status" && method == "GET") {
        const long long last = history.empty() ? 0 : history.back().received_ms;
        respond(fd, 200, "{\"total_packets\":" + std::to_string(total_packets) +
                         ",\"rejected_packets\":" + std::to_string(rejected_packets) +
                         ",\"last_received_ms\":" + std::to_string(last) + "}");
        return;
    }
    if (method == "GET") {
        std::string filename, mime;
        if (route == "/" || route == "/index.html") {
            filename = "web/index.html"; mime = "text/html; charset=utf-8";
        } else if (route == "/app.js") {
            filename = "web/app.js"; mime = "text/javascript; charset=utf-8";
        } else if (route == "/styles.css") {
            filename = "web/styles.css"; mime = "text/css; charset=utf-8";
        } else {
            respond(fd, 404, "{\"error\":\"Not found\"}");
            return;
        }
        std::string content = read_file(filename);
        if (content.empty()) {
            respond(fd, 404, "{\"error\":\"File missing: run server in project directory\"}");
        } else {
            respond(fd, 200, content, mime);
        }
        return;
    }
    respond(fd, 405, "{\"error\":\"Method not allowed\"}");
}

} // namespace

int main(int argc, char** argv) {
    int port = 8080;
    std::string bind_address = "127.0.0.1";
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--port" && i + 1 < argc) {
            long long parsed = 0;
            if (!parse_int(argv[++i], parsed) || parsed < 1 || parsed > 65535) {
                std::cerr << "Invalid port\n"; return 1;
            }
            port = static_cast<int>(parsed);
        } else if (a == "--bind" && i + 1 < argc) {
            bind_address = argv[++i];
        } else {
            std::cerr << "Usage: ./pip_server [--port 8080] [--bind 127.0.0.1]\n";
            return 1;
        }
    }

    // Explicitly disable SA_RESTART so Ctrl+C / SIGTERM interrupts accept().
    struct sigaction stop_action{};
    stop_action.sa_handler = on_signal;
    sigemptyset(&stop_action.sa_mask);
    stop_action.sa_flags = 0;
    sigaction(SIGINT, &stop_action, nullptr);
    sigaction(SIGTERM, &stop_action, nullptr);
    std::signal(SIGPIPE, SIG_IGN);
    const int listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener < 0) { perror("socket"); return 1; }
    int yes = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<uint16_t>(port));
    if (inet_pton(AF_INET, bind_address.c_str(), &address.sin_addr) != 1) {
        std::cerr << "Invalid IPv4 bind address\n"; close(listener); return 1;
    }
    if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0 ||
        listen(listener, 16) < 0) {
        perror("bind/listen"); close(listener); return 1;
    }
    std::cout << "PIP Monitor server listening on http://" << bind_address << ':' << port << "\n"
              << "Run this from the pip-monitor project directory. Press Ctrl+C to stop.\n";
    if (bind_address != "127.0.0.1") {
        std::cout << "WARNING: The unauthenticated API is accessible on the bound network.\n";
    }
    while (running) {
        const int client = accept(listener, nullptr, nullptr);
        if (client < 0) {
            if (errno == EINTR) continue;
            perror("accept"); break;
        }
        timeval timeout{3, 0};
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
        handle_client(client);
        close(client);
    }
    close(listener);
    return 0;
}
