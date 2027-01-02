// A separate startup SELF. LoadExec tears down this address space before
// any chapter starts, including the TLS library, heaps and dialog surfaces.
#include "native.h"
#include <psp2/appmgr.h>
#include <psp2/apputil.h>
#include <psp2/display.h>
#include <psp2/gxm.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/message_dialog.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

unsigned int _newlib_heap_size_user = 24u << 20;
unsigned int sceUserMainThreadStackSize = 512u << 10;

static struct {
    Release release;
    atomic_int done, percent;
    int result, unmounted, storage;
} task;

void up_progress(int value) { atomic_store(&task.percent, value); }

static int release_mount(void) {
    task.unmounted = sceAppMgrUmount("app0:") == 0;
    return task.unmounted;
}

static int flush(int meta) {
    int ok = sceIoSync("ux0:", 0) >= 0;
    if (meta && sceIoSync("ur0:", 0) < 0) ok = 0;
    return ok;
}

static int space(int meta, uint64_t bytes) {
    uint64_t total, available;
    task.storage = sceAppMgrGetDevInfo(meta ? "ur0:" : "ux0:", &total, &available) < 0 ||
                   available < bytes + (1u << 20);
    return !task.storage;
}

static int worker(SceSize size, void *arg) {
    (void)size;
    (void)arg;
    const Install paths = {"ux0:app/MEDGE0001", "ux0:data/MirrorsEdge/updater_tmp", "ux0:data/MirrorsEdge/updater_bak",
        "ur0:appmeta/MEDGE0001", "ur0:appmeta/MEDGE0001_updater_tmp",
        space, up_fetch, release_mount, sceIoRename, flush, up_progress};
    task.result = up_install(&paths, &task.release, up_version(ME_VITA_APP_VER));
    atomic_store(&task.done, 1);
    return 0;
}

enum {
    WIDTH = 960, HEIGHT = 544, FRAME = WIDTH*HEIGHT*4,
    ALIGNMENT = 256 * 1024, SURFACE = (FRAME + ALIGNMENT - 1) & ~(ALIGNMENT - 1)
};
_Static_assert(SURFACE >= FRAME && SURFACE % ALIGNMENT == 0, "CDRAM surface alignment");
static struct {
    SceUID block;
    unsigned char *pixels;
    SceGxmSyncObject *sync[2];
    int front, queued;
    atomic_int failed;
} screen = {.block = -1};

static void display(const void *data) {
    SceDisplayFrameBuf frame = {0};
    frame.size = sizeof frame;
    frame.base = *(void *const *)data;
    frame.pitch = frame.width = WIDTH;
    frame.height = HEIGHT;
    frame.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
    if (sceDisplaySetFrameBuf(&frame, SCE_DISPLAY_SETBUF_NEXTFRAME) < 0 ||
        sceDisplayWaitSetFrameBuf() < 0) atomic_store(&screen.failed, 1);
}

static void close_screen(void) {
    // Drain callbacks and wait for scanout to detach before freeing CDRAM.
    // If the display refuses, leave live surfaces to process teardown.
    if (screen.queued && (sceGxmDisplayQueueFinish() < 0 ||
        sceDisplaySetFrameBuf(NULL, SCE_DISPLAY_SETBUF_NEXTFRAME) < 0 ||
        sceDisplayWaitSetFrameBuf() < 0)) return;
    for (int i = 0; i < 2; ++i) {
        if (screen.sync[i]) sceGxmSyncObjectDestroy(screen.sync[i]);
        screen.sync[i] = NULL;
    }
    if (screen.pixels) sceGxmUnmapMemory(screen.pixels);
    if (screen.block >= 0) sceKernelFreeMemBlock(screen.block);
    screen.block = -1;
    screen.pixels = NULL;
    screen.front = screen.queued = 0;
    atomic_store(&screen.failed, 0);
    sceGxmTerminate();
    sceAppUtilShutdown();
}

static int init_screen(void) {
    SceAppUtilInitParam init = {0};
    SceAppUtilBootParam boot = {0};
    if (sceAppUtilInit(&init, &boot) < 0) return 0;
    SceGxmInitializeParams gxm = {0};
    gxm.displayQueueMaxPendingCount = 1;
    gxm.displayQueueCallback = display;
    gxm.displayQueueCallbackDataSize = sizeof(void *);
    gxm.parameterBufferSize = SCE_GXM_DEFAULT_PARAMETER_BUFFER_SIZE;
    if (sceGxmInitialize(&gxm) < 0) {
        sceAppUtilShutdown();
        return 0;
    }
    screen.block = sceKernelAllocMemBlock("ME Dialog", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                                          2*SURFACE, NULL);
    void *base;
    if (screen.block < 0 || sceKernelGetMemBlockBase(screen.block, &base) < 0 ||
        (uintptr_t)base % ALIGNMENT ||
        sceGxmMapMemory(base, 2*SURFACE, SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE) < 0)
        goto fail;
    screen.pixels = base;
    if (sceGxmSyncObjectCreate(&screen.sync[0]) < 0 || sceGxmSyncObjectCreate(&screen.sync[1]) < 0)
        goto fail;
    return 1;
fail:
    close_screen();
    return 0;
}

