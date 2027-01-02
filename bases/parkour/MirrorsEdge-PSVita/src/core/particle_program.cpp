#include "particle_program.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <string_view>
#include <type_traits>

#include "particle_life.h"
#include "particle_look.h"
#include "particle_source.h"

namespace amr::particles {
namespace {

float lerp(float a, float b, float t) { return a + (b - a) * t; }

// Both readers below present the same tagged fields: Cooked walks APT1 value
// lists (override block first, then the class default block), Reflected walks
// the instantiated objects.
struct Cooked {
    const apt::Image* image = nullptr;
    Reader value;
    uint32_t block = 0;
    Reader fields{};
    bool has_fields = false;

    Cooked field(const char* name) const {
        if (block) {
            Reader item = image->parameter(block, name);
            if (item.ok() && item.remaining() && item.u32()) return {image, item};
        }
        if (!has_fields) return {image, {}};
        Reader r = fields;
        const uint32_t count = r.u32();
        for (uint32_t i = 0; i < count && r.ok(); ++i) {
            const bool match = image->string(r.u32()) == name;
            const uint32_t dim = r.u32();
            if (match && dim) return {image, r};
            for (uint32_t j = 0; j < dim; ++j) skip(r);
        }
        return {image, {}};
    }
    static void skip(Reader& r) {
        switch (PropKind(r.u8())) {
        case PropKind::Byte: case PropKind::Bool: r.skip(1); break;
        case PropKind::Int: case PropKind::Float: case PropKind::Name: case PropKind::Str:
            r.skip(4); break;
        case PropKind::Object: case PropKind::Class: case PropKind::Component:
            r.skip(8); break;
        case PropKind::Struct: {
            r.skip(4);
            if (r.u8()) r.skip(20);
            skip_fields(r);
            break;
        }
        case PropKind::Array: {
            const uint32_t count = r.u32();
            for (uint32_t i = 0; i < count && r.ok(); ++i) skip(r);
            break;
        }
        default: r.fail(); break;
        }
    }
    static void skip_fields(Reader& r) {
        const uint32_t count = r.u32();
        for (uint32_t i = 0; i < count && r.ok(); ++i) {
            r.skip(4);
            const uint32_t dim = r.u32();
            for (uint32_t j = 0; j < dim && r.ok(); ++j) skip(r);
        }
    }
    template<class T> T as(PropKind kind, T fallback = {}) const {
        Reader r = value;
        if (!r.remaining() || PropKind(r.u8()) != kind) return fallback;
        switch (kind) {
        case PropKind::Float: return T(r.f32());
        case PropKind::Int: return T(r.i32());
        case PropKind::Bool: case PropKind::Byte: return T(r.u8());
        default: return fallback;
        }
    }
    bool flag(bool fallback = false) const { return as<uint8_t>(PropKind::Bool, fallback) != 0; }
    Name name() const {
        Reader r = value;
        if (!r.remaining() || PropKind(r.u8()) != PropKind::Name) return {};
        return names().make(image->string(r.u32()));
    }
    std::string name_key() const {
        Reader r = value;
        if (!r.remaining() || PropKind(r.u8()) != PropKind::Name) return {};
        return NameTable::lower(image->string(r.u32()));
    }
    std::string object_path() const {
        Reader r = value;
        if (!r.remaining()) return {};
        const auto kind = PropKind(r.u8());
        if (kind != PropKind::Object && kind != PropKind::Component) return {};
        r.u32();
        return image->string(r.u32());
    }
    Cooked structure() const {
        Reader r = value;
        if (!r.remaining() || PropKind(r.u8()) != PropKind::Struct) return {image, {}};
        r.skip(4);
        if (r.u8()) r.skip(20);
        return {image, {}, 0, r, true};
    }
    size_t count() const { return 0; }  // not worth a second look at the bytes
    template<class F> void each(F visit) const {
        Reader r = value;
        if (!r.remaining() || PropKind(r.u8()) != PropKind::Array) return;
        const uint32_t count = r.u32();
        for (uint32_t i = 0; i < count && r.ok(); ++i) {
            visit(Cooked{image, r});
            skip(r);
        }
    }
};

// The class name of a module or a distribution, without a copy. No class that this file knows has a number in its name.
std::string_view type_text(const Object* object) {
    if (!object || !object->cls) return {};
    const Name name = object->cls->name;
    return name.number || name.index >= names().size() ? std::string_view() : names().view(name.index);
}

struct Reflected : apt::Value {
    Reflected(apt::Value value = {}) : apt::Value(value) {}
    Reflected field(const char* key) const { return apt::Value::field(key); }
    Name name() const { return as<Name>(PropKind::Name); }
    std::string name_key() const { return NameTable::lower(names().str(name())); }
    std::string object_path() const { return object() ? object()->path() : std::string(); }
    Reflected structure() const { return *this; }
    size_t count() const { return size_t(std::max(array().num, 0)); }
    template<class F> void each(F visit) const {
        for (int i = 0; i < array().num; ++i) visit(Reflected{element(i)});
    }
};

// What the clock side has just read of a module, for the picture side of the same module.
struct KeptRaw {
    const char* name;
    Distribution value;
};

struct ObjectFields {
    const Object* object = nullptr;
    std::vector<KeptRaw>* kept = nullptr;
    Reflected field(const char* key) const { return apt::property(object, key); }
};

template<class V> float number(const V& value, const char* field, float def = 0) {
    return value.field(field).template as<float>(PropKind::Float, def);
}
template<class V> int32_t integer(const V& value, const char* field, int32_t def = 0) {
    return value.field(field).template as<int32_t>(PropKind::Int, def);
}
template<class V> uint8_t byte(const V& value, const char* field, uint8_t def = 0) {
    return value.field(field).template as<uint8_t>(PropKind::Byte, def);
}
template<class V> bool flag(const V& value, const char* field, bool def = false) {
    return value.field(field).flag(def);
}
template<class V> Vec3 vector(const V& data) {
    const auto v = data.structure();
    return {number(v, "X"), number(v, "Y"), number(v, "Z")};
}

template<class V> void curve(std::vector<CurvePoint>* out, const V& interp, bool is_vector) {
    const int axes = is_vector ? 3 : 1;
    const auto points = interp.structure().field("Points");
    for (int axis = 0; axis < axes; ++axis) out[axis].reserve(points.count());
    points.each([&](const auto& entry) {
        const auto p = entry.structure();
        CurvePoint point;
        point.in = number(p, "InVal");
        point.mode = byte(p, "InterpMode");
        Vec3 o, a, l;
        if (is_vector) {
            o = vector(p.field("OutVal"));
            a = vector(p.field("ArriveTangent"));
            l = vector(p.field("LeaveTangent"));
        } else {
            o.x = number(p, "OutVal");
            a.x = number(p, "ArriveTangent");
            l.x = number(p, "LeaveTangent");
        }
        for (int axis = 0; axis < axes; ++axis) {
            point.out = o.component(axis), point.arrive = a.component(axis), point.leave = l.component(axis);
            out[axis].push_back(point);
        }
    });
}

// InterpCurveVector2D or InterpCurveTwoVectors: each point holds both ends of the range.
template<class V> void range_curve(Distribution& d, const V& interp) {
    std::vector<CurvePoint> high[3];
    interp.structure().field("Points").each([&](const auto& entry) {
        const auto p = entry.structure();
        for (int end = 0; end < 2; ++end) {
            Vec3 v[3];
            static constexpr const char* ends[2][2] = {{"X","Y"},{"v1","v2"}};
            static constexpr const char* parts[] = {"OutVal","ArriveTangent","LeaveTangent"};
            for (int k = 0; k < 3; ++k) {
                const auto pair = p.field(parts[k]).structure();
                v[k] = d.vector ? vector(pair.field(ends[1][end])) : Vec3{number(pair,ends[0][end]),0,0};
            }
            for (int axis = 0; axis < (d.vector ? 3 : 1); ++axis) {
                CurvePoint point;
                point.in = number(p, "InVal");
                point.mode = byte(p, "InterpMode");
                point.out = v[0].component(axis); point.arrive = v[1].component(axis); point.leave = v[2].component(axis);
                (end ? high : d.curve)[axis].push_back(point);
            }
        }
    });
    for (int axis = 0; axis < 3; ++axis)
        d.curve[axis].insert(d.curve[axis].end(), high[axis].begin(), high[axis].end());
}

// The distribution object that survived the cook. Unknown classes leave the
// source Missing, which the completion classifier reports.
template<class V> void source(Distribution& d, std::string_view type, const V& fields, bool visual) {
    if (type.empty()) return;
    if (type == "DistributionFloatParticleParameter") {
        d.source = Distribution::Source::Parameter;
        if (visual) d.parameter_key = fields.field("ParameterName").name_key();
        else d.parameter = fields.field("ParameterName").name();
        d.parameter_mode = byte(fields, "ParamMode");
        d.input_min = number(fields, "MinInput");
        d.input_max = number(fields, "MaxInput", 1);
        d.output_min = number(fields, "MinOutput");
        d.output_max = number(fields, "MaxOutput", 1);
        d.a.x = number(fields, "Constant");
    } else if (type == "DistributionVectorParticleParameter") {
        d.source = Distribution::Source::Parameter;
        if (visual) d.parameter_key = fields.field("ParameterName").name_key();
        else d.parameter = fields.field("ParameterName").name();
        d.a = vector(fields.field("Constant"));
        auto range = std::make_shared<Distribution::VectorRange>();
        range->input_min = vector(fields.field("MinInput"));
        range->input_max = vector(fields.field("MaxInput"));
        range->output_min = vector(fields.field("MinOutput"));
        range->output_max = vector(fields.field("MaxOutput"));
        if constexpr (std::is_same_v<V, ObjectFields>) {
            const auto modes = apt::property(fields.object, "ParamModes");
            for (int axis = 0; axis < 3 && modes.property && modes.data; ++axis)
                range->mode[size_t(axis)] = modes.data[axis * modes.property->elem_size];
        }
        d.range = std::move(range);
    } else if (type == "DistributionFloatConstant" || type == "DistributionVectorConstant") {
        d.source = Distribution::Source::Constant;
        d.a = d.vector ? vector(fields.field("Constant")) : Vec3{number(fields, "Constant"), 0, 0};
    } else if (type == "DistributionFloatUniform" || type == "DistributionVectorUniform") {
        d.source = Distribution::Source::Uniform;
        d.a = d.vector ? vector(fields.field("Min")) : Vec3{number(fields, "Min"), 0, 0};
        d.b = d.vector ? vector(fields.field("Max")) : Vec3{number(fields, "Max"), 0, 0};
    } else if (type == "DistributionFloatConstantCurve" || type == "DistributionVectorConstantCurve") {
        d.source = Distribution::Source::ConstantCurve;
        curve(d.curve, fields.field("ConstantCurve"), d.vector);
    } else if (visual && (type == "DistributionFloatUniformCurve" || type == "DistributionVectorUniformCurve")) {
        // The lifecycle does not read these two yet: they would move its random stream.
        d.source = Distribution::Source::UniformCurve;
        range_curve(d, fields.field("ConstantCurve"));
    }
    if (visual && d.vector) {
        if (type != "DistributionVectorUniformCurve") d.locked = byte(fields, "LockedAxes");
        d.extremes = flag(fields, "bUseExtremes");
    }
}

// tangents_of_key: the tangents are for one key distance, IMT_UseBrokenTangentEval of the PC (0x007b505f).
float curve_eval(const CurvePoint* points, size_t n, float in, bool tangents_of_key = false) {
    if (!n) return 0;
    if (n < 2 || in <= points[0].in) return points[0].out;
    if (in >= points[n - 1].in) return points[n - 1].out;
    size_t i = 1;
    while (i < n && !(in < points[i].in)) ++i;
    const CurvePoint& p0 = points[i - 1];
    const CurvePoint& p1 = points[i];
    const float diff = p1.in - p0.in;
    constexpr uint8_t kConstant = 2, kLinear = 0;
    if (!(diff > 0) || p0.mode == kConstant) return p0.out;
    const float alpha = (in - p0.in) / diff;
    if (p0.mode == kLinear) return lerp(p0.out, p1.out, alpha);
    const float a2 = alpha * alpha, a3 = a2 * alpha, length = tangents_of_key ? 1.f : diff;
    return ((2 * a3) - (3 * a2) + 1) * p0.out + (a3 - (2 * a2) + alpha) * (p0.leave * length) +
           (a3 - a2) * (p1.arrive * length) + ((-2 * a3) + (3 * a2)) * p1.out;
}
float curve_eval(const std::vector<CurvePoint>& points, float in) { return curve_eval(points.data(), points.size(), in); }

Vec3 lock_axes(Vec3 v, unsigned mode) {
    if (mode == 1 || mode == 4) v.y = v.x;
    if (mode == 2 || mode == 4) v.z = v.x;
    if (mode == 3) v.z = v.y;
    return v;
}
bool axis_locked(unsigned mode, unsigned axis) {
    return axis == 1 ? mode == 1 || mode == 4 : axis == 2 && mode >= 2;
}

// The table that the PC makes of a distribution object, float 0x01169b70 and vector 0x01169f70. It then asks the table alone.
void bake(Distribution& d, const Object* object) {
    using Source = Distribution::Source;
    if (d.source == Source::Missing || d.source == Source::Parameter || d.source == Source::Table) return;
    const unsigned dimension = d.vector ? 3 : 1;
    const bool pair = d.source == Source::Uniform || d.source == Source::UniformCurve;
    size_t keys = pair && d.source == Source::UniformCurve ? d.curve[0].size() / 2 : d.curve[0].size();
    if (d.source == Source::Constant || d.source == Source::Uniform) keys = 0;
    const float start = keys ? d.curve[0][0].in : 0.f;
    const float range = keys ? d.curve[0][keys - 1].in - start : 0.f;
    // Two entries for a straight line and for a range under .05, else 20 for each second, up to 100.
    int entries = 2;
    float step = range;
    if (!(keys == 2 && d.curve[0][0].mode == 0) && !(range < .05f)) {
        entries = std::min(int(double(range) * 20.0), 99) + 1;
        step = entries > 1 ? float(double(range) / (entries - 1)) : 0.f;
    }
    Vec3 low = d.a;
    if (d.source == Source::Uniform && d.vector) {  // 0x00de1830: the low end may be that of the high end
        const auto mirror = apt::property(object, "MirrorFlags");
        for (int axis = 0; axis < 3 && mirror.property && mirror.data; ++axis) {
            const uint8_t how = mirror.data[axis * mirror.property->elem_size];
            if (how == 0) low.component(axis) = d.b.component(axis);
            else if (how == 2) low.component(axis) = -d.b.component(axis);
        }
    }
    const uint8_t locked = pair && d.vector ? byte(ObjectFields{object}, "LockedAxes") : d.locked;
    const bool broken = keys && byte(ObjectFields{object}.field("ConstantCurve").structure(), "InterpMethod") == 1;
    const auto at = [&](float time, bool second) -> Vec3 {
        if (d.source == Source::Constant) return d.a;
        if (d.source == Source::Uniform) return second ? d.b : low;
        Vec3 v{};
        for (unsigned axis = 0; axis < dimension; ++axis)
            v.component(axis) = curve_eval(d.curve[axis].data() + (second ? keys : 0), keys, time, broken);
        return v;
    };
    std::vector<float> table{0.f, 0.f};
    for (int i = 0; i < entries; ++i)
        for (int second = 0; second <= int(pair); ++second) {
            Vec3 v = at(float(i) * step + start, second != 0);
            if (d.vector) v = lock_axes(v, locked);
            for (unsigned axis = 0; axis < dimension; ++axis) table.push_back(v.component(axis));
        }
    d.op = !pair ? 1 : d.extremes ? 3 : 2;
    d.chunk = uint8_t(dimension * (pair ? 2 : 1));
    d.type = 0;
    d.time_scale = step != 0.f ? 1.f / step : 0.f;
    d.start_time = start;
    d.lookup = std::move(table);
    d.source = Source::Table;
    for (auto& c : d.curve) c.clear();
    d.a = d.b = {};
    d.locked = 0;
    d.extremes = false;
}

void finish_table(Distribution& d) {
    if (d.source != Distribution::Source::Missing || d.lookup.size() < 3) return;
    const uint8_t dimension = d.vector ? 3 : 1;
    if (!d.op || !d.chunk || d.lookup.size() < size_t(2 + d.chunk)) return;
    if (d.op >= 2 && d.chunk < 2 * dimension) return;
    if (d.op > 3) return;
    d.source = Distribution::Source::Table;
}

Distribution distribution(const Cooked& field, bool visual) {
    Distribution d;
    Reader r = field.value;
    if (!r.remaining() || PropKind(r.u8()) != PropKind::Struct) return d;
    d.vector = field.image->string(r.u32()) == "RawDistributionVector";
    if (!r.u8()) return d;
    Reader table = field.image->record(apt::Tables, r.u32());
    if (table.remaining()) {
        const uint32_t count = table.u32();
        for (uint32_t i = 0; i < count && table.ok(); ++i) d.lookup.push_back(table.f32());
    }
    d.type = r.u8();
    d.op = r.u8();
    r.u8();
    d.chunk = r.u8();
    d.time_scale = r.f32();
    d.start_time = r.f32();
    // Packs of the other game that were cooked while the loader lost the inherited members: a baked table without its
    // operation and chunk size. Its first sample stood for the whole table.
    if (!d.op && d.lookup.size() >= 3) {
        d.op = 1;
        d.chunk = d.vector ? 3 : 1;
    }
    const auto type = field.image->string(r.u32());
    if (visual) {
        d.visual_table = true;
        // A table without an operation was never marked as baked: the object, when it is there, decides.
        if (d.op || type.empty()) finish_table(d);
    }
    if (d.source == Distribution::Source::Missing)
        source(d, type, Cooked{field.image, {}, 0, r, true}, visual);
    finish_table(d);
    return d;
}

// The places of the fields of FRawDistributionFloat and Vector. Found again for each emitter, so no freed struct can be met.
struct RawPlaces {
    static constexpr const char* names[] = {"LookupTable", "Type", "Op", "LookupTableChunkSize", "LookupTableTimeScale",
                                            "LookupTableStartTime", "Distribution"};
    const Struct* type = nullptr;
    bool vector = false;
    const Property* at[7]{};
    static RawPlaces kept[2];
    static const RawPlaces& of(const Struct* type) {
        for (auto& p : kept) if (p.type == type) return p;
        auto& p = kept[kept[0].type ? 1 : 0];
        p.type = type;
        Name vector;
        p.vector = apt::existing_name("RawDistributionVector", &vector) && type->name == vector;
        for (size_t i = 0; i < 7; ++i) p.at[i] = apt::find_property(type, names[i]);
        return p;
    }
};
RawPlaces RawPlaces::kept[2];

Distribution distribution(const Reflected& field, bool visual) {
    Distribution d;
    const auto* structure = field.property ? prop_struct_type(field.property) : nullptr;
    if (!structure) return d;
    const auto& places = RawPlaces::of(structure);
    const auto part = [&](size_t i) {
        const auto* p = places.at[i];
        return Reflected{apt::Value{p, p && field.data ? field.data + p->offset : nullptr}};
    };
    d.vector = places.vector;
    const Reflected table = part(0);
    const ScriptArray list = table.array();
    const auto* number = list.data && list.num > 0 ? prop_inner(table.property) : nullptr;
    if (number && number->pk == PropKind::Float && prop_element_stride(number) == int(sizeof(float))) {
        d.lookup.resize(size_t(list.num));
        std::memcpy(d.lookup.data(), list.data, d.lookup.size() * sizeof(float));
    } else table.each([&](const Reflected& v) { d.lookup.push_back(v.as<float>(PropKind::Float)); });
    d.type = part(1).as<uint8_t>(PropKind::Byte);
    d.op = part(2).as<uint8_t>(PropKind::Byte);
    d.chunk = part(3).as<uint8_t>(PropKind::Byte);
    d.time_scale = part(4).as<float>(PropKind::Float);
    d.start_time = part(5).as<float>(PropKind::Float);
    const auto* object = part(6).object();
    if (visual) {
        d.visual_table = true;
        if (d.op || !object) finish_table(d); // as above
    }
    if (d.source == Distribution::Source::Missing)
        source(d, type_text(object), ObjectFields{object}, visual);
    finish_table(d);
    if (visual && object && object->package && object->package->summary().is_me()) {
        std::vector<float> stored = std::move(d.lookup);
        const float time_scale = d.time_scale, start_time = d.start_time;
        bake(d, object);
        // The PC makes a table again only for an object that is dirty (0x01169eb0), and a cooked one never is.
        // The package leaves out the operation when it is that of the class, so the object still gives it.
        if (d.source != Distribution::Source::Table) {
            d.lookup.clear();
        } else if (stored.size() >= 2u + d.chunk && (stored.size() - 2) % d.chunk == 0) {
            d.lookup = std::move(stored);
            d.time_scale = time_scale;
            d.start_time = start_time;
        }
    }
    return d;
}

// The picture side of a distribution that the clock side has read: a valid table comes first there, and the name of a
// parameter is kept as text.
Distribution seen(Distribution d) {
    d.visual_table = true;
    const auto object = d.source;
    if (object == Distribution::Source::Missing || object == Distribution::Source::Table) return d;
    d.source = Distribution::Source::Missing;
    finish_table(d);
    if (d.source == Distribution::Source::Missing) {
        d.source = object;
        if (object == Distribution::Source::Parameter) {
            d.parameter_key = NameTable::lower(names().str(d.parameter));
            d.parameter = {};
        }
        return d;
    }
    Distribution table;
    table.source = d.source;
    table.vector = d.vector;
    table.lookup = std::move(d.lookup);
    table.op = d.op;
    table.chunk = d.chunk;
    table.type = d.type;
    table.time_scale = d.time_scale;
    table.start_time = d.start_time;
    table.visual_table = true;
    return table;
}

Distribution raw_of(const Cooked& fields, const char* name, bool visual) { return distribution(fields.field(name), visual); }

Distribution raw_of(const ObjectFields& fields, const char* name, bool visual) {
    const auto* package = fields.object ? fields.object->package : nullptr;
    if (fields.kept && visual && !(package && package->summary().is_me()))
        for (auto& k : *fields.kept)
            if (k.name == name) {
                k.name = nullptr;
                return seen(std::move(k.value));
            }
    Distribution d = distribution(fields.field(name), visual);
    if (fields.kept && !visual) fields.kept->push_back({name, d});
    return d;
}

bool is(std::string_view type, std::string_view base) {
    constexpr std::string_view seeded = "_Seeded";
    return type.substr(0, base.size()) == base &&
           (type.size() == base.size() || type.substr(base.size()) == seeded);
}

template<class V> bool appearance(Module& m, std::string_view type, const V& f) {
    auto raw = [&](const char* key) { return raw_of(f, key, true); };
    if (type == "ParticleModuleColorByParameter") {
        m.kind = Kind::ColorParameter;
        m.visual = std::make_shared<VisualModule>();
        m.visual->source_key = f.field("ColorParam").name_key();
        const auto colour = f.field("DefaultColor").structure();
        const auto light = [&](const char* part) { return std::pow(float(byte(colour, part)) / 255.f, 2.2f); };  // PC 0x0115e240
        m.value.a = {light("R"), light("G"), light("B")};
        m.extra.a.x = float(byte(colour, "A")) / 255.f;
    } else if (type == "ParticleModuleAttractorLine") {
        m.kind = Kind::AttractorLine;
        m.value.a = vector(f.field("EndPoint0"));
        m.value.b = vector(f.field("EndPoint1"));
        m.extra = raw("Range");
        m.third = raw("Strength");
    } else if (is(type, "ParticleModuleColor")) {
        m.kind = Kind::Color;
        m.value = raw("StartColor");
        m.extra = raw("StartAlpha");
    } else if (type == "ParticleModuleColorOverLife") {
        m.kind = Kind::ColorLife;
        m.value = raw("ColorOverLife");
        m.extra = raw("AlphaOverLife");
    } else if (type == "ParticleModuleColorScaleOverLife") {
        m.kind = Kind::ColorScale;
        m.value = raw("ColorScaleOverLife");
        m.extra = raw("AlphaScaleOverLife");
        m.flag2 = flag(f, "bEmitterTime");
    } else if (is(type, "ParticleModuleSize")) {
        m.kind = Kind::Size;
        m.value = raw("StartSize");
    } else if (type == "ParticleModuleSizeMultiplyLife" || type == "ParticleModuleSizeScaleByTime") {
        const bool time = type == "ParticleModuleSizeScaleByTime";
        m.kind = time ? Kind::SizeTime : Kind::SizeLife;
        m.value = raw(time ? "SizeScaleByTime" : "LifeMultiplier");
        m.flag1 = flag(f, time ? "bEnableX" : "MultiplyX", true);
        m.flag2 = flag(f, time ? "bEnableY" : "MultiplyY", true);
        m.flag3 = flag(f, time ? "bEnableZ" : "MultiplyZ", true);
    } else if (type == "ParticleModuleSizeMultiplyVelocity") {
        m.kind = Kind::SizeSpeed;
        m.value = raw("VelocityMultiplier");
        m.flag1 = flag(f, "MultiplyX", true);
        m.flag2 = flag(f, "MultiplyY", true);
        m.flag3 = flag(f, "MultiplyZ", true);
    } else if (type == "ParticleModuleSizeScale") {
        m.kind = Kind::SizeScale;
        m.value = raw("SizeScale");
    } else if (is(type, "ParticleModuleRotation")) {
        m.kind = Kind::Rotation;
        m.value = raw("StartRotation");
    } else if (is(type, "ParticleModuleRotationRate")) {
        m.kind = Kind::RotationRate;
        m.value = raw("StartRotationRate");
    } else if (type == "ParticleModuleRotationRateMultiplyLife" || type == "ParticleModuleMeshRotationRateMultiplyLife") {
        m.kind = type == "ParticleModuleRotationRateMultiplyLife" ? Kind::RotationRateLife : Kind::MeshRotationRateLife;
        m.value = raw("LifeMultiplier");
    } else if (is(type, "ParticleModuleMeshRotation")) {
        m.kind = Kind::MeshRotation;
        m.value = raw("StartRotation");
        m.flag1 = flag(f, "bInheritParent");
    } else if (is(type, "ParticleModuleMeshRotationRate")) {
        m.kind = Kind::MeshRotationRate;
        m.value = raw("StartRotationRate");
    } else if (type == "ParticleModuleSubUV") {
        m.kind = Kind::SubUV;
        m.value = raw("SubImageIndex");
        m.flag1 = flag(f, "bUseRealTime");
    } else if (type == "ParticleModuleOrbit") {
        m.kind = Kind::Orbit;
        m.value = raw("OffsetAmount");
        m.extra = raw("RotationAmount");
        m.third = raw("RotationRateAmount");
        m.mode = byte(f, "ChainMode");
        m.visual = std::make_shared<VisualModule>();
        const char* keys[] = {"OffsetOptions", "RotationOptions", "RotationRateOptions"};
        for (size_t i = 0; i < 3; ++i) {
            const auto o = f.field(keys[i]).structure();
            m.visual->orbit_options[i] = uint8_t(flag(o, "bProcessDuringSpawn", true)) |
                uint8_t(flag(o, "bProcessDuringUpdate") << 1) | uint8_t(flag(o, "bUseEmitterTime") << 2);
        }
    } else if (is(type, "ParticleModuleParameterDynamic")) {
        m.kind = Kind::Dynamic;
        m.visual = std::make_shared<VisualModule>();
        f.field("DynamicParams").each([&](const auto& entry) {
            if (m.visual->dynamic.size() == 4) return;
            const auto v = entry.structure();
            m.visual->dynamic.push_back({distribution(v.field("ParamValue"), true),
                byte(v, "ValueMethod"), flag(v, "bUseEmitterTime"),
                flag(v, "bSpawnTimeOnly"), flag(v, "bScaleVelocityByParamValue")});
        });
    } else {
        return false;
    }
    return true;
}

template<class V> void module(Lod& lod, std::string_view type, const V& fields, bool visual) {
    if (!flag(fields, "bEnabled", true)) return;
    if (type == "ParticleModuleOrientationAxisLock") {
        if (visual) lod.visual->lock_axis = byte(fields, "LockAxisFlags");
        return;
    }
    if (type == "ParticleModuleSubUVDirect") {  // PC 0x00d77040 sets bDirectUV, 0x00d8b8bb
        const Distribution size = raw_of(fields, "SubUVSize", visual);
        const bool table = size.source == Distribution::Source::Table && !size.lookup.empty();
        const bool fixed = size.source == Distribution::Source::Constant;
        if (visual) lod.visual->no_part = table ? std::all_of(size.lookup.begin(),size.lookup.end(),[](float x) { return x == 0; })
                                                : fixed && size.a.x == 0 && size.a.y == 0;
        return;
    }
    Module& m = lod.modules.emplace_back();
    auto raw = [&](const char* name) { return raw_of(fields, name, visual); };
    // The clock side follows the particles that meet the world. The length of their ray is their size.
    if (!visual && (type == "ParticleModuleCollision" || type == "TdParticleModuleCollision")) {
        if (particle_hits_off) return lod.modules.pop_back();
        m.kind = Kind::Collision;
        m.collision = std::make_shared<CollisionModule>();
        auto& c = *m.collision;
        c.rules = {byte(fields, "CollisionCompletionOption"), flag(fields, "bPawnsDoNotDecrementCount"),
                   flag(fields, "bOnlyVerticalNormalsDecrementCount"), number(fields, "DirScalar"), number(fields, "VerticalFudgeFactor")};
        c.damping = raw("DampingFactor");
        c.damping_rotation = raw("DampingFactorRotation");
        c.max = raw("MaxCollisions");
        c.delay = raw("DelayAmount");
        c.mass = raw("ParticleMass");
        c.push = flag(fields, "bApplyPhysics");
        c.drop_detail = flag(fields, "bDropDetail");
        c.sound = flag(fields, "bPlaySoundOnCollision");
        c.sound_kind = byte(fields, "ParticleType");
        c.default_material = fields.field("DefaultImpactMaterial").object_path();
        lod.collides = true;
    } else if (!visual && is(type, "ParticleModuleSize")) {
        m.kind = Kind::Size;
        m.value = raw("StartSize");
    } else if (!visual && type == "ParticleModuleSizeMultiplyLife") {
        m.kind = Kind::SizeLife;
        m.value = raw("LifeMultiplier");
        m.flag1 = flag(fields, "MultiplyX", true);
        m.flag2 = flag(fields, "MultiplyY", true);
        m.flag3 = flag(fields, "MultiplyZ", true);
    } else if (is(type, "ParticleModuleLifetime")) {
        m.kind = Kind::Lifetime;
        m.value = raw("Lifetime");
    } else if (type == "ParticleModuleKillHeight") {
        m.kind = Kind::KillHeight;
        m.value = raw("Height");
        m.flag1 = flag(fields, "bFloor");
        m.flag2 = flag(fields, "bAbsolute");
        m.flag3 = flag(fields, "bApplyPSysScale");
    } else if (type == "ParticleModuleKillBox") {
        m.kind = Kind::KillBox;
        m.value = raw("LowerLeftCorner");
        m.extra = raw("UpperRightCorner");
        m.flag1 = flag(fields, "bKillInside");
        m.flag2 = flag(fields, "bAbsolute");
    } else if (type == "ParticleModuleLocationEmitter") {
        m.kind = Kind::Sibling;
        if (visual) {
            m.visual = std::make_shared<VisualModule>();
            m.visual->source_key = fields.field("EmitterName").name_key();
        } else {
            m.source = fields.field("EmitterName").name();
        }
        m.mode = byte(fields, "SelectionMethod");
        m.flag1 = flag(fields, "InheritSourceVelocity");
        m.scale = number(fields, "InheritSourceVelocityScale", 1);
    } else if (is(type, "ParticleModuleLocation")) {
        m.kind = Kind::Location;
        m.value = raw("StartLocation");
    } else if (is(type, "ParticleModuleVelocity")) {
        m.kind = Kind::Velocity;
        m.value = raw("StartVelocity");
        m.extra = raw("StartVelocityRadial");
    } else if (is(type, "ParticleModuleAcceleration")) {
        m.kind = Kind::Acceleration;
        m.value = raw("Acceleration");
    } else if (type == "ParticleModuleAccelerationOverLifetime") {
        m.kind = Kind::AccelerationOverLife;
        m.value = raw("AccelOverLife");
    } else if (type == "ParticleModuleVelocityOverLifetime") {
        m.kind = Kind::VelocityOverLife;
        m.value = raw("VelOverLife");
        m.flag3 = flag(fields, "Absolute");
    } else if (type == "ParticleModuleAttractorPoint") {
        m.kind = Kind::AttractorPoint;
        m.value = raw("Position");
        m.extra = raw("Range");
        m.third = raw("Strength");
        m.flag3 = flag(fields, "StrengthByDistance");
        if (visual) {
            m.flag1 = flag(fields, "bUseWorldSpacePosition");
            m.flag2 = flag(fields, "bAffectBaseVelocity");
        }
    } else if (is(type, "ParticleModuleLocationPrimitiveSphere") ||
               is(type, "ParticleModuleLocationPrimitiveCylinder")) {
        const bool sphere = type.find("Sphere") != std::string_view::npos;
        m.kind = sphere ? Kind::Sphere : Kind::Cylinder;
        m.value = raw("StartLocation");
        m.extra = raw("StartRadius");
        m.third = raw(sphere ? "VelocityScale" : "StartHeight");
        m.mode = byte(fields, "HeightAxis");
        m.flag1 = flag(fields, "SurfaceOnly");
        m.flag2 = flag(fields, "Velocity");
        m.flag3 = flag(fields, "RadialVelocity");
        static constexpr const char* axis[] = {"Positive_X", "Negative_X", "Positive_Y",
                                               "Negative_Y", "Positive_Z", "Negative_Z"};
        for (unsigned i = 0; i < 6; ++i) if (flag(fields, axis[i], true)) m.axes |= uint8_t(1u << i);
        if (!sphere) {
            m.visual = std::make_shared<VisualModule>();
            m.visual->cylinder_velocity = raw("VelocityScale");
        }
    } else if (!visual || !appearance(m, type, fields)) {
        return lod.modules.pop_back();
    }
    if (m.kind == Kind::Velocity || m.kind == Kind::Acceleration ||
        m.kind == Kind::AccelerationOverLife || m.kind == Kind::VelocityOverLife) {
        m.flag1 = flag(fields, "bAlwaysInWorldSpace");
        if (visual && (m.kind == Kind::Velocity || m.kind == Kind::VelocityOverLife))
            m.flag1 = flag(fields, "bInWorldSpace", m.flag1);
        m.flag2 = flag(fields, "bApplyOwnerScale");
    }
    if (type.size() > 7 && type.compare(type.size() - 7, 7, "_Seeded") == 0) {
        const auto seed = fields.field("RandomSeedInfo").structure();
        m.seeded = true;
        m.reset_seed = flag(seed, "bResetSeedOnEmitterLooping");
        if (visual) {
            if (!m.visual) m.visual = std::make_shared<VisualModule>();
            m.visual->seed_key = seed.field("ParameterName").name_key();
        } else {
            m.seed_parameter = seed.field("ParameterName").name();
        }
        m.seed_from_instance = flag(seed, "bGetSeedFromInstance");
        m.seed_is_index = flag(seed, "bInstanceSeedIsIndex");
        m.random_seed = flag(seed, "bRandomlySelectSeedArray");
        seed.field("RandomSeeds").each([&](const auto& value) {
            m.seeds.push_back(value.template as<int32_t>(PropKind::Int));
        });
    }
}

// Only a ray asks for the size. Elsewhere it would draw random numbers for nothing.
void finish_modules(Lod& lod, bool visual) {
    if (visual || lod.collides) return;
    lod.modules.erase(std::remove_if(lod.modules.begin(), lod.modules.end(), [](const Module& m) {
        return m.kind == Kind::Size || m.kind == Kind::SizeLife;
    }), lod.modules.end());
}

template<class V> void required(Lod& lod, const V& r) {
    lod.legacy = flag(r, "bUseLegacyEmitterTime", true);
    lod.duration = number(r, "EmitterDuration", 1);
    lod.duration_low = number(r, "EmitterDurationLow");
    lod.duration_range = flag(r, "bEmitterDurationUseRange");
    lod.delay = number(r, "EmitterDelay");
    lod.delay_low = number(r, "EmitterDelayLow");
    lod.delay_range = flag(r, "bEmitterDelayUseRange");
    lod.delay_first = flag(r, "bDelayFirstLoopOnly");
    lod.recalc = flag(r, "bDurationRecalcEachLoop");
    lod.local = flag(r, "bUseLocalSpace");
    lod.loops = integer(r, "EmitterLoops");
    lod.kill_on_completed = flag(r, "bKillOnCompleted");
    lod.kill_on_deactivate = flag(r, "bKillOnDeactivate");
    if (lod.visual) {
        auto& v = *lod.visual;
        v.subuv = byte(r, "InterpolationMethod");
        v.alignment = byte(r, "ScreenAlignment");
        v.render_mode = byte(r, "EmitterRenderMode");
        v.columns = uint16_t(std::clamp(integer(r, "SubImages_Horizontal", 1), 1, 256));
        v.rows = uint16_t(std::clamp(integer(r, "SubImages_Vertical", 1), 1, 256 / v.columns));
        v.random_changes = integer(r, "RandomImageChanges");
    }
}

template<class V> void spawn(Lod& lod, const V& fields) {
    lod.has_spawn = true;
    lod.rate = raw_of(fields, "Rate", lod.visual != nullptr);
    lod.rate_scale = raw_of(fields, "RateScale", lod.visual != nullptr);
    fields.field("BurstList").each([&](const auto& entry) {
        const auto b = entry.structure();
        lod.bursts.push_back({number(b, "Time"), integer(b, "Count"), integer(b, "CountLow", -1)});
    });
}

void type_data(Lod& lod, const std::string& type) {
    lod.anim_trail = type == "ParticleModuleTypeDataAnimTrail";
    lod.mesh = type == "ParticleModuleTypeDataMesh";
    if (!lod.visual) return;
    // These two are drawn like plain sprites and plain meshes. Lod::fluid moves them.
    lod.visual->sprite = type.empty() || type == "ParticleModuleTypeDataPhysX";
    lod.mesh |= type == "ParticleModuleTypeDataMeshPhysX";
    // Their particles are always in the world, whatever bUseLocalSpace says.
    if (lod.visual->sprite != type.empty() || lod.mesh != (type == "ParticleModuleTypeDataMesh")) lod.local = false;
}

template<class V> void template_fields(Program& p, const V& fields) {
    p.delay = number(fields, "Delay");
    p.delay_low = number(fields, "DelayLow");
    p.delay_range = flag(fields, "bUseDelayRange");
    p.lod_method = byte(fields, "LODMethod");
    p.lod_interval = number(fields, "LODDistanceCheckTime", .25f);
    p.update_mode = byte(fields, "SystemUpdateMode");
    p.update_delta = number(fields, "UpdateTime_Delta");
    p.warmup_rate = number(fields, "WarmupTickRate");
}


} // namespace

Distribution raw_distribution(const Object* module, const char* field) { return raw_of(ObjectFields{module}, field, true); }
Distribution baked_distribution(const Object* object, bool vector) {
    Distribution d;
    d.vector = vector;
    d.visual_table = true;
    source(d, type_text(object), ObjectFields{object}, true);
    bake(d, object);
    return d;
}

float Random::draw() {
    seed = seed * 196314165u + 907633515u;
    const uint32_t bits = 0x3f800000u | (seed & 0x007fffffu);
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value - 1.f;
}

bool Parameters::scalar(Name name, float* out) const {
    if (!component || name.none()) return false;
    const auto list = apt::property(component, "InstanceParameters");
    for (int i = 0; i < list.array().num; ++i) {
        const auto entry = list.element(i);
        if (entry.field("Name").as<Name>(PropKind::Name) != name) continue;
        if (entry.field("ParamType").as<uint8_t>(PropKind::Byte) != 1) continue;
        *out = entry.field("Scalar").as<float>(PropKind::Float);
        return true;
    }
    return false;
}

bool Parameters::scalar(const std::string& key, float* out) const {
    if (!visual || key.empty() || key == "none") return false;
    for (const auto& p : *visual) {
        if (p.type != 1 || p.key != key) continue;
        *out = p.scalar;
        return true;
    }
    return false;
}

bool Parameters::vector(Name name, Vec3* out) const {
    if (!component || name.none()) return false;
    const auto list = apt::property(component, "InstanceParameters");
    for (int i = 0; i < list.array().num; ++i) {
        const auto entry = list.element(i);
        if (entry.field("Name").as<Name>(PropKind::Name) != name) continue;
        if (entry.field("ParamType").as<uint8_t>(PropKind::Byte) != 2) continue;
        *out = entry.field("Vector").as<Vec3>(PropKind::Struct);
        return true;
    }
    return false;
}

bool Parameters::vector(const std::string& key, Vec3* out) const {
    if (!visual || key.empty() || key == "none") return false;
    for (const auto& p : *visual) {
        if (p.type != 2 || p.key != key) continue;
        *out = p.vector;
        return true;
    }
    return false;
}

bool Distribution::draws() const {
    switch (source) {
    case Source::Uniform: case Source::UniformCurve: return true;
    case Source::Table: return op == 2 || op == 3;
    default: return false;
    }
}

Vec3 Distribution::value(float time, Random& rng, const Parameters& params) const {
    const unsigned dimension = vector ? 3 : 1;
    switch (source) {
    case Source::Missing: return {};
    case Source::Constant: return a;
    case Source::Uniform: {
        // Max + (Min - Max) * r per component, one draw each.
        float out[3]{};
        if (extremes) return lock_axes(rng.draw() > .5f ? b : a, locked); // PC 00de1290
        for (unsigned i = 0; i < dimension; ++i)
            if (!axis_locked(locked, i)) out[i] = b.component(i) + (a.component(i) - b.component(i)) * rng.draw();
        return lock_axes({out[0], out[1], out[2]}, locked);
    }
    case Source::ConstantCurve:
        return lock_axes({curve_eval(curve[0], time), vector ? curve_eval(curve[1], time) : 0.f,
                          vector ? curve_eval(curve[2], time) : 0.f}, locked);
    case Source::UniformCurve: {
        const size_t n = curve[0].size()/2;
        float from[3]{}, to[3]{}, out[3]{};
        for (unsigned i = 0; i < dimension; ++i) {
            from[i] = curve_eval(curve[i].data(), n, time);
            to[i] = curve_eval(curve[i].data()+n, n, time);
        }
        if (extremes) {
            const float* end = rng.draw() > .5f ? from : to;
            return {end[0], end[1], end[2]};
        }
        for (unsigned i = dimension; i-- > 0;) out[i] = from[i] + (to[i] - from[i]) * rng.draw(); // PC 00de4500: z first
        return {out[0], out[1], out[2]};
    }
    case Source::Parameter: {
        if (range) {  // PC 0x00de2460; 0x00d75d30: a single number of that name stands for all three axes
            Vec3 input;
            const bool text = !parameter_key.empty();
            if (!(text ? params.vector(parameter_key, &input) : params.vector(parameter, &input))) {
                float one = 0;
                input = (text ? params.scalar(parameter_key, &one) : params.scalar(parameter, &one)) ? Vec3{one, one, one} : a;
            }
            Vec3 out;
            for (int i = 0; i < 3; ++i) {
                const auto of = [i](const Vec3& v) { return v.component(i); };
                float in = of(input);
                if (range->mode[size_t(i)] == 1) in = std::fabs(in);
                const float low = of(range->input_min), high = of(range->input_max);
                const float slope = high <= low ? 0.f : (of(range->output_max) - of(range->output_min)) / (high - low);
                out.component(i) = range->mode[size_t(i)] == 2 ? in
                    : of(range->output_min) + (std::min(std::max(in, low), high) - low) * slope;
            }
            return out;
        }
        float input = 0;
        const bool found = parameter_key.empty() ? params.scalar(parameter, &input)
                                                  : params.scalar(parameter_key, &input);
        if (!found) input = a.x;
        if (parameter_mode == 2) return {input, 0, 0};
        if (parameter_mode == 1) input = std::fabs(input);
        const float gradient = input_max <= input_min ? 0.f :
            (output_max - output_min) / (input_max - input_min);
        const float clamped = std::min(std::max(input, input_min), input_max);
        return {output_min + (clamped - input_min) * gradient, 0, 0};
    }
    case Source::Table: break;
    }
    // FRawDistribution: draws happen before the entry lookup.
    float r[3]{};
    if (op == 2) for (unsigned i = 0; i < dimension; ++i) r[i] = rng.draw();
    if (op == 3) r[0] = rng.draw();
    float t = (time - start_time) * time_scale;
    if (t <= 0) t = 0; // floor(-0) was -0, so its fractional part was +0.
    const uint32_t limit = uint32_t(lookup.size()) - chunk;
    uint32_t first, second;
    float alpha;
    if (t < 0x1p24f) {
        // The integer part is exact in binary32. Even the second offset fits
        // in one ARM register: 2 + 2^24 * 255 < 2^32 (chunk is a byte).
        const uint32_t index = uint32_t(t);
        first = index * chunk + 2;
        second = first + chunk;
        if (first > limit) first = limit;
        if (second > limit) second = limit;
        alpha = t - float(index);
    } else {
        // Large times, infinities and NaNs retain the original saturation.
        const uint32_t index = t < 4294967040.f ? uint32_t(t) : 0xffffff00u;
        const uint64_t offset = uint64_t(index) * chunk + 2;
        first = offset > limit ? limit : uint32_t(offset);
        second = offset + chunk > limit ? limit : uint32_t(offset + chunk);
        alpha = t - std::floor(t);
    }
    const float* e1 = lookup.data() + first;
    const float* e2 = lookup.data() + second;
    float out[3]{};
    if (visual_table && vector && op == 2) {
        auto lock = [](float v[3], unsigned mode) {
            if (mode == 1 || mode == 4) v[1] = v[0];
            if (mode == 2 || mode == 4) v[2] = v[0];
            if (mode == 3) v[2] = v[1];
        };
        float a[3], b[3];
        for (unsigned i = 0; i < 3; ++i) {
            a[i] = lerp(e1[i],e2[i],alpha);
            b[i] = lerp(e1[i+3],e2[i+3],alpha);
        }
        if (type & 0x80) {
            lock(a,type&7);
            lock(b,(type>>3)&7);
        }
        for (unsigned i = 0; i < 3; ++i) out[i] = lerp(a[i],b[i],r[i]);
        if (!(type & 0x80)) lock(out,type&7);
        return {out[0],out[1],out[2]};
    }
    if (op == 2) {
        for (unsigned i = 0; i < dimension; ++i) {
            const float v1 = lerp(e1[i], e2[i], alpha);
            const float v2 = lerp(e1[i + dimension], e2[i + dimension], alpha);
            out[i] = v1 + (v2 - v1) * r[i];
        }
    } else {
        const unsigned base = op == 3 && r[0] > .5f ? dimension : 0;
        for (unsigned i = 0; i < dimension; ++i) out[i] = lerp(e1[base + i], e2[base + i], alpha);
    }
    return {out[0], out[1], out[2]};
}

float Distribution::scalar(float time, Random& rng, const Parameters& params) const {
    return value(time, rng, params).x;
}

bool Lod::spatial() const {
    if (trail.render_as_blade) return true;
    for (const Module& m : modules)
        if (m.kind == Kind::KillHeight || m.kind == Kind::KillBox || m.kind == Kind::Sibling || m.kind == Kind::Collision)
            return true;
    return false;
}

size_t Program::lod_count() const {
    size_t count = 0;
    for (const Slot& s : slots) count = std::max(count, s.lods.size());
    return count;
}

VisualMaterial visual_material(const apt::Image& image, uint32_t id, bool anim_trail) {
    VisualMaterial result;
    Reader m = image.record(apt::Materials, id);
    Reader asset = image.record(apt::Assets, m.u32());
    const auto owner = image.string(asset.u32());
    const auto export_id = asset.u32();
    if (owner.empty() || !export_id) return result;
    result.key = owner + "/" + std::to_string(export_id);
    m.u32();  // base material
    const uint32_t flags = m.u32();
    m.u32();  // cook diagnostic
    const uint32_t count = m.u32();
    result.distortion = (flags & (1u << 17)) != 0;
    switch (flags & 255u) {
    case 3: result.blend = VisualBlend::Additive; break;
    case 4: case 5: result.blend = VisualBlend::Modulate; break;
    default: break;
    }
    // The cook ranks tagged SubUV/MIC bindings ahead of resource fallbacks.
    for (uint32_t i = 0; i < count && m.remaining() >= 4; ++i) {
        Reader tex = image.record(apt::Textures, m.u32());
        Reader source = image.record(apt::Assets, tex.u32());
        const auto package = image.string(source.u32());
        const auto texture = source.u32();
        if (package.empty() || !texture) continue;
        const std::string texture_path = package + "/" + std::to_string(texture) + ".vtex";
        if (result.texture.empty()) result.texture = texture_path;
        if (!anim_trail || !result.distortion) break;
        // The blade BG layer has authored distortion plus a dedicated light
        // mask. Use the light mask as a faint additive pass on Vita.
        if (image.string(source.u32()).find("Trail_BGLight") != std::string::npos) {
            result.texture = texture_path;
            break;
        }
    }
    if (anim_trail && result.distortion) {
        result.distortion = false;
        result.blend = VisualBlend::Additive;
    }
    return result;
}

GeometryUv geometry_uv(float u, float v) {
    // Each vertex picks its own cell. Corner bits preserve the inclusive
    // top and right texture boundaries in the existing atlas shader.
    auto edge = [](float uv) {
        return unsigned(std::round(std::clamp(uv,0.f,1.f)*geometry_uv_grid));
    };
    const unsigned x = edge(u), y = edge(v);
    return {uint8_t(std::min(x,geometry_uv_grid-1)+geometry_uv_grid*std::min(y,geometry_uv_grid-1)),
            uint8_t(unsigned(x == geometry_uv_grid)+2*unsigned(y == geometry_uv_grid))};
}

Program decode(const apt::Image& image, uint32_t template_id, bool visual) {
    Program p;
    Reader r = image.record(apt::Templates, template_id);
    r.u32();
    p.path = image.string(r.u32());
    p.warmup = r.f32();
    p.completion = apt::Completion(r.u32());
    p.deadline = r.f32();
    template_fields(p, Cooked{&image, {}, r.u32()});
    const uint32_t distances = r.u32();
    for (uint32_t i = 0; i < distances && r.ok(); ++i) p.distances.push_back(r.f32());
    const uint32_t slots = r.u32();
    if (!r.ok() || slots > r.remaining() / 4) return p;
    p.slots.resize(slots);
    for (Slot& slot : p.slots) {
        Reader s = image.record(apt::Slots, r.u32());
        s.u32();
        if (!s.ok() || s.u32()) continue;  // cooked-out keeps the ordinal, null instance
        const std::string name = image.string(s.u32());
        if (visual) slot.visual_name = NameTable::lower(name);
        else slot.name = names().make(name);
        s.u32();
        const uint32_t lods = s.u32();
        if (!s.ok() || lods > s.remaining() / 4) continue;
        slot.present = true;
        slot.lods.resize(lods);
        for (Lod& lod : slot.lods) {
            const uint32_t id = s.u32();
            Reader l = image.record(apt::Lods, id);
            lod.enabled = (l.u32() & (1u << 16)) != 0;
            auto op = [&](uint32_t operation) {
                Reader o = image.record(apt::Operations, operation);
                if (!operation || !o.ok()) return std::pair{std::string(), Cooked{&image, {}}};
                return std::pair{image.string(o.u32()), Cooked{&image, {}, o.u32()}};
            };
            if (visual) lod.visual = std::make_shared<VisualLod>();
            const auto req = op(l.u32());
            required(lod, req.second);
            const auto spn = op(l.u32());
            if (!spn.first.empty()) spawn(lod, spn.second);
            type_data(lod, op(l.u32()).first);
            const uint32_t material = l.u32();
            l.u32(); // mesh asset reference
            if (visual) {
                lod.visual->material = visual_material(image,material,lod.anim_trail);
                if (lod.mesh) {
                    const auto triangles = image.mesh_triangles(id);
                    lod.visual->mesh_triangles.reserve(triangles.size());
                    for (const auto& v : triangles)
                        lod.visual->mesh_triangles.push_back({{v.position[0],v.position[1],v.position[2]},
                                                              geometry_uv(v.u,v.v)});
                }
            }
            image.trail2(id, &lod.trail);
            const uint32_t count = l.u32();
            for (uint32_t i = 0; i < count && l.ok(); ++i) {
                const auto [type, fields] = op(l.u32());
                if (!visual || lod.visual->sprite || lod.mesh || lod.anim_trail ||
                    lod.trail.render_as_blade) module(lod, type, fields, visual);
            }
            finish_modules(lod, visual);
        }
    }
    r.u32();
    p.diagnostic = image.string(r.u32());
    return p;
}

Decoder::Decoder(const Object* system, bool clock, bool visual) : system_(system) {
    Program start;
    start.path = system ? system->path() : std::string();
    template_fields(start, ObjectFields{system});
    start.warmup = number(ObjectFields{system}, "WarmupTime");
    Reflected{apt::property(system, "LODDistances")}.each([&](const Reflected& entry) {
        start.distances.push_back(entry.as<float>(PropKind::Float));
    });
    if (clock) sides_.push_back({false, start});
    if (visual) sides_.push_back({true, std::move(start)});
    if (visual && looks().size()) find_pictures();
}

namespace {
struct Worn { std::shared_ptr<const Look> look; std::shared_ptr<const Shape> shape; explicit operator bool() const { return look != nullptr; } };
// The picture that a level shows with, and for a mesh its shape. PhysX is off, so the types with it are the plain ones.
Worn look_of(const Object* level, const Object* type) {
    const Object* const required = apt::property(level, "RequiredModule").object();
    if (!required) return {};
    const std::string_view kind = type ? type_text(type) : std::string_view{};
    const bool mesh = kind == "ParticleModuleTypeDataMesh" || kind == "ParticleModuleTypeDataMeshPhysX";
    if (!mesh) {
        if ((type && kind != "ParticleModuleTypeDataPhysX") || byte(ObjectFields{required}, "EmitterRenderMode")) return {};
        const Object* material = apt::property(required, "Material").object();
        auto look = material ? looks().find(material->path(), level->path()) : nullptr;
        return {std::move(look), nullptr};
    }
    const Object* const object = apt::property(type, "Mesh").object();
    Worn w;
    w.shape = object ? looks().shape(object->path()) : nullptr;
    if (!w.shape) return {};
    const Object* const material = apt::mesh_material(level, type, 0, nullptr);
    w.look = looks().find(material ? material->path() : w.shape->material);
    return w;
}
}

// An emitter that shows nothing on the console must cost nothing, so the picture side does not hold it. One without a
// picture stays when a visible one takes its places from it.
void Decoder::find_pictures() {
    const Reflected emitters{apt::property(system_, "Emitters")};
    std::vector<std::string> names_of, sources;
    emitters.each([&](const Reflected& item) {
        const Object* emitter = item.object();
        uint8_t shows = 0;
        names_of.emplace_back();
        if (emitter && emitter->props && !flag(ObjectFields{emitter}, "bCookedOut")) {
            names_of.back() = NameTable::lower(names().str(apt::property(emitter, "EmitterName").as<Name>(PropKind::Name)));
            Reflected{apt::property(emitter, "LODLevels")}.each([&](const Reflected& entry) {
                const Object* level = entry.object();
                if (!level || !level->props || !flag(ObjectFields{level}, "bEnabled", true)) return;
                const Object* type = apt::property(level, "TypeDataModule").object();
                if (!look_of(level, type)) return;
                shows = 1;
                Reflected{apt::property(level, "Modules")}.each([&](const Reflected& module) {
                    if (type_text(module.object()) == "ParticleModuleLocationEmitter")
                        sources.push_back(NameTable::lower(names().str(apt::property(module.object(), "EmitterName").as<Name>(PropKind::Name))));
                });
            });
        }
        pictures_.push_back(shows);
    });
    for (size_t i = 0; i < pictures_.size(); ++i)
        if (std::find(sources.begin(), sources.end(), names_of[i]) != sources.end()) pictures_[i] = 1;
    // Nothing to see: no picture side, and the effect publishes no commands.
    if (sides_.size() > 1 && std::find(pictures_.begin(), pictures_.end(), 1) == pictures_.end()) sides_.pop_back();
}

bool Decoder::step() {
    const Reflected emitters{apt::property(system_, "Emitters")};
    if (next_ < emitters.array().num) {
        const size_t at = size_t(next_++);
        // The picture side stands last. Without it an effect of no picture is read once, as with the switch off.
        std::optional<Side> aside;
        if (at < pictures_.size() && !pictures_[at] && sides_.back().visual) {
            aside = std::move(sides_.back());
            sides_.pop_back();
        }
        if (!sides_.empty()) emitter(emitters.element(int(at)).object());
        if (aside) sides_.push_back(std::move(*aside));
    }
    if (next_ < emitters.array().num) return false;
    // Without the cook, the object graph gives only the two distinctions the
    // interpreter acts on: spatial dependencies and an unresolved rate.
    for (Side& s : sides_) {
        s.program.completion = s.full ? apt::Completion::FullScalar :
            s.unknown ? apt::Completion::Unclassified : apt::Completion::LifetimeScalar;
        s.program.diagnostic = s.why;
    }
    return true;
}

Program Decoder::take() {
    Program program = std::move(sides_.front().program);
    if (sides_.size() > 1) program.visual = std::make_shared<const Program>(std::move(sides_.back().program));
    return program;
}

void Decoder::emitter(const Object* emitter) {
    for (auto& places : RawPlaces::kept) places = {};
    for (Side& s : sides_) s.program.slots.emplace_back();
    if (!emitter || !emitter->props || flag(ObjectFields{emitter}, "bCookedOut")) return;
    const Name name = apt::property(emitter, "EmitterName").as<Name>(PropKind::Name);
    for (Side& s : sides_) {
        auto& slot = s.program.slots.back();
        slot.present = true;
        if (s.visual) slot.visual_name = NameTable::lower(names().str(name));
        else slot.name = name;
    }
    std::vector<KeptRaw> kept;
    auto* const share = sides_.size() > 1 ? &kept : nullptr;
    const Reflected levels{apt::property(emitter, "LODLevels")};
    for (Side& s : sides_) s.program.slots.back().lods.reserve(levels.count());
    levels.each([&](const Reflected& item) {
        const auto* level = item.object();
        for (Side& s : sides_) s.program.slots.back().lods.emplace_back();
        if (!level || !level->props) return;
        const Reflected modules{apt::property(level, "Modules")};
        kept.clear();
        for (Side& s : sides_) {
            auto& lod = s.program.slots.back().lods.back();
            this->level(s, lod, level);
            if (const Object* spawner = apt::property(level, "SpawnModule").object()) spawn(lod, ObjectFields{spawner, share});
            lod.modules.reserve(modules.count());
        }
        modules.each([&](const Reflected& m) {
            const auto* object = m.object();
            const std::string_view type = type_text(object);
            kept.clear();
            for (Side& s : sides_) {
                auto& lod = s.program.slots.back().lods.back();
                if (!s.visual || lod.visual->sprite || lod.mesh || lod.anim_trail || lod.trail.render_as_blade)
                    module(lod, type, ObjectFields{object, share}, s.visual);
            }
        });
        for (Side& s : sides_) finish(s, s.program.slots.back().lods.back());
    });
}

// What a level says outside its modules.
void Decoder::level(Side& s, Lod& lod, const Object* level) {
    lod.enabled = flag(ObjectFields{level}, "bEnabled", true);
    if (s.visual) lod.visual = std::make_shared<VisualLod>();
    const Object* const settings = apt::property(level, "RequiredModule").object();
    required(lod, ObjectFields{settings});
    const Object* type = apt::property(level, "TypeDataModule").object();
    if (s.visual && looks().size())
        if (auto worn = look_of(level, type)) {
            auto& drawn = lod.visual->material;
            drawn.key = drawn.texture = worn.look->texture;
            drawn.blend = worn.look->add ? VisualBlend::Additive : VisualBlend::Translucent;
            drawn.look = std::move(worn.look);
            const auto part = [](float uv) { return uint8_t(std::clamp(uv,0.f,1.f)*255.f+.5f); };
            if (worn.shape)
                for (const auto& c : worn.shape->corners)
                    lod.visual->mesh_triangles.push_back({{c.x,c.y,c.z},geometry_uv(c.u,c.v),part(c.u),part(c.v),{c.nx,c.ny,c.nz}});
        }
    type_data(lod, apt::type_name(type));
    // The other games were not compared with a tape of their PC.
    if (type && type->package && type->package->summary().is_me() &&
        (apt::is_a(type, "ParticleModuleTypeDataPhysX") || apt::is_a(type, "ParticleModuleTypeDataMeshPhysX"))) {
        const Object* const system = apt::property(type, "PhysXParSys").object();
        Fluid fluid;
        if (system) {
            const ObjectFields f{system};
            if (flag(f, "bDisableGravity")) fluid.pull = {};
            const Vec3 more = vector(f.field("ExternalAcceleration"));
            fluid.pull = {fluid.pull.x+more.x,fluid.pull.y+more.y,fluid.pull.z+more.z};
            fluid.damping = number(f, "Damping");
            if (!fluid_limit_off) fluid.limit = number(f, "MaxMotionDistance");
        }
        lod.fluid = fluid;
    }
    if (apt::is_a(type, "ParticleModuleTypeDataTrail2")) {
        ObjectFields t{type};
        lod.trail.render_as_blade = flag(t, "RenderAsTrailOfBlade");
        lod.trail.use_min_particle_distance = flag(t, "bUseMinParticleDistanceForTessellation");
        lod.trail.loop_spawn = flag(t, s.visual ? "bUseLoopSpawn" : "bLoopSpawn");
        if (s.visual) {
            auto point = apt::property(type, "LocalBasePoints");
            if (point.data && point.property->array_dim == 2) {
                for (auto& edge : lod.trail.local_base_points) {
                    edge = {point.field("X").as<float>(PropKind::Float),
                            point.field("Y").as<float>(PropKind::Float),
                            point.field("Z").as<float>(PropKind::Float)};
                    point.data += prop_element_stride(point.property);
                }
            }
        }
        lod.trail.min_particle_distance = number(t, "MinParticleDistance");
        lod.trail.min_tessellation_distance = number(t, "MinTessellationDistance");
        lod.trail.max_trails = uint32_t(integer(t, "MaxTrailCount", 1));
        lod.trail.max_particles_per_trail = uint32_t(integer(t, "MaxParticleInTrailCount", 100));
        s.full = true;
    }
}

void Decoder::finish(Side& s, Lod& lod) {
    finish_modules(lod, s.visual);
    lod.modules.shrink_to_fit();  // a template stays for the whole chapter part, and a module is 700 bytes on a PC
    lod.bursts.shrink_to_fit();
    if (lod.spatial()) s.full = true;
    if (lod.enabled && lod.has_spawn && !lod.anim_trail && !lod.rate.valid()) {
        s.unknown = true;
        if (s.why.empty()) s.why = "slot " + std::to_string(s.program.slots.size() - 1) + " LOD " +
            std::to_string(s.program.slots.back().lods.size() - 1) + ": ParticleModuleSpawn.Rate";
    }
}

Program decode(const Object* system, bool visual) {
    Decoder decoder(system, !visual, visual);
    while (!decoder.step()) {}
    return decoder.take();
}

Program decode_with_visual(const Object* system) {
    Decoder decoder(system, true, true);
    while (!decoder.step()) {}
    return decoder.take();
}

} // namespace amr::particles
