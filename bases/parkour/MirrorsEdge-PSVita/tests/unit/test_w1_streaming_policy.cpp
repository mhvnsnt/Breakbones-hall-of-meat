// The streaming-policy vectors of the lab w1 bootstrap
// (exchange/results/w1-bootstrap-v1/tests/w1-policy-cases.json): the retail
// ULevelStreaming desired-flag predicates ShouldBeLoaded / ShouldBeVisible.
// The table below is transcribed from that file; the JSON is not read at test
// time. AMR's equivalent is StreamingState::wants_loaded / wants_visible
// (the bShouldBeLoaded / bShouldBeVisible the streaming update writes to the
// level objects).
//
// Input mapping: the retail's load_requested / visible_requested become a
// Kismet request (StreamingState::request, the SetShouldBeLoaded path) when a
// load is requested and a volume-coverage request
// (StreamingState::volume_request) when only visibility is requested. The
// retail's visible_in_editor_requested is an editor-mode input that only
// counts when is_game is false; AMR runs the game only and has no
// counterpart for it. The 14 vectors whose outcome does not depend on it are
// below. The two that do not map (1-based index in the JSON, which lists the
// 16 combinations of the four inputs in order) are:
//   case 3:  load=F visible=F editor=T is_game=F -> should_be_visible=true
//   case 11: load=T visible=F editor=T is_game=F -> should_be_visible=true
// In both, the editor-only visibility request is the sole driver of
// should_be_visible, and AMR has no editor-mode input that could express it.
#include <cstdio>
#include <string>
#include <vector>

#include "core/streaming.h"
#include "test.h"

using namespace amr;

namespace {

struct Vector {
    int json_case;  // 1-based index in w1-policy-cases.json
    bool load_requested;
    bool visible_requested;
    bool is_game;  // recorded for traceability; AMR is always the game
    bool should_be_loaded;
    bool should_be_visible;
};

// The 14 w1-policy-cases vectors that map onto wants_loaded/wants_visible.
const Vector kVectors[] = {
    {1, false, false, false, false, false},
    {2, false, false, true, false, false},
    {4, false, false, true, false, false},  // editor input ignored in game
    {5, false, true, false, false, true},
    {6, false, true, true, false, true},
    {7, false, true, false, false, true},
    {8, false, true, true, false, true},
    {9, true, false, false, true, false},
    {10, true, false, true, true, false},
    {12, true, false, true, true, false},  // editor input ignored in game
    {13, true, true, false, true, true},
    {14, true, true, true, true, true},
    {15, true, true, false, true, true},
    {16, true, true, true, true, true},
};

bool has_action(const std::vector<StreamingState::Action>& actions, size_t index,
                StreamingState::ActionKind kind) {
    for (const StreamingState::Action& a : actions)
        if (a.index == index && a.kind == kind) return true;
    return false;
}

}  // namespace

TEST(w1_streaming_policy_desired_flags) {
    std::vector<int> failed;
    for (const Vector& v : kVectors) {
        StreamingState s;
        const std::string name = "Chapter1_L1_Policy";
        const size_t i = s.add_level(name, name);
        // load_requested maps to the Kismet request path (which also carries
        // the visibility request); a visibility-only request maps to the
        // volume path, the only input that wants visibility without a load.
        if (v.load_requested) {
            CHECK(s.request(name, v.visible_requested));
        } else if (v.visible_requested) {
            CHECK(s.volume_request(name, false, true));
        }

        bool ok = s.wants_loaded(name) == v.should_be_loaded &&
                  s.wants_visible(name) == v.should_be_visible;

        // The desired load flag drives the package-load action.
        const std::vector<StreamingState::Action> a = s.update();
        ok = ok && has_action(a, i, StreamingState::ActionKind::kLoad) == v.should_be_loaded;

        // Once the package is in, the desired visibility flag drives the
        // show/hide transition and the level's visible state.
        if (v.should_be_loaded) {
            s.loaded(i);
            const std::vector<StreamingState::Action> b = s.update();
            ok = ok && has_action(b, i, StreamingState::ActionKind::kShow) == v.should_be_visible;
            ok = ok && s.is_visible(name) == v.should_be_visible;
        }

        if (!ok) {
            std::printf("    w1-policy case %d (load=%d visible=%d is_game=%d): expected"
                        " should_be_loaded=%d should_be_visible=%d, got wants_loaded=%d"
                        " wants_visible=%d\n",
                        v.json_case, int(v.load_requested), int(v.visible_requested),
                        int(v.is_game), int(v.should_be_loaded), int(v.should_be_visible),
                        int(s.wants_loaded(name)), int(s.wants_visible(name)));
            failed.push_back(v.json_case);
        }
    }

    if (!failed.empty()) {
        std::printf("    w1-policy-cases failing vectors (%zu):", failed.size());
        for (int c : failed) std::printf(" case %d", c);
        std::printf("\n");
        CHECK(failed.empty());
        return;
    }
    std::printf("    w1-policy-cases: %zu/%zu mapped vectors agree (2 of 16 do not map,"
                " see the file comment)\n",
                sizeof(kVectors) / sizeof(kVectors[0]),
                sizeof(kVectors) / sizeof(kVectors[0]));
}
