#include "me_save.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <utility>
#include <vector>

#include "core/card_writer.h"
#include "core/engine_clock.h"
#include "core/host_checks.h"

#ifndef __vita__
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef _WIN32
#include <direct.h>
#define NOMINMAX
#include <windows.h>
#endif
#else
#include "core/vita_paths.h"
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#endif

namespace amr {
#if ME_HOST_CHECKS
int (*me_read_fault)(const char* path) = nullptr;
bool (*me_save_step)(const char* step) = nullptr;
#endif
namespace {

constexpr uint8_t magic[4] = {'M', 'E', 'P', '1'};
constexpr size_t header_bytes = 16;
constexpr size_t payload_bytes = 128;
static_assert(header_bytes + payload_bytes == kMeProfileFileBytes, "profile layout size");
constexpr uint8_t flags_mask = 0x1f;
constexpr uint8_t flag_invert_y = 0x01;
constexpr uint8_t flag_subtitles = 0x02;
constexpr uint8_t flag_reticle_dot = 0x04;
constexpr uint8_t flag_sp00_completed = 0x08;
constexpr uint8_t flag_saved_pos = 0x10;

#ifdef __vita__
constexpr uint32_t sce_errno(int code) { return 0x80010000u | uint32_t(code); }
#endif

void put16(std::vector<uint8_t>& out, size_t at, uint16_t v) {
    out[at] = uint8_t(v);
    out[at + 1] = uint8_t(v >> 8);
}
void put32(std::vector<uint8_t>& out, size_t at, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) out[at + i] = uint8_t(v >> (8 * i));
}
uint16_t get16(const uint8_t* p) { return uint16_t(p[0]) | uint16_t(p[1]) << 8; }
uint32_t get32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
void put_float_at(uint8_t* out, float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, sizeof bits);
    for (unsigned i = 0; i < 4; ++i) out[i] = uint8_t(bits >> (8 * i));
}
float get_float(const uint8_t* p) {
    const uint32_t bits = get32(p);
    float v;
    std::memcpy(&v, &bits, sizeof v);
    return v;
}

// Both v1 encoders historically ignore bytes 12..15, even for the MEST payload.
// The undo record must cover every byte including its fourth length.
uint32_t crc32(const uint8_t* data, size_t size, bool legacy = true) {
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (unsigned i = 0; i < t.size(); ++i) {
            uint32_t x = i;
            for (int b = 0; b < 8; ++b) x = (x >> 1) ^ (0xedb88320u & (0u - (x & 1u)));
            t[i] = x;
        }
        return t;
    }();
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < size; ++i) {
        const uint8_t v = legacy && i >= 12 && i < 16 ? 0 : data[i];
        crc = (crc >> 8) ^ table[(crc ^ v) & 255];
    }
    return ~crc;
}

bool fail(std::string& error, const char* stage, int code) {
    char detail[96];
    std::snprintf(detail, sizeof detail, "%s rc=%d", stage, code);
    if (!error.empty()) error += "; ";
    error += detail;
    return false;
}

bool malformed(std::string& error, const char* detail) {
    if (!error.empty()) error += "; ";
    error += detail;
    return false;
}

bool validate_profile(const MeProfile& p, std::string& error) {
    if ((p.perf_mode != MePerfMode::Performance60 && p.perf_mode != MePerfMode::Quality30) ||
        int(p.language) >= kMeLanguages ||
        (p.reticle != MeReticle::Off && p.reticle != MeReticle::Dot) ||
        uint8_t(p.current_chapter) > uint8_t(MeChapter::SP09))
        return malformed(error, "bad enum value");
    if (!std::isfinite(p.look_sensitivity) || p.look_sensitivity < 0.5f || p.look_sensitivity > 2.0f)
        return malformed(error, "look sensitivity outside 0.5..2.0");
    const int step = int(std::lround(p.look_sensitivity * 10.0f));
    if (std::fabs(p.look_sensitivity - step / 10.0f) > 0.0001f)
        return malformed(error, "look sensitivity is not a 0.1 step");
    if (p.audio_volume > 100 || p.audio_volume % 10)
        return malformed(error, "audio volume outside 0..100 step 10");
    if (p.last_checkpoint_name.size() > kMeCheckpointNameMax ||
        p.last_checkpoint_name.find('\0') != std::string::npos)
        return malformed(error, "checkpoint name contains NUL or is over 64 bytes");
    if (p.saved_pawn_pos.valid &&
        (!std::isfinite(p.saved_pawn_pos.x) || !std::isfinite(p.saved_pawn_pos.y) ||
         !std::isfinite(p.saved_pawn_pos.z) || !std::isfinite(p.saved_pawn_pos.yaw)))
        return malformed(error, "saved pawn pose is not finite");
    return true;
}

