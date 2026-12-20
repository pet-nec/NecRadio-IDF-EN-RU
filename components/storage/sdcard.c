#include "esp_attr.h"
#include "sdcard.h"

#include "board.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_vfs_fat.h"
#include "diskio_impl.h"
#include "esp_partition.h"
#include "ff.h"
#include "sdmmc_cmd.h"
#include "driver/gpio.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "driver/spi_master.h"
#include "stations.h"
#include "nr_lang.h"

void __attribute__((weak)) ui_redraw(void) {}
void __attribute__((weak)) player_stop(void) {}
int __attribute__((weak)) player_source(void) { return -1; }

#include <ctype.h>
#include <dirent.h>
#include <stdlib.h>
#include <strings.h>
#include "esp_random.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *TAG = "sd";

typedef struct {
    char path[160];
    char title[96];
    uint8_t dir;
    uint8_t up;
    uint8_t pl;   /* a playlist file (.m3u/.m3u8/.pls), opened like a folder */
} sd_file_t;

static sdmmc_card_t *s_card;
static bool s_sd;
static bool s_bus_ready;
static spi_host_device_t s_spi_host;
static sdmmc_host_t s_host;
static sdspi_device_config_t s_slot;
static int s_watch;
static char s_boot_msg[24];  /* sd_init() */
static bool s_usb;
static const char *s_mount = SD_MOUNT;
/* big lists live in PSRAM: internal RAM is needed by WiFi, lwIP and DMA */
EXT_RAM_BSS_ATTR static sd_file_t s_files[SD_MAX_FILES];
static int s_n;
static int s_mode;               /* play order, see sd_set_play_mode() */
static uint64_t s_shuffle_done;  /* shuffle: files of this list already played */
static int s_play = -1;
static char s_play_path[160];
static char s_browse[160];
static SemaphoreHandle_t s_fs;
static volatile int s_upload_busy;

void sd_fs_lock(void)
{
    if (!s_fs) {
        s_fs = xSemaphoreCreateMutex();
    }
    if (s_fs) {
        xSemaphoreTake(s_fs, portMAX_DELAY);
    }
}

void sd_fs_unlock(void)
{
    if (s_fs) {
        xSemaphoreGive(s_fs);
    }
}

void sd_upload_set_busy(bool on)
{
    s_upload_busy = on ? 1 : 0;
}

bool sd_upload_busy(void)
{
    return s_upload_busy != 0;
}

const char *sd_write_mount(void)
{
    if (s_mount && s_mount[0]) {
        return s_mount;
    }
    if (s_sd) {
        return SD_MOUNT;
    }
    if (s_usb) {
        return USB_MOUNT;
    }
    return NULL;
}

static bool audio_ext(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot || !dot[1]) {
        return false;
    }
    char ext[8];
    size_t n = 0;
    for (const char *p = dot + 1; *p && n + 1 < sizeof(ext); p++) {
        ext[n++] = (char)tolower((unsigned char)*p);
    }
    ext[n] = 0;
    return !strcmp(ext, "mp3") || !strcmp(ext, "aac") || !strcmp(ext, "wav") || !strcmp(ext, "m4a") ||
           !strcmp(ext, "flac") || !strcmp(ext, "ogg") || !strcmp(ext, "opus");
}

static bool playlist_ext(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (!strcasecmp(dot, ".m3u") || !strcasecmp(dot, ".m3u8") || !strcasecmp(dot, ".pls"));
}

/* "Track 2" before "Track 10", case-insensitive */
static int nat_cmp(const char *a, const char *b)
{
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            while (*a == '0' && isdigit((unsigned char)a[1])) {
                a++;
            }
            while (*b == '0' && isdigit((unsigned char)b[1])) {
                b++;
            }
            const char *ea = a;
            const char *eb = b;
            while (isdigit((unsigned char)*ea)) {
                ea++;
            }
            while (isdigit((unsigned char)*eb)) {
                eb++;
            }
            if (ea - a != eb - b) {
                return (int)((ea - a) - (eb - b));
            }
            int c = strncmp(a, b, (size_t)(ea - a));
            if (c) {
                return c;
            }
            a = ea;
            b = eb;
            continue;
        }
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) {
            return ca - cb;
        }
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static int item_cmp(const void *x, const void *y)
{
    return nat_cmp(((const sd_file_t *)x)->title, ((const sd_file_t *)y)->title);
}

static void make_title(const char *name, char *out, size_t n)
{
    const char *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    strlcpy(out, base, n);
    char *dot = strrchr(out, '.');
    if (dot) {
        *dot = 0;
    }
}

static bool mayak_name_eq(const char *name, int hour)
{
    char want[32];
    snprintf(want, sizeof(want), "mayak-%02d-00.mp3", hour);
    size_t n = strlen(want);
    if (!name || strlen(name) != n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char a = name[i];
        char b = want[i];
        if (a >= 'A' && a <= 'Z') {
            a = (char)(a - 'A' + 'a');
        }
        if (b >= 'A' && b <= 'Z') {
            b = (char)(b - 'A' + 'a');
        }
        if (a != b) {
            return false;
        }
    }
    return true;
}

static bool mayak_try(const char *card_path, char *out, size_t n)
{
    char vfs[192];
    sd_vfs_from_card(card_path, vfs, sizeof(vfs));
    FILE *f = fopen(vfs, "rb");
    if (!f) {
        return false;
    }
    fclose(f);
    strlcpy(out, card_path, n);
    return true;
}

static bool mayak_scan(const char *dir, int hour, char *out, size_t n)
{
    char vfs[192];
    if (dir && dir[0]) {
        sd_vfs_from_card(dir, vfs, sizeof(vfs));
    } else {
        strlcpy(vfs, SD_MOUNT, sizeof(vfs));
    }
    DIR *d = opendir(vfs);
    if (!d) {
        return false;
    }
    struct dirent *e;
    bool found = false;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' || e->d_type == DT_DIR) {
            continue;
        }
        if (!mayak_name_eq(e->d_name, hour)) {
            continue;
        }
        if (dir && dir[0]) {
            snprintf(out, n, "%s/%s", dir, e->d_name);
        } else {
            snprintf(out, n, "/%s", e->d_name);
        }
        found = true;
        break;
    }
    closedir(d);
    return found;
}

