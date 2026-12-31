#pragma once

void request_io_init() {
    // UART0 uses the board's existing console pins at 115200 8N1.
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0, 32768, 0, 0, nullptr, 0));
    ESP_ERROR_CHECK(uart_set_rx_full_threshold(UART_NUM_0, 64));
}

int serial_read(uint8_t *data, size_t size, TickType_t timeout) {
    return uart_read_bytes(UART_NUM_0, data, size, timeout);
}

void serial_write(const char *data, size_t size) {
    uart_write_bytes(UART_NUM_0, data, size);
}

constexpr auto sda = GPIO_NUM_7, scl = GPIO_NUM_8, mclk = GPIO_NUM_13;
constexpr auto bclk = GPIO_NUM_12, ws = GPIO_NUM_10, dout = GPIO_NUM_9;
constexpr int buffered_chunks = 96;

class Amplifier {
public:
    esp_err_t prepare(i2c_master_bus_handle_t) {
        ESP_RETURN_ON_ERROR(gpio_set_direction(GPIO_NUM_53, GPIO_MODE_OUTPUT), kTag, "Configure amp enable");
        ESP_RETURN_ON_ERROR(gpio_set_level(GPIO_NUM_53, 0), kTag, "Mute amp");
        return ESP_OK;
    }
    esp_err_t enable() { return gpio_set_level(GPIO_NUM_53, 1); }
};
