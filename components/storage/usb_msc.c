#include "usb_msc.h"

#include "app_cores.h"
#include "sdcard.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "usb/usb_host.h"
#include "usb/msc_host.h"
#include "usb/msc_host_vfs.h"
#include "hal/usb_serial_jtag_ll.h"

static const char *TAG = "usb_msc";

#define USB_MOUNT_PATH "/usb"

typedef struct {
    int id;
    uint8_t addr;
    msc_host_device_handle_t handle;
} usb_msg_t;

enum {
    MSG_CONNECT = 1,
    MSG_DISCONNECT = 2,
};

static QueueHandle_t s_q;
static msc_host_device_handle_t s_dev;
static msc_host_vfs_handle_t s_vfs;
static volatile bool s_ready;

bool usb_msc_ready(void)
{
    return s_ready;
}

static void msc_cb(const msc_host_event_t *event, void *arg)
{
    (void)arg;
    usb_msg_t msg = {0};
    if (event->event == MSC_DEVICE_CONNECTED) {
        msg.id = MSG_CONNECT;
        msg.addr = event->device.address;
        xQueueSend(s_q, &msg, 0);
    } else if (event->event == MSC_DEVICE_DISCONNECTED) {
        msg.id = MSG_DISCONNECT;
        msg.handle = event->device.handle;
        xQueueSend(s_q, &msg, 0);
    }
}

static void mount_stick(uint8_t addr)
{
    if (s_dev) {
        ESP_LOGW(TAG, "already mounted");
        return;
    }
    esp_err_t err = msc_host_install_device(addr, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "install_device %s", esp_err_to_name(err));
        s_dev = NULL;
        return;
    }
    const esp_vfs_fat_mount_config_t mount = {
        .format_if_mount_failed = false,
        .max_files = 4,
        .allocation_unit_size = 16 * 1024,
    };
    err = msc_host_vfs_register(s_dev, USB_MOUNT_PATH, &mount, &s_vfs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "vfs_register %s", esp_err_to_name(err));
        msc_host_uninstall_device(s_dev);
        s_dev = NULL;
        s_vfs = NULL;
        return;
    }
    s_ready = true;
    ESP_LOGI(TAG, "FAT mounted " USB_MOUNT_PATH);
    sd_set_usb_ready(true);
}

static void unmount_stick(msc_host_device_handle_t handle)
{
    if (!s_dev || (handle && handle != s_dev)) {
        return;
    }
    s_ready = false;
    sd_set_usb_ready(false);
    if (s_vfs) {
        msc_host_vfs_unregister(s_vfs);
        s_vfs = NULL;
    }
    if (s_dev) {
        msc_host_uninstall_device(s_dev);
        s_dev = NULL;
    }
    ESP_LOGI(TAG, "USB unmounted");
}

static void worker(void *arg)
{
    (void)arg;
    usb_msg_t msg;
    for (;;) {
        if (xQueueReceive(s_q, &msg, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (msg.id == MSG_CONNECT) {
            mount_stick(msg.addr);
        } else if (msg.id == MSG_DISCONNECT) {
            unmount_stick(msg.handle);
        }
    }
}

static void host_task(void *arg)
{
    (void)arg;
    /* USB-Serial-JTAG and USB-OTG share D+/D- (GPIO19/20). While the JTAG pad
     * stays on, a flash drive never enumerates. */
    usb_serial_jtag_ll_phy_enable_pad(false);
    const usb_host_config_t host_config = {
        .skip_phy_setup = false,
        /* Level 1 lines on core 0 are all taken by Wi-Fi, I2S, SPI, UART and GPIO by now:
         * "No free interrupt inputs for USB interrupt". Levels 1-3 all work here. */
        .intr_flags = ESP_INTR_FLAG_LOWMED,
    };
    esp_err_t err = usb_host_install(&host_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "usb_host_install %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }
    const msc_host_driver_config_t msc_config = {
        .create_backround_task = true,
        .task_priority = NR_PRIO_NET,
        .stack_size = 4096,
        .core_id = NR_CORE_NET,
        .callback = msc_cb,
    };
    err = msc_host_install(&msc_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "msc_host_install %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "USB Host on internal PHY (P1 / USB-C D+/D-). Plug a FAT32 stick.");
    for (;;) {
        uint32_t flags = 0;
        /* Yield so HLS/ICY on this core can fill the radio buffer. */
        usb_host_lib_handle_events(pdMS_TO_TICKS(20), &flags);
        (void)flags;
    }
}

esp_err_t usb_msc_start(void)
{
    if (s_q) {
        return ESP_OK;
    }
    s_q = xQueueCreate(4, sizeof(usb_msg_t));
    if (!s_q) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreatePinnedToCore(worker, "usb_msc", 8192, NULL, NR_PRIO_NET, NULL, NR_CORE_NET) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreatePinnedToCore(host_task, "usb_host", 4096, NULL, NR_PRIO_NET, NULL, NR_CORE_NET) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
