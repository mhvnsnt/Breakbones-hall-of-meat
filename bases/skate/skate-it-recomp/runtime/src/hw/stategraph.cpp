#include "stategraph.h"

#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <memory>

#include "../log.h"

namespace stategraph {
namespace {

// File format: a tree of nodes. Node: tag, attribute count, attributes, child
// count, children. Attribute: key, value, the value as a big endian float and
// as a bool. Strings are NUL terminated, counts big endian.
struct Attr {
    std::string key, value;
    uint8_t parsed[5];
};
struct Node {
    std::string tag;
    std::vector<Attr> attrs;
    std::vector<Node> kids;

    const std::string& get(const char* key) const {
        static const std::string none;
        for (const Attr& a : attrs)
            if (a.key == key) return a.value;
        return none;
    }
    Node* state(const char* name) {
        for (Node& k : kids)
            if (k.tag == "state" && k.get("name") == name) return &k;
        return nullptr;
    }
};

struct Reader {
    const uint8_t *p, *end;
    bool ok = true;
    std::string str() {
        const uint8_t* e = ok ? (const uint8_t*)memchr(p, 0, (size_t)(end - p)) : nullptr;
        if (!e) { ok = false; return {}; }
        std::string s((const char*)p, (size_t)(e - p));
        p = e + 1;
        return s;
    }
    uint32_t u32() {
        if (!ok || end - p < 4) { ok = false; return 0; }
        uint32_t v = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
        p += 4;
        return v;
    }
    Node node(int depth = 0) {
        Node n;
        n.tag = str();
        uint32_t c = u32();
        for (uint32_t i = 0; ok && i < c; i++) {
            Attr a;
            a.key = str();
            a.value = str();
            if (!ok || end - p < 5) { ok = false; break; }
            memcpy(a.parsed, p, 5);
            p += 5;
            n.attrs.push_back(a);
        }
        c = u32();
        if (depth > 64) ok = false;
        for (uint32_t i = 0; ok && i < c; i++) n.kids.push_back(node(depth + 1));
        return n;
    }
};

void put_str(std::vector<uint8_t>& o, const std::string& s) {
    o.insert(o.end(), s.begin(), s.end());
    o.push_back(0);
}
void put_u32(std::vector<uint8_t>& o, uint32_t v) {
    for (int i = 3; i >= 0; i--) o.push_back((uint8_t)(v >> (i * 8)));
}
void write(std::vector<uint8_t>& o, const Node& n) {
    put_str(o, n.tag);
    put_u32(o, (uint32_t)n.attrs.size());
    for (const Attr& a : n.attrs) {
        put_str(o, a.key);
        put_str(o, a.value);
        o.insert(o.end(), a.parsed, a.parsed + 5);
    }
    put_u32(o, (uint32_t)n.kids.size());
    for (const Node& k : n.kids) write(o, k);
}

// The value as the game stores it next to the text: a float and a bool.
void parse_value(Attr& a) {
    float f = (float)atof(a.value.c_str());
    uint32_t u;
    memcpy(&u, &f, 4);
    for (int i = 0; i < 4; i++) a.parsed[i] = (uint8_t)(u >> (24 - i * 8));
    a.parsed[4] = a.value == "true";
}
void set(Node& n, const char* key, const char* value) {
    for (Attr& a : n.attrs)
        if (a.key == key) {
            a.value = value;
            parse_value(a);
            return;
        }
    Attr a{key, value, {}};
    parse_value(a);
    n.attrs.push_back(a);
}

// "tag key=value key=value ..." with children.
Node make(const char* spec, std::vector<Node> kids = {}) {
    Node n;
    std::string s = spec;
    size_t at = s.find(' ');
    n.tag = s.substr(0, at);
    while (at != std::string::npos) {
        size_t b = at + 1, eq = s.find('=', b);
        at = s.find(' ', b);
        Attr a;
        a.key = s.substr(b, eq - b);
        a.value = s.substr(eq + 1, at == std::string::npos ? at : at - eq - 1);
        parse_value(a);
        n.attrs.push_back(a);
    }
    n.kids = std::move(kids);
    return n;
}

Node when_done(const std::string& target) {
    return make(("transition target=" + target).c_str(),
                {make("expression", {make("condition name=WillExpire InTime=0.05 waitForTransitions=false")})});
}

struct Late {
    const char* state;        // also the motion intent
    const char* score;
    const char* anim[2];      // airborne part(s) of the normal trick's animation
    const char* gestures[3];  // flicks that ask for it
};
const Late kLate[] = {
    {"L_F_Kickflip", "latekickflip", {"B_KICKFLIP_IN_A", "B_KICKFLIP_OUT1"}, {"kickflip", "varialkickflip", nullptr}},
    {"L_F_Heelflip", "lateheelflip", {"B_HEELFLIP_IN_A", "B_HEELFLIP_OUT1"}, {"heelflip", "varialheelflip", nullptr}},
    {"L_B_Kickflip", "latebackfootkickflip", {"B_N_KICKFLIP_IN_A", "B_N_KICKFLIP_OUT1"}, {"n_kickflip", "n_varialkickflip", nullptr}},
    {"L_B_Heelflip", "latebackfootheelflip", {"B_N_HEELFLIP_IN_A", "B_N_HEELFLIP_OUT1"}, {"n_heelflip", "n_varialheelflip", nullptr}},
    {"L_FS_Shuvit", "latefsshuv", {"B_FSPOPSHUVIT_A", nullptr}, {"fspopshuvit", "n_fspopshuvit", nullptr}},
    {"L_BS_Shuvit", "latebsshuv", {"B_POPSHUVIT_A", nullptr}, {"popshuvit", "n_popshuvit", nullptr}},
};

// Input rules: the LateFlips state exists, but listens only to a Balance
// Board. Accept the trick gestures instead.
bool patch_action(Node& root) {
    Node* n = root.state("OnBoardGeneral");
    n = n ? n->state("OnBoard") : nullptr;
    n = n ? n->state("LateFlips") : nullptr;
    if (!n || n->kids.empty() || n->kids[0].tag != "expression") return false;
    auto& conds = n->kids[0].kids;
    size_t before = conds.size();
    for (size_t i = 0; i < conds.size(); i++)
        if (conds[i].get("name") == "IsUsingBalanceBoard") conds.erase(conds.begin() + (long)i--);
    if (conds.size() + 1 != before) return false;
    for (const Late& l : kLate) {
        Node* s = n->state(l.state);
        if (!s || s->kids.empty() || s->kids[0].tag != "expression") return false;
        std::vector<Node> any;
        for (const char* const* g = l.gestures; *g; g++)
            any.push_back(make(("condition name=HasAGIntent intent=" + std::string(*g) + " mask=always").c_str()));
        s->kids[0] = make("expression op=or", std::move(any));
        // (The intents only have to exist; their value is the flick's strength.)
        for (Node& variant : s->kids)
            for (Node& b : variant.kids)
                if (b.tag == "behaviour" && b.get("AGIntent") == l.state)
                    b = make(("behaviour name=CreateConstMGIntent MGIntent=" + b.get("MGIntent")).c_str());
    }
    return true;
}

// Motion: a state per late trick, built from the airborne part of the normal
// trick's animation, reachable while in the air.
bool patch_motion(Node& root) {
    Node* board = root.state("OnBoard");
    Node* air = board ? board->state("InAir") : nullptr;
    Node* trick = board ? board->state("Trick") : nullptr;
    Node* fall = air ? air->state("InAirStatic") : nullptr;
    Node* tail = trick ? trick->state("TailTrick") : nullptr;
    Node* nose = trick ? trick->state("NoseTrick") : nullptr;
    Node* ollie = tail ? tail->state("Ollie") : nullptr;
    Node* nollie = nose ? nose->state("Nollie") : nullptr;
    if (!fall || !ollie || !nollie || air->state("LateFlips")) return false;

    auto way_in = [](Node* from, const char* spec, bool in_air) {
        size_t at = 0;
        while (at < from->kids.size() && from->kids[at].tag == "expression") at++;
        Node t = make(spec);
        if (in_air) t.kids.push_back(make("expression", {make("condition name=PhysFilteredState state=air mask=always")}));
        from->kids.insert(from->kids.begin() + (long)at, std::move(t));
    };
    way_in(fall, "transition target=LateFlips priority=high", false);
    if (Node* adj = air->state("BoardAdjusts")) way_in(adj, "transition target=LateFlips priority=high", false);
    way_in(ollie, "transition target=InAir.LateFlips priority=high", true);
    way_in(nollie, "transition target=InAir.LateFlips priority=high", true);

    Node late = make("state name=LateFlips active=false",
                     {make("behaviour name=CreateAttribute attName=FlipTrick always=1.0"), make("behaviour name=IsDoingTrick")});
    for (const Late& l : kLate) {
        std::string name = l.state;
        Node in = make("state name=In interruptable=false",
                       {make(("behaviour name=PlayAnimation time=0.1 anim=" + std::string(l.anim[0]) + " transitionUnder=true").c_str()),
                        make(("behaviour name=SetTrickHeight intent=" + name + " rename=TrickHeight setToValue=1.0").c_str())});
        Node s = make(("state name=" + name).c_str(),
                      {make("expression", {make(("condition name=HasIntent intent=" + name + " mask=precond").c_str())}),
                       make(("behaviour name=ScoringTrick trick=" + std::string(l.score)).c_str())});
        Node* last = &in;
        Node out;
        if (l.anim[1]) {
            in.kids.push_back(when_done("Out"));
            out = make("state name=Out interruptable=false active=false",
                       {make(("behaviour name=PlayAnimation transType=sequence anim=" + std::string(l.anim[1]) + " transitionUnder=true").c_str(),
                             {make("param SetBlend=true from=lastAnim attribute=TrickHeight")})});
            last = &out;
        }
        for (const char* t : {"InAirStatic", "Land", "OnBoard"}) last->kids.push_back(when_done(t));
        s.kids.push_back(std::move(in));
        if (l.anim[1]) s.kids.push_back(std::move(out));
        late.kids.push_back(std::move(s));
    }
    air->kids.push_back(std::move(late));
    return true;
}

// While riding, some things the skater does can only be left in the ways they
// list, and most don't list tricks or manuals: those were ignored while pushing,
// braking, landing, shuffling into switch and riding over bumps.
Node* find(Node& root, std::initializer_list<const char*> path) {
    Node* n = &root;
    for (const char* s : path)
        if (!(n = n->state(s))) return nullptr;
    return n;
}
void allow(Node* n, const char* target, const char* priority = "med") {
    size_t at = 0;
    while (at < n->kids.size() && n->kids[at].tag == "expression") at++;
    n->kids.insert(n->kids.begin() + (long)at, make((std::string("transition target=") + target + " priority=" + priority).c_str()));
}
int scrape(Node& n, const char* strength) {
    int found = 0;
    for (Node& k : n.kids) {
        if (k.tag == "condition" && k.get("intent") == "ManualBrake") {
            std::string mask = k.get("mask");
            k = make((std::string("condition name=HasIntent intent=Manual ") + strength + (mask.empty() ? "" : " mask=" + mask)).c_str());
            found++;
        } else if (k.tag == "behaviour" && k.get("intent") == "ManualBrake") {
            k = make("behaviour name=AttachIntent intent=Manual attr=manualbrake");
        }
        found += scrape(k, strength);
    }
    return found;
}
// Conditions `name` with `key`=`from` anywhere below n get `to`.
int retime(Node& n, const char* name, const char* key, const char* from, const char* to) {
    int found = 0;
    for (Node& k : n.kids) {
        if (k.tag == "condition" && k.get("name") == name && k.get(key) == from) {
            set(k, key, to);
            found++;
        }
        found += retime(k, name, key, from, to);
    }
    return found;
}
// Every animation started below n plays at `speed`.
int faster(Node& n, const char* speed) {
    int found = 0;
    for (Node& k : n.kids) {
        if (k.tag == "behaviour" && k.get("name") == "PlayAnimation") {
            set(k, "playBackSpeed", speed);
            found++;
        }
        found += faster(k, speed);
    }
    return found;
}
// The last part of a trick lands when the board does, not when its animation ends.
int land_at_once(Node& n) {
    int found = 0;
    const std::string& name = n.get("name");
    bool last = name == "Out1" || name == "TrickOut";
    for (const Node& k : n.kids)
        if (last && k.tag == "transition" && k.get("target") == "Land") {
            allow(&n, "Land");
            found++;
            break;
        }
    for (Node& k : n.kids)
        if (k.tag == "state") found += land_at_once(k);
    return found;
}

// Waits between riding, pushing, braking, sliding and landing: the original
// holds the next move back until an animation has ended.
bool patch_waits(Node& root) {
    const char* kPush = "OnBoard.OnGround.RidingIdle.Riding.Turning.Push";
    const char* kGrab = "OnBoard.OnGround.RidingIdle.Riding.Turning.Grabbing";
    const char* kBrake = "OnBoard.OnGround.RidingIdle.Riding.Brake";
    Node* land = find(root, {"OnBoard", "Land"});
    Node* idle = find(root, {"OnBoard", "OnGround", "RidingIdle"});
    Node* riding = idle ? idle->state("Riding") : nullptr;
    Node* turning = riding ? riding->state("Turning") : nullptr;
    Node* bumped = idle ? idle->state("Bumped") : nullptr;
    Node* trick = find(root, {"OnBoard", "Trick"});
    if (!land || !turning || !bumped || !trick) return false;
    Node *brake = riding->state("Brake"), *revert = riding->state("Revert"), *slide = riding->state("Sliding");
    Node *push = turning->state("Push"), *shuffle = turning->state("Switch");
    if (!brake || !revert || !slide || !push || !shuffle) return false;

    for (Node* n : {land, brake, revert}) allow(n, kPush);
    for (Node* n : {land, bumped, revert}) allow(n, kBrake);
    for (Node* n : {land, bumped, brake}) allow(n, kGrab);
    allow(brake, "OnBoard.OnGround.RidingIdle.Riding.Revert", "high");  // (a tap on the brake)
    for (const char* s : {"Moving", "Stationary"}) {
        Node* into = find(*brake, {s, "Into"});
        if (!into || !find(*brake, {s, "Out"})) return false;
        allow(into, "Out");
        if (!retime(*brake->state(s)->state("Out"), "WillExpire", "InTime", "0.1", "0.25")) return false;
    }
    Node *start = push->state("PushStart"), *fakie = push->state("PushFromFakie");
    if (!start || !fakie || !faster(*start, "1.5") || !faster(*fakie, "2.0") || !faster(*shuffle, "1.5")) return false;
    if (!retime(*shuffle, "WillExpire", "InTime", "0.075", "0.75")) return false;  // (as for the other foot)
    if (!retime(*slide, "InParentStateForTime", "greater", "0.3", "0.1")) return false;
    return land_at_once(*trick) > 0;
}
bool patch_responsive_motion(Node& root) {
    Node* land = find(root, {"OnBoard", "Land"});
    Node* idle = find(root, {"OnBoard", "OnGround", "RidingIdle"});
    Node* riding = idle ? idle->state("Riding") : nullptr;
    Node* turning = riding ? riding->state("Turning") : nullptr;
    if (!land || !turning) return false;
    Node* trick[] = {idle->state("Random"), idle->state("Bumped"), riding->state("Brake"), riding->state("Revert"), turning->state("Switch"),
                     turning->state("Manual")};  // (a manual only listed its own end's tricks)
    Node* manual[] = {land, idle->state("Bumped"), riding->state("Brake"), riding->state("Revert"), turning->state("Push"),
                      turning->state("Switch"), turning->state("Anticipation"), turning->state("AnticOut")};
    for (Node* n : trick) if (!n) return false;
    for (Node* n : manual) if (!n) return false;
    // The tail (nose) scraping on the ground in a manual: the motion exists, but
    // waits for an intent (ManualBrake) that nothing in the game creates. It starts
    // on a manual at full strength instead (host_input.cpp: stick at the edge).
    Node* tail = turning->state("Manual")->state("TailManual");
    Node* nose = turning->state("Manual")->state("NoseManual");
    if (!tail || !nose) return false;
    if (!scrape(*tail, "less=-0.95") || !scrape(*nose, "greater=0.95")) return false;
    // (While pushing with the stick to the side, a powerslide would win.)
    for (Node* n : manual)
        allow(n, "OnBoard.OnGround.RidingIdle.Riding.Turning.Manual", n == turning->state("Push") ? "high" : "med");
    for (Node* n : trick) allow(n, "Trick");
    return patch_waits(root);
}
// "transition target=WipeOut" for a board in mid-flip, after `after` seconds in
// the trick (it touches the ground at the start).
Node flip_fall(const char* after) {
    return make("transition target=WipeOut priority=high",
                {make("expression op=and",
                      {make((std::string("condition name=InParentStateForTime greater=") + after).c_str()),
                       make("expression op=or", {make("expression op=not", {make("condition name=PhysFilteredState state=air")}),
                                                 make("condition name=TrucksOrDeckInContact")})})});
}
void add_flip_falls(Node& n, bool flip) {
    for (const Node& k : n.kids) flip |= k.tag == "behaviour" && k.get("attName") == "FlipTrick";
    const std::string& name = n.get("name");
    if (flip && n.tag == "state" && (name == "LeftGround" || name == "TrickCyc1")) {
        size_t at = 0;
        while (at < n.kids.size() && n.kids[at].tag == "expression") at++;
        n.kids.insert(n.kids.begin() + (long)at, flip_fall(name == "LeftGround" ? "0.13" : "0.05"));
    }
    for (Node& k : n.kids)
        if (k.tag == "state") add_flip_falls(k, flip);
}
bool patch_flip_falls(Node& root, bool late_flips) {
    Node* trick = find(root, {"OnBoard", "Trick"});
    if (!trick) return false;
    add_flip_falls(*trick, false);
    if (!late_flips) return true;
    Node* late = find(root, {"OnBoard", "InAir", "LateFlips"});
    if (!late) return false;
    for (Node& s : late->kids)
        if (Node* in = s.state("In")) in->kids.insert(in->kids.begin(), flip_fall("0.05"));
    return true;
}
bool patch_responsive_action(Node& root) {
    for (const char* s : {"Brake", "BrakeMongo"}) {
        Node* n = find(root, {"OnBoardGeneral", "OnBoard", "OnGround", s});
        if (!n) return false;
        allow(n, "Trick");
    }
    return true;
}

bool ends_with(const std::string& s, const char* suf) {
    size_t n = strlen(suf);
    return s.size() >= n && !s.compare(s.size() - n, n, suf);
}

}  // namespace

bool patch(const std::string& path, std::vector<uint8_t>& data, const Options& opt) {
    bool action = ends_with(path, "/ActionGraph_OnBoard.stategraph"), motion = ends_with(path, "/MotionGraph_OnBoard.stategraph");
    if (!action && !motion) return false;
    Reader r{data.data(), data.data() + data.size()};
    Node root = r.node();
    std::vector<uint8_t> same;
    write(same, root);
    bool ok = r.ok && same == data;
    if (opt.late_flips) ok = ok && (action ? patch_action(root) : patch_motion(root));
    if (opt.responsive) ok = ok && (action ? patch_responsive_action(root) : patch_responsive_motion(root));
    if (opt.flip_falls && motion) ok = ok && patch_flip_falls(root, opt.late_flips);
    if (!ok) {
        LOG_WARN("disc: %s is not as expected, left unchanged", path.c_str());
        return false;
    }
    data.clear();
    write(data, root);
    return true;
}

}  // namespace stategraph
