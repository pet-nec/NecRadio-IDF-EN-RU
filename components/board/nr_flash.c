#include "nr_flash.h"

#include "esp_log.h"
#include "esp_memory_utils.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "nr_flash";

typedef struct {
    void (*fn)(void *arg);
    void *arg;
    SemaphoreHandle_t done;
} nr_flash_job_t;

static void flash_job_task(void *p)
{
    nr_flash_job_t *job = (nr_flash_job_t *)p;
    job->fn(job->arg);
    xSemaphoreGive(job->done);
    vTaskDelete(NULL);
}

void nr_flash_call(void (*fn)(void *arg), void *arg)
{
    if (!fn) {
        return;
    }
    int here = 0;
    if (!esp_ptr_external_ram(&here)) {
        fn(arg); /* internal stack: safe as it is */
        return;
    }
    /* the job lives on this (PSRAM) stack, but only the new task reads it, before the write */
    nr_flash_job_t job = {.fn = fn, .arg = arg, .done = xSemaphoreCreateBinary()};
    if (!job.done) {
        ESP_LOGE(TAG, "no semaphore, write skipped");
        return;
    }
    if (xTaskCreate(flash_job_task, "nr_flash", 4096, &job, uxTaskPriorityGet(NULL), NULL) != pdPASS) {
        ESP_LOGE(TAG, "no internal RAM for the write task, write skipped");
        vSemaphoreDelete(job.done);
        return;
    }
    xSemaphoreTake(job.done, portMAX_DELAY);
    vSemaphoreDelete(job.done);
}