/* Built-in chimes: partition "storage" (partitions.csv), a read-only FAT image made from
 * chime/<lang>/ at build time. Mounted at boot (chime_fs_start from sd_init). A radio whose
 * partition table predates it (updated over the network only) has no such partition: the
 * lookup then just fails.
 *
 * The callers (ui task, httpd, the player's fetch task) have their stacks in PSRAM. Anything
 * that switches the cache off or freezes it while such a task runs asserts in IDF and the
 * radio reboots (it did on "Check now" and on the hourly chime):
 *  - esp_partition_read / esp_vfs_fat_spiflash_mount_ro (flash read, cache off);
 *  - esp_partition_mmap itself (the MMU update freezes the cache, esp_cache_utils.c).
 * So the partition is mapped once by a short task with an internal-RAM stack (xTaskCreate),
 * and FatFs reads sectors from the mapping with memcpy, through the cache: that part is safe
 * from any task. */
#define CHIME_SECTOR 4096 /* CONFIG_FATFS_SECTOR_4096; fatfsgen --sector_size 4096 */
enum { CHIME_FS_NONE, CHIME_FS_BUSY, CHIME_FS_OK, CHIME_FS_FAIL };
static volatile int s_chime_fs;
static portMUX_TYPE s_chime_fs_mux = portMUX_INITIALIZER_UNLOCKED;
static const uint8_t *s_chime_map;
static uint32_t s_chime_sectors;

static DSTATUS chime_disk_init(BYTE pdrv)
{
    (void)pdrv;
    return STA_PROTECT;
}

static DSTATUS chime_disk_status(BYTE pdrv)
{
    (void)pdrv;
    return STA_PROTECT;
}

static DRESULT chime_disk_read(BYTE pdrv, BYTE *buff, uint32_t sector, UINT count)
{
    (void)pdrv;
    if (!s_chime_map || sector >= s_chime_sectors || count > s_chime_sectors - sector) {
        return RES_PARERR;
    }
    memcpy(buff, s_chime_map + (size_t)sector * CHIME_SECTOR, (size_t)count * CHIME_SECTOR);
    return RES_OK;
}

static DRESULT chime_disk_write(BYTE pdrv, const BYTE *buff, uint32_t sector, UINT count)
{
    (void)pdrv;
    (void)buff;
    (void)sector;
    (void)count;
    return RES_WRPRT;
}

static DRESULT chime_disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    (void)pdrv;
    switch (cmd) {
    case CTRL_SYNC:
        return RES_OK;
    case GET_SECTOR_COUNT:
        *(LBA_t *)buff = s_chime_sectors;
        return RES_OK;
    case GET_SECTOR_SIZE:
        *(WORD *)buff = CHIME_SECTOR;
        return RES_OK;
    case GET_BLOCK_SIZE:
        *(DWORD *)buff = 1;
        return RES_OK;
    default:
        return RES_PARERR;
    }
}

static const ff_diskio_impl_t s_chime_disk = {
    .init = chime_disk_init,
    .status = chime_disk_status,
    .read = chime_disk_read,
    .write = chime_disk_write,
    .ioctl = chime_disk_ioctl,
};

static esp_err_t chime_fs_mount_mapped(void)
{
    const esp_partition_t *part =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "storage");
    if (!part) {
        return ESP_ERR_NOT_FOUND;
    }
    const void *map = NULL;
    esp_partition_mmap_handle_t map_handle;
    esp_err_t err = esp_partition_mmap(part, 0, part->size, ESP_PARTITION_MMAP_DATA, &map, &map_handle);
    if (err != ESP_OK) {
        return err;
    }
    BYTE pdrv = FF_DRV_NOT_USED;
    err = ff_diskio_get_drive(&pdrv);
    if (err != ESP_OK) {
        esp_partition_munmap(map_handle);
        return err;
    }
    s_chime_map = map;
    s_chime_sectors = part->size / CHIME_SECTOR;
    ff_diskio_register(pdrv, &s_chime_disk);
    char drv[3] = {(char)('0' + pdrv), ':', 0};
    const esp_vfs_fat_conf_t conf = {
        .base_path = CHIME_MOUNT,
        .fat_drive = drv,
        .max_files = 2,
    };
    FATFS *fs = NULL;
    err = esp_vfs_fat_register_cfg(&conf, &fs);
    if (err == ESP_OK) {
        FRESULT fr = f_mount(fs, drv, 1);
        if (fr == FR_OK) {
            return ESP_OK;
        }
        ESP_LOGW(TAG, "storage partition: f_mount %d", (int)fr);
        f_mount(NULL, drv, 0);
        esp_vfs_fat_unregister_path(CHIME_MOUNT);
        err = ESP_FAIL;
    }
    ff_diskio_unregister(pdrv);
    s_chime_map = NULL;
    s_chime_sectors = 0;
    esp_partition_munmap(map_handle);
    return err;
}

/* Runs with an internal-RAM stack (xTaskCreate): mmap and munmap may freeze the cache. */
static void chime_mount_task(void *arg)
{
    (void)arg;
    esp_err_t err = chime_fs_mount_mapped();
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "built-in chimes mounted at " CHIME_MOUNT);
    } else {
        ESP_LOGI(TAG, "no built-in chimes (storage partition: %s)", esp_err_to_name(err));
    }
    s_chime_fs = (err == ESP_OK) ? CHIME_FS_OK : CHIME_FS_FAIL;
    vTaskDelete(NULL);
}

