// ATdAIVoiceOverManager::TickSpecial against the PC function itself. The rows below are what 0x012491C0 of the retail
// program (GOG 41238) did in an emulator on 400 made-up queues. The same generator makes the queues here.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/audio_runtime.h"
#include "core/me_sp01.h"
#include "core/me_voice.h"
#include "core/particle_source.h"
#include "core/world.h"
#include "test.h"
#include "vita/me_sp01_vita.h"

using namespace amr;
using namespace amr::vita;

namespace {

struct Answer {
    int spoke;      // the row of the queue that spoke, or -1
    int left;       // the rows that stay, one bit each
    int heard;      // who plays the postponed radio cue, or -1
    int postponed;  // the radio cues that stay
    int stopped;    // the face animation of the last speaker ends
    uint32_t priorities;  // of the lines, but the one that spoke
};
const Answer kPc[] = {
#include "me_voice_pc.inl"
};

uint32_t g_seed = 1;
int r(uint32_t m) {
    g_seed = g_seed * 1664525u + 1013904223u;
    return int((g_seed >> 8) % m);
}
int pick(uint32_t m) { return r(m + 1) - 1; }

uint8_t* at(apt::Value v) {
    if (!v.data) throw std::runtime_error("a field of the voice manager is missing");
    return const_cast<uint8_t*>(v.data);
}
void set(apt::Value row, const char* field, float v) { put_float(at(row.field(field)), v); }
void set(apt::Value row, const char* field, int v) { put_int(at(row.field(field)), v); }
void set(apt::Value row, const char* field, Object* v) { put_object(at(row.field(field)), v); }

apt::Value resize(Object* o, const char* field, int n) {
    const auto value = apt::property(o, field);
    auto& a = *reinterpret_cast<ScriptArray*>(at(value));
    const int stride = prop_element_stride(prop_inner(value.property));
    array_resize(a, n, stride);
    if (n) std::memset(a.data, 0, size_t(n) * stride);
    return value;
}

// The value of the enum that a line has when nobody answers it.
uint8_t no_answer(Object* manager) {
    const auto* inner = prop_inner(apt::property(manager, "ChatterQueue").property);
    const auto* e = static_cast<const Enum*>(apt::find_property(prop_struct_type(inner), "answer")->ref);
    const auto at = std::find(e->values.begin(), e->values.end(), names().make("VO_None"));
    if (at == e->values.end()) throw std::runtime_error("no VO_None");
    return uint8_t(at - e->values.begin());
}

struct Row { int vo; Object* speaker; float time; };

}  // namespace

