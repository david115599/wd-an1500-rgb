/*---------------------------------------------------------*\
| WDBlackAN1500ControllerDetect_Linux.cpp                   |
|                                                           |
|   Detector for the WD_BLACK AN1500 NVMe add-in card       |
|                                                           |
|   David Bershadsky                            20 Dec 2026 |
|                                                           |
|   This file is part of the OpenRGB project                |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <string>
#include <unistd.h>
#include "DetectionManager.h"
#include "LogManager.h"
#include "RGBController_WDBlackAN1500_Linux.h"
#include "WDBlackAN1500Controller_Linux.h"

DetectedControllers DetectWDBlackAN1500Controllers()
{
    DetectedControllers detected_controllers;

    DIR* nvme_dir = opendir("/sys/class/nvme");

    if(nvme_dir == NULL)
    {
        return(detected_controllers);
    }

    struct dirent* entry;

    while((entry = readdir(nvme_dir)) != NULL)
    {
        std::string ctrl_name = entry->d_name;

        if(ctrl_name.rfind("nvme", 0) != 0)
        {
            continue;
        }

        /*-------------------------------------------------*\
        | Match on the controller model string              |
        \*-------------------------------------------------*/
        std::ifstream model_file("/sys/class/nvme/" + ctrl_name + "/model");
        std::string   model;

        std::getline(model_file, model);

        if(model.find("WD_BLACK AN1500") == std::string::npos)
        {
            continue;
        }

        std::string dev_path = "/dev/" + ctrl_name;
        int         nvme_fd  = open(dev_path.c_str(), O_RDWR);

        if(nvme_fd < 0)
        {
            LOG_WARNING("[WD_BLACK AN1500] Found %s but could not open it (need write access)", dev_path.c_str());
            continue;
        }

        /*-------------------------------------------------*\
        | Only add the device if the lighting controller    |
        | answers a firmware info read                      |
        \*-------------------------------------------------*/
        WDBlackAN1500Controller* controller = new WDBlackAN1500Controller(nvme_fd, dev_path);

        if(controller->ReadFirmwareInfo())
        {
            detected_controllers.push_back(new RGBController_WDBlackAN1500(controller));
        }
        else
        {
            LOG_WARNING("[WD_BLACK AN1500] %s did not answer the lighting firmware query", dev_path.c_str());
            delete controller;
        }
    }

    closedir(nvme_dir);

    return(detected_controllers);
}

REGISTER_DETECTOR("WD_BLACK AN1500", DetectWDBlackAN1500Controllers);