/* Starts the mount once, does not wait. */
static void chime_fs_start(void)
{
    portENTER_CRITICAL(&s_chime_fs_mux);
    int st = s_chime_fs;
    if (st == CHIME_FS_NONE) {
        s_chime_fs = CHIME_FS_BUSY;
    }
    portEXIT_CRITICAL(&s_chime_fs_mux);
    if (st != CHIME_FS_NONE) {
        return;
    }
    if (xTaskCreate(chime_mount_task, "chimemnt", 4096, NULL, 3, NULL) != pdPASS) {
        ESP_LOGW(TAG, "no task for the chime mount");
        s_chime_fs = CHIME_FS_FAIL;
    }
}

static bool chime_fs_mount(void)
{
    chime_fs_start();
    for (int i = 0; i < 200 && s_chime_fs == CHIME_FS_BUSY; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return s_chime_fs == CHIME_FS_OK;
}

/* /chime/<radio language>/mayak-HH-00.mp3, then the Russian set (the only one built in now). */
static bool chime_find_builtin(int hour, char *out, size_t n)
{
    if (!chime_fs_mount()) {
        return false;
    }
    const char *langs[] = {NR_LANG_CODE, "ru"};
    for (size_t i = 0; i < sizeof(langs) / sizeof(langs[0]); i++) {
        if (i > 0 && !strcmp(langs[i], langs[0])) {
            continue;
        }
        char path[64];
        snprintf(path, sizeof(path), CHIME_MOUNT "/%s/mayak-%02d-00.mp3", langs[i], hour);
        FILE *f = fopen(path, "rb");
        if (f) {
            fclose(f);
            strlcpy(out, path, n);
            return true;
        }
    }
    return false;
}

static bool sd_find_mayak_card(int hour, char *card_path, size_t n)
{
    if (!s_sd && !s_usb) {
        return false;
    }
    char direct[64];
    snprintf(direct, sizeof(direct), "/mayak/mayak-%02d-00.mp3", hour);
    if (mayak_try(direct, card_path, n)) {
        return true;
    }
    snprintf(direct, sizeof(direct), "/mayak-%02d-00.mp3", hour);
    if (mayak_try(direct, card_path, n)) {
        return true;
    }
    snprintf(direct, sizeof(direct), "/music/mayak-%02d-00.mp3", hour);
    if (mayak_try(direct, card_path, n)) {
        return true;
    }
    const char *dirs[] = {"/mayak", "/music", "/sd-mayak/mayak", ""};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        if (mayak_scan(dirs[i], hour, card_path, n)) {
            return true;
        }
    }
    return false;
}

/* A file on the SD card / USB stick wins (the user's own chimes), then the built-in set. */
bool sd_find_mayak(int hour, char *card_path, size_t n)
{
    if (!card_path || n < 16 || hour < 0 || hour > 23) {
        return false;
    }
    return sd_find_mayak_card(hour, card_path, n) || chime_find_builtin(hour, card_path, n);
}

void sd_vfs_from_card(const char *card_path, char *out, size_t n)
{
    if (!card_path || !out || n < 8) {
        if (out && n) {
            out[0] = 0;
        }
        return;
    }
    if (!strncmp(card_path, "/sd", 3) || !strncmp(card_path, "/usb", 4) ||
        !strncmp(card_path, CHIME_MOUNT "/", sizeof(CHIME_MOUNT))) {
        strlcpy(out, card_path, n);
        return;
    }
    if (card_path[0] == '/') {
        snprintf(out, n, "%s%s", s_mount, card_path);
    } else {
        snprintf(out, n, "%s/%s", s_mount, card_path);
    }
}

static void log_mayak(void)
{
    DIR *d = opendir(SD_MOUNT "/mayak");
    if (!d) {
        ESP_LOGI(TAG, "/mayak folder not found (hourly chime)");
        return;
    }
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') {
            continue;
        }
        ESP_LOGI(TAG, "mayak: %s", e->d_name);
        n++;
    }
    closedir(d);
    ESP_LOGI(TAG, "/mayak files=%d", n);
}

static int join_path(char *out, size_t n, const char *dir, const char *name)
{
    size_t dl = strlen(dir);
    size_t nl = strlen(name);
    if (n < 4 || dl + 1 + nl + 1 > n) {
        return 0;
    }
    memcpy(out, dir, dl);
    out[dl] = '/';
    memcpy(out + dl + 1, name, nl + 1);
    return 1;
}

static bool entry_is_dir(const char *vfs_dir, const struct dirent *e)
{
    if (e->d_type == DT_DIR) {
        return true;
    }
    if (e->d_type == DT_REG) {
        return false;
    }
    char path[420];
    struct stat st;
    if (!join_path(path, sizeof(path), vfs_dir, e->d_name)) {
        return false;
    }
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static void add_item(const char *path, const char *title, int dir, int up)
{
    if (s_n >= SD_MAX_FILES) {
        return;
    }
    strlcpy(s_files[s_n].path, path ? path : "", sizeof(s_files[s_n].path));
    strlcpy(s_files[s_n].title, title ? title : "", sizeof(s_files[s_n].title));
    s_files[s_n].dir = dir ? 1 : 0;
    s_files[s_n].up = up ? 1 : 0;
    s_files[s_n].pl = 0;
    s_n++;
}

static int at_volume_root(void)
{
    return !strcmp(s_browse, SD_MOUNT) || !strcmp(s_browse, USB_MOUNT);
}

static int show_up(void)
{
    if (!s_browse[0]) {
        return 0;
    }
    if (!at_volume_root()) {
        return 1;
    }
    return s_sd && s_usb;
}

static void browse_up(void)
{
    if (!s_browse[0] || at_volume_root()) {
        s_browse[0] = 0;
        return;
    }
    char *slash = strrchr(s_browse, '/');
    if (!slash || slash == s_browse) {
        s_browse[0] = 0;
        return;
    }
    *slash = 0;
}

static void list_browse(void)
{
    if (show_up()) {
        add_item("", "..", 1, 1);
    }
    int first = s_n;
    DIR *d = opendir(s_browse);
    if (!d) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL && s_n < SD_MAX_FILES) {
        if (e->d_name[0] == '.') {
            continue;
        }
        int dir = entry_is_dir(s_browse, e);
        int pl = !dir && playlist_ext(e->d_name);
        if (!dir && !pl) {
            continue;
        }
        char path[160];
        char title[96];
        if (!join_path(path, sizeof(path), s_browse, e->d_name)) {
            continue;
        }
        strlcpy(title, e->d_name, sizeof(title) - 1);
        size_t tn = strlen(title);
        if (tn + 1 < sizeof(title)) {
            title[tn] = '/';
            title[tn + 1] = 0;
        }
        add_item(path, title, 1, 0);
        s_files[s_n - 1].pl = pl ? 1 : 0;
    }
    closedir(d);
    int files = s_n;
    d = opendir(s_browse);
    if (!d) {
        return;
    }
    while ((e = readdir(d)) != NULL && s_n < SD_MAX_FILES) {
        if (e->d_name[0] == '.' || entry_is_dir(s_browse, e) || !audio_ext(e->d_name)) {
            continue;
        }
        char path[160];
        char title[96];
        if (!join_path(path, sizeof(path), s_browse, e->d_name)) {
            continue;
        }
        make_title(e->d_name, title, sizeof(title));
        add_item(path, title, 0, 0);
    }
    closedir(d);
    /* FAT returns entries in the order they were written: sort by name like a PC does,
     * folders (and playlists) first, then the tracks ("2" before "10") */
    qsort(&s_files[first], (size_t)(files - first), sizeof(s_files[0]), item_cmp);
    qsort(&s_files[files], (size_t)(s_n - files), sizeof(s_files[0]), item_cmp);
}

