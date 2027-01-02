// A script of a few words on a list of our machine: cases_script.py.
#include <cstring>
#include <memory>
#include <vector>

#include "core/script.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
struct Words {
    Bench& b;
    Object* holder;  // not `self`: the bench would see its list change
    Property *list, *inner, *field;
    Struct* type;
    std::vector<uint8_t> code;

    explicit Words(Bench& bench) : b(bench) {
        holder = b.vm.new_object(b.object("self")->cls, nullptr, names().make("ListHolder"));
        list = b.world.prop_of(holder, "RandomInfo");
        inner = prop_inner(list);
        type = prop_struct_type(inner);
        field = type->find_prop(names().make("Chance"));
    }
    void word(uint8_t w) { code.push_back(w); }
    void operand(const Object* o) {
        const size_t at = code.size();
        code.resize(at + Linker::kScriptPtrSize);
        std::memcpy(code.data() + at, &o->id, 4);
    }
    void number(uint32_t v) {
        word(EX_IntConst);
        for (int k = 0; k < 4; ++k) word(uint8_t(v >> 8 * k));
    }
    void element() {
        word(EX_DynArrayElement);
        number(b.loose("index"));
        word(EX_InstanceVariable);
        operand(list);
    }
    void member() {
        word(EX_StructMember);
        operand(field);
        operand(type);
        word(0);
        word(uint8_t(b.loose("written")));
        element();
    }
    ScriptArray& elements() { return *reinterpret_cast<ScriptArray*>(holder->props + list->offset); }
    uint32_t& chance(uint8_t* element) { return *reinterpret_cast<uint32_t*>(element + field->offset); }

    // `inside`: the word gives the number of an element, else the element.
    void run(bool inside, bool read) {
        auto& all = elements();
        prop_destroy(list, holder->props + list->offset);
        all = {};
        array_resize(all, int32_t(b.loose("count")), inner->elem_size);
        const auto at = [&](int n) { return static_cast<uint8_t*>(all.data) + n * inner->elem_size; };
        for (int n = 0; n < all.num; ++n) chance(at(n)) = uint32_t(100 + n);
        std::vector<uint8_t> result(size_t(inner->elem_size), inside ? 0 : 0x5A);
        Frame frame;
        frame.object = holder;
        frame.code = code.data();
        frame.code_size = int32_t(code.size());
        b.vm.log().clear();
        b.vm.prop_addr = nullptr;
        b.vm.step(frame, holder, read ? result.data() : nullptr);
        b.loose("told") = uint32_t(b.vm.log().size());
        b.loose("after") = uint32_t(all.num);
        const auto* found = b.vm.prop_addr;
        b.loose("found") = found ? uint32_t((found - at(0) - (inside ? field->offset : 0)) / inner->elem_size + 1) : 0;
        uint32_t numbers = 0;
        for (int n = 0; n < all.num; ++n) numbers = numbers * 31 + chance(at(n));
        b.loose("numbers") = numbers;
        if (inside) std::memcpy(&b.loose("value"), result.data(), 4);
        else b.loose("value") = chance(result.data());
    }
};

pcbench::Maker words(void (*go)(Words&)) {
    return [go](Bench& b) {
        return [go, w = std::make_shared<Words>(b)] {
            w->code.clear();
            go(*w);
        };
    };
}

const pcbench::Register list_element("list_element", words([](Words& w) { w.element(); w.run(false, w.b.loose("read") != 0); }));
const pcbench::Register member_place("member_place", words([](Words& w) { w.member(); w.run(true, false); }));
const pcbench::Register member_read("member_read", words([](Words& w) { w.member(); w.run(true, true); }));
const pcbench::Register member_written("member_written", words([](Words& w) { w.word(EX_Let); w.member(); w.number(77); w.run(true, false); }));
}  // namespace
