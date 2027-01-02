#pragma once

#include <functional>
#include <initializer_list>
#include <string>

#include "checkpoint_store.h"

namespace amr {

using CheckpointResolve = std::function<Object*(const std::string&)>;
// In-process comparison key, never written to disk. References use object
// addresses and scalar values use their native representation.
void checkpoint_property_key(CheckpointWriter& out, const Property* p, const uint8_t* addr);
bool checkpoint_property_matches_key(const Property* p, const uint8_t* addr,
                                     const uint8_t*& cursor, const uint8_t* end);
void checkpoint_validate_property(CheckpointReader& reader, const Property* p);
void checkpoint_validate_fields(CheckpointReader& reader, const Class* type,
                                std::initializer_list<const char*> names);
void checkpoint_write_property(CheckpointWriter& out, const Property* p, const uint8_t* addr);
void checkpoint_read_property(CheckpointReader& in, const Property* p, uint8_t* addr,
                              const CheckpointResolve& resolve);
void checkpoint_write_fields(CheckpointWriter& out, const Object* o,
                             std::initializer_list<const char*> names,
                             const char* override_field = nullptr,
                             const uint8_t* override_value = nullptr);
void checkpoint_read_fields(CheckpointReader& in, Object* o,
                            std::initializer_list<const char*> names,
                            const CheckpointResolve& resolve);

} // namespace amr
