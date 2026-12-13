/* Stages libyoyo.so from the APK: its PT_LOAD segments are copied at their
 * link addresses into a heap image, group.c binds its 101 140 named slots
 * (binding_plan.inc), and gm_host.c maps it executable (guest_modules.c)
 * and runs the GameMaker runner. */
#include "diag.h"
#include "apk_assets.h"
#include "stage.h"
#include "guest_dl.h"
#include "guest_sync.h"
#include "guest_services.h"
#include "guest_files.h"
#include "guest_utf.h"
#include "group.h"
#include "gm_host.h"
#include "port_memory.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unzip.h>

#define RUNNER_ENTRY "lib/arm64-v8a/libyoyo.so"
enum { image_limit = 192 * 1024 * 1024 };
static uint16_t u16(const unsigned char *p) { return p[0] | ((uint16_t)p[1] << 8); }
static uint32_t u32(const unsigned char *p) { return u16(p) | ((uint32_t)u16(p+2) << 16); }
static uint64_t u64(const unsigned char *p) { return u32(p) | ((uint64_t)u32(p+4) << 32); }

/* Builds a private data-only image. No guest calls or executable pages. */
static int stage_elf(FILE *log, const char *name, const unsigned char *file, size_t length) {
    if (length < 64 || memcmp(file, "\177ELF\2\1", 6) ||
        u16(file+16) != 3 || u16(file+18) != 183) return 1;
    uint64_t table = u64(file+32);
    unsigned stride = u16(file+54), count = u16(file+56);
    if (stride < 56 || table > length || count > (length-table)/stride) return 2;
    uint64_t low = UINT64_MAX, high = 0;
    unsigned loads = 0;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned char *ph = file+table+i*stride;
        if (u32(ph) != 1) continue;
        uint64_t pos = u64(ph+8), va = u64(ph+16);
        uint64_t disk = u64(ph+32), mem = u64(ph+40);
        if (disk > mem || pos > length || disk > length-pos || mem > UINT64_MAX-va) return 3;
        if (va < low) low = va;
        if (va+mem > high) high = va+mem;
        ++loads;
    }
    if (!loads || low || high-low > image_limit) return 4;
    unsigned char *image = calloc(1, (size_t)high);
    if (!image) return 5;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned char *ph = file+table+i*stride;
        if (u32(ph) == 1) memcpy(image+u64(ph+16), file+u64(ph+8), (size_t)u64(ph+32));
    }
    fprintf(log,"PT_LOAD_STAGED %s segments=%u span=%llu\n",name,loads,(unsigned long long)high);
    int rc = retain_image(name,image,(size_t)high,0);
    if (rc) free(image);
    return rc;
}

static int read_entry(FILE *log, unzFile zip, const char *name) {
    unz_file_info64 info;
    int err = unzLocateFile(zip,name,1);
    if (err == UNZ_OK) err = unzGetCurrentFileInfo64(zip,&info,NULL,0,NULL,0,NULL,0);
    if (err != UNZ_OK) { fprintf(log,"ENTRY_ERROR %s %d\n",name,err); return 1; }
    if (!info.uncompressed_size || info.uncompressed_size > image_limit) {
        fprintf(log,"ENTRY_SIZE_INVALID %s\n",name); return 1;
    }
    size_t size = (size_t)info.uncompressed_size;
    unsigned char *data = malloc(size);
    if (!data) { fprintf(log,"OUT_OF_MEMORY %s %zu\n",name,size); return 1; }
    err = unzOpenCurrentFile(zip);
    if (err == UNZ_OK) {
        size_t used = 0;
        while (used < size) {
            int n = unzReadCurrentFile(zip,data+used,(unsigned)(size-used));
            if (n <= 0) { err = n ? n : UNZ_BADZIPFILE; break; }
            used += (size_t)n;
        }
        int close_err = unzCloseCurrentFile(zip);   /* checks the CRC */
        if (err == UNZ_OK) err = close_err;
    }
    if (err) fprintf(log,"DECOMPRESS_ERROR %s %d\n",name,err);
    else {
        fprintf(log,"ENTRY_CRC_OK %s bytes=%zu\n",name,size);
        diag_mark(log,"libyoyo");
        err = stage_elf(log,name,data,size);
        if (err) fprintf(log,"FORMAT_ERROR %s code=%d\n",name,err);
    }
    free(data);
    fflush(log);
    return err;
}

int stage_quick_start;

int stage_game(FILE *log, const char *path) {
    unzFile zip = unzOpen64(path);
    if (!zip) { fputs("ZIP_OPEN_FAILED\n",log); return 3; }
    if (!stage_quick_start) report_dependencies(log);
    int err = mount_apk_assets(path);
    diag_mark(log,"assets_ready");
    if (!err) err = read_entry(log,zip,RUNNER_ENTRY);
    unzClose(zip);
    if (!err) err = bind_group(log,path);
    if (!err && !stage_quick_start) {
        /* Host-side checks of the libc layer, as for Gambonanza. */
        err = verify_guest_dl(log);
        if (!err) err = guest_sync_test(log);
        if (!err) err = guestServiceTest(log);
        if (!err) err = guest_file_test(log,path);
        if (!err) err = guTest(log);
    }
    if (!err) err = gm_run(log);
    if (err) { fprintf(log,"GROUP_ERROR %d\n",err); return 3; }
    fputs("RUNNER_COMPLETE\n",log);
    return 0;
}
