#include "frontend.h"
#include "speech_frontend.h"
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {
std::string read_file(const std::string& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const std::streamoff n = input.tellg();
    if (n <= 0 || n > 16 * 1024 * 1024) throw std::runtime_error("Bad frontend asset");
    std::string data(static_cast<size_t>(n), '\0');
    if (!input.seekg(0).read(data.data(), n)) throw std::runtime_error("Short frontend asset");
    return data;
}

// Frontend borrows the English model buffers for the lifetime of the worker.
struct State {
    std::string phones, english, network;
    spx_tts::Frontend frontend;

    explicit State(const std::string& dir)
        : phones(read_file(dir + "/speech/phones.txt")),
          english(read_file(dir + "/speech/english_lexicon.bin")),
          network(read_file(dir + "/speech/english_nn.bin")),
          frontend(phones, english, network, dir + "/model.bin", dir + "/lexicon.bin") {}
};
std::unique_ptr<State> state;

// SPX TTS Mini vocabulary, shared by all four voices.
constexpr int bos = 1, eos = 2, zh = 405, en = 406;
}

extern "C" int spx_front_init(const char *assets_dir) {
    if (!assets_dir || !*assets_dir) return -3;
    try {
        state = std::make_unique<State>(assets_dir);
        return 0;
    } catch (...) {
        return -1;
    }
}

extern "C" int spx_phones(const char *utf8, int *ids, int *stress, int cap) {
    if (!state || !utf8 || !ids || !stress) return -3;
    if (cap < 3) return -2;
    try {
        const auto clauses = state->frontend.prepare(utf8, true, spx_g2p::MarkdownMode::literal, false);
        int n = 0, language = -1;
        ids[n] = bos;
        stress[n++] = 0;
        // Mirror spx_tts.frontend.Frontend.phones. Keep one pair of boundary
        // tokens and carry the current language across consecutive clauses.
        for (const auto& clause : clauses) {
            const auto& p = clause.phones;
            for (size_t j = 1; j + 1 < p.ids.size(); ++j) {
                const int id = static_cast<int>(p.ids[j]);
                if (j == 1 && id == language) continue;
                if (n >= cap - 1) return -2;
                if (id == zh || id == en) language = id;
                ids[n] = id;
                stress[n++] = static_cast<int>(p.stress[j]);
            }
        }
        if (language == -1) return -1;
        ids[n] = eos;
        stress[n++] = 0;
        return n;
    } catch (...) {
        return -1;
    }
}
