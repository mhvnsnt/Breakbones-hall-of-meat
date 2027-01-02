#pragma once

#include "activation_bundle.h"
#include "body_blob.h"
#include <map>

namespace amr {

// The owner or a single package worker supplies all mutable reader state.
// A prepared package is rebound to the owner before it can enter the linker.
struct PackageLoadContext {
    explicit PackageLoadContext(NameTable& names, bool profile = true)
        : names(names), profile(profile) {}

    NameTable& names;
    const bool profile;
    size_t window = 16 * 1024;
    size_t block = 1024;
    bool geometry_fixed = false;
    bool read_stats = false;
    bool blob_enabled = true;
    bool blob_env_read = false;
    std::string pack_id;
    BundleConfig bundles;
    IoCounters io;
    std::map<std::string, std::string> native_export_errors;
    std::shared_ptr<ZSTD_DCtx_s> native_export_decoder;
    BodyIoCounters bodies;
    BodyBlobCounters blobs;
};

PackageLoadContext& owner_package_context();

}
