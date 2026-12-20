/*---------------------------------------------------------*\
| RGBController_WDBlackAN1500_Linux.h                       |
|                                                           |
|   RGBController for the WD_BLACK AN1500 NVMe add-in card  |
|                                                           |
|   David Bershadsky                            20 Dec 2026 |
|                                                           |
|   This file is part of the OpenRGB project                |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#pragma once

#include "RGBController.h"
#include "WDBlackAN1500Controller_Linux.h"

class RGBController_WDBlackAN1500 : public RGBController
{
public:
    RGBController_WDBlackAN1500(WDBlackAN1500Controller* controller_ptr);
    ~RGBController_WDBlackAN1500();

    void        SetupZones();

    void        DeviceUpdateLEDs();
    void        DeviceUpdateZoneLEDs(int zone);
    void        DeviceUpdateSingleLED(int led);

    void        DeviceUpdateMode();

private:
    WDBlackAN1500Controller*    controller;
    bool                        effect_written;
};