/* ---- playlists (.m3u / .m3u8 / .pls): opened like a folder, order kept ---- */

static const char *volume_root(const char *path)
{
    return !strncmp(path, USB_MOUNT, strlen(USB_MOUNT)) ? USB_MOUNT : SD_MOUNT;
}

/* "a/./b/../c" -> "a/c" in place */
static void norm_path(char *p)
{
    char *out = p;
    const char *in = p;
    while (*in) {
        if (in[0] == '/' && in[1] == '.' && (in[2] == '/' || !in[2])) {
            in += 2;
            continue;
        }
        if (in[0] == '/' && in[1] == '.' && in[2] == '.' && (in[3] == '/' || !in[3])) {
            in += 3;
            while (out > p && *(out - 1) != '/') {
                out--;
            }
            if (out > p) {
                out--;  /* drop the slash too */
            }
            continue;
        }
        *out++ = *in++;
    }
    *out = 0;
}

static void pl_add(const char *pl_dir, const char *root, char *entry, const char *title)
{
    /* trim, Windows slashes */
    while (*entry == ' ' || *entry == '\t') {
        entry++;
    }
    size_t n = strlen(entry);
    while (n && (entry[n - 1] == '\r' || entry[n - 1] == '\n' || entry[n - 1] == ' ')) {
        entry[--n] = 0;
    }
    if (!n || strstr(entry, "://")) {
        return;  /* empty, or a stream URL: not a file on this drive */
    }
    for (char *c = entry; *c; c++) {
        if (*c == '\\') {
            *c = '/';
        }
    }
    const char *rel = entry;
    if (isalpha((unsigned char)rel[0]) && rel[1] == ':') {
        rel += 2;  /* "D:/Music/x.mp3" from a PC: the same path from the drive root */
    }
    char full[320];
    if (rel[0] == '/') {
        snprintf(full, sizeof(full), "%s%s", root, rel);
    } else {
        snprintf(full, sizeof(full), "%s/%s", pl_dir, rel);
    }
    norm_path(full);
    struct stat st;
    if (stat(full, &st) != 0) {
        /* other folder layout on the PC: try the file next to the playlist */
        const char *base = strrchr(rel, '/');
        snprintf(full, sizeof(full), "%s/%s", pl_dir, base ? base + 1 : rel);
        if (stat(full, &st) != 0) {
            return;
        }
    }
    if (strlen(full) >= sizeof(s_files[0].path) || !audio_ext(full)) {
        return;
    }
    char t[96];
    if (title && title[0]) {
        strlcpy(t, title, sizeof(t));
    } else {
        make_title(full, t, sizeof(t));
    }
    add_item(full, t, 0, 0);
}

static bool browse_is_playlist(void)
{
    struct stat st;
    return s_browse[0] && playlist_ext(s_browse) && stat(s_browse, &st) == 0 && S_ISREG(st.st_mode);
}

static void list_playlist(void)
{
    add_item("", "..", 1, 1);
    FILE *f = fopen(s_browse, "r");
    if (!f) {
        return;
    }
    char dir[160];
    strlcpy(dir, s_browse, sizeof(dir));
    char *sl = strrchr(dir, '/');
    if (sl) {
        *sl = 0;
    }
    const char *root = volume_root(s_browse);
    const char *dot = strrchr(s_browse, '.');
    int pls = dot && !strcasecmp(dot, ".pls");
    char *line = malloc(512);
    char *pend = malloc(320);  /* .pls: FileN waits for its TitleN */
    if (!line || !pend) {
        free(line);
        free(pend);
        fclose(f);
        return;
    }
    pend[0] = 0;
    char title[96] = {0};
    int first = 1;
    while (s_n < SD_MAX_FILES && fgets(line, 512, f)) {
        char *l = line;
        if (first && (uint8_t)l[0] == 0xEF && (uint8_t)l[1] == 0xBB && (uint8_t)l[2] == 0xBF) {
            l += 3;  /* UTF-8 BOM */
        }
        first = 0;
        size_t n = strlen(l);
        while (n && (l[n - 1] == '\r' || l[n - 1] == '\n')) {
            l[--n] = 0;
        }
        if (pls) {
            char *eq = strchr(l, '=');
            if (!eq) {
                continue;
            }
            if (!strncasecmp(l, "File", 4)) {
                if (pend[0]) {
                    pl_add(dir, root, pend, title);
                }
                strlcpy(pend, eq + 1, 320);
                title[0] = 0;
            } else if (!strncasecmp(l, "Title", 5)) {
                strlcpy(title, eq + 1, sizeof(title));
            }
            continue;
        }
        if (l[0] == '#') {
            if (!strncasecmp(l, "#EXTINF:", 8)) {
                const char *c = strchr(l, ',');
                strlcpy(title, c ? c + 1 : "", sizeof(title));
            }
            continue;
        }
        pl_add(dir, root, l, title);
        title[0] = 0;
    }
    if (pls && pend[0] && s_n < SD_MAX_FILES) {
        pl_add(dir, root, pend, title);
    }
    free(line);
    free(pend);
    fclose(f);
}

