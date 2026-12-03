// PIP Tag receiver bridge — reads professor's pip_sense.v2 text output on stdin
// and POSTs parsed readings to the local C++ HTTP server.
#include <arpa/inet.h>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <netinet/in.h>
#include <regex>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace {

struct Reading {
    std::string tag;
    double rssi = 0;
    double light = 0;
    double temperature = 0;
    double humidity = 0;
    long long timestamp = 0;
};

// Example line from lecture slide 11:
// TS:1531162525897 Drop:0 RX:656 TX:03378 RSSI:-34.50 CRC Data: ... | light: 50 temp: 36.30 humidity: 785
bool find_field(const std::string& line, const std::string& key, std::string& value) {
    // Match named fields rather than positional columns; CRC data varies.
    const std::regex pattern("(?:^|[^A-Za-z])" + key +
        R"(\s*:\s*([-+]?(?:[0-9]+\.?[0-9]*|\.[0-9]+)))", std::regex::icase);
    std::smatch match;
    if (!std::regex_search(line, match, pattern)) return false;
    value = match[1].str();
    return true;
}

bool parse_line(const std::string& line, Reading& r) {
    std::string ts, tag, rssi, light, temp, humidity;
    if (!find_field(line, "TS", ts) || !find_field(line, "TX", tag) ||
        !find_field(line, "RSSI", rssi) || !find_field(line, "light", light) ||
        !find_field(line, "temp", temp) || !find_field(line, "humidity", humidity)) return false;
    // IDs and timestamps are decimal integers; preserving tag's leading zeroes is important.
    if (tag.find('.') != std::string::npos || ts.find('.') != std::string::npos) return false;
    try {
        r.tag = tag;
        r.timestamp = std::stoll(ts);
        r.rssi = std::stod(rssi);
        r.light = std::stod(light);
        r.temperature = std::stod(temp);
        r.humidity = std::stod(humidity);
        return std::isfinite(r.rssi) && std::isfinite(r.light) &&
               std::isfinite(r.temperature) && std::isfinite(r.humidity);
    } catch (...) { return false; }
}

bool has_bad_crc(const std::string& line) {
    static const std::regex marker(R"(^\s*TS:.*\bBAD CRC\s+Data:)", std::regex::icase);
    return std::regex_search(line, marker);
}

bool write_all(int fd, const std::string& data) {
    size_t offset = 0;
    while (offset < data.size()) {
        const auto sent = send(fd, data.data() + offset, data.size() - offset, MSG_NOSIGNAL);
        if (sent <= 0) return false;
        offset += static_cast<size_t>(sent);
    }
    return true;
}

bool post_form(const char* path, const std::string& body, int port) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<uint16_t>(port));
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    timeval timeout{3, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        close(fd); return false;
    }
    std::ostringstream request;
    request << "POST " << path << " HTTP/1.1\r\nHost: localhost\r\n"
            << "Content-Type: application/x-www-form-urlencoded\r\n"
            << "Content-Length: " << body.size() << "\r\nConnection: close\r\n\r\n"
            << body;
    std::string reply;
    if (write_all(fd, request.str())) {
        char buffer[64];
        while (reply.size() < sizeof(buffer) && reply.find('\n') == std::string::npos) {
            const auto n = recv(fd, buffer, sizeof(buffer) - reply.size(), 0);
            if (n <= 0) break;
            reply.append(buffer, static_cast<size_t>(n));
        }
    }
    close(fd);
    const auto line_end = reply.find('\n');
    if (line_end == std::string::npos) return false;
    std::istringstream status_line(reply.substr(0, line_end));
    std::string version;
    int status = 0;
    return (status_line >> version >> status) && version.rfind("HTTP/", 0) == 0 && status == 201;
}

bool post_reading(const Reading& r, int port, bool demo) {
    std::ostringstream fields;
    fields << std::setprecision(10) << "tag=" << r.tag << "&rssi=" << r.rssi
           << "&light=" << r.light << "&temperature=" << r.temperature
           << "&humidity=" << r.humidity << "&source_ts=" << r.timestamp
           << "&demo=" << (demo ? 1 : 0);
    return post_form("/api/readings", fields.str(), port);
}

long long now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

void usage() {
    std::cerr << "Usage: ./pip_collector [--port 8080] [--tag 03378] [--demo]\n"
                 "  Normal mode: read pip_sense.v2 output from stdin.\n"
                 "  Demo mode: generate example readings without hardware.\n";
}

} // namespace

int main(int argc, char** argv) {
    int port = 8080;
    std::string selected_tag;
    bool demo = false;
    for (int i = 1; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--port" && i + 1 < argc) {
            try {
                const std::string argument = argv[++i];
                size_t consumed = 0;
                int parsed = std::stoi(argument, &consumed);
                if (consumed != argument.size() || parsed < 1 || parsed > 65535) throw std::invalid_argument("port");
                port = parsed;
            } catch (...) { usage(); return 1; }
        } else if (option == "--tag" && i + 1 < argc) {
            selected_tag = argv[++i];
            if (selected_tag.empty() || selected_tag.find_first_not_of("0123456789") != std::string::npos) {
                usage(); return 1;
            }
        } else if (option == "--demo") {
            demo = true;
        } else { usage(); return 1; }
    }

    std::cout << "Collector sending readings to http://127.0.0.1:" << port << "/api/readings\n";
    if (demo) {
        std::cout << "DEMO MODE — synthetic readings, not live hardware. Press Ctrl+C to stop.\n";
        int i = 0;
        for (;;) {
            Reading r;
            r.tag = selected_tag.empty() ? "03378" : selected_tag;
            r.timestamp = now_ms();
            r.rssi = -58 + 16 * std::sin(i * 0.11) + 2 * std::sin(i * 0.71);
            r.light = 55 + 29 * std::sin(i * 0.043);
            r.temperature = 23.5 + 1.1 * std::sin(i * 0.022);
            r.humidity = 735 + 85 * std::sin(i * 0.03 + 0.3); // Raw units from lecture.
            if (!post_reading(r, port, true)) std::cerr << "Could not POST reading; start ./pip_server first.\n";
            ++i;
            std::this_thread::sleep_for(std::chrono::milliseconds(850));
        }
    }

    std::cout << "Waiting for receiver output on stdin...\n";
    std::string line;
    long long parsed_count = 0, ignored_count = 0, rejected_count = 0;
    while (std::getline(std::cin, line)) {
        if (has_bad_crc(line)) {
            ++rejected_count;
            if (!post_form("/api/rejections", "reason=bad_crc", port)) {
                std::cerr << "Dropped a bad CRC packet but could not report the rejection.\n";
            }
            continue;
        }
        Reading r;
        if (!parse_line(line, r)) { ++ignored_count; continue; }
        if (!selected_tag.empty() && r.tag != selected_tag) continue;
        if (post_reading(r, port, false)) {
            ++parsed_count;
            std::cout << "TX:" << r.tag << " RSSI:" << r.rssi << " light:" << r.light
                      << " temp:" << r.temperature << " humidity:" << r.humidity << " [sent]\n";
        } else {
            std::cerr << "Failed to POST TX:" << r.tag << "; is ./pip_server running?\n";
        }
    }
    std::cout << "Finished. Sent " << parsed_count << " readings, rejected " << rejected_count
              << " bad CRC packets, and ignored " << ignored_count << " other lines.\n";
    return 0;
}
