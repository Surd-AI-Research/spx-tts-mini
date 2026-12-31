// Read one clause per line as id:stress pairs. Write raw mono s16le to stdout.
#include "stream.hpp"
#include "tv_kernels.h"

#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace {

float rate(const char* value) {
    char* end;
    const float result = std::strtof(value, &end);
    if (*end || !std::isfinite(result) || result <= 0.0f)
        throw std::runtime_error("speed must be a finite positive number");
    return result;
}

unsigned number(const char* start, const char* end) {
    unsigned value = 0;
    const auto parsed = std::from_chars(start, end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
        throw std::runtime_error("expected unsigned id:stress pairs");
    return value;
}

Phones parse(const std::string& line, const tv_model& model) {
    Phones phones;
    std::istringstream in(line);
    std::string token;
    while (in >> token) {
        const auto sep = token.find(':');
        if (sep == std::string::npos)
            throw std::runtime_error("expected id:stress pairs separated by spaces");
        const char* p = token.data();
        const auto id = number(p, p + sep);
        const auto stress = number(p + sep + 1, p + token.size());
        if (id >= unsigned(model.vocab_count) || stress >= unsigned(model.stress_count))
            throw std::runtime_error("id or stress out of range");
        if (phones.ids.size() == 512)
            throw std::runtime_error("clause exceeds 512 tokens");
        phones.ids.push_back(id);
        phones.stress.push_back(stress);
    }
    return phones;
}

void write_pcm(void*, const float* samples, int n) {
    std::vector<uint8_t> pcm(2 * n);
    for (int i = 0; i < n; ++i) {
        const auto scaled = std::clamp(samples[i], -1.0f, 1.0f) * 32767.0f;
        const auto sample = static_cast<uint16_t>(std::lround(scaled));
        pcm[2 * i] = sample & 255;
        pcm[2 * i + 1] = sample >> 8;
    }
    std::cout.write(reinterpret_cast<const char*>(pcm.data()), pcm.size());
}

void render(const tv_model& model, const Phones& phones, bool first, float zh, float en, const SpeechControls& control) {
    const std::vector<int32_t> ids(phones.ids.begin(), phones.ids.end());
    const std::vector<int32_t> stress(phones.stress.begin(), phones.stress.end());
    auto options = stream_options(model, phones, first, zh, en);
    control.apply(options);
    options.on_audio = write_pcm;
    tv_result result{};
    const int status = tv_synthesize(&model, ids.data(), stress.data(), ids.size(), 0, &options, &result);
    tv_free(result.durations);
    if (status == TV_TOO_LONG) {
        auto [left, right] = split_clause(model, phones);
        render(model, left, first, zh, en, control);
        render(model, right, false, zh, en, control);
    } else if (status != 0) {
        throw std::runtime_error("synthesis failed");
    }
}

struct Model {
    tv_model data{};
    ~Model() { tv_model_free(&data); }
};

} // namespace

int main(int argc, char** argv) try {
    if (argc < 2 || (argc > 4 && argc != 7)) {
        std::cerr << "Usage: spx-w8a8 MODEL [ZH_SPEED [EN_SPEED [TEMPO PITCH INTONATION]]] < phones.txt > audio.pcm\n";
        return 2;
    }
    const float zh = argc >= 3 ? rate(argv[2]) : 0.94f;
    const float en = argc >= 4 ? rate(argv[3]) : 0.81f;
    SpeechControls control;
    if (argc == 7) {
        auto integer = [](std::string_view input) {
            int value = 0;
            const auto end = input.data() + input.size();
            const auto result = std::from_chars(input.data(), end, value);
            if (result.ec != std::errc{} || result.ptr != end)
                throw std::invalid_argument("invalid speech control");
            return value;
        };
        control = {integer(argv[4]), integer(argv[5]), integer(argv[6])};
        if (!control.valid()) throw std::invalid_argument("invalid speech controls");
    }
    std::ifstream file(argv[1], std::ios::binary | std::ios::ate);
    const auto size = file.tellg();
    if (size <= 0) throw std::runtime_error("cannot open W8A8 model or empty file");
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (!file.seekg(0).read(reinterpret_cast<char*>(bytes.data()), size))
        throw std::runtime_error("cannot read model");
    Model model;
    if (tv_model_init(&model.data, bytes.data(), bytes.size()))
        throw std::runtime_error(model.data.error);
    bool first = true;
    std::string line;
    while (std::getline(std::cin, line)) {
        auto phones = parse(line, model.data);
        if (phones.ids.empty()) continue;
        render(model.data, phones, first, zh, en, control);
        if (!std::cout.flush()) throw std::runtime_error("could not write PCM");
        first = false;
    }
    if (std::cin.bad()) throw std::runtime_error("could not read phones");
    if (first) throw std::runtime_error("empty phone input");
    return 0;
} catch (const std::exception& error) {
    std::cerr << "spx-w8a8: " << error.what() << '\n';
    return 1;
}