static void restore_play(const char *was)
{
    s_play = -1;
    if (!was || !was[0]) {
        return;
    }
    for (int i = 0; i < s_n; i++) {
        if (!s_files[i].dir && !strcmp(s_files[i].path, was)) {
            s_play = i;
            return;
        }
    }
}

void sd_scan(void)
{
    char was[160];
    strlcpy(was, s_play_path, sizeof(was));
    s_n = 0;
    s_play = -1;
    if (s_browse[0]) {
        int on_sd = !strncmp(s_browse, SD_MOUNT, strlen(SD_MOUNT));
        int on_usb = !strncmp(s_browse, USB_MOUNT, strlen(USB_MOUNT));
        if ((on_sd && !s_sd) || (on_usb && !s_usb) || (!on_sd && !on_usb)) {
            s_browse[0] = 0;
        }
    }
    if (!s_browse[0]) {
        if (s_sd && s_usb) {
            add_item(SD_MOUNT, "SD/", 1, 0);
            add_item(USB_MOUNT, "USB/", 1, 0);
            restore_play(was);
            ESP_LOGI(TAG, "volumes sd+usb");
            return;
        }
        if (s_sd) {
            strlcpy(s_browse, SD_MOUNT, sizeof(s_browse));
        } else if (s_usb) {
            strlcpy(s_browse, USB_MOUNT, sizeof(s_browse));
        } else {
            return;
        }
    }
    if (browse_is_playlist()) {
        list_playlist();
    } else {
        list_browse();
    }
    s_shuffle_done = 0;
    restore_play(was);
    ESP_LOGI(TAG, "folder %s entries=%d", s_browse, s_n);
}

bool sd_open(int idx)
{
    if (idx < 0 || idx >= s_n || !s_files[idx].dir) {
        return false;
    }
    if (s_files[idx].up) {
        browse_up();
    } else if (s_files[idx].path[0]) {
        strlcpy(s_browse, s_files[idx].path, sizeof(s_browse));
    }
    sd_scan();
    sd_rebuild_stations();
    return true;
}

const char *sd_browse_title(void)
{
    if (!s_browse[0]) {
        return "SD-USB";
    }
    if (!strcmp(s_browse, SD_MOUNT)) {
        return "SD";
    }
    if (!strcmp(s_browse, USB_MOUNT)) {
        return "USB";
    }
    const char *slash = strrchr(s_browse, '/');
    return (slash && slash[1]) ? slash + 1 : s_browse;
}

void sd_browse_label(char *out, size_t n)
{
    if (!out || n == 0) {
        return;
    }
    if (!s_browse[0]) {
        strlcpy(out, "SD-USB", n);
        return;
    }
    if (!strncmp(s_browse, SD_MOUNT, strlen(SD_MOUNT))) {
        snprintf(out, n, "SD%s", s_browse + strlen(SD_MOUNT));
        return;
    }
    if (!strncmp(s_browse, USB_MOUNT, strlen(USB_MOUNT))) {
        snprintf(out, n, "USB%s", s_browse + strlen(USB_MOUNT));
        return;
    }
    strlcpy(out, s_browse, n);
}

static void sd_publish(void)
{
    sd_scan();
    sd_rebuild_stations();
    ui_redraw();
}

void sd_set_usb_ready(bool ready)
{
    if (!ready && sd_playing_is_usb() && player_source() == 1) {
        player_stop();
        s_play = -1;
    }
    s_usb = ready;
    if (ready) {
        /* USB paths are absolute. Chimes and web uploads stay on SD while a card is in. */
        if (!s_sd) {
            s_mount = USB_MOUNT;
        }
    } else if (s_sd) {
        s_mount = SD_MOUNT;
    }
    sd_publish();
    ESP_LOGI(TAG, "USB %s", ready ? "inserted" : "removed");
}

void sd_rebuild_stations(void)
{
    stations_lock();  // drop + re-add as one step (web / USB task may change the list too)
    stations_drop_sd();
    for (int i = 0; i < s_n; i++) {
        if (s_files[i].dir || !s_files[i].path[0]) {
            continue;
        }
        char url[176];
        snprintf(url, sizeof(url), "sd:%s", s_files[i].path);
        stations_add_nosave(s_files[i].title, url, "");
    }
    stations_unlock();
    ESP_LOGI(TAG, "rebuilt station list, total=%d", stations_count());
}

const char *sd_boot_msg(void)
{
    return s_boot_msg;
}

static uint8_t sd_spi_byte(spi_device_handle_t dev, uint8_t v)
{
    spi_transaction_t t = {
        .length = 8,
        .flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA,
    };
    t.tx_data[0] = v;
    if (spi_device_polling_transmit(dev, &t) != ESP_OK) {
        return 0xFF;
    }
    return t.rx_data[0];
}