TEST(me_voice_manager_does_what_the_pc_function_does) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.root = data;
    opt.stage = stage;
    std::string why;
    if (!session.boot(opt, why) || !session.start(why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    auto* m = w.get_object(w.get_object(w.world_info(), "Game"), "VoiceOverManager");
    auto* ai = w.get_object(m, "AIManager");
    auto* audio = audio_instance(w.vm());
    CHECK(m && ai && audio);
    if (!m || !ai || !audio) return;
    w.set_bool(m, "bMuted", false);
    const auto spawn = [&](const char* cls, Vec3 at = {}) {
        auto* o = w.spawn(w.linker().find_class(cls), nullptr, Name{}, at, {}, nullptr, &why);
        if (!o) throw std::runtime_error(std::string(cls) + ": " + why);
        return o;
    };
    Object *pawns[4], *police[4], *others[4];
    for (int i = 0; i < 4; ++i) {
        // SpawnActor refuses a man inside another. Each queue below gives them their places before the function runs.
        pawns[i] = spawn("TdSpContent.TdBotPawn_Assault", {0, 0, 1000.f * i});
        police[i] = spawn("TdGame.TdAI_Assault");
        others[i] = spawn("Engine.AIController");
    }
    const auto pawn = [&](int i) { return i < 0 ? nullptr : pawns[i]; };
    const auto lines = apt::property(m, "VoiceOvers");
    CHECK(lines.array().num >= 8);
    if (lines.array().num < 8) return;

    // The PC function was counted where it calls PlaySound. Out of the reach of its cue that call starts nothing
    // (0x00b76d90), so she stands in the middle of the policemen.
    auto* player = w.local_player();
    auto* ear = player && player->controller() ? w.get_object(player->controller(), "ViewTarget") : nullptr;
    CHECK(ear);
    if (!ear) return;

    const uint8_t none = no_answer(m);
    g_seed = 1;
    int spoken = 0, bad = 0;
    for (size_t k = 0; k < std::size(kPc); ++k) {
        const auto& pc = kPc[k];
        const float now = 64 + r(4096) / 16.f;
        const float dt = r(2) ? 1.f / 30 : 1.f / 60;
        for (int i = 0; i < 8; ++i) {
            const auto line = lines.element(i);
            const float prio = 40.f * r(5);
            set(line, "Prio", prio);
            set(line, "currentPrio", prio * r(5) / 4);
            set(line, "spamTime", r(5) / 4.f);
            set(line, "triggeredTime", r(3) ? now - r(12) / 4.f : -10000.f);
            set(line, "minFriends", std::max(r(5) - 2, 0));
            const float early = r(4) / 4.f;
            set(line, "minDelayTime", early);
            set(line, "maxDelayTime", early + r(12) / 4.f);
            bool_set(line.field("bCanRepeat").property, at(line.field("bCanRepeat")), r(2) != 0);
        }
        w.set_float(m, "PrioRecoveryTime", 1.f + r(8));
        std::vector<Row> rows(size_t(1 + r(5)));
        const auto queue = resize(m, "ChatterQueue", int(rows.size()));
        for (size_t i = 0; i < rows.size(); ++i) {
            auto& row = rows[i];
            row.vo = r(8);
            row.speaker = pawn(pick(4));
            row.time = now - (r(14) - 2) / 4.f;
            const auto item = queue.element(int(i));
            put_byte(at(item.field("VO")), uint8_t(row.vo));
            set(item, "Speaker", row.speaker);
            set(item, "TimeTriggered", row.time);
            put_byte(at(item.field("answer")), none);
        }
        Object* minds[4];
        for (int i = 0; i < 4; ++i) {
            const bool held = r(4);
            const float x = 100.f * r(40), y = 100.f * r(40), z = 1000.f * r(2);
            minds[i] = r(4) ? police[i] : others[i];
            w.set_object(pawns[i], "Controller", held ? minds[i] : nullptr);
            w.set_vec(pawns[i], "Location", {x, y, z});
            w.set_object(minds[i], "Pawn", r(6) ? pawns[i] : nullptr);
        }
        const int count = r(9);
        const auto bots = resize(ai, "AIControllers", count);
        for (int i = 0; i < count; ++i) {
            const int who = pick(4);
            put_object(at(bots.element(i)), who < 0 ? nullptr : minds[who]);
        }
        w.set_float(m, "FriendsNearDistance", 1000.f + 500 * r(4));
        const int noises = r(6);
        const auto noise = resize(m, "NoiseHistory", noises);
        for (int i = 0; i < noises; ++i) put_float(at(noise.element(i)), now - r(40) / 4.f);
        w.set_float(m, "WindowSize", 2.f + r(8));
        w.set_float(m, "NoiseFactor", 10.f * r(4));
        w.set_float(m, "LastTriggerTime", r(4) ? now - r(24) / 4.f : 0.f);
        w.set_float(m, "NextTriggerDelay", r(8) / 4.f);
        w.set_float(m, "QuietUntil", r(7) ? 0.f : now + (r(5) - 2) / 4.f);
        w.set_byte(m, "LastVo", uint8_t(r(8)));
        w.set_object(m, "LastSpeaker", pawns[0]);
        w.set_object(m, "LastSpeakerBot", pawn(pick(4)));
        const int late = r(3);
        const auto postponed = resize(m, "PostponedItems", late);
        for (int i = 0; i < late; ++i) {
            const auto item = postponed.element(i);
            set(item, "PostponedUntil", now + (r(5) - 2) / 4.f);
            auto* source = pawns[r(4)];
            set(item, "Source", source);
            set(item, "BotSource", r(3) ? source : nullptr);
        }
        resize(m, "DebugHistory", 0);
        const auto calls = audio->stats().native_calls;

        w.set_vec(ear, "Location", {2000, 2000, 500});
        me_tick_voice(w, m, dt, now);

        const auto said = apt::property(m, "DebugHistory");
        const int vo = said.array().num ? said.element(0).field("VO").as<uint8_t>(PropKind::Byte) : -1;
        const auto* speaker = w.get_object(m, "LastSpeaker");
        bool ok = said.array().num == (pc.spoke >= 0);
        if (pc.spoke >= 0) ok = ok && vo == rows.at(size_t(pc.spoke)).vo && speaker == rows[size_t(pc.spoke)].speaker;
        else ok = ok && (speaker == nullptr) == (pc.stopped != 0);
        // The script of a radio line plays the click now and leaves the line and the last click for later.
        const int radio = vo >= 0 && lines.element(vo).field("bRadio").flag() ? 2 : 0;
        ok = ok && apt::property(m, "PostponedItems").array().num == pc.postponed + radio;
        // A line of nobody goes into the history and makes no sound: PlaySound is a function of the speaker.
        const int sounds = (pc.heard >= 0) + (pc.spoke >= 0 && rows[size_t(pc.spoke)].speaker);
        ok = ok && int(audio->stats().native_calls - calls) == sounds;
        int next = 0;
        for (size_t i = 0; i < rows.size(); ++i) if (pc.left >> i & 1) {
            const auto item = queue.element(next++);
            ok = ok && item.field("VO").as<uint8_t>(PropKind::Byte) == rows[i].vo &&
                 item.field("Speaker").object() == rows[i].speaker &&
                 item.field("TimeTriggered").as<float>(PropKind::Float) == rows[i].time;
        }
        ok = ok && queue.array().num == next;
        uint32_t hash = 2166136261u;
        for (int i = 0; i < 8; ++i) if (i != vo) {
            uint32_t bits;
            std::memcpy(&bits, lines.element(i).field("currentPrio").data, sizeof bits);
            hash = (hash ^ bits) * 16777619u;
        }
        ok = ok && hash == pc.priorities;
        spoken += pc.spoke >= 0;
        if (!ok && ++bad <= 5)
            std::printf("    case %zu: said %d by %s, the PC row %d of %zu (%d by %s); %d stay, PC %x; %d sounds, PC %d; radio %d of %d; priorities %s\n",
                        k, vo, speaker ? "someone" : "nobody", pc.spoke, rows.size(), pc.spoke < 0 ? -1 : rows[size_t(pc.spoke)].vo,
                        pc.spoke >= 0 && rows[size_t(pc.spoke)].speaker ? "someone" : "nobody", queue.array().num, unsigned(pc.left),
                        int(audio->stats().native_calls - calls), sounds,
                        apt::property(m, "PostponedItems").array().num, pc.postponed + radio, hash == pc.priorities ? "same" : "differ");
    }
    std::printf("    %zu queues, %d spoke, %d differ\n", std::size(kPc), spoken, bad);
    CHECK_EQ(bad, 0);
    CHECK(spoken > 80);
}
