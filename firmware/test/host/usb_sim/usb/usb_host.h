/* usb_sim: the names of ESP-IDF 4.4.7's USB host library (usb_host.h, usb_types_ch9.h, usb_types_stack.h) that the
 * Recon uses, on sim.cpp's port */
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"

typedef int esp_err_t;
#ifndef ESP_OK
#define ESP_OK 0
#define ESP_FAIL -1
#endif
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_TIMEOUT 0x107
#define ESP_ERR_NOT_FINISHED 0x10C
#define ESP_INTR_FLAG_LEVEL1 2

#define USB_B_DESCRIPTOR_TYPE_INTERFACE 4
#define USB_B_DESCRIPTOR_TYPE_ENDPOINT 5
#define USB_BM_ATTRIBUTES_XFER_BULK 2
#define USB_B_ENDPOINT_ADDRESS_EP_DIR_MASK 0x80

struct usb_standard_desc_t {
    uint8_t bLength, bDescriptorType;
} __attribute__((packed));
struct usb_device_desc_t {
    uint8_t bLength, bDescriptorType;
    uint16_t bcdUSB;
    uint8_t bDeviceClass, bDeviceSubClass, bDeviceProtocol, bMaxPacketSize0;
    uint16_t idVendor, idProduct, bcdDevice;
    uint8_t iManufacturer, iProduct, iSerialNumber, bNumConfigurations;
} __attribute__((packed));
struct usb_config_desc_t {
    uint8_t bLength, bDescriptorType;
    uint16_t wTotalLength;
    uint8_t bNumInterfaces, bConfigurationValue, iConfiguration, bmAttributes, bMaxPower;
} __attribute__((packed));
struct usb_intf_desc_t {
    uint8_t bLength, bDescriptorType, bInterfaceNumber, bAlternateSetting, bNumEndpoints, bInterfaceClass, bInterfaceSubClass,
        bInterfaceProtocol, iInterface;
} __attribute__((packed));
struct usb_ep_desc_t {
    uint8_t bLength, bDescriptorType, bEndpointAddress, bmAttributes;
    uint16_t wMaxPacketSize;
    uint8_t bInterval;
} __attribute__((packed));
struct usb_setup_packet_t {
    uint8_t bmRequestType, bRequest;
    uint16_t wValue, wIndex, wLength;
} __attribute__((packed));
const usb_standard_desc_t *usb_parse_next_descriptor(const usb_standard_desc_t *cur, uint16_t total, int *offset);

typedef struct SimUsbDev *usb_device_handle_t;
typedef struct SimUsbClient *usb_host_client_handle_t;
typedef enum {
    USB_TRANSFER_STATUS_COMPLETED,
    USB_TRANSFER_STATUS_ERROR,
    USB_TRANSFER_STATUS_TIMED_OUT,
    USB_TRANSFER_STATUS_CANCELED,
    USB_TRANSFER_STATUS_STALL,
    USB_TRANSFER_STATUS_OVERFLOW,
    USB_TRANSFER_STATUS_SKIPPED,
    USB_TRANSFER_STATUS_NO_DEVICE,
} usb_transfer_status_t;
typedef struct usb_transfer_s usb_transfer_t;
typedef void (*usb_transfer_cb_t)(usb_transfer_t *t);
struct usb_transfer_s {
    uint8_t *data_buffer;
    size_t data_buffer_size;
    int num_bytes, actual_num_bytes;
    uint32_t flags;
    usb_device_handle_t device_handle;
    uint8_t bEndpointAddress;
    usb_transfer_status_t status;
    uint32_t timeout_ms;
    usb_transfer_cb_t callback;
    void *context;
};

typedef enum { USB_HOST_CLIENT_EVENT_NEW_DEV, USB_HOST_CLIENT_EVENT_DEV_GONE } usb_host_client_event_t;
typedef struct {
    usb_host_client_event_t event;
    union {
        struct {
            uint8_t address;
        } new_dev;
        struct {
            usb_device_handle_t dev_hdl;
        } dev_gone;
    };
} usb_host_client_event_msg_t;
typedef void (*usb_host_client_event_cb_t)(const usb_host_client_event_msg_t *m, void *arg);
typedef struct {
    bool is_synchronous;
    int max_num_event_msg;
    struct {
        usb_host_client_event_cb_t client_event_callback;
        void *callback_arg;
    } async;
} usb_host_client_config_t;
typedef struct {
    bool skip_phy_setup;
    int intr_flags;
} usb_host_config_t;
typedef struct {
    int num_devices, num_clients;
} usb_host_lib_info_t;
#define USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS 1
#define USB_HOST_LIB_EVENT_FLAGS_ALL_FREE 2

esp_err_t usb_host_install(const usb_host_config_t *c);
esp_err_t usb_host_uninstall(void);
esp_err_t usb_host_lib_handle_events(TickType_t t, uint32_t *flags);
esp_err_t usb_host_lib_info(usb_host_lib_info_t *i);
esp_err_t usb_host_client_register(const usb_host_client_config_t *c, usb_host_client_handle_t *out);
esp_err_t usb_host_client_deregister(usb_host_client_handle_t c);
esp_err_t usb_host_client_handle_events(usb_host_client_handle_t c, TickType_t t);
esp_err_t usb_host_client_unblock(usb_host_client_handle_t c);
esp_err_t usb_host_device_open(usb_host_client_handle_t c, uint8_t addr, usb_device_handle_t *out);
esp_err_t usb_host_device_close(usb_host_client_handle_t c, usb_device_handle_t d);
esp_err_t usb_host_device_addr_list_fill(int len, uint8_t *list, int *n);
esp_err_t usb_host_get_device_descriptor(usb_device_handle_t d, const usb_device_desc_t **out);
esp_err_t usb_host_get_active_config_descriptor(usb_device_handle_t d, const usb_config_desc_t **out);
esp_err_t usb_host_interface_claim(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t intf, uint8_t alt);
esp_err_t usb_host_interface_release(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t intf);
esp_err_t usb_host_endpoint_halt(usb_device_handle_t d, uint8_t ep);
esp_err_t usb_host_endpoint_flush(usb_device_handle_t d, uint8_t ep);
esp_err_t usb_host_endpoint_clear(usb_device_handle_t d, uint8_t ep);
esp_err_t usb_host_transfer_alloc(size_t size, int isoc, usb_transfer_t **out);
esp_err_t usb_host_transfer_free(usb_transfer_t *t);
esp_err_t usb_host_transfer_submit(usb_transfer_t *t);
esp_err_t usb_host_transfer_submit_control(usb_host_client_handle_t c, usb_transfer_t *t);