/* CMD0: 0xFF = no MISO/power, 0x01 = card alive (idle). */
static int sd_cmd0(spi_host_device_t host)
{
    spi_device_interface_config_t cfg = {
        .clock_speed_hz = 100000,
        .mode = 0,
        .spics_io_num = -1,
        .queue_size = 1,
    };
    spi_device_handle_t dev = NULL;
    if (spi_bus_add_device(host, &cfg, &dev) != ESP_OK) {
        return -1;
    }
    /* SD_CS is a plain GPIO here: own the bus for the whole exchange, so a panel or touch
     * transfer on a shared bus cannot run while the card is selected. */
    if (spi_device_acquire_bus(dev, portMAX_DELAY) != ESP_OK) {
        spi_bus_remove_device(dev);
        return -1;
    }
    gpio_set_level(SD_CS, 1);
    for (int i = 0; i < 12; i++) {
        (void)sd_spi_byte(dev, 0xFF);
    }
    gpio_set_level(SD_CS, 0);
    static const uint8_t cmd0[] = {0x40, 0x00, 0x00, 0x00, 0x00, 0x95};
    for (int i = 0; i < 6; i++) {
        (void)sd_spi_byte(dev, cmd0[i]);
    }
    int r = 0xFF;
    for (int i = 0; i < 16; i++) {
        r = sd_spi_byte(dev, 0xFF);
        if (r != 0xFF) {
            break;
        }
    }
    gpio_set_level(SD_CS, 1);
    (void)sd_spi_byte(dev, 0xFF);
    spi_device_release_bus(dev);
    spi_bus_remove_device(dev);
    return r;
}

/* others = also park the panel and touch CS high. Only in sd_init (boot): the display does
 * not transfer yet and touch_init() runs later. At run time (sd_mount_once, every second
 * while a card answers CMD0 but does not mount) touching them broke things: TFT_CS forced
 * high in the middle of a CASET left the panel with the previous column window, so the
 * next rectangle (the track line) was laid out 320 px wide - a skewed band of noise across
 * the screen until the next full frame. gpio_config() on T_CS also detached the XPT2046
 * hardware CS (spics_io_num) from the SPI peripheral, and touch stopped working. */
static void sd_idle_cs(bool others)
{
    uint64_t mask = 1ULL << SD_CS;
#if defined(TFT_CS)
    if (others && TFT_CS >= 0) {
        mask |= 1ULL << TFT_CS;
    }
#endif
#if defined(T_CS)
    if (others && T_CS >= 0) {
        mask |= 1ULL << T_CS;
    }
#endif
    gpio_config_t io = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    gpio_set_level(SD_CS, 1);
#if defined(TFT_CS)
    if (others && TFT_CS >= 0) {
        gpio_set_level(TFT_CS, 1);
    }
#endif
#if defined(T_CS)
    if (others && T_CS >= 0) {
        gpio_set_level(T_CS, 1);
    }
#endif
}

static bool sd_mount_once(void)
{
    if (s_sd || !s_bus_ready) {
        return false;
    }
    int r1 = sd_cmd0(s_spi_host);
    if (r1 < 0 || r1 == 0xFF) {
        return false;
    }
    esp_vfs_fat_sdmmc_mount_config_t mount = {
        .format_if_mount_failed = false,
        .max_files = 4,
        .allocation_unit_size = 16 * 1024,
    };
    s_host.max_freq_khz = 4000;
    sd_idle_cs(false);
    esp_err_t err = esp_vfs_fat_sdspi_mount(SD_MOUNT, &s_host, &s_slot, &mount, &s_card);
    if (err != ESP_OK) {
        if (s_card) {
            (void)esp_vfs_fat_sdcard_unmount(SD_MOUNT, s_card);
            s_card = NULL;
        }
        return false;
    }
    s_sd = true;
    s_mount = SD_MOUNT;
    mkdir(SD_MOUNT "/music", 0775);
    ESP_LOGI(TAG, "SD inserted");
    sd_publish();
    return true;
}

static void sd_gone(void)
{
    if (player_source() == 1 && !sd_playing_is_usb()) {
        player_stop();
        s_play = -1;
    }
    s_sd = false;
    if (s_card) {
        (void)esp_vfs_fat_sdcard_unmount(SD_MOUNT, s_card);
        s_card = NULL;
    }
    if (s_usb) {
        s_mount = USB_MOUNT;
    }
    ESP_LOGI(TAG, "SD removed");
    sd_publish();
}

static void sd_watch(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (s_sd && s_card) {
            if (sdmmc_get_status(s_card) != ESP_OK) {
                sd_gone();
            }
        } else if (!s_sd) {
            (void)sd_mount_once();
        }
    }
}

static void sd_watch_start(void)
{
    if (s_watch) {
        return;
    }
    if (xTaskCreate(sd_watch, "sdwatch", 4096, NULL, 2, NULL) == pdPASS) {
        s_watch = 1;
    }
}

