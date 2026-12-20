/*---------------------------------------------------------*\
| WDBlackAN1500Controller_Linux.h                           |
|                                                           |
|   Driver for the WD_BLACK AN1500 NVMe add-in card         |
|                                                           |
|   David Bershadsky                            20 Dec 2026 |
|                                                           |
|   This file is part of the OpenRGB project                |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include "RGBController.h"

/*---------------------------------------------------------*\
| The AN1500's ENE lighting controller sits behind the      |
| card's Marvell 88NR2241 NVMe controller. Register reads   |
| and writes are tunnelled through two vendor-specific      |
| NVMe admin commands ("side-band" commands).               |
\*---------------------------------------------------------*/
#define AN1500_LED_COUNT                16
#define AN1500_BUFFER_SIZE              4096

enum
{
    AN1500_REG_FIRMWARE                 = 0xB500,   /* Firmware info, 6 bytes               */
    AN1500_REG_EFFECT                   = 0xE060,   /* Effect block, 16 bytes               */
    AN1500_REG_APPLY                    = 0xE0A0,   /* Apply register                       */
    AN1500_REG_COLORS                   = 0xE438,   /* LED colours, 16 x R,B,G              */
};

enum
{
    AN1500_MODE_OFF                     = 0x00,
    AN1500_MODE_STATIC                  = 0x01,
    AN1500_MODE_BREATHING               = 0x02,
    AN1500_MODE_STROBING                = 0x03,
    AN1500_MODE_COLOR_CYCLE             = 0x04,
    AN1500_MODE_RAINBOW                 = 0x05,
    AN1500_MODE_BREATHING_RAINBOW       = 0x06,
    AN1500_MODE_COMET                   = 0x07,
    AN1500_MODE_COMET_RAINBOW           = 0x08,
    AN1500_MODE_MOVING_FLASH            = 0x09,
    AN1500_MODE_FLASH_AND_DASH          = 0x0A,
    AN1500_MODE_WAVE                    = 0x0B,
    AN1500_MODE_GLOWING_YOYO            = 0x0C,
    AN1500_MODE_STARRY_NIGHT            = 0x0D,
};

enum
{
    AN1500_SPEED_FASTEST                = 0x00,
    AN1500_SPEED_NORMAL                 = 0x02,
    AN1500_SPEED_SLOWEST                = 0x04,
};

enum
{
    AN1500_DIRECTION_FORWARD            = 0x00,
    AN1500_DIRECTION_REVERSE            = 0x01,
};

class WDBlackAN1500Controller
{
public:
    WDBlackAN1500Controller(int fd, std::string dev_path);
    ~WDBlackAN1500Controller();

    std::string GetLocation();
    std::string GetFirmwareVersion();

    bool        ReadFirmwareInfo();
    void        SetColors(const RGBColor* colors, unsigned int count);
    void        SetEffect(unsigned char mode, unsigned char speed, unsigned char direction);
    void        Apply();

private:
    int                         nvme_fd;
    std::string                 path;
    std::string                 firmware_version;
    unsigned char               buffer[AN1500_BUFFER_SIZE];
    std::mutex                  lock;

    bool        SideBand(unsigned char opcode, unsigned char sub_cmd, unsigned char xfer_type, unsigned int cdw14, const unsigned char* payload, unsigned int length);
    bool        SetAddress(unsigned short reg);
    bool        WriteRegisters(unsigned short reg, const unsigned char* data, unsigned int length);
};