std::vector<uint8_t> encode_profile(const MeProfile& p) {
    std::vector<uint8_t> out(kMeProfileFileBytes, 0);
    std::copy_n(magic, 4, out.begin());
    put16(out, 4, uint16_t(kMeProfileFormatVersion));
    put32(out, 8, uint32_t(out.size()));
    auto* payload = out.data() + header_bytes;
    payload[0] = uint8_t(p.perf_mode);
    payload[1] = uint8_t(p.language == MeHudLanguage::FRA ? MeHudLanguage::FRA : MeHudLanguage::INT);
    payload[2] = uint8_t(std::lround(p.look_sensitivity * 10.0f));
    payload[3] = uint8_t((p.invert_y ? flag_invert_y : 0) |
                         (p.subtitles_enabled ? flag_subtitles : 0) |
                         (p.reticle == MeReticle::Dot ? flag_reticle_dot : 0) |
                         (p.sp00_completed ? flag_sp00_completed : 0) |
                         (p.saved_pawn_pos.valid ? flag_saved_pos : 0));
    payload[4] = p.audio_volume;
    payload[5] = p.sp00_best_challenge;
    payload[6] = uint8_t(p.current_chapter);
    payload[8] = uint8_t(p.total_play_seconds);
    payload[9] = uint8_t(p.total_play_seconds >> 8);
    payload[10] = uint8_t(p.total_play_seconds >> 16);
    payload[11] = uint8_t(p.total_play_seconds >> 24);
    payload[12] = uint8_t(p.last_checkpoint_name.size());
    std::copy(p.last_checkpoint_name.begin(), p.last_checkpoint_name.end(), payload + 16);
    if (p.saved_pawn_pos.valid) {
        put_float_at(payload + 80, p.saved_pawn_pos.x);
        put_float_at(payload + 84, p.saved_pawn_pos.y);
        put_float_at(payload + 88, p.saved_pawn_pos.z);
        put_float_at(payload + 92, p.saved_pawn_pos.yaw);
    }
    put32(out, 12, crc32(out.data(), out.size()));
    return out;
}

bool zeroes(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (p[i]) return false;
    return true;
}

bool decode_profile(const uint8_t* bytes, size_t size, MeProfile& out, std::string& error) {
    if (size != kMeProfileFileBytes) return malformed(error, "bad profile length");
    if (!std::equal(magic, magic + 4, bytes)) return malformed(error, "bad profile magic");
    if (get16(bytes + 4) != kMeProfileFormatVersion) return malformed(error, "unsupported profile version");
    if (get16(bytes + 6) != 0) return malformed(error, "nonzero header flags");
    if (get32(bytes + 8) != size) return malformed(error, "profile length word mismatch");
    if (get32(bytes + 12) != crc32(bytes, size)) return malformed(error, "profile CRC mismatch");
    const uint8_t* payload = bytes + header_bytes;
    if (payload[0] > uint8_t(MePerfMode::Quality30) || payload[1] > uint8_t(MeHudLanguage::INT) ||
        payload[6] > uint8_t(MeChapter::SP09)) return malformed(error, "bad enum value");
    if (payload[2] < 5 || payload[2] > 20) return malformed(error, "bad sensitivity byte");
    if (payload[3] & ~flags_mask) return malformed(error, "unknown profile flags");
    if (payload[4] > 100 || payload[4] % 10) return malformed(error, "bad volume byte");
    if (payload[12] > kMeCheckpointNameMax) return malformed(error, "bad checkpoint length");
    if (!zeroes(payload + 7, 1) || !zeroes(payload + 13, 3) || !zeroes(payload + 96, 32))
        return malformed(error, "nonzero reserved bytes");
    if (!zeroes(payload + 16 + payload[12], kMeCheckpointNameMax - payload[12]))
        return malformed(error, "nonzero checkpoint padding");

    MeProfile p = default_me_profile();
    p.perf_mode = MePerfMode(payload[0]);
    p.language = MeHudLanguage(payload[1]);
    p.look_sensitivity = payload[2] / 10.0f;
    p.invert_y = (payload[3] & flag_invert_y) != 0;
    p.subtitles_enabled = (payload[3] & flag_subtitles) != 0;
    p.reticle = (payload[3] & flag_reticle_dot) ? MeReticle::Dot : MeReticle::Off;
    p.sp00_completed = (payload[3] & flag_sp00_completed) != 0;
    p.audio_volume = payload[4];
    p.sp00_best_challenge = payload[5];
    p.current_chapter = MeChapter(payload[6]);
    p.total_play_seconds = get32(payload + 8);
    p.last_checkpoint_name.assign(reinterpret_cast<const char*>(payload + 16), payload[12]);
    if (p.last_checkpoint_name.find('\0') != std::string::npos)
        return malformed(error, "checkpoint name contains NUL");
    if (payload[3] & flag_saved_pos) {
        p.saved_pawn_pos.x = get_float(payload + 80);
        p.saved_pawn_pos.y = get_float(payload + 84);
        p.saved_pawn_pos.z = get_float(payload + 88);
        p.saved_pawn_pos.yaw = get_float(payload + 92);
        p.saved_pawn_pos.valid = true;
        if (!std::isfinite(p.saved_pawn_pos.x) || !std::isfinite(p.saved_pawn_pos.y) ||
            !std::isfinite(p.saved_pawn_pos.z) || !std::isfinite(p.saved_pawn_pos.yaw))
            return malformed(error, "non-finite saved pawn pose");
    } else if (!zeroes(payload + 80, 16)) {
        return malformed(error, "nonzero invalid pawn pose");
    }
    out = p;
    return true;
}

using State = MeFileState;

