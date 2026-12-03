#include "audio_app.h"
#include "storage.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "unity.h"

static const char *TAG = "AUDIO_NETWORK_TEST";

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_full_pipeline_startup(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    TEST_ASSERT_EQUAL(ESP_OK, audio_app_start());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, audio_app_start());
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(2000));
    UNITY_BEGIN();
    RUN_TEST(test_full_pipeline_startup);
    UNITY_END();
    ESP_LOGI(TAG, "Startup assertions only; hold PTT and verify audio with another node and gateway");
}
