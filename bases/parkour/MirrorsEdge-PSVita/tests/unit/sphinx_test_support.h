#pragma once

#include <utility>

#include "core/sphinx/runner.h"

namespace amr::sphinx::test {

inline constexpr Handle owner{7, 42};

inline Action op(Opcode opcode, Id operand = 0, int32_t arg = 0, uint8_t flags = 0) {
    Action action;
    action.opcode = opcode;
    action.operand.first = operand;
    action.argument = arg;
    action.flags = flags;
    return action;
}

inline std::shared_ptr<const Image> tape(std::vector<Action> actions, Image::Tables tables = {}) {
    for (Id i = 0; i < actions.size(); ++i) tables.slots.push_back(i);
    tables.packages.push_back({invalid_id, 0, {0, uint32_t(actions.size())}});
    tables.package_lists = {0};
    tables.pawns.push_back({invalid_id, 0, {0, 1}, {}});
    tables.actions = std::move(actions);
    return std::make_shared<const Image>(std::move(tables));
}

}  // namespace amr::sphinx::test
