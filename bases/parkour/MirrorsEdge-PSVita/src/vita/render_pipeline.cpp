#ifdef ME_VITA
#include "vita/render.h"
#include <psp2/kernel/processmgr.h>
#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace amr::vita {

void Renderer::enable_pipeline() {
    // The per-scene profiler and the serial display mode deliberately own their waits.
    auto* region = sceGxmGetNotificationRegion();
    if (!region || gpu_frames_ || present_options_.sync == PresentationOptions::Sync::Queue ||
        !lod_options_.enabled || !lod_options_.index16 || !scene_target_ ||
        scene_width_ != width_ || scene_height_ != height_ || !fragment_post_ || post_impl_ != "lut") {
        if (log_) log_("gpu_pipeline=0 incompatible scene, profiler or presentation mode");
        return;
    }
    pipe_ = std::make_unique<Pipeline>();
    auto& p = *pipe_;
    // GpuTiming is idle during pipelined submissions. Its two words stay untouched.
    for (unsigned i = 0; i < 2; ++i) {
        p.vertex[i].address = region + 2 + 2*i;
        p.fragment[i].address = region + 3 + 2*i;
        *p.vertex[i].address = 0;
        *p.fragment[i].address = 0;
    }
    p.primary_depth = scene_depth_; // the final scaled pass binds no depth
    if (cheap_.target) p.cheap_pixels = sceGxmTextureGetData(&cheap_.picture);
    const auto copy = [&](const SecondPicture& a, SecondPicture& b) {
        return !a.target || create_second(b, a.width, a.height, a.room, log_, true);
    };
    const unsigned pictures = light_.target ? light_.layout.pictures + unsigned(fog_.memory.base != nullptr)
                                            + unsigned(charged_.memory.base != nullptr) : 0;
    const size_t light = LightStorage::picture * pictures;
    const size_t small = cheap_.target ? LightStorage::small : 0;
    if (!alloc_block(&p.colour, scene_color_mem_.size, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                     SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE, "me_pipeline", log_) ||
        !alloc_surface(p.lights, light + small, true, "me_pipe_light", log_) ||
        !copy(mirror_.picture, p.mirror) || !copy(small_.picture, p.small)) {
        release_pipeline();
        if (log_) log_("gpu_pipeline=0 no room for both banks");
        return;
    }
    if (log_) {
        char line[160];
        const size_t main_lights = p.lights.cdram ? 0 : p.lights.size;
        std::snprintf(line, sizeof line, "gpu_pipeline=1 extra surfaces main=%u video=%u excluding HUD and menus",
            unsigned(main_lights + p.mirror.depth.size + p.mirror.indices.size + p.small.depth.size + p.small.indices.size + p.small.colour.size),
            unsigned(p.colour.size + p.lights.size - main_lights + p.mirror.colour.size));
        log_(line);
    }
}

void Renderer::release_pipeline() {
    if (!pipe_) return;
    release_second(pipe_->mirror);
    release_second(pipe_->small);
    free_block(&pipe_->lights);
    free_block(&pipe_->colour);
    pipe_.reset();
}

void Renderer::wait_serial(unsigned serial, bool vertex) {
    auto& p = *pipe_;
    if (serial <= finished_frames_ || (vertex && serial <= p.last_vertex)) return;
    auto& note = (vertex ? p.vertex : p.fragment)[serial & 1];
    // Non-world submissions have no pipeline notification.
    if (p.serial.submitted[serial & 1] != serial || note.value != serial) {
        wait_previous_frame();
        return;
    }
    const auto start = sceKernelGetProcessTimeWide();
    const int rc = sceGxmNotificationWait(&note);
    pipe_times_.fence.add(sceKernelGetProcessTimeWide() - start);
    if (rc < 0 || *note.address != serial) {
        wait_previous_frame();
        return;
    }
    p.last_vertex = std::max(p.last_vertex, serial);
    if (!vertex) {
        p.serial.complete(serial);
        finished_frames_ = serial;
    }
}

void Renderer::acquire_frame() {
    const unsigned next = frame_index_ + 1;
    if (!next) throw std::runtime_error("GPU submission serial exhausted");
    wait_serial(pipe_->serial.acquire(next));
}