esp_err_t sd_init(void)
{
    chime_fs_start();  /* built-in chimes, independent of the SD card */
    strlcpy(s_boot_msg, TR("SD нет", "No SD"), sizeof(s_boot_msg));
    if (SD_CS < 0) {
        ESP_LOGW(TAG, "no SD pins on this board");
        snprintf(s_boot_msg, sizeof(s_boot_msg), "%s", TR("SD выкл", "SD off"));
        return ESP_ERR_NOT_SUPPORTED;
    }
    sd_idle_cs(true);
    gpio_set_pull_mode((gpio_num_t)SD_MISO, GPIO_PULLUP_ONLY);
    vTaskDelay(pdMS_TO_TICKS(80));

    spi_host_device_t sd_host = SPI3_HOST;
#if defined(TFT_SCK)
    if (SD_SCK == TFT_SCK) {
        /* DevKit: card shares the panel SPI. Keep TFT/touch CS high so they don't drive MISO. */
        sd_host = SPI2_HOST;
    }
#endif
    spi_bus_config_t bus = {
        .mosi_io_num = SD_MOSI,
        .miso_io_num = SD_MISO,
        .sclk_io_num = SD_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 16384,
    };
    esp_err_t err = spi_bus_initialize(sd_host, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "SPI host %d %s", (int)sd_host, esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "SPI host=%d CS=%d SCK=%d MOSI=%d MISO=%d",
             (int)sd_host, (int)SD_CS, (int)SD_SCK, (int)SD_MOSI, (int)SD_MISO);
    s_spi_host = sd_host;
    s_host = (sdmmc_host_t)SDSPI_HOST_DEFAULT();
    s_host.slot = sd_host;
    s_slot = (sdspi_device_config_t)SDSPI_DEVICE_CONFIG_DEFAULT();
    s_slot.gpio_cs = SD_CS;
    s_slot.host_id = sd_host;
    s_bus_ready = true;

    int r1 = sd_cmd0(sd_host);
    ESP_LOGI(TAG, "CMD0 R1=0x%02X", r1 & 0xFF);
    if (r1 < 0 || r1 == 0xFF) {
        snprintf(s_boot_msg, sizeof(s_boot_msg), TR("SD нет пит.", "SD no power"));
    } else {
        snprintf(s_boot_msg, sizeof(s_boot_msg), "SD R1=%02X", r1 & 0xFF);
    }

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = sd_host;
    host.max_freq_khz = SDMMC_FREQ_PROBING;

    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.gpio_cs = SD_CS;
    slot.host_id = sd_host;

    esp_vfs_fat_sdmmc_mount_config_t mount = {
        .format_if_mount_failed = false,
        .max_files = 4,
        .allocation_unit_size = 16 * 1024,
    };

    /* Fastest first: the old ascending order stopped at the first success, so a card
     * present at boot ran at 400 kHz (~40 KB/s) and web uploads crawled. Hot-plug
     * (sd_mount_once) already uses 4 MHz. */
    const int khz[] = { 4000, 1000, SDMMC_FREQ_PROBING };
    err = ESP_FAIL;
    for (int f = 0; f < 3 && err != ESP_OK; f++) {
        host.max_freq_khz = khz[f];
        sd_idle_cs(true);
        vTaskDelay(pdMS_TO_TICKS(50));
        for (int attempt = 1; attempt <= 2; attempt++) {
            err = esp_vfs_fat_sdspi_mount(SD_MOUNT, &host, &slot, &mount, &s_card);
            if (err == ESP_OK) {
                ESP_LOGI(TAG, "mounted at %d kHz", khz[f]);
                snprintf(s_boot_msg, sizeof(s_boot_msg), TR("SD ок", "SD ok"));
                break;
            }
            ESP_LOGW(TAG, "mount %d kHz try %d: %s", khz[f], attempt, esp_err_to_name(err));
            (void)esp_vfs_fat_sdcard_unmount(SD_MOUNT, s_card);
            s_card = NULL;
            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }
    if (err != ESP_OK) {
        s_sd = false;
        ESP_LOGW(TAG, "no card");
        sd_watch_start();
        return err;
    }
    s_sd = true;
    s_mount = SD_MOUNT;
    sdmmc_card_print_info(stdout, s_card);
    mkdir(SD_MOUNT "/music", 0775);
    sd_scan();
    log_mayak();
    if (s_n > 0) {
        sd_rebuild_stations();
    }
    sd_watch_start();
    return ESP_OK;
}

bool sd_available(void)
{
    return s_sd || s_usb;
}

int sd_file_count(void)
{
    return s_n;
}

const char *sd_file_path(int idx)
{
    if (idx < 0 || idx >= s_n) {
        return "";
    }
    return s_files[idx].path;
}

const char *sd_file_title(int idx)
{
    if (idx < 0 || idx >= s_n) {
        return "";
    }
    return s_files[idx].title;
}

bool sd_file_is_usb(int idx)
{
    const char *p = sd_file_path(idx);
    return p && p[0] && !strncmp(p, "/usb", 4);
}

bool sd_file_is_dir(int idx)
{
    if (idx < 0 || idx >= s_n) {
        return false;
    }
    return s_files[idx].dir != 0;
}

int sd_next_file(int idx, int dir)
{
    if (s_n <= 0 || dir == 0) {
        return -1;
    }
    int step = dir > 0 ? 1 : -1;
    int i = idx;
    for (int k = 0; k < s_n; k++) {
        i += step;
        if (i < 0) {
            i = s_n - 1;
        }
        if (i >= s_n) {
            i = 0;
        }
        if (!s_files[i].dir && s_files[i].path[0]) {
            return i;
        }
    }
    return -1;
}

/* ---- play order ---------------------------------------------------------- */

void sd_set_play_mode(int mode)
{
    s_mode = (mode >= SD_MODE_LOOP && mode <= SD_MODE_NEXT_DIR) ? mode : SD_MODE_LOOP;
    s_shuffle_done = 0;
}

int sd_play_mode(void)
{
    return s_mode;
}

static int file_ok(int i)
{
    return i >= 0 && i < s_n && !s_files[i].dir && s_files[i].path[0];
}

/* a random file of the list not played yet in this round (then a new round) */
static int shuffle_pick(int idx)
{
    if (idx >= 0 && idx < 64) {
        s_shuffle_done |= 1ull << idx;
    }
    for (int round = 0; round < 2; round++) {
        int cnt = 0;
        for (int i = 0; i < s_n; i++) {
            if (file_ok(i) && i != idx && !(i < 64 && (s_shuffle_done >> i) & 1)) {
                cnt++;
            }
        }
        if (cnt > 0) {
            int k = (int)(esp_random() % (uint32_t)cnt);
            for (int i = 0; i < s_n; i++) {
                if (file_ok(i) && i != idx && !(i < 64 && (s_shuffle_done >> i) & 1) && k-- == 0) {
                    return i;
                }
            }
        }
        s_shuffle_done = (idx >= 0 && idx < 64) ? (1ull << idx) : 0;  /* all played: new round */
    }
    return file_ok(idx) ? idx : -1;
}

static int dir_has_audio(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) {
        return 0;
    }
    struct dirent *e;
    int yes = 0;
    while (!yes && (e = readdir(d)) != NULL) {
        yes = e->d_name[0] != '.' && audio_ext(e->d_name) && !entry_is_dir(dir, e);
    }
    closedir(d);
    return yes;
}

/* the subfolder of `dir` that comes first by name after `after` ("" = the first one) */
static bool subdir_after(const char *dir, const char *after, char *out, size_t n)
{
    DIR *d = opendir(dir);
    if (!d) {
        return false;
    }
    char best[256] = {0};
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' || !entry_is_dir(dir, e)) {
            continue;
        }
        if (after[0] && nat_cmp(e->d_name, after) <= 0) {
            continue;
        }
        if (!best[0] || nat_cmp(e->d_name, best) < 0) {
            strlcpy(best, e->d_name, sizeof(best));
        }
    }
    closedir(d);
    return best[0] && join_path(out, n, dir, best);
}

