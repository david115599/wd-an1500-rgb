/*---------------------------------------------------------*\
| WDBlackAN1500Controller_Linux.cpp                         |
|                                                           |
|   Driver for the WD_BLACK AN1500 NVMe add-in card         |
|                                                           |
|   David Bershadsky                            20 Dec 2026 |
|                                                           |
|   This file is part of the OpenRGB project                |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#include <cstdio>
#include <cstring>
#include <linux/nvme_ioctl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "WDBlackAN1500Controller_Linux.h"

/*---------------------------------------------------------*\
| Side-band command format, from WD_BLACK Dashboard's ENE   |
| lighting HAL:                                             |
|   opcode 0xC7 = write, 0xE2 = read (admin, vendor range)  |
|   CDW12 = (sub_cmd << 24) | (xfer_type << 16) | 0x01FD    |
|   CDW13 = 0x05C00000                                      |
|   CDW14 = byte count                                      |
| Sub-commands: 0x00 set register address, 0x01/0x02/0x03  |
| write 1/2/up to 15 bytes, 0x80 prime a read, 0x8N read    |
| an N-byte block (count at reply[8], data from reply[9]).  |
\*---------------------------------------------------------*/
#define AN1500_OPCODE_SB_WRITE          0xC7
#define AN1500_OPCODE_SB_READ           0xE2
#define AN1500_CDW13                    0x05C00000
#define AN1500_TIMEOUT_MS               5000
#define AN1500_MAX_BLOCK                15
#define AN1500_APPLY_VAL                0x01

WDBlackAN1500Controller::WDBlackAN1500Controller(int fd, std::string dev_path)
{
    nvme_fd = fd;
    path    = dev_path;
    memset(buffer, 0, sizeof(buffer));
}

WDBlackAN1500Controller::~WDBlackAN1500Controller()
{
    if(nvme_fd >= 0)
    {
        close(nvme_fd);
    }
}

std::string WDBlackAN1500Controller::GetLocation()
{
    return("NVMe: " + path);
}

std::string WDBlackAN1500Controller::GetFirmwareVersion()
{
    return(firmware_version);
}

bool WDBlackAN1500Controller::SideBand(unsigned char opcode, unsigned char sub_cmd, unsigned char xfer_type, unsigned int cdw14, const unsigned char* payload, unsigned int length)
{
    struct nvme_passthru_cmd cmd;

    memset(&cmd, 0, sizeof(cmd));
    memset(buffer, 0, sizeof(buffer));

    if(payload != NULL && length > 0)
    {
        memcpy(buffer, payload, length);
    }

    cmd.opcode      = opcode;
    cmd.addr        = (uint64_t)(uintptr_t)buffer;
    cmd.data_len    = sizeof(buffer);
    cmd.cdw12       = ((uint32_t)sub_cmd << 24) | ((uint32_t)xfer_type << 16) | 0x01FD;
    cmd.cdw13       = AN1500_CDW13;
    cmd.cdw14       = cdw14;
    cmd.timeout_ms  = AN1500_TIMEOUT_MS;

    return(ioctl(nvme_fd, NVME_IOCTL_ADMIN_CMD, &cmd) == 0);
}

bool WDBlackAN1500Controller::SetAddress(unsigned short reg)
{
    unsigned char address[2] = { (unsigned char)(reg >> 8), (unsigned char)(reg & 0xFF) };

    return(SideBand(AN1500_OPCODE_SB_WRITE, 0x00, 0, 0, address, sizeof(address)));
}

/*---------------------------------------------------------*\
| Same sequence as the vendor HAL: set the address once,    |
| then 15-byte blocks, then a 2- or 1-byte remainder.       |
\*---------------------------------------------------------*/
bool WDBlackAN1500Controller::WriteRegisters(unsigned short reg, const unsigned char* data, unsigned int length)
{
    if(!SetAddress(reg))
    {
        return(false);
    }

    while(length > 0)
    {
        bool ok;

        if(length > 2)
        {
            unsigned int chunk = (length > AN1500_MAX_BLOCK) ? AN1500_MAX_BLOCK : length;

            ok      = SideBand(AN1500_OPCODE_SB_WRITE, 0x03, 3, chunk, data, chunk);
            data   += chunk;
            length -= chunk;
        }
        else
        {
            ok      = SideBand(AN1500_OPCODE_SB_WRITE, (unsigned char)length, (unsigned char)length, length, data, length);
            length  = 0;
        }

        if(!ok)
        {
            return(false);
        }
    }

    return(true);
}

bool WDBlackAN1500Controller::ReadFirmwareInfo()
{
    std::lock_guard<std::mutex> guard(lock);

    unsigned char read_len = 7;

    if(!SetAddress(AN1500_REG_FIRMWARE)
    || !SideBand(AN1500_OPCODE_SB_WRITE, 0x80, 1, 0, &read_len, 1)
    || !SideBand(AN1500_OPCODE_SB_READ, 0x86, 3, 6, NULL, 0))
    {
        return(false);
    }

    /*-----------------------------------------------------*\
    | The sixth byte follows the active effect, so only the |
    | first five identify the firmware                      |
    \*-----------------------------------------------------*/
    char version[32];
    snprintf(version, sizeof(version), "%02X %02X %02X %02X %02X",
             buffer[9], buffer[10], buffer[11], buffer[12], buffer[13]);
    firmware_version = version;

    return(true);
}

void WDBlackAN1500Controller::SetColors(const RGBColor* colors, unsigned int count)
{
    unsigned char data[AN1500_LED_COUNT * 3];

    if(count > AN1500_LED_COUNT)
    {
        count = AN1500_LED_COUNT;
    }

    /*-----------------------------------------------------*\
    | The controller stores each LED as R, B, G             |
    \*-----------------------------------------------------*/
    for(unsigned int led_idx = 0; led_idx < count; led_idx++)
    {
        data[(led_idx * 3) + 0] = RGBGetRValue(colors[led_idx]);
        data[(led_idx * 3) + 1] = RGBGetBValue(colors[led_idx]);
        data[(led_idx * 3) + 2] = RGBGetGValue(colors[led_idx]);
    }

    std::lock_guard<std::mutex> guard(lock);
    WriteRegisters(AN1500_REG_COLORS, data, count * 3);
}

void WDBlackAN1500Controller::SetEffect(unsigned char mode, unsigned char speed, unsigned char direction)
{
    unsigned char effect[16] = { 0 };

    effect[1]  = mode;
    effect[2]  = speed;
    effect[3]  = direction;
    effect[15] = 0x01;

    std::lock_guard<std::mutex> guard(lock);
    WriteRegisters(AN1500_REG_EFFECT, effect, sizeof(effect));
}

void WDBlackAN1500Controller::Apply()
{
    unsigned char apply = AN1500_APPLY_VAL;

    std::lock_guard<std::mutex> guard(lock);
    WriteRegisters(AN1500_REG_APPLY, &apply, 1);
}