bool read_file(const std::string& path, std::vector<uint8_t>& out, std::string& error, size_t limit = 4096,
               State* state = nullptr) {
    out.clear();
    if (state) *state = State::ReadError;
#if ME_HOST_CHECKS
    if (me_read_fault) {
        const int fault = me_read_fault(path.c_str());
        if (fault) return fail(error, "open-read", -fault);
    }
#endif
#ifdef __vita__
    const auto fd = sceIoOpen(path.c_str(), SCE_O_RDONLY, 0);
    if (fd < 0) {
        if (state && uint32_t(fd) == sce_errno(ENOENT)) *state = State::Absent;
        return fail(error, "open-read", fd);
    }
    std::array<uint8_t, 512> buffer{};
    for (;;) {
        const int n = sceIoRead(fd, buffer.data(), buffer.size());
        if (n < 0) {
            fail(error, "read", n);
            sceIoClose(fd);
            out.clear();
            return false;
        }
        if (!n) break;
        out.insert(out.end(), buffer.begin(), buffer.begin() + n);
        if (out.size() > limit) {
            sceIoClose(fd);
            out.clear();
            if (state) *state = State::Corrupt;
            return malformed(error, "file exceeds size limit");
        }
    }
    const int rc = sceIoClose(fd);
    if (rc < 0) {
        out.clear();
        return fail(error, "close-read", rc);
    }
    if (state) *state = State::Good;
    return true;
#else
#ifdef _WIN32
    const int fd = open(path.c_str(), O_RDONLY | O_BINARY);
#else
    const int fd = open(path.c_str(), O_RDONLY);
#endif
    if (fd < 0) {
        if (state && errno == ENOENT) *state = State::Absent;
        return fail(error, "open-read", -errno);
    }
    std::array<uint8_t, 512> buffer{};
    for (;;) {
        ssize_t n;
        do { n = read(fd, buffer.data(), buffer.size()); } while (n < 0 && errno == EINTR);
        if (n < 0) {
            const int rc = -errno;
            close(fd);
            out.clear();
            return fail(error, "read", rc);
        }
        if (!n) break;
        out.insert(out.end(), buffer.begin(), buffer.begin() + n);
        if (out.size() > limit) {
            close(fd);
            out.clear();
            if (state) *state = State::Corrupt;
            return malformed(error, "file exceeds size limit");
        }
    }
    if (close(fd)) {
        out.clear();
        return fail(error, "close-read", -errno);
    }
    if (state) *state = State::Good;
    return true;
#endif
}

#if ME_HOST_CHECKS
inline bool under_test() { return me_save_step; }
inline bool step(const char* name) {
    errno = 0;
    return !me_save_step || me_save_step(name);
}
#elif !defined(__vita__)
inline bool under_test() { return false; }
inline bool step(const char*) { return true; }
#endif

bool write_file_synced(const std::string& path, const std::vector<uint8_t>& bytes, std::string& error) {
#ifdef __vita__
    const auto fd = sceIoOpen(path.c_str(), SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, AMR_VITA_FILE_CREATE_MODE);
    if (fd < 0) return fail(error, "open-temp", fd);
    size_t done = 0;
    while (done < bytes.size()) {
        const int n = sceIoWrite(fd, bytes.data() + done, bytes.size() - done);
        if (n <= 0) {
            fail(error, "write-temp", n ? n : -EIO);
            sceIoClose(fd);
            return false;
        }
        done += size_t(n);
    }
    int rc = sceIoSyncByFd(fd, 0);
    if (rc < 0) {
        fail(error, "sync-file", rc);
        sceIoClose(fd);
        return false;
    }
    rc = sceIoClose(fd);
    if (rc < 0) return fail(error, "close-temp", rc);
    return true;
#else
    if (!step("open-temp")) return fail(error, "open-temp", -ENOSPC);
#ifdef _WIN32
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_BINARY, 0600);
#else
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
#endif
    if (fd < 0) return fail(error, "open-temp", -errno);
    size_t done = 0;
    if (under_test()) {
        // Half of the file is there when the card stops.
        if (write(fd, bytes.data(), bytes.size() / 2) > 0) done = bytes.size() / 2;
        if (!step("write-temp")) {
            close(fd);
            return fail(error, "write-temp", -ENOSPC);
        }
    }
    while (done < bytes.size()) {
        ssize_t n;
        do { n = write(fd, bytes.data() + done, bytes.size() - done); } while (n < 0 && errno == EINTR);
        if (n <= 0) {
            const int rc = n < 0 ? -errno : -EIO;
            fail(error, "write-temp", rc);
            close(fd);
            return false;
        }
        done += size_t(n);
    }
#ifdef _WIN32
    if (!step("sync-file") || _commit(fd)) {
#else
    if (!step("sync-file") || fsync(fd)) {
#endif
        const int rc = errno ? -errno : -EIO;
        fail(error, "sync-file", rc);
        close(fd);
        return false;
    }
    if (close(fd)) return fail(error, "close-temp", -errno);
    return true;
#endif
}

void remove_file(const std::string& path) {
#ifdef __vita__
    sceIoRemove(path.c_str());
#else
    unlink(path.c_str());
#endif
}

