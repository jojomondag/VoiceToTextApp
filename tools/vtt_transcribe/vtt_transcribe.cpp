// Headless transcriber: loads a Pianissimo model, transcribes 16 kHz mono WAV
// files and prints one JSON object per file on stdout. The audio never leaves
// the process; nothing is logged.
//
//   vtt-transcribe [--model id] [--root dir] [--gpu] [--threads n] <audio.wav>
//   vtt-transcribe [...] --serve     one WAV path per stdin line, one JSON line
//                                    per answer; exits after --idle seconds
//                                    without a request (default 120) or at EOF
//
// Defaults match the app's own config for this machine: model onnx-int8, CPU,
// model root ~/.local/share/VoiceToText/models/Pianissimo. The model is provisioned by the
// app; this tool never downloads anything (it loads existing files only).
#include "pianissimo_engine.h"

#include <poll.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::uint32_t le(const std::vector<char>& b, size_t o, size_t w) {
    std::uint32_t v = 0;
    for (size_t i = 0; i < w; ++i) v |= static_cast<std::uint32_t>(static_cast<unsigned char>(b[o + i])) << (8 * i);
    return v;
}

std::vector<float> load_wav(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open audio file");
    const std::vector<char> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0)
        throw std::runtime_error("not a RIFF/WAVE file");
    std::uint32_t format = 0, channels = 0, rate = 0, bits = 0;
    for (size_t off = 12; off + 8 <= b.size();) {
        const auto size = le(b, off + 4, 4);
        const auto body = off + 8;
        const auto avail = std::min<size_t>(size, b.size() - body);
        if (std::memcmp(b.data() + off, "fmt ", 4) == 0 && avail >= 16) {
            format = le(b, body, 2); channels = le(b, body + 2, 2);
            rate = le(b, body + 4, 4); bits = le(b, body + 14, 2);
        } else if (std::memcmp(b.data() + off, "data", 4) == 0) {
            if (channels != 1 || rate != 16000) throw std::runtime_error("expected 16 kHz mono audio");
            std::vector<float> s;
            if (format == 1 && bits == 16) {
                s.resize(avail / 2);
                for (size_t i = 0; i < s.size(); ++i) s[i] = static_cast<std::int16_t>(le(b, body + i * 2, 2)) / 32768.0f;
            } else if (format == 3 && bits == 32) {
                s.resize(avail / 4);
                std::memcpy(s.data(), b.data() + body, s.size() * 4);
            } else {
                throw std::runtime_error("expected 16-bit PCM or 32-bit float samples");
            }
            return s;
        }
        off = body + size + (size & 1);
    }
    throw std::runtime_error("no audio data");
}

std::string json_escape(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) { char buf[8]; std::snprintf(buf, sizeof buf, "\\u%04x", c); o += buf; }
                else o += static_cast<char>(c);
        }
    }
    return o;
}

double ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

void answer(vtt::PianissimoEngine& engine, const std::string& path, double load_ms) {
    const auto t = std::chrono::steady_clock::now();
    try {
        const auto audio = load_wav(path);
        const auto result = engine.transcribe(audio);
        if (!result.error.empty()) throw std::runtime_error(result.error);
        std::printf("{\"ok\":true,\"text\":\"%s\",\"audio_s\":%.2f,\"load_ms\":%.0f,\"transcribe_ms\":%.0f}\n",
                    json_escape(result.text).c_str(), audio.size() / 16000.0, load_ms, ms_since(t));
    } catch (const std::exception& e) {
        std::printf("{\"ok\":false,\"error\":\"%s\"}\n", json_escape(e.what()).c_str());
    }
    std::fflush(stdout);
}

} // namespace

int main(int argc, char** argv) {
    std::string model = "onnx-int8", root, wav;
    bool gpu = false, serve = false;
    int threads = 0, idle_s = 120;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--model" && i + 1 < argc) model = argv[++i];
        else if (a == "--root" && i + 1 < argc) root = argv[++i];
        else if (a == "--threads" && i + 1 < argc) threads = std::atoi(argv[++i]);
        else if (a == "--idle" && i + 1 < argc) idle_s = std::atoi(argv[++i]);
        else if (a == "--gpu") gpu = true;
        else if (a == "--serve") serve = true;
        else if (wav.empty()) wav = a;
    }
    if (wav.empty() && !serve) {
        std::fprintf(stderr, "usage: vtt-transcribe [--model id] [--root dir] [--gpu] [--threads n] (<16 kHz mono wav> | --serve [--idle s])\n");
        return 2;
    }
    if (root.empty()) {
        const char* data = std::getenv("XDG_DATA_HOME");
        const char* home = std::getenv("HOME");
        root = (data && *data ? std::string(data) : std::string(home ? home : ".") + "/.local/share") + "/VoiceToText/models/Pianissimo";
    }
    vtt::PianissimoEngine engine;
    std::string error;
    const auto started = std::chrono::steady_clock::now();
    if (!engine.initialize(model, root, gpu, error)) {
        std::printf("{\"ok\":false,\"error\":\"model load failed: %s\"}\n", json_escape(error).c_str());
        return 1;
    }
    if (threads > 0) engine.set_n_threads(threads);
    const double load_ms = ms_since(started);
    if (!serve) { answer(engine, wav, load_ms); return 0; }

    std::printf("{\"ok\":true,\"ready\":true,\"load_ms\":%.0f}\n", load_ms);
    std::fflush(stdout);
    std::string line;
    for (;;) {
        pollfd pfd{0, POLLIN, 0};
        const int r = poll(&pfd, 1, idle_s * 1000);
        if (r == 0) return 0;                       // idle: unload by exiting
        if (r < 0) return 1;
        if (!std::getline(std::cin, line)) return 0; // EOF
        if (!line.empty()) answer(engine, line, 0);
    }
}
