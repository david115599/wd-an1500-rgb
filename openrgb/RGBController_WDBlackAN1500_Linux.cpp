/*---------------------------------------------------------*\
| RGBController_WDBlackAN1500_Linux.cpp                     |
|                                                           |
|   RGBController for the WD_BLACK AN1500 NVMe add-in card  |
|                                                           |
|   David Bershadsky                            20 Dec 2026 |
|                                                           |
|   This file is part of the OpenRGB project                |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#include "RGBController_WDBlackAN1500_Linux.h"

/**------------------------------------------------------------------*\
    @name WD_BLACK AN1500
    @category Storage
    @type NVMe
    @save :x:
    @direct :white_check_mark:
    @effects :white_check_mark:
    @detectors DetectWDBlackAN1500Controllers
    @comment The lighting controller is reached through vendor-specific
        NVMe admin commands, so OpenRGB needs write access to the
        card's /dev/nvmeN character device (usually root).
\*-------------------------------------------------------------------*/

static mode MakeEffect(const char* name, int value, unsigned int flags, unsigned int color_mode)
{
    mode new_mode;

    new_mode.name       = name;
    new_mode.value      = value;
    new_mode.flags      = flags;
    new_mode.color_mode = color_mode;

    if(flags & MODE_FLAG_HAS_SPEED)
    {
        new_mode.speed_min  = AN1500_SPEED_SLOWEST;
        new_mode.speed_max  = AN1500_SPEED_FASTEST;
        new_mode.speed      = AN1500_SPEED_NORMAL;
    }

    if(flags & MODE_FLAG_HAS_DIRECTION_LR)
    {
        new_mode.direction  = MODE_DIRECTION_LEFT;
    }

    return(new_mode);
}

RGBController_WDBlackAN1500::RGBController_WDBlackAN1500(WDBlackAN1500Controller* controller_ptr)
{
    controller      = controller_ptr;
    effect_written  = false;

    name            = "WD_BLACK AN1500";
    vendor          = "Western Digital";
    type            = DEVICE_TYPE_STORAGE;
    description     = "WD_BLACK AN1500 NVMe SSD Add-In Card";
    version         = controller->GetFirmwareVersion();
    location        = controller->GetLocation();

    const unsigned int per_led      = MODE_FLAG_HAS_PER_LED_COLOR;
    const unsigned int speed        = MODE_FLAG_HAS_SPEED;
    const unsigned int direction    = MODE_FLAG_HAS_DIRECTION_LR;
    const unsigned int random       = MODE_FLAG_HAS_RANDOM_COLOR;

    /*-----------------------------------------------------*\
    | Direct and Static are the same hardware mode; Direct  |
    | is listed first so software effects work out of the   |
    | box. Effects with a rainbow variant expose it through |
    | the random colour option.                             |
    \*-----------------------------------------------------*/
    modes.push_back(MakeEffect("Direct",         AN1500_MODE_STATIC,         per_led,                              MODE_COLORS_PER_LED));
    modes.push_back(MakeEffect("Off",            AN1500_MODE_OFF,            0,                                    MODE_COLORS_NONE));
    modes.push_back(MakeEffect("Breathing",      AN1500_MODE_BREATHING,      per_led | random | speed,             MODE_COLORS_PER_LED));
    modes.push_back(MakeEffect("Flashing",       AN1500_MODE_STROBING,       per_led | speed,                      MODE_COLORS_PER_LED));
    modes.push_back(MakeEffect("Spectrum Cycle", AN1500_MODE_COLOR_CYCLE,    speed,                                MODE_COLORS_NONE));
    modes.push_back(MakeEffect("Rainbow",        AN1500_MODE_RAINBOW,        speed | direction,                    MODE_COLORS_NONE));
    modes.push_back(MakeEffect("Comet",          AN1500_MODE_COMET,          per_led | random | speed | direction, MODE_COLORS_PER_LED));
    modes.push_back(MakeEffect("Chase",          AN1500_MODE_MOVING_FLASH,   per_led | random | speed | direction, MODE_COLORS_PER_LED));
    modes.push_back(MakeEffect("Wave",           AN1500_MODE_WAVE,           speed,                                MODE_COLORS_NONE));
    modes.push_back(MakeEffect("Glowing Yo-Yo",  AN1500_MODE_GLOWING_YOYO,   speed,                                MODE_COLORS_NONE));
    modes.push_back(MakeEffect("Starry Night",   AN1500_MODE_STARRY_NIGHT,   speed,                                MODE_COLORS_NONE));

    SetupZones();
}

RGBController_WDBlackAN1500::~RGBController_WDBlackAN1500()
{
    Shutdown();

    delete controller;
}

void RGBController_WDBlackAN1500::SetupZones()
{
    zone led_zone;
    led_zone.name       = "LED Strip";
    led_zone.type       = ZONE_TYPE_LINEAR;
    led_zone.leds_min   = AN1500_LED_COUNT;
    led_zone.leds_max   = AN1500_LED_COUNT;
    led_zone.leds_count = AN1500_LED_COUNT;
    zones.push_back(led_zone);

    for(unsigned int led_idx = 0; led_idx < AN1500_LED_COUNT; led_idx++)
    {
        led new_led;
        new_led.name    = "LED " + std::to_string(led_idx + 1);
        leds.push_back(new_led);
    }

    SetupColors();
}

void RGBController_WDBlackAN1500::DeviceUpdateLEDs()
{
    if(!effect_written)
    {
        DeviceUpdateMode();
        return;
    }

    controller->SetColors(colors.data(), (unsigned int)colors.size());
    controller->Apply();
}

void RGBController_WDBlackAN1500::DeviceUpdateZoneLEDs(int /*zone*/)
{
    DeviceUpdateLEDs();
}

void RGBController_WDBlackAN1500::DeviceUpdateSingleLED(int /*led*/)
{
    DeviceUpdateLEDs();
}

void RGBController_WDBlackAN1500::DeviceUpdateMode()
{
    const mode& active      = modes[active_mode];
    unsigned char hw_mode   = (unsigned char)active.value;
    unsigned char speed     = AN1500_SPEED_NORMAL;
    unsigned char direction = AN1500_DIRECTION_FORWARD;

    if(active.color_mode == MODE_COLORS_RANDOM)
    {
        switch(hw_mode)
        {
            case AN1500_MODE_BREATHING:
                hw_mode = AN1500_MODE_BREATHING_RAINBOW;
                break;

            case AN1500_MODE_COMET:
                hw_mode = AN1500_MODE_COMET_RAINBOW;
                break;

            case AN1500_MODE_MOVING_FLASH:
                hw_mode = AN1500_MODE_FLASH_AND_DASH;
                break;
        }
    }

    if(active.flags & MODE_FLAG_HAS_SPEED)
    {
        speed = (unsigned char)active.speed;
    }

    if((active.flags & MODE_FLAG_HAS_DIRECTION_LR) && active.direction == MODE_DIRECTION_RIGHT)
    {
        direction = AN1500_DIRECTION_REVERSE;
    }

    if(active.color_mode == MODE_COLORS_PER_LED)
    {
        controller->SetColors(colors.data(), (unsigned int)colors.size());
    }

    controller->SetEffect(hw_mode, speed, direction);
    controller->Apply();

    effect_written = true;
}
