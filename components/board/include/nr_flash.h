#pragma once

/* Run a flash write (NVS, SPIFFS, OTA) safely from any task.
 *
 * During a flash write the cache is off and PSRAM cannot be read, so a task whose
 * stack lives in PSRAM aborts with "esp_task_stack_is_sane_cache_disabled". Called
 * from such a task, nr_flash_call() runs fn(arg) in a short task with an internal-RAM
 * stack and waits for it; from an internal stack it just calls fn(arg). */
void nr_flash_call(void (*fn)(void *arg), void *arg);