/* depth-first successor of folder `cur` under `root` (name order); false at the end */
static bool folder_succ(const char *root, char *cur, size_t n)
{
    char next[160];
    if (subdir_after(cur, "", next, sizeof(next))) {
        strlcpy(cur, next, n);
        return true;
    }
    while (strcmp(cur, root) != 0) {
        char *slash = strrchr(cur, '/');
        if (!slash || slash == cur) {
            return false;
        }
        char name[160];
        strlcpy(name, slash + 1, sizeof(name));
        *slash = 0;  /* cur = parent */
        if (subdir_after(cur, name, next, sizeof(next))) {
            strlcpy(cur, next, n);
            return true;
        }
    }
    return false;
}

/* open the next folder (depth first, wraps at the drive root) that has tracks */
static bool folder_advance(void)
{
    if (!s_browse[0] || browse_is_playlist()) {
        return false;
    }
    const char *root = volume_root(s_browse);
    char cur[160];
    strlcpy(cur, s_browse, sizeof(cur));
    for (int k = 0; k < 256; k++) {
        if (!folder_succ(root, cur, sizeof(cur))) {
            strlcpy(cur, root, sizeof(cur));
        }
        if (!strcmp(cur, s_browse)) {
            return false;  /* went all the way round */
        }
        if (dir_has_audio(cur)) {
            ESP_LOGI(TAG, "next folder %s", cur);
            strlcpy(s_browse, cur, sizeof(s_browse));
            s_play_path[0] = 0;
            sd_scan();
            sd_rebuild_stations();
            ui_redraw();
            return true;
        }
    }
    return false;
}

static int first_file(void)
{
    for (int i = 0; i < s_n; i++) {
        if (file_ok(i)) {
            return i;
        }
    }
    return -1;
}

int sd_auto_next(int idx)
{
    switch (s_mode) {
    case SD_MODE_REPEAT:
        return file_ok(idx) ? idx : sd_next_file(idx, 1);
    case SD_MODE_SHUFFLE:
        return shuffle_pick(idx);
    case SD_MODE_NEXT_DIR:
        for (int i = idx + 1; i < s_n; i++) {
            if (file_ok(i)) {
                return i;
            }
        }
        if (browse_is_playlist()) {
            return -1;  /* a playlist ends where it ends */
        }
        if (folder_advance()) {
            return first_file();
        }
        return sd_next_file(idx, 1);  /* the only folder with tracks: loop it */
    default:
        return sd_next_file(idx, 1);
    }
}

int sd_step_file(int idx, int dir)
{
    if (dir > 0 && s_mode == SD_MODE_SHUFFLE) {
        return shuffle_pick(idx);
    }
    if (dir > 0 && s_mode == SD_MODE_NEXT_DIR) {
        return sd_auto_next(idx);
    }
    return sd_next_file(idx, dir);
}

int sd_kind_count(int usb)
{
    int n = 0;
    for (int i = 0; i < s_n; i++) {
        if (!s_files[i].dir && sd_file_is_usb(i) == (usb != 0)) {
            n++;
        }
    }
    return n;
}

int sd_kind_index(int usb, int local)
{
    int n = 0;
    for (int i = 0; i < s_n; i++) {
        if (s_files[i].dir || sd_file_is_usb(i) != (usb != 0)) {
            continue;
        }
        if (n == local) {
            return i;
        }
        n++;
    }
    return -1;
}

const char *sd_kind_title(int usb, int local)
{
    int g = sd_kind_index(usb, local);
    return g >= 0 ? sd_file_title(g) : "";
}

bool sd_playing_is_usb(void)
{
    return sd_file_is_usb(s_play);
}

int sd_playing_index(void)
{
    return s_play;
}

void sd_set_playing(int idx)
{
    s_play = idx;
    if (idx >= 0 && idx < s_n && !s_files[idx].dir) {
        strlcpy(s_play_path, s_files[idx].path, sizeof(s_play_path));
    } else if (idx < 0) {
        s_play_path[0] = 0;
    }
}

bool sd_delete(int idx)
{
    if ((!s_sd && !s_usb) || idx < 0 || idx >= s_n || s_files[idx].dir) {
        return false;
    }
    char vfs[192];
    sd_vfs_from_card(s_files[idx].path, vfs, sizeof(vfs));
    if (unlink(vfs) != 0) {
        return false;
    }
    sd_scan();
    sd_rebuild_stations();
    return true;
}

esp_err_t sd_music_vfs(const char *name, char *vfs, size_t n)
{
    if ((!s_sd && !s_usb) || !name || !vfs || n < 16) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!name[0] || strchr(name, '/') || strchr(name, '\\') || strchr(name, ':') ||
        !strcmp(name, ".") || !strcmp(name, "..")) {
        return ESP_ERR_INVALID_ARG;
    }
    /* Web uploads go to the disk open in the SD-USB tab: USB while a USB folder
     * is shown, otherwise the default disk (SD while a card is in). */
    const char *mnt = (s_usb && !strncmp(s_browse, USB_MOUNT, strlen(USB_MOUNT))) ? USB_MOUNT
                                                                                  : sd_write_mount();
    if (!mnt) {
        return ESP_ERR_INVALID_STATE;
    }
    char music[32];
    snprintf(music, sizeof(music), "%s/music", mnt);
    mkdir(mnt, 0775);
    mkdir(music, 0775);
    int wr = snprintf(vfs, n, "%s/music/%s", mnt, name);
    if (wr < 0 || (size_t)wr >= n) {
        vfs[0] = 0;
        return ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

esp_err_t sd_create_music_file(const char *name, FILE **out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    char vfs[192];
    esp_err_t err = sd_music_vfs(name, vfs, sizeof(vfs));
    if (err != ESP_OK) {
        return err;
    }
    *out = fopen(vfs, "wb");
    return *out ? ESP_OK : ESP_FAIL;
}
