// Differential host witness. Run in a new process per chapter and compare
// OUTPUT byte for byte. DATA ID STAGE OUTPUT TICKS, with a writable private
// copy of the stage (the engine publishes its collision receipt there).
#include "core/kismet.h"
#include "core/me_sp01.h"
#include "host/world_state_hash.h"
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace amr;
int main(int argc, char** argv) try {
    if (argc != 6 || std::getenv("AMR_STATE_HASH_SKIP_PARTICLES") || std::getenv("AMR_STATE_HASH_SKIP_SCENES"))
        throw std::runtime_error("expected DATA ID STAGE OUTPUT TICKS and full hashes");
    const std::string id = argv[2], root = argv[3];
    std::ofstream out(argv[4], std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    const int ticks = std::stoi(argv[5]);
    const bool edge = id == "SP01a";
    sp01::Levels providers;
    if (!edge) {
        std::ifstream table(root + "/chapter.tsv");
        campaign::add_chapters(table);
    }
    const auto* chapter = campaign::chapter_for_id(id);
    if (!chapter || ticks < 1) throw std::runtime_error("invalid chapter or tick count");
    if (!edge) {
        providers.resize(chapter->provider_count());
        for (size_t i = 0; i < providers.size(); ++i)
            providers[i] = root + "/" + NameTable::lower(id) + "/" + chapter->provider_dir(i);
    }
    const auto& levels = chapter->zones.front();
    MeRuntime runtime;
    sp01::boot(runtime, argv[1], root + "/plain", levels, "INT");
    sp01::Session session(runtime);
    session.prepare(levels, root, providers);
    auto& w = session.scene.world;
    w.kismet()->set_trace(true);
    session.set_checkpoint_observer([&](const std::string& cp) { out << "checkpoint " << w.frame() << ' ' << cp << '\n'; });
    session.set_action_observer([&](Object* node, int pin) {
        out << "action " << w.frame() << ' ' << node->path() << ' ' << node->cls->path() << ' ' << pin << '\n';
    });
    const auto game = session.start();
    if (!game.error.empty()) throw std::runtime_error(game.error);
    std::string why;
    if (!session.advance_to_playable_start(why)) throw std::runtime_error(why);
    PadSample pad{};
    pad.dt = 1.f / 30;
    for (int i = 0; i < ticks; ++i) {
        pad.ly = i < 10 ? 128 : 0;
        const auto frame = w.frame();
        if (!session.tick(pad) || w.frame() != frame + 1 || session.world_held() ||
            !w.script_errors().empty() || !w.event_errors().empty() || !runtime.vm->missing_natives().empty() ||
            session.streaming->stats().failed || session.streaming->stats().tags_failed)
            throw std::runtime_error("tick " + std::to_string(i) + (w.event_errors().empty() ? "" : w.event_errors().begin()->first));
        WorldStateHash state;
        out << "frame " << w.frame() << ' ' << state.world(w) << ' ' << w.actors().size()
            << ' ' << session.active_checkpoint() << ' ' << session.actions.size() << '\n';
    }
    for (const auto& entry : w.kismet()->trace_lines()) out << entry.first << ' ' << entry.second << '\n';
    for (const auto& line : w.kismet()->touch_trace()) out << "touch " << line << '\n';
    for (const auto& line : w.kismet()->spawned_report(w.frame())) out << "spawn " << line << '\n';
    out.close();
    std::cout << id << " ticks=" << ticks << " cp=" << session.active_checkpoint() << '\n';
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
