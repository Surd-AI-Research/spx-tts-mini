#pragma once

void request_io_init() {
    usb_serial_jtag_driver_config_t conf{.tx_buffer_size = 512, .rx_buffer_size = 20 * 1024};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&conf));
}

int serial_read(uint8_t *data, size_t size, TickType_t timeout) {
    return usb_serial_jtag_read_bytes(data, size, timeout);
}

void serial_write(const char *data, size_t size) {
    usb_serial_jtag_write_bytes(data, size, pdMS_TO_TICKS(1000));
}

constexpr auto sda = GPIO_NUM_11, scl = GPIO_NUM_10, mclk = GPIO_NUM_12;
constexpr auto bclk = GPIO_NUM_13, ws = GPIO_NUM_14, dout = GPIO_NUM_16;
constexpr int buffered_chunks = 24;

class Amplifier {
    i2c_master_dev_handle_t amp{};
    esp_err_t expander_bit(i2c_master_dev_handle_t dev, uint8_t reg, bool set) {
        uint8_t word;
        ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(dev, &reg, 1, &word, 1, 100), kTag, "Read amp expander");
        const uint8_t write[]{reg, static_cast<uint8_t>(set ? word | 1 : word & ~1)};
        return i2c_master_transmit(dev, write, sizeof(write), 100);
    }

public:
    esp_err_t prepare(i2c_master_bus_handle_t bus) {
        i2c_device_config_t device{};
        device.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        device.device_address = 0x20;
        device.scl_speed_hz = 100000;
        ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &device, &amp), kTag, "Amp expander");
        ESP_RETURN_ON_ERROR(expander_bit(amp, 0x03, false), kTag, "Mute amp");
        ESP_RETURN_ON_ERROR(expander_bit(amp, 0x07, false), kTag, "Set amp direction");
        return ESP_OK;
    }
    esp_err_t enable() { return expander_bit(amp, 0x03, true); }
};
