#include "core/ui_layout.h"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>

using namespace amr;

namespace {

void json(const UiValue& value) {
    std::visit([](const auto& arg) {
        using T = std::decay_t<decltype(arg)>;
        if constexpr (std::is_same_v<T, std::monostate>) std::cout << "null";
        else if constexpr (std::is_same_v<T, std::string>) std::cout << std::quoted(arg);
        else std::cout << arg;
    }, value);
}

UiValue answer(const std::string_view name) {
    if (name == "getAliceHealth" || name == "getAliceHealthMax") return int32_t(64);
    if (name == "getTeethNumber") return int32_t(120);
    return false;
}

int benchmark() {
    using Clock = std::chrono::steady_clock;
    UiRuntime runtime([](auto, auto, auto name, auto) { return answer(name); });
    runtime.open(1, UiAsset::Hud, false, false);
    std::vector<double> samples;
    for (int window = 0; window < 1000; ++window) {
        constexpr int interval = 64;
        const auto start = Clock::now();
        runtime.open(2, UiAsset::Vents, true, true);
        for (int i = 1; i <= interval; ++i) {
            runtime.tick();
            if (i == 15 || i == 30 || i == 45) runtime.key(UiEdge::Up, 13);
        }
        const auto ns = std::chrono::duration<double, std::nano>(Clock::now() - start).count();
        samples.push_back(ns / interval);
    }
    std::sort(samples.begin(), samples.end());
    std::cout << "active UI tick mean per window, p50 " << samples[500] << " ns, p99 "
              << samples[990] << " ns (" << runtime.event_count() << " hashed events)\n";
    return 0;
}

void frame(const UiRuntime& runtime, UiLayout& layout, const std::string& language) {
    std::vector<UiDraw> draws;
    layout.draws(runtime.views(), language, draws);
    std::cout << "{\"frame\":" << runtime.now() << ",\"draws\":[";
    bool first = true;
    for (const UiDraw& draw : draws) {
        const UiQuad& q = *draw.quad;
        const UiAtlasPage& p = layout.page(q.page);
        if (!first) std::cout << ',';
        first = false;
        std::cout << '[' << q.page << ',' << p.offset << ',' << p.bytes << ',' << p.width << ','
                  << p.height << ',' << unsigned(p.format) << ',' << q.x + draw.x_offset << ','
                  << q.y + draw.y_offset << ',' << q.ux << ',' << q.uy << ',' << q.vx << ',' << q.vy
                  << ',' << q.u0 << ',' << q.v0 << ',' << q.u1 << ',' << q.v1;
        for (uint8_t channel : q.tint) std::cout << ',' << unsigned(channel);
        std::cout << ',' << draw.alpha << ']';
    }
    std::cout << "]}\n";
}

} // namespace

