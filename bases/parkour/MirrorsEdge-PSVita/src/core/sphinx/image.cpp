#include "image.h"

#include <utility>

namespace amr::sphinx {
namespace {

template<class T>
size_t bytes(const std::vector<T>& table) {
    return table.capacity() * sizeof(T);
}

char ascii_lower(char c) {
    return c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c;
}

bool equal_name(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (ascii_lower(a[i]) != ascii_lower(b[i])) return false;
    return true;
}

}  // namespace

Image::Image(Tables tables) : tables_(std::move(tables)) {
    auto trim = [](auto&... table) { (table.shrink_to_fit(), ...); };
    trim(tables_.text, tables_.assets, tables_.fields, tables_.values,
         tables_.records, tables_.actions, tables_.conditions, tables_.targets,
         tables_.animations, tables_.approaches, tables_.waits, tables_.slots,
         tables_.packages, tables_.package_lists, tables_.pawns);
}

std::string_view Image::text(Id id) const {
    return id < tables_.text.size() ? std::string_view(tables_.text.data() + id) : std::string_view{};
}

bool Image::matches(Id record, std::string_view package, uint32_t export_number) const {
    if (record >= tables_.records.size()) return false;
    const Id asset = tables_.records[record].asset;
    if (asset >= tables_.assets.size()) return false;
    const auto& key = tables_.assets[asset];
    return key.export_number == export_number && equal_name(text(key.package), package);
}

Id Image::find_pawn(std::string_view package, uint32_t export_number) const {
    for (Id i = 0; i < tables_.pawns.size(); ++i)
        if (matches(tables_.pawns[i].record, package, export_number)) return i;
    return invalid_id;
}

Id Image::find_package(std::string_view package, uint32_t export_number) const {
    for (Id i = 0; i < tables_.packages.size(); ++i)
        if (matches(tables_.packages[i].record, package, export_number)) return i;
    return invalid_id;
}

bool Image::same_name(Id a, Id b) const {
    return a == b || equal_name(text(a), text(b));
}

Id Image::find_record(Id asset) const {
    for (Id i = 0; i < tables_.records.size(); ++i)
        if (tables_.records[i].asset == asset) return i;
    return invalid_id;
}

const Field* Image::find_field(Range fields, std::string_view name) const {
    if (fields.first > tables_.fields.size() || fields.count > tables_.fields.size() - fields.first)
        return nullptr;
    for (Id i = fields.first; i < fields.first + fields.count; ++i)
        if (equal_name(text(tables_.fields[i].name), name)) return &tables_.fields[i];
    return nullptr;
}

size_t Image::bytes() const {
    const auto& t = tables_;
    return sizeof(*this) + sphinx::bytes(t.text) + sphinx::bytes(t.assets) + sphinx::bytes(t.fields)
        + sphinx::bytes(t.values) + sphinx::bytes(t.records) + sphinx::bytes(t.actions)
        + sphinx::bytes(t.conditions) + sphinx::bytes(t.targets) + sphinx::bytes(t.animations)
        + sphinx::bytes(t.attachments) + sphinx::bytes(t.approaches) + sphinx::bytes(t.waits) + sphinx::bytes(t.slots)
        + sphinx::bytes(t.packages) + sphinx::bytes(t.package_lists) + sphinx::bytes(t.pawns);
}

}  // namespace amr::sphinx
