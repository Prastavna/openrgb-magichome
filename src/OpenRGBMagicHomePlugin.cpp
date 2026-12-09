/*---------------------------------------------------------*\
| OpenRGBMagicHomePlugin.cpp                                |
|                                                           |
|   OpenRGB plugin that exposes a Zengge / Magic Home Wi-Fi |
|   LED controller as an OpenRGB device.                    |
|                                                           |
|   This file is part of the OpenRGB Magic Home Plugin      |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#include "OpenRGBMagicHomePlugin.h"
#include "MagicHomeDevice.h"

#include <QLabel>
#include <QTimer>
#include <QVBoxLayout>

#include <fstream>

/*---------------------------------------------------------*\
| LogManager level values, duplicated here so the plugin    |
| does not need to include LogManager.h                     |
\*---------------------------------------------------------*/
static const unsigned int LOG_LEVEL_ERROR   = 1;
static const unsigned int LOG_LEVEL_WARNING = 2;
static const unsigned int LOG_LEVEL_INFO    = 3;

#define PLUGIN_NAME         "Magic Home"
#define PLUGIN_VERSION      "1.0.0"
#define PLUGIN_DESCRIPTION  "Zengge / Magic Home Wi-Fi RGB controller (TCP 5577)"
#define CONFIG_FILENAME     "magichome.json"

OpenRGBMagicHomePlugin::OpenRGBMagicHomePlugin()
{

}

OpenRGBMagicHomePlugin::~OpenRGBMagicHomePlugin()
{
    Unload();
}

OpenRGBPluginInfo OpenRGBMagicHomePlugin::GetPluginInfo()
{
    OpenRGBPluginInfo info;

    info.Name               = PLUGIN_NAME;
    info.Description        = PLUGIN_DESCRIPTION;
    info.Version            = PLUGIN_VERSION;
    info.Commit             = "";
    info.URL                = "";
    info.Location           = OPENRGB_PLUGIN_LOCATION_INFORMATION;
    info.Label              = PLUGIN_NAME;
    info.TabIconString      = "";
    info.ProtocolVersion    = 0;

    return(info);
}

unsigned int OpenRGBMagicHomePlugin::GetPluginAPIVersion()
{
    return(OPENRGB_PLUGIN_API_VERSION);
}

void OpenRGBMagicHomePlugin::LoadConfiguration()
{
    if(plugin_api == nullptr)
    {
        return;
    }

    filesystem::path config_path = plugin_api->GetConfigurationDirectory() / CONFIG_FILENAME;

    if(!filesystem::exists(config_path))
    {
        SaveDefaultConfiguration();
        return;
    }

    try
    {
        std::ifstream stream(config_path.string());

        if(!stream.is_open())
        {
            return;
        }

        nlohmann::json config;
        stream >> config;

        if(config.contains("host") && config["host"].is_string())
        {
            host = config["host"].get<std::string>();
        }

        if(config.contains("port") && config["port"].is_number_unsigned())
        {
            port = (unsigned short)config["port"].get<unsigned int>();
        }

        if(config.contains("selftest") && config["selftest"].is_boolean())
        {
            self_test = config["selftest"].get<bool>();
        }

        if(config.contains("color_order") && config["color_order"].is_string())
        {
            color_order = config["color_order"].get<std::string>();
        }
    }
    catch(const std::exception& error)
    {
        plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_ERROR,
                             "Magic Home: cannot read configuration: %s", error.what());
    }
}

void OpenRGBMagicHomePlugin::SaveDefaultConfiguration()
{
    if(plugin_api == nullptr)
    {
        return;
    }

    filesystem::path config_path = plugin_api->GetConfigurationDirectory() / CONFIG_FILENAME;

    try
    {
        nlohmann::json config;

        config["host"]  = host;
        config["port"]  = port;
        config["color_order"] = color_order;
        config["selftest"] = false;

        std::ofstream stream(config_path.string());
        stream << config.dump(4) << std::endl;
    }
    catch(const std::exception& error)
    {
        plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_WARNING,
                             "Magic Home: cannot write configuration: %s", error.what());
    }
}

