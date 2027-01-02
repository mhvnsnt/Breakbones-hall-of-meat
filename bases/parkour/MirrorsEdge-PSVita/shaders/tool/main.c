// Offline shader compiler: reads the Cg sources shipped in the VPK (under
// app0:shaders), compiles each with the Vita firmware's SceShaccCg through
// VitaShaRK, and writes the GXP images to ux0:data/amr/shaders. Run once under
// Vita3K (or on a console with libshacccg.suprx) to regenerate the checked-in
// GXP files; see shaders/README.md.
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <vitashark.h>

static FILE* g_log;

static void log_line(const char* fmt, ...) {
    va_list ap;
    char buf[2048];
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (g_log) {
        fprintf(g_log, "%s\n", buf);
        fflush(g_log);
    }
    printf("%s\n", buf);
    fflush(stdout);
}

static char* read_file(const char* path, uint32_t* size) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) {
        fclose(f);
        return NULL;
    }
    char* data = (char*)malloc((size_t)n + 1);
    if (!data) {
        fclose(f);
        return NULL;
    }
    if (fread(data, 1, (size_t)n, f) != (size_t)n) {
        free(data);
        fclose(f);
        return NULL;
    }
    fclose(f);
    data[n] = '\0';
    *size = (uint32_t)n;
    return data;
}

static int compile_one(const char* name, const char* src, uint32_t size, shark_type type) {
    SceGxmProgram* p = shark_compile_shader(src, &size, type);
    const SceShaccCgCompileOutput* out = shark_get_internal_compile_output();
    if (!p || !out || out->programSize == 0) {
        log_line("compile %-8s FAILED diagnosticCount %d", name, out ? out->diagnosticCount : -1);
        if (out) {
            for (int i = 0; i < out->diagnosticCount; ++i)
                log_line("  diag %d: %s", out->diagnostics[i].level,
                         out->diagnostics[i].message ? out->diagnostics[i].message : "(null)");
        }
        return 0;
    }
    log_line("program %s discard %s", name,
             sceGxmProgramIsDiscardUsed((const SceGxmProgram*)out->programData) ? "yes" : "no");
    char path[128];
    snprintf(path, sizeof path, "ux0:data/amr/shaders/%s.gxp", name);
    // Vita3K's guest write path keeps the old length when an existing file is
    // reopened; remove first so a shorter program cannot keep a stale tail.
    sceIoRemove(path);
    FILE* f = fopen(path, "wb");
    if (!f) {
        log_line("compile %-8s ok %u bytes but fopen %s failed", name, out->programSize, path);
        return 0;
    }
    fwrite(out->programData, 1, out->programSize, f);
    fclose(f);
    log_line("compile %-8s ok %u bytes -> %s", name, out->programSize, path);
    return 1;
}

static int compile_file(const char* name, shark_type type) {
    char path[128];
    snprintf(path, sizeof path, "app0:shaders/%s.cg", name);
    uint32_t size = 0;
    char* src = read_file(path, &size);
    if (!src) {
        log_line("read %s failed", path);
        return 0;
    }
    int ok = compile_one(name, src, size, type);
    free(src);
    return ok;
}

static void compile_reflections(void) {
    uint32_t size = 0;
    char* src = read_file("app0:shaders/tex_reflection_f.cg", &size);
    char* variant = (char*)malloc(size + 128);
    if (!src || !variant) {
        log_line("read tex_reflection_f failed");
    } else {
        const char* lighting[] = {"", "_srgb", "_vc"};
        for (int i = 0; i < 3; ++i) for (int fresnel = 0; fresnel < 2; ++fresnel) {
            char name[64];
            snprintf(name, sizeof name, "tex_reflection%s%s_f", lighting[i], fresnel ? "_fresnel" : "");
            int n = snprintf(variant, 128, "#define VERTEX_LIGHT %d\n#define SRGB %d\n#define FRESNEL %d\n",
                             i == 2, i == 1, fresnel);
            memcpy(variant + n, src, size + 1);
            compile_one(name, variant, size + n, SHARK_FRAGMENT_SHADER);
        }
    }
    free(variant);
    free(src);
}