static int present(void) {
    int back = 1-screen.front;
    void *pixels = screen.pixels + back*SURFACE;
    memset(pixels, 0, FRAME);
    SceCommonDialogUpdateParam update = {0};
    update.renderTarget.colorSurfaceData = pixels;
    update.renderTarget.surfaceType = SCE_GXM_COLOR_SURFACE_LINEAR;
    update.renderTarget.colorFormat = SCE_GXM_COLOR_FORMAT_A8B8G8R8;
    update.renderTarget.width = update.renderTarget.strideInPixels = WIDTH;
    update.renderTarget.height = HEIGHT;
    update.displaySyncObject = screen.sync[back];
    if (sceCommonDialogUpdate(&update) < 0 ||
        sceGxmDisplayQueueAddEntry(screen.sync[screen.front], screen.sync[back], &pixels) < 0) return 0;
    screen.queued = 1;
    if (sceGxmDisplayQueueFinish() < 0 || atomic_load(&screen.failed)) return 0;
    screen.front = back;
    return 1;
}

static int open_dialog(const char *text, int question, int progress) {
    SceMsgDialogParam param;
    sceMsgDialogParamInit(&param);
    SceMsgDialogUserMessageParam msg = {0};
    SceMsgDialogProgressBarParam bar = {0};
    if (progress) {
        bar.barType = SCE_MSG_DIALOG_PROGRESSBAR_TYPE_PERCENTAGE;
        bar.msg = (const SceChar8 *)text;
        param.mode = SCE_MSG_DIALOG_MODE_PROGRESS_BAR;
        param.progBarParam = &bar;
    } else {
        msg.buttonType = question ? SCE_MSG_DIALOG_BUTTON_TYPE_YESNO : SCE_MSG_DIALOG_BUTTON_TYPE_OK;
        msg.msg = (const SceChar8 *)text;
        param.mode = SCE_MSG_DIALOG_MODE_USER_MSG;
        param.userMsgParam = &msg;
    }
    return sceMsgDialogInit(&param) == 0;
}

static int message(const char *text, int question) {
    if (!open_dialog(text, question, 0)) return 0;
    int ok = 1;
    while (sceMsgDialogGetStatus() == SCE_COMMON_DIALOG_STATUS_RUNNING) {
        if (!present()) {
            ok = 0;
            sceMsgDialogAbort();
            break;
        }
    }
    SceMsgDialogResult result = {0};
    int accepted = ok && sceMsgDialogGetResult(&result) == 0 &&
        result.result == SCE_COMMON_DIALOG_RESULT_OK && result.buttonId == SCE_MSG_DIALOG_BUTTON_ID_YES;
    sceMsgDialogTerm();
    return accepted;
}

static void install(void) {
    if (!open_dialog("Downloading and verifying… Keep the game open.", 0, 1)) return;
    SceUID thread = sceKernelCreateThread("MEUpdate", worker, 0x10000110, 512*1024, 0, 0, NULL);
    if (thread < 0 || sceKernelStartThread(thread, 0, NULL) < 0) {
        if (thread >= 0) sceKernelDeleteThread(thread);
        sceMsgDialogAbort();
        sceMsgDialogTerm();
        return;
    }
    int closing = 0;
    while (sceMsgDialogGetStatus() == SCE_COMMON_DIALOG_STATUS_RUNNING) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
        sceMsgDialogProgressBarSetValue(SCE_MSG_DIALOG_PROGRESSBAR_TARGET_BAR_DEFAULT,
                                        atomic_load(&task.percent));
        if (!closing && atomic_load(&task.done)) {
            if (sceMsgDialogClose() < 0) {
                sceMsgDialogAbort();
                break;
            }
            closing = 1;
        }
        if (!present()) {
            sceMsgDialogAbort();
            break;
        }
    }
    sceMsgDialogTerm();
    sceKernelWaitThreadEnd(thread, NULL, NULL);
    sceKernelDeleteThread(thread);
}

static int resume_game(void) {
    char marker[] = "--me-updater-done";
    char *args[] = {marker, NULL};
    return sceAppMgrLoadExec("app0:/eboot.bin", args, NULL);
}

int main(int argc, char **argv) {
    if (argc < 2 || strcmp(argv[1], ME_VITA_APP_VER) || !up_check(&task.release) || !init_screen())
        return resume_game();
    char text[SCE_MSG_DIALOG_USER_MSG_SIZE];
    const Release *r = &task.release;
    unsigned tenths = (r->bytes*10u + 524288u) >> 20;
    snprintf(text, sizeof text, "Mirror's Edge  " ME_VITA_APP_VER " → %s  (%u.%u MiB)\n\n%s\n\n"
             "Download from GitHub and restart?", r->tag, tenths/10, tenths%10, r->notes);
    if (!message(text, 1)) {
        close_screen();
        return resume_game();
    }
    install();
    const char *notice = up_install_message(task.result, task.storage);
    if (notice) message(notice, 0);
    close_screen();
    if (task.result == UP_RECOVER) return 1;
    if (resume_game() < 0 && task.unmounted && !screen.queued && init_screen()) {
        message("Reopen Mirror's Edge from LiveArea.", 0);
        close_screen();
    }
    return 0;
}