void OpenRGBMagicHomePlugin::Load(OpenRGBPluginAPIInterface* plugin_api_ptr)
{
    if(plugin_api_ptr == nullptr)
    {
        return;
    }

    plugin_api = plugin_api_ptr;

    LoadConfiguration();

    device = new MagicHomeDevice(host, port, color_order);

    /*-----------------------------------------------------*\
    | Describe the device to OpenRGB                        |
    \*-----------------------------------------------------*/
    RGBController_Setup setup;

    setup.name          = "Magic Home RGB";
    setup.vendor        = "Zengge";
    setup.description   = "Magic Home Wi-Fi RGB controller";
    setup.location      = device->GetLocation();
    setup.serial        = "";
    setup.version       = PLUGIN_VERSION;
    setup.configuration = "";
    setup.type          = DEVICE_TYPE_LIGHT;
    setup.flags         = CONTROLLER_FLAG_VIRTUAL;
    setup.active_mode   = 0;
    setup.object_ptr    = this;

    /*-----------------------------------------------------*\
    | One physical colour channel, so one zone with one LED |
    \*-----------------------------------------------------*/
    led channel;

    channel.name        = "Colour";
    channel.value       = 0;

    setup.leds.push_back(channel);

    zone bulb;

    bulb.name           = "Bulb";
    bulb.type           = ZONE_TYPE_SINGLE;
    bulb.leds_count     = 1;
    bulb.leds_min       = 1;
    bulb.leds_max       = 1;
    bulb.start_idx      = 0;

    setup.zones.push_back(bulb);

    mode direct_mode;

    direct_mode.name        = "Direct";
    direct_mode.value       = 0;
    direct_mode.flags       = MODE_FLAG_HAS_PER_LED_COLOR;
    direct_mode.color_mode  = MODE_COLORS_PER_LED;
    direct_mode.colors_min  = 1;
    direct_mode.colors_max  = 1;
    direct_mode.colors.resize(1);

    setup.modes.push_back(direct_mode);

    /*-----------------------------------------------------*\
    | Wire the update hooks                                 |
    \*-----------------------------------------------------*/
    setup.DeviceConfigureZone                          = nullptr;
    setup.DeviceUpdateLEDs                             = &OpenRGBMagicHomePlugin::UpdateLEDsCallback;
    setup.DeviceUpdateZoneLEDs                         = &OpenRGBMagicHomePlugin::UpdateZoneLEDsCallback;
    setup.DeviceUpdateSingleLED                        = &OpenRGBMagicHomePlugin::UpdateSingleLEDCallback;
    setup.DeviceUpdateMode                             = &OpenRGBMagicHomePlugin::UpdateModeCallback;
    setup.DeviceUpdateZoneMode                         = nullptr;
    setup.DeviceSaveMode                               = &OpenRGBMagicHomePlugin::SaveModeCallback;
    setup.DeviceUpdateDeviceSpecificConfiguration      = nullptr;
    setup.DeviceUpdateDeviceSpecificZoneConfiguration  = nullptr;

    rgb_controller = plugin_api->CreateVirtualRGBController(&setup);

    if(rgb_controller == nullptr)
    {
        plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_ERROR,
                             "Magic Home: cannot create virtual controller");
        return;
    }

    plugin_api->RegisterVirtualRGBControllerInThread(rgb_controller);

    if(!device->IsColorOrderValid())
    {
        plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_WARNING,
                             "Magic Home: invalid color_order, using RGB");
    }

    plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_INFO,
                         "Magic Home: registered virtual device at %s, color order %s",
                         device->GetLocation().c_str(), color_order.c_str());

    widget = new QWidget();
    QVBoxLayout* layout = new QVBoxLayout(widget);

    layout->addWidget(new QLabel(QString("Controller: %1").arg(QString::fromStdString(device->GetLocation())), widget));
    layout->addWidget(new QLabel(QString("Colour order: %1").arg(QString::fromStdString(color_order)), widget));
    layout->addWidget(new QLabel(QString("One RGB channel. Edit %1 in the OpenRGB configuration directory to change the address.").arg(CONFIG_FILENAME), widget));

    /*-----------------------------------------------------*\
    | Optional diagnostic, enabled by "selftest": true in   |
    | the configuration file. Drives the registered device  |
    | through the same path the user interface uses.        |
    \*-----------------------------------------------------*/
    if(self_test)
    {
        QTimer::singleShot(3000, this, [this]() { RunSelfTest(); });
    }
}