int main(void) {
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir("ux0:data/amr", 0777);
    sceIoMkdir("ux0:data/amr/shaders", 0777);
    g_log = fopen("ux0:data/amr/shadertool.log", "w");
    log_line("amr shader tool");
    // Reading the frame (FRAGCOLOR, __nativecolor) needs the extensions of the compiler, which only
    // shark_init switches on, through taiHEN. An emulator without taiHEN compiles the rest.
    int rc = shark_init(NULL);
    log_line("shark_init rc %d", rc);
    if (rc < 0) {
        rc = shark_init_simple(NULL);
        log_line("shark_init_simple rc %d", rc);
    }
    if (rc < 0) {
        rc = shark_init("ur0:data/external/libshacccg.suprx");
        log_line("shark_init external rc %d", rc);
    }
    if (rc < 0) {
        rc = shark_init("ur0:data/libshacccg.suprx");
        log_line("shark_init ur0 rc %d", rc);
    }
    log_line("version %s", sceShaccCgGetVersionString ? sceShaccCgGetVersionString() : "(none)");
    if (rc >= 0) {
#include "uber.inc"
        compile_file("particle_v", SHARK_VERTEX_SHADER);
        compile_file("particle_f", SHARK_FRAGMENT_SHADER);
        compile_file("particle_subuv_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_v", SHARK_VERTEX_SHADER);
        compile_file("tex_vc_v", SHARK_VERTEX_SHADER);
        compile_file("tex_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_lit_v", SHARK_VERTEX_SHADER);
        compile_file("tex_lit_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_char_v", SHARK_VERTEX_SHADER);
        compile_file("tex_air_v", SHARK_VERTEX_SHADER);
        compile_file("tex_air_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_glass_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_eye_shadow_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_char_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_lit_f_lean", SHARK_FRAGMENT_SHADER);
        compile_file("tex_char_f_lean", SHARK_FRAGMENT_SHADER);
        compile_file("tex_screen_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_paint_v", SHARK_VERTEX_SHADER);
        compile_file("tex_paint_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_lit_f_post", SHARK_FRAGMENT_SHADER);
        compile_file("tex_char_f_post", SHARK_FRAGMENT_SHADER);
        compile_file("grade_post_lut_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_w1_lut_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_direct_f", SHARK_FRAGMENT_SHADER);
        compile_file("haze_mesh_v", SHARK_VERTEX_SHADER);
        compile_file("haze_mesh_f", SHARK_FRAGMENT_SHADER);
        compile_file("taps_v", SHARK_VERTEX_SHADER);
        compile_file("speed3_v", SHARK_VERTEX_SHADER);
        compile_file("grade_speed_direct_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_speed3_direct_f", SHARK_FRAGMENT_SHADER);
        compile_file("light_speed_direct_f", SHARK_FRAGMENT_SHADER);
        compile_file("light_speed3_direct_f", SHARK_FRAGMENT_SHADER);
        compile_file("lens_taps_f", SHARK_FRAGMENT_SHADER);
        compile_file("lens_blur_f", SHARK_FRAGMENT_SHADER);
        compile_file("lens_join_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_hit_direct_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_hit_bare_f", SHARK_FRAGMENT_SHADER);
        compile_file("taser_field_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_taser_direct_f", SHARK_FRAGMENT_SHADER);
        compile_file("glow_f", SHARK_FRAGMENT_SHADER);
        compile_file("glow_blur_f", SHARK_FRAGMENT_SHADER);
        compile_file("glow_root_f", SHARK_FRAGMENT_SHADER);
        compile_file("glow_join_f", SHARK_FRAGMENT_SHADER);
        compile_file("fog_f", SHARK_FRAGMENT_SHADER);
        compile_file("charged_f", SHARK_FRAGMENT_SHADER);
        compile_file("over_fall_v", SHARK_VERTEX_SHADER);
        compile_file("over_fall_f", SHARK_FRAGMENT_SHADER);
        compile_file("over_fall_light_f", SHARK_FRAGMENT_SHADER);
        compile_file("over_scope_f", SHARK_FRAGMENT_SHADER);
        compile_file("fog4_f", SHARK_FRAGMENT_SHADER);
        compile_file("fog2_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_light_fog_f", SHARK_FRAGMENT_SHADER);
        compile_file("light_speed_fog_f", SHARK_FRAGMENT_SHADER);
        compile_file("light_speed3_fog_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_light_direct_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_w1_lut_fade_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_w1_lut_death_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_w1_lut_death_flat_f", SHARK_FRAGMENT_SHADER);
        compile_file("sun_haze_f", SHARK_FRAGMENT_SHADER);
        compile_file("speed_v", SHARK_VERTEX_SHADER);
        compile_file("grade_speed_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_light_speed_f", SHARK_FRAGMENT_SHADER);
        compile_file("glare_gather_f", SHARK_FRAGMENT_SHADER);
        compile_file("glare_across_f", SHARK_FRAGMENT_SHADER);
        compile_file("glare_down_f", SHARK_FRAGMENT_SHADER);
        compile_file("hit_v", SHARK_VERTEX_SHADER);
        compile_file("grade_hit_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_hit_fade_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_hit_death_f", SHARK_FRAGMENT_SHADER);
        compile_file("hit_taser_v", SHARK_VERTEX_SHADER);
        compile_file("grade_hit_taser_f", SHARK_FRAGMENT_SHADER);
        compile_file("lens_gather_f", SHARK_FRAGMENT_SHADER);
        compile_file("lens_across_f", SHARK_FRAGMENT_SHADER);
        compile_file("lens_down_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_light_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_light_fade_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_light_death_f", SHARK_FRAGMENT_SHADER);
        compile_file("grade_w1_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_char_f_nograde", SHARK_FRAGMENT_SHADER);
        compile_file("tex_lit_f_nograde", SHARK_FRAGMENT_SHADER);
        compile_file("grade_post_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_f_opaque", SHARK_FRAGMENT_SHADER);
        compile_file("tex_lit_f_opaque", SHARK_FRAGMENT_SHADER);
        compile_file("tex_lit_f_lean_opaque", SHARK_FRAGMENT_SHADER);
        compile_file("tex_lit_f_post_opaque", SHARK_FRAGMENT_SHADER);
        compile_file("tex_lit_half_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_lit_half_srgb_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_lit_f_nograde_opaque", SHARK_FRAGMENT_SHADER);
        compile_file("tex_char_f_opaque", SHARK_FRAGMENT_SHADER);
        compile_file("tex_char_f_lean_opaque", SHARK_FRAGMENT_SHADER);
        compile_file("tex_char_f_post_opaque", SHARK_FRAGMENT_SHADER);
        compile_file("tex_char_f_nograde_opaque", SHARK_FRAGMENT_SHADER);
        compile_file("tex_beam_v", SHARK_VERTEX_SHADER);
        compile_file("tex_beam_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_beam_noise_v", SHARK_VERTEX_SHADER);
        compile_file("tex_beam_noise_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_beam_plane_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_beam_slow_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_beam_noise_slow_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_add_f", SHARK_FRAGMENT_SHADER);
        compile_file("particle_look_v", SHARK_VERTEX_SHADER);
        compile_file("particle_look_mesh_v", SHARK_VERTEX_SHADER);
        compile_file("particle_look_f", SHARK_FRAGMENT_SHADER);
        compile_file("particle_look2_f", SHARK_FRAGMENT_SHADER);
        compile_file("particle_look_behind_f", SHARK_FRAGMENT_SHADER);
        compile_file("particle_look2_behind_f", SHARK_FRAGMENT_SHADER);
        compile_file("particle_smoke_f", SHARK_FRAGMENT_SHADER);
        compile_file("particle_smoke2_f", SHARK_FRAGMENT_SHADER);
        compile_file("particle_join_v", SHARK_VERTEX_SHADER);
        compile_file("particle_join_f", SHARK_FRAGMENT_SHADER);
        compile_file("particle_clear_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_waves_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_water_v", SHARK_VERTEX_SHADER);
        compile_file("tex_water_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_water_distort_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_mirror_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_move_lit_v", SHARK_VERTEX_SHADER);
        compile_file("tex_move_vc_v", SHARK_VERTEX_SHADER);
        compile_file("distort_add_v", SHARK_VERTEX_SHADER);
        compile_file("distort_add_f", SHARK_FRAGMENT_SHADER);
        compile_file("distort_apply_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_flare_v", SHARK_VERTEX_SHADER);
        compile_file("tex_flare_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_flare_two_f", SHARK_FRAGMENT_SHADER);
        compile_file("ui_column_f", SHARK_FRAGMENT_SHADER);
        compile_file("ui_veil_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_decal_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_decal_bright_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_haze_v", SHARK_VERTEX_SHADER);
        compile_file("tex_lit_lamp_v", SHARK_VERTEX_SHADER);
        compile_file("tex_vc_lamp_v", SHARK_VERTEX_SHADER);
        compile_file("tex_emission_v", SHARK_VERTEX_SHADER);
        compile_file("tex_reflection_v", SHARK_VERTEX_SHADER);
        compile_file("tex_haze_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_lit_lamp_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_lit_lamp_srgb_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_vc_lamp_f", SHARK_FRAGMENT_SHADER);
        compile_file("tex_emission_f", SHARK_FRAGMENT_SHADER);
        compile_reflections();

    }
    log_line("done");
    if (g_log) fclose(g_log);
    sceKernelExitProcess(0);
    return 0;
}
