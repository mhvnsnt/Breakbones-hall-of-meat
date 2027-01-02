// Tagged property parsing and object instantiation: gives every instance, class
// default object, archetype and ScriptStruct default real property values from
// the packages' tagged property blocks (props.h storage).
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "linker.h"
#include "package.h"

namespace amr {

struct InstanceStats {
    // Instances that received property storage.
    int objects = 0;
    int cdos = 0;
    int archetypes = 0;
    int struct_defaults = 0;  // ScriptStructs whose default value was parsed
    // Instances deliberately left without storage.
    int skipped_class = 0;  // class intrinsic, synthesized or not linked
    int skipped_other = 0;  // not a plain instance, or no export body

    // Tagged property blocks.
    int tags_parsed = 0;  // tags matched a property and consumed their Size
    int tags_failed = 0;
    int size_mismatch = 0;      // value did not consume exactly Size bytes
    int type_mismatch = 0;      // tag type differs from the property's kind
    int unknown_props = 0;      // name not found on the class
    int bad_array_index = 0;    // ArrayIndex outside the property's ArrayDim
    int unsupported_props = 0;  // Map and other kinds without a value parser
    int enum_value_missing = 0; // Byte tag naming a value the Enum does not have
    int subobject_preludes = 0; // tagged list started after a subobject template record
    bool departing = false;     // read a reference to another package that can leave
    int64_t native_bytes = 0;   // bytes after the terminating None tag
    int failures = 0;

    // Wall time of the three instantiate passes, in microseconds. Zero unless
    // the caller turns perf timing on for the phase (the scenario does).
    uint64_t us_struct_defaults = 0, us_class_defaults = 0, us_objects = 0;

    // Per-package histograms for the host instancing report. The runtime looks
    // the slot up once per instance body, not once per tag list.
    struct PackageStats {
        int objects = 0;
        int tags = 0;
        int failures = 0;
        int64_t native_bytes = 0;
    };
    std::map<std::string, PackageStats> packages;
    std::map<std::string, int> unknown;   // "Class.Property" -> count
    std::map<std::string, int> mismatch;  // "Class.Property" -> count
    std::map<std::string, int> type_mismatch_pairs;  // "TagType vs PropertyKind" -> count
    std::vector<std::string> errors;      // first 200 unexpected values, for the report

    void count_unknown(const std::string& key);
    void count_mismatch(const std::string& key);
};

extern bool parse_slow;  // trial switch: read arrays of plain numbers one value at a time

// Parses one tagged property list into `value`, whose layout is `cls`. Reads
// until the terminating None tag and leaves the reader just after it. Values are
// matched by name against cls->find_prop() and assigned (owned memory already in
// `value` is released). Returns the number of tags applied, or -1 when the tag
// stream could not be read up to its terminating None.
int parse_tagged_properties(Linker& lk, Package& pkg, Reader& r, Struct* cls, uint8_t* value,
                            InstanceStats* st);

// The record of a component below a class default object comes before its NetIndex: TemplateOwnerClass, then the name
// that every copy of the component keeps as TemplateName. `record` stands behind the first of these three numbers.
void take_template_name(Linker& lk, Object* o, Reader record);

// Builds every instance's property buffer: class default objects super-first,
// ScriptStruct defaults, then archetypes and level objects. When
// `after_defaults` is set it runs after the ScriptStruct and class default
// objects exist and before any archetype or level object is built, which is
// where the engine applies config: level actors then inherit the configured
// class defaults. Returns false when a hard failure was counted in *st.
bool instantiate_all(Linker& lk, InstanceStats* st,
                     const std::function<void()>& after_defaults = {});

// Builds the property buffers of these objects again, after they were given back. What they start from (their class
// defaults and archetypes) must still be there, and the packages awake. False when one of them did not build.
bool build_again(Linker& lk, const std::vector<Object*>& objects, InstanceStats* st);

}  // namespace amr