void OpenRGBMagicHomePlugin::RunSelfTest()
{
    if(rgb_controller == nullptr)
    {
        return;
    }

    RGBColor colour = ToRGBColor(51, 0, 204);

    rgb_controller->SetColor(0, colour);
    rgb_controller->UpdateLEDs();

    plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_INFO,
                         "Magic Home: self test pushed colour 0x%06X", (unsigned int)colour);
}

QWidget* OpenRGBMagicHomePlugin::GetWidget()
{
    return(widget);
}

QMenu* OpenRGBMagicHomePlugin::GetTrayMenu()
{
    return(nullptr);
}

void OpenRGBMagicHomePlugin::Unload()
{
    if(device != nullptr)
    {
        delete device;
        device = nullptr;
    }

    if(plugin_api != nullptr && rgb_controller != nullptr)
    {
        plugin_api->UnregisterVirtualRGBControllerInThread(rgb_controller);
        plugin_api->DeleteVirtualRGBController(rgb_controller);

        rgb_controller = nullptr;
    }

    if(widget != nullptr)
    {
        delete widget;
        widget = nullptr;
    }

    plugin_api = nullptr;
}

void OpenRGBMagicHomePlugin::PushColor()
{
    if(rgb_controller == nullptr || device == nullptr)
    {
        return;
    }

    RGBColor colour = rgb_controller->GetColor(0);

    device->SetColor((unsigned char)(colour & 0xFF),
                     (unsigned char)((colour >> 8) & 0xFF),
                     (unsigned char)((colour >> 16) & 0xFF));
}

void OpenRGBMagicHomePlugin::UpdateLEDsCallback(void* object_ptr)
{
    OpenRGBMagicHomePlugin* plugin = (OpenRGBMagicHomePlugin*)object_ptr;

    if(plugin != nullptr)
    {
        plugin->PushColor();
    }
}

void OpenRGBMagicHomePlugin::UpdateZoneLEDsCallback(void* object_ptr, int zone)
{
    (void)zone;
    UpdateLEDsCallback(object_ptr);
}

void OpenRGBMagicHomePlugin::UpdateSingleLEDCallback(void* object_ptr, int led)
{
    (void)led;
    UpdateLEDsCallback(object_ptr);
}

void OpenRGBMagicHomePlugin::UpdateModeCallback(void* object_ptr)
{
    UpdateLEDsCallback(object_ptr);
}

void OpenRGBMagicHomePlugin::SaveModeCallback(void* object_ptr)
{
    UpdateLEDsCallback(object_ptr);
}

void OpenRGBMagicHomePlugin::OnProfileAboutToLoad()
{

}

void OpenRGBMagicHomePlugin::OnProfileLoad(nlohmann::json profile_data)
{
    (void)profile_data;
}

nlohmann::json OpenRGBMagicHomePlugin::OnProfileSave()
{
    nlohmann::json profile;

    profile["host"] = host;
    profile["port"] = port;

    return(profile);
}

unsigned char* OpenRGBMagicHomePlugin::OnSDKCommand(unsigned int pkt_id, unsigned char* pkt_data, unsigned int* pkt_size)
{
    (void)pkt_id;
    (void)pkt_data;
    (void)pkt_size;

    return(nullptr);
}

void OpenRGBMagicHomePlugin::ProfileManagerUpdated(unsigned int update_reason)
{
    (void)update_reason;
}

void OpenRGBMagicHomePlugin::ResourceManagerUpdated(unsigned int update_reason)
{
    (void)update_reason;
}

void OpenRGBMagicHomePlugin::SettingsManagerUpdated(unsigned int update_reason)
{
    (void)update_reason;
}