void Renderer::rotate_surfaces() {
    auto& p = *pipe_;
    const bool spare = (frame_index_ & 1) != 0;
    const auto bind = [](SceGxmColorSurface& target, SceGxmTexture& texture, void* data) {
        if (sceGxmColorSurfaceSetData(&target, data) < 0 || sceGxmTextureSetData(&texture, data) < 0)
            throw std::runtime_error("GPU pipeline surface binding failed");
    };
    bind(scene_color_, scene_texture_, spare ? p.colour.base : scene_color_mem_.base);
    scene_depth_ = spare ? depth_surface_ : p.primary_depth;
    auto* depth = spare ? depth_mem_.base : scene_depth_mem_.base;
    if ((light_.target && sceGxmTextureSetData(&light_.depth, depth) < 0) ||
        (hit_.target && sceGxmTextureSetData(&hit_.depth, depth) < 0) ||
        (death_.depth_terms && sceGxmTextureSetData(&death_.depth_texture, depth) < 0))
        throw std::runtime_error("GPU pipeline depth binding failed");
    if (!light_.target) return;
    auto* at = static_cast<uint8_t*>(spare ? p.lights.base : light_.memory.base);
    for (unsigned i = 0; i < light_.layout.pictures; ++i) {
        bind(light_.surface[i], light_.picture[i], at);
        at += LightStorage::picture;
    }
    // Uber with bloom borrows the two scratch images. Other modes own separate late lights.
    const auto late = [&](auto& pass, int borrowed) {
        if (!pass.ready) return;
        if (pass.memory.base) {
            bind(pass.surface, pass.picture, spare ? at : pass.memory.base);
            if (spare) at += LightStorage::picture;
        } else {
            pass.picture = light_.picture[borrowed];
            pass.surface = light_.surface[borrowed];
        }
    };
    late(fog_, 1);
    late(charged_, 2);
    if (cheap_.target) bind(cheap_.surface, cheap_.picture, spare ? at : p.cheap_pixels);
}

PostLut::SceneSample Renderer::scene_sample() const {
    PostLut::SceneSample before{pipe_ ? sceGxmTextureGetData(&scene_texture_) : scene_color_mem_.base, scene_width_,
                                scene_height_};
    if (post_lut_.faded.tints()) before.tint = post_lut_.faded.scene;
    if (light_.seen) {
        const bool small = light_is_small();
        before.light = small ? sceGxmTextureGetData(&cheap_.picture) :
                       pipe_ ? sceGxmTextureGetData(&light_.picture[0]) : light_.memory.base;
        before.light_width = small ? GlowTerms::width : kLightWidth, before.light_height = small ? GlowTerms::height : kLightHeight;
        before.light_moved = cheap_.direct;
        if (uber_.key) before.fogged = fog_.terms.seen();
        else if (fog_.terms.seen() || charged_.terms.seen()) {
            before.light = sceGxmTextureGetData(charged_.terms.seen() ? &charged_.picture : &fog_.picture);
            before.light_width = kLightWidth, before.light_height = kLightHeight;
            before.fogged = fog_.terms.seen();
        }
    }
    return before;
}

void Renderer::remember_sample() {
    pipe_->samples[frame_index_ & 1].save(scene_sample(), exposure_);
}

void Renderer::time_hud(uint64_t us) { pipe_times_.hud.add(us); }

void Renderer::report_pipeline() {
    if (!log_ || !levels_) return;
    if (pipe_) {
        char line[128];
        std::snprintf(line, sizeof line, "gpu_pipeline metadata=%u lod_pages=%u", unsigned(sizeof(Pipeline)), unsigned(pipe_->pages.bytes()));
        log_(line);
    }
    const auto print = [&](const char* name, const PipelineTimes::Cost& cost) {
        char line[160];
        std::snprintf(line, sizeof line, "gpu_pipeline=%u %s count=%u total_us=%llu max_us=%llu",
            unsigned(pipelined()), name, cost.count, (unsigned long long)cost.total, (unsigned long long)cost.peak);
        log_(line);
    };
    const auto& s = surface_counts_;
    if (s.frames) {
        char line[256];
        std::snprintf(line, sizeof line, "surfaces frames=%u moving=%u uploads=%u panes=%u clipped=%u field_draws=%u field_binds=%u field_uploads=%u waits=%u",
            s.frames, s.moving, s.move_uploads, s.panes, s.clipped, s.field_draws, s.field_binds, s.field_uploads, s.waits);
        log_(line);
        // Every call submits two quads, two scene boundaries and a resolve.
        const auto n = s.resolve.count;
        std::snprintf(line, sizeof line, "distortion resolves=%u splits=%u draws=%u vp=%u fp=%u field_matrices=%u",
            n, 2*n, s.field_draws + 2*n, 2*n, 3*n, s.matrices);
        log_(line);
        std::snprintf(line, sizeof line, "reflections strong=%u draws=%u repeated_opaque=%u vp=%u fp=%u mirror_material_draws=%u mirror_vp=%u mirror_fp=%u",
            unsigned(reflections_strong), s.reflected, s.repeated, s.vp, s.fp, s.second, s.second_vp, s.second_fp);
        log_(line);
        // Time on the CPU, including GXM submission, excluding scratch allocation and retirement.
        print("distortion_submit", s.resolve);
        print("mirror_submit", s.mirror);
    }
    print("finish", pipe_times_.finish);
    print("notification", pipe_times_.fence);
    print("lod_copy", pipe_times_.indices);
    print("hud_menu", pipe_times_.hud);
    print("display_queue", pipe_times_.present);
}
} // namespace amr::vita
#endif