bool rename_overwrite(const std::string& from, const std::string& to, std::string& error,
                      const char* stage) {
#ifdef __vita__
    const int removed = sceIoRemove(to.c_str());
    if (removed < 0 && uint32_t(removed) != sce_errno(ENOENT))
        return fail(error, "remove-destination", removed);
    const int rc = sceIoRename(from.c_str(), to.c_str());
    if (rc < 0) return fail(error, stage, rc);
    return true;
#else
    // The Vita cannot rename over a file: under test the host removes it first too.
    if (under_test()) {
        if (!step("remove-destination")) return fail(error, "remove-destination", -EIO);
        unlink(to.c_str());
        if (!step(stage)) return fail(error, stage, -EIO);
    }
#ifdef _WIN32
    if (!MoveFileExA(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return fail(error, stage, -int(GetLastError()));
#else
    if (std::rename(from.c_str(), to.c_str())) return fail(error, stage, -errno);
#endif
    return true;
#endif
}

bool copy_file_atomic(const std::string& from, const std::string& to, std::string& error) {
    std::vector<uint8_t> bytes;
    if (!read_file(from, bytes, error, 65536)) return false;
    const std::string temp = to + ".tmp";
    if (!write_file_synced(temp, bytes, error)) return false;
    if (rename_overwrite(temp, to, error, "rename-backup")) return true;
    remove_file(temp);
    return false;
}

bool is_directory(const std::string& path) {
#ifdef __vita__
    SceIoStat st{};
    return sceIoGetstat(path.c_str(), &st) >= 0 && SCE_S_ISDIR(st.st_mode);
#else
    struct stat st {};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

bool mkdir_one(const std::string& path, std::string& error) {
    if (is_directory(path)) return true;
#ifdef __vita__
    const int rc = sceIoMkdir(path.c_str(), 0777);
    if (rc >= 0 || uint32_t(rc) == sce_errno(EEXIST))
        return is_directory(path) || malformed(error, "mkdir path is not a directory");
    return fail(error, "mkdir", rc);
#else
#ifdef _WIN32
    const int rc = _mkdir(path.c_str());
#else
    const int rc = mkdir(path.c_str(), 0700);
#endif
    if (!rc || errno == EEXIST)
        return is_directory(path) || malformed(error, "mkdir path is not a directory");
    return fail(error, "mkdir", -errno);
#endif
}

bool sync_directory(const std::string& dir, std::string& error) {
#ifdef __vita__
    (void)dir;
    const int rc = sceIoSync("ux0:", 0);
    return rc >= 0 || fail(error, "sync-device", rc);
#elif defined(_WIN32)
    // The replacement itself uses MOVEFILE_WRITE_THROUGH.
    (void)dir;
    (void)error;
    return true;
#else
    const int fd = open(dir.c_str(), O_RDONLY);
    if (fd < 0) return fail(error, "open-dir", -errno);
    bool ok = true;
    if (fsync(fd)) ok = fail(error, "sync-dir", -errno);
    if (close(fd)) ok = fail(error, "close-dir", -errno) && ok;
    return ok;
#endif
}

bool decode_file(const std::string& path, MeProfile& out, std::string& error, State& state) {
    std::vector<uint8_t> bytes;
    if (!read_file(path, bytes, error, 4096, &state)) return false;
    state = State::Corrupt;
    if (bytes.empty()) return malformed(error, "empty profile");
    return decode_profile(bytes.data(), bytes.size(), out, error);
}

}  // namespace

MeProfile default_me_profile() { return {}; }

void reset_me_profile_progress(MeProfile& p) {
    p.sp00_completed = false;
    p.sp00_best_challenge = 0;
    p.current_chapter = MeChapter::SP00;
    p.last_checkpoint_name.clear();
    p.saved_pawn_pos = {};
    p.total_play_seconds = 0;
}

std::string me_profile_path(const std::string& dir) {
    if (dir.empty() || dir.back() == '/') return dir + kMeProfileFilename;
    return dir + "/" + kMeProfileFilename;
}

bool ensure_me_save_dir(const std::string& dir, std::string& error) {
    error.clear();
    if (dir.empty()) return malformed(error, "empty save directory");
    for (size_t i = 1; i <= dir.size(); ++i) {
        if (i != dir.size() && dir[i] != '/') continue;
        const std::string prefix = dir.substr(0, i);
        if (prefix.empty() || prefix == "/" || prefix.back() == ':') continue;
        if (!mkdir_one(prefix, error)) return false;
    }
    return true;
}

namespace {
// settings.sav: "MEST", the version, the size of the content, its CRC-32, the content.
constexpr uint8_t kSettingsMagic[4] = {'M', 'E', 'S', 'T'};
constexpr uint32_t kSettingsVersion = 1;
constexpr size_t kSettingsHeader = 16;
constexpr size_t kSettingsLimit = 65536;

std::string settings_path(const std::string& dir) {
    return me_profile_path(dir).substr(0, me_profile_path(dir).size() - std::strlen(kMeProfileFilename)) +
           kMeSettingsFilename;
}

bool decode_settings(const std::vector<uint8_t>& bytes, std::vector<uint8_t>& out, std::string& error) {
    if (bytes.size() < kSettingsHeader) return malformed(error, "short settings file");
    if (std::memcmp(bytes.data(), kSettingsMagic, 4) != 0)
        return malformed(error, "not a settings file");
    if (get32(bytes.data() + 4) != kSettingsVersion) return malformed(error, "settings version");
    if (get32(bytes.data() + 8) != bytes.size() - kSettingsHeader) return malformed(error, "settings size");
    if (get32(bytes.data() + 12) != crc32(bytes.data() + kSettingsHeader, bytes.size() - kSettingsHeader))
        return malformed(error, "settings checksum");
    out.assign(bytes.begin() + ptrdiff_t(kSettingsHeader), bytes.end());
    return true;
}

bool read_settings(const std::string& path, std::vector<uint8_t>& out, std::string& error, State& state) {
    std::vector<uint8_t> bytes;
    if (!read_file(path, bytes, error, kSettingsLimit, &state)) return false;
    state = State::Corrupt;
    return decode_settings(bytes, out, error);
}

// The game thread owns admission. The worker only sees admitted requests.
std::map<std::string, MeSaveStatus> sessions;

State inspect(const std::string& path, MeProfile& value, std::string& error) {
    State state;
    return decode_file(path, value, error, state) ? State::Good : state;
}
State inspect(const std::string& path, std::vector<uint8_t>& value, std::string& error) {
    State state;
    return read_settings(path, value, error, state) ? State::Good : state;
}

// A synced undo record covers both primaries AND both generations of backup.
// Publication of its removal commits the edit. Replaying it is idempotent.
using SavePaths = std::array<std::string, 4>;
SavePaths save_paths(const std::string& dir) {
    const auto p = me_profile_path(dir), s = settings_path(dir);
    return {p, p + ".bak", s, s + ".bak"};
}

bool erase_checked(const std::string& path, std::string& error) {
#ifdef __vita__
    const int rc = sceIoRemove(path.c_str());
    return rc >= 0 || uint32_t(rc) == sce_errno(ENOENT) || fail(error, "remove", rc);
#else
    return !unlink(path.c_str()) || errno == ENOENT || fail(error, "remove", -errno);
#endif
}

bool quarantine(const std::string& dir, const std::string& path, std::string& error) {
    if (!rename_overwrite(path, path + ".damaged", error, "quarantine")) return false;
    sessions[dir].recovered = true;
    return sync_directory(dir, error);
}

bool commit_options(const std::string& dir, std::string& error) {
    return erase_checked(me_profile_path(dir) + ".undo", error) && sync_directory(dir, error);
}

// MEU3: CRC over everything after it, magic, then four entries containing
// (size, full CRC) before and after publication. Only the old bytes follow.
// A zero length means absent. Legacy undo records lack the after image and
// cannot establish ownership of a newer save.
using Bytes = std::vector<uint8_t>;
constexpr size_t undo_header = 8 + 4 * 16;
struct Fingerprint {
    uint32_t size, crc;
    bool matches(const Bytes& data) const {
        return size == data.size() && crc == crc32(data.data(), data.size(), false);
    }
    void store(Bytes& bytes, size_t at) const {
        put32(bytes, at, size);
        put32(bytes, at + 4, crc);
    }
};
Fingerprint fingerprint(const Bytes& bytes) {
    return {uint32_t(bytes.size()), crc32(bytes.data(), bytes.size(), false)};
}

bool valid_image(size_t i, const Bytes& image, std::string& error) {
    MeProfile profile;
    Bytes content;
    return i < 2 ? !image.empty() && decode_profile(image.data(), image.size(), profile, error)
                 : decode_settings(image, content, error);
}

bool restore_options(const std::string& dir, std::string& error, bool boot = false) {
    const auto read = [&](const std::string& path, Bytes& data, size_t limit, State& state) {
        if (read_file(path, data, error, limit, &state)) return true;
        if (!boot || state != State::ReadError) return false;
        error.clear();
        return read_file(path, data, error, limit, &state);
    };
    const auto journal = me_profile_path(dir) + ".undo";
    const auto discard = [&] { return quarantine(dir, journal, error); };
    Bytes bytes;
    State state;
    if (!read(journal, bytes, undo_header + 4 * kSettingsLimit, state)) {
        if (boot && state == State::ReadError) {
            // Both opens failed. A previous boot may already have moved the
            // journal. Never remove its quarantine copy if the name is gone.
            error.clear();
#ifdef __vita__
            SceIoStat st{};
            if (uint32_t(sceIoGetstat(journal.c_str(), &st)) == sce_errno(ENOENT)) return true;
#else
            struct stat st {};
            if (stat(journal.c_str(), &st) < 0 && errno == ENOENT) return true;
#endif
            return discard();
        }
        if (state == State::Corrupt) return discard();
        if (state != State::Absent) return false;
        error.clear();
        return true;
    }
    if (bytes.size() < undo_header || std::memcmp(bytes.data() + 4, "MEU3", 4) ||
        get32(bytes.data()) != crc32(bytes.data() + 4, bytes.size() - 4, false)) return discard();

    const auto paths = save_paths(dir);
    std::array<Bytes, 4> before;
    std::array<bool, 4> change{};
    size_t pos = undo_header;
    // Inspect the entire set before changing even one file. An unrelated
    // valid generation, including a backup, invalidates the whole undo.
    for (size_t i = 0; i < paths.size(); ++i) {
        const auto* entry = bytes.data() + 8 + 16 * i;
        const Fingerprint old{get32(entry), get32(entry + 4)};
        const Fingerprint next{get32(entry + 8), get32(entry + 12)};
        if (old.size > kSettingsLimit || old.size > bytes.size() - pos || next.size > kSettingsLimit)
            return discard();
        before[i].assign(bytes.data() + pos, bytes.data() + pos + old.size);
        pos += old.size;
        if (!old.matches(before[i]) || (old.size && !valid_image(i, before[i], error))) return discard();
        Bytes current;
        if (read(paths[i], current, kSettingsLimit, state)) {
            if (current == before[i] && old.size) continue;
            if (valid_image(i, current, error) && !next.matches(current)) return discard();
        } else {
            if (state == State::ReadError) return false;
            if (state == State::Absent && !old.size) continue;
        }
        change[i] = true;
    }
    if (pos != bytes.size()) return discard();
    error.clear();
    for (size_t i = 0; i < paths.size(); ++i) {
        if (!change[i]) continue;
        const auto& path = paths[i];
        if (before[i].empty()) {
            if (!erase_checked(path, error)) return false;
        } else {
            const auto temp = path + ".restore";
            if (!write_file_synced(temp, before[i], error) ||
                !rename_overwrite(temp, path, error, "restore-options")) return false;
        }
    }
    return sync_directory(dir, error) && commit_options(dir, error);
}

bool begin_options(const std::string& dir, const Bytes& profile, const Bytes* settings, std::string& error) {
    const auto paths = save_paths(dir);
    Bytes bytes(undo_header);
    std::memcpy(bytes.data() + 4, "MEU3", 4);
    Fingerprint primary{};
    for (size_t i = 0; i < paths.size(); ++i) {
        Bytes content;
        State state;
        if (read_file(paths[i], content, error, kSettingsLimit, &state)) {
            if (!valid_image(i, content, error)) return false;
        } else if (state != State::Absent) return false;
        const auto old = fingerprint(content);
        if (!(i & 1)) primary = old;
        auto next = old;
        if (i < 2 || settings) {
            if (!(i & 1)) next = fingerprint(i == 0 ? profile : *settings);
            else if (primary.size) next = primary;
        }
        old.store(bytes, 8 + 16 * i);
        next.store(bytes, 16 + 16 * i);
        bytes.insert(bytes.end(), content.begin(), content.end());
    }
    error.clear();
    put32(bytes, 0, crc32(bytes.data() + 4, bytes.size() - 4, false));
    const auto journal = paths[0] + ".undo";
    return write_file_synced(journal + ".tmp", bytes, error) &&
           rename_overwrite(journal + ".tmp", journal, error, "publish-undo") && sync_directory(dir, error);
}

template<class T>
State read_pair(const std::string& dir, const std::string& path, T& out, std::string& error,
                bool* boot_lock = nullptr) {
    T primary{}, backup{};
    std::string second;
    const auto read = [&](const std::string& name, T& value, std::string& why) {
        auto result = inspect(name, value, why);
        if (boot_lock && result == State::ReadError) {
            why.clear();
            result = inspect(name, value, why);
        }
        return result;
    };
    const auto a = read(path, primary, error);
    const auto b = read(path + ".bak", backup, second);
    const bool good = a == State::Good || b == State::Good;
    const bool transport = a == State::ReadError || b == State::ReadError;
    if (boot_lock && (!me_writable(a) || !me_writable(b))) {
        *boot_lock = !good || !quarantine(dir, a == State::Good ? path + ".bak" : path, error);
    }
    if (transport && (!boot_lock || !good)) {
        if (b == State::ReadError) error = second;
        return State::ReadError;
    }
    if (good) {
        out = a == State::Good ? std::move(primary) : std::move(backup);
        if (!boot_lock || !*boot_lock) error.clear();
        return State::Good;
    }
    if (b == State::Corrupt) error = second;
    return a == State::Absent && b == State::Absent ? State::Absent : State::Corrupt;
}

bool check_journal(const std::string& dir, std::string& error) {
    auto it = sessions.find(dir);
    if (it != sessions.end() && !it->second.pending) return true;
    const bool ok = restore_options(dir, error);
    if (!ok || it != sessions.end()) sessions[dir].pending = !ok;
    return ok;
}

template<class T>
bool replace_file(const std::string& dir, const std::string& path, const std::vector<uint8_t>& bytes,
                  std::string& error) {
    if (!ensure_me_save_dir(dir, error)) return false;
    const auto temp = path + ".tmp", backup = path + ".bak";
    T previous;
    const auto primary = inspect(path, previous, error);
    if (!me_writable(primary) || !me_writable(inspect(backup, previous, error))) return false;
    error.clear();
    if (!write_file_synced(temp, bytes, error) ||
        (primary == State::Good && !copy_file_atomic(path, backup, error)) ||
        !rename_overwrite(temp, path, error, "rename-primary")) {
        remove_file(temp);
        return false;
    }
    return sync_directory(dir, error);
}

bool replace_profile(const std::string& dir, const std::vector<uint8_t>& bytes, std::string& error) {
    return replace_file<MeProfile>(dir, me_profile_path(dir), bytes, error);
}

// The saves that a frame asked for. The game thread fills `waiting`, the card thread `ended`.
struct LateSaves {
    struct Request {
        std::string dir, checkpoint;
        std::vector<uint8_t> bytes;
        unsigned replaced = 0;
        uint64_t number = 0;  // of UnwrittenFiles
    };
    WorkerSync sync;
    std::deque<Request> waiting;
    std::deque<MeProfileReceipt> ended;
    std::atomic<bool> any{false};
};
LateSaves& late_saves() {
    static auto& saves = *new LateSaves;  // the card thread can outlive any static object
    return saves;
}

// The console does not fall asleep during a save.
struct CardAwake {
#ifdef __vita__
    CardAwake() { sceKernelPowerLock(SCE_KERNEL_POWER_TICK_DEFAULT); }
    ~CardAwake() { sceKernelPowerUnlock(SCE_KERNEL_POWER_TICK_DEFAULT); }
#else
    CardAwake() {}
#endif
};

// An interrupted panel edit drained the writer before publishing its undo.
// Retry only that exceptional path. Ordinary checkpoints never touch the card
// on the game thread, and offline play must leave the journal alone.
MeSaveStatus before_write(const std::string& dir) {
    const auto status = me_save_status(dir);
    if (!status.pending || status.offline) return status;
    const CardAwake awake;
    std::string error;
    check_journal(dir, error);
    return me_save_status(dir);
}

// What the game saved last and the card does not have yet, by the path of the file. A reader takes it when the card is
// too slow to wait for: the older file would send the player back, and the next save would keep that place.
struct UnwrittenFiles {
    struct File {
        std::vector<uint8_t> bytes;
        uint64_t number = 0;
    };
    WorkerSync sync;
    std::map<std::string, File> files;
    uint64_t last = 0;

    uint64_t keep(const std::string& path, const std::vector<uint8_t>& bytes) {
        sync.lock();
        const uint64_t number = ++last;
        files[path] = {bytes, number};
        sync.unlock();
        return number;
    }
    // The card has it, or refused it.
    void written(const std::string& path, uint64_t number) {
        sync.lock();
        const auto it = files.find(path);
        if (it != files.end() && it->second.number == number) files.erase(it);
        sync.unlock();
    }
    std::vector<uint8_t> newest(const std::string& path) {
        std::vector<uint8_t> bytes;
        sync.lock();
        if (const auto it = files.find(path); it != files.end()) bytes = it->second.bytes;
        sync.unlock();
        return bytes;
    }
};
UnwrittenFiles& unwritten() {
    static auto& files = *new UnwrittenFiles;  // as late_saves
    return files;
}

MeProfileReceipt write_request(const LateSaves::Request& request) {
    MeProfileReceipt receipt;
    receipt.checkpoint = request.checkpoint;
    receipt.replaced = request.replaced;
    const auto begin = engine_clock_us();
    const CardAwake awake;
    // A console that slept in the middle can refuse the open file: ask once more.
    for (receipt.tries = 1; ; ++receipt.tries) {
        receipt.error.clear();
        receipt.ok = replace_profile(request.dir, request.bytes, receipt.error);
        if (receipt.ok || receipt.tries == 2) break;
    }
    receipt.card_us = unsigned(engine_clock_us() - begin);
    if (request.number) unwritten().written(me_profile_path(request.dir), request.number);
    return receipt;
}

void report_save(MeProfileReceipt receipt) {
    auto& saves = late_saves();
    saves.sync.lock();
    saves.ended.push_back(std::move(receipt));
    saves.any = true;
    saves.sync.unlock();
}

void write_next_save() {
    auto& saves = late_saves();
    saves.sync.lock();
    auto request = std::move(saves.waiting.front());
    saves.waiting.pop_front();
    saves.sync.unlock();
    report_save(write_request(request));
}
}  // namespace

void save_me_profile_later(const std::string& dir, const MeProfile& profile) {
    if (dir.empty() || me_save_status(dir).offline) return;
    MeProfileReceipt refused;
    refused.checkpoint = profile.last_checkpoint_name;
    if (!before_write(dir).can_profile()) {
        refused.error = "save read error";
        return report_save(std::move(refused));
    }
    if (!validate_profile(profile, refused.error)) return report_save(std::move(refused));
    LateSaves::Request request{dir, profile.last_checkpoint_name, encode_profile(profile), 0};
    if (me_save_inline) return report_save(write_request(request));
    request.number = unwritten().keep(me_profile_path(dir), request.bytes);
    auto& saves = late_saves();
    saves.sync.lock();
    // One save is with the card and at most one waits: a newer one takes its place.
    const bool waits = !saves.waiting.empty() && saves.waiting.back().dir == dir;
    if (waits) {
        request.replaced = saves.waiting.back().replaced + 1;
        saves.waiting.back() = std::move(request);
    } else {
        saves.waiting.push_back(std::move(request));
    }
    saves.sync.unlock();
    if (!waits) CardWriter::shared().post(write_next_save);
}

bool take_me_profile_receipt(MeProfileReceipt& out) {
    auto& saves = late_saves();
    if (!saves.any) return false;
    saves.sync.lock();
    const bool found = !saves.ended.empty();
    if (found) {
        out = std::move(saves.ended.front());
        saves.ended.pop_front();
    }
    saves.any = !saves.ended.empty();
    saves.sync.unlock();
    return found;
}

std::string describe(const MeProfileReceipt& r) {
    return std::string(r.ok ? "profile saved" : "profile save failed") + " checkpoint=" + r.checkpoint +
           " card_ms=" + std::to_string(r.card_us / 1000) + " tries=" + std::to_string(r.tries) +
           " replaced=" + std::to_string(r.replaced) + " thread=" + std::to_string(int(!me_save_inline)) +
           (r.error.empty() ? "" : " error=" + r.error);
}

static std::vector<uint8_t> settings_bytes(const std::vector<uint8_t>& content) {
    std::vector<uint8_t> bytes(kSettingsHeader);
    std::memcpy(bytes.data(), kSettingsMagic, 4);
    put32(bytes, 4, kSettingsVersion);
    put32(bytes, 8, uint32_t(content.size()));
    put32(bytes, 12, crc32(content.data(), content.size()));
    bytes.insert(bytes.end(), content.begin(), content.end());
    return bytes;
}

static bool write_settings(const std::string& dir, const std::vector<uint8_t>& bytes, std::string& error) {
    return replace_file<std::vector<uint8_t>>(dir, settings_path(dir), bytes, error);
}

bool save_me_vita_options(const std::string& dir, const MeProfile& profile, std::string& error) {
    const auto status = before_write(dir);
    if (!status.can_profile() || !status.can_settings()) return malformed(error, "save read error");
    if (!finish_me_profile_saves(kMeSaveLimitMs)) return malformed(error, "the card does not answer");
    std::vector<uint8_t> content;
    if (!me_writable(load_me_settings(dir, content, error))) return false;
    const auto original = content;
    set_settings_language(content, profile.chosen_language);
    if (!set_settings_updates(content, profile.check_updates) || settings_language(content) != profile.chosen_language)
        return malformed(error, "invalid settings");
    const CardAwake awake;
    if (me_save_read_blocked(dir)) return malformed(error, "save read error");

    if (!validate_profile(profile, error) || !ensure_me_save_dir(dir, error)) return false;
    const auto encoded = encode_profile(profile);
    const auto changed = original != content;
    const auto options = changed ? settings_bytes(content) : Bytes{};
    if (options.size() > kSettingsLimit) return malformed(error, "oversize settings");
    if (!begin_options(dir, encoded, changed ? &options : nullptr, error)) {
        std::string recovery;
        if (!restore_options(dir, recovery)) sessions[dir].pending = true;
        return false;
    }
    // Publish the profile last. A failed settings write never publishes a profile.
    if ((!changed || write_settings(dir, options, error)) &&
        replace_profile(dir, encoded, error) && commit_options(dir, error)) return true;
    std::string rollback;
    if (!restore_options(dir, rollback)) {
        sessions[dir].pending = true;
        error = "options recovery pending: " + rollback;
    }
    return false;
}

void save_me_settings_later(const std::string& dir, const std::vector<uint8_t>& content) {
    if (dir.empty()) return;
    if (!before_write(dir).can_settings()) return;
    auto bytes = settings_bytes(content);
    const uint64_t number = me_save_inline ? 0 : unwritten().keep(settings_path(dir), bytes);
    auto write = [dir, number, bytes = std::move(bytes)] {
        MeProfileReceipt receipt;
        receipt.checkpoint = kMeSettingsFilename;
        const CardAwake awake;
        for (receipt.tries = 1; receipt.tries <= 2 && !receipt.ok; ++receipt.tries) {
            receipt.error.clear();
            receipt.ok = write_settings(dir, bytes, receipt.error);
        }
        if (number) unwritten().written(settings_path(dir), number);
        if (!receipt.ok) report_save(std::move(receipt));
    };
    if (me_save_inline) return write();
    CardWriter::shared().post(std::move(write));
}

MeSettingsFile load_me_settings(const std::string& dir, std::vector<uint8_t>& content, std::string& error) {
    error.clear();
    content.clear();
    if (dir.empty() || me_save_status(dir).offline) return MeSettingsFile::None;
    if (!finish_me_profile_saves(kMeSaveLimitMs)) {
        const auto bytes = unwritten().newest(settings_path(dir));
        if (bytes.size() > kSettingsHeader) {
            content.assign(bytes.begin() + ptrdiff_t(kSettingsHeader), bytes.end());
            return MeSettingsFile::Good;
        }
        error = "settings read timed out";
        return State::ReadError;
    }
    if (!check_journal(dir, error)) return State::ReadError;
    const auto state = read_pair(dir, settings_path(dir), content, error);
    if (state == State::Absent) error.clear();
    return state;
}

bool load_me_updates(const std::string& dir) {
    std::vector<uint8_t> content;
    std::string error;
    return me_writable(load_me_settings(dir, content, error)) && settings_updates(content);
}

bool save_me_updates(const std::string& dir, bool enabled) {
    std::vector<uint8_t> content;
    std::string error;
    if (!me_writable(load_me_settings(dir, content, error)) || !me_save_status(dir).can_settings() ||
        !set_settings_updates(content, enabled))
        return false;
    if (!content.empty()) save_me_settings_later(dir, content);
    return true;
}

std::string load_me_language(const std::string& dir) {
    std::vector<uint8_t> content;
    std::string error;
    return load_me_settings(dir, content, error) == MeSettingsFile::Good ? settings_language(content) : std::string();
}

void save_me_language(const std::string& dir, const std::string& code) {
    std::vector<uint8_t> content;
    std::string error;
    if (!me_writable(load_me_settings(dir, content, error))) return;
    set_settings_language(content, code);
    if (!content.empty()) save_me_settings_later(dir, content);
}

bool finish_me_profile_saves(unsigned limit_ms) { return CardWriter::shared().wait(limit_ms); }

bool save_me_profile(const std::string& dir, const MeProfile& profile, std::string& error) {
    error.clear();
    if (!before_write(dir).can_profile()) return malformed(error, "save read error");
    if (!validate_profile(profile, error)) return false;
    // An older save must not come after this one.
    if (!finish_me_profile_saves(kMeSaveLimitMs)) return malformed(error, "the card does not answer");
    return replace_profile(dir, encode_profile(profile), error);
}

MeFileState load_me_profile_state(const std::string& dir, MeProfile& out, std::string& error) {
    error.clear();
    if (dir.empty()) return State::Absent;
    if (me_save_status(dir).offline) return State::Absent;
    const std::string path = me_profile_path(dir);
    MeProfile loaded;
    std::string primary_error;
    if (!finish_me_profile_saves(kMeSaveLimitMs)) {
        const auto bytes = unwritten().newest(path);
        if (!bytes.empty() && decode_profile(bytes.data(), bytes.size(), loaded, primary_error)) {
            out = loaded;
            return State::Good;
        }
        error = "profile read timed out";
        return State::ReadError;
    }
    if (!check_journal(dir, error)) return State::ReadError;
    out = default_me_profile();
    return read_pair(dir, path, out, error);
}

MeSaveStatus me_save_status(const std::string& dir) {
    const auto it = sessions.find(dir);
    return it == sessions.end() ? MeSaveStatus{} : it->second;
}

bool me_save_read_blocked(const std::string& dir) {
    const auto status = me_save_status(dir);
    return !status.can_profile() || !status.can_settings();
}

void play_me_offline(const std::string& dir) {
    sessions[dir].offline = true;
}

State boot_me_saves(const std::string& dir, MeProfile& profile, std::string& error) {
    error.clear();
    if (dir.empty()) return State::Absent;
    auto& status = sessions[dir];
    status = {};
    if (!finish_me_profile_saves(kMeSaveLimitMs)) {
        status.profile_locked = status.settings_locked = true;
        error = "save folder timed out";
        return State::ReadError;
    }
    const CardAwake awake;
    if (!restore_options(dir, error, true)) {
        status.pending = true;
        return State::ReadError;
    }
    MeProfile loaded;
    Bytes content;
    std::string why;
    const auto state = read_pair(dir, me_profile_path(dir), loaded, error, &status.profile_locked);
    const auto settings = read_pair(dir, settings_path(dir), content, why, &status.settings_locked);
    status.has_profile = state == State::Good;
    if (me_writable(state)) profile = std::move(loaded);
    if (me_writable(settings)) {
        profile.chosen_language = settings_language(content);
        profile.check_updates = settings_updates(content);
    } else {
        profile.check_updates = false;
        error += " settings: " + why;
    }
    return state;
}

bool reset_me_damaged(const std::string& dir, std::string& error) {
    const auto status = me_save_status(dir);
    if (dir.empty() || status.pending || status.offline || !finish_me_profile_saves(kMeSaveLimitMs))
        return false;
    const CardAwake awake;
    const auto paths = save_paths(dir);
    for (size_t i = 0; i < paths.size(); ++i) {
        if (!(i < 2 ? status.profile_locked : status.settings_locked)) continue;
        MeProfile profile;
        Bytes content;
        const auto state = i < 2 ? inspect(paths[i], profile, error) : inspect(paths[i], content, error);
        // A card that came back may contain a perfectly good save.
        if (!me_writable(state) && !quarantine(dir, paths[i], error)) return false;
    }
    return true;
}

}  // namespace amr