int main(int argc, char** argv) try {
    std::cout << std::boolalpha << std::setprecision(9);
    if (argc > 1 && std::string_view(argv[1]) == "--bench") return benchmark();
    UiLayout layout;
    if (argc > 1) {
        std::string error;
        if (!layout.load(argv[1], &error)) throw std::runtime_error(error);
    }
    std::unordered_map<UiMovie, std::string> movies;
    int32_t level = 1, balance = 120, cost = 100;
    bool checkpoint = false;
    UiRuntime runtime([&](UiMovie id, UiChannel channel, const char* name,
                           std::initializer_list<UiValue> args) {
        std::cout << "{\"tick\":" << runtime.now() << ",\"movie\":" << std::quoted(movies.at(id))
                  << ",\"channel\":"
                  << std::quoted(channel == UiChannel::External ? "ExternalInterface" : "FSCommand")
                  << ",\"name\":" << std::quoted(name) << ",\"args\":[";
        bool first = true;
        for (const auto& arg : args) {
            if (!first) std::cout << ',';
            first = false;
            json(arg);
        }
        std::cout << "]}\n";
        const std::string_view callback(name);
        if (callback == "GetVorpalBladeLevel") return UiValue(level);
        if (callback == "getTeethNumber") return UiValue(balance);
        if (callback == "getWeaponUpgradeXp") return UiValue(cost);
        if (callback == "HaveLastCheckpointFile") return UiValue(checkpoint);
        if (callback == "upgradeWeapon") level = std::get<int32_t>(*(args.begin() + 1));
        if (callback == "setTeethNumber") balance = std::get<int32_t>(*args.begin());
        return answer(name);
    });
    for (std::string line; std::getline(std::cin, line);) {
        std::istringstream input(line);
        std::string operation;
        input >> operation;
        if (operation == "tick") {
            uint64_t tick = 0;
            if (!(input >> tick) || tick < runtime.now()) throw std::runtime_error(line);
            while (runtime.now() < tick) runtime.tick();
        } else if (operation == "open") {
            UiMovie id = 0;
            int focus = 0, capture = 0;
            std::string name, identity;
            if (!(input >> id >> name >> identity >> focus >> capture)) throw std::runtime_error(line);
            movies[id] = identity;
            bool opened = runtime.open(id, ui_asset(name), focus != 0, capture != 0, identity);
            std::cout << "{\"opened\":" << opened << ",\"id\":" << id << "}\n";
        } else if (operation == "invoke-int") {
            UiMovie id = 0;
            int32_t arg = 0;
            std::string name;
            if (!(input >> id >> name >> arg) || !runtime.invoke(id, name, arg))
                throw std::runtime_error(line);
        } else if (operation == "invoke") {
            UiMovie id = 0;
            std::string name, arg;
            if (!(input >> id >> name)) throw std::runtime_error(line);
            const UiValue parameter = input >> std::quoted(arg) ? UiValue(arg) : UiValue();
            if (!runtime.invoke(id, name, parameter)) throw std::runtime_error(line);
        } else if (operation == "close") {
            UiMovie id = 0;
            if (!(input >> id)) throw std::runtime_error(line);
            runtime.close(id);
        } else if (operation == "weapon-fixture") {
            if (!(input >> level >> balance >> cost)) throw std::runtime_error(line);
        } else if (operation == "checkpoint-fixture") {
            int present = 0;
            if (!(input >> present)) throw std::runtime_error(line);
            checkpoint = present != 0;
        } else if (operation == "focus") {
            UiMovie id = 0;
            int focus = 0, capture = 0;
            if (!(input >> id >> focus >> capture)) throw std::runtime_error(line);
            runtime.focus(id, focus != 0, capture != 0);
        } else if (operation == "key") {
            std::string edge;
            int code = 0;
            if (!(input >> edge >> code) || (edge != "down" && edge != "up")) throw std::runtime_error(line);
            runtime.key(edge == "down" ? UiEdge::Down : UiEdge::Up, code);
        } else if (operation == "state") {
            UiMovie id = 0;
            if (!(input >> id)) throw std::runtime_error(line);
            std::cout << "{\"state\":" << runtime.now() << ",\"page\":" << runtime.page(id)
                      << ",\"listening\":" << runtime.listening(id) << ",\"focused\":" << runtime.focused()
                      << ",\"capture\":" << runtime.captures() << ",\"paused\":" << runtime.gameplay_paused()
                      << ",\"hud\":";
            const auto views = runtime.views();
            bool visible = std::any_of(views.begin(), views.end(), [](const UiView& v) {
                return v.asset == UiAsset::Hud;
            });
            std::cout << visible << ",\"digest\":\"" << std::hex << runtime.event_digest()
                      << std::dec << "\"}\n";
        } else if (operation == "frame") {
            std::string language = "INT";
            input >> language;
            if (!layout.loaded()) throw std::runtime_error("frame requires a prepared AUI1 image");
            frame(runtime, layout, language);
        } else if (!line.empty()) {
            throw std::runtime_error(line);
        }
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << "amr_ui_replay: " << error.what() << '\n';
    return 1;
}
